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
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_classify.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_depth_export.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_hw_vis.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_material_resolve.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_sw_raster.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_tile_classify.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_material_table.h"

#define RB_SCOPE_VISBUF SNAME("rb_visbuf")
#define RB_VISBUF_64 SNAME("visbuf_64")
#define RB_VISBUF_DEPTH32 SNAME("visbuf_depth32")
#define RB_VISBUF_PAYLOAD32 SNAME("visbuf_payload32")
#define RB_VISBUF_COLOR SNAME("visbuf_color")
#define RB_VISBUF_NORMAL_ROUGHNESS SNAME("visbuf_normal_roughness")
#define RB_VISBUF_VELOCITY SNAME("visbuf_velocity")
#define RB_VISBUF_ALBEDO SNAME("visbuf_albedo")

namespace RendererRD {

class VisbufPass {
public:
	static constexpr uint32_t TILE_SIZE = 8u;
	static constexpr uint32_t MAX_MATERIAL_BUCKETS = 64u;
	static constexpr uint32_t DEFAULT_MAX_CLUSTERS = 524288u;
	static constexpr uint32_t MAX_LIVE_CLUSTERS = 524288u;
	static constexpr uint32_t MAX_LIVE_INSTANCES = 65535u;

	struct SceneInputs {
		RID visible_clusters_buffer;
		RID live_surfaces_buffer;
		RID meshlet_desc_buffer;
		RID instance_desc_buffer;
		RID resident_vertex_buffer;
		RID packed_triangles_buffer;
		RID material_table_buffer;
		uint32_t visible_cluster_count = 0;
		uint32_t live_surface_count = 0;
		uint32_t material_count = 0;
		uint32_t active_bucket_count = MAX_MATERIAL_BUCKETS;
	};

	struct FrameParams {
		Projection view_proj;
		Projection prev_view_proj;
		Vector3 camera_position;
		float proj_scale_y = 1.0f;
		float exposure = 1.0f;
		Vector3 sun_direction = Vector3(0.3f, 0.85f, 0.43f);
		float sun_intensity = 1.0f;
		Color sun_color = Color(1.0f, 0.98f, 0.92f, 0.25f);
		Size2i viewport_size;
		bool clear_background_depth = false;
		RID hiz_texture;
		Size2i hiz_size;
		uint32_t hiz_mipmaps = 0;
	};

	struct ResolveTargets {
		RID color_texture;
		RID normal_roughness_texture;
		RID velocity_texture;
		RID albedo_texture;
		RID depth_framebuffer;
		bool separate_specular = false;
	};

private:
	enum AtomicVariant {
		ATOMIC_VARIANT_R32_PAIR = 0,
		ATOMIC_VARIANT_R64 = 1,
		ATOMIC_VARIANT_HW_ROP = 2,
		ATOMIC_VARIANT_MAX = 3,
	};

	struct ClassifyHizUBO {
		float prev_view_proj[16];
		float hiz_size_mips[4];
	};

	struct ClassifyPushConstant {
		float view_proj[16];
		float viewport_and_thresh[4];
		float camera_pos[4];
		uint32_t visible_cluster_count;
		uint32_t max_sw_clusters;
		uint32_t max_hw_draws;
		uint32_t flags;
	};

	struct SwRasterPushConstant {
		float view_proj[16];
		float viewport_params[4];
		uint32_t sw_cluster_count;
		uint32_t pad0;
		uint32_t pad1;
		uint32_t pad2;
	};

	struct HwVisPushConstant {
		float view_proj[16];
		float camera_pos[4];
	};

	struct DepthExportPushConstant {
		int32_t viewport_size[2];
		uint32_t clear_background;
		uint32_t pad0;
	};

	struct TileClassifyPushConstant {
		int32_t viewport_size[2];
		uint32_t tile_grid_size[2];
		uint32_t max_tiles_per_bucket;
		uint32_t visible_cluster_count;
		uint32_t pad0;
		uint32_t pad1;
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
	};

