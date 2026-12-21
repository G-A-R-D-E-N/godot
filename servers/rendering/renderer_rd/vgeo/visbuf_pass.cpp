/**************************************************************************/
/*  visbuf_pass.cpp                                                       */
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

#include "visbuf_pass.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

VisbufPass *VisbufPass::singleton = nullptr;

static bool _read_bool_env_or_setting(const char *p_env_name, const char *p_setting_name, bool p_default) {
	if (OS::get_singleton() && OS::get_singleton()->has_environment(p_env_name)) {
		String val = OS::get_singleton()->get_environment(p_env_name).strip_edges().to_lower();
		if (val == "1" || val == "true" || val == "yes" || val == "on") {
			return true;
		}
		if (val == "0" || val == "false" || val == "no" || val == "off") {
			return false;
		}
	}
	if (ProjectSettings::get_singleton() && ProjectSettings::get_singleton()->has_setting(p_setting_name)) {
		return bool(ProjectSettings::get_singleton()->get_setting(p_setting_name));
	}
	return p_default;
}

bool VisbufPass::is_visbuf_hybrid_enabled() {
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_HYBRID", "rendering/occlusion/visbuf_hybrid", false);
	return enabled;
}

bool VisbufPass::is_visbuf_sw_raster_enabled() {
	if (!is_visbuf_hybrid_enabled()) {
		return false;
	}
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_SW_RASTER", "rendering/occlusion/visbuf_sw_raster", true);
	return enabled;
}

float VisbufPass::get_sw_threshold_px() {
	static const float threshold = []() -> float {
		if (OS::get_singleton() && OS::get_singleton()->has_environment("OPENCW_VISBUF_SW_THRESHOLD_PX")) {
			String val = OS::get_singleton()->get_environment("OPENCW_VISBUF_SW_THRESHOLD_PX").strip_edges();
			if (val.is_valid_float()) {
				return CLAMP(float(val.to_float()), 1.0f, 64.0f);
			}
		}
		if (ProjectSettings::get_singleton() && ProjectSettings::get_singleton()->has_setting("rendering/occlusion/visbuf_sw_threshold_px")) {
			return CLAMP(float(ProjectSettings::get_singleton()->get_setting("rendering/occlusion/visbuf_sw_threshold_px")), 1.0f, 64.0f);
		}
		return 8.0f;
	}();
	return threshold;
}

float VisbufPass::get_lod_error_px() {
	static const float err_px = []() -> float {
		if (OS::get_singleton() && OS::get_singleton()->has_environment("OPENCW_VISBUF_LOD_ERROR_PX")) {
			String val = OS::get_singleton()->get_environment("OPENCW_VISBUF_LOD_ERROR_PX").strip_edges();
			if (val.is_valid_float()) {
				return CLAMP(float(val.to_float()), 0.0f, 64.0f);
			}
		}
		if (ProjectSettings::get_singleton() && ProjectSettings::get_singleton()->has_setting("rendering/occlusion/visbuf_lod_error_px")) {
			return CLAMP(float(ProjectSettings::get_singleton()->get_setting("rendering/occlusion/visbuf_lod_error_px")), 0.0f, 64.0f);
		}
		return 1.0f;
	}();
	return err_px;
}

void VisbufPass::_store_projection(const Projection &p_proj, float r_out[16]) {
	for (int col = 0; col < 4; col++) {
		for (int row = 0; row < 4; row++) {
			r_out[col * 4 + row] = p_proj.columns[col][row];
		}
	}
}

bool VisbufPass::_probe_int64_image_atomics() const {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return false;
	}
	if (!rd->has_feature(RD::SUPPORTS_IMAGE_ATOMIC_64_BIT)) {
		return false;
	}
	const BitField<RD::TextureUsageBits> required_usage =
			RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_STORAGE_ATOMIC_BIT;
	return rd->texture_is_format_supported_for_usage(RD::DATA_FORMAT_R64_UINT, required_usage);
}

VisbufPass::VisbufPass() {
}

VisbufPass::~VisbufPass() {
	cleanup();
}

