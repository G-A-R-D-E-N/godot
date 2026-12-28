/**************************************************************************/
/*  media_renderer_rd.h                                                   */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "GardenCore/media/shaders/media_lamp_rays.glsl.gen.h"
#include "GardenCore/media/shaders/media_march.glsl.gen.h"
#include "GardenCore/media/shaders/media_resolve.glsl.gen.h"
#include "GardenCore/rendering/garden_render_hooks.h"
#include "media_server.h"

#include "core/templates/hash_map.h"
#include "servers/rendering/renderer_rd/pipeline_deferred_rd.h"

#define GARDEN_MEDIA_SETTING(m_name) ("rendering/garden_media/" m_name)

class MediaRendererRD : public RendererRD::MediaRenderer {
public:
	static constexpr uint32_t BRICK_CELLS = 8;
	static constexpr uint32_t BRICK_SAMPLES = 9;
	static constexpr uint32_t EMPTY_SLOT = 0xFFFFFFFFu;
	static constexpr uint32_t NO_ACCUM = 0xFFFFFFFFu;
	static constexpr uint32_t AMBIENT_POINTS = 27;
	static constexpr float SPLAT_SCALE = 4096.0f;
	static constexpr int BLACKBODY_SAMPLES = 1024;
	static constexpr uint32_t LAMP_SLOTS = 8;
	static constexpr uint32_t LAMP_STRIDE = 16;
	static constexpr uint32_t TAU_SLOTS = LAMP_SLOTS + 1;
	static constexpr uint32_t MAX_VIEW_INSTANCES = 256;
	static constexpr uint32_t VIEW_IN_FRUSTUM = 1;
	static constexpr uint32_t MS_SHARED_MAX_CELLS = 14 * 14 * 14;
	static constexpr uint32_t MS_INIT_THREADS = 64;

	struct InstanceGPU {
		float local_to_world[12];
		float origin_voxel[4];
		float size_step[4];
		float shape[4];
		float noise_offset[4];
		uint32_t bricks[4];
		uint32_t lattice[4];
		uint32_t info[4];
		float detail[4];
		float detail_offset[4];
		GardenMedia::MediumParamsGPU medium;
	};
	static_assert(sizeof(InstanceGPU) == 272, "InstanceGPU must match MediaInstance in media_bricks_inc.glsl");

	struct ViewInstanceGPU {
		float view_to_box[12];
		float box_to_relative[12];
		float extent[4];
		uint32_t flags[4];
		float bound[4];
		float screen_rect[4];
	};
	static_assert(sizeof(ViewInstanceGPU) == 160, "ViewInstanceGPU must match MediaViewInstance in media_bricks_inc.glsl");

	struct ParamsGPU {
		float inv_projection[16];
		float view_to_world[16];
		float pixel_size[2];
		uint32_t screen_size[2];
		uint32_t atlas_bricks[4];
		float atlas_inv_size[4];
		uint32_t cluster_shift;
		uint32_t cluster_width;
		uint32_t cluster_type_size;
		uint32_t max_cluster_element_count_div_32;
		float z_near;
		float z_far;
		uint32_t frame;
		uint32_t flags;
		float vol_fog_inv_length;
		float vol_fog_detail_spread;
		float aerial_inv_distance;
		float aerial_exposure;
		float fog_light_color[4];
		float fog_height;
		float fog_height_density;
		float fog_depth_curve;
		float fog_depth_begin;
		float fog_depth_end;
		float emissive_exposure;
		float step_scale;
		float shadow_steps;
		float ambient_flat[4];
		float camera_world[4];
		uint32_t max_steps;
		uint32_t directional_light_count;
		float sun_scale;
		float area_scale;
		float ambient_sky[4];
		float sky_basis[12];
		uint32_t lamp_rays;
		uint32_t lamp_ray_samples;
		uint32_t lamp_ray_budget;
		uint32_t lamp_ray_refresh;
		float lamp_ray_bias;
		uint32_t omni_count;
		uint32_t spot_count;
		uint32_t ms_grid;
		float multi_scatter[4];
		uint32_t march_low[4];
		float march_depth_sharpness;
		float march_edge_similarity;
		float lamp_cull;
		float surfel_range;
		float lamp_min_radius;
		uint32_t lamp_segment_nodes;
		uint32_t detail_config;
		float display_exposure;
	};
	static_assert(sizeof(ParamsGPU) == 480, "ParamsGPU must match Params in media_params_inc.glsl");

