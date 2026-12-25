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
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_placement_tree.h"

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
	static const bool forced = OS::get_singleton()->has_environment("OPENCW_VISBUF_HYBRID");
	static const bool forced_on = forced && _read_bool_env_or_setting("OPENCW_VISBUF_HYBRID", "rendering/occlusion/visbuf_hybrid", false);
	return forced ? forced_on : GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_hybrid");
}

bool VisbufPass::is_visbuf_sw_raster_enabled() {
	if (!is_visbuf_hybrid_enabled()) {
		return false;
	}
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_SW_RASTER", "rendering/occlusion/visbuf_sw_raster", false);
	return enabled;
}

bool VisbufPass::is_visbuf_mesh_shaders_enabled() {
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_MESH_SHADERS", "rendering/occlusion/visbuf_mesh_shaders", false);
	return enabled;
}

bool VisbufPass::is_mesh_lists_direct_enabled() {
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_MESH_LISTS_DIRECT", "rendering/occlusion/visbuf_mesh_lists_direct", false);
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
	static const bool live_switches = !OS::get_singleton()->get_environment("GARDEN_LIVE_SWITCHES").is_empty();
	if (live_switches) {
		return CLAMP(GLOBAL_GET_CACHED(float, "rendering/occlusion/visbuf_lod_error_px"), 0.0f, 64.0f);
	}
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

bool VisbufPass::is_live_hiz_enabled() {
	static const bool live_switches = !OS::get_singleton()->get_environment("GARDEN_LIVE_SWITCHES").is_empty();
	if (live_switches) {
		return GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_live_hiz");
	}
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_LIVE_HIZ", "rendering/occlusion/visbuf_live_hiz", true);
	return enabled;
}

bool VisbufPass::looks_again_after_nodes() {
	if (!GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_look_again_after_nodes") || !is_live_hiz_enabled()) {
		return false;
	}
	if (singleton && singleton->initialized && !singleton->_use_hw_rop()) {
		WARN_PRINT_ONCE("rendering/occlusion/visbuf_look_again_after_nodes does not work with rendering/occlusion/visbuf_sw_raster. Hidden clusters are looked at again before other objects are drawn.");
	}
	return is_hw_rop_active();
}

bool VisbufPass::is_stats_enabled() {
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_STATS", "rendering/occlusion/visbuf_stats", false);
	return enabled;
}

bool VisbufPass::is_placement_tree_enabled() {
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_PLACEMENT_TREE", "rendering/occlusion/visbuf_placement_tree", false);
	return enabled;
}

bool VisbufPass::packs_small_batches() {
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_PACK_SMALL_BATCHES", "rendering/occlusion/visbuf_pack_small_batches", false);
	return enabled;
}

bool VisbufPass::is_compact_geometry_enabled() {
	static const bool enabled = _read_bool_env_or_setting("OPENCW_VISBUF_COMPACT_GEOMETRY", "rendering/occlusion/visbuf_compact_geometry", false);
	return enabled;
}

String VisbufPass::get_geometry_defines() {
	return is_compact_geometry_enabled() ? "\n#define VGEO_COMPACT_GEOMETRY\n" : "";
}

String VisbufPass::get_raster_defines() {
	static_assert(VisbufMaterialTable::MAX_MATERIALS <= 1u << 14u);
	static const bool packs_cut_out = GLOBAL_GET("rendering/occlusion/visbuf_pack_cut_out_inputs");
	return get_geometry_defines() + (packs_cut_out ? "\n#define PACK_CUT_OUT\n" : "");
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
	if (is_placement_tree_enabled() && RD::get_singleton()) {
		placement_tree = memnew(VisbufPlacementTree);
	}
}

VisbufPass::~VisbufPass() {
	if (placement_tree) {
		memdelete(placement_tree);
		placement_tree = nullptr;
	}
	cleanup();
}

void VisbufPass::_init_compute_shaders() {
	RD *rd = RD::get_singleton();

	const bool counts_together = (rd->limit_get(RD::LIMIT_SUBGROUP_IN_SHADERS) & RD::SHADER_STAGE_COMPUTE_BIT) != 0u && (rd->limit_get(RD::LIMIT_SUBGROUP_OPERATIONS) & RD::SUBGROUP_BALLOT_BIT) != 0u;
	Vector<String> classify_steps;
	classify_steps.push_back("\n#define STEP_OBJECTS\n");
	classify_steps.push_back("\n#define STEP_PIECES\n");
	classify_steps.push_back("\n#define STEP_CLUSTERS\n");
	classify_shader.initialize(classify_steps, get_geometry_defines() + (_use_hw_rop() ? "" : "\n#define USE_SW_QUEUE\n") + (packs_small_batches() ? "\n#define USE_PACKED_BATCHES\n" : "") + (mesh_lists_ready ? "\n#define USE_MESH_LISTS\n" : "") + (counts_together ? "\n#define USE_SUBGROUPS\n" : ""));
	classify_version = classify_shader.version_create();
	for (int step = 0; step < STEP_MAX; step++) {
		classify_pipelines[step] = rd->compute_pipeline_create(classify_shader.version_get_shader(classify_version, step));
	}

	bin_shader.initialize({ "\n#define STEP_PREPARE\n", "\n#define STEP_COUNT\n", "\n#define STEP_OFFSETS\n", "\n#define STEP_SORT\n" }, get_geometry_defines());
	bin_version = bin_shader.version_create();

	draw_lists_shader.initialize({ "\n#define STEP_OFFSETS\n", "\n" });
	draw_lists_version = draw_lists_shader.version_create();
	for (int step = 0; step < 2; step++) {
		draw_lists_pipelines[step] = rd->compute_pipeline_create(draw_lists_shader.version_get_shader(draw_lists_version, step));
	}

	Vector<String> atomic_modes;
	atomic_modes.push_back("\n");
	atomic_modes.push_back("\n#define USE_INT64_ATOMIC\n");

	use_radiance_octmap_array = RendererSceneRenderRD::get_singleton() && RendererSceneRenderRD::get_singleton()->is_using_radiance_octmap_array();
	String oct_define = use_radiance_octmap_array ? "\n#define USE_RADIANCE_OCTMAP_ARRAY\n" : "\n";
#ifdef REAL_T_IS_DOUBLE
	oct_define += "#define USE_DOUBLE_PRECISION\n";
#endif
	Vector<String> resolve_modes;
	resolve_modes.push_back(oct_define);
	resolve_modes.push_back(oct_define + "#define USE_INT64_ATOMIC\n");
	resolve_modes.push_back(oct_define + "#define USE_HW_ROP\n");

	sw_raster_shader.initialize(atomic_modes, get_geometry_defines());
	material_resolve_shader.initialize(resolve_modes, get_geometry_defines() + (RenderSceneBuffersRD::get_temporal_metadata() ? "\n#define TEMPORAL_METADATA\n" : "") + (GLOBAL_GET("rendering/occlusion/visbuf_resolve_read_material_late") ? "\n#define READ_MATERIAL_LATE\n" : ""));

	if (!use_int64_atomics) {
		sw_raster_shader.set_variant_enabled(ATOMIC_VARIANT_R64, false);
		material_resolve_shader.set_variant_enabled(ATOMIC_VARIANT_R64, false);
	}

	sw_raster_version = sw_raster_shader.version_create();
	material_resolve_version = material_resolve_shader.version_create();

	const int active = _active_variant();
	if (!_use_hw_rop()) {
		sw_raster_pipelines[active] = rd->compute_pipeline_create(sw_raster_shader.version_get_shader(sw_raster_version, active));
	}
	material_resolve_pipelines[active] = rd->compute_pipeline_create(material_resolve_shader.version_get_shader(material_resolve_version, active));
	material_resolve_variants.set_creation_object_and_function(this, &VisbufPass::_create_resolve_variant);

	Vector<String> mirror_modes;
	mirror_modes.push_back("\n");
	mirror_add_shader.initialize(mirror_modes);
	mirror_add_version = mirror_add_shader.version_create();
	mirror_add_pipeline = rd->compute_pipeline_create(mirror_add_shader.version_get_shader(mirror_add_version, 0));
}

void VisbufPass::_create_resolve_variant(ResolveVariantKey p_key) {
	Vector<RD::PipelineSpecializationConstant> constants;
	RD::PipelineSpecializationConstant constant;
	constant.type = RD::PIPELINE_SPECIALIZATION_CONSTANT_TYPE_INT;
	const uint32_t values[2] = { p_key.known_switches, p_key.switches };
	for (int i = 0; i < 2; i++) {
		constant.constant_id = i;
		constant.int_value = values[i];
		constants.push_back(constant);
	}
	if (p_key.knows_numbers) {
		const uint32_t numbers[3] = { p_key.shader_choices, p_key.effects, p_key.light_facts };
		for (int i = 0; i < 3; i++) {
			constant.constant_id = 3 + i;
			constant.int_value = numbers[i];
			constants.push_back(constant);
		}
		constant.type = RD::PIPELINE_SPECIALIZATION_CONSTANT_TYPE_BOOL;
		constant.constant_id = 2;
		constant.int_value = 0;
		constant.bool_value = true;
		constants.push_back(constant);
	}
	const RID pipeline = RD::get_singleton()->compute_pipeline_create(p_key.shader, constants);
	if (pipeline.is_valid()) {
		material_resolve_variants.add_compiled_pipeline(p_key.hash(), pipeline);
	}
}

void VisbufPass::_init_graphics_shaders() {
	Vector<String> atomic_modes;
	atomic_modes.push_back("\n");
	atomic_modes.push_back("\n#define USE_INT64_ATOMIC\n");

	Vector<String> hw_modes = atomic_modes;
	hw_modes.push_back("\n#define USE_HW_ROP\n");
	hw_modes.push_back("\n#define USE_HW_ROP\n#define USE_HW_ROP_OPAQUE\n");

	hw_vis_shader.initialize(hw_modes, get_raster_defines());
	depth_export_shader.initialize(atomic_modes);

	if (!use_int64_atomics) {
		hw_vis_shader.set_variant_enabled(ATOMIC_VARIANT_R64, false);
		depth_export_shader.set_variant_enabled(ATOMIC_VARIANT_R64, false);
	}

	hw_vis_version = hw_vis_shader.version_create();
	depth_export_version = depth_export_shader.version_create();

	const int active = _active_variant();

	RD::PipelineRasterizationState hw_raster_state;
	hw_raster_state.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;

	RD::PipelineDepthStencilState hw_depth_state;
	if (_use_hw_rop()) {
		hw_depth_state.enable_depth_test = true;
		hw_depth_state.enable_depth_write = true;
		hw_depth_state.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;
	} else {
		hw_depth_state.enable_depth_test = false;
		hw_depth_state.enable_depth_write = false;
	}

	for (int two_sided = 0; two_sided < 2; two_sided++) {
		hw_raster_state.cull_mode = two_sided ? RD::POLYGON_CULL_DISABLED : RD::POLYGON_CULL_BACK;
		hw_vis_pipelines[two_sided].setup(
				hw_vis_shader.version_get_shader(hw_vis_version, active),
				RD::RENDER_PRIMITIVE_TRIANGLES,
				hw_raster_state,
				RD::PipelineMultisampleState(),
				hw_depth_state,
				RD::PipelineColorBlendState::create_disabled(_use_hw_rop() ? 1 : 0),
				0);
		if (_use_hw_rop()) {
			hw_vis_opaque_pipelines[two_sided].setup(
					hw_vis_shader.version_get_shader(hw_vis_version, ATOMIC_VARIANT_MAX),
					RD::RENDER_PRIMITIVE_TRIANGLES,
					hw_raster_state,
					RD::PipelineMultisampleState(),
					hw_depth_state,
					RD::PipelineColorBlendState::create_disabled(1),
					0);
		}
	}

	if (!_use_hw_rop()) {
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
}

void VisbufPass::initialize() {
	if (initialized) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	use_int64_atomics = _probe_int64_image_atomics();
	if (!use_int64_atomics && is_visbuf_sw_raster_enabled()) {
		WARN_PRINT("The device has no 64 bit image atomics, which rendering/occlusion/visbuf_sw_raster needs. All clusters are drawn by the rasterizer of the device.");
	}
	_init_mesh_shaders();
	_init_compute_shaders();
	_init_graphics_shaders();

	resolve_frame_ubo = rd->uniform_buffer_create(sizeof(ResolveFrameUBO));
	own_light_ubo = rd->uniform_buffer_create(sizeof(OwnLightUBO));
	own_surface_ubo = rd->uniform_buffer_create(sizeof(OwnSurfaceUBO));
	for (RID &ubo : classify_hiz_ubo) {
		ubo = rd->uniform_buffer_create(sizeof(ClassifyHizUBO));
	}
	view_ubo = rd->uniform_buffer_create(sizeof(PictureViewGpu));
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
	RD::TextureFormat tf_velocity = tf_rgba8;
	tf_velocity.format = RenderSceneBuffersRD::get_velocity_format();
	dummy_velocity_tex = rd->texture_create(tf_velocity, RD::TextureView());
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
	_ensure_cluster_buffers();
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
		&draw_lists_buffer,
		&draw_slots_buffer,
		&draw_lists_dispatch_buffer,
		&hw_draw_count_buffer,
		&resolve_frame_ubo,
		&own_light_ubo,
		&own_surface_ubo,
		&classify_hiz_ubo[0],
		&classify_hiz_ubo[1],
		&view_ubo,
		&pieces_buffer,
		&pieces_dispatch_buffer[0],
		&pieces_dispatch_buffer[1],
		&hidden_objects_buffer,
		&hidden_objects_dispatch_buffer,
		&hidden_clusters_buffer,
		&hidden_clusters_dispatch_buffer,
		&live_clusters_buffer,
		&batches_buffer,
		&batch_order_buffer,
		&sorted_clusters_buffer,
		&bin_draws_buffer,
		&bin_dispatch_buffer,
		&placements_buffer,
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
	if (dummy_feedback_buffer.is_valid()) {
		rd->free_rid(dummy_feedback_buffer);
		dummy_feedback_buffer = RID();
	}
	if (dummy_rg16f_tex.is_valid()) {
		rd->free_rid(dummy_rg16f_tex);
		dummy_rg16f_tex = RID();
	}
	if (dummy_velocity_tex.is_valid()) {
		rd->free_rid(dummy_velocity_tex);
		dummy_velocity_tex = RID();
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
	if (hw_rop_framebuffer.is_valid()) {
		if (rd->framebuffer_is_valid(hw_rop_framebuffer)) {
			rd->free_rid(hw_rop_framebuffer);
		}
		hw_rop_framebuffer = RID();
	}
	hw_rop_payload_texture = RID();
	hw_rop_depth_texture = RID();
	for (int step = 0; step < STEP_MAX; step++) {
		cached_classify_set[step][0].reset();
		cached_classify_set[step][1].reset();
	}
	for (CachedPassSet &cached_set : cached_bin_sets) {
		cached_set.reset();
	}
	for (CachedPassSet &cached_set : cached_draw_lists_sets) {
		cached_set.reset();
	}
	cached_draw_set.reset();
	batches_capacity = 0;
	batch_order_capacity = 0;
	placements_capacity = 0;
	cached_sw_set.reset();
	cached_hw_set.reset();
	cached_hw_opaque_set.reset();
	cached_export_set.reset();
	cached_resolve_set.reset();
	cached_normals_set.reset();
	max_clusters_capacity = 0;
	allocated_tile_grid = Size2i();
	empty_hw_fb_size = Size2i();
}

void VisbufPass::cleanup() {
	if (!initialized) {
		return;
	}
	_free_work_buffers();
	_free_mesh_shaders();
	material_table.cleanup();
	pending_batches.clear();
	pending_bin_draws.clear();
	pending_surface_count = 0;
	pending_least_drawn = 0;
	draws_kept = false;
	live_depth_ready = false;

	for (int i = 0; i < ATOMIC_VARIANT_MAX; i++) {
		depth_export_pipelines[i].clear();
		sw_raster_pipelines[i] = RID();
		material_resolve_pipelines[i] = RID();
	}
	for (int i = 0; i < 2; i++) {
		hw_vis_pipelines[i].clear();
		hw_vis_opaque_pipelines[i].clear();
		draw_lists_pipelines[i] = RID();
	}
	for (RID &pipeline : classify_pipelines) {
		pipeline = RID();
	}
	for (RID &pipeline : bin_pipelines) {
		pipeline = RID();
	}

	if (classify_version.is_valid()) {
		classify_shader.version_free(classify_version);
		classify_version = RID();
	}
	if (bin_version.is_valid()) {
		bin_shader.version_free(bin_version);
		bin_version = RID();
	}
	if (draw_lists_version.is_valid()) {
		draw_lists_shader.version_free(draw_lists_version);
		draw_lists_version = RID();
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
	if (mirror_add_version.is_valid()) {
		mirror_add_shader.version_free(mirror_add_version);
		mirror_add_version = RID();
		mirror_add_pipeline = RID();
	}
	material_resolve_variants.clear_pipelines();
	if (material_resolve_version.is_valid()) {
		material_resolve_shader.version_free(material_resolve_version);
		material_resolve_version = RID();
	}
	initialized = false;
}

void VisbufPass::_ensure_cluster_buffers() {
	if (max_clusters_capacity > 0) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	const uint32_t dispatch_args_size = 4u * sizeof(uint32_t);
	if (!_use_hw_rop()) {
		sw_cluster_queue_buffer = rd->storage_buffer_create((MAX_LIVE_CLUSTERS + 1u) * sizeof(uint32_t));
	} else {
		sw_cluster_queue_buffer = rd->storage_buffer_create(sizeof(uint32_t));
	}
	sw_dispatch_indirect_buffer = rd->storage_buffer_create(dispatch_args_size, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	draw_lists_buffer = rd->storage_buffer_create(DRAW_LISTS_HEADER + 2 * DRAW_LISTS * HW_DRAW_STRIDE, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	draw_lists_dispatch_buffer = rd->storage_buffer_create(dispatch_args_size, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	draw_slots_buffer = rd->storage_buffer_create((mesh_lists_ready ? 4u : 1u) * MAX_LIVE_CLUSTERS * sizeof(uint32_t));
	hw_draw_count_buffer = rd->storage_buffer_create(_get_counters_size(), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	live_clusters_buffer = rd->storage_buffer_create(MAX_LIVE_CLUSTERS * sizeof(ClusterRefGpu));
	pieces_buffer = rd->storage_buffer_create(2 * MAX_PIECES * sizeof(ClusterRefGpu));
	hidden_objects_buffer = rd->storage_buffer_create(MAX_LIVE_CLUSTERS * (is_placement_tree_enabled() ? 4 : 2) * sizeof(uint32_t));
	hidden_clusters_buffer = rd->storage_buffer_create(MAX_LIVE_CLUSTERS * sizeof(ClusterRefGpu));
	for (RID *args : { &pieces_dispatch_buffer[0], &pieces_dispatch_buffer[1], &hidden_objects_dispatch_buffer, &hidden_clusters_dispatch_buffer }) {
		*args = rd->storage_buffer_create(dispatch_args_size, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	}
	max_clusters_capacity = MAX_LIVE_CLUSTERS;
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
		print_line(vformat("VGEO_VISBUF_TELEMETRY active=1 atomic64=%d sw_raster=%d size=%dx%d frames=%d live_surf=%d live_clusters=%d live_mats=%d bindless=%d sun_e=%.3f amb=%.3f sh_en=%.0f sh_op=%.2f splits=%.0f/%.0f/%.0f/%.0f far=%d depth_exports=%d textures=%d streamed=%d rejected=%d/%d/%d/%d/%d",
				use_int64_atomics ? 1 : 0,
				_use_hw_rop() ? 0 : 1,
				p_viewport_size.width,
				p_viewport_size.height,
				int64_t(telemetry_frames),
				int64_t(pending_surface_count),
				int64_t(_get_listed_clusters()),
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
				int64_t(telemetry_depth_exports),
				material_table.get_texture_count(),
				material_table.get_feedback_buffer().is_valid() ? 1 : 0,
				material_table.get_reject_count(VisbufMaterialTable::REJECT_UNSUPPORTED),
				material_table.get_reject_count(VisbufMaterialTable::REJECT_TEXTURE_NOT_READY),
				material_table.get_reject_count(VisbufMaterialTable::REJECT_OPACITY_RANGE),
				material_table.get_reject_count(VisbufMaterialTable::REJECT_BASE_WEIGHT_TEXTURE),
				material_table.get_reject_count(VisbufMaterialTable::REJECT_TABLE_FULL)));
	}
}

bool VisbufPass::ensure_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, const Size2i &p_viewport_size) {
	ERR_FAIL_COND_V(p_render_buffers.is_null(), false);
	ERR_FAIL_COND_V(p_viewport_size.width <= 0 || p_viewport_size.height <= 0, false);

	if (!initialized) {
		initialize();
	}

	const StringName primary_name = _use_hw_rop() ? RB_VISBUF_PAYLOAD32 : (use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32);
	bool needs_alloc = !p_render_buffers->has_texture(RB_SCOPE_VISBUF, primary_name);
	if (!needs_alloc) {
		Size2i cur_size = p_render_buffers->get_texture_slice_size(RB_SCOPE_VISBUF, primary_name, 0);
		needs_alloc = (cur_size != p_viewport_size);
	}

	if (needs_alloc) {
		p_render_buffers->clear_context(RB_SCOPE_VISBUF);
		if (_use_hw_rop()) {
			const uint32_t rop_usage = RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
			p_render_buffers->create_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32, RD::DATA_FORMAT_R32_UINT, rop_usage, RD::TEXTURE_SAMPLES_1, p_viewport_size, 1, 1);
		} else if (use_int64_atomics) {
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

	allocated_tile_grid = Size2i((p_viewport_size.width + int(TILE_SIZE) - 1) / int(TILE_SIZE),
			(p_viewport_size.height + int(TILE_SIZE) - 1) / int(TILE_SIZE));
	if (!_use_hw_rop()) {
		_ensure_empty_hw_framebuffer(p_viewport_size);
	}
	return true;
}

void VisbufPass::clear_visbuf(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (_use_hw_rop()) {
		return;
	}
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

void VisbufPass::_reset_sw_queue() {
	if (_use_hw_rop()) {
		return;
	}
	RD *rd = RD::get_singleton();
	const uint32_t sw_init[4] = { 64u, 0u, 1u, 0u };
	rd->buffer_update(sw_dispatch_indirect_buffer, 0, sizeof(sw_init), sw_init);
	rd->buffer_clear(sw_cluster_queue_buffer, 0, sizeof(uint32_t));
}

void VisbufPass::_reset_indirect_counters() {
	RD *rd = RD::get_singleton();
	const uint32_t one_row[4] = { 0u, 1u, 1u, 0u };
	rd->buffer_update(hidden_objects_dispatch_buffer, 0, sizeof(one_row), one_row);
	rd->buffer_update(hidden_clusters_dispatch_buffer, 0, sizeof(one_row), one_row);
	const uint32_t rows_of_64[4] = { 64u, 0u, 1u, 0u };
	rd->buffer_update(pieces_dispatch_buffer[0], 0, sizeof(rows_of_64), rows_of_64);
	rd->buffer_update(pieces_dispatch_buffer[1], 0, sizeof(rows_of_64), rows_of_64);
	rd->buffer_clear(hw_draw_count_buffer, 0, _get_counters_size());
	uint32_t lists[DRAW_LISTS_HEADER / sizeof(uint32_t) + 2 * DRAW_LISTS * 4u] = {};
	for (uint32_t i = 0; i < 2 * DRAW_LISTS; i++) {
		lists[DRAW_LISTS_HEADER / sizeof(uint32_t) + i * 4u] = (i % DRAW_SIZE_CLASSES + 1u) * DRAW_TRIANGLE_STEP * 3u;
		if (mesh_lists_used) {
			lists[DRAW_LISTS_HEADER / sizeof(uint32_t) + i * 4u + 3u] = i % DRAW_LISTS / DRAW_KIND_LISTS * max_clusters_capacity;
		}
	}
	rd->buffer_update(draw_lists_buffer, 0, sizeof(lists), lists);
	if (mesh_lists_used) {
		uint32_t dispatches[8u * 4u];
		for (uint32_t i = 0; i < 8u * 4u; i++) {
			dispatches[i] = rows_of_64[i % 4u];
		}
		rd->buffer_update(mesh_draw_args_buffer, 0, sizeof(dispatches), dispatches);
	}
}

void VisbufPass::_print_cluster_materials(uint32_t p_count) {
	const uint32_t count = MIN(p_count, MAX_LIVE_CLUSTERS);
	if (count == 0) {
		return;
	}
	const Vector<uint8_t> raw = RD::get_singleton()->buffer_get_data(live_clusters_buffer, 0, count * sizeof(ClusterRefGpu));
	if (raw.size() < int(count * sizeof(ClusterRefGpu))) {
		return;
	}
	struct Entry {
		uint32_t material = 0;
		uint32_t clusters = 0;
		uint32_t cut_out = 0;
		uint32_t fading = 0;
		bool operator<(const Entry &p_other) const { return clusters > p_other.clusters; }
	};
	HashMap<uint32_t, Entry> found;
	const uint32_t *words = reinterpret_cast<const uint32_t *>(raw.ptr());
	const uint32_t step = sizeof(ClusterRefGpu) / sizeof(uint32_t);
	for (uint32_t i = 0; i < count; i++) {
		const uint32_t flags = words[i * step + 2u];
		Entry &entry = found[words[i * step + 3u]];
		entry.material = words[i * step + 3u];
		entry.clusters++;
		entry.cut_out += (flags & 2u) ? 1u : 0u;
		entry.fading += ((flags >> 8u) & 0xFFFFu) < 65469u ? 1u : 0u;
	}
	LocalVector<Entry> entries;
	for (const KeyValue<uint32_t, Entry> &E : found) {
		entries.push_back(E.value);
	}
	entries.sort();
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	for (const Entry &entry : entries) {
		const RID material = material_table.get_material_rid(entry.material);
		const Variant texture = material.is_valid() ? material_storage->material_get_param(material, "base_color_opacity_texture") : Variant();
		const bool has_picture = texture.get_type() == Variant::RID && texture_storage->owns_texture(texture);
		print_line(vformat("[GARDEN_CLUSTER_MATERIAL] clusters=%d cut_out=%d fading=%d id=%d format=%s threshold=%s texture=%s", entry.clusters, entry.cut_out, entry.fading, entry.material, has_picture ? Image::get_format_name(texture_storage->texture_get_format(texture)) : String("none"),
				material.is_valid() ? String(material_storage->material_get_param(material, "alpha_scissor_threshold")) : String(), has_picture ? texture_storage->texture_get_path(texture) : String("none")));
	}
}

void VisbufPass::_print_last_stats() {
	Vector<uint8_t> raw = RD::get_singleton()->buffer_get_data(hw_draw_count_buffer, 0, _get_counters_size());
	VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists();
	if (raw.size() < int(_get_counters_size()) || !pool) {
		return;
	}
	const uint32_t *st = reinterpret_cast<const uint32_t *>(raw.ptr());
	uint32_t surfaces = 0;
	uint32_t stuck_surfaces = 0;
	uint64_t full_tris = 0;
	uint64_t root_tris = 0;
	pool->get_dag_stats(surfaces, stuck_surfaces, full_tris, root_tris);
	print_line(vformat("[GARDEN_VGEO_TREES] build_ms=%.1f surfaces_built=%d from_pack=%d unfit=%d stuck=%d full_tris=%d root_tris=%d surfaces_held=%d surfaces_shared=%d no_room=%d clusters=%d full_detail_clusters=%d used_mb=%.1f gpu_mb=%.1f holes=%d lod_error_px=%.2f %s",
			pool->get_dag_build_usec() / 1000.0, surfaces, pool->get_saved_tree_count(), pool->get_unfit_tree_count(), stuck_surfaces, full_tris, root_tris, pool->get_surface_count(), pool->get_shared_surface_count(), pool->get_refused_surface_count(), pool->get_meshlet_count(), pool->get_dag_full_detail_clusters(),
			pool->get_used_bytes() / 1048576.0, pool->get_gpu_bytes() / 1048576.0, pool->get_hole_count(), get_lod_error_px(), pool->describe_open_jobs()));
	print_line(vformat("[GARDEN_VGEO_STATS] objects=%d objects_out_of_view=%d objects_hidden=%d objects_looked_again=%d tested=%d out_of_view=%d hidden=%d looked_again=%d drawn=%d tris=%d opaque=%d+%d alpha=%d+%d pieces=%d+%d refused=%d without_piece=%d batches=%d placements=%d placements_written=%d listed=%d kept=%d kept_slots=%d mesh_shaders=%d",
			st[9], st[10], st[11], st[7], st[12], st[13], st[14], st[8], st[15], st[16], st[0], st[1], st[2], st[3], st[5], st[6], st[17], st[18],
			pending_batches.size(), placement_ranges.get_used(), placements_written, _get_listed_clusters(), draws_kept ? kept_count : 0u, kept_batches.size(), mesh_shaders_ready ? 1 : 0));
	static const bool lists_materials = !OS::get_singleton()->get_environment("GARDEN_CLUSTER_MATERIALS").is_empty();
	if (lists_materials) {
		_print_cluster_materials(st[4]);
	}
	if (is_compact_geometry_enabled()) {
		print_line(vformat("[GARDEN_VGEO_CONES] faces_away=%d", st[20]));
	}
	if (packs_small_batches()) {
		uint32_t groups = 0;
		for (uint32_t i = 0; i < BATCH_ORDERS; i++) {
			groups += ((batch_orders[i].count << (i * BATCH_ORDER_COPY_BITS)) + 63u) / 64u;
		}
		print_line(vformat("[GARDEN_VGEO_PACKED] one_copy=%d up_to_4=%d up_to_16=%d up_to_64=%d groups=%d", batch_orders[0].count, batch_orders[1].count, batch_orders[2].count, batch_orders[3].count, groups));
	}
	if (mesh_lists_ready) {
		print_line(vformat("[GARDEN_VGEO_MESH_LISTS] direct=%d", mesh_lists_used ? 1 : 0));
	}
	if (placement_tree) {
		placement_tree->print_stats();
	}
	if (pending_bin_draws.is_empty() || bin_draws_buffer.is_null()) {
		return;
	}
	raw = RD::get_singleton()->buffer_get_data(bin_draws_buffer, 0, pending_bin_draws.size() * sizeof(BinDrawGpu));
	const BinDrawGpu *draws = reinterpret_cast<const BinDrawGpu *>(raw.ptr());
	uint32_t used_draws = 0;
	uint32_t used_bins = 0;
	for (uint32_t bin = 0; bin < raw.size() / (BIN_SIZE_CLASSES * sizeof(BinDrawGpu)); bin++) {
		uint32_t used = 0;
		for (uint32_t i = 0; i < BIN_SIZE_CLASSES; i++) {
			used += draws[bin * BIN_SIZE_CLASSES + i].instance_count > 0u ? 1u : 0u;
		}
		used_draws += used;
		used_bins += used > 0u ? 1u : 0u;
	}
	print_line(vformat("[GARDEN_VGEO_BINS] materials=%d with_clusters=%d draws=%d with_clusters=%d order_rebuilds=%d", pending_bin_draws.size() / BIN_SIZE_CLASSES, used_bins, pending_bin_draws.size(), used_draws, bin_order_rebuilds));
	bin_order_rebuilds = 0;
}

void VisbufPass::_use_drawn_count(const Vector<uint8_t> &p_data) {
	if (!singleton || p_data.size() < int(sizeof(uint32_t))) {
		return;
	}
	const uint32_t wanted = *reinterpret_cast<const uint32_t *>(p_data.ptr());
	float &scale = singleton->crowd_error_scale;
	if (wanted > MAX_LIVE_CLUSTERS / 4u * 3u) {
		scale = MIN(scale * MAX(1.05f, float(wanted) / float(MAX_LIVE_CLUSTERS)), 64.0f);
		print_verbose(vformat("[GARDEN_VGEO_CROWDED] wanted=%d limit=%d error_scale=%.2f", wanted, MAX_LIVE_CLUSTERS, scale));
	} else if (wanted < MAX_LIVE_CLUSTERS / 2u) {
		scale = MAX(scale * 0.95f, 1.0f);
	}
}

void VisbufPass::_coarsen_when_crowded() {
	const bool may_crowd = _get_listed_clusters() > MAX_LIVE_CLUSTERS && get_lod_error_px() > 0.0f;
	if (!may_crowd) {
		crowd_error_scale = MAX(crowd_error_scale * 0.99f, 1.0f);
	} else if ((crowd_check_frame++ % 4u) == 0u) {
		RD::get_singleton()->buffer_get_data_async(hw_draw_count_buffer, callable_mp_static(&VisbufPass::_use_drawn_count), 4 * sizeof(uint32_t), sizeof(uint32_t));
	}
}

static void _store_frustum_planes(const Projection &p_view_proj, float r_planes[6][4]) {
	auto row = [&](int p_row) { return Vector4(p_view_proj.columns[0][p_row], p_view_proj.columns[1][p_row], p_view_proj.columns[2][p_row], p_view_proj.columns[3][p_row]); };
	const Vector4 planes[6] = { row(3) + row(0), row(3) - row(0), row(3) + row(1), row(3) - row(1), row(2), row(3) - row(2) };
	for (int i = 0; i < 6; i++) {
		const real_t length = Vector3(planes[i].x, planes[i].y, planes[i].z).length();
		const Vector4 plane = length > 1e-6 ? planes[i] / length : Vector4(0, 0, 0, 1);
		for (int k = 0; k < 4; k++) {
			r_planes[i][k] = plane[k];
		}
	}
}

void VisbufPass::_add_classify_step(RD::ComputeListID p_list, const SceneInputs &p_inputs, const FrameParams &p_frame, ClassifyStep p_step, bool p_second_look, const ClassifyPushConstant &p_push_constant) {
	RD *rd = RD::get_singleton();
	const RID pyramid = p_frame.hiz_mipmaps > 0 ? p_frame.hiz_texture : dummy_rg16f_tex;
	const RID keys[6] = { p_inputs.meshlet_desc_buffer, p_inputs.placements_buffer, p_inputs.batches_buffer, pyramid, p_inputs.visible_clusters_buffer, batch_order_buffer };
	CachedPassSet &cached_set = cached_classify_set[p_step][p_second_look];
	if (!cached_set.matches(keys, 6, rd)) {
		LocalVector<RD::Uniform> uniforms;
		auto add_buffer = [&](int p_binding, RID p_buffer) { uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, p_buffer)); };
		add_buffer(0, p_inputs.visible_clusters_buffer);
		add_buffer(1, p_inputs.meshlet_desc_buffer);
		add_buffer(2, p_inputs.placements_buffer);
		add_buffer(3, sw_cluster_queue_buffer);
		add_buffer(4, sw_dispatch_indirect_buffer);
		add_buffer(5, draw_lists_buffer);
		add_buffer(6, hw_draw_count_buffer);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, nearest_hiz_sampler, pyramid));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, classify_hiz_ubo[p_second_look]));
		add_buffer(9, p_inputs.batches_buffer);
		add_buffer(11, hidden_clusters_buffer);
		add_buffer(12, pieces_dispatch_buffer[p_second_look]);
		add_buffer(13, p_second_look ? sw_dispatch_indirect_buffer : hidden_clusters_dispatch_buffer);
		add_buffer(14, pieces_buffer);
		add_buffer(15, hidden_objects_buffer);
		add_buffer(16, p_second_look ? sw_dispatch_indirect_buffer : hidden_objects_dispatch_buffer);
		if (mesh_lists_ready) {
			add_buffer(10, mesh_draw_args_buffer);
			add_buffer(17, draw_slots_buffer);
		}
		if (packs_small_batches()) {
			add_buffer(18, batch_order_buffer);
		}
		RID shader = classify_shader.version_get_shader(classify_version, p_step);
		cached_set.store(UniformSetCacheRD::get_singleton()->get_cache_vec(shader, 0, uniforms), keys, 6);
	}
	rd->compute_list_bind_compute_pipeline(p_list, classify_pipelines[p_step]);
	rd->compute_list_bind_uniform_set(p_list, cached_set.set, 0);
	rd->compute_list_set_push_constant(p_list, &p_push_constant, sizeof(p_push_constant));
	if (p_step == STEP_PIECES) {
		rd->compute_list_dispatch_indirect(p_list, pieces_dispatch_buffer[p_second_look], 0);
	} else if (p_step == STEP_CLUSTERS) {
		rd->compute_list_dispatch_indirect(p_list, hidden_clusters_dispatch_buffer, 0);
	} else if (p_second_look) {
		rd->compute_list_dispatch_indirect(p_list, hidden_objects_dispatch_buffer, 0);
	} else if (p_push_constant.flags & CLASSIFY_LISTED_COPIES) {
		rd->compute_list_dispatch_indirect(p_list, placement_tree->get_listed_dispatch_buffer(), 0);
	} else if (packs_small_batches()) {
		ClassifyPushConstant push_constant = p_push_constant;
		for (uint32_t i = 0; i < BATCH_ORDERS; i++) {
			if (batch_orders[i].count == 0u) {
				continue;
			}
			push_constant.first_batch = batch_orders[i].first;
			push_constant.batch_count = batch_orders[i].count;
			push_constant.copy_bits = i * BATCH_ORDER_COPY_BITS;
			rd->compute_list_set_push_constant(p_list, &push_constant, sizeof(push_constant));
			rd->compute_list_dispatch(p_list, ((push_constant.batch_count << push_constant.copy_bits) + 63u) / 64u, 1u, 1u);
		}
	} else {
		rd->compute_list_dispatch(p_list, 64u, (p_inputs.batch_count + 63u) / 64u, 1u);
	}
}

void VisbufPass::_run_classify_step(const SceneInputs &p_inputs, const FrameParams &p_frame, ClassifyStep p_step, bool p_second_look, const ClassifyPushConstant &p_push_constant) {
	const RD::ComputeListID list = RD::get_singleton()->compute_list_begin();
	_add_classify_step(list, p_inputs, p_frame, p_step, p_second_look, p_push_constant);
	RD::get_singleton()->compute_list_end();
}

void VisbufPass::classify_clusters(const SceneInputs &p_inputs, const FrameParams &p_frame, bool p_second_look) {
	if (!initialized || (p_inputs.batch_count == 0 && !p_inputs.uses_placement_tree)) {
		return;
	}
	RD *rd = RD::get_singleton();
	const bool near_first = GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_near_first");
	static bool collects_stats = false;
	if (!p_second_look) {
		mesh_lists_used = mesh_lists_ready && mesh_shaders_ready && !near_first;
		static uint64_t last_stats_usec = 0;
		if (collects_stats) {
			_print_last_stats();
			collects_stats = false;
		}
		if (unlikely(is_stats_enabled()) && OS::get_singleton()->get_ticks_usec() - last_stats_usec >= 1000000u) {
			last_stats_usec = OS::get_singleton()->get_ticks_usec();
			collects_stats = true;
		}
		_coarsen_when_crowded();
		_reset_indirect_counters();
	}
	_reset_sw_queue();

	ClassifyHizUBO hiz_ubo = {};
	_store_projection(p_frame.hiz_view_proj, hiz_ubo.view_proj);
	hiz_ubo.size_mips[0] = float(MAX(p_frame.hiz_size.width, 1));
	hiz_ubo.size_mips[1] = float(MAX(p_frame.hiz_size.height, 1));
	hiz_ubo.size_mips[2] = float(p_frame.hiz_mipmaps);
	hiz_ubo.size_mips[3] = float(p_frame.hiz_first_mip);
	_store_frustum_planes(p_frame.view_proj, hiz_ubo.frustum);
	rd->buffer_update(classify_hiz_ubo[p_second_look], 0, sizeof(hiz_ubo), &hiz_ubo);

	ClassifyPushConstant pc = {};
	_store_projection(p_frame.view_proj, pc.view_proj);
	pc.viewport_and_thresh[0] = float(p_frame.viewport_size.width);
	pc.viewport_and_thresh[1] = float(p_frame.viewport_size.height);
	pc.viewport_and_thresh[2] = get_sw_threshold_px();
	pc.viewport_and_thresh[3] = p_frame.proj_scale_y;
	pc.camera_pos[0] = float(p_frame.camera_position.x);
	pc.camera_pos[1] = float(p_frame.camera_position.y);
	pc.camera_pos[2] = float(p_frame.camera_position.z);
	pc.camera_pos[3] = get_lod_error_px() * crowd_error_scale;
	pc.first_batch = p_inputs.first_batch;
	pc.batch_count = p_inputs.batch_count;
	pc.max_pieces = MAX_PIECES;
	pc.max_clusters = max_clusters_capacity;
	pc.smallest_object_px = p_frame.projection.is_orthogonal() ? 0.0f : MAX(GLOBAL_GET_CACHED(float, "rendering/occlusion/visbuf_smallest_object_px"), 0.0f);
	pc.flags = (_use_hw_rop() ? 4u : 1u) | (collects_stats ? 8u : 0u) | (p_second_look ? 16u : 0u) | (near_first ? 32u : 0u) | (mesh_lists_used ? 128u : 0u);
	if (is_compact_geometry_enabled() && !p_frame.projection.is_orthogonal() && p_frame.cam_transform.basis.determinant() > 0.0) {
		pc.flags |= 64u;
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_exact_bounds")) {
		pc.flags |= 256u;
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_finer_hidden_test")) {
		pc.flags |= 512u;
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_count_together")) {
		pc.flags |= 1024u;
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_hide_surfaces_with_depth_offset") && !p_frame.projection.is_orthogonal()) {
		pc.flags |= 2048u;
		pc.strongest_pull = 1.0f - float(material_table.get_largest_depth_offset()) * 0.0001f;
	}

	if (p_inputs.uses_placement_tree) {
		_cull_placement_tree(p_inputs, p_frame, p_second_look, pc);
	}
	if (p_second_look) {
		const RD::ComputeListID list = rd->compute_list_begin();
		_add_classify_step(list, p_inputs, p_frame, STEP_OBJECTS, true, pc);
		_add_classify_step(list, p_inputs, p_frame, STEP_CLUSTERS, true, pc);
		rd->compute_list_end();
	} else if (p_inputs.batch_count > 0) {
		_run_classify_step(p_inputs, p_frame, STEP_OBJECTS, false, pc);
	}
	_run_classify_step(p_inputs, p_frame, STEP_PIECES, p_second_look, pc);
}

void VisbufPass::_sort_draw_lists(const SceneInputs &p_inputs, bool p_second_look) {
	RD *rd = RD::get_singleton();
	const DrawListsPushConstant push_constant = { p_second_look ? 1u : 0u, max_clusters_capacity, 0u, 0u };
	for (int step = 0; step < 2; step++) {
		CachedPassSet &cached_set = cached_draw_lists_sets[step];
		if (!cached_set.matches(&p_inputs.visible_clusters_buffer, 1, rd)) {
			const RID shader = draw_lists_shader.version_get_shader(draw_lists_version, step);
			const RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, draw_lists_buffer);
			const RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, step == 0 ? hw_draw_count_buffer : p_inputs.visible_clusters_buffer);
			const RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, step == 0 ? draw_lists_dispatch_buffer : draw_slots_buffer);
			cached_set.store(UniformSetCacheRD::get_singleton()->get_cache(shader, 0, u0, u1, u2), &p_inputs.visible_clusters_buffer, 1);
		}
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, draw_lists_pipelines[step]);
		rd->compute_list_bind_uniform_set(list, cached_set.set, 0);
		rd->compute_list_set_push_constant(list, &push_constant, sizeof(push_constant));
		if (step == 0) {
			rd->compute_list_dispatch(list, 1u, 1u, 1u);
		} else {
			rd->compute_list_dispatch_indirect(list, draw_lists_dispatch_buffer, 0);
		}
		rd->compute_list_end();
	}
}

