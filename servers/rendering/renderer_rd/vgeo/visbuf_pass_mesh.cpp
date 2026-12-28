/**************************************************************************/
/*  visbuf_pass_mesh.cpp                                                  */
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

VisbufPass::HwVisPushConstant VisbufPass::_make_hw_vis_push_constant(const Size2i &p_viewport_size, uint32_t p_first_list) {
	HwVisPushConstant push_constant = {};
	push_constant.half_viewport[0] = float(p_viewport_size.width) * 0.5f;
	push_constant.half_viewport[1] = float(p_viewport_size.height) * 0.5f;
	push_constant.first_list = p_first_list;
	return push_constant;
}

void VisbufPass::_init_mesh_shaders() {
	if (!is_visbuf_mesh_shaders_enabled()) {
		return;
	}
	RD *rd = RD::get_singleton();
	if (!rd->has_feature(RD::SUPPORTS_MESH_SHADERS) || rd->limit_get(RD::LIMIT_MAX_MESH_OUTPUT_VERTICES) < 64u || rd->limit_get(RD::LIMIT_MAX_MESH_OUTPUT_PRIMITIVES) < 128u || rd->limit_get(RD::LIMIT_MAX_MESH_WORKGROUP_COUNT_X) < 64u || rd->limit_get(RD::LIMIT_MAX_MESH_WORKGROUP_COUNT_Y) < MAX_LIVE_CLUSTERS / 64u) {
		WARN_PRINT("The device does not support the mesh shaders asked for by rendering/occlusion/visbuf_mesh_shaders. Clusters are drawn with vertex shaders.");
		return;
	}

	const uint64_t preferred_size = rd->limit_get(RD::LIMIT_MAX_PREFERRED_MESH_WORKGROUP_INVOCATIONS);
	const int group_size = preferred_size >= 128u ? 128 : (preferred_size >= 64u ? 64 : 32);
	Vector<String> modes;
	modes.push_back("\n");
	modes.push_back("\n#define USE_INT64_ATOMIC\n");
	modes.push_back("\n#define USE_HW_ROP\n");
	modes.push_back("\n#define USE_HW_ROP\n#define USE_HW_ROP_OPAQUE\n");
	const bool hw_rop = _use_hw_rop();
	const bool lists_direct = hw_rop && is_mesh_lists_direct_enabled();
	mesh_vis_shader.initialize(modes, get_geometry_defines() + vformat("\n#define MESH_GROUP_SIZE %d\n", group_size) + (lists_direct ? "\n#define USE_MESH_LISTS\n" : ""));

	const int active = _active_variant();
	for (int i = 0; i < modes.size(); i++) {
		mesh_vis_shader.set_variant_enabled(i, i == active || (hw_rop && i == ATOMIC_VARIANT_MAX));
	}
	mesh_vis_version = mesh_vis_shader.version_create();
	Vector<String> args_modes;
	args_modes.push_back("\n");
	mesh_args_shader.initialize(args_modes);
	mesh_args_version = mesh_args_shader.version_create();

	const RID args_shader = mesh_args_shader.version_get_shader(mesh_args_version, 0);
	const RID shaders[2] = {
		mesh_vis_shader.version_get_shader(mesh_vis_version, active),
		hw_rop ? mesh_vis_shader.version_get_shader(mesh_vis_version, ATOMIC_VARIANT_MAX) : RID(),
	};
	ERR_FAIL_COND_MSG(args_shader.is_null() || shaders[0].is_null() || (hw_rop && shaders[1].is_null()), "The mesh shaders of the visibility pass did not compile. Clusters are drawn with vertex shaders.");
	mesh_args_pipeline = rd->compute_pipeline_create(args_shader);
	ERR_FAIL_COND(mesh_args_pipeline.is_null());

	RD::PipelineRasterizationState raster_state;
	raster_state.front_face = RD::POLYGON_FRONT_FACE_CLOCKWISE;

	RD::PipelineDepthStencilState depth_state;
	depth_state.enable_depth_test = hw_rop;
	depth_state.enable_depth_write = hw_rop;
	if (hw_rop) {
		depth_state.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;
	}

	const RD::PipelineColorBlendState blend_state = RD::PipelineColorBlendState::create_disabled(hw_rop ? 1 : 0);
	for (int two_sided = 0; two_sided < 2; two_sided++) {
		raster_state.cull_mode = two_sided ? RD::POLYGON_CULL_DISABLED : RD::POLYGON_CULL_BACK;
		mesh_vis_pipelines[two_sided].setup(shaders[0], RD::RENDER_PRIMITIVE_TRIANGLES, raster_state, RD::PipelineMultisampleState(), depth_state, blend_state, 0);
		if (hw_rop) {
			mesh_vis_opaque_pipelines[two_sided].setup(shaders[1], RD::RENDER_PRIMITIVE_TRIANGLES, raster_state, RD::PipelineMultisampleState(), depth_state, blend_state, 0);
		}
	}
	mesh_draw_args_buffer = rd->storage_buffer_create(8u * HW_DRAW_STRIDE, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
	mesh_shaders_ready = mesh_draw_args_buffer.is_valid();
	mesh_lists_ready = mesh_shaders_ready && lists_direct;
}

void VisbufPass::_free_mesh_shaders() {
	mesh_shaders_ready = false;
	mesh_lists_ready = false;
	mesh_lists_used = false;
	cached_mesh_args_set.reset();
	for (int i = 0; i < 2; i++) {
		cached_mesh_sets[i].reset();
		mesh_vis_pipelines[i].clear();
		mesh_vis_opaque_pipelines[i].clear();
	}
	mesh_args_pipeline = RID();
	if (mesh_draw_args_buffer.is_valid()) {
		RD::get_singleton()->free_rid(mesh_draw_args_buffer);
		mesh_draw_args_buffer = RID();
	}
	if (mesh_vis_version.is_valid()) {
		mesh_vis_shader.version_free(mesh_vis_version);
		mesh_vis_version = RID();
	}
	if (mesh_args_version.is_valid()) {
		mesh_args_shader.version_free(mesh_args_version);
		mesh_args_version = RID();
	}
}

RID VisbufPass::_get_mesh_uniform_set(int p_pass, int p_variant, RID p_visbuf_texture, const SceneInputs &p_inputs) {
	RD *rd = RD::get_singleton();
	const RID keys[10] = { p_inputs.visible_clusters_buffer, p_inputs.meshlet_desc_buffer, p_inputs.placements_buffer, p_inputs.resident_vertex_buffer, p_inputs.packed_triangles_buffer, p_inputs.material_table_buffer, view_ubo, draw_slots_buffer, draw_lists_buffer, p_visbuf_texture };
	CachedPassSet &cached_set = cached_mesh_sets[p_pass];
	if (!cached_set.matches(keys, 10, rd)) {
		RID shader = mesh_vis_shader.version_get_shader(mesh_vis_version, p_variant);
		const RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, keys[0]);
		const RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, keys[1]);
		const RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, keys[2]);
		const RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, keys[3]);
		const RD::Uniform u4(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, keys[4]);
		const RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_inputs.material_table_buffer);
		const RD::Uniform u8(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, view_ubo);
		const RD::Uniform u9(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, draw_slots_buffer);
		const RD::Uniform u10(RD::UNIFORM_TYPE_STORAGE_BUFFER, 10, draw_lists_buffer);
		UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
		RID set;
		if (p_visbuf_texture.is_valid()) {
			const RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, p_visbuf_texture);
			set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u5, u7, u8, u9, u10);
		} else {
			set = usc->get_cache(shader, 0, u0, u1, u2, u3, u4, u7, u8, u9, u10);
		}
		cached_set.store(set, keys, 10);
	}
	return cached_set.set;
}