	struct ResolvePush {
		uint32_t atlas_bricks[4];
	};

	enum MarchVariant {
		MARCH_VARIANT_MARCH,
		MARCH_VARIANT_AMBIENT_FLAT,
		MARCH_VARIANT_AMBIENT_DDGI,
		MARCH_VARIANT_LAMP_PICK,
		MARCH_VARIANT_MULTISCATTER,
		MARCH_VARIANT_MARCH_LOW,
		MARCH_VARIANT_UPSAMPLE,
		MARCH_VARIANT_MULTISCATTER_INIT,
		MARCH_VARIANT_MULTISCATTER_SOLVE,
		MARCH_VARIANT_MAX,
	};

	enum Flags {
		FLAG_FOG = 1,
		FLAG_DEPTH_FOG = 2,
		FLAG_VOLUMETRIC_FOG = 4,
		FLAG_AERIAL = 8,
	};

	struct Settings {
		bool enabled = true;
		Vector3i atlas_bricks = Vector3i(28, 28, 14);
		uint32_t splat_capacity = 1u << 22;
		float step_scale = 1.0f;
		uint32_t max_steps = 96;
		uint32_t shadow_steps = 8;
		float transmittance_cutoff = 0.003f;
		float ambient_scale = 1.0f;
		float sun_scale = 1.0f;
		float area_scale = 1.0f;
		uint32_t max_view_instances = 64;
		uint32_t lamp_rays = 8;
		uint32_t lamp_ray_samples = 4;
		uint32_t lamp_ray_budget = 65536;
		uint32_t lamp_ray_refresh = 60;
		float lamp_ray_bias = 0.01f;
		uint32_t multi_scatter_octaves = 3;
		float multi_scatter_contribution = 0.5f;
		float multi_scatter_occlusion = 0.5f;
		float multi_scatter_eccentricity = 0.5f;
		bool multi_scatter_grid = true;
		uint32_t multi_scatter_grid_cells = 12;
		uint32_t multi_scatter_grid_iterations = 32;
		bool multi_scatter_grid_split = true;
		uint32_t march_downscale = 2;
		float march_depth_sharpness = 32.0f;
		float march_edge_similarity = 0.25f;
		float lamp_cull = 0.004f;
		float lamp_min_radius = 0.1f;
		bool lamp_segment_integral = true;
		uint32_t lamp_segment_phase_nodes = 5;
		uint32_t detail_samples = 4;
		uint32_t detail_octaves = 2;
		bool surfel_ambient = true;
		float surfel_ambient_range = 4.0f;
		float reactive_strength = 0.0f;
	};

private:
	struct Allocation {
		RID rid;
		uint32_t page_offset = 0;
		Vector3i bricks;
		Vector3i lattice;
		uint32_t accum_offset = NO_ACCUM;
		uint32_t heat_offset = NO_ACCUM;
		uint64_t static_resolve_hash = 0;
		bool static_resolved = false;
		bool hot = false;
		bool fits = false;
	};

	struct ViewCandidate {
		real_t distance_squared = 0;
		uint32_t index = 0;
		Transform3D box_to_view;
		AABB box_view;

		bool operator<(const ViewCandidate &p_other) const {
			return distance_squared < p_other.distance_squared || (distance_squared == p_other.distance_squared && index < p_other.index);
		}
	};