void VisbufPass::_sort_into_bins(const SceneInputs &p_inputs) {
	RD *rd = RD::get_singleton();
	if (sorted_clusters_buffer.is_null()) {
		sorted_clusters_buffer = rd->storage_buffer_create(MAX_LIVE_CLUSTERS * sizeof(SortedClusterGpu));
		bin_draws_buffer = rd->storage_buffer_create(MAX_BINS * BIN_SIZE_CLASSES * sizeof(BinDrawGpu), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		bin_dispatch_buffer = rd->storage_buffer_create(4u * sizeof(uint32_t), {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		for (int step = 0; step < BIN_STEP_MAX; step++) {
			bin_pipelines[step] = rd->compute_pipeline_create(bin_shader.version_get_shader(bin_version, step));
		}
	}
	rd->buffer_update(bin_draws_buffer, 0, pending_bin_draws.size() * sizeof(BinDrawGpu), pending_bin_draws.ptr());

	BinPushConstant push_constant = {};
	push_constant.max_clusters = max_clusters_capacity;
	push_constant.draw_count = pending_bin_draws.size();
	const RID keys[4] = { p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.batches_buffer, p_inputs.material_table_buffer };
	for (int step = 0; step < BIN_STEP_MAX; step++) {
		CachedPassSet &cached_set = cached_bin_sets[step];
		if (!cached_set.matches(keys, 4, rd)) {
			LocalVector<RD::Uniform> uniforms;
			auto add_buffer = [&](int p_binding, RID p_buffer) { uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, p_binding, p_buffer)); };
			add_buffer(0, hw_draw_count_buffer);
			if (step == BIN_PREPARE || step == BIN_OFFSETS) {
				add_buffer(1, bin_dispatch_buffer);
			}
			add_buffer(2, bin_draws_buffer);
			if (step == BIN_COUNT || step == BIN_SORT) {
				add_buffer(3, p_inputs.visible_clusters_buffer);
				add_buffer(4, p_inputs.meshlet_desc_buffer);
				add_buffer(5, p_inputs.batches_buffer);
			}
			if (step == BIN_SORT) {
				add_buffer(6, sorted_clusters_buffer);
				add_buffer(7, p_inputs.material_table_buffer);
			}
			cached_set.store(UniformSetCacheRD::get_singleton()->get_cache_vec(bin_shader.version_get_shader(bin_version, step), 0, uniforms), keys, 4);
		}
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, bin_pipelines[step]);
		rd->compute_list_bind_uniform_set(list, cached_set.set, 0);
		rd->compute_list_set_push_constant(list, &push_constant, sizeof(push_constant));
		if (step == BIN_COUNT || step == BIN_SORT) {
			rd->compute_list_dispatch_indirect(list, bin_dispatch_buffer, 0);
		} else {
			rd->compute_list_dispatch(list, step == BIN_OFFSETS ? (push_constant.draw_count + 63u) / 64u : 1u, 1u, 1u);
		}
		rd->compute_list_end();
	}
}

