/**************************************************************************/
/*  visbuf_pass.h                                                         */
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

#include "core/math/projection.h"
#include "core/math/vector3.h"
#include "core/templates/rid.h"
#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"
#include "servers/rendering/renderer_rd/pipeline_hash_map_rd.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_bin.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_classify.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_depth_export.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_draw_lists.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_hw_vis.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_material_resolve.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_mesh_args.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_mesh_vis.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_mirror_add.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_sw_raster.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_material_table.h"

#define RB_SCOPE_VISBUF SNAME("rb_visbuf")
#define RB_VISBUF_64 SNAME("visbuf_64")
#define RB_VISBUF_DEPTH32 SNAME("visbuf_depth32")
#define RB_VISBUF_PAYLOAD32 SNAME("visbuf_payload32")

#define RB_SCOPE_VISBUF_MIRROR SNAME("rb_visbuf_mirror")
#define RB_VISBUF_ADDED_MIRROR SNAME("added_mirror")
#define RB_VISBUF_MIRROR_WEIGHT SNAME("mirror_weight")

namespace RendererRD {

class VisbufPlacementTree;

class VisbufLastPyramids {
	struct Kept {
		ObjectID view;
		Projection view_proj;
	};
	LocalVector<Kept> kept;

public:
	static constexpr uint32_t MOST_VIEWS = 4u;
	bool take(ObjectID p_view, Projection &r_view_proj);
	void keep(ObjectID p_view, const Projection &p_view_proj);
};

class VisbufCrowdScales {
	struct Crowded {
		ObjectID view;
		float scale = 1.0f;
	};
	LocalVector<Crowded> crowded;

public:
	static constexpr uint32_t MOST_VIEWS = 16u;
	static constexpr float LARGEST_SCALE = 64.0f;
	float get(ObjectID p_view) const;
	void multiply(ObjectID p_view, float p_by);
};

class VisbufPass {
	friend class VisbufShadowView;

public:
	static constexpr uint32_t TILE_SIZE = 8u;
	static constexpr uint32_t MAX_LIVE_CLUSTERS = 524288u;
	static constexpr uint32_t MAX_LISTED_PLACEMENTS = 1048576u;
	static constexpr uint32_t MAX_PIECES = 262144u;
	static constexpr uint32_t BATCH_PLACEMENTS = 64u;
	static constexpr uint32_t COUNTER_COUNT = 20u;
	static constexpr uint32_t HW_DRAW_STRIDE = 4u * sizeof(uint32_t);
	static constexpr uint32_t DRAW_SIZE_CLASSES = 8u;
	static constexpr uint32_t DRAW_TRIANGLE_STEP = 16u;
	static constexpr uint32_t DRAW_DISTANCE_STEPS = 6u;
	static constexpr uint32_t DRAW_KIND_LISTS = DRAW_DISTANCE_STEPS * DRAW_SIZE_CLASSES;
	static constexpr uint32_t DRAW_LISTS = 4u * DRAW_KIND_LISTS;
	static constexpr uint32_t DRAW_LISTS_HEADER = 4u * sizeof(uint32_t);
	static constexpr uint32_t MAX_BINS = VisbufMaterialTable::MAX_MATERIALS;
	static constexpr uint32_t BIN_SIZE_CLASSES = 4u;
	static constexpr uint32_t BIN_TRIANGLE_STEP = 32u;
	static constexpr uint32_t CLASSIFY_LISTED_COPIES = 1u << 30u;
	static constexpr uint32_t BATCH_ORDERS = 4u;
	static constexpr uint32_t BATCH_ORDER_COPY_BITS = 2u;
	static_assert(1u << ((BATCH_ORDERS - 1u) * BATCH_ORDER_COPY_BITS) == BATCH_PLACEMENTS);

	struct Placements {
		uint32_t from = 0;
		uint32_t count = 0;
		uint32_t multimesh_version = 0;
		float largest_scale = 0.0f;
		bool moved = true;
	};