void VisbufPass::_init_compute_shaders() {
	RD *rd = RD::get_singleton();

	Vector<String> single_mode;
	single_mode.push_back("\n");
	classify_shader.initialize(single_mode);
	classify_version = classify_shader.version_create();
	classify_pipeline = rd->compute_pipeline_create(classify_shader.version_get_shader(classify_version, 0));

	Vector<String> atomic_modes;
	atomic_modes.push_back("\n");
	atomic_modes.push_back("\n#define USE_INT64_ATOMIC\n");

	use_radiance_octmap_array = RendererSceneRenderRD::get_singleton() && RendererSceneRenderRD::get_singleton()->is_using_radiance_octmap_array();
	String oct_define = use_radiance_octmap_array ? "\n#define USE_RADIANCE_OCTMAP_ARRAY\n" : "\n";
	Vector<String> resolve_modes;
	resolve_modes.push_back(oct_define);
	resolve_modes.push_back(oct_define + "#define USE_INT64_ATOMIC\n");

	sw_raster_shader.initialize(atomic_modes);
	tile_classify_shader.initialize(atomic_modes);
	material_resolve_shader.initialize(resolve_modes);

	if (!use_int64_atomics) {
		sw_raster_shader.set_variant_enabled(ATOMIC_VARIANT_R64, false);
		tile_classify_shader.set_variant_enabled(ATOMIC_VARIANT_R64, false);
		material_resolve_shader.set_variant_enabled(ATOMIC_VARIANT_R64, false);
	}

	sw_raster_version = sw_raster_shader.version_create();
	tile_classify_version = tile_classify_shader.version_create();
	material_resolve_version = material_resolve_shader.version_create();

	const int active = use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR;
	sw_raster_pipelines[active] = rd->compute_pipeline_create(sw_raster_shader.version_get_shader(sw_raster_version, active));
	tile_classify_pipelines[active] = rd->compute_pipeline_create(tile_classify_shader.version_get_shader(tile_classify_version, active));
	material_resolve_pipelines[active] = rd->compute_pipeline_create(material_resolve_shader.version_get_shader(material_resolve_version, active));
}

void VisbufPass::_init_graphics_shaders() {
	Vector<String> atomic_modes;
	atomic_modes.push_back("\n");
	atomic_modes.push_back("\n#define USE_INT64_ATOMIC\n");

	hw_vis_shader.initialize(atomic_modes);
	depth_export_shader.initialize(atomic_modes);

	if (!use_int64_atomics) {
		hw_vis_shader.set_variant_enabled(ATOMIC_VARIANT_R64, false);
		depth_export_shader.set_variant_enabled(ATOMIC_VARIANT_R64, false);
	}

	hw_vis_version = hw_vis_shader.version_create();
	depth_export_version = depth_export_shader.version_create();

	const int active = use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR;

	RD::PipelineRasterizationState hw_raster_state;
	hw_raster_state.cull_mode = RD::POLYGON_CULL_BACK;
	hw_raster_state.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;

	RD::PipelineDepthStencilState hw_depth_state;
	hw_depth_state.enable_depth_test = false;
	hw_depth_state.enable_depth_write = false;

	hw_vis_pipelines[active].setup(
			hw_vis_shader.version_get_shader(hw_vis_version, active),
			RD::RENDER_PRIMITIVE_TRIANGLES,
			hw_raster_state,
			RD::PipelineMultisampleState(),
			hw_depth_state,
			RD::PipelineColorBlendState::create_disabled(0),
			0);

	RD::PipelineDepthStencilState export_depth_state;
	export_depth_state.enable_depth_test = true;
	export_depth_state.enable_depth_write = true;
	export_depth_state.depth_compare_operator = RD::COMPARE_OP_ALWAYS;

	depth_export_pipelines[active].setup(
			depth_export_shader.version_get_shader(depth_export_version, active),
			RD::RENDER_PRIMITIVE_TRIANGLES,
			RD::PipelineRasterizationState(),
			RD::PipelineMultisampleState(),
			export_depth_state,
			RD::PipelineColorBlendState::create_disabled(0),
			0);
}

