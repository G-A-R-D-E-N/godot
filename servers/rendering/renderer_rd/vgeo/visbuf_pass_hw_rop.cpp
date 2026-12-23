/**************************************************************************/
/*  visbuf_pass_hw_rop.cpp                                                */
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

#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

RID VisbufPass::_ensure_hw_rop_framebuffer(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (p_render_buffers.is_null()) {
		return RID();
	}
	RID payload_tex = p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
	RID depth_tex = p_render_buffers->get_depth_texture();
	if (payload_tex.is_null() || depth_tex.is_null()) {
		return RID();
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, RID());

	if (hw_rop_framebuffer.is_valid() && hw_rop_payload_texture == payload_tex && hw_rop_depth_texture == depth_tex && rd->framebuffer_is_valid(hw_rop_framebuffer)) {
		return hw_rop_framebuffer;
	}
	if (hw_rop_framebuffer.is_valid()) {
		if (rd->framebuffer_is_valid(hw_rop_framebuffer)) {
			rd->free_rid(hw_rop_framebuffer);
		}
		hw_rop_framebuffer = RID();
	}
	Vector<RID> attachments;
	attachments.push_back(payload_tex);
	attachments.push_back(depth_tex);
	hw_rop_framebuffer = rd->framebuffer_create(attachments);
	hw_rop_payload_texture = payload_tex;
	hw_rop_depth_texture = depth_tex;
	return hw_rop_framebuffer;
}

bool VisbufPass::rasterize_hw(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame, bool p_second_look) {
	const bool hw_rop = _use_hw_rop();
	if (!initialized || (!hw_rop && !use_int64_atomics) || p_inputs.visible_cluster_count == 0 || p_inputs.material_table_buffer.is_null() || material_table.get_hw_bindless_uniform_set().is_null()) {
		return false;
	}
	RID target_fb = hw_rop ? _ensure_hw_rop_framebuffer(p_render_buffers) : empty_hw_framebuffer;
	if (target_fb.is_null()) {
		return false;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(usc, false);

	const int active = _active_variant();
	const RID vis_tex_a = hw_rop ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32);
	const RID vis_tex_b = (hw_rop || use_int64_atomics) ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
	const RID hw_keys[8] = { p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.instance_desc_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, vis_tex_a, vis_tex_b, p_inputs.material_table_buffer };
	RID uniform_set = cached_hw_set.set;
	if (!cached_hw_set.matches(hw_keys, 8, rd)) {
		RID shader = hw_vis_shader.version_get_shader(hw_vis_version, active);
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_inputs.visible_clusters_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_inputs.meshlet_desc_buffer);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.instance_desc_buffer);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.resident_vertex_buffer);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.packed_triangles_buffer);
		RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
		if (hw_rop) {
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u7);
		} else if (use_int64_atomics) {
			RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, vis_tex_a);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u7);
		} else {
			RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, vis_tex_a);
			RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, vis_tex_b);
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

	RD::FramebufferFormatID fb_fmt = rd->framebuffer_get_format(target_fb);
	RID pipeline = hw_vis_pipelines[active].get_render_pipeline(RD::INVALID_ID, fb_fmt);
	ERR_FAIL_COND_V(pipeline.is_null(), false);

	RID opaque_pipeline;
	RID opaque_us;
	if (hw_rop) {
		opaque_pipeline = hw_vis_opaque_pipeline.get_render_pipeline(RD::INVALID_ID, fb_fmt);
		ERR_FAIL_COND_V(opaque_pipeline.is_null(), false);
		const RID op_keys[6] = { p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.instance_desc_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, p_inputs.material_table_buffer };
		opaque_us = cached_hw_opaque_set.set;
		if (!cached_hw_opaque_set.matches(op_keys, 6, rd)) {
			RID op_shader = hw_vis_shader.version_get_shader(hw_vis_version, ATOMIC_VARIANT_MAX);
			RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_inputs.visible_clusters_buffer);
			RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_inputs.meshlet_desc_buffer);
			RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.instance_desc_buffer);
			RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.resident_vertex_buffer);
			RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.packed_triangles_buffer);
			RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
			opaque_us = usc->get_cache(op_shader, 0, u0, u1, u2, u3, u4, u7);
			cached_hw_opaque_set.store(opaque_us, op_keys, 6);
		}
	}

	RD::DrawListID dl = RD::INVALID_ID;
	if (hw_rop) {
		static const Vector<Color> clear_colors = { Color(0.0f, 0.0f, 0.0f, 0.0f) };
		BitField<RD::DrawFlags> draw_flags = RD::DRAW_DEFAULT_ALL;
		if (!p_second_look) {
			draw_flags = p_frame.clear_background_depth
					? BitField<RD::DrawFlags>(RD::DRAW_CLEAR_COLOR_0 | RD::DRAW_CLEAR_DEPTH)
					: BitField<RD::DrawFlags>(RD::DRAW_CLEAR_COLOR_0);
		}
		dl = rd->draw_list_begin(target_fb, draw_flags, clear_colors, 0.0f);
	} else {
		dl = rd->draw_list_begin(target_fb, RD::DRAW_IGNORE_ALL);
	}
	const uint32_t first_draw = p_second_look ? max_clusters_capacity * HW_DRAW_STRIDE : 0u;
	const bool indirect_cnt = rd->has_feature(RD::SUPPORTS_DRAW_INDIRECT_COUNT);
	auto emit_draw = [&](RID p_pipe, RID p_us0, RID p_us1, RID p_draw_buf, uint32_t p_count_off) {
		rd->draw_list_bind_render_pipeline(dl, p_pipe);
		rd->draw_list_bind_uniform_set(dl, p_us0, 0);
		if (p_us1.is_valid()) {
			rd->draw_list_bind_uniform_set(dl, p_us1, 1);
		}
		rd->draw_list_set_push_constant(dl, &pc, sizeof(pc));
		if (indirect_cnt) {
			rd->draw_list_draw_indirect_count(dl, false, p_draw_buf, first_draw, hw_draw_count_buffer, p_count_off, p_inputs.visible_cluster_count, HW_DRAW_STRIDE);
		} else {
			rd->draw_list_draw_indirect(dl, false, p_draw_buf, first_draw, p_inputs.visible_cluster_count, HW_DRAW_STRIDE);
		}
	};
	const uint32_t count_offset = (p_second_look ? 3u : 0u) * sizeof(uint32_t);
	const uint32_t alpha_count_offset = (p_second_look ? 14u : 2u) * sizeof(uint32_t);
	if (hw_rop) {
		emit_draw(opaque_pipeline, opaque_us, RID(), hw_indirect_draws_buffer, count_offset);
		emit_draw(pipeline, uniform_set, material_table.get_hw_bindless_uniform_set(), hw_alpha_indirect_draws_buffer, alpha_count_offset);
	} else {
		emit_draw(pipeline, uniform_set, material_table.get_hw_bindless_uniform_set(), hw_indirect_draws_buffer, 0);
	}
	rd->draw_list_end();
	return true;
}