	struct KeptBatches {
		uint32_t first = UINT32_MAX;
		uint32_t count = 0;
	};

	struct SceneInputs {
		RID visible_clusters_buffer;
		RID batches_buffer;
		RID meshlet_desc_buffer;
		RID placements_buffer;
		RID resident_vertex_buffer;
		RID packed_triangles_buffer;
		RID material_table_buffer;
		uint32_t visible_cluster_count = 0;
		uint32_t first_batch = 0;
		uint32_t batch_count = 0;
		uint32_t material_count = 0;
		bool uses_placement_tree = false;
	};

	struct FrameParams {
		ObjectID view;
		Projection view_proj;
		Projection prev_view_proj;
		Projection projection;
		Transform3D cam_transform;
		Vector3 camera_position;
		float proj_scale_y = 1.0f;
		float exposure = 1.0f;
		Vector3 sun_direction = Vector3(0.3f, 0.85f, 0.43f);
		float sun_intensity = 1.0f;
		Color sun_color = Color(1.0f, 0.98f, 0.92f, 0.25f);
		Size2i viewport_size;
		bool clear_background_depth = false;
		bool looks_twice = false;
		RID hiz_texture;
		Projection hiz_view_proj;
		Size2i hiz_size;
		uint32_t hiz_mipmaps = 0;
		uint32_t hiz_first_mip = 0;
	};

	struct ResolveTargets {
		RID color_texture;
		RID normal_roughness_texture;
		RID velocity_texture;
		RID albedo_texture;
		RID added_mirror_texture;
		RID mirror_weight_texture;
		RID depth_framebuffer;
		bool separate_specular = false;
		bool clear_alpha = false;
	};

	struct PlacementGpu {
		float rows[3][4];
		float low_origin[3];
		float signed_scale;
	};

	struct ViewGpu {
		float projection[16];
		float rotation[16];
		float camera_high[4];
		float camera_low[4];
	};

	struct PictureViewGpu {
		ViewGpu view;
		uint32_t cut_bits = 0;
		uint32_t pad[3] = {};
	};

	enum OwnLightParts {
		OWN_LIGHT_PART_LAMPS = 1,
		OWN_LIGHT_PART_OCCLUSION = 2,
		OWN_LIGHT_PART_DECALS = 4,
		OWN_LIGHT_PART_PROBES = 8,
		OWN_LIGHT_PART_SCREEN = 64,
	};

	enum OwnLightFlags {
		OWN_LIGHT_LAMPS = 1 << 16,
		OWN_LIGHT_OCCLUSION = 1 << 17,
		OWN_LIGHT_DECALS = 1 << 18,
		OWN_LIGHT_PROBES = 1 << 19,
		OWN_LIGHT_NORMALS_ONLY = 1 << 20,
		OWN_LIGHT_BOUNCE = 1 << 21,
		OWN_LIGHT_WEATHER = 1 << 22,
		OWN_LIGHT_SCREEN_MIRROR = 1 << 23,
		OWN_LIGHT_BOUNCE_SOURCE = 1 << 24,
		OWN_LIGHT_MIRROR_SOURCE = 1 << 25,
		OWN_LIGHT_SKIP_COVERED = 1 << 26,
		OWN_LIGHT_FULL_HIGHLIGHTS = 1 << 27,
		OWN_LIGHT_MIRROR_INPUTS = 1 << 28,
		OWN_LIGHT_SKIP_COVERED_TEXTURES = 1 << 29,
	};

	struct OwnLightUBO {
		uint32_t cluster_shift;
		uint32_t cluster_width;
		uint32_t cluster_type_size;
		uint32_t max_cluster_element_count_div_32;
		uint32_t ss_effects_flags;
		uint32_t shading_flags;
		uint32_t shader_choices;
		uint32_t has_area_lights;
		float ssao_light_affect;
		float ssao_ao_affect;
		uint32_t multi_bounce;
		uint32_t suns;
		float ss_exposure;
		float mirror_level_bias;
		uint32_t opens_engine_mirror;
		float pad;
	};