void VisbufPass::initialize() {
	if (initialized) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	use_int64_atomics = _probe_int64_image_atomics();
	_init_compute_shaders();
	_init_graphics_shaders();

	resolve_frame_ubo = rd->uniform_buffer_create(sizeof(ResolveFrameUBO));
	classify_hiz_ubo = rd->uniform_buffer_create(sizeof(ClassifyHizUBO));
	RD::TextureFormat tf_rgba8;
	tf_rgba8.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
	tf_rgba8.width = 1;
	tf_rgba8.height = 1;
	tf_rgba8.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT;
	dummy_rgba8_tex = rd->texture_create(tf_rgba8, RD::TextureView());
	RD::TextureFormat tf_rg16f = tf_rgba8;
	tf_rg16f.format = RD::DATA_FORMAT_R16G16_SFLOAT;
	tf_rg16f.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
	dummy_rg16f_tex = rd->texture_create(tf_rg16f, RD::TextureView());
	RD::SamplerState hiz_ss;
	hiz_ss.mag_filter = RD::SAMPLER_FILTER_NEAREST;
	hiz_ss.min_filter = RD::SAMPLER_FILTER_NEAREST;
	hiz_ss.mip_filter = RD::SAMPLER_FILTER_NEAREST;
	hiz_ss.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	hiz_ss.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	hiz_ss.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	nearest_hiz_sampler = rd->sampler_create(hiz_ss);
	RD::SamplerState sh_ss;
	sh_ss.mag_filter = RD::SAMPLER_FILTER_LINEAR;
	sh_ss.min_filter = RD::SAMPLER_FILTER_LINEAR;
	sh_ss.enable_compare = true;
	sh_ss.compare_op = RD::COMPARE_OP_GREATER;
	shadow_sampler = rd->sampler_create(sh_ss);
	RD::SamplerState cl_ss;
	cl_ss.mag_filter = RD::SAMPLER_FILTER_LINEAR;
	cl_ss.min_filter = RD::SAMPLER_FILTER_LINEAR;
	cl_ss.mip_filter = RD::SAMPLER_FILTER_LINEAR;
	cl_ss.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	cl_ss.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	cl_ss.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	clamp_linear_sampler = rd->sampler_create(cl_ss);
	_ensure_cluster_buffers(DEFAULT_MAX_CLUSTERS);
	initialized = true;
}

void VisbufPass::_free_work_buffers() {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return;
	}
	RID *buffers[] = {
		&sw_cluster_queue_buffer,
		&sw_dispatch_indirect_buffer,
		&hw_indirect_draws_buffer,
		&hw_draw_count_buffer,
		&tile_material_masks_buffer,
		&material_tile_list_buffer,
		&material_dispatch_indirect_buffer,
		&resolve_frame_ubo,
		&classify_hiz_ubo,
		&live_clusters_buffer,
		&live_surfaces_buffer,
		&live_meshlets_buffer,
		&live_instances_buffer,
		&live_vertices_buffer,
		&live_triangles_buffer,
	};
	for (RID *buf : buffers) {
		if (buf->is_valid()) {
			rd->free_rid(*buf);
			*buf = RID();
		}
	}
	if (dummy_rgba8_tex.is_valid()) {
		rd->free_rid(dummy_rgba8_tex);
		dummy_rgba8_tex = RID();
	}
	if (dummy_rg16f_tex.is_valid()) {
		rd->free_rid(dummy_rg16f_tex);
		dummy_rg16f_tex = RID();
	}
	if (shadow_sampler.is_valid()) {
		rd->free_rid(shadow_sampler);
		shadow_sampler = RID();
	}
	if (clamp_linear_sampler.is_valid()) {
		rd->free_rid(clamp_linear_sampler);
		clamp_linear_sampler = RID();
	}
	if (nearest_hiz_sampler.is_valid()) {
		rd->free_rid(nearest_hiz_sampler);
		nearest_hiz_sampler = RID();
	}
	if (empty_hw_framebuffer.is_valid()) {
		if (rd->framebuffer_is_valid(empty_hw_framebuffer)) {
			rd->free_rid(empty_hw_framebuffer);
		}
		empty_hw_framebuffer = RID();
	}
	if (depth_export_framebuffer.is_valid()) {
		if (rd->framebuffer_is_valid(depth_export_framebuffer)) {
			rd->free_rid(depth_export_framebuffer);
		}
		depth_export_framebuffer = RID();
	}
	depth_export_texture = RID();
	cached_classify_set.reset();
	cached_sw_set.reset();
	cached_hw_set.reset();
	cached_export_set.reset();
	cached_tile_set.reset();
	cached_resolve_set.reset();
	max_clusters_capacity = 0;
	allocated_tile_grid = Size2i();
	empty_hw_fb_size = Size2i();
}

