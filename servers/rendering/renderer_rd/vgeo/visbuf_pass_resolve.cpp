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

#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

namespace {

struct LiveClusterRefGpu {
	uint32_t meshlet_index;
	uint32_t instance_index;
	uint32_t visible_cluster_id;
	uint32_t pad0;
};

struct LiveMeshletDescGpu {
	float bound_sphere[4];
	float normal_cone[4];
	float cone_apex_error[4];
	uint32_t vertex_offset;
	uint32_t triangle_offset;
	uint32_t vertex_count;
	uint32_t triangle_count;
	float parent_error;
	uint32_t material_id;
	uint32_t page_id;
	uint32_t pad0;
};

struct LiveInstanceDescGpu {
	float model_matrix[16];
	float scale_and_flags[4];
};

struct LiveResidentVertexGpu {
	float position_u[4];
	float normal_v[4];
};

static void _store_transform_col_major(const Transform3D &p_xform, float r_out[16]) {
	r_out[0] = p_xform.basis.rows[0][0];
	r_out[1] = p_xform.basis.rows[1][0];
	r_out[2] = p_xform.basis.rows[2][0];
	r_out[3] = 0.0f;
	r_out[4] = p_xform.basis.rows[0][1];
	r_out[5] = p_xform.basis.rows[1][1];
	r_out[6] = p_xform.basis.rows[2][1];
	r_out[7] = 0.0f;
	r_out[8] = p_xform.basis.rows[0][2];
	r_out[9] = p_xform.basis.rows[1][2];
	r_out[10] = p_xform.basis.rows[2][2];
	r_out[11] = 0.0f;
	r_out[12] = p_xform.origin.x;
	r_out[13] = p_xform.origin.y;
	r_out[14] = p_xform.origin.z;
	r_out[15] = 1.0f;
}

}

