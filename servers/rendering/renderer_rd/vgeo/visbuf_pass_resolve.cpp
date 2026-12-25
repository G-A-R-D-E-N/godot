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
#include "servers/rendering/renderer_rd/effects/ss_effects.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_seen_depth.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/storage/utilities.h"

using namespace RendererRD;

namespace {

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
		WARN_PRINT_ONCE("The material table was not ready after the cluster depth was drawn. The clusters stay unlit in this picture.");
		return;
	}

	uint32_t output_flags = own_surface_flags;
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
		vel_tex = dummy_velocity_tex;
	}
	RID alb_tex = p_targets.albedo_texture;
	if (alb_tex.is_valid()) {
		output_flags |= 4u;
	} else {
		alb_tex = dummy_rgba8_tex;
	}
	const RID added_mirror_tex = p_targets.added_mirror_texture.is_valid() ? p_targets.added_mirror_texture : p_targets.color_texture;
	const RID mirror_weight_tex = p_targets.mirror_weight_texture.is_valid() ? p_targets.mirror_weight_texture : dummy_rgba8_tex;
	if (p_targets.separate_specular || p_targets.clear_alpha) {
		output_flags |= 16u;
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/reflections/horizon_geometric")) {
		output_flags |= 64u;
	}
	static const bool specular_occlusion = GLOBAL_GET("rendering/reflections/specular_occlusion/enabled");
	if (specular_occlusion && (GLOBAL_GET_CACHED(int, "rendering/reflections/provider_mask") & 16) != 0) {
		output_flags |= 1024u;
	}
	output_flags |= CLAMP(GLOBAL_GET_CACHED(uint32_t, "rendering/occlusion/visbuf_debug_view"), 0u, 3u) << 8u;
	RID water_mask = live_water_mask;
	if (water_mask.is_valid()) {
		output_flags |= 128u;
	} else {
		water_mask = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK);
	}
	if (nr_tex.is_null() || vel_tex.is_null() || alb_tex.is_null()) {
		WARN_PRINT_ONCE("A picture buffer was missing after the cluster depth was drawn. The clusters stay unlit in this picture.");
		return;
	}
	RID feedback_buffer = material_table.get_feedback_buffer();
	if (feedback_buffer.is_valid()) {
		output_flags |= 32u;
	} else {
		if (dummy_feedback_buffer.is_null()) {
			dummy_feedback_buffer = rd->storage_buffer_create(16u);
		}
		feedback_buffer = dummy_feedback_buffer;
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

	output_flags |= live_own_light.output_flags;
	const bool normals_only = output_flags & OWN_LIGHT_NORMALS_ONLY;
	if (normals_only) {
		output_flags &= ~32u;
	}
	rd->buffer_update(own_light_ubo, 0, sizeof(OwnLightUBO), &live_own_light.numbers);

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
	if (sh_atlas.is_null() || shadow_sampler.is_null() || clamp_linear_sampler.is_null() || sh_buf.is_null() || rad_tex.is_null() || fs_tex[0].is_null() || cloud_tex.is_null() || live_dfg_texture.is_null() || live_aerial_texture.is_null() || live_volume_texture.is_null() || own_surface_textures[0].is_null()) {
		WARN_PRINT_ONCE("A light texture was missing after the cluster depth was drawn. The clusters stay unlit in this picture.");
		return;
	}

	const bool single_vis_tex = _use_hw_rop() || use_int64_atomics;
	const RID vis_tex_a = p_render_buffers->get_texture(RB_SCOPE_VISBUF, _use_hw_rop() ? RB_VISBUF_PAYLOAD32 : (use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32));
	const RID vis_tex_b = single_vis_tex ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
	const RID instance_params_buffer = MaterialStorage::get_singleton()->global_shader_uniforms_get_storage_buffer();
	LocalVector<RID> r_keys = { vis_tex_a, vis_tex_b, p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.placements_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, p_inputs.material_table_buffer, p_targets.color_texture, nr_tex, vel_tex, alb_tex, added_mirror_tex, mirror_weight_tex, sh_atlas, sh_buf, rad_tex, fs_buf, fs_tex[0], fs_tex[1], fs_tex[2], fs_tex[3], cloud_tex, live_dfg_texture, live_aerial_texture, live_volume_texture, feedback_buffer, water_mask, instance_params_buffer, p_inputs.batches_buffer, own_surface_textures[0], own_surface_textures[1], own_surface_textures[2], own_surface_textures[3] };
	for (const RD::Uniform &uniform : live_own_light.uniforms) {
		for (uint32_t i = 0; i < uniform.get_id_count(); i++) {
			r_keys.push_back(uniform.get_id(i));
		}
	}
	CachedPassSet &cached_set = normals_only ? cached_normals_set : cached_resolve_set;
	RID uniform_set = cached_set.set;
	if (!cached_set.matches(r_keys.ptr(), r_keys.size(), rd)) {
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.visible_clusters_buffer);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.meshlet_desc_buffer);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.placements_buffer);
		RD::Uniform u5(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_inputs.resident_vertex_buffer);
		RD::Uniform u6(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, p_inputs.packed_triangles_buffer);
		RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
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
		RD::Uniform u25(RD::UNIFORM_TYPE_TEXTURE, 25, live_dfg_texture);
		RD::Uniform u26(RD::UNIFORM_TYPE_TEXTURE, 26, live_aerial_texture);
		RD::Uniform u27(RD::UNIFORM_TYPE_TEXTURE, 27, live_volume_texture);
		RD::Uniform u28(RD::UNIFORM_TYPE_STORAGE_BUFFER, 28, feedback_buffer);
		RD::Uniform u29(RD::UNIFORM_TYPE_TEXTURE, 29, water_mask);
		RD::Uniform u46(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 46, own_surface_ubo);
		RD::Uniform u47(RD::UNIFORM_TYPE_STORAGE_BUFFER, 47, instance_params_buffer);
		RD::Uniform u48(RD::UNIFORM_TYPE_STORAGE_BUFFER, 48, p_inputs.batches_buffer);
		RD::Uniform u49(RD::UNIFORM_TYPE_TEXTURE, 49, own_surface_textures[0]);
		RD::Uniform u50(RD::UNIFORM_TYPE_TEXTURE, 50, own_surface_textures[1]);
		RD::Uniform u51(RD::UNIFORM_TYPE_TEXTURE, 51, own_surface_textures[2]);
		RD::Uniform u52(RD::UNIFORM_TYPE_TEXTURE, 52, own_surface_textures[3]);

		LocalVector<RD::Uniform> uniforms = { u2, u3, u4, u5, u6, u7, u9, u10, u11, u12, u13, u14, u15, u16, u17, u18, u19, u20, u21, u22, u23, u24, u25, u26, u27, u28, u29, u46, u47, u48, u49, u50, u51, u52 };
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 0, vis_tex_a));
		if (!single_vis_tex) {
			uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 1, vis_tex_b));
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 30, own_light_ubo));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 55, added_mirror_tex));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 56, mirror_weight_tex));
		for (const RD::Uniform &uniform : live_own_light.uniforms) {
			uniforms.push_back(uniform);
		}
		uniform_set = usc->get_cache_vec(shader, 0, uniforms);
		cached_set.store(uniform_set, r_keys.ptr(), r_keys.size());
	}

	RID pipeline = material_resolve_pipelines[active];
	RID lamp_pipeline;
	if (GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_resolve_variants")) {
		ResolveVariantKey key;
		key.shader = shader;
		key.known_switches = RESOLVE_VARIANT_SWITCHES;
		key.switches = output_flags & RESOLVE_VARIANT_SWITCHES;
		RID variant;
		if (!normals_only && GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_resolve_variants_know_all")) {
			const OwnLightUBO &numbers = live_own_light.numbers;
			ResolveVariantKey full_key;
			full_key.shader = shader;
			full_key.known_switches = UINT32_MAX;
			full_key.switches = output_flags;
			full_key.knows_numbers = true;
			full_key.shader_choices = numbers.shader_choices;
			full_key.effects = numbers.ss_effects_flags & live_own_light.known_effects;
			full_key.light_facts = numbers.suns | (numbers.has_area_lights << 16) | (numbers.multi_bounce << 17) | (numbers.opens_engine_mirror << 18);
			if ((output_flags & OWN_LIGHT_LAMPS) && GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_resolve_lamps_last")) {
				full_key.light_facts |= OWN_FACT_LAMPS_LAST;
			}
			if ((output_flags & OWN_LIGHT_LAMPS) && (output_flags & OWN_LIGHT_SKIP_COVERED) && GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_resolve_lamp_tiles")) {
				ResolveVariantKey tiles_key = full_key;
				tiles_key.light_facts |= OWN_FACT_TILES_WITH_LAMPS;
				lamp_pipeline = material_resolve_variants.get_pipeline(tiles_key, tiles_key.hash(), false, RSE::PIPELINE_SOURCE_SPECIALIZATION);
				tiles_key.switches &= ~OWN_LIGHT_LAMPS;
				tiles_key.light_facts = (full_key.light_facts & ~OWN_FACT_LAMPS_LAST) | OWN_FACT_TILES_WITHOUT_LAMPS;
				variant = material_resolve_variants.get_pipeline(tiles_key, tiles_key.hash(), false, RSE::PIPELINE_SOURCE_SPECIALIZATION);
				if (variant.is_null() || lamp_pipeline.is_null()) {
					variant = RID();
					lamp_pipeline = RID();
				}
			}
			if (variant.is_null()) {
				variant = material_resolve_variants.get_pipeline(full_key, full_key.hash(), false, RSE::PIPELINE_SOURCE_SPECIALIZATION);
			}
		}
		if (variant.is_null()) {
			variant = material_resolve_variants.get_pipeline(key, key.hash(), false, RSE::PIPELINE_SOURCE_SPECIALIZATION);
		}
		if (variant.is_valid()) {
			pipeline = variant;
		}
	}

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, pipeline);
	rd->compute_list_bind_uniform_set(cl, uniform_set, 0);
	rd->compute_list_bind_uniform_set(cl, material_table.get_bindless_uniform_set(), 1);
	MaterialResolvePushConstant pc = {};
	pc.visible_cluster_count = p_inputs.visible_cluster_count;
	pc.material_count = p_inputs.material_count;
	pc.output_flags = output_flags;
	pc.feedback_pixel = uint32_t(rd->get_frames_drawn() * 7u) & 15u;
	rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
	rd->compute_list_dispatch(cl, uint32_t(allocated_tile_grid.width), uint32_t(allocated_tile_grid.height), 1u);
	if (lamp_pipeline.is_valid()) {
		rd->compute_list_add_barrier(cl);
		rd->compute_list_bind_compute_pipeline(cl, lamp_pipeline);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch(cl, uint32_t(allocated_tile_grid.width), uint32_t(allocated_tile_grid.height), 1u);
	}
	rd->compute_list_end();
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