void VisbufPass::rasterize_sw(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame) {
	if (!initialized || _use_hw_rop() || p_inputs.visible_cluster_count == 0) {
		return;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(usc);

	const int active = use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR;
	const RID vis_tex_a = p_render_buffers->get_texture(RB_SCOPE_VISBUF, use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32);
	const RID vis_tex_b = use_int64_atomics ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
	const RID sw_keys[9] = { sw_cluster_queue_buffer, p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.placements_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, vis_tex_a, vis_tex_b, view_ubo };
	RID uniform_set = cached_sw_set.set;
	if (!cached_sw_set.matches(sw_keys, 9, rd)) {
		RID shader = sw_raster_shader.version_get_shader(sw_raster_version, active);
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, sw_cluster_queue_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_inputs.visible_clusters_buffer);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.meshlet_desc_buffer);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.placements_buffer);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.resident_vertex_buffer);
		RD::Uniform u5(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_inputs.packed_triangles_buffer);
		RD::Uniform u8(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, view_ubo);
		if (use_int64_atomics) {
			RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, vis_tex_a);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6, u8);
		} else {
			RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, vis_tex_a);
			RD::Uniform u7(RD::UNIFORM_TYPE_IMAGE, 7, vis_tex_b);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8);
		}
		cached_sw_set.store(uniform_set, sw_keys, 9);
	}

	SwRasterPushConstant pc = {};
	pc.viewport_params[0] = float(p_frame.viewport_size.width);
	pc.viewport_params[1] = float(p_frame.viewport_size.height);
	pc.viewport_params[2] = 1.0f / float(MAX(p_frame.viewport_size.width, 1));
	pc.viewport_params[3] = 1.0f / float(MAX(p_frame.viewport_size.height, 1));

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, sw_raster_pipelines[active]);
	rd->compute_list_bind_uniform_set(cl, uniform_set, 0);
	rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
	rd->compute_list_dispatch_indirect(cl, sw_dispatch_indirect_buffer, 0);
	rd->compute_list_end();
}