void VisbufPass::cleanup() {
	if (!initialized) {
		return;
	}
	_free_work_buffers();
	material_table.cleanup();
	pending_clusters.clear();
	pending_instances.clear();
	pending_surface_count = 0;
	live_depth_ready = false;

	for (int i = 0; i < ATOMIC_VARIANT_MAX; i++) {
		hw_vis_pipelines[i].clear();
		depth_export_pipelines[i].clear();
		sw_raster_pipelines[i] = RID();
		tile_classify_pipelines[i] = RID();
		material_resolve_pipelines[i] = RID();
	}
	classify_pipeline = RID();

	if (classify_version.is_valid()) {
		classify_shader.version_free(classify_version);
		classify_version = RID();
	}
	if (sw_raster_version.is_valid()) {
		sw_raster_shader.version_free(sw_raster_version);
		sw_raster_version = RID();
	}
	if (hw_vis_version.is_valid()) {
		hw_vis_shader.version_free(hw_vis_version);
		hw_vis_version = RID();
	}
	if (depth_export_version.is_valid()) {
		depth_export_shader.version_free(depth_export_version);
		depth_export_version = RID();
	}
	if (tile_classify_version.is_valid()) {
		tile_classify_shader.version_free(tile_classify_version);
		tile_classify_version = RID();
	}
	if (material_resolve_version.is_valid()) {
		material_resolve_shader.version_free(material_resolve_version);
		material_resolve_version = RID();
	}
	initialized = false;
}