	struct OwnLightInputs {
		OwnLightUBO numbers = {};
		uint32_t output_flags = 0;
		uint32_t known_effects = 0;
		LocalVector<RD::Uniform> uniforms;
	};

	static PlacementGpu make_placement(const Transform3D &p_xform);
	static ViewGpu make_view(const Projection &p_projection, const Transform3D &p_cam_transform);

private:
	enum AtomicVariant {
		ATOMIC_VARIANT_R32_PAIR = 0,
		ATOMIC_VARIANT_R64 = 1,
		ATOMIC_VARIANT_HW_ROP = 2,
		ATOMIC_VARIANT_MAX = 3,
	};

	enum ClassifyStep {
		STEP_OBJECTS,
		STEP_PIECES,
		STEP_CLUSTERS,
		STEP_MAX,
	};

	enum BinStep {
		BIN_PREPARE,
		BIN_COUNT,
		BIN_OFFSETS,
		BIN_SORT,
		BIN_STEP_MAX,
	};

	struct BinPushConstant {
		uint32_t max_clusters;
		uint32_t draw_count;
		uint32_t pad0;
		uint32_t pad1;
	};

	struct DrawListsPushConstant {
		uint32_t look;
		uint32_t max_clusters;
		uint32_t pad0;
		uint32_t pad1;
	};

	struct ClassifyHizUBO {
		float view_proj[16];
		float size_mips[4];
		float frustum[6][4];
	};

	struct ClassifyPushConstant {
		float view_proj[16];
		float viewport_and_thresh[4];
		float camera_pos[4];
		uint32_t batch_count;
		uint32_t max_pieces;
		uint32_t max_clusters;
		uint32_t flags;
		uint32_t first_batch;
		uint32_t copy_bits;
		float smallest_object_px;
		float strongest_pull;
	};

	struct SwRasterPushConstant {
		float viewport_params[4];
	};

	struct HwVisPushConstant {
		float half_viewport[2];
		uint32_t first_list;
		uint32_t follows_first_look;
	};

	struct MeshArgsPushConstant {
		uint32_t look;
		uint32_t pad0;
		uint32_t pad1;
		uint32_t pad2;
	};

	struct DepthExportPushConstant {
		int32_t viewport_size[2];
		uint32_t clear_background;
		uint32_t pad0;
	};

	struct ResolveFrameUBO {
		float view_proj[16];
		float prev_view_proj[16];
		float view_matrix[16];
		float shadow_matrices[4][16];
		float shadow_split_offsets[4];
		float shadow_bias[4];
		float shadow_normal_bias[4];
		float shadow_params[4];
		float sun_view_dir[4];
		float ambient_color_mix[4];
		float radiance_params[4];
		float mirror_light[4];
		float cloud_shadow_u[4];
		float cloud_shadow_v[4];
		float cloud_shadow_plane[4];
		float cloud_shadow_params[4];
		float camera_pos_exposure[4];
		float sun_dir_intensity[4];
		float sun_color_ambient[4];
		float viewport_params[4];
		float fog_color_density[4];
		float fog_params[4];
		float sun_filter[4];
		float sun_filter_pixel[4];
		float surface_params[4];
		float sun_filter_kernel[128];
		float fog_height[4];
		float aerial_haze[4];
		float volume_haze[4];
	};

	struct OwnSurfaceUBO {
		float glow[4];
		float weather[4];
		float weather_more[4];
		float roof_rect[4];
		float fall_velocity[4];
	};

	struct MaterialResolvePushConstant {
		uint32_t visible_cluster_count;
		uint32_t material_count;
		uint32_t output_flags;
		uint32_t feedback_pixel;
	};

	bool initialized = false;
	bool use_int64_atomics = false;
	uint32_t max_clusters_capacity = 0;
	Size2i allocated_tile_grid;

	VgeoClassifyShaderRD classify_shader;
	RID classify_version;
	RID classify_pipelines[STEP_MAX];