float VisbufPass::_get_proj_scale_y(const RenderDataRD *p_render_data, const Size2i &p_internal_size) {
	return float(p_internal_size.height) * 0.5f * Math::abs(p_render_data->scene_data->cam_projection.columns[1][1]);
}

static uint64_t last_live_frame = 0;

void VisbufPass::begin_live_frame(const RenderDataRD *p_render_data, bool p_leads) {
	if (!is_visbuf_hybrid_enabled()) {
		return;
	}
	if (!singleton) {
		singleton = memnew(VisbufPass);
		singleton->pending_batches.reserve(4096);
	}
	singleton->pending_batches.clear();
	singleton->pending_bin_draws.clear();
	singleton->pending_surface_count = 0;
	singleton->pending_cluster_total = 0;
	singleton->pending_least_drawn = 0;
	singleton->draws_kept = false;
	singleton->live_depth_ready = false;
	singleton->_flush_placements();
	singleton->material_table.begin_frame();
	VisbufStepChooser::View &step_view = singleton->step_view;
	for (int axis = 0; axis < 3; axis++) {
		step_view.camera[axis] = float(p_render_data->scene_data->cam_transform.origin[axis]);
	}
	step_view.error_per_meter = MAX(get_lod_error_px(), 0.0f) / MAX(_get_proj_scale_y(p_render_data, p_render_data->render_buffers->get_internal_size()), 1e-4f);
	VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists();
	if (p_leads && pool && pool->get_step_chooser()) {
		pool->choose_steps(step_view);
	}
	MeshStorage::drain_visbuf_completed_builds();
	last_live_frame = RSG::rasterizer->get_frame_number();
}