void VisbufPass::_ensure_cluster_buffers(uint32_t p_cluster_capacity) {
	uint32_t target = MAX(p_cluster_capacity, DEFAULT_MAX_CLUSTERS);
	if (target <= max_clusters_capacity && sw_cluster_queue_buffer.is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	if (sw_cluster_queue_buffer.is_valid()) {
		rd->free_rid(sw_cluster_queue_buffer);
	}
	if (sw_dispatch_indirect_buffer.is_valid()) {
		rd->free_rid(sw_dispatch_indirect_buffer);
	}
	if (hw_indirect_draws_buffer.is_valid()) {
		rd->free_rid(hw_indirect_draws_buffer);
	}
	if (hw_draw_count_buffer.is_valid()) {
		rd->free_rid(hw_draw_count_buffer);
	}

	sw_cluster_queue_buffer = rd->storage_buffer_create(target * sizeof(uint32_t));
	sw_dispatch_indirect_buffer = rd->storage_buffer_create(4 * sizeof(uint32_t), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	hw_indirect_draws_buffer = rd->storage_buffer_create(target * 4 * sizeof(uint32_t), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	hw_draw_count_buffer = rd->storage_buffer_create(4 * sizeof(uint32_t), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	max_clusters_capacity = target;
}

void VisbufPass::_ensure_tile_buffers(const Size2i &p_viewport_size) {
	Size2i grid((p_viewport_size.width + int(TILE_SIZE) - 1) / int(TILE_SIZE),
			(p_viewport_size.height + int(TILE_SIZE) - 1) / int(TILE_SIZE));
	if (grid == allocated_tile_grid && tile_material_masks_buffer.is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	if (tile_material_masks_buffer.is_valid()) {
		rd->free_rid(tile_material_masks_buffer);
	}
	if (material_tile_list_buffer.is_valid()) {
		rd->free_rid(material_tile_list_buffer);
	}
	if (material_dispatch_indirect_buffer.is_valid()) {
		rd->free_rid(material_dispatch_indirect_buffer);
	}

	const uint32_t total_tiles = uint32_t(MAX(grid.width, 1)) * uint32_t(MAX(grid.height, 1));
	tile_material_masks_buffer = rd->storage_buffer_create(total_tiles * 2 * sizeof(uint32_t));
	material_tile_list_buffer = rd->storage_buffer_create(total_tiles * MAX_MATERIAL_BUCKETS * sizeof(uint32_t));
	material_dispatch_indirect_buffer = rd->storage_buffer_create(MAX_MATERIAL_BUCKETS * 4 * sizeof(uint32_t), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	allocated_tile_grid = grid;
}

void VisbufPass::_ensure_empty_hw_framebuffer(const Size2i &p_viewport_size) {
	if (empty_hw_framebuffer.is_valid() && empty_hw_fb_size == p_viewport_size) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	if (empty_hw_framebuffer.is_valid() && rd->framebuffer_is_valid(empty_hw_framebuffer)) {
		rd->free_rid(empty_hw_framebuffer);
	}
	empty_hw_framebuffer = RID();
	empty_hw_framebuffer = rd->framebuffer_create_empty(p_viewport_size, RD::TEXTURE_SAMPLES_1);
	empty_hw_fb_size = p_viewport_size;
}

RID VisbufPass::_ensure_depth_export_framebuffer(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (p_render_buffers.is_null()) {
		return RID();
	}
	RID depth_tex = p_render_buffers->get_depth_texture();
	if (depth_tex.is_null()) {
		return RID();
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, RID());

	if (depth_export_framebuffer.is_valid() && depth_export_texture == depth_tex && rd->framebuffer_is_valid(depth_export_framebuffer)) {
		return depth_export_framebuffer;
	}
	if (depth_export_framebuffer.is_valid()) {
		if (rd->framebuffer_is_valid(depth_export_framebuffer)) {
			rd->free_rid(depth_export_framebuffer);
		}
		depth_export_framebuffer = RID();
	}
	Vector<RID> attachments;
	attachments.push_back(depth_tex);
	depth_export_framebuffer = rd->framebuffer_create(attachments);
	depth_export_texture = depth_tex;
	return depth_export_framebuffer;
}

void VisbufPass::_log_telemetry(const Size2i &p_viewport_size) {
	telemetry_frames++;
	static const bool telemetry_enabled = _read_bool_env_or_setting("OPENCW_VISBUF_TELEMETRY", "rendering/occlusion/visbuf_telemetry", false);
	if (!telemetry_enabled && (!OS::get_singleton() || !OS::get_singleton()->is_stdout_verbose())) {
		return;
	}
	if (telemetry_frames == 1 || (telemetry_frames % 120) == 0) {
		print_line(vformat("VGEO_VISBUF_TELEMETRY active=1 atomic64=%d sw_raster=%d size=%dx%d frames=%d live_surf=%d live_clusters=%d live_mats=%d bindless=%d sun_e=%.3f amb=%.3f sh_en=%.0f sh_op=%.2f splits=%.0f/%.0f/%.0f/%.0f far=%d depth_exports=%d",
				use_int64_atomics ? 1 : 0,
				is_visbuf_sw_raster_enabled() ? 1 : 0,
				p_viewport_size.width,
				p_viewport_size.height,
				int64_t(telemetry_frames),
				int64_t(pending_surface_count),
				int64_t(pending_clusters.size()),
				int64_t(material_table.get_material_count()),
				material_table.get_bindless_uniform_set().is_valid() ? 1 : 0,
				live_frame_params.sun_intensity,
				live_frame_params.sun_color.a,
				live_resolve_ubo.shadow_params[3],
				live_resolve_ubo.shadow_params[0],
				live_resolve_ubo.shadow_split_offsets[0],
				live_resolve_ubo.shadow_split_offsets[1],
				live_resolve_ubo.shadow_split_offsets[2],
				live_resolve_ubo.shadow_split_offsets[3],
				live_far_shadow_buffer.is_valid() ? 1 : 0,
				int64_t(telemetry_depth_exports)));
	}
}

bool VisbufPass::ensure_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, const Size2i &p_viewport_size) {
	ERR_FAIL_COND_V(p_render_buffers.is_null(), false);
	ERR_FAIL_COND_V(p_viewport_size.width <= 0 || p_viewport_size.height <= 0, false);

	if (!initialized) {
		initialize();
	}

	const StringName primary_name = use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32;
	bool needs_alloc = !p_render_buffers->has_texture(RB_SCOPE_VISBUF, primary_name);
	if (!needs_alloc) {
		Size2i cur_size = p_render_buffers->get_texture_slice_size(RB_SCOPE_VISBUF, primary_name, 0);
		needs_alloc = (cur_size != p_viewport_size);
	}

	if (needs_alloc) {
		p_render_buffers->clear_context(RB_SCOPE_VISBUF);
		if (use_int64_atomics) {
			const uint32_t vis64_usage = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_STORAGE_ATOMIC_BIT |
					RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
			p_render_buffers->create_texture(RB_SCOPE_VISBUF, RB_VISBUF_64, RD::DATA_FORMAT_R64_UINT, vis64_usage, RD::TEXTURE_SAMPLES_1, p_viewport_size, 1, 1);
		} else {
			const uint32_t vis32_usage = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_STORAGE_ATOMIC_BIT |
					RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
			p_render_buffers->create_texture(RB_SCOPE_VISBUF, RB_VISBUF_DEPTH32, RD::DATA_FORMAT_R32_UINT, vis32_usage, RD::TEXTURE_SAMPLES_1, p_viewport_size, 1, 1);
			p_render_buffers->create_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32, RD::DATA_FORMAT_R32_UINT, vis32_usage, RD::TEXTURE_SAMPLES_1, p_viewport_size, 1, 1);
		}
	}

	_ensure_tile_buffers(p_viewport_size);
	_ensure_empty_hw_framebuffer(p_viewport_size);
	return true;
}

void VisbufPass::clear_visbuf(Ref<RenderSceneBuffersRD> p_render_buffers) {
	ERR_FAIL_COND(p_render_buffers.is_null());
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	const Color zero_color(0.0f, 0.0f, 0.0f, 0.0f);
	if (use_int64_atomics) {
		RID vis64 = p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_64);
		if (vis64.is_valid()) {
			rd->texture_clear(vis64, zero_color, 0, 1, 0, 1);
		}
	} else {
		RID depth32 = p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_DEPTH32);
		RID payload32 = p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
		if (depth32.is_valid()) {
			rd->texture_clear(depth32, zero_color, 0, 1, 0, 1);
		}
		if (payload32.is_valid()) {
			rd->texture_clear(payload32, zero_color, 0, 1, 0, 1);
		}
	}
}

void VisbufPass::_reset_indirect_counters() {
	RD *rd = RD::get_singleton();
	uint32_t sw_init[4] = { 0u, 1u, 1u, 0u };
	rd->buffer_update(sw_dispatch_indirect_buffer, 0, sizeof(sw_init), sw_init);
	rd->buffer_clear(hw_draw_count_buffer, 0, 4 * sizeof(uint32_t));
	if (!rd->has_feature(RD::SUPPORTS_DRAW_INDIRECT_COUNT) && hw_indirect_draws_buffer.is_valid() && max_clusters_capacity > 0) {
		rd->buffer_clear(hw_indirect_draws_buffer, 0, max_clusters_capacity * 4 * sizeof(uint32_t));
	}
}

void VisbufPass::classify_clusters(const SceneInputs &p_inputs, const FrameParams &p_frame) {
	if (!initialized || p_inputs.visible_cluster_count == 0) {
		return;
	}
	_ensure_cluster_buffers(p_inputs.visible_cluster_count);
	_reset_indirect_counters();
	RD *rd = RD::get_singleton();
	if (!rd->has_feature(RD::SUPPORTS_DRAW_INDIRECT_COUNT) && hw_indirect_draws_buffer.is_valid() && max_clusters_capacity > 0) {
		rd->buffer_clear(hw_indirect_draws_buffer, 0, max_clusters_capacity * 4 * sizeof(uint32_t));
	}
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(usc);

	ClassifyHizUBO hiz_ubo = {};
	_store_projection(p_frame.prev_view_proj, hiz_ubo.prev_view_proj);
	const bool hiz_ready = p_frame.hiz_texture.is_valid() && p_frame.hiz_size.width > 0 && p_frame.hiz_size.height > 0 && p_frame.hiz_mipmaps > 0;
	hiz_ubo.hiz_size_mips[0] = float(MAX(p_frame.hiz_size.width, 1));
	hiz_ubo.hiz_size_mips[1] = float(MAX(p_frame.hiz_size.height, 1));
	hiz_ubo.hiz_size_mips[2] = hiz_ready ? float(p_frame.hiz_mipmaps) : 0.0f;
	hiz_ubo.hiz_size_mips[3] = 0.0f;
	rd->buffer_update(classify_hiz_ubo, 0, sizeof(hiz_ubo), &hiz_ubo);

	const RID hiz_tex_rid = hiz_ready ? p_frame.hiz_texture : dummy_rg16f_tex;
	const bool gpu_expand = (p_inputs.live_surface_count > 0 && p_inputs.live_surfaces_buffer.is_valid());
	const RID surf_buf_rid = gpu_expand ? p_inputs.live_surfaces_buffer : p_inputs.visible_clusters_buffer;
	const RID c_keys[7] = { p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.instance_desc_buffer, sw_cluster_queue_buffer, hw_indirect_draws_buffer, hiz_tex_rid, surf_buf_rid };
	RID classify_us = cached_classify_set.set;
	if (!cached_classify_set.matches(c_keys, 7, rd)) {
		RID shader = classify_shader.version_get_shader(classify_version, 0);
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_inputs.visible_clusters_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_inputs.meshlet_desc_buffer);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.instance_desc_buffer);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, sw_cluster_queue_buffer);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, sw_dispatch_indirect_buffer);
		RD::Uniform u5(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, hw_indirect_draws_buffer);
		RD::Uniform u6(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, hw_draw_count_buffer);
		RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>{ nearest_hiz_sampler, hiz_tex_rid });
		RD::Uniform u8(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, classify_hiz_ubo);
		RD::Uniform u9(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, surf_buf_rid);
		classify_us = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8, u9);
		cached_classify_set.store(classify_us, c_keys, 7);
	}

	ClassifyPushConstant pc = {};
	_store_projection(p_frame.view_proj, pc.view_proj);
	pc.viewport_and_thresh[0] = float(p_frame.viewport_size.width);
	pc.viewport_and_thresh[1] = float(p_frame.viewport_size.height);
	pc.viewport_and_thresh[2] = get_sw_threshold_px();
	pc.viewport_and_thresh[3] = p_frame.proj_scale_y;
	pc.camera_pos[0] = float(p_frame.camera_position.x);
	pc.camera_pos[1] = float(p_frame.camera_position.y);
	pc.camera_pos[2] = float(p_frame.camera_position.z);
	pc.camera_pos[3] = get_lod_error_px();
	const uint32_t expand_groups = MIN(p_inputs.live_surface_count, 65535u);
	pc.visible_cluster_count = gpu_expand ? expand_groups : p_inputs.visible_cluster_count;
	pc.max_sw_clusters = max_clusters_capacity;
	pc.max_hw_draws = max_clusters_capacity;
	pc.flags = (is_visbuf_sw_raster_enabled() ? 1u : 0u) | (gpu_expand ? 2u : 0u);

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, classify_pipeline);
	rd->compute_list_bind_uniform_set(cl, classify_us, 0);
	rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
	rd->compute_list_dispatch(cl, gpu_expand ? expand_groups : ((p_inputs.visible_cluster_count + 63u) / 64u), 1u, 1u);
	rd->compute_list_end();
}

