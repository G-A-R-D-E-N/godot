/**************************************************************************/
/*  visbuf_pass_resolve.cpp                                               */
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

#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

void VisbufPass::classify_tiles(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame) {
	if (!initialized || p_inputs.visible_cluster_count == 0) {
		return;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(usc);

	const int active = use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR;
	RID shader = tile_classify_shader.version_get_shader(tile_classify_version, active);

	RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.visible_clusters_buffer);
	RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.meshlet_desc_buffer);
	RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, tile_material_masks_buffer);
	RD::Uniform u5(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, material_tile_list_buffer);
	RD::Uniform u6(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, material_dispatch_indirect_buffer);

	RID uniform_set;
	if (use_int64_atomics) {
		RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_64));
		uniform_set = usc->get_cache(shader, 0, u0, u2, u3, u4, u5, u6);
	} else {
		RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_DEPTH32));
		RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32));
		uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6);
	}

	const uint32_t total_tiles = uint32_t(allocated_tile_grid.width) * uint32_t(allocated_tile_grid.height);
	TileClassifyPushConstant pc = {};
	pc.viewport_size[0] = p_frame.viewport_size.width;
	pc.viewport_size[1] = p_frame.viewport_size.height;
	pc.tile_grid_size[0] = uint32_t(allocated_tile_grid.width);
	pc.tile_grid_size[1] = uint32_t(allocated_tile_grid.height);
	pc.max_tiles_per_bucket = total_tiles;
	pc.visible_cluster_count = p_inputs.visible_cluster_count;

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, tile_classify_pipelines[active]);
	rd->compute_list_bind_uniform_set(cl, uniform_set, 0);
	rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
	rd->compute_list_dispatch(cl, uint32_t(allocated_tile_grid.width), uint32_t(allocated_tile_grid.height), 1u);
	rd->compute_list_end();
}

void VisbufPass::resolve_materials(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame, const ResolveTargets &p_targets) {
	if (!initialized || p_inputs.visible_cluster_count == 0) {
		return;
	}
	if (p_targets.color_texture.is_null() || p_targets.normal_roughness_texture.is_null() || p_targets.velocity_texture.is_null() || p_targets.albedo_texture.is_null()) {
		return;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(usc);

	ResolveFrameUBO ubo = {};
	_store_projection(p_frame.view_proj, ubo.view_proj);
	_store_projection(p_frame.prev_view_proj, ubo.prev_view_proj);
	ubo.camera_pos_exposure[0] = p_frame.camera_position.x;
	ubo.camera_pos_exposure[1] = p_frame.camera_position.y;
	ubo.camera_pos_exposure[2] = p_frame.camera_position.z;
	ubo.camera_pos_exposure[3] = p_frame.exposure;
	ubo.sun_dir_intensity[0] = p_frame.sun_direction.x;
	ubo.sun_dir_intensity[1] = p_frame.sun_direction.y;
	ubo.sun_dir_intensity[2] = p_frame.sun_direction.z;
	ubo.sun_dir_intensity[3] = p_frame.sun_intensity;
	ubo.sun_color_ambient[0] = p_frame.sun_color.r;
	ubo.sun_color_ambient[1] = p_frame.sun_color.g;
	ubo.sun_color_ambient[2] = p_frame.sun_color.b;
	ubo.sun_color_ambient[3] = p_frame.sun_color.a;
	ubo.viewport_params[0] = float(p_frame.viewport_size.width);
	ubo.viewport_params[1] = float(p_frame.viewport_size.height);
	ubo.viewport_params[2] = 1.0f / float(MAX(p_frame.viewport_size.width, 1));
	ubo.viewport_params[3] = 1.0f / float(MAX(p_frame.viewport_size.height, 1));
	rd->buffer_update(resolve_frame_ubo, 0, sizeof(ubo), &ubo);

	const int active = use_int64_atomics ? ATOMIC_VARIANT_R64 : ATOMIC_VARIANT_R32_PAIR;
	RID shader = material_resolve_shader.version_get_shader(material_resolve_version, active);

	RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.visible_clusters_buffer);
	RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.meshlet_desc_buffer);
	RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.instance_desc_buffer);
	RD::Uniform u5(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_inputs.resident_vertex_buffer);
	RD::Uniform u6(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, p_inputs.packed_triangles_buffer);
	RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
	RD::Uniform u8(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, material_tile_list_buffer);
	RD::Uniform u9(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 9, resolve_frame_ubo);
	RD::Uniform u10(RD::UNIFORM_TYPE_IMAGE, 10, p_targets.color_texture);
	RD::Uniform u11(RD::UNIFORM_TYPE_IMAGE, 11, p_targets.normal_roughness_texture);
	RD::Uniform u12(RD::UNIFORM_TYPE_IMAGE, 12, p_targets.velocity_texture);
	RD::Uniform u13(RD::UNIFORM_TYPE_IMAGE, 13, p_targets.albedo_texture);

	RID uniform_set;
	if (use_int64_atomics) {
		RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_64));
		uniform_set = usc->get_cache(shader, 0, u0, u2, u3, u4, u5, u6, u7, u8, u9, u10, u11, u12, u13);
	} else {
		RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_DEPTH32));
		RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32));
		uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8, u9, u10, u11, u12, u13);
	}

	const uint32_t total_tiles = uint32_t(allocated_tile_grid.width) * uint32_t(allocated_tile_grid.height);
	const uint32_t buckets = MIN(p_inputs.active_bucket_count, MAX_MATERIAL_BUCKETS);

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, material_resolve_pipelines[active]);
	rd->compute_list_bind_uniform_set(cl, uniform_set, 0);
	for (uint32_t bucket = 0; bucket < buckets; bucket++) {
		MaterialResolvePushConstant pc = {};
		pc.material_bucket = bucket;
		pc.max_tiles_per_bucket = total_tiles;
		pc.visible_cluster_count = p_inputs.visible_cluster_count;
		pc.material_count = p_inputs.material_count;
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch_indirect(cl, material_dispatch_indirect_buffer, bucket * 4 * sizeof(uint32_t));
	}
	rd->compute_list_end();
}