void VisbufPass::_ensure_live_proxy_buffers() {
	if (live_clusters_buffer.is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	static const LiveResidentVertexGpu cube_verts[8] = {
		{ { -0.5f, -0.5f, -0.5f, 0.0f }, { -0.577f, -0.577f, -0.577f, 0.0f } },
		{ { 0.5f, -0.5f, -0.5f, 1.0f }, { 0.577f, -0.577f, -0.577f, 0.0f } },
		{ { 0.5f, 0.5f, -0.5f, 1.0f }, { 0.577f, 0.577f, -0.577f, 1.0f } },
		{ { -0.5f, 0.5f, -0.5f, 0.0f }, { -0.577f, 0.577f, -0.577f, 1.0f } },
		{ { -0.5f, -0.5f, 0.5f, 0.0f }, { -0.577f, -0.577f, 0.577f, 0.0f } },
		{ { 0.5f, -0.5f, 0.5f, 1.0f }, { 0.577f, -0.577f, 0.577f, 0.0f } },
		{ { 0.5f, 0.5f, 0.5f, 1.0f }, { 0.577f, 0.577f, 0.577f, 1.0f } },
		{ { -0.5f, 0.5f, 0.5f, 0.0f }, { -0.577f, 0.577f, 0.577f, 1.0f } },
	};
	static const uint8_t cube_tris[36] = {
		0, 2, 1, 0, 3, 2,
		4, 5, 6, 4, 6, 7,
		0, 1, 5, 0, 5, 4,
		2, 3, 7, 2, 7, 6,
		0, 4, 7, 0, 7, 3,
		1, 2, 6, 1, 6, 5
	};

	live_clusters_buffer = rd->storage_buffer_create(MAX_LIVE_CLUSTERS * sizeof(LiveClusterRefGpu));
	live_meshlets_buffer = rd->storage_buffer_create(MAX_LIVE_CLUSTERS * sizeof(LiveMeshletDescGpu));
	live_instances_buffer = rd->storage_buffer_create(MAX_LIVE_CLUSTERS * sizeof(LiveInstanceDescGpu));
	live_vertices_buffer = rd->storage_buffer_create(sizeof(cube_verts));
	rd->buffer_update(live_vertices_buffer, 0, sizeof(cube_verts), cube_verts);
	live_triangles_buffer = rd->storage_buffer_create(sizeof(cube_tris));
	rd->buffer_update(live_triangles_buffer, 0, sizeof(cube_tris), cube_tris);
}

bool VisbufPass::_populate_live_scene_batch(RenderDataRD *p_render_data, const FrameParams &p_frame, SceneInputs &r_inputs, uint32_t &r_hw_count, uint32_t &r_sw_count) {
	r_hw_count = 0;
	r_sw_count = 0;
	if (!p_render_data || !p_render_data->instances || p_render_data->instances->size() == 0) {
		return false;
	}
	_ensure_live_proxy_buffers();

	const uint32_t inst_total = MIN(uint32_t(p_render_data->instances->size()), MAX_LIVE_CLUSTERS);
	LocalVector<LiveClusterRefGpu> clusters;
	LocalVector<LiveMeshletDescGpu> meshlets;
	LocalVector<LiveInstanceDescGpu> instances;
	clusters.reserve(inst_total);
	meshlets.reserve(inst_total);
	instances.reserve(inst_total);

	const float sw_thresh = get_sw_threshold_px();
	const bool sw_enabled = is_visbuf_sw_raster_enabled();
	const float tri_divisor = MAX(Math::sqrt(12.0f) * 0.5f, 1.0f);

	for (uint32_t i = 0; i < inst_total; i++) {
		RenderGeometryInstance *gi = (*p_render_data->instances)[i];
		if (!gi) {
			continue;
		}
		const AABB aabb = gi->get_aabb();
		const Transform3D xform = gi->get_transform();
		const Vector3 local_center = aabb.get_center();
		const float local_radius = MAX(aabb.size.length() * 0.5f, 0.05f);
		const Vector3 scale = xform.basis.get_scale().abs();
		const float max_scale = MAX(MAX(scale.x, scale.y), MAX(scale.z, 1e-4f));
		const Vector3 world_center = xform.xform(local_center);
		const float world_radius = local_radius * max_scale;

		const Vector4 clip = p_frame.view_proj.xform(Vector4(world_center.x, world_center.y, world_center.z, 1.0f));
		float est_tri_px = sw_thresh + 1024.0f;
		if (clip.w > world_radius + 1e-4f) {
			est_tri_px = ((2.0f * world_radius * p_frame.proj_scale_y) / clip.w) / tri_divisor;
		}
		if (sw_enabled && est_tri_px <= sw_thresh) {
			r_sw_count++;
		} else {
			r_hw_count++;
		}

		const uint32_t idx = clusters.size();
		LiveClusterRefGpu cref = { idx, idx, idx, 0u };
		LiveMeshletDescGpu mdesc = {};
		mdesc.bound_sphere[0] = local_center.x;
		mdesc.bound_sphere[1] = local_center.y;
		mdesc.bound_sphere[2] = local_center.z;
		mdesc.bound_sphere[3] = local_radius;
		mdesc.vertex_offset = 0u;
		mdesc.triangle_offset = 0u;
		mdesc.vertex_count = 8u;
		mdesc.triangle_count = 12u;

		LiveInstanceDescGpu idesc = {};
		_store_transform_col_major(xform, idesc.model_matrix);
		idesc.scale_and_flags[0] = max_scale;

		clusters.push_back(cref);
		meshlets.push_back(mdesc);
		instances.push_back(idesc);
	}

	if (clusters.is_empty()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	rd->buffer_update(live_clusters_buffer, 0, clusters.size() * sizeof(LiveClusterRefGpu), clusters.ptr());
	rd->buffer_update(live_meshlets_buffer, 0, meshlets.size() * sizeof(LiveMeshletDescGpu), meshlets.ptr());
	rd->buffer_update(live_instances_buffer, 0, instances.size() * sizeof(LiveInstanceDescGpu), instances.ptr());

	r_inputs.visible_clusters_buffer = live_clusters_buffer;
	r_inputs.meshlet_desc_buffer = live_meshlets_buffer;
	r_inputs.instance_desc_buffer = live_instances_buffer;
	r_inputs.resident_vertex_buffer = live_vertices_buffer;
	r_inputs.packed_triangles_buffer = live_triangles_buffer;
	r_inputs.visible_cluster_count = clusters.size();
	return true;
}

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

	SceneInputs live_inputs;
	uint32_t live_hw = 0;
	uint32_t live_sw = 0;
	clear_visbuf(p_render_buffers);
	if (_populate_live_scene_batch(p_render_data, frame, live_inputs, live_hw, live_sw)) {
		classify_clusters(live_inputs, frame);
		rasterize_sw(p_render_buffers, live_inputs, frame);
		rasterize_hw(p_render_buffers, live_inputs, frame);
		telemetry_hw_clusters += live_hw;
		telemetry_sw_clusters += live_sw;
		clear_visbuf(p_render_buffers);
	}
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