	VgeoBinShaderRD bin_shader;
	RID bin_version;
	RID bin_pipelines[BIN_STEP_MAX];

	VgeoSwRasterShaderRD sw_raster_shader;
	RID sw_raster_version;
	RID sw_raster_pipelines[ATOMIC_VARIANT_MAX];

	VgeoHwVisShaderRD hw_vis_shader;
	RID hw_vis_version;
	PipelineCacheRD hw_vis_pipelines[2];
	PipelineCacheRD hw_vis_opaque_pipelines[2];

	VgeoDrawListsShaderRD draw_lists_shader;
	RID draw_lists_version;
	RID draw_lists_pipelines[2];

	VgeoMeshVisShaderRD mesh_vis_shader;
	RID mesh_vis_version;
	PipelineCacheRD mesh_vis_pipelines[2];
	PipelineCacheRD mesh_vis_opaque_pipelines[2];
	VgeoMeshArgsShaderRD mesh_args_shader;
	RID mesh_args_version;
	RID mesh_args_pipeline;
	RID mesh_draw_args_buffer;
	bool mesh_shaders_ready = false;
	bool mesh_lists_ready = false;
	bool mesh_lists_used = false;

	VgeoDepthExportShaderRD depth_export_shader;
	RID depth_export_version;
	PipelineCacheRD depth_export_pipelines[ATOMIC_VARIANT_MAX];

	VgeoMirrorAddShaderRD mirror_add_shader;
	RID mirror_add_version;
	RID mirror_add_pipeline;
	uint32_t mirror_unused_pictures = 0;

	VgeoMaterialResolveShaderRD material_resolve_shader;
	RID material_resolve_version;
	RID material_resolve_pipelines[ATOMIC_VARIANT_MAX];

	static constexpr uint32_t RESOLVE_DEBUG_VIEW_BITS = 3u << 8;
	static constexpr uint32_t RESOLVE_VARIANT_SWITCHES = OWN_LIGHT_DECALS | OWN_LIGHT_PROBES | OWN_LIGHT_NORMALS_ONLY | OWN_LIGHT_BOUNCE | OWN_LIGHT_WEATHER | OWN_LIGHT_SCREEN_MIRROR | OWN_LIGHT_BOUNCE_SOURCE | OWN_LIGHT_MIRROR_SOURCE | OWN_LIGHT_MIRROR_INPUTS | OWN_LIGHT_SKIP_COVERED_TEXTURES | RESOLVE_DEBUG_VIEW_BITS;
	struct ResolveVariantKey {
		RID shader;
		uint32_t known_switches = 0;
		uint32_t switches = 0;
		bool knows_numbers = false;
		uint32_t shader_choices = 0;
		uint32_t effects = 0;
		uint32_t light_facts = 0;

		uint32_t hash() const {
			uint32_t h = hash_murmur3_one_32(known_switches);
			h = hash_murmur3_one_32(switches, h);
			h = hash_murmur3_one_32(knows_numbers, h);
			h = hash_murmur3_one_32(shader_choices, h);
			h = hash_murmur3_one_32(effects, h);
			h = hash_murmur3_one_32(light_facts, h);
			return hash_fmix32(h);
		}
	};
	PipelineHashMapRD<ResolveVariantKey, VisbufPass, void (VisbufPass::*)(ResolveVariantKey)> material_resolve_variants;