void VisbufPass::execute_frame(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame, const ResolveTargets &p_targets) {
	if (!is_visbuf_hybrid_enabled()) {
		return;
	}
	if (!ensure_buffers(p_render_buffers, p_frame.viewport_size)) {
		return;
	}

	RD *rd = RD::get_singleton();
	rd->draw_command_begin_label("VGeo Hybrid Visibility Buffer");
	clear_visbuf(p_render_buffers);
	classify_clusters(p_inputs, p_frame);
	rasterize_sw(p_render_buffers, p_inputs, p_frame);
	rasterize_hw(p_render_buffers, p_inputs, p_frame);
	if (p_targets.depth_framebuffer.is_valid()) {
		export_depth(p_render_buffers, p_targets.depth_framebuffer, p_frame);
	}
	classify_tiles(p_render_buffers, p_inputs, p_frame);
	resolve_materials(p_render_buffers, p_inputs, p_frame, p_targets);
	rd->draw_command_end_label();
	_log_telemetry(p_frame.viewport_size);
}

void VisbufPass::execute_from_render_data(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (!is_visbuf_hybrid_enabled() || !p_render_data || !p_render_data->scene_data || p_render_buffers.is_null()) {
		return;
	}
	if (p_render_data->reflection_probe.is_valid() || p_render_buffers->get_view_count() > 1) {
		return;
	}
	const Size2i internal_size = p_render_buffers->get_internal_size();
	if (internal_size.width <= 0 || internal_size.height <= 0) {
		return;
	}
	if (!ensure_buffers(p_render_buffers, internal_size)) {
		return;
	}

	FrameParams frame;
	frame.view_proj = p_render_data->scene_data->cam_projection * Projection(p_render_data->scene_data->cam_transform.affine_inverse());
	frame.prev_view_proj = p_render_data->scene_data->prev_cam_projection * Projection(p_render_data->scene_data->prev_cam_transform.affine_inverse());
	frame.camera_position = p_render_data->scene_data->cam_transform.origin;
	frame.proj_scale_y = float(internal_size.height) * 0.5f * Math::abs(p_render_data->scene_data->cam_projection.columns[1][1]);
	frame.viewport_size = internal_size;
	frame.clear_background_depth = false;

	if (has_pending_scene_inputs()) {
		ResolveTargets targets;
		targets.depth_framebuffer = _ensure_depth_export_framebuffer(p_render_buffers);
		targets.color_texture = p_render_buffers->get_internal_texture();
		if (p_render_buffers->has_velocity_buffer(false)) {
			targets.velocity_texture = p_render_buffers->get_velocity_buffer(false);
		}
		if (p_render_buffers->has_texture(RB_SCOPE_VISBUF, RB_VISBUF_ALBEDO)) {
			targets.albedo_texture = p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_ALBEDO);
		}
		execute_frame(p_render_buffers, pending_scene_inputs, frame, targets);
		clear_scene_inputs();
		return;
	}

	clear_visbuf(p_render_buffers);
	export_depth(p_render_buffers, RID(), frame);
	_log_telemetry(internal_size);
}

void VisbufPass::render_scene_hook(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (!is_visbuf_hybrid_enabled()) {
		return;
	}
	if (!singleton) {
		singleton = memnew(VisbufPass);
	}
	singleton->execute_from_render_data(p_render_data, p_render_buffers);
}

void VisbufPass::shutdown_singleton() {
	if (singleton) {
		memdelete(singleton);
		singleton = nullptr;
	}
}
