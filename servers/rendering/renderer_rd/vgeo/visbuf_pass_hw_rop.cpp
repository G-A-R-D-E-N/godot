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

bool VisbufPass::rasterize_hw(Ref<RenderSceneBuffersRD> p_render_buffers, const SceneInputs &p_inputs, const FrameParams &p_frame) {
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
		const BitField<RD::DrawFlags> draw_flags = p_frame.clear_background_depth
				? BitField<RD::DrawFlags>(RD::DRAW_CLEAR_COLOR_0 | RD::DRAW_CLEAR_DEPTH)
				: BitField<RD::DrawFlags>(RD::DRAW_CLEAR_COLOR_0);
		dl = rd->draw_list_begin(target_fb, draw_flags, clear_colors, 0.0f);
	} else {
		dl = rd->draw_list_begin(target_fb, RD::DRAW_IGNORE_ALL);
	}
	const bool indirect_cnt = rd->has_feature(RD::SUPPORTS_DRAW_INDIRECT_COUNT);
	auto emit_draw = [&](RID p_pipe, RID p_us0, RID p_us1, RID p_draw_buf, uint32_t p_count_off) {
		rd->draw_list_bind_render_pipeline(dl, p_pipe);
		rd->draw_list_bind_uniform_set(dl, p_us0, 0);
		if (p_us1.is_valid()) {
			rd->draw_list_bind_uniform_set(dl, p_us1, 1);
		}
		rd->draw_list_set_push_constant(dl, &pc, sizeof(pc));
		if (indirect_cnt) {
			rd->draw_list_draw_indirect_count(dl, false, p_draw_buf, 0, hw_draw_count_buffer, p_count_off, p_inputs.visible_cluster_count, 4 * sizeof(uint32_t));
		} else {
			rd->draw_list_draw_indirect(dl, false, p_draw_buf, 0, p_inputs.visible_cluster_count, 4 * sizeof(uint32_t));
		}
	};
	// Byte offset of HwDrawCountBuffer::alpha_count in vgeo_classify.glsl.
	static constexpr uint32_t HW_ALPHA_DRAW_COUNT_OFFSET = 2u * sizeof(uint32_t);
	if (hw_rop) {
		emit_draw(opaque_pipeline, opaque_us, RID(), hw_indirect_draws_buffer, 0);
		emit_draw(pipeline, uniform_set, material_table.get_hw_bindless_uniform_set(), hw_alpha_indirect_draws_buffer, HW_ALPHA_DRAW_COUNT_OFFSET);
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

bool VisbufPass::try_submit_live_multimesh(uint32_t p_meshlet_offset, uint32_t p_meshlet_count, const Transform3D &p_parent_xform, const float *p_xform_data, uint32_t p_inst_count, uint32_t p_stride, RID p_material_rid, bool p_double_sided, float p_fade_alpha, bool p_alpha_clip, uint32_t p_cached_mat_id) {
	if (!singleton || p_meshlet_count == 0 || !p_xform_data || p_inst_count == 0 || p_stride < 12) {
		return false;
	}
	const uint64_t total_clusters = uint64_t(p_inst_count) * uint64_t(p_meshlet_count);
	if (singleton->pending_instances.size() + p_inst_count > MAX_LIVE_INSTANCES || singleton->pending_cluster_total + total_clusters > MAX_LIVE_CLUSTERS) {
		return false;
	}
	const uint32_t mat_id = (p_cached_mat_id != UINT32_MAX) ? p_cached_mat_id : singleton->material_table.get_or_register_material(p_material_rid);
	if (mat_id == UINT32_MAX) {
		return false;
	}
	const float clamped_fade = CLAMP(p_fade_alpha, 0.0f, 1.0f);
	const float clip_flag = float((p_alpha_clip ? 1u : 0u) | (singleton->material_table.material_has_depth_offset(mat_id) ? 2u : 0u));
	const float ds_flag = p_double_sided ? 1.0f : 0.0f;
	const uint32_t base_inst = singleton->pending_instances.size();
	const uint32_t base_surf = singleton->pending_surfaces.size();
	singleton->pending_instances.resize(base_inst + p_inst_count);
	singleton->pending_surfaces.resize(base_surf + p_inst_count);
	PendingInstanceDescGpu *dst_inst = singleton->pending_instances.ptr() + base_inst;
	PendingClusterRefGpu *dst_surf = singleton->pending_surfaces.ptr() + base_surf;

	const Basis &pb = p_parent_xform.basis;
	const float pb00 = float(pb.rows[0][0]), pb01 = float(pb.rows[0][1]), pb02 = float(pb.rows[0][2]);
	const float pb10 = float(pb.rows[1][0]), pb11 = float(pb.rows[1][1]), pb12 = float(pb.rows[1][2]);
	const float pb20 = float(pb.rows[2][0]), pb21 = float(pb.rows[2][1]), pb22 = float(pb.rows[2][2]);
	const float pox = float(p_parent_xform.origin.x), poy = float(p_parent_xform.origin.y), poz = float(p_parent_xform.origin.z);
	const bool ident_basis = (pb00 == 1.0f && pb01 == 0.0f && pb02 == 0.0f && pb10 == 0.0f && pb11 == 1.0f && pb12 == 0.0f && pb20 == 0.0f && pb21 == 0.0f && pb22 == 1.0f);
	if (ident_basis) {
		for (uint32_t i = 0; i < p_inst_count; i++) {
			const float *d = p_xform_data + i * p_stride;
			float *m = dst_inst[i].model_matrix;
			m[0] = d[0];
			m[1] = d[4];
			m[2] = d[8];
			m[3] = 0.0f;
			m[4] = d[1];
			m[5] = d[5];
			m[6] = d[9];
			m[7] = 0.0f;
			m[8] = d[2];
			m[9] = d[6];
			m[10] = d[10];
			m[11] = 0.0f;
			m[12] = pox + d[3];
			m[13] = poy + d[7];
			m[14] = poz + d[11];
			m[15] = 1.0f;
			const float sx2 = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
			const float sy2 = m[4] * m[4] + m[5] * m[5] + m[6] * m[6];
			const float sz2 = m[8] * m[8] + m[9] * m[9] + m[10] * m[10];
			dst_inst[i].scale_and_flags[0] = MAX(Math::sqrt(MAX(MAX(sx2, sy2), sz2)), 1e-4f);
			dst_inst[i].scale_and_flags[1] = ds_flag;
			dst_inst[i].scale_and_flags[2] = clamped_fade;
			dst_inst[i].scale_and_flags[3] = clip_flag;
			dst_surf[i] = { p_meshlet_offset, base_inst + i, p_meshlet_count, mat_id };
		}
	} else {
		for (uint32_t i = 0; i < p_inst_count; i++) {
			const float *d = p_xform_data + i * p_stride;
			float *m = dst_inst[i].model_matrix;
			m[0] = pb00 * d[0] + pb01 * d[4] + pb02 * d[8];
			m[1] = pb10 * d[0] + pb11 * d[4] + pb12 * d[8];
			m[2] = pb20 * d[0] + pb21 * d[4] + pb22 * d[8];
			m[3] = 0.0f;
			m[4] = pb00 * d[1] + pb01 * d[5] + pb02 * d[9];
			m[5] = pb10 * d[1] + pb11 * d[5] + pb12 * d[9];
			m[6] = pb20 * d[1] + pb21 * d[5] + pb22 * d[9];
			m[7] = 0.0f;
			m[8] = pb00 * d[2] + pb01 * d[6] + pb02 * d[10];
			m[9] = pb10 * d[2] + pb11 * d[6] + pb12 * d[10];
			m[10] = pb20 * d[2] + pb21 * d[6] + pb22 * d[10];
			m[11] = 0.0f;
			m[12] = pox + pb00 * d[3] + pb01 * d[7] + pb02 * d[11];
			m[13] = poy + pb10 * d[3] + pb11 * d[7] + pb12 * d[11];
			m[14] = poz + pb20 * d[3] + pb21 * d[7] + pb22 * d[11];
			m[15] = 1.0f;
			const float sx2 = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
			const float sy2 = m[4] * m[4] + m[5] * m[5] + m[6] * m[6];
			const float sz2 = m[8] * m[8] + m[9] * m[9] + m[10] * m[10];
			dst_inst[i].scale_and_flags[0] = MAX(Math::sqrt(MAX(MAX(sx2, sy2), sz2)), 1e-4f);
			dst_inst[i].scale_and_flags[1] = ds_flag;
			dst_inst[i].scale_and_flags[2] = clamped_fade;
			dst_inst[i].scale_and_flags[3] = clip_flag;
			dst_surf[i] = { p_meshlet_offset, base_inst + i, p_meshlet_count, mat_id };
		}
	}
	singleton->pending_cluster_total += uint32_t(total_clusters);
	singleton->pending_surface_count++;
	return true;
}