void VisbufPass::_write_mesh_draw_args(bool p_second_look) {
	RD *rd = RD::get_singleton();
	const RID keys[2] = { draw_lists_buffer, mesh_draw_args_buffer };
	if (!cached_mesh_args_set.matches(keys, 2, rd)) {
		RD::Uniform u0(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, draw_lists_buffer);
		RD::Uniform u1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, mesh_draw_args_buffer);
		cached_mesh_args_set.store(UniformSetCacheRD::get_singleton()->get_cache(mesh_args_shader.version_get_shader(mesh_args_version, 0), 0, u0, u1), keys, 2);
	}
	MeshArgsPushConstant push_constant = {};
	push_constant.look = p_second_look ? 1u : 0u;
	const RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, mesh_args_pipeline);
	rd->compute_list_bind_uniform_set(list, cached_mesh_args_set.set, 0);
	rd->compute_list_set_push_constant(list, &push_constant, sizeof(push_constant));
	rd->compute_list_dispatch(list, 1u, 1u, 1u);
	rd->compute_list_end();
}

bool VisbufPass::_rasterize_mesh(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_framebuffer, const SceneInputs &p_inputs, const FrameParams &p_frame, bool p_second_look) {
	RD *rd = RD::get_singleton();
	const bool hw_rop = _use_hw_rop();
	const int active = _active_variant();
	const RID visbuf_texture = hw_rop ? RID() : p_render_buffers->get_texture(RB_SCOPE_VISBUF, RB_VISBUF_64);
	const RD::FramebufferFormatID framebuffer_format = rd->framebuffer_get_format(p_framebuffer);

	const RID uniform_set = _get_mesh_uniform_set(0, active, visbuf_texture, p_inputs);
	const RID opaque_uniform_set = hw_rop ? _get_mesh_uniform_set(1, ATOMIC_VARIANT_MAX, RID(), p_inputs) : RID();
	bool can_draw = uniform_set.is_valid() && (!hw_rop || opaque_uniform_set.is_valid());
	const uint32_t first_kind = hw_rop ? 0 : 2;
	RID pipelines[4];
	for (uint32_t kind = first_kind; kind < 4; kind++) {
		pipelines[kind] = (kind >= 2 ? mesh_vis_pipelines : mesh_vis_opaque_pipelines)[kind & 1].get_render_pipeline(RD::INVALID_ID, framebuffer_format);
		can_draw = can_draw && pipelines[kind].is_valid();
	}
	if (!can_draw) {
		mesh_shaders_ready = false;
		ERR_FAIL_V_MSG(false, "The mesh shader pipelines of the visibility pass could not be made. Clusters are drawn with vertex shaders.");
	}

	if (!mesh_lists_used) {
		_sort_draw_lists(p_inputs, p_second_look);
		_write_mesh_draw_args(p_second_look);
	}

	RD::DrawListID draw_list = RD::INVALID_ID;
	if (hw_rop) {
		const Color clear_color(0.0f, 0.0f, 0.0f, 0.0f);
		BitField<RD::DrawFlags> draw_flags = RD::DRAW_DEFAULT_ALL;
		if (!p_second_look) {
			draw_flags = p_frame.clear_background_depth
					? BitField<RD::DrawFlags>(RD::DRAW_CLEAR_COLOR_0 | RD::DRAW_CLEAR_DEPTH)
					: BitField<RD::DrawFlags>(RD::DRAW_CLEAR_COLOR_0);
		}
		draw_list = rd->draw_list_begin(p_framebuffer, draw_flags, VectorView(&clear_color, 1), 0.0f);
	} else {
		draw_list = rd->draw_list_begin(p_framebuffer, RD::DRAW_IGNORE_ALL);
	}

	const uint32_t look = p_second_look ? 1u : 0u;
	for (uint32_t kind = first_kind; kind < 4; kind++) {
		const bool alpha = kind >= 2;
		HwVisPushConstant push_constant = _make_hw_vis_push_constant(p_frame.viewport_size, look * DRAW_LISTS + kind * DRAW_KIND_LISTS);
		push_constant.follows_first_look = mesh_lists_used && p_second_look ? 1u : 0u;
		rd->draw_list_bind_render_pipeline(draw_list, pipelines[kind]);
		rd->draw_list_bind_uniform_set(draw_list, alpha ? uniform_set : opaque_uniform_set, 0);
		if (alpha) {
			rd->draw_list_bind_uniform_set(draw_list, material_table.get_hw_bindless_uniform_set(), 1);
		}
		rd->draw_list_set_push_constant(draw_list, &push_constant, sizeof(push_constant));
		rd->draw_list_draw_mesh_tasks_indirect(draw_list, mesh_draw_args_buffer, (look * 4u + kind) * HW_DRAW_STRIDE, 1u, HW_DRAW_STRIDE);
	}
	rd->draw_list_end();
	return true;
}