void VisbufPass::take_builds_without_live_frame() {
	if (!is_visbuf_hybrid_enabled() || RSG::rasterizer->get_frame_number() <= last_live_frame + 1u) {
		return;
	}
	MeshStorage::drain_visbuf_completed_builds();
	if (VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists()) {
		pool->flush_uploads();
	}
}

void VisbufPass::drop_live_submissions() {
	if (singleton) {
		singleton->draws_kept = false;
		singleton->pending_batches.clear();
		singleton->pending_bin_draws.clear();
		singleton->pending_surface_count = 0;
		singleton->pending_cluster_total = 0;
		singleton->pending_least_drawn = 0;
		singleton->live_depth_ready = false;
	}
}

uint64_t VisbufPass::get_live_material_epoch() {
	return singleton ? singleton->material_table.get_current_epoch() : 0u;
}

uint32_t VisbufPass::resolve_live_material_id(RID p_material_rid, bool p_uses_vertex, bool p_alpha_clip, bool p_depth_only) {
	return singleton ? singleton->material_table.get_or_register_material(p_material_rid, p_uses_vertex, p_alpha_clip, p_depth_only) : UINT32_MAX;
}

bool VisbufPass::material_may_have_holes(uint32_t p_material_id) {
	return !singleton || singleton->material_table.material_may_have_holes(p_material_id);
}