	struct MaterialResolvePushConstant {
		uint32_t material_bucket;
		uint32_t max_tiles_per_bucket;
		uint32_t visible_cluster_count;
		uint32_t material_count;
		uint32_t output_flags;
		uint32_t pad0;
		uint32_t pad1;
		uint32_t pad2;
	};

	bool initialized = false;
	bool use_int64_atomics = false;
	uint32_t max_clusters_capacity = 0;
	Size2i allocated_tile_grid;

	VgeoClassifyShaderRD classify_shader;
	RID classify_version;
	RID classify_pipeline;

	VgeoSwRasterShaderRD sw_raster_shader;
	RID sw_raster_version;
	RID sw_raster_pipelines[ATOMIC_VARIANT_MAX];

	VgeoHwVisShaderRD hw_vis_shader;
	RID hw_vis_version;
	PipelineCacheRD hw_vis_pipelines[ATOMIC_VARIANT_MAX];
	PipelineCacheRD hw_vis_opaque_pipeline;

	VgeoDepthExportShaderRD depth_export_shader;
	RID depth_export_version;
	PipelineCacheRD depth_export_pipelines[ATOMIC_VARIANT_MAX];

	VgeoTileClassifyShaderRD tile_classify_shader;
	RID tile_classify_version;
	RID tile_classify_pipelines[ATOMIC_VARIANT_MAX];

	VgeoMaterialResolveShaderRD material_resolve_shader;
	RID material_resolve_version;
	RID material_resolve_pipelines[ATOMIC_VARIANT_MAX];

	RID sw_cluster_queue_buffer;
	RID sw_dispatch_indirect_buffer;
	RID hw_indirect_draws_buffer;
	RID hw_alpha_indirect_draws_buffer;
	RID hw_draw_count_buffer;
	RID tile_material_masks_buffer;
	RID material_tile_list_buffer;
	RID material_dispatch_indirect_buffer;
	RID resolve_frame_ubo;
	RID classify_hiz_ubo;
	RID nearest_hiz_sampler;
	RID live_clusters_buffer;
	RID live_surfaces_buffer;
	RID live_meshlets_buffer;
	RID live_instances_buffer;
	RID live_vertices_buffer;
	RID live_triangles_buffer;
	RID dummy_rgba8_tex;
	RID dummy_rg16f_tex;
	RID shadow_sampler;
	RID clamp_linear_sampler;
	RID live_sky_sh_buffer;
	RID live_shadow_atlas;
	RID live_radiance_texture;
	RID live_far_shadow_buffer;
	RID live_far_shadow_textures[4];
	RID live_cloud_shadow_texture;
	bool use_radiance_octmap_array = false;
	ResolveFrameUBO live_resolve_ubo = {};

	struct PendingClusterRefGpu {
		uint32_t meshlet_index;
		uint32_t instance_index;
		uint32_t visible_cluster_id;
		uint32_t material_id;
	};
	struct PendingInstanceDescGpu {
		float model_matrix[16];
		float scale_and_flags[4];
	};
	LocalVector<PendingClusterRefGpu> pending_clusters;
	LocalVector<PendingClusterRefGpu> pending_surfaces;
	LocalVector<PendingInstanceDescGpu> pending_instances;
	uint32_t pending_surface_count = 0;
	uint32_t pending_cluster_total = 0;
	VisbufMaterialTable material_table;
	SceneInputs live_frame_inputs;
	FrameParams live_frame_params;
	bool live_depth_ready = false;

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
		RID keys[22];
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
	CachedPassSet cached_classify_set;
	CachedPassSet cached_sw_set;
	CachedPassSet cached_hw_set;
	CachedPassSet cached_hw_opaque_set;
	CachedPassSet cached_export_set;
	CachedPassSet cached_tile_set;
	CachedPassSet cached_resolve_set;

	uint64_t telemetry_frames = 0;
	uint64_t telemetry_hw_clusters = 0;
	uint64_t telemetry_sw_clusters = 0;
	uint64_t telemetry_depth_exports = 0;