	RID sw_cluster_queue_buffer;
	RID sw_dispatch_indirect_buffer;
	RID draw_lists_buffer;
	RID draw_slots_buffer;
	RID draw_lists_dispatch_buffer;
	RID hw_draw_count_buffer;
	RID resolve_frame_ubo;
	RID own_light_ubo;
	RID own_surface_ubo;
	RID own_surface_textures[4];
	uint32_t own_surface_flags = 0;
	RID classify_hiz_ubo[2];
	RID view_ubo;
	RID pieces_buffer;
	RID pieces_dispatch_buffer[2];
	RID hidden_objects_buffer;
	RID hidden_objects_dispatch_buffer;
	RID hidden_clusters_buffer;
	RID hidden_clusters_dispatch_buffer;
	VisbufLastPyramids last_pyramids;
	bool pyramid_without_copy = false;
	RID nearest_hiz_sampler;
	RID live_clusters_buffer;
	RID batches_buffer;
	uint32_t batches_capacity = 0;
	RID sorted_clusters_buffer;
	RID bin_draws_buffer;
	RID bin_dispatch_buffer;
	RID placements_buffer;
	uint32_t placements_capacity = 0;
	RID dummy_rgba8_tex;
	RID dummy_rg16f_tex;
	RID dummy_velocity_tex;
	RID dummy_feedback_buffer;
	RID shadow_sampler;
	RID clamp_linear_sampler;
	RID live_sky_sh_buffer;
	RID live_shadow_atlas;
	RID live_radiance_texture;
	RID live_dfg_texture;
	RID live_aerial_texture;
	RID live_volume_texture;
	RID live_water_mask;
	RID live_far_shadow_buffer;
	RID live_far_shadow_textures[4];
	RID live_cloud_shadow_texture;
	bool use_radiance_octmap_array = false;
	ResolveFrameUBO live_resolve_ubo = {};
	OwnLightInputs live_own_light;

	struct ClusterRefGpu {
		uint32_t meshlet_index;
		uint32_t placement_index;
		uint32_t draw_flags;
		uint32_t material_id;
		uint32_t batch_index;
	};
	struct SurfaceBatchGpu {
		uint32_t meshlet_offset;
		uint32_t meshlet_count;
		uint32_t placement_offset;
		uint32_t placement_count;
		uint32_t material_id;
		uint32_t draw_flags;
		uint32_t instance_row;
		uint32_t bin;
		float tree_error;
	};
	static_assert(sizeof(SurfaceBatchGpu) == 36, "SurfaceBatchGpu must be 36 bytes for std430.");
	struct SortedClusterGpu {
		uint32_t meshlet_index;
		uint32_t placement_index;
		uint32_t instance_row;
		uint32_t draw_flags;
	};
	struct BinDrawGpu {
		uint32_t vertex_count;
		uint32_t instance_count;
		uint32_t first_vertex;
		uint32_t first_instance;
	};
	struct PlacementUpload {
		uint32_t from;
		uint32_t count;
	};
	LocalVector<SurfaceBatchGpu> pending_batches;
	LocalVector<BinDrawGpu> pending_bin_draws;
	uint32_t bin_order_rebuilds = 0;
	VisbufRangeList placement_ranges;
	LocalVector<PlacementUpload> placement_uploads;
	LocalVector<PlacementGpu> placement_upload_data;
	uint64_t placements_written = 0;
	uint32_t pending_surface_count = 0;
	uint64_t pending_cluster_total = 0;
	uint64_t pending_least_drawn = 0;
	struct BatchOrder {
		LocalVector<uint32_t> batches;
		uint32_t changed_from = UINT32_MAX;
		uint32_t changed_end = 0;
		uint32_t first = 0;
		uint32_t count = 0;