uint32_t VisbufPass::get_blank_material_id() {
	return singleton ? singleton->material_table.get_blank_material() : UINT32_MAX;
}

uint32_t VisbufPass::get_live_material_state(RID p_material_rid, bool p_uses_vertex, bool p_alpha_clip, bool p_depth_only) {
	return singleton ? singleton->material_table.get_material_state(p_material_rid, p_uses_vertex, p_alpha_clip, p_depth_only) : uint32_t(VisbufMaterialTable::STATE_PATH_OFF);
}

bool VisbufPass::has_live_submissions() {
	return GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_draw_surfaces") && singleton && singleton->_get_listed_batches() > 0u;
}

bool VisbufPass::is_hw_rop_active() {
	return singleton && singleton->initialized && singleton->_use_hw_rop();
}

static void _use_pyramid(const Ref<RenderSceneBuffersRD> &p_render_buffers, const Projection &p_view_proj, VisbufPass::FrameParams &r_frame) {
	const RD::TextureFormat format = p_render_buffers->get_texture_format(RB_SCOPE_UNIFIED_HIZ, RB_TEX_HIZ);
	r_frame.hiz_texture = p_render_buffers->get_texture_slice(RB_SCOPE_UNIFIED_HIZ, RB_TEX_HIZ, 0, 0, 1, format.mipmaps);
	r_frame.hiz_size = Size2i(format.width, format.height);
	r_frame.hiz_mipmaps = format.mipmaps;
	r_frame.hiz_first_mip = p_render_buffers->has_full_size_hiz() ? 0u : 1u;
	r_frame.hiz_view_proj = p_view_proj;
}