	static void _store_projection(const Projection &p_proj, float r_out[16]);
	bool _probe_int64_image_atomics() const;
	bool _use_hw_rop() const { return !is_visbuf_sw_raster_enabled(); }
	int _active_variant() const { return _use_hw_rop() ? ATOMIC_VARIANT_HW_ROP : (use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR); }
	void _ensure_cluster_buffers(uint32_t p_cluster_capacity);
	void _ensure_tile_buffers(const Size2i &p_viewport_size);
	void _ensure_empty_hw_framebuffer(const Size2i &p_viewport_size);
	RID _ensure_depth_export_framebuffer(Ref<RenderSceneBuffersRD> p_render_buffers);
	RID _ensure_hw_rop_framebuffer(Ref<RenderSceneBuffersRD> p_render_buffers);
	void _ensure_live_proxy_buffers();
	bool _populate_live_scene_batch(RenderDataRD *p_render_data, const FrameParams &p_frame, SceneInputs &r_inputs, uint32_t &r_hw_count, uint32_t &r_sw_count);
	void _log_telemetry(const Size2i &p_viewport_size);
	void _reset_indirect_counters();
	void _free_work_buffers();
	void _init_compute_shaders();
	void _init_graphics_shaders();

public:
	VisbufPass();
	~VisbufPass();

	static bool is_visbuf_hybrid_enabled();
	static bool is_visbuf_sw_raster_enabled();
	static float get_sw_threshold_px();
	static float get_lod_error_px();
	static bool is_live_hiz_enabled();
	static bool is_stats_enabled();

	void initialize();
	void cleanup();

	bool ensure_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, const Size2i &p_viewport_size);
	void clear_visbuf(Ref<RenderSceneBuffersRD> p_render_buffers);

	void classify_clusters(const SceneInputs &p_inputs, const FrameParams &p_frame);
	void rasterize_sw(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame);
	bool rasterize_hw(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame);
	void export_depth(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer, const FrameParams &p_frame);
	void classify_tiles(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame);
	void resolve_materials(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame, const ResolveTargets &p_targets);

	static void render_scene_hook(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers);
	static bool can_run_live_frame(Ref<RenderSceneBuffersRD> p_render_buffers);
	static void begin_live_frame();
	static void drop_live_submissions();
	static bool try_submit_live_surface(uint32_t p_meshlet_offset, uint32_t p_meshlet_count, const Transform3D &p_xform, RID p_material_rid, bool p_double_sided = false, float p_fade_alpha = 1.0f, bool p_alpha_clip = false, uint32_t p_cached_mat_id = UINT32_MAX, uint32_t *r_inst_idx = nullptr, uint32_t *r_inst_key = nullptr);
	static bool try_submit_live_multimesh(uint32_t p_meshlet_offset, uint32_t p_meshlet_count, const Transform3D &p_parent_xform, RID p_multimesh_rid, RID p_material_rid, bool p_double_sided = false, float p_fade_alpha = 1.0f, bool p_alpha_clip = false, uint32_t p_cached_mat_id = UINT32_MAX, uint32_t *r_inst_idx = nullptr, uint32_t *r_inst_key = nullptr);
	static uint64_t get_live_material_epoch();
	static uint32_t resolve_live_material_id(RID p_material_rid, bool p_uses_vertex = false, bool p_alpha_clip = false);
	static bool has_live_submissions();
	static uint32_t get_live_pending_surfaces_count();
	static uint32_t get_live_pending_instances_count();
	static bool is_hw_rop_active();
	static bool execute_depth_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer, bool p_clear_depth = false);
	static void execute_resolve_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_color_texture, RID p_normal_roughness_texture, RID p_velocity_texture, RID p_sky_sh_buffer, RID p_radiance_texture, const float p_fog_color_density[4] = nullptr, const float p_fog_params[4] = nullptr, bool p_separate_specular = false);
	static void shutdown_singleton();

	void execute_frame(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame, const ResolveTargets &p_targets);
	void execute_from_render_data(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers);
};

}