		void note_change(uint32_t p_place) {
			changed_from = MIN(changed_from, p_place);
			changed_end = MAX(changed_end, p_place + 1u);
		}
	};
	BatchOrder batch_orders[BATCH_ORDERS];
	LocalVector<uint32_t> kept_order_places;
	RID batch_order_buffer;
	uint32_t batch_order_capacity = 0;
	LocalVector<SurfaceBatchGpu> kept_batches;
	LocalVector<uint32_t> kept_next;
	LocalVector<uint32_t> free_kept_batches;
	LocalVector<uint32_t> changed_kept_batches;
	struct KeptLink {
		uint32_t last = UINT32_MAX;
		uint32_t next = UINT32_MAX;
		bool is_linked = false;
	};
	LocalVector<KeptLink> kept_links;
	HashMap<uint32_t, uint32_t> kept_by_clusters;
	VisbufStepChooser::View step_view;
	LocalVector<uint32_t> kept_material_users;
	LocalVector<bool> kept_material_offsets;
	bool kept_lacks_room = false;
	VisbufPlacementTree *placement_tree = nullptr;
	bool placement_tree_used = false;
	LocalVector<SurfaceBatchGpu> outside_batches;
	uint32_t outside_from = UINT32_MAX;
	HashSet<RID> changed_materials;
	uint32_t kept_count = 0;
	uint64_t kept_cluster_total = 0;
	uint64_t kept_placement_total = 0;
	bool draws_kept = false;
	VisbufCrowdScales crowd_error_scales;
	ObjectID last_counted_view;
	uint64_t crowd_check_frame = 0;
	VisbufMaterialTable material_table;
	SceneInputs live_frame_inputs;
	FrameParams live_frame_params;
	bool live_depth_ready = false;
	bool look_again_waits = false;

	static VisbufPass *singleton;

	RID empty_hw_framebuffer;
	Size2i empty_hw_fb_size;
	RID depth_export_framebuffer;
	RID depth_export_texture;
	RID hw_rop_framebuffer;
	RID hw_rop_payload_texture;
	RID hw_rop_depth_texture;

	struct CachedPassSet {
		RID set;
		static constexpr uint32_t MOST_KEYS = 96;
		RID keys[MOST_KEYS];
		uint32_t key_count = 0;

		bool matches(const RID *p_keys, uint32_t p_count, RD *p_rd) const {
			if (set.is_null() || key_count != p_count) {
				return false;
			}
			for (uint32_t i = 0; i < p_count; i++) {
				if (keys[i] != p_keys[i]) {
					return false;
				}
			}
			return p_rd->uniform_set_is_valid(set);
		}
		void store(RID p_set, const RID *p_keys, uint32_t p_count) {
			CRASH_COND(p_count > MOST_KEYS);
			set = p_set;
			key_count = p_count;
			for (uint32_t i = 0; i < p_count; i++) {
				keys[i] = p_keys[i];
			}
		}
		void reset() {
			set = RID();
			key_count = 0;
		}
	};
	CachedPassSet cached_classify_set[STEP_MAX][2];
	CachedPassSet cached_bin_sets[BIN_STEP_MAX];
	CachedPassSet cached_draw_lists_sets[2];
	CachedPassSet cached_draw_set;
	CachedPassSet cached_sw_set;
	CachedPassSet cached_hw_set;
	CachedPassSet cached_hw_opaque_set;
	CachedPassSet cached_mesh_args_set;
	CachedPassSet cached_mesh_sets[2];
	CachedPassSet cached_export_set;
	CachedPassSet cached_resolve_set;
	CachedPassSet cached_normals_set;

	uint64_t telemetry_frames = 0;
	uint64_t telemetry_depth_exports = 0;