bool VisbufPass::execute_depth_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer, bool p_clear_depth, bool p_look_again_later, bool p_pyramid_without_copy) {
	if (!singleton || singleton->_get_listed_batches() == 0u || !p_render_data || !p_render_data->scene_data || p_render_buffers.is_null() || p_depth_framebuffer.is_null()) {
		return false;
	}
	const Size2i internal_size = p_render_buffers->get_internal_size();
	if (internal_size.width <= 0 || internal_size.height <= 0) {
		return false;
	}
	if (!singleton->ensure_buffers(p_render_buffers, internal_size) || (!singleton->_use_hw_rop() && !singleton->use_int64_atomics)) {
		return false;
	}
	singleton->material_table.set_texture_filter(p_render_buffers->get_sampler_mipmap_bias(), uint32_t(p_render_buffers->get_sampler_anisotropy()));
	const int active = singleton->_active_variant();
	RID resolve_shader = singleton->material_resolve_shader.version_get_shader(singleton->material_resolve_version, active);
	RID hw_shader = singleton->hw_vis_shader.version_get_shader(singleton->hw_vis_version, active);
	if (!singleton->material_table.flush_and_prepare(resolve_shader, hw_shader)) {
		return false;
	}
	VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton();
	if (!singleton->_flush_placements() || !pool->flush_uploads() || pool->get_meshlet_buffer().is_null() || singleton->placements_buffer.is_null()) {
		return false;
	}

	RD *rd = RD::get_singleton();
	if (!singleton->_upload_batches()) {
		return false;
	}

	SceneInputs inputs;
	inputs.visible_clusters_buffer = singleton->live_clusters_buffer;
	inputs.batches_buffer = singleton->batches_buffer;
	inputs.meshlet_desc_buffer = pool->get_meshlet_buffer();
	inputs.placements_buffer = singleton->placements_buffer;
	inputs.resident_vertex_buffer = pool->get_vertex_buffer();
	inputs.packed_triangles_buffer = pool->get_triangle_buffer();
	inputs.material_table_buffer = singleton->material_table.get_material_buffer();
	inputs.visible_cluster_count = uint32_t(MIN(singleton->_get_listed_clusters(), uint64_t(MAX_LIVE_CLUSTERS)));
	inputs.uses_placement_tree = singleton->placement_tree_used;
	inputs.first_batch = singleton->draws_kept && !singleton->placement_tree_used ? 0u : singleton->kept_batches.size();
	inputs.batch_count = singleton->kept_batches.size() + singleton->outside_batches.size() + singleton->pending_batches.size() - inputs.first_batch;
	inputs.material_count = singleton->material_table.get_material_count();

	FrameParams frame;
	const Projection cam_proj = p_render_data->scene_data->get_cam_projection();
	Projection prev_corr;
	prev_corr.set_depth_correction(p_render_data->scene_data->flip_y);
	const Projection prev_proj = prev_corr * p_render_data->scene_data->prev_cam_projection;
	frame.view_proj = cam_proj * Projection(p_render_data->scene_data->cam_transform.affine_inverse());
	frame.prev_view_proj = prev_proj * Projection(p_render_data->scene_data->prev_cam_transform.affine_inverse());
	frame.projection = cam_proj;
	frame.cam_transform = p_render_data->scene_data->cam_transform;
	frame.camera_position = frame.cam_transform.origin;
	frame.proj_scale_y = _get_proj_scale_y(p_render_data, internal_size);
	frame.exposure = 1.0f;
	frame.viewport_size = internal_size;
	frame.clear_background_depth = p_clear_depth;
	const bool looks_twice = VisbufPass::is_live_hiz_enabled();
	if (looks_twice && singleton->pyramid_owner == p_render_buffers->get_instance_id() && p_render_buffers->has_texture(RB_SCOPE_UNIFIED_HIZ, RB_TEX_HIZ)) {
		_use_pyramid(p_render_buffers, singleton->pyramid_view_proj, frame);
	}
	singleton->pyramid_owner = ObjectID();
	singleton->pyramid_without_copy = p_pyramid_without_copy;

	Vector3 sun_view_dir;
	Color sun_col;
	float sun_energy = 0.0f;
	if (LightStorage::get_singleton() && LightStorage::get_singleton()->get_primary_directional_light(p_render_data->directional_light_count, sun_view_dir, sun_col, sun_energy)) {
		frame.sun_direction = p_render_data->scene_data->cam_transform.basis.xform(sun_view_dir).normalized();
		frame.sun_color = sun_col;
		frame.sun_intensity = MAX(sun_energy, 0.0f);
	} else {
		frame.sun_intensity = 0.0f;
	}

	const RenderSceneDataRD::AmbientState &amb = p_render_data->scene_data->get_current_ambient();
	const float exp_norm = p_render_data->scene_data->get_current_exposure_normalization();
	frame.sun_color.a = CLAMP(float(amb.color.x + amb.color.y + amb.color.z) * (1.0f / 3.0f) * MAX(amb.sky_energy, 0.25f) * exp_norm, 0.02f, 2.0f);

	PictureViewGpu picture_view = { make_view(frame.projection, frame.cam_transform) };
	ViewGpu &view = picture_view.view;
	view.camera_high[3] = (singleton->pending_bin_draws.is_empty() ? 63.0f : 7.0f) + float(uint32_t(p_render_data->scene_data->taa_frame_count) & 15u) / 16.0f;
	view.camera_low[3] = CLAMP(GLOBAL_GET_CACHED(float, "rendering/occlusion/visbuf_equal_depth_step"), 0.0f, 10.0f) * 1e-7f;
	if (p_render_buffers->get_use_taa() || RSE::scaling_3d_mode_type(p_render_buffers->get_scaling_3d_mode()) == RSE::VIEWPORT_SCALING_3D_TYPE_TEMPORAL) {
		const float soft_cut = GLOBAL_GET_CACHED(float, "rendering/occlusion/visbuf_soft_cut");
		const float cut_mip_back = GLOBAL_GET_CACHED(float, "rendering/occlusion/visbuf_cut_mip_back");
		const float cut_keep_thin = GLOBAL_GET_CACHED(float, "rendering/occlusion/visbuf_cut_keep_thin");
		picture_view.cut_bits = (uint32_t(CLAMP(cut_keep_thin * 63.0f + 0.5f, 0.0f, 63.0f)) << 2) | (uint32_t(CLAMP(soft_cut * 32.0f + 0.5f, 0.0f, 255.0f)) << 16) | (uint32_t(CLAMP(cut_mip_back * 64.0f + 0.5f, 0.0f, 255.0f)) << 24);
	}
	rd->buffer_update(singleton->view_ubo, 0, sizeof(picture_view), &picture_view);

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
	rd->draw_command_end_label();

	singleton->live_frame_inputs = inputs;
	singleton->live_frame_params = frame;
	singleton->live_depth_ready = true;
	singleton->look_again_waits = looks_twice && hw_ran;
	if (!p_look_again_later) {
		finish_depth_pass(p_render_data, p_render_buffers, p_depth_framebuffer);
	}
	return true;
}