void VisbufPass::rasterize_sw(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame) {
	if (!initialized || !is_visbuf_sw_raster_enabled() || p_inputs.visible_cluster_count == 0) {
		return;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(usc);

	const int active = use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR;
	const RID vis_tex_a = p_render_buffers->get_texture(RB_SCOPE_VISBUF, use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32);
	const RID vis_tex_b = use_int64_atomics ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
	const RID sw_keys[8] = { sw_cluster_queue_buffer, p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.instance_desc_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, vis_tex_a, vis_tex_b };
	RID uniform_set = cached_sw_set.set;
	if (!cached_sw_set.matches(sw_keys, 8, rd)) {
		RID shader = sw_raster_shader.version_get_shader(sw_raster_version, active);
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, sw_cluster_queue_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_inputs.visible_clusters_buffer);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.meshlet_desc_buffer);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.instance_desc_buffer);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.resident_vertex_buffer);
		RD::Uniform u5(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_inputs.packed_triangles_buffer);
		if (use_int64_atomics) {
			RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, vis_tex_a);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6);
		} else {
			RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, vis_tex_a);
			RD::Uniform u7(RD::UNIFORM_TYPE_IMAGE, 7, vis_tex_b);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6, u7);
		}
		cached_sw_set.store(uniform_set, sw_keys, 8);
	}

	SwRasterPushConstant pc = {};
	_store_projection(p_frame.view_proj, pc.view_proj);
	pc.viewport_params[0] = float(p_frame.viewport_size.width);
	pc.viewport_params[1] = float(p_frame.viewport_size.height);
	pc.viewport_params[2] = 1.0f / float(MAX(p_frame.viewport_size.width, 1));
	pc.viewport_params[3] = 1.0f / float(MAX(p_frame.viewport_size.height, 1));
	pc.sw_cluster_count = max_clusters_capacity;

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, sw_raster_pipelines[active]);
	rd->compute_list_bind_uniform_set(cl, uniform_set, 0);
	rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
	rd->compute_list_dispatch_indirect(cl, sw_dispatch_indirect_buffer, 0);
	rd->compute_list_end();
}