void VisbufPass::export_depth(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_depth_framebuffer, const FrameParams &p_frame) {
	if (_use_hw_rop()) {
		return;
	}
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

bool VisbufPass::try_submit_live_multimesh(uint32_t p_meshlet_offset, uint32_t p_meshlet_count, const Transform3D &p_parent_xform, RID p_multimesh_rid, RID p_material_rid, bool p_double_sided, float p_fade_alpha, bool p_alpha_clip, uint32_t p_cached_mat_id, uint32_t *r_inst_idx, uint32_t *r_inst_key) {
	if (!singleton || p_meshlet_count == 0 || p_multimesh_rid.is_null()) {
		return false;
	}
	MeshStorage *ms = MeshStorage::get_singleton();
	if (!ms) {
		return false;
	}
	const uint32_t mat_id = (p_cached_mat_id != UINT32_MAX) ? p_cached_mat_id : singleton->material_table.get_or_register_material(p_material_rid, false, p_alpha_clip);
	if (mat_id == UINT32_MAX || !singleton->material_table.is_material_bindless_ready(mat_id, p_alpha_clip)) {
		return false;
	}
	const uint32_t hw_flags = (p_alpha_clip ? 1u : 0u) | (singleton->material_table.material_has_depth_offset(mat_id) ? 2u : 0u);
	const uint32_t inst_key = (p_double_sided ? 1u : 0u) | (hw_flags << 1u);
	const float clamped_fade = CLAMP(p_fade_alpha, 0.0f, 1.0f);
	const float ds_flag = p_double_sided ? 1.0f : 0.0f;
	const float clip_flag = float(hw_flags);
	uint32_t inst_count = 0;
	const float *baked_descs = ms->multimesh_get_visbuf_baked_descs(p_multimesh_rid, p_parent_xform, inst_count);
	if (!baked_descs || inst_count == 0) {
		return false;
	}
	const uint64_t total_clusters = uint64_t(inst_count) * uint64_t(p_meshlet_count);
	if (get_lod_error_px() <= 0.0f && singleton->pending_cluster_total + total_clusters > MAX_LIVE_CLUSTERS) {
		return false;
	}
	uint32_t base_inst = UINT32_MAX;
	if (r_inst_idx && r_inst_key && *r_inst_idx != UINT32_MAX && *r_inst_key == inst_key) {
		base_inst = *r_inst_idx;
	} else {
		if (singleton->pending_instances.size() + inst_count > MAX_LIVE_INSTANCES) {
			return false;
		}
		base_inst = singleton->pending_instances.size();
		singleton->pending_instances.resize(base_inst + inst_count);
		PendingInstanceDescGpu *dst_inst = singleton->pending_instances.ptr() + base_inst;
		memcpy(dst_inst, baked_descs, uint64_t(inst_count) * sizeof(PendingInstanceDescGpu));
		if (inst_key != 0u || clamped_fade != 1.0f) {
			for (uint32_t i = 0; i < inst_count; i++) {
				dst_inst[i].scale_and_flags[1] = ds_flag;
				dst_inst[i].scale_and_flags[2] = clamped_fade;
				dst_inst[i].scale_and_flags[3] = clip_flag;
			}
		}
		if (r_inst_idx && r_inst_key && *r_inst_idx == UINT32_MAX) {
			*r_inst_idx = base_inst;
			*r_inst_key = inst_key;
		}
	}
	const uint32_t base_surf = singleton->pending_surfaces.size();
	if (base_surf + inst_count > MAX_LIVE_INSTANCES) {
		return false;
	}
	singleton->pending_surfaces.resize(base_surf + inst_count);
	PendingClusterRefGpu *dst_surf = singleton->pending_surfaces.ptr() + base_surf;
	for (uint32_t i = 0; i < inst_count; i++) {
		dst_surf[i] = { p_meshlet_offset, base_inst + i, p_meshlet_count, mat_id };
	}
	singleton->pending_cluster_total += total_clusters;
	singleton->pending_surface_count++;
	return true;
}