	static void _store_projection(const Projection &p_proj, float r_out[16]);
	bool _probe_int64_image_atomics() const;
	bool _use_hw_rop() const { return !use_int64_atomics || !is_visbuf_sw_raster_enabled(); }
	int _active_variant() const { return _use_hw_rop() ? ATOMIC_VARIANT_HW_ROP : (use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR); }
	void _ensure_cluster_buffers();
	void _ensure_empty_hw_framebuffer(const Size2i &p_viewport_size);
	RID _ensure_depth_export_framebuffer(Ref<RenderSceneBuffersRD> p_render_buffers);
	RID _ensure_hw_rop_framebuffer(Ref<RenderSceneBuffersRD> p_render_buffers);
	bool _update_placements(Placements &r_placements, const Transform3D &p_xform, RID p_multimesh);
	bool _flush_placements();
	bool _upload_batches();
	BatchOrder &_get_batch_order(uint32_t p_copies);
	uint32_t _add_to_batch_order(uint32_t p_batch, uint32_t p_copies);
	void _remove_from_batch_order(uint32_t p_slot);
	bool _upload_batch_orders(uint32_t p_kept_end);
	void _count_kept_batch(const SurfaceBatchGpu &p_batch, bool p_added);
	uint64_t _get_least_kept() const { return get_lod_error_px() > 0.0f ? kept_placement_total : kept_cluster_total; }
	uint32_t _get_list_room() const { return get_lod_error_px() > 0.0f && !placement_tree ? MAX_LISTED_PLACEMENTS : MAX_LIVE_CLUSTERS; }
	uint32_t _get_listed_batches() const { return pending_batches.size() + (draws_kept ? kept_count : 0u); }
	uint64_t _get_listed_clusters() const { return pending_cluster_total + (draws_kept ? kept_cluster_total : 0u); }
	void _coarsen_when_crowded(const FrameParams &p_frame);
	void _update_own_surface(float p_exposure_normalization);
	static void _use_drawn_count(const Vector<uint8_t> &p_data, uint64_t p_view);
	void _add_classify_step(RD::ComputeListID p_list, const SceneInputs &p_inputs, const FrameParams &p_frame, ClassifyStep p_step, bool p_second_look, const ClassifyPushConstant &p_push_constant);
	void _run_classify_step(const SceneInputs &p_inputs, const FrameParams &p_frame, ClassifyStep p_step, bool p_second_look, const ClassifyPushConstant &p_push_constant);
	void _place_in_tree(uint32_t p_slot);
	void _link_kept_batch(uint32_t p_slot);
	void _unlink_kept_batch(uint32_t p_slot);
	static float _get_proj_scale_y(const RenderDataRD *p_render_data, const Size2i &p_internal_size);
	void _prepare_placement_tree();
	void _cull_placement_tree(const SceneInputs &p_inputs, const FrameParams &p_frame, bool p_second_look, ClassifyPushConstant p_push_constant);
	void _sort_into_bins(const SceneInputs &p_inputs);
	void _sort_draw_lists(const SceneInputs &p_inputs, bool p_second_look);
	void _log_telemetry(const Size2i &p_viewport_size);
	static uint32_t _get_counters_size() { return (COUNTER_COUNT + (is_compact_geometry_enabled() ? 1u : 0u)) * uint32_t(sizeof(uint32_t)); }
	void _reset_indirect_counters();
	void _print_last_stats();
	void _free_work_buffers();
	void _init_compute_shaders();
	void _create_resolve_variant(ResolveVariantKey p_key);
	void _init_graphics_shaders();
	void _reset_sw_queue();
	static HwVisPushConstant _make_hw_vis_push_constant(const Size2i &p_viewport_size, uint32_t p_first_list);
	void _init_mesh_shaders();
	void _free_mesh_shaders();
	RID _get_mesh_uniform_set(int p_pass, int p_variant, RID p_visbuf_texture, const SceneInputs &p_inputs);
	void _write_mesh_draw_args(bool p_second_look);
	bool _rasterize_mesh(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_framebuffer, const SceneInputs &p_inputs, const FrameParams &p_frame, bool p_second_look);

public:
	VisbufPass();
	~VisbufPass();

	static bool is_visbuf_hybrid_enabled();
	static void take_builds_without_live_frame();
	static bool is_visbuf_sw_raster_enabled();
	static bool is_visbuf_mesh_shaders_enabled();
	static bool is_mesh_lists_direct_enabled();
	static float get_sw_threshold_px();
	static float get_lod_error_px();
	static bool is_live_hiz_enabled();
	static bool looks_again_after_nodes();
	static bool is_stats_enabled();
	static bool is_placement_tree_enabled();
	static bool packs_small_batches();
	static bool is_compact_geometry_enabled();
	static String get_geometry_defines();

	void initialize();
	void cleanup();

	bool ensure_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, const Size2i &p_viewport_size);
	void clear_visbuf(Ref<RenderSceneBuffersRD> p_render_buffers);

