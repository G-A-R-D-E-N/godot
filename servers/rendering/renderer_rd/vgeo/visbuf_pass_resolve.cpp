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

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/storage/utilities.h"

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
	float lod_bounds[4];
	float parent_lod_bounds[4];
	uint32_t vertex_offset;
	uint32_t triangle_offset;
	uint32_t vertex_count;
	uint32_t triangle_count;
	float lod_error;
	float parent_error;
	uint32_t material_id;
	uint32_t page_id;
};

struct LiveInstanceDescGpu {
	float model_matrix[16];
	float scale_and_flags[4];
};

struct LiveResidentVertexGpu {
	float px;
	float py;
	float pz;
	uint32_t normal_oct;
	float u;
	float v;
	uint32_t tangent_oct_sign;
	uint32_t color_rgba8;
};

static void _store_transform_col_major(const Transform3D &p_xform, float r_out[16]) {
	for (int c = 0; c < 3; c++) {
		r_out[c * 4 + 0] = p_xform.basis.rows[0][c];
		r_out[c * 4 + 1] = p_xform.basis.rows[1][c];
		r_out[c * 4 + 2] = p_xform.basis.rows[2][c];
		r_out[c * 4 + 3] = 0.0f;
	}
	r_out[12] = p_xform.origin.x;
	r_out[13] = p_xform.origin.y;
	r_out[14] = p_xform.origin.z;
	r_out[15] = 1.0f;
}

static float _basis_max_scale(const Basis &p_b) {
	const real_t sx2 = p_b.rows[0][0] * p_b.rows[0][0] + p_b.rows[1][0] * p_b.rows[1][0] + p_b.rows[2][0] * p_b.rows[2][0];
	const real_t sy2 = p_b.rows[0][1] * p_b.rows[0][1] + p_b.rows[1][1] * p_b.rows[1][1] + p_b.rows[2][1] * p_b.rows[2][1];
	const real_t sz2 = p_b.rows[0][2] * p_b.rows[0][2] + p_b.rows[1][2] * p_b.rows[1][2] + p_b.rows[2][2] * p_b.rows[2][2];
	return MAX(float(Math::sqrt(MAX(MAX(sx2, sy2), sz2))), 1e-4f);
}

}