void VisbufPass::finish_depth_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer) {
	ERR_FAIL_COND(!singleton || !singleton->live_depth_ready);
	const SceneInputs &inputs = singleton->live_frame_inputs;
	FrameParams &frame = singleton->live_frame_params;
	RD *rd = RD::get_singleton();
	rd->draw_command_begin_label("VGeo VisBuf Live Depth End");
	if (singleton->look_again_waits) {
		singleton->look_again_waits = false;
		RENDER_TIMESTAMP("VisBuf Second Look");
		singleton->export_depth(p_render_buffers, p_depth_framebuffer, frame);
		SSEffects *ss_effects = SSEffects::get_singleton();
		if (ss_effects && ss_effects->build_unified_hiz(p_render_buffers, true, false, singleton->pyramid_without_copy)) {
			singleton->pyramid_owner = p_render_buffers->get_instance_id();
			singleton->pyramid_view_proj = frame.view_proj;
			p_render_buffers->set_hiz_prev_view_proj(0, p_render_data->scene_data->view_projection[0] * Projection(p_render_data->scene_data->cam_transform.affine_inverse()));
			_use_pyramid(p_render_buffers, frame.view_proj, frame);
			VisbufSeenDepth::record(p_render_data, p_render_buffers, frame.hiz_texture, frame.hiz_mipmaps, singleton->nearest_hiz_sampler);
		} else {
			frame.hiz_mipmaps = 0;
		}
		RENDER_TIMESTAMP("VisBuf Classify Again");
		singleton->classify_clusters(inputs, frame, true);
		RENDER_TIMESTAMP("VisBuf Visibility Again");
		singleton->rasterize_sw(p_render_buffers, inputs, frame);
		singleton->rasterize_hw(p_render_buffers, inputs, frame, true);
	}
	if (!singleton->pending_bin_draws.is_empty()) {
		RENDER_TIMESTAMP("VisBuf Sort By Material");
		singleton->_sort_into_bins(inputs);
	}
	RENDER_TIMESTAMP("VisBuf Depth Export");
	singleton->export_depth(p_render_buffers, p_depth_framebuffer, frame);
	rd->draw_command_end_label();
}