	void classify_clusters(const SceneInputs &p_inputs, const FrameParams &p_frame, bool p_second_look = false);
	void rasterize_sw(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame);
	bool rasterize_hw(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame, bool p_second_look = false);
	void export_depth(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer, const FrameParams &p_frame);
	void resolve_materials(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame, const ResolveTargets &p_targets);

	static bool can_run_live_frame(Ref<RenderSceneBuffersRD> p_render_buffers);
	static void begin_live_frame(const RenderDataRD *p_render_data, bool p_leads);
	static void drop_live_submissions();
	static void release_placements(Placements &r_placements);
	static bool try_submit_surface(Placements &r_placements, const Transform3D &p_xform, RID p_multimesh, uint32_t p_meshlet_offset, uint32_t p_meshlet_count, float p_tree_error, uint32_t p_material_id, bool p_double_sided, bool p_alpha_clip, float p_fade_alpha, uint32_t p_instance_row = 0, uint32_t p_bin = 0);
	static bool has_fine_step(Placements *r_used, const Transform3D &p_xform, RID p_multimesh, const AABB &p_box, float p_scale, uint32_t p_meshlet_offset, float p_tree_error, bool p_accepts_missing_room = true);
	static void change_kept_clusters(uint32_t p_old_offset, uint32_t p_offset, uint32_t p_count, float p_tree_error);
	static uint32_t get_pending_batch_count() { return singleton ? singleton->pending_batches.size() : 0u; }
	static bool keep_batches(KeptBatches &r_kept, uint32_t p_first_pending);
	static void release_batches(KeptBatches &r_kept);
	static void draw_kept_batches(bool p_enabled);
	static bool take_kept_lacks_room();
	static bool has_too_many_kept() { return singleton && singleton->_get_least_kept() > singleton->_get_list_room(); }
	static bool has_kept_batches() { return singleton && singleton->kept_count > 0; }
	static bool draws_kept_batches() { return has_kept_batches() && singleton->draws_kept; }
	static void find_changed_kept_materials(LocalVector<uint32_t> &r_materials);
	static bool uses_material(const KeptBatches &p_kept, const LocalVector<uint32_t> &p_materials);
	static bool set_bin(uint32_t p_bin);
	static void note_bin_order_rebuilt() { singleton->bin_order_rebuilds++; }
	static RID get_bin_draw_set(RID p_shader, uint32_t p_set, RID p_instance_rows);
	static void draw_bin(RD::DrawListID p_draw_list, uint32_t p_bin);
	static uint64_t get_live_material_epoch();
	static uint32_t resolve_live_material_id(RID p_material_rid, bool p_uses_vertex = false, bool p_alpha_clip = false, bool p_depth_only = false);
	static uint32_t get_blank_material_id();
	static uint32_t get_live_material_state(RID p_material_rid, bool p_uses_vertex, bool p_alpha_clip, bool p_depth_only = false);
	static bool has_live_submissions();
	static bool is_hw_rop_active();
	static bool execute_depth_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer, bool p_clear_depth = false, bool p_look_again_later = false, bool p_pyramid_without_copy = false);
	static void finish_depth_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer);
	struct HazeInputs {
		float color_density[4] = {};
		float params[4] = { 0.0f, 0.0f, 0.0f, -1.0f };
		float height[4] = {};
		float aerial[4] = {};
		float volume[4] = {};
		RID aerial_texture;
		RID volume_texture;
		RID water_mask;
	};

	static void execute_resolve_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_color_texture, RID p_normal_roughness_texture, RID p_velocity_texture, RID p_sky_sh_buffer, RID p_radiance_texture, RID p_dfg_texture, const HazeInputs &p_haze, const OwnLightInputs &p_own_light, bool p_separate_specular = false, bool p_clear_alpha = false);
	static void add_screen_mirror(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_color_texture, RID p_mirror, RID p_mirror_levels, RID p_exposure_texture, float p_ss_exposure, bool p_resolves);
	static void shutdown_singleton();
};

}