void VisbufPass::_ensure_live_proxy_buffers() {
	if (live_clusters_buffer.is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	static constexpr uint32_t CUBE_TAN_X_POS = 0x80000000u | 32766u | (16383u << 15u);
	static const LiveResidentVertexGpu cube_verts[8] = {
		{ -0.5f, -0.5f, -0.5f, 0xAAB4AAB4u, 0.0f, 0.0f, CUBE_TAN_X_POS, 0xFFFFFFFFu },
		{ 0.5f, -0.5f, -0.5f, 0xAAB4554Cu, 1.0f, 0.0f, CUBE_TAN_X_POS, 0xFFFFFFFFu },
		{ 0.5f, 0.5f, -0.5f, 0x554C554Cu, 1.0f, 1.0f, CUBE_TAN_X_POS, 0xFFFFFFFFu },
		{ -0.5f, 0.5f, -0.5f, 0x554CAAB4u, 0.0f, 1.0f, CUBE_TAN_X_POS, 0xFFFFFFFFu },
		{ -0.5f, -0.5f, 0.5f, 0xD556D556u, 0.0f, 0.0f, CUBE_TAN_X_POS, 0xFFFFFFFFu },
		{ 0.5f, -0.5f, 0.5f, 0xD5562AAAu, 1.0f, 0.0f, CUBE_TAN_X_POS, 0xFFFFFFFFu },
		{ 0.5f, 0.5f, 0.5f, 0x2AAA2AAAu, 1.0f, 1.0f, CUBE_TAN_X_POS, 0xFFFFFFFFu },
		{ -0.5f, 0.5f, 0.5f, 0x2AAAD556u, 0.0f, 1.0f, CUBE_TAN_X_POS, 0xFFFFFFFFu },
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
	live_surfaces_buffer = rd->storage_buffer_create(MAX_LIVE_INSTANCES * sizeof(LiveClusterRefGpu));
	live_meshlets_buffer = rd->storage_buffer_create(4096u * sizeof(LiveMeshletDescGpu));
	live_instances_buffer = rd->storage_buffer_create(MAX_LIVE_INSTANCES * sizeof(LiveInstanceDescGpu));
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

	const uint32_t inst_total = MIN(uint32_t(p_render_data->instances->size()), 4096u);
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
		mdesc.lod_bounds[0] = local_center.x;
		mdesc.lod_bounds[1] = local_center.y;
		mdesc.lod_bounds[2] = local_center.z;
		mdesc.lod_bounds[3] = local_radius;
		mdesc.parent_lod_bounds[0] = local_center.x;
		mdesc.parent_lod_bounds[1] = local_center.y;
		mdesc.parent_lod_bounds[2] = local_center.z;
		mdesc.parent_lod_bounds[3] = local_radius;
		mdesc.vertex_offset = 0u;
		mdesc.triangle_offset = 0u;
		mdesc.vertex_count = 8u;
		mdesc.triangle_count = 12u;
		mdesc.lod_error = 0.0f;
		mdesc.parent_error = 1e30f;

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

	uint32_t mat_init[MAX_MATERIAL_BUCKETS * 4];
	for (uint32_t b = 0; b < MAX_MATERIAL_BUCKETS; b++) {
		mat_init[b * 4 + 0] = 0u;
		mat_init[b * 4 + 1] = 1u;
		mat_init[b * 4 + 2] = 1u;
		mat_init[b * 4 + 3] = 0u;
	}
	rd->buffer_update(material_dispatch_indirect_buffer, 0, sizeof(mat_init), mat_init);

	const int active = _active_variant();
	const bool single_vis_tex = _use_hw_rop() || use_int64_atomics;
	const RID vis_tex_a = p_render_buffers->get_texture(RB_SCOPE_VISBUF, _use_hw_rop() ? RB_VISBUF_PAYLOAD32 : (use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32));
	const RID vis_tex_b = single_vis_tex ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
	const RID tile_keys[6] = { vis_tex_a, vis_tex_b, p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, tile_material_masks_buffer, material_tile_list_buffer };
	RID uniform_set = cached_tile_set.set;
	if (!cached_tile_set.matches(tile_keys, 6, rd)) {
		RID shader = tile_classify_shader.version_get_shader(tile_classify_version, active);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.visible_clusters_buffer);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.meshlet_desc_buffer);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, tile_material_masks_buffer);
		RD::Uniform u5(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, material_tile_list_buffer);
		RD::Uniform u6(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, material_dispatch_indirect_buffer);
		if (single_vis_tex) {
			RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, vis_tex_a);
			uniform_set = usc->get_cache(shader, 0, u0, u2, u3, u4, u5, u6);
		} else {
			RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, vis_tex_a);
			RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, vis_tex_b);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6);
		}
		cached_tile_set.store(uniform_set, tile_keys, 6);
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
	if (!initialized || p_inputs.visible_cluster_count == 0 || p_targets.color_texture.is_null()) {
		return;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(usc);

	const int active = _active_variant();
	RID shader = material_resolve_shader.version_get_shader(material_resolve_version, active);
	if (!material_table.flush_and_prepare(shader)) {
		return;
	}

	uint32_t output_flags = 0u;
	RID nr_tex = p_targets.normal_roughness_texture;
	if (nr_tex.is_valid()) {
		output_flags |= 1u;
	} else {
		nr_tex = dummy_rgba8_tex;
	}
	RID vel_tex = p_targets.velocity_texture;
	if (vel_tex.is_valid()) {
		output_flags |= 2u;
	} else {
		vel_tex = dummy_rg16f_tex;
	}
	RID alb_tex = p_targets.albedo_texture;
	if (alb_tex.is_valid()) {
		output_flags |= 4u;
	} else {
		alb_tex = dummy_rgba8_tex;
	}
	if (p_targets.separate_specular) {
		output_flags |= 16u;
	}
	if (nr_tex.is_null() || vel_tex.is_null() || alb_tex.is_null()) {
		return;
	}

	ResolveFrameUBO ubo = live_resolve_ubo;
	_store_projection(p_frame.view_proj, ubo.view_proj);
	_store_projection(p_frame.prev_view_proj, ubo.prev_view_proj);
	ubo.camera_pos_exposure[0] = p_frame.camera_position.x;
	ubo.camera_pos_exposure[1] = p_frame.camera_position.y;
	ubo.camera_pos_exposure[2] = p_frame.camera_position.z;
	ubo.camera_pos_exposure[3] = p_frame.exposure;
	const Vector3 sun_dir = p_frame.sun_direction.is_zero_approx() ? Vector3(0.0f, 1.0f, 0.0f) : p_frame.sun_direction.normalized();
	ubo.sun_dir_intensity[0] = sun_dir.x;
	ubo.sun_dir_intensity[1] = sun_dir.y;
	ubo.sun_dir_intensity[2] = sun_dir.z;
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

	RID sh_atlas = live_shadow_atlas;
	if (sh_atlas.is_null() && TextureStorage::get_singleton()) {
		sh_atlas = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_DEPTH);
	}
	RID sh_buf = live_sky_sh_buffer.is_valid() ? live_sky_sh_buffer : p_inputs.material_table_buffer;
	RID rad_tex = live_radiance_texture;
	RID default_2d_arr = TextureStorage::get_singleton() ? TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK) : RID();
	if (rad_tex.is_null() && TextureStorage::get_singleton()) {
		rad_tex = TextureStorage::get_singleton()->texture_rd_get_default(use_radiance_octmap_array ? TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK : TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	}
	RID fs_buf = live_far_shadow_buffer.is_valid() ? live_far_shadow_buffer : resolve_frame_ubo;
	RID fs_tex[4];
	for (int i = 0; i < 4; i++) {
		fs_tex[i] = live_far_shadow_textures[i].is_valid() ? live_far_shadow_textures[i] : default_2d_arr;
	}
	RID cloud_tex = live_cloud_shadow_texture;
	if (cloud_tex.is_null() && TextureStorage::get_singleton()) {
		cloud_tex = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	}
	if (sh_atlas.is_null() || shadow_sampler.is_null() || clamp_linear_sampler.is_null() || sh_buf.is_null() || rad_tex.is_null() || fs_tex[0].is_null() || cloud_tex.is_null()) {
		return;
	}

	const bool single_vis_tex = _use_hw_rop() || use_int64_atomics;
	const RID vis_tex_a = p_render_buffers->get_texture(RB_SCOPE_VISBUF, _use_hw_rop() ? RB_VISBUF_PAYLOAD32 : (use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32));
	const RID vis_tex_b = single_vis_tex ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
	const RID r_keys[22] = { vis_tex_a, vis_tex_b, p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.instance_desc_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, p_inputs.material_table_buffer, material_tile_list_buffer, p_targets.color_texture, nr_tex, vel_tex, alb_tex, sh_atlas, sh_buf, rad_tex, fs_buf, fs_tex[0], fs_tex[1], fs_tex[2], fs_tex[3], cloud_tex };
	RID uniform_set = cached_resolve_set.set;
	if (!cached_resolve_set.matches(r_keys, 22, rd)) {
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.visible_clusters_buffer);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.meshlet_desc_buffer);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.instance_desc_buffer);
		RD::Uniform u5(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_inputs.resident_vertex_buffer);
		RD::Uniform u6(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, p_inputs.packed_triangles_buffer);
		RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
		RD::Uniform u8(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, material_tile_list_buffer);
		RD::Uniform u9(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 9, resolve_frame_ubo);
		RD::Uniform u10(RD::UNIFORM_TYPE_IMAGE, 10, p_targets.color_texture);
		RD::Uniform u11(RD::UNIFORM_TYPE_IMAGE, 11, nr_tex);
		RD::Uniform u12(RD::UNIFORM_TYPE_IMAGE, 12, vel_tex);
		RD::Uniform u13(RD::UNIFORM_TYPE_IMAGE, 13, alb_tex);
		RD::Uniform u14(RD::UNIFORM_TYPE_TEXTURE, 14, sh_atlas);
		RD::Uniform u15(RD::UNIFORM_TYPE_SAMPLER, 15, shadow_sampler);
		RD::Uniform u16(RD::UNIFORM_TYPE_STORAGE_BUFFER, 16, sh_buf);
		RD::Uniform u17(RD::UNIFORM_TYPE_TEXTURE, 17, rad_tex);
		RD::Uniform u18(RD::UNIFORM_TYPE_SAMPLER, 18, clamp_linear_sampler);
		RD::Uniform u19(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 19, fs_buf);
		RD::Uniform u20(RD::UNIFORM_TYPE_TEXTURE, 20, fs_tex[0]);
		RD::Uniform u21(RD::UNIFORM_TYPE_TEXTURE, 21, fs_tex[1]);
		RD::Uniform u22(RD::UNIFORM_TYPE_TEXTURE, 22, fs_tex[2]);
		RD::Uniform u23(RD::UNIFORM_TYPE_TEXTURE, 23, fs_tex[3]);
		RD::Uniform u24(RD::UNIFORM_TYPE_TEXTURE, 24, cloud_tex);

		if (single_vis_tex) {
			RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, vis_tex_a);
			uniform_set = usc->get_cache(shader, 0, u0, u2, u3, u4, u5, u6, u7, u8, u9, u10, u11, u12, u13, u14, u15, u16, u17, u18, u19, u20, u21, u22, u23, u24);
		} else {
			RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, vis_tex_a);
			RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32));
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8, u9, u10, u11, u12, u13, u14, u15, u16, u17, u18, u19, u20, u21, u22, u23, u24);
		}
		cached_resolve_set.store(uniform_set, r_keys, 22);
	}

	const uint32_t total_tiles = uint32_t(allocated_tile_grid.width) * uint32_t(allocated_tile_grid.height);
	const uint32_t buckets = MIN(p_inputs.active_bucket_count, MAX_MATERIAL_BUCKETS);
	const bool direct_grid = (buckets <= 1u);

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, material_resolve_pipelines[active]);
	rd->compute_list_bind_uniform_set(cl, uniform_set, 0);
	rd->compute_list_bind_uniform_set(cl, material_table.get_bindless_uniform_set(), 1);
	if (direct_grid) {
		MaterialResolvePushConstant pc = {};
		pc.material_bucket = 0u;
		pc.max_tiles_per_bucket = total_tiles;
		pc.visible_cluster_count = p_inputs.visible_cluster_count;
		pc.material_count = p_inputs.material_count;
		pc.output_flags = output_flags | 8u;
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch(cl, uint32_t(allocated_tile_grid.width), uint32_t(allocated_tile_grid.height), 1u);
	} else {
		for (uint32_t bucket = 0; bucket < buckets; bucket++) {
			MaterialResolvePushConstant pc = {};
			pc.material_bucket = bucket;
			pc.max_tiles_per_bucket = total_tiles;
			pc.visible_cluster_count = p_inputs.visible_cluster_count;
			pc.material_count = p_inputs.material_count;
			pc.output_flags = output_flags;
			rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
			rd->compute_list_dispatch_indirect(cl, material_dispatch_indirect_buffer, bucket * 4 * sizeof(uint32_t));
		}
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
	if (!_use_hw_rop() && !use_int64_atomics) {
		return;
	}
	if (_use_hw_rop() && p_targets.depth_framebuffer.is_null()) {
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
	const bool has_resolve_targets = p_targets.color_texture.is_valid() && p_targets.normal_roughness_texture.is_valid() && p_targets.velocity_texture.is_valid() && p_targets.albedo_texture.is_valid();
	if (has_resolve_targets) {
		classify_tiles(p_render_buffers, p_inputs, p_frame);
		resolve_materials(p_render_buffers, p_inputs, p_frame, p_targets);
	}
	rd->draw_command_end_label();
	_log_telemetry(p_frame.viewport_size);
}

void VisbufPass::execute_from_render_data(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (!is_visbuf_hybrid_enabled() || !p_render_data || !p_render_data->scene_data || p_render_buffers.is_null()) {
		return;
	}
	if (p_render_data->reflection_probe.is_valid() || p_render_buffers->get_view_count() > 1 || p_render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED) {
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
	if (p_render_buffers->has_hiz_pyramid()) {
		frame.hiz_texture = p_render_buffers->get_hiz_texture(0);
		frame.hiz_size = p_render_buffers->get_hiz_size();
		frame.hiz_mipmaps = p_render_buffers->get_hiz_mipmaps();
	}

	SceneInputs live_inputs;
	uint32_t live_hw = 0;
	uint32_t live_sw = 0;
	if (_populate_live_scene_batch(p_render_data, frame, live_inputs, live_hw, live_sw)) {
		telemetry_hw_clusters += live_hw;
		telemetry_sw_clusters += live_sw;
		ResolveTargets targets;
		execute_frame(p_render_buffers, live_inputs, frame, targets);
	}
}

void VisbufPass::render_scene_hook(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers) {
	static const bool draw_proxies = OS::get_singleton()->get_environment("OPENCW_VISBUF_PROXIES") == "1";
	if (!draw_proxies || !is_visbuf_hybrid_enabled()) {
		return;
	}
	if (!singleton) {
		singleton = memnew(VisbufPass);
	}
	singleton->execute_from_render_data(p_render_data, p_render_buffers);
}

bool VisbufPass::can_run_live_frame(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (!is_visbuf_hybrid_enabled() || !GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_draw_surfaces") || p_render_buffers.is_null() || p_render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED) {
		return false;
	}
	const Size2i sz = p_render_buffers->get_internal_size();
	if (sz.width <= 0 || sz.height <= 0) {
		return false;
	}
	if (!singleton) {
		singleton = memnew(VisbufPass);
	}
	if (!singleton->ensure_buffers(p_render_buffers, sz) || (!singleton->_use_hw_rop() && !singleton->use_int64_atomics)) {
		return false;
	}
	return singleton->material_resolve_pipelines[singleton->_active_variant()].is_valid();
}

void VisbufPass::begin_live_frame() {
	if (!is_visbuf_hybrid_enabled()) {
		return;
	}
	if (!singleton) {
		singleton = memnew(VisbufPass);
		singleton->pending_surfaces.reserve(4096);
		singleton->pending_instances.reserve(4096);
	}
	singleton->pending_surfaces.clear();
	singleton->pending_instances.clear();
	singleton->pending_surface_count = 0;
	singleton->pending_cluster_total = 0;
	singleton->live_depth_ready = false;
	if (singleton->initialized && singleton->material_table.needs_flush()) {
		const int active = singleton->_active_variant();
		singleton->material_table.flush_and_prepare(singleton->material_resolve_shader.version_get_shader(singleton->material_resolve_version, active), singleton->hw_vis_shader.version_get_shader(singleton->hw_vis_version, active));
	}
	singleton->material_table.begin_frame();
	MeshStorage::drain_visbuf_completed_builds();
}

void VisbufPass::drop_live_submissions() {
	if (singleton) {
		singleton->pending_surfaces.clear();
		singleton->pending_instances.clear();
		singleton->pending_surface_count = 0;
		singleton->pending_cluster_total = 0;
	}
}

uint64_t VisbufPass::get_live_material_epoch() {
	return singleton ? singleton->material_table.get_current_epoch() : 0u;
}

uint32_t VisbufPass::resolve_live_material_id(RID p_material_rid, bool p_uses_vertex, bool p_alpha_clip) {
	return singleton ? singleton->material_table.get_or_register_material(p_material_rid, p_uses_vertex, p_alpha_clip) : UINT32_MAX;
}

bool VisbufPass::try_submit_live_surface(uint32_t p_meshlet_offset, uint32_t p_meshlet_count, const Transform3D &p_xform, RID p_material_rid, bool p_double_sided, float p_fade_alpha, bool p_alpha_clip, uint32_t p_cached_mat_id, uint32_t *r_inst_idx, uint32_t *r_inst_key) {
	if (!singleton || p_meshlet_count == 0) {
		return false;
	}
	if (singleton->pending_cluster_total + p_meshlet_count > MAX_LIVE_CLUSTERS) {
		return false;
	}
	const uint32_t mat_id = (p_cached_mat_id != UINT32_MAX) ? p_cached_mat_id : singleton->material_table.get_or_register_material(p_material_rid, false, p_alpha_clip);
	if (mat_id == UINT32_MAX || !singleton->material_table.is_material_bindless_ready(mat_id, p_alpha_clip)) {
		return false;
	}
	const uint32_t hw_flags = (p_alpha_clip ? 1u : 0u) | (singleton->material_table.material_has_depth_offset(mat_id) ? 2u : 0u);
	const uint32_t inst_key = (p_double_sided ? 1u : 0u) | (hw_flags << 1u);
	uint32_t inst_idx = UINT32_MAX;
	if (r_inst_idx && r_inst_key && *r_inst_idx != UINT32_MAX && *r_inst_key == inst_key) {
		inst_idx = *r_inst_idx;
	} else {
		if (singleton->pending_instances.size() >= MAX_LIVE_INSTANCES) {
			return false;
		}
		inst_idx = singleton->pending_instances.size();
		PendingInstanceDescGpu idesc = {};
		_store_transform_col_major(p_xform, idesc.model_matrix);
		idesc.scale_and_flags[0] = _basis_max_scale(p_xform.basis);
		idesc.scale_and_flags[1] = p_double_sided ? 1.0f : 0.0f;
		idesc.scale_and_flags[2] = CLAMP(p_fade_alpha, 0.0f, 1.0f);
		idesc.scale_and_flags[3] = float(hw_flags);
		singleton->pending_instances.push_back(idesc);
		if (r_inst_idx && r_inst_key && *r_inst_idx == UINT32_MAX) {
			*r_inst_idx = inst_idx;
			*r_inst_key = inst_key;
		}
	}
	singleton->pending_surfaces.push_back({ p_meshlet_offset, inst_idx, p_meshlet_count, mat_id });
	singleton->pending_cluster_total += p_meshlet_count;
	singleton->pending_surface_count++;
	return true;
}

bool VisbufPass::has_live_submissions() {
	return GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_draw_surfaces") && singleton && !singleton->pending_surfaces.is_empty();
}

uint32_t VisbufPass::get_live_pending_surfaces_count() {
	return singleton ? singleton->pending_surfaces.size() : 0u;
}

uint32_t VisbufPass::get_live_pending_instances_count() {
	return singleton ? singleton->pending_instances.size() : 0u;
}

bool VisbufPass::is_hw_rop_active() {
	return singleton && singleton->initialized && singleton->_use_hw_rop();
}

bool VisbufPass::execute_depth_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer, bool p_clear_depth) {
	if (!singleton || singleton->pending_surfaces.is_empty() || !p_render_data || !p_render_data->scene_data || p_render_buffers.is_null() || p_depth_framebuffer.is_null()) {
		return false;
	}
	const Size2i internal_size = p_render_buffers->get_internal_size();
	if (internal_size.width <= 0 || internal_size.height <= 0) {
		return false;
	}
	if (!singleton->ensure_buffers(p_render_buffers, internal_size) || (!singleton->_use_hw_rop() && !singleton->use_int64_atomics)) {
		return false;
	}
	const int active = singleton->_active_variant();
	RID resolve_shader = singleton->material_resolve_shader.version_get_shader(singleton->material_resolve_version, active);
	RID hw_shader = singleton->hw_vis_shader.version_get_shader(singleton->hw_vis_version, active);
	if (!singleton->material_table.flush_and_prepare(resolve_shader, hw_shader)) {
		return false;
	}
	singleton->_ensure_live_proxy_buffers();
	VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton();
	pool->flush_uploads();
	if (pool->get_meshlet_buffer().is_null()) {
		return false;
	}

	RD *rd = RD::get_singleton();
	rd->buffer_update(singleton->live_surfaces_buffer, 0, singleton->pending_surfaces.size() * sizeof(PendingClusterRefGpu), singleton->pending_surfaces.ptr());
	rd->buffer_update(singleton->live_instances_buffer, 0, singleton->pending_instances.size() * sizeof(PendingInstanceDescGpu), singleton->pending_instances.ptr());

	SceneInputs inputs;
	inputs.visible_clusters_buffer = singleton->live_clusters_buffer;
	inputs.live_surfaces_buffer = singleton->live_surfaces_buffer;
	inputs.meshlet_desc_buffer = pool->get_meshlet_buffer();
	inputs.instance_desc_buffer = singleton->live_instances_buffer;
	inputs.resident_vertex_buffer = pool->get_vertex_buffer();
	inputs.packed_triangles_buffer = pool->get_triangle_buffer();
	inputs.material_table_buffer = singleton->material_table.get_material_buffer();
	inputs.visible_cluster_count = singleton->pending_cluster_total;
	inputs.live_surface_count = singleton->pending_surfaces.size();
	inputs.material_count = singleton->material_table.get_material_count();
	inputs.active_bucket_count = 1u;

	FrameParams frame;
	const Projection cam_proj = p_render_data->scene_data->get_cam_projection();
	Projection prev_corr;
	prev_corr.set_depth_correction(p_render_data->scene_data->flip_y);
	const Projection prev_proj = prev_corr * p_render_data->scene_data->prev_cam_projection;
	frame.view_proj = cam_proj * Projection(p_render_data->scene_data->cam_transform.affine_inverse());
	frame.prev_view_proj = prev_proj * Projection(p_render_data->scene_data->prev_cam_transform.affine_inverse());
	frame.camera_position = p_render_data->scene_data->cam_transform.origin;
	frame.proj_scale_y = float(internal_size.height) * 0.5f * Math::abs(p_render_data->scene_data->cam_projection.columns[1][1]);
	frame.exposure = 1.0f;
	frame.viewport_size = internal_size;
	frame.clear_background_depth = p_clear_depth;
	if (VisbufPass::is_live_hiz_enabled() && p_render_buffers->has_hiz_pyramid()) {
		frame.hiz_texture = p_render_buffers->get_hiz_texture(0);
		frame.hiz_size = p_render_buffers->get_hiz_size();
		frame.hiz_mipmaps = p_render_buffers->get_hiz_mipmaps();
	} else {
		frame.hiz_texture = RID();
		frame.hiz_size = Size2i();
		frame.hiz_mipmaps = 0;
	}

	Vector3 sun_view_dir;
	Color sun_col;
	float sun_energy = 0.0f;
	if (LightStorage::get_singleton() && LightStorage::get_singleton()->get_primary_directional_light(p_render_data->directional_light_count, sun_view_dir, sun_col, sun_energy)) {
		frame.sun_direction = p_render_data->scene_data->cam_transform.basis.xform(sun_view_dir).normalized();
		frame.sun_color = sun_col;
		frame.sun_intensity = MAX(sun_energy, 0.0f);
	} else {
		frame.sun_intensity *= p_render_data->scene_data->get_current_exposure_normalization();
	}

	const RenderSceneDataRD::AmbientState &amb = p_render_data->scene_data->get_current_ambient();
	const float exp_norm = p_render_data->scene_data->get_current_exposure_normalization();
	frame.sun_color.a = CLAMP(float(amb.color.x + amb.color.y + amb.color.z) * (1.0f / 3.0f) * MAX(amb.sky_energy, 0.25f) * exp_norm, 0.02f, 2.0f);

	rd->draw_command_begin_label("VGeo VisBuf Live Depth");
	RENDER_TIMESTAMP("VisBuf Classify");
	singleton->clear_visbuf(p_render_buffers);
	singleton->classify_clusters(inputs, frame);
	RENDER_TIMESTAMP("VisBuf Visibility");
	singleton->rasterize_sw(p_render_buffers, inputs, frame);
	const bool hw_ran = singleton->rasterize_hw(p_render_buffers, inputs, frame);
	if (p_clear_depth && singleton->_use_hw_rop() && !hw_ran) {
		rd->draw_command_end_label();
		return false;
	}
	RENDER_TIMESTAMP("VisBuf Depth Export");
	singleton->export_depth(p_render_buffers, p_depth_framebuffer, frame);
	rd->draw_command_end_label();

	singleton->live_frame_inputs = inputs;
	singleton->live_frame_params = frame;
	singleton->live_depth_ready = true;
	return true;
}

void VisbufPass::execute_resolve_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_color_texture, RID p_normal_roughness_texture, RID p_velocity_texture, RID p_sky_sh_buffer, RID p_radiance_texture, const float p_fog_color_density[4], const float p_fog_params[4], bool p_separate_specular) {
	if (!singleton || !singleton->live_depth_ready || p_color_texture.is_null()) {
		return;
	}
	singleton->live_frame_inputs.material_table_buffer = singleton->material_table.get_material_buffer();
	singleton->live_frame_inputs.material_count = singleton->material_table.get_material_count();
	singleton->live_sky_sh_buffer = p_sky_sh_buffer;
	LightStorage *ls_init = LightStorage::get_singleton();
	singleton->live_shadow_atlas = ls_init ? ls_init->directional_shadow_get_texture() : RID();
	singleton->live_radiance_texture = p_radiance_texture;
	singleton->live_far_shadow_buffer = (ls_init && ls_init->has_far_shadow()) ? ls_init->get_far_shadow_buffer() : RID();
	for (int i = 0; i < 4; i++) {
		singleton->live_far_shadow_textures[i] = (ls_init && ls_init->has_far_shadow()) ? ls_init->get_directional_far_shadow_textures()[i] : RID();
	}
	singleton->live_resolve_ubo = {};

	if (p_render_data && p_render_data->scene_data) {
		FrameParams &frame = singleton->live_frame_params;
		const Transform3D view_xform = p_render_data->scene_data->cam_transform.affine_inverse();
		_store_transform_col_major(view_xform, singleton->live_resolve_ubo.view_matrix);
		Vector3 sun_view_dir;
		Color sun_col;
		float sun_energy = 0.0f;
		LightStorage *ls = LightStorage::get_singleton();
		if (ls && ls->get_primary_directional_light(p_render_data->directional_light_count, sun_view_dir, sun_col, sun_energy)) {
			frame.sun_direction = p_render_data->scene_data->cam_transform.basis.xform(sun_view_dir).normalized();
			frame.sun_color = sun_col;
			frame.sun_intensity = MAX(sun_energy, 0.0f);
			const Vector3 sun_view_norm = sun_view_dir.is_zero_approx() ? Vector3(0.0f, 1.0f, 0.0f) : sun_view_dir.normalized();
			singleton->live_resolve_ubo.sun_view_dir[0] = float(sun_view_norm.x);
			singleton->live_resolve_ubo.sun_view_dir[1] = float(sun_view_norm.y);
			singleton->live_resolve_ubo.sun_view_dir[2] = float(sun_view_norm.z);
			float sh_opacity = 0.0f, sh_fade_from = 0.0f, sh_fade_to = 0.0f, cs_str = 0.0f, cs_exp = 1.0f;
			RID cs_tex;
			const bool has_sh = ls->get_primary_directional_shadow_data(p_render_data->directional_light_count,
					singleton->live_resolve_ubo.shadow_matrices,
					singleton->live_resolve_ubo.shadow_split_offsets,
					singleton->live_resolve_ubo.shadow_bias,
					singleton->live_resolve_ubo.shadow_normal_bias,
					sh_opacity, sh_fade_from, sh_fade_to,
					singleton->live_resolve_ubo.cloud_shadow_u,
					singleton->live_resolve_ubo.cloud_shadow_v,
					singleton->live_resolve_ubo.cloud_shadow_plane,
					cs_str, cs_exp, cs_tex);
			singleton->live_resolve_ubo.shadow_params[0] = sh_opacity;
			singleton->live_resolve_ubo.shadow_params[1] = sh_fade_from;
			singleton->live_resolve_ubo.shadow_params[2] = sh_fade_to;
			singleton->live_resolve_ubo.shadow_params[3] = (has_sh && singleton->live_shadow_atlas.is_valid()) ? 1.0f : 0.0f;
			singleton->live_cloud_shadow_texture = cs_tex;
			singleton->live_resolve_ubo.cloud_shadow_params[0] = cs_tex.is_valid() ? cs_str : 0.0f;
			singleton->live_resolve_ubo.cloud_shadow_params[1] = cs_exp;
		}
		singleton->live_resolve_ubo.cloud_shadow_params[2] = float(p_render_data->scene_data->taa_jitter.x);
		singleton->live_resolve_ubo.cloud_shadow_params[3] = float(p_render_data->scene_data->taa_jitter.y);
		const RenderSceneDataRD::AmbientState &amb = p_render_data->scene_data->get_current_ambient();
		singleton->live_resolve_ubo.ambient_color_mix[0] = float(amb.color.x);
		singleton->live_resolve_ubo.ambient_color_mix[1] = float(amb.color.y);
		singleton->live_resolve_ubo.ambient_color_mix[2] = float(amb.color.z);
		singleton->live_resolve_ubo.ambient_color_mix[3] = amb.sky_mix;
		const float border = p_render_data->scene_data->radiance_border_size;
		const float max_lod = RendererSceneRenderRD::get_singleton() ? float(MAX(RendererSceneRenderRD::get_singleton()->get_roughness_layers() - 1, 1)) : 7.0f;
		singleton->live_resolve_ubo.radiance_params[0] = border;
		singleton->live_resolve_ubo.radiance_params[1] = 1.0f - border * 2.0f;
		singleton->live_resolve_ubo.radiance_params[2] = max_lod;
		singleton->live_resolve_ubo.radiance_params[3] = p_radiance_texture.is_valid() ? 1.0f : 0.0f;
		frame.sun_color.a = amb.sky_energy;
		const float exp_n = p_render_data->scene_data->get_current_exposure_normalization();
		if (p_fog_color_density && p_fog_params) {
			singleton->live_resolve_ubo.fog_color_density[0] = p_fog_color_density[0] * exp_n;
			singleton->live_resolve_ubo.fog_color_density[1] = p_fog_color_density[1] * exp_n;
			singleton->live_resolve_ubo.fog_color_density[2] = p_fog_color_density[2] * exp_n;
			singleton->live_resolve_ubo.fog_color_density[3] = p_fog_color_density[3];
			for (int k = 0; k < 4; k++) {
				singleton->live_resolve_ubo.fog_params[k] = p_fog_params[k];
			}
		} else {
			for (int k = 0; k < 4; k++) {
				singleton->live_resolve_ubo.fog_color_density[k] = 0.0f;
				singleton->live_resolve_ubo.fog_params[k] = 0.0f;
			}
		}
	}

	ResolveTargets targets;
	targets.color_texture = p_color_texture;
	targets.normal_roughness_texture = p_normal_roughness_texture;
	targets.velocity_texture = p_velocity_texture;
	targets.separate_specular = p_separate_specular;

	RD *rd = RD::get_singleton();
	rd->draw_command_begin_label("VGeo VisBuf Live Resolve");
	RENDER_TIMESTAMP("VisBuf Resolve");
	if (singleton->live_frame_inputs.active_bucket_count > 1u) {
		singleton->classify_tiles(p_render_buffers, singleton->live_frame_inputs, singleton->live_frame_params);
	}
	singleton->resolve_materials(p_render_buffers, singleton->live_frame_inputs, singleton->live_frame_params, targets);
	rd->draw_command_end_label();
	singleton->_log_telemetry(singleton->live_frame_params.viewport_size);
}

void VisbufPass::shutdown_singleton() {
	if (singleton) {
		memdelete(singleton);
		singleton = nullptr;
	}
	VisbufGeometryPool::shutdown_singleton();
}