void VisbufPass::execute_resolve_pass(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_color_texture, RID p_normal_roughness_texture, RID p_velocity_texture, RID p_sky_sh_buffer, RID p_radiance_texture, RID p_dfg_texture, const HazeInputs &p_haze, const OwnLightInputs &p_own_light, bool p_separate_specular, bool p_clear_alpha) {
	if (!singleton || !singleton->live_depth_ready || p_color_texture.is_null()) {
		return;
	}
	singleton->live_frame_inputs.material_table_buffer = singleton->material_table.get_material_buffer();
	singleton->live_frame_inputs.material_count = singleton->material_table.get_material_count();
	singleton->live_sky_sh_buffer = p_sky_sh_buffer;
	LightStorage *ls_init = LightStorage::get_singleton();
	singleton->live_shadow_atlas = ls_init ? ls_init->directional_shadow_get_texture() : RID();
	singleton->live_radiance_texture = p_radiance_texture;
	singleton->live_dfg_texture = p_dfg_texture;
	const RID no_haze = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);
	singleton->live_aerial_texture = p_haze.aerial_texture.is_valid() ? p_haze.aerial_texture : no_haze;
	singleton->live_water_mask = p_haze.water_mask;
	singleton->live_volume_texture = p_haze.volume_texture.is_valid() ? p_haze.volume_texture : no_haze;
	singleton->live_far_shadow_buffer = (ls_init && ls_init->has_far_shadow()) ? ls_init->get_far_shadow_buffer() : RID();
	for (int i = 0; i < 4; i++) {
		singleton->live_far_shadow_textures[i] = (ls_init && ls_init->has_far_shadow()) ? ls_init->get_directional_far_shadow_textures()[i] : RID();
	}
	singleton->live_resolve_ubo = {};
	singleton->live_own_light = p_own_light;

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
			RendererSceneRenderRD *scene_render = RendererSceneRenderRD::get_singleton();
			const LightStorage::DirectionalFilter filter = ls->get_primary_directional_filter(p_render_data->directional_light_count);
			ResolveFrameUBO &ubo = singleton->live_resolve_ubo;
			ubo.sun_filter[0] = filter.radius;
			ubo.sun_filter[1] = float(scene_render->directional_soft_shadow_samples_get());
			ubo.sun_filter[2] = p_render_data->scene_data->taa_frame_count;
			ubo.sun_filter[3] = float((filter.blend_splits ? 1u : 0u) | (GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/blend_only_existing_splits") || GLOBAL_GET_CACHED(float, "rendering/lights_and_shadows/directional_shadow/split_blend_part") > 0.1f ? 2u : 0u) | (filter.fade_by_distance ? 4u : 0u) | (filter.round_zones ? 8u : 0u));
			ubo.sun_view_dir[3] = filter.split_blend_start;
			ubo.sun_filter_pixel[0] = p_render_data->scene_data->directional_shadow_pixel_size.x;
			ubo.sun_filter_pixel[1] = p_render_data->scene_data->directional_shadow_pixel_size.y;
			ubo.sun_filter_pixel[3] = float(filter.shadowed_lights);
			ubo.surface_params[2] = filter.specular;
			MaterialStorage::store_soft_shadow_kernel(scene_render->directional_soft_shadow_kernel_get(), ubo.sun_filter_kernel, scene_render->directional_soft_shadow_samples_get());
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
		if (RendererSceneRenderRD::get_singleton()->screen_space_roughness_limiter_is_active()) {
			singleton->live_resolve_ubo.surface_params[0] = RendererSceneRenderRD::get_singleton()->screen_space_roughness_limiter_get_amount();
			singleton->live_resolve_ubo.surface_params[1] = RendererSceneRenderRD::get_singleton()->screen_space_roughness_limiter_get_limit();
		}
		frame.sun_color.a = amb.sky_energy;
		memcpy(singleton->live_resolve_ubo.mirror_light, amb.mirror_light, sizeof(amb.mirror_light));
		singleton->live_resolve_ubo.sun_filter_pixel[2] = p_render_data->scene_data->z_near;
		const float exp_n = p_render_data->scene_data->get_current_exposure_normalization();
		ResolveFrameUBO &haze_ubo = singleton->live_resolve_ubo;
		for (int k = 0; k < 4; k++) {
			haze_ubo.fog_color_density[k] = p_haze.color_density[k] * (k < 3 ? exp_n : 1.0f);
			haze_ubo.fog_params[k] = p_haze.params[k];
			haze_ubo.fog_height[k] = p_haze.height[k];
			haze_ubo.aerial_haze[k] = p_haze.aerial[k];
			haze_ubo.volume_haze[k] = p_haze.volume[k];
		}
		singleton->_update_own_surface(exp_n);
	}

	ResolveTargets targets;
	targets.color_texture = p_color_texture;
	targets.normal_roughness_texture = p_normal_roughness_texture;
	targets.velocity_texture = p_velocity_texture;
	targets.separate_specular = p_separate_specular;
	targets.clear_alpha = p_clear_alpha;
	if (p_own_light.output_flags & OWN_LIGHT_MIRROR_INPUTS) {
		const BitField<RD::TextureUsageBits> usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
		targets.added_mirror_texture = p_render_buffers->create_texture(RB_SCOPE_VISBUF_MIRROR, RB_VISBUF_ADDED_MIRROR, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, usage, RD::TEXTURE_SAMPLES_1, Size2i(0, 0), 1, 1);
		targets.mirror_weight_texture = p_render_buffers->create_texture(RB_SCOPE_VISBUF_MIRROR, RB_VISBUF_MIRROR_WEIGHT, RD::DATA_FORMAT_R8G8B8A8_UNORM, usage, RD::TEXTURE_SAMPLES_1, Size2i(0, 0), 1, 1);
		RD::get_singleton()->texture_clear(targets.mirror_weight_texture, Color(0, 0, 0, 0), 0, 1, 0, 1);
		singleton->mirror_unused_pictures = 0;
	} else if (!(p_own_light.output_flags & OWN_LIGHT_NORMALS_ONLY) && p_render_buffers->has_texture(RB_SCOPE_VISBUF_MIRROR, RB_VISBUF_MIRROR_WEIGHT) && ++singleton->mirror_unused_pictures > 120) {
		singleton->mirror_unused_pictures = 0;
		p_render_buffers->clear_context(RB_SCOPE_VISBUF_MIRROR);
	}

	RD *rd = RD::get_singleton();
	rd->draw_command_begin_label("VGeo VisBuf Live Resolve");
	const bool normals_only = p_own_light.output_flags & OWN_LIGHT_NORMALS_ONLY;
	RENDER_TIMESTAMP(normals_only ? "VisBuf Normals" : "VisBuf Resolve");
	singleton->resolve_materials(p_render_buffers, singleton->live_frame_inputs, singleton->live_frame_params, targets);
	rd->draw_command_end_label();
	if (!normals_only) {
		singleton->_log_telemetry(singleton->live_frame_params.viewport_size);
	}
}