void VisbufPass::rasterize_hw(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame) {
	if (!initialized || !use_int64_atomics || p_inputs.visible_cluster_count == 0 || empty_hw_framebuffer.is_null() || p_inputs.material_table_buffer.is_null() || material_table.get_hw_bindless_uniform_set().is_null()) {
		return;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(usc);

	const int active = use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR;
	const RID vis_tex_a = p_render_buffers->get_texture(RB_SCOPE_VISBUF, use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32);
	const RID vis_tex_b = use_int64_atomics ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
	const RID hw_keys[8] = { p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.instance_desc_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, vis_tex_a, vis_tex_b, p_inputs.material_table_buffer };
	RID uniform_set = cached_hw_set.set;
	if (!cached_hw_set.matches(hw_keys, 8, rd)) {
		RID shader = hw_vis_shader.version_get_shader(hw_vis_version, active);
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_inputs.visible_clusters_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_inputs.meshlet_desc_buffer);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.instance_desc_buffer);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.resident_vertex_buffer);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.packed_triangles_buffer);
		if (use_int64_atomics) {
			RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, vis_tex_a);
			RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u7);
		} else {
			RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, vis_tex_a);
			RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, vis_tex_b);
			RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6, u7);
		}
		cached_hw_set.store(uniform_set, hw_keys, 8);
	}

	HwVisPushConstant pc = {};
	_store_projection(p_frame.view_proj, pc.view_proj);
	pc.camera_pos[0] = float(p_frame.camera_position.x);
	pc.camera_pos[1] = float(p_frame.camera_position.y);
	pc.camera_pos[2] = float(p_frame.camera_position.z);
	pc.camera_pos[3] = 0.0f;

	RD::FramebufferFormatID fb_fmt = rd->framebuffer_get_format(empty_hw_framebuffer);
	RID pipeline = hw_vis_pipelines[active].get_render_pipeline(RD::INVALID_ID, fb_fmt);
	ERR_FAIL_COND(pipeline.is_null());

	RD::DrawListID dl = rd->draw_list_begin(empty_hw_framebuffer, RD::DRAW_IGNORE_ALL);
	rd->draw_list_bind_render_pipeline(dl, pipeline);
	rd->draw_list_bind_uniform_set(dl, uniform_set, 0);
	rd->draw_list_bind_uniform_set(dl, material_table.get_hw_bindless_uniform_set(), 1);
	rd->draw_list_set_push_constant(dl, &pc, sizeof(pc));
	if (rd->has_feature(RD::SUPPORTS_DRAW_INDIRECT_COUNT)) {
		rd->draw_list_draw_indirect_count(dl, false, hw_indirect_draws_buffer, 0, hw_draw_count_buffer, 0, p_inputs.visible_cluster_count, 4 * sizeof(uint32_t));
	} else {
		rd->draw_list_draw_indirect(dl, false, hw_indirect_draws_buffer, 0, p_inputs.visible_cluster_count, 4 * sizeof(uint32_t));
	}
	rd->draw_list_end();
}

