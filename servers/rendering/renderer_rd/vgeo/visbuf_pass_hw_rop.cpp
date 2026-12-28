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

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_placement_tree.h"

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
	const Vector<RID> attachments = { payload_tex, depth_tex };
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
	if (mesh_shaders_ready && _rasterize_mesh(p_render_buffers, target_fb, p_inputs, p_frame, p_second_look)) {
		return true;
	}
	if (mesh_lists_used) {
		if (p_second_look) {
			return false;
		}
		classify_clusters(p_inputs, p_frame);
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(usc, false);

	const int active = _active_variant();
	const RID vis_tex_a = hw_rop ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, use_int64_atomics ? RB_VISBUF_64 : RB_VISBUF_DEPTH32);
	const RID vis_tex_b = (hw_rop || use_int64_atomics) ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_PAYLOAD32);
	const RID hw_keys[9] = { p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.placements_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, vis_tex_a, vis_tex_b, p_inputs.material_table_buffer, view_ubo };
	const RD::Uniform u9(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, draw_slots_buffer);
	RID uniform_set = cached_hw_set.set;
	if (!cached_hw_set.matches(hw_keys, 9, rd)) {
		RID shader = hw_vis_shader.version_get_shader(hw_vis_version, active);
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_inputs.visible_clusters_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_inputs.meshlet_desc_buffer);
		RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.placements_buffer);
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.resident_vertex_buffer);
		RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.packed_triangles_buffer);
		RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
		RD::Uniform u8(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, view_ubo);
		if (hw_rop) {
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u7, u8, u9);
		} else if (use_int64_atomics) {
			RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, vis_tex_a);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u7, u8, u9);
		} else {
			RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, vis_tex_a);
			RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, vis_tex_b);
			uniform_set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8, u9);
		}
		cached_hw_set.store(uniform_set, hw_keys, 9);
	}

	RD::FramebufferFormatID fb_fmt = rd->framebuffer_get_format(target_fb);
	RID opaque_us;
	if (hw_rop) {
		const RID op_keys[7] = { p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.placements_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, p_inputs.material_table_buffer, view_ubo };
		opaque_us = cached_hw_opaque_set.set;
		if (!cached_hw_opaque_set.matches(op_keys, 7, rd)) {
			RID op_shader = hw_vis_shader.version_get_shader(hw_vis_version, ATOMIC_VARIANT_MAX);
			RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_inputs.visible_clusters_buffer);
			RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, p_inputs.meshlet_desc_buffer);
			RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, p_inputs.placements_buffer);
			RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, p_inputs.resident_vertex_buffer);
			RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.packed_triangles_buffer);
			RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
			RD::Uniform u8(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, view_ubo);
			opaque_us = usc->get_cache(op_shader, 0, u0, u1, u2, u3, u4, u7, u8, u9);
			cached_hw_opaque_set.store(opaque_us, op_keys, 7);
		}
	}

	RID pipelines[4];
	for (int kind = hw_rop ? 0 : 2; kind < 4; kind++) {
		pipelines[kind] = (kind >= 2 ? hw_vis_pipelines : hw_vis_opaque_pipelines)[kind & 1].get_render_pipeline(RD::INVALID_ID, fb_fmt);
		ERR_FAIL_COND_V(pipelines[kind].is_null(), false);
	}
	_sort_draw_lists(p_inputs, p_second_look);

	RD::DrawListID dl = RD::INVALID_ID;
	if (hw_rop) {
		const Color clear_color(0.0f, 0.0f, 0.0f, 0.0f);
		BitField<RD::DrawFlags> draw_flags = RD::DRAW_DEFAULT_ALL;
		if (!p_second_look) {
			draw_flags = p_frame.clear_background_depth
					? BitField<RD::DrawFlags>(RD::DRAW_CLEAR_COLOR_0 | RD::DRAW_CLEAR_DEPTH)
					: BitField<RD::DrawFlags>(RD::DRAW_CLEAR_COLOR_0);
		}
		dl = rd->draw_list_begin(target_fb, draw_flags, VectorView(&clear_color, 1), 0.0f);
	} else {
		dl = rd->draw_list_begin(target_fb, RD::DRAW_IGNORE_ALL);
	}
	const uint32_t first_list = p_second_look ? DRAW_LISTS : 0u;
	const HwVisPushConstant push_constant = _make_hw_vis_push_constant(p_frame.viewport_size, first_list);
	for (int kind = hw_rop ? 0 : 2; kind < 4; kind++) {
		const bool alpha = kind >= 2;
		rd->draw_list_bind_render_pipeline(dl, pipelines[kind]);
		rd->draw_list_bind_uniform_set(dl, alpha ? uniform_set : opaque_us, 0);
		if (alpha) {
			rd->draw_list_bind_uniform_set(dl, material_table.get_hw_bindless_uniform_set(), 1);
		}
		if (!hw_rop) {
			rd->draw_list_set_push_constant(dl, &push_constant, sizeof(push_constant));
		}
		rd->draw_list_draw_indirect(dl, false, draw_lists_buffer, DRAW_LISTS_HEADER + (first_list + kind * DRAW_KIND_LISTS) * HW_DRAW_STRIDE, DRAW_KIND_LISTS, HW_DRAW_STRIDE);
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

static void _split_scalar(real_t p_value, float *r_high, float *r_low) {
#ifdef REAL_T_IS_DOUBLE
	MaterialStorage::split_double(p_value, r_high, r_low);
#else
	*r_high = p_value;
	*r_low = 0.0f;
#endif
}

VisbufPass::PlacementGpu VisbufPass::make_placement(const Transform3D &p_xform) {
	PlacementGpu placement = {};
	for (int row = 0; row < 3; row++) {
		for (int column = 0; column < 3; column++) {
			placement.rows[row][column] = p_xform.basis.rows[row][column];
		}
	}
	for (int axis = 0; axis < 3; axis++) {
		_split_scalar(p_xform.origin[axis], &placement.rows[axis][3], &placement.low_origin[axis]);
	}
	const Basis squared = p_xform.basis.transposed() * p_xform.basis;
	real_t largest = 0.0;
	for (int row = 0; row < 3; row++) {
		largest = MAX(largest, squared.rows[row].abs().dot(Vector3(1, 1, 1)));
	}
	const float scale = MAX(float(Math::sqrt(largest)), 1e-4f);
	placement.signed_scale = p_xform.basis.determinant() < 0.0 ? -scale : scale;
	return placement;
}

VisbufPass::ViewGpu VisbufPass::make_view(const Projection &p_projection, const Transform3D &p_cam_transform) {
	ViewGpu view = {};
	_store_projection(p_projection, view.projection);
	_store_projection(Projection(Transform3D(p_cam_transform.affine_inverse().basis, Vector3())), view.rotation);
	for (int axis = 0; axis < 3; axis++) {
		_split_scalar(-p_cam_transform.origin[axis], &view.camera_high[axis], &view.camera_low[axis]);
	}
	return view;
}

void VisbufPass::release_placements(Placements &r_placements) {
	if (singleton && r_placements.count > 0) {
		singleton->placement_ranges.give_back(r_placements.from, r_placements.count);
	}
	r_placements = Placements();
}

static Transform3D _get_copy_xform(const float *p_values) {
	const float *d = p_values;
	return Transform3D(Basis(d[0], d[1], d[2], d[4], d[5], d[6], d[8], d[9], d[10]), Vector3(d[3], d[7], d[11]));
}

bool VisbufPass::_update_placements(Placements &r_placements, const Transform3D &p_xform, RID p_multimesh) {
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	const uint32_t version = p_multimesh.is_valid() ? mesh_storage->multimesh_get_visbuf_xform_version(p_multimesh) : 0u;
	if (!r_placements.moved && r_placements.multimesh_version == version) {
		return r_placements.count > 0;
	}

	uint32_t count = 1;
	uint32_t stride = 0;
	const float *xforms = nullptr;
	if (p_multimesh.is_valid()) {
		count = 0;
		xforms = mesh_storage->multimesh_get_visbuf_xforms(p_multimesh, count, stride);
		if (!xforms) {
			count = 0;
		}
	}
	if (count != r_placements.count) {
		release_placements(r_placements);
		if (count > 0) {
			r_placements.from = placement_ranges.take(count, UINT32_MAX / sizeof(PlacementGpu));
			ERR_FAIL_COND_V(r_placements.from == UINT32_MAX, false);
			r_placements.count = count;
		}
	}
	r_placements.moved = false;
	r_placements.multimesh_version = version;
	if (count == 0) {
		return false;
	}

	if (!placement_uploads.is_empty() && placement_uploads[placement_uploads.size() - 1].from + placement_uploads[placement_uploads.size() - 1].count == r_placements.from) {
		placement_uploads[placement_uploads.size() - 1].count += count;
	} else {
		placement_uploads.push_back({ r_placements.from, count });
	}
	LocalVector<PlacementGpu> &data = placement_upload_data;
	const uint32_t first = data.size();
	data.resize(first + count);
	r_placements.largest_scale = 0.0f;
	for (uint32_t i = 0; i < count; i++) {
		data[first + i] = make_placement(xforms ? p_xform * _get_copy_xform(xforms + i * stride) : p_xform);
		r_placements.largest_scale = MAX(r_placements.largest_scale, Math::abs(data[first + i].signed_scale));
	}
	return true;
}

bool VisbufPass::_flush_placements() {
	if (placement_uploads.is_empty()) {
		return true;
	}
	if (!VisbufGeometryPool::ensure_gpu_buffer(placements_buffer, placements_capacity, placement_ranges.get_end(), sizeof(PlacementGpu), 131072u)) {
		return false;
	}
	static_assert(sizeof(PlacementGpu) == sizeof(VisbufStepChooser::Placement));
	const VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists();
	VisbufStepChooser *step_chooser = pool ? pool->get_step_chooser() : nullptr;
	RD *rd = RD::get_singleton();
	uint32_t first = 0;
	for (const PlacementUpload &upload : placement_uploads) {
		if (placement_tree) {
			placement_tree->note_placements(upload.from, placement_upload_data.ptr() + first, upload.count);
		}
		if (step_chooser) {
			step_chooser->note_placements(upload.from, placement_upload_data.ptr() + first, upload.count);
		}
		if (upload.from < placements_capacity) {
			const uint32_t count = MIN(upload.count, placements_capacity - upload.from);
			rd->buffer_update(placements_buffer, upload.from * uint32_t(sizeof(PlacementGpu)), count * uint32_t(sizeof(PlacementGpu)), placement_upload_data.ptr() + first);
		}
		first += upload.count;
	}
	placements_written += first;
	placement_uploads.clear();
	placement_upload_data.clear();
	return true;
}

bool VisbufPass::has_fine_step(Placements *r_used, const Transform3D &p_xform, RID p_multimesh, const AABB &p_box, float p_scale, uint32_t p_meshlet_offset, float p_tree_error, bool p_accepts_missing_room, bool p_already_kept) {
	const VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists();
	if (!singleton || !pool || !pool->get_step_chooser()) {
		return true;
	}
	const VisbufStepChooser::View &view = singleton->step_view;
	const Vector3 camera(view.camera[0], view.camera[1], view.camera[2]);
	const real_t distance = camera.distance_to(camera.clamp(p_box.position, p_box.position + p_box.size));
	const real_t lod_distance = view.orthogonal ? real_t(1.0) : distance;
	bool is_fine = p_tree_error <= 0.0f || (p_multimesh.is_null() && p_tree_error * MAX(Math::abs(p_scale), 1e-4f) <= lod_distance * view.error_per_meter);
	const bool notes_use = r_used && !p_already_kept && pool->collects_step_uses();
	if (is_fine && !notes_use) {
		return true;
	}
	VisbufStepChooser::Copies copies;
	bool lacks_room = false;
	if (!pool->find_step_tree(p_meshlet_offset, copies, lacks_room)) {
		return true;
	}
	if (notes_use && singleton->_update_placements(*r_used, p_xform, p_multimesh)) {
		copies.from = r_used->from;
		copies.count = r_used->count;
		pool->get_step_chooser()->see_once(copies);
	}
	if (is_fine || (lacks_room && p_accepts_missing_room)) {
		return true;
	}
	uint32_t count = 1;
	uint32_t stride = 0;
	const float *xforms = p_multimesh.is_valid() ? MeshStorage::get_singleton()->multimesh_get_visbuf_xforms(p_multimesh, count, stride) : nullptr;
	if (p_multimesh.is_valid() && !xforms) {
		return true;
	}
	const bool placements_ready = xforms && r_used && singleton->_update_placements(*r_used, p_xform, p_multimesh);
	if (placements_ready && p_tree_error * r_used->largest_scale <= (view.orthogonal ? 1.0f : (float(distance) - copies.sphere[3] * r_used->largest_scale)) * view.error_per_meter) {
		return true;
	}
	if (count > 0 && view.error_per_meter <= 0.0f) {
		return false;
	}
	const float required_ratio = count > 0 ? (p_tree_error / view.error_per_meter + copies.sphere[3]) : 0.0f;
	const float raw_limit = (placements_ready && r_used->largest_scale > 0.0f && required_ratio > 0.0f) ? (required_ratio * MAX(r_used->largest_scale, 1e-4f) * 1.001f + 1e-3f) : 0.0f;
	const bool has_scale_bound = !view.orthogonal && raw_limit > 0.0f && raw_limit < 1e15f;
	const float max_limit_sq = has_scale_bound ? (raw_limit * raw_limit) : 0.0f;
	const float px00 = float(p_xform.basis.rows[0][0]);
	const float px01 = float(p_xform.basis.rows[0][1]);
	const float px02 = float(p_xform.basis.rows[0][2]);
	const float px10 = float(p_xform.basis.rows[1][0]);
	const float px11 = float(p_xform.basis.rows[1][1]);
	const float px12 = float(p_xform.basis.rows[1][2]);
	const float px20 = float(p_xform.basis.rows[2][0]);
	const float px21 = float(p_xform.basis.rows[2][1]);
	const float px22 = float(p_xform.basis.rows[2][2]);
	const float ox = float(p_xform.origin.x) - view.camera[0];
	const float oy = float(p_xform.origin.y) - view.camera[1];
	const float oz = float(p_xform.origin.z) - view.camera[2];
	is_fine = true;
	for (uint32_t i = 0; i < count && is_fine; i++) {
		if (has_scale_bound) {
			const float *d = xforms + i * stride;
			const float lx = d[0] * copies.sphere[0] + d[1] * copies.sphere[1] + d[2] * copies.sphere[2] + d[3];
			const float ly = d[4] * copies.sphere[0] + d[5] * copies.sphere[1] + d[6] * copies.sphere[2] + d[7];
			const float lz = d[8] * copies.sphere[0] + d[9] * copies.sphere[1] + d[10] * copies.sphere[2] + d[11];
			const float dx = px00 * lx + px01 * ly + px02 * lz + ox;
			const float dy = px10 * lx + px11 * ly + px12 * lz + oy;
			const float dz = px20 * lx + px21 * ly + px22 * lz + oz;
			const float dist_sq = dx * dx + dy * dy + dz * dz;
			if (dist_sq > max_limit_sq && Math::is_finite(dist_sq)) {
				continue;
			}
		}
		const PlacementGpu placement = make_placement(xforms ? p_xform * _get_copy_xform(xforms + i * stride) : p_xform);
		VisbufStepChooser::Placement values;
		memcpy(&values, &placement, sizeof(values));
		is_fine = p_tree_error * VisbufStepChooser::SAFETY <= VisbufStepChooser::get_allowed_error(values, copies.sphere, view);
	}
	return is_fine;
}

bool VisbufPass::try_submit_surface(Placements &r_placements, const Transform3D &p_xform, RID p_multimesh, uint32_t p_meshlet_offset, uint32_t p_meshlet_count, float p_tree_error, uint32_t p_material_id, bool p_double_sided, bool p_alpha_clip, float p_fade_alpha, uint32_t p_instance_row, uint32_t p_bin) {
	if (!singleton || p_meshlet_count == 0) {
		return false;
	}
	const uint32_t placement_count = p_multimesh.is_valid() ? MeshStorage::get_singleton()->multimesh_get_instances_to_draw(p_multimesh) : 1u;
	const uint64_t total_clusters = uint64_t(placement_count) * uint64_t(p_meshlet_count);
	const uint64_t least_drawn = get_lod_error_px() > 0.0f ? uint64_t(placement_count) : total_clusters;
	const uint64_t least_pending = singleton->pending_least_drawn + least_drawn;
	const uint64_t room = singleton->_get_list_room();
	if (least_pending + (singleton->draws_kept ? singleton->_get_least_kept() : 0u) > room) {
		singleton->kept_lacks_room = singleton->kept_lacks_room || least_pending <= room;
		return false;
	}
	if (!singleton->_update_placements(r_placements, p_xform, p_multimesh)) {
		return false;
	}
	SurfaceBatchGpu batch = {};
	batch.meshlet_offset = p_meshlet_offset;
	batch.meshlet_count = p_meshlet_count;
	batch.material_id = p_material_id;
	batch.draw_flags = (p_double_sided ? 1u : 0u) | (p_alpha_clip ? 2u : 0u) | (singleton->material_table.material_has_depth_offset(p_material_id) ? 4u : 0u) |
			(uint32_t(Math::round(CLAMP(p_fade_alpha, 0.0f, 1.0f) * 65535.0f)) << 8u);
	batch.instance_row = p_instance_row;
	batch.bin = p_bin;
	batch.tree_error = p_tree_error;
	for (uint32_t first = 0; first < r_placements.count; first += BATCH_PLACEMENTS) {
		batch.placement_offset = r_placements.from + first;
		batch.placement_count = MIN(r_placements.count - first, BATCH_PLACEMENTS);
		singleton->pending_batches.push_back(batch);
	}
	singleton->pending_cluster_total += total_clusters;
	singleton->pending_least_drawn += least_drawn;
	singleton->pending_surface_count++;
	return true;
}

bool VisbufPass::set_bin(uint32_t p_bin) {
	if (!singleton) {
		return false;
	}
	if (p_bin >= MAX_BINS) {
		WARN_PRINT_ONCE(vformat("All %d material places of the cluster pass are taken. Objects with further materials are drawn one by one, which is much slower.", MAX_BINS));
		return false;
	}
	LocalVector<BinDrawGpu> &draws = singleton->pending_bin_draws;
	if (draws.size() < (p_bin + 1u) * BIN_SIZE_CLASSES) {
		draws.resize_initialized((p_bin + 1u) * BIN_SIZE_CLASSES);
	}
	for (uint32_t size_class = 0; size_class < BIN_SIZE_CLASSES; size_class++) {
		draws[p_bin * BIN_SIZE_CLASSES + size_class] = { (size_class + 1u) * BIN_TRIANGLE_STEP * 3u, 0u, 0u, 0u };
	}
	return true;
}

RID VisbufPass::get_bin_draw_set(RID p_shader, uint32_t p_set, RID p_instance_rows) {
	const SceneInputs &inputs = singleton->live_frame_inputs;
	const RID keys[7] = { singleton->sorted_clusters_buffer, inputs.meshlet_desc_buffer, inputs.placements_buffer, inputs.resident_vertex_buffer, inputs.packed_triangles_buffer, singleton->view_ubo, p_instance_rows };
	CachedPassSet &cached_set = singleton->cached_draw_set;
	if (!cached_set.matches(keys, 7, RD::get_singleton())) {
		const RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, keys[0]);
		const RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, keys[1]);
		const RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, keys[2]);
		const RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, keys[3]);
		const RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, keys[4]);
		const RD::Uniform u5(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 5, keys[5]);
		const RD::Uniform u6(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, keys[6]);
		cached_set.store(UniformSetCacheRD::get_singleton()->get_cache(p_shader, p_set, u0, u1, u2, u3, u4, u5, u6), keys, 7);
	}
	return cached_set.set;
}

void VisbufPass::draw_bin(RD::DrawListID p_draw_list, uint32_t p_bin) {
	RD::get_singleton()->draw_list_draw_indirect(p_draw_list, false, singleton->bin_draws_buffer, p_bin * BIN_SIZE_CLASSES * sizeof(BinDrawGpu), BIN_SIZE_CLASSES, sizeof(BinDrawGpu));
}