void VisbufPass::add_screen_mirror(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_color_texture, RID p_mirror, RID p_mirror_levels, RID p_exposure_texture, float p_ss_exposure, bool p_resolves) {
	struct MirrorAddPushConstant {
		int32_t size[2];
		float mirror_level_bias;
		float exposure;
		float ss_exposure;
		uint32_t resolves;
		uint32_t pad[2];
	};
	if (!singleton || !singleton->live_depth_ready || p_mirror.is_null() || !p_render_buffers->has_texture(RB_SCOPE_VISBUF_MIRROR, RB_VISBUF_MIRROR_WEIGHT)) {
		return;
	}
	RD *rd = RD::get_singleton();
	const RID shader = singleton->mirror_add_shader.version_get_shader(singleton->mirror_add_version, 0);
	ERR_FAIL_COND(singleton->mirror_add_pipeline.is_null());

	const Size2i size = p_render_buffers->get_internal_size();
	MirrorAddPushConstant push_constant = {};
	push_constant.size[0] = size.width;
	push_constant.size[1] = size.height;
	push_constant.mirror_level_bias = p_render_buffers->get_sampler_mipmap_bias();
	push_constant.exposure = singleton->live_frame_params.exposure;
	push_constant.ss_exposure = p_ss_exposure;
	push_constant.resolves = p_resolves ? 1u : 0u;

	RD::Uniform u_color(RD::UNIFORM_TYPE_IMAGE, 0, p_color_texture);
	RD::Uniform u_added(RD::UNIFORM_TYPE_TEXTURE, 1, p_render_buffers->get_texture(RB_SCOPE_VISBUF_MIRROR, RB_VISBUF_ADDED_MIRROR));
	RD::Uniform u_weight(RD::UNIFORM_TYPE_TEXTURE, 2, p_render_buffers->get_texture(RB_SCOPE_VISBUF_MIRROR, RB_VISBUF_MIRROR_WEIGHT));
	RD::Uniform u_mirror(RD::UNIFORM_TYPE_TEXTURE, 3, p_mirror);
	RD::Uniform u_levels(RD::UNIFORM_TYPE_TEXTURE, 4, p_mirror_levels);
	RD::Uniform u_exposure(RD::UNIFORM_TYPE_TEXTURE, 5, p_exposure_texture);
	RD::Uniform u_sampler(RD::UNIFORM_TYPE_SAMPLER, 6, singleton->clamp_linear_sampler);

	RENDER_TIMESTAMP("VisBuf Mirror Add");
	rd->draw_command_begin_label("VisBuf Mirror Add");
	RD::ComputeListID compute_list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(compute_list, singleton->mirror_add_pipeline);
	rd->compute_list_bind_uniform_set(compute_list, UniformSetCacheRD::get_singleton()->get_cache(shader, 0, u_color, u_added, u_weight, u_mirror, u_levels, u_exposure, u_sampler), 0);
	rd->compute_list_set_push_constant(compute_list, &push_constant, sizeof(push_constant));
	rd->compute_list_dispatch_threads(compute_list, size.width, size.height, 1);
	rd->compute_list_end();
	rd->draw_command_end_label();
}

void VisbufPass::shutdown_singleton() {
	if (singleton) {
		memdelete(singleton);
		singleton = nullptr;
	}
	VisbufGeometryPool::shutdown_singleton();
}