	Settings settings;
	uint64_t settings_version = UINT64_MAX;
	bool device_tried = false;
	bool device_ok = false;
	bool sky_octmap_array = false;
	MediaResolveShaderRD *resolve_shader = nullptr;
	MediaMarchShaderRD *march_shader = nullptr;
	RID resolve_version;
	RID march_version;
	PipelineDeferredRD resolve_pipeline;
	PipelineDeferredRD march_pipelines[MARCH_VARIANT_MAX];
	MediaLampRaysShaderRD *lamp_ray_shaders[2] = { nullptr, nullptr };
	RID lamp_ray_versions[2];
	PipelineDeferredRD lamp_ray_pipelines[2];
	bool lamp_ray_tried[2] = { false, false };
	bool lamp_ray_valid[2] = { false, false };
	MediaMarchShaderRD *surfel_ambient_shader = nullptr;
	RID surfel_ambient_version;
	PipelineDeferredRD surfel_ambient_pipeline;
	bool surfel_ambient_tried = false;
	bool surfel_ambient_valid = false;
	String march_defines;

	RID atlas;
	Vector3i atlas_bricks;
	uint32_t atlas_slots = 0;
	RID instance_buffer;
	uint32_t instance_capacity = 0;
	RID view_buffer;
	uint32_t view_capacity = 0;
	RID page_buffer;
	uint32_t page_capacity = 0;
	RID occupancy_buffer;
	RID accum_buffer;
	uint32_t accum_capacity = 0;
	uint32_t accum_used = 0;
	RID job_buffer;
	uint32_t job_capacity = 0;
	RID ambient_buffer;
	uint32_t ambient_capacity = 0;
	RID params_buffer;
	RID blackbody_buffer;
	RID lamp_pick_buffer;
	RID lamp_stamp_buffer;
	RID lamp_budget_buffer;
	RID lamp_vis[2];
	RID reactive_dummy;
	bool reactive_supported = false;
	LocalVector<uint32_t> reactive_logged;
	RID ms_grid_buffer;
	uint32_t ms_grid_capacity = 0;
	RID lamp_tau_buffer;
	uint32_t lamp_tau_capacity = 0;
	bool lamp_stamps_dirty = true;
	uint64_t lamp_budget_frame = UINT64_MAX;

	uint32_t layout_version = 0;
	bool layout_valid = false;
	LocalVector<GardenMediaServer::Snapshot> snapshots;
	LocalVector<Allocation> allocations;
	LocalVector<uint64_t> pending_resolve_hashes;
	HashMap<RID, uint32_t> allocation_index;
	uint64_t resolved_frame = UINT64_MAX;
	uint64_t snapshot_frame = UINT64_MAX;
	bool splats_pending = false;
	uint64_t held_usec = NOTHING_HELD;
	uint64_t refreshed_usec = 0;
	int splat_rate = 0;
	LocalVector<GardenMediaServer::Snapshot> incoming;
	LocalVector<InstanceGPU> instance_gpu_scratch;
	LocalVector<InstanceGPU> uploaded_instances;
	LocalVector<uint32_t> resolve_jobs_scratch;
	LocalVector<uint32_t> resolved_static_scratch;
	LocalVector<ViewCandidate> candidates_scratch;
	LocalVector<ViewInstanceGPU> view_instances_scratch;
	bool warned_atlas = false;
	bool warned_splat = false;

	void _read_settings();
	bool _ensure_device();
	bool _ensure_lamp_rays(bool p_hardware);
	bool _ensure_surfel_ambient();
	RID _make_lamp_vis(const char *p_name);
	bool _ensure_buffer(RID &r_buffer, uint32_t &r_capacity, uint32_t p_needed, uint32_t p_stride, const char *p_name);
	void _layout();
	void _upload_instances();
	void _resolve();
	void _clear_splats();
	bool _holds_splats() const;
	void _refresh(uint64_t p_frame, bool p_new_splats);

public:
	static void register_settings();
	static uint64_t compute_static_resolve_hash(const InstanceGPU &p_instance);

	bool begin_splats() override;
	bool get_splat_target(RID p_instance, RendererRD::MediaSplatTarget &r_target) const override;

	bool has_work() const override;
	void render(const RendererRD::MediaFrameView &p_view) override;
	void free_device_resources() override;

	~MediaRendererRD() override;
};