void VisbufPass::export_depth(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer, const FrameParams &p_frame) {
	if (!initialized || p_render_buffers.is_null() || p_render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED) {
		return;
	}
	RID depth_only_fb = _ensure_depth_export_framebuffer(p_render_buffers);
	if (depth_only_fb.is_null()) {
		return;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(usc);

	const int active = use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR;
	RID vis_tex = p_render_buffers->get_texture(RB_SCOPE_VISBUF, use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32);
	RID export_us = cached_export_set.set;
	if (!cached_export_set.matches(&vis_tex, 1, rd)) {
		RID shader = depth_export_shader.version_get_shader(depth_export_version, active);
		RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, vis_tex);
		export_us = usc->get_cache(shader, 0, u0);
		cached_export_set.store(export_us, &vis_tex, 1);
	}

	DepthExportPushConstant pc = {};
	pc.viewport_size[0] = p_frame.viewport_size.width;
	pc.viewport_size[1] = p_frame.viewport_size.height;
	pc.clear_background = p_frame.clear_background_depth ? 1u : 0u;

	RD::FramebufferFormatID fb_fmt = rd->framebuffer_get_format(depth_only_fb);
	RID pipeline = depth_export_pipelines[active].get_render_pipeline(RD::INVALID_ID, fb_fmt);
	ERR_FAIL_COND(pipeline.is_null());

	RD::DrawListID dl = rd->draw_list_begin(depth_only_fb, RD::DRAW_DEFAULT_ALL);
	rd->draw_list_bind_render_pipeline(dl, pipeline);
	rd->draw_list_bind_uniform_set(dl, export_us, 0);
	rd->draw_list_set_push_constant(dl, &pc, sizeof(pc));
	rd->draw_list_draw(dl, false, 1u, 3u);
	rd->draw_list_end();
	telemetry_depth_exports++;
}
