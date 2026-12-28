/**************************************************************************/
/*  render_forward_clustered_hiz.cpp                                      */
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

#include "render_forward_clustered.h"
#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/environment/fog.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_pass.h"

using namespace RendererSceneRenderImplementation;

void RenderForwardClustered::_emit_indirect_draw(RD::DrawListID p_draw_list, bool p_indexed, void *p_mesh_surface, IndirectDrawSlot p_slot) const {
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	RID ind_buf;
	RID cnt_buf;
	uint32_t ind_off = 0;
	uint32_t cnt_off = 0;
	uint32_t max_cnt = 0;
	uint32_t stride = 0;
	switch (p_slot) {
		case IndirectDrawSlot::SHADOW:
			mesh_storage->mesh_surface_get_indirect_draw_shadow(p_mesh_surface, ind_buf, ind_off, cnt_buf, cnt_off, max_cnt, stride);
			break;
		case IndirectDrawSlot::PASS2:
			mesh_storage->mesh_surface_get_indirect_draw_pass2(p_mesh_surface, ind_buf, ind_off, cnt_buf, cnt_off, max_cnt, stride);
			break;
		case IndirectDrawSlot::PASS1:
			mesh_storage->mesh_surface_get_indirect_draw(p_mesh_surface, ind_buf, ind_off, cnt_buf, cnt_off, max_cnt, stride);
			break;
	}
	RD *rd = RD::get_singleton();
	if (cnt_buf.is_valid()) {
		rd->draw_list_draw_indirect_count(p_draw_list, p_indexed, ind_buf, ind_off, cnt_buf, cnt_off, max_cnt, stride);
	} else {
		rd->draw_list_draw_indirect(p_draw_list, p_indexed, ind_buf, ind_off, max_cnt, stride);
	}
}

bool RenderForwardClustered::_try_emit_indirect_draw(RD::DrawListID p_draw_list, bool p_indexed, void *p_mesh_surface, bool p_shadow_pass, bool p_pass2_only, bool p_color_pass) const {
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	if (p_shadow_pass) {
		if (mesh_storage->mesh_surface_has_indirect_draw_shadow(p_mesh_surface)) {
			_emit_indirect_draw(p_draw_list, p_indexed, p_mesh_surface, IndirectDrawSlot::SHADOW);
			return true;
		}
		return false;
	}
	if (p_pass2_only && mesh_storage->mesh_surface_has_indirect_draw_pass2(p_mesh_surface)) {
		_emit_indirect_draw(p_draw_list, p_indexed, p_mesh_surface, IndirectDrawSlot::PASS2);
		return true;
	}
	if (mesh_storage->mesh_surface_has_indirect_draw(p_mesh_surface)) {
		_emit_indirect_draw(p_draw_list, p_indexed, p_mesh_surface, IndirectDrawSlot::PASS1);
		if (p_color_pass && mesh_storage->mesh_surface_has_indirect_draw_pass2(p_mesh_surface)) {
			_emit_indirect_draw(p_draw_list, p_indexed, p_mesh_surface, IndirectDrawSlot::PASS2);
		}
		return true;
	}
	return false;
}

bool RenderForwardClustered::_has_indirect_opaque_surfaces(PassMode p_depth_pass_mode, bool p_pass2_only) const {
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	if (!mesh_storage) {
		return false;
	}
	const uint32_t count = render_list[RENDER_LIST_OPAQUE].elements.size();
	for (uint32_t i = 0; i < count; i++) {
		GeometryInstanceSurfaceDataCache *el = render_list[RENDER_LIST_OPAQUE].elements[i];
		void *ms = (p_depth_pass_mode == PASS_MODE_DEPTH) ? el->surface_shadow : el->surface;
		if (!ms) {
			continue;
		}
		if (p_pass2_only ? mesh_storage->mesh_surface_has_indirect_draw_pass2(ms) : (mesh_storage->mesh_surface_has_indirect_draw(ms) || mesh_storage->mesh_surface_has_indirect_draw_pass2(ms))) {
			return true;
		}
	}
	return false;
}

bool RenderForwardClustered::_should_build_unified_hiz(RenderDataRD *p_render_data, bool p_using_ssr, bool p_using_ssgi, PassMode p_depth_pass_mode) {
	if (!ss_effects || !RendererRD::SSEffects::is_unified_hiz_enabled()) {
		return false;
	}
	if (p_using_ssr || p_using_ssgi) {
		return true;
	}
	if (_compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_DEPTH)) {
		return true;
	}
	return GLOBAL_GET_CACHED(bool, "rendering/occlusion_culling/unified_hiz_for_indirect_draws") && _has_indirect_opaque_surfaces(p_depth_pass_mode, false);
}

bool RenderForwardClustered::_is_half_hiz_enough(RenderDataRD *p_render_data, bool p_using_ssr, bool p_using_ssil, PassMode p_depth_pass_mode) {
	if (p_using_ssil || (p_using_ssr && !(GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_reflections_share_hiz") && ss_effects->ssr_is_half_size()))) {
		return false;
	}
	return GLOBAL_GET_CACHED(bool, "rendering/occlusion_culling/unified_hiz_half_size") || !_should_build_unified_hiz(p_render_data, false, false, p_depth_pass_mode);
}

void RenderForwardClustered::_resolve_depth_prepass_msaa(const Pass2PrepassContext &p_ctx, bool p_finish_depth) {
	if (!p_ctx.use_msaa) {
		return;
	}
	RENDER_TIMESTAMP("Resolve Depth Pre-Pass (MSAA)");
	RD::get_singleton()->draw_command_begin_label("Resolve Depth Pre-Pass (MSAA)");
	if (p_ctx.depth_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS || p_ctx.depth_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS_VOXEL_GI) {
		for (uint32_t v = 0; v < p_ctx.rb->get_view_count(); v++) {
			resolve_effects->resolve_gi(p_ctx.rb->get_depth_msaa(v), p_ctx.rb_data->get_normal_roughness_msaa(v), p_ctx.using_voxelgi ? p_ctx.rb_data->get_voxelgi_msaa(v) : RID(), p_ctx.rb->get_depth_texture(v), p_ctx.rb_data->get_normal_roughness(v), p_ctx.using_voxelgi ? p_ctx.rb_data->get_voxelgi(v) : RID(), p_ctx.rb->get_internal_size(), p_ctx.samples);
		}
	} else if (p_finish_depth) {
		for (uint32_t v = 0; v < p_ctx.rb->get_view_count(); v++) {
			resolve_effects->resolve_depth(p_ctx.rb->get_depth_msaa(v), p_ctx.rb->get_depth_texture(v), p_ctx.rb->get_internal_size(), p_ctx.samples);
		}
	}
	RD::get_singleton()->draw_command_end_label();
}

void RenderForwardClustered::_run_pass2_depth_prepass(const Pass2PrepassContext &p_ctx) {
	if (!p_ctx.using_unified_hiz && RendererRD::SSEffects::is_unified_hiz_enabled()) {
		return;
	}
	if (!_has_indirect_opaque_surfaces(p_ctx.depth_pass_mode, true)) {
		return;
	}
	RENDER_TIMESTAMP("Render Depth Pre-Pass (Pass 2)");
	RD::get_singleton()->draw_command_begin_label("Render Depth Pre-Pass (Pass 2)");
	RID rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_OPAQUE, nullptr, p_ctx.is_multiview, RID(), p_ctx.samplers, p_ctx.uniform_buffer_index, false, true, p_ctx.render_data);
	RenderListParameters pass2_params(render_list[RENDER_LIST_OPAQUE].elements.ptr(), render_list[RENDER_LIST_OPAQUE].element_info.ptr(), render_list[RENDER_LIST_OPAQUE].elements.size(), p_ctx.reverse_cull, p_ctx.depth_pass_mode, 0, p_ctx.rb_data.is_null(), p_ctx.render_data->directional_light_soft_shadows, rp_uniform_set, get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_WIREFRAME, Vector2(), p_ctx.render_data->scene_data->lod_distance_multiplier, p_ctx.render_data->scene_data->screen_mesh_lod_threshold, p_ctx.render_data->scene_data->view_count, 0, p_ctx.base_spec, true);
	pass2_params.indirect_pass2_only = true;
	pass2_params.leave_out_unready = p_ctx.leave_out_unready;
	_render_list_with_draw_list(&pass2_params, p_ctx.depth_framebuffer, RD::DRAW_DEFAULT_ALL, Vector<Color>(), 0.0f, 0u, p_ctx.render_data->render_region);
	RD::get_singleton()->draw_command_end_label();

	_resolve_depth_prepass_msaa(p_ctx, true);
	const bool built_once = GLOBAL_GET_CACHED(bool, "rendering/occlusion_culling/unified_hiz_once_per_picture") && p_ctx.rb->gives_half_size_hiz() && !p_ctx.rb->has_full_size_hiz();
	if (p_ctx.using_unified_hiz && !built_once) {
		ss_effects->build_unified_hiz(p_ctx.rb, true);
	}
}

void RenderForwardClustered::_finalize_unified_hiz(RenderDataRD *p_render_data, bool p_depth_pre_pass, bool p_using_unified_hiz, bool p_resolved_depth) {
	if (!p_using_unified_hiz) {
		return;
	}
	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	if (!p_depth_pre_pass) {
		const RSE::ViewportMSAA msaa = rb->get_msaa_3d();
		if (msaa != RSE::VIEWPORT_MSAA_DISABLED && !p_resolved_depth) {
			static const int samples[RSE::VIEWPORT_MSAA_MAX] = { 1, 2, 4, 8 };
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				resolve_effects->resolve_depth(rb->get_depth_msaa(v), rb->get_depth_texture(v), rb->get_internal_size(), samples[msaa]);
			}
		}
		ss_effects->build_unified_hiz(rb, true);
	}
	const Projection view_mat(p_render_data->scene_data->cam_transform.affine_inverse());
	const uint32_t vc = MIN(p_render_data->scene_data->view_count, uint32_t(RendererSceneRender::MAX_RENDER_VIEWS));
	for (uint32_t v = 0; v < vc; v++) {
		rb->set_hiz_prev_view_proj(v, p_render_data->scene_data->view_projection[v] * view_mat);
	}
}

bool RenderForwardClustered::_can_try_clusters(const GeometryInstanceSurfaceDataCache *p_surf) const {
	return p_surf->material != nullptr && p_surf->shader != nullptr && (cluster_draw.mode == CLUSTERS_NORMAL_SHADER ? p_surf->shader->cluster_eligible : p_surf->shader->visbuf_eligible) && !p_surf->drawn_in_passes;
}

bool RenderForwardClustered::_try_submit_visbuf_surface(GeometryInstanceForwardClustered *p_inst, GeometryInstanceSurfaceDataCache *p_surf, float p_fade_alpha, RendererRD::MeshStorage *p_mesh_storage, uint64_t p_visbuf_epoch) {
	if ((p_surf->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA) || !p_inst->mesh_instance.is_null() || (p_inst->base_flags & INSTANCE_DATA_FLAG_PARTICLES)) {
		return false;
	}
	if (!_can_try_clusters(p_surf)) {
		return false;
	}
	const bool normal_shader = cluster_draw.mode == CLUSTERS_NORMAL_SHADER;
	const SceneShaderForwardClustered::ShaderData *sd = p_surf->shader;
	const bool double_sided = (sd->cull_mode == RSE::CULL_MODE_DISABLED);
	const bool alpha_clip = sd->uses_alpha_clip || sd->uses_discard;
	uint32_t vb_off = 0, vb_cnt = 0;
	float tree_error = 0.0f;
	if (!p_mesh_storage->mesh_surface_get_visbuf_meshlets(p_surf->surface, vb_off, vb_cnt, tree_error)) {
		return false;
	}
	uint32_t mat_id = p_surf->material->visbuf_mat_id;
	if (p_surf->material->visbuf_mat_epoch != p_visbuf_epoch) {
		mat_id = normal_shader ? _get_cluster_material_id(sd, p_surf->material) : RendererRD::VisbufPass::resolve_live_material_id(p_surf->material->get_self(), sd->uses_vertex, alpha_clip);
		p_surf->material->visbuf_mat_id = mat_id;
		p_surf->material->visbuf_mat_epoch = p_visbuf_epoch;
	}
	if (mat_id == UINT32_MAX) {
		return false;
	}
	const float eff_fade = p_inst->dithered_fade_cache ? p_fade_alpha : 1.0f;
	const RID multimesh = (p_inst->base_flags & INSTANCE_DATA_FLAG_MULTIMESH) ? p_inst->data->base : RID();
	if (sd->reads_color && multimesh.is_valid() && p_mesh_storage->multimesh_uses_colors(multimesh)) {
		return false;
	}
	if (!RendererRD::VisbufPass::has_fine_step(&p_inst->visbuf_placements, p_inst->transform, multimesh, p_inst->transformed_aabb, p_inst->lod_model_scale, vb_off, tree_error)) {
		return false;
	}
	uint32_t bin = p_inst->layer_mask;
	uint32_t row = uint32_t(p_inst->shader_uniforms_offset);
	if (normal_shader) {
		if (!_mesh_fits_cluster_draw(sd, p_mesh_storage->mesh_surface_get_format(p_surf->surface), multimesh)) {
			return false;
		}
		bin = _get_cluster_bin(p_surf);
		if (bin == UINT32_MAX) {
			return false;
		}
		row = _update_cluster_row(p_surf, cluster_draw.bins[bin].feedback_index);
		if (row == UINT32_MAX) {
			return false;
		}
		cluster_draw.bins[bin].is_submitted = true;
	}
	const bool submitted = RendererRD::VisbufPass::try_submit_surface(p_inst->visbuf_placements, p_inst->transform, multimesh, vb_off, vb_cnt, tree_error, mat_id, double_sided, alpha_clip, eff_fade, row, bin);
	if (submitted) {
		visbuf_submitted_surfaces.push_back(p_surf);
	}
	return submitted;
}

void RenderForwardClustered::_note_normal_draw(const GeometryInstanceForwardClustered *p_inst, const GeometryInstanceSurfaceDataCache *p_surf, bool p_instance_fits, bool p_flags_fit) {
	using Table = RendererRD::VisbufMaterialTable;
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	const SceneShaderForwardClustered::ShaderData *shader = p_surf->shader;
	const bool normal_shader = cluster_draw.mode == CLUSTERS_NORMAL_SHADER;
	const RID multimesh = (p_inst->base_flags & INSTANCE_DATA_FLAG_MULTIMESH) ? p_inst->data->base : RID();
	String reason;
	uint32_t offset = 0;
	uint32_t count = 0;
	float tree_error = 0.0f;
	if (p_surf->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA) {
		reason = "see_through";
	} else if (!p_inst->mesh_instance.is_null()) {
		reason = "skinned";
	} else if (p_inst->base_flags & INSTANCE_DATA_FLAG_PARTICLES) {
		reason = "particles";
	} else if (!p_instance_fits) {
		reason = "fading_or_moving";
	} else if (!p_flags_fit) {
		reason = "screen_effect";
	} else if (p_surf->material == nullptr || shader == nullptr || !(normal_shader ? shader->cluster_eligible : shader->visbuf_eligible)) {
		reason = "shader";
	} else if (p_surf->drawn_in_passes) {
		reason = "own_passes";
	} else if (!mesh_storage->mesh_surface_get_visbuf_meshlets(p_surf->surface, offset, count, tree_error)) {
		if (mesh_storage->mesh_surface_waits_for_cluster_room(p_surf->surface)) {
			reason = "no_memory";
		} else {
			reason = mesh_storage->mesh_surface_waits_for_visbuf_meshlets(p_surf->surface) ? "tree_waiting" : "no_tree";
		}
	} else if (p_surf->material->visbuf_mat_id == UINT32_MAX) {
		const uint32_t state = RendererRD::VisbufPass::get_live_material_state(p_surf->material->get_self(), shader->uses_vertex, shader->uses_alpha_clip || shader->uses_discard, normal_shader);
		reason = "material_" + itos(int64_t(state) - int64_t(Table::STATE_MATERIAL_REFUSED));
	} else if (!RendererRD::VisbufPass::has_fine_step(nullptr, p_inst->transform, multimesh, p_inst->transformed_aabb, p_inst->lod_model_scale, offset, tree_error)) {
		reason = "step_waiting";
	} else if (shader->reads_color && multimesh.is_valid() && mesh_storage->multimesh_uses_colors(multimesh)) {
		reason = "copy_colors";
	} else if (normal_shader && !_mesh_fits_cluster_draw(shader, mesh_storage->mesh_surface_get_format(p_surf->surface), multimesh)) {
		reason = "mesh_data";
	} else if (normal_shader && p_surf->material->cluster_bin == UINT32_MAX) {
		reason = cluster_draw.free_bins.is_empty() && cluster_draw.bins.size() >= Table::MAX_MATERIALS ? "no_place" : "shader_waiting";
	} else {
		reason = "no_room";
	}
	normal_draw_notes.surfaces++;
	normal_draw_notes.reasons[reason]++;
	normal_draw_notes.shaders[reason + ":" + (shader ? shader->path.get_file() : String())]++;
}

void RenderForwardClustered::_print_normal_draw_notes() {
	String text = vformat("[GARDEN_VGEO_NORMAL_WAY] clusters=%d kept=%d normal=%d opaque_list=%d see_through_list=%d materials=%d materials_out_of_view=%d", visbuf_submitted_surfaces.size(), cluster_list.surfaces, normal_draw_notes.surfaces, render_list[RENDER_LIST_OPAQUE].elements.size(), render_list[RENDER_LIST_ALPHA].elements.size(), cluster_draw.order.size(), cluster_draw.skipped_bins);
	for (const KeyValue<String, uint32_t> &entry : normal_draw_notes.reasons) {
		text += vformat(" %s=%d", entry.key, entry.value);
	}
	text += vformat(" | since the last line: pictures=%d shadow_lists=%d shadow_surfaces=%d | most", normal_draw_notes.frames, normal_draw_notes.shadow_lists, normal_draw_notes.shadow_surfaces);
	for (int i = 0; i < 6 && !normal_draw_notes.shaders.is_empty(); i++) {
		String most;
		uint32_t most_count = 0;
		for (const KeyValue<String, uint32_t> &entry : normal_draw_notes.shaders) {
			if (entry.value > most_count) {
				most = entry.key;
				most_count = entry.value;
			}
		}
		text += vformat(" %s=%d", most, most_count);
		normal_draw_notes.shaders.erase(most);
	}
	print_line(text);
	normal_draw_notes = NormalDrawNotes();
	normal_draw_notes.printed_usec = OS::get_singleton()->get_ticks_usec();
}

PackedInt32Array RenderForwardClustered::mesh_surfaces_get_cluster_states(const TypedArray<RID> &p_meshes, const PackedInt32Array &p_surfaces, const TypedArray<RID> &p_materials) {
	using Table = RendererRD::VisbufMaterialTable;
	PackedInt32Array states;
	ERR_FAIL_COND_V(p_meshes.size() != p_surfaces.size() || p_meshes.size() != p_materials.size(), states);
	states.resize(p_meshes.size());
	int32_t *states_ptr = states.ptrw();
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();
	const bool path_on = RendererRD::VisbufPass::is_visbuf_hybrid_enabled();
	const bool normal_shader = GLOBAL_GET_CACHED(int, "rendering/occlusion/cluster_draw_mode") == 1 && GLOBAL_GET_CACHED(int, "rendering/occlusion/visbuf_debug_view") == 0 && !RendererRD::VisbufPass::is_visbuf_sw_raster_enabled();
	for (int i = 0; i < states.size(); i++) {
		states_ptr[i] = Table::STATE_PATH_OFF;
		if (!path_on) {
			continue;
		}
		const RID mesh = p_meshes[i];
		const int surface_index = p_surfaces[i];
		uint32_t surface_count = 0;
		if (mesh_storage->owns_mesh(mesh)) {
			mesh_storage->mesh_get_surface_count_and_materials(mesh, surface_count);
		}
		if (surface_index < 0 || uint32_t(surface_index) >= surface_count) {
			states_ptr[i] = Table::STATE_MESH_REFUSED;
			continue;
		}
		void *surface = mesh_storage->mesh_get_surface(mesh, uint32_t(surface_index));
		uint32_t offset = 0;
		uint32_t count = 0;
		float tree_error = 0.0f;
		const bool ready = mesh_storage->mesh_surface_get_visbuf_meshlets(surface, offset, count, tree_error);
		if (!ready && (!mesh_storage->mesh_surface_waits_for_visbuf_meshlets(surface) || mesh_storage->mesh_surface_waits_for_cluster_room(surface))) {
			states_ptr[i] = Table::STATE_MESH_REFUSED;
			continue;
		}
		RID material = p_materials[i];
		if (material.is_null()) {
			material = mesh_storage->mesh_surface_get_material(mesh, surface_index);
		}
		if (material.is_null()) {
			material = scene_shader.default_material;
		}
		SceneShaderForwardClustered::MaterialData *data = static_cast<SceneShaderForwardClustered::MaterialData *>(material_storage->material_get_data(material, RendererRD::MaterialStorage::SHADER_TYPE_3D));
		if (data == nullptr || !data->shader_data->is_valid() || !(normal_shader ? data->shader_data->cluster_eligible : data->shader_data->visbuf_eligible) || data->shader_data->uses_sss || data->shader_data->stencil_enabled) {
			states_ptr[i] = Table::STATE_SHADER_REFUSED;
			continue;
		}
		const SceneShaderForwardClustered::ShaderData *shader = data->shader_data;
		if (normal_shader && !_mesh_fits_cluster_draw(shader, mesh_storage->mesh_surface_get_format(surface), RID())) {
			states_ptr[i] = Table::STATE_MESH_REFUSED;
			continue;
		}
		if (data->next_pass.is_valid()) {
			states_ptr[i] = uint32_t(Table::STATE_MATERIAL_REFUSED) + uint32_t(Table::REJECT_NEXT_PASS);
			continue;
		}
		const bool alpha_clip = shader->uses_alpha_clip || shader->uses_discard;
		const uint32_t state = normal_shader && !shader->uses_vertex && !alpha_clip ? uint32_t(Table::STATE_TAKEN) : RendererRD::VisbufPass::get_live_material_state(material, shader->uses_vertex, alpha_clip, normal_shader);
		states_ptr[i] = state == Table::STATE_TAKEN && !ready ? uint32_t(Table::STATE_TREE_NOT_READY) : state;
	}
	return states;
}

void RenderForwardClustered::_restore_visbuf_surfaces_to_opaque_list() {
	if (!_has_cluster_surfaces()) {
		return;
	}
	_finish_prepared_lists(true);
	for (PreparedList &list : prepared_lists) {
		list.chunk_count = 0;
	}
	scene_state.opaque_list_restored = true;
	RD::get_singleton()->buffer_write_tasks_wait();
	RenderList &rl = render_list[RENDER_LIST_OPAQUE];
	for (GeometryInstanceSurfaceDataCache *surf : visbuf_submitted_surfaces) {
		surf->owner->flags_cache &= ~uint32_t(INSTANCE_DATA_FLAG_FADE_BLENDED);
		rl.add_element(surf);
	}
	_draw_cluster_list_as_nodes();
	rl.sort_by_key();
	if (scene_state.skin_from != UINT32_MAX) {
		_move_skin_to_end(false);
	}
	visbuf_submitted_surfaces.clear();
	_fill_instance_data(RENDER_LIST_OPAQUE, nullptr);
	_update_render_base_uniform_set();
}

bool RenderForwardClustered::_prepare_depth_prepass_visbuf(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, RID p_depth_fb, const Vector<Color> &p_clear, bool p_needs_pre_resolve, bool p_using_gi, bool p_visbuf_active, bool p_look_again_later, bool p_pyramid_without_copy) {
	if (p_needs_pre_resolve) {
		RENDER_TIMESTAMP("GI + Render Depth Pre-Pass (Parallel)");
	} else {
		RENDER_TIMESTAMP(p_visbuf_active ? "Prepare VisBuf" : "Render Depth Pre-Pass");
	}
	bool visbuf_ran = false;
	if (p_needs_pre_resolve || p_visbuf_active) {
		const bool fuse_depth_clear = p_visbuf_active && !p_needs_pre_resolve && p_clear.is_empty() && RendererRD::VisbufPass::is_hw_rop_active();
		if (!fuse_depth_clear) {
			RD::get_singleton()->draw_list_begin(p_depth_fb, RD::DRAW_CLEAR_ALL, p_clear, 0.0f);
			RD::get_singleton()->draw_list_end();
		}
		if (p_visbuf_active) {
			visbuf_ran = RendererRD::VisbufPass::execute_depth_pass(p_render_data, p_rb, p_depth_fb, fuse_depth_clear, p_look_again_later, p_pyramid_without_copy);
			if (!visbuf_ran) {
				_restore_visbuf_surfaces_to_opaque_list();
			} else {
				visbuf_submitted_surfaces.clear();
			}
		}
		if (p_needs_pre_resolve) {
			_post_prepass_render(p_render_data, p_using_gi);
		}
		if (p_needs_pre_resolve || visbuf_ran) {
			RENDER_TIMESTAMP("Render Depth Pre-Pass");
		}
	}
	return visbuf_ran;
}

void RenderForwardClustered::_fill_own_light_inputs(const RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, uint32_t p_uniform_buffer_index, bool p_normals_only, RendererRD::VisbufPass::OwnLightInputs &r_inputs) {
	using Pass = RendererRD::VisbufPass;
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	const uint32_t parts = GLOBAL_GET_CACHED(uint32_t, "rendering/occlusion/visbuf_own_light_parts");
	const SceneState::UBO &ubo = scene_state.ubo;

	SceneShaderForwardClustered::ShaderSpecialization choices = scene_shader.default_specialization;
	choices.use_light_projector = true;
	choices.use_light_soft_shadows = true;

	Pass::OwnLightUBO &numbers = r_inputs.numbers;
	numbers.cluster_shift = ubo.cluster_shift;
	numbers.cluster_width = ubo.cluster_width;
	numbers.cluster_type_size = ubo.cluster_type_size;
	numbers.max_cluster_element_count_div_32 = ubo.max_cluster_element_count_div_32;
	numbers.ss_effects_flags = ubo.ss_effects_flags;
	r_inputs.known_effects = SCREEN_SPACE_EFFECTS_FLAGS_HORIZON_GEOMETRIC | SCREEN_SPACE_EFFECTS_FLAGS_LIGHTING_SOURCES | SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_PROBES | SCREEN_SPACE_EFFECTS_FLAGS_RESOLVE_SSR | SCREEN_SPACE_EFFECTS_FLAGS_STOCHASTIC_SSR | SCREEN_SPACE_EFFECTS_FLAGS_UNIFIED_LOOKUP | SCREEN_SPACE_EFFECTS_FLAGS_USE_BENT_NORMALS | SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS;
	numbers.shading_flags = ubo.shading_flags;
	numbers.shader_choices = choices.packed_0;
	numbers.ssao_light_affect = ubo.ssao_light_affect;
	numbers.ssao_ao_affect = ubo.ssao_ao_affect;
	static const bool multi_bounce = GLOBAL_GET("rendering/lights_and_shadows/multi_bounce_occlusion/enabled");
	numbers.multi_bounce = multi_bounce ? 1u : 0u;
	numbers.suns = light_storage->get_other_directional_lights(p_render_data->directional_light_count) | (light_storage->get_primary_directional_index(p_render_data->directional_light_count) << 8);

	RID occlusion = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	RID bent_normal = occlusion;
	RID scene_depth = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_DEPTH);
	if (p_normals_only) {
		r_inputs.output_flags = Pass::OWN_LIGHT_NORMALS_ONLY;
		scene_depth = p_rb->get_depth_texture();
	} else if ((parts & Pass::OWN_LIGHT_PART_OCCLUSION) && (ubo.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSAO)) {
		r_inputs.output_flags |= Pass::OWN_LIGHT_OCCLUSION;
		occlusion = p_rb->get_texture(RB_SCOPE_SSAO, RB_FINAL);
		if (ubo.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_BENT_NORMALS) {
			bent_normal = p_rb->get_texture(RB_SCOPE_GTAO, RB_GTAO_BENT_NORMAL);
		}
	}
	if (!p_normals_only && !scene_state.used_opaque_stencil && GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_skip_covered_pixels")) {
		r_inputs.output_flags |= Pass::OWN_LIGHT_SKIP_COVERED;
		if (GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_skip_covered_textures")) {
			r_inputs.output_flags |= Pass::OWN_LIGHT_SKIP_COVERED_TEXTURES;
		}
		scene_depth = p_rb->get_depth_texture();
	}
	if (!p_normals_only && cluster_draw.gives_mirror) {
		r_inputs.output_flags |= Pass::OWN_LIGHT_MIRROR_INPUTS;
		scene_depth = p_rb->get_depth_texture();
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_full_highlights")) {
		r_inputs.output_flags |= Pass::OWN_LIGHT_FULL_HIGHLIGHTS;
	}

	const RID black = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const RID transparent = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_TRANSPARENT);
	RID bounced = black;
	RID screen_mirror = transparent;
	RID mirror_levels = black;
	RID bounce_source = p_rb->get_internal_texture(0);
	RID mirror_source = bounce_source;
	RID exposure_texture;
	numbers.ss_exposure = _get_screen_space_exposure(p_render_data, exposure_texture);
	numbers.mirror_level_bias = p_rb->get_sampler_mipmap_bias();
	numbers.opens_engine_mirror = is_using_physical_light_units() && (ubo.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_LIGHTING_SOURCES) ? 1u : 0u;
	if (!p_normals_only && (parts & Pass::OWN_LIGHT_PART_SCREEN) && ss_effects) {
		const Ref<RenderBufferDataForwardClustered> rb_data = p_rb->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
		const RID bounced_light = (ubo.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSIL) ? _get_ss_indirect_output(p_rb, rb_data) : RID();
		if (bounced_light.is_valid()) {
			r_inputs.output_flags |= Pass::OWN_LIGHT_BOUNCE;
			bounced = bounced_light;
		}
		const uint32_t mirror_flags = SCREEN_SPACE_EFFECTS_FLAGS_USE_SSR | SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SSR;
		const RID mirrored_light = !cluster_draw.gives_mirror && rb_data->ss_effects_data.ssr_active && (ubo.ss_effects_flags & mirror_flags) == mirror_flags ? ss_effects->ssr_get_output(p_rb, rb_data->ss_effects_data.ssr) : RID();
		if (mirrored_light.is_valid()) {
			r_inputs.output_flags |= Pass::OWN_LIGHT_SCREEN_MIRROR;
			screen_mirror = mirrored_light;
			if (p_rb->has_texture(RB_SCOPE_SSR, RB_MIP_LEVEL)) {
				mirror_levels = p_rb->get_texture(RB_SCOPE_SSR, RB_MIP_LEVEL);
			}
		}
		if (p_rb->has_texture(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE)) {
			r_inputs.output_flags |= Pass::OWN_LIGHT_BOUNCE_SOURCE;
			bounce_source = p_rb->get_texture_slice(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE, 0, 0);
		}
		if (p_rb->has_texture(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE)) {
			r_inputs.output_flags |= Pass::OWN_LIGHT_MIRROR_SOURCE;
			mirror_source = p_rb->get_texture_slice(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE, 0, 0);
		}
	}

	const bool has_cluster = !p_normals_only && p_render_data->cluster_buffer.is_valid() && current_cluster_builder != nullptr;
	if (has_cluster) {
		numbers.has_area_lights = current_cluster_builder->get_cluster_count_by_type(ClusterBuilderRD::ELEMENT_TYPE_AREA_LIGHT) != 0 ? 1u : 0u;
		if ((parts & Pass::OWN_LIGHT_PART_LAMPS) && (numbers.has_area_lights || (ubo.ss_effects_flags & (SCREEN_SPACE_EFFECTS_FLAGS_HAS_OMNI_LIGHTS | SCREEN_SPACE_EFFECTS_FLAGS_HAS_SPOT_LIGHTS)))) {
			r_inputs.output_flags |= Pass::OWN_LIGHT_LAMPS;
		}
		if ((parts & Pass::OWN_LIGHT_PART_DECALS) && (ubo.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HAS_DECALS)) {
			r_inputs.output_flags |= Pass::OWN_LIGHT_DECALS;
		}
		if ((parts & Pass::OWN_LIGHT_PART_PROBES) && (ubo.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HAS_REFLECTION_PROBES)) {
			r_inputs.output_flags |= Pass::OWN_LIGHT_PROBES;
		}
	}

	RID shadow_atlas = !p_normals_only && p_render_data->shadow_atlas.is_valid() ? light_storage->shadow_atlas_get_texture(p_render_data->shadow_atlas) : RID();
	if (shadow_atlas.is_null()) {
		shadow_atlas = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_DEPTH);
	}
	const RID black_layers = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK);
	RID reflection_atlas = !p_normals_only && p_render_data->reflection_atlas.is_valid() ? light_storage->reflection_atlas_get_texture(p_render_data->reflection_atlas) : RID();
	const RID contact_shadows = !p_normals_only && p_rb->has_texture(RB_SCOPE_SSCS, RB_SSCS) ? p_rb->get_texture(RB_SCOPE_SSCS, RB_SSCS) : black_layers;
	const RendererRD::MaterialStorage::Samplers samplers = p_rb->get_samplers();
	const RID projector_sampler = samplers.get_sampler(RSE::CanvasItemTextureFilter(int(light_projectors_get_filter()) + 1), RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	const RID decal_sampler = samplers.get_sampler(RSE::CanvasItemTextureFilter(int(decals_get_filter()) + 1), RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	LocalVector<RD::Uniform> &uniforms = r_inputs.uniforms;
	uniforms.reserve(uniforms.size() + 17);
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 31, scene_state.uniform_buffers[p_uniform_buffer_index]));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 32, light_storage->get_omni_light_buffer()));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 33, light_storage->get_spot_light_buffer()));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 34, light_storage->get_area_light_buffer()));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 35, light_storage->get_reflection_probe_buffer()));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 36, texture_storage->get_decal_buffer()));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 37, has_cluster ? p_render_data->cluster_buffer : scene_shader.default_vec4_xform_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 38, shadow_atlas));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 39, texture_storage->area_light_atlas_get_texture()));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 40, texture_storage->texture_get_rd_texture(ltc.lut1_texture)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 41, texture_storage->texture_get_rd_texture(ltc.lut2_texture)));
	Vector<RID> own_tex_list({ texture_storage->decal_atlas_get_texture_srgb(), occlusion, bent_normal, scene_depth, texture_storage->decal_atlas_get_texture(), bounced, screen_mirror, mirror_levels, exposure_texture });
	const RID white = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	const RID *cloud_shadow_textures = light_storage->get_directional_cloud_shadow_textures();
	for (uint32_t i = 0; i < MAX_DIRECTIONAL_LIGHTS; i++) {
		own_tex_list.push_back(i < p_render_data->directional_light_count && cloud_shadow_textures[i].is_valid() ? cloud_shadow_textures[i] : white);
	}
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 42, own_tex_list));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 43, reflection_atlas.is_valid() ? reflection_atlas : black_layers, contact_shadows));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 44, Vector<RID>({ scene_shader.shadow_sampler, projector_sampler, decal_sampler })));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 45, light_storage->get_directional_light_buffer()));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 53, bounce_source));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 54, mirror_source));
}

void RenderForwardClustered::_write_visbuf_normals(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, Ref<RenderBufferDataForwardClustered> p_rb_data, uint32_t p_uniform_buffer_index, bool p_force) {
	if ((!p_force && !(GLOBAL_GET_CACHED(uint32_t, "rendering/occlusion/visbuf_own_light_parts") & (RendererRD::VisbufPass::OWN_LIGHT_PART_OCCLUSION | RendererRD::VisbufPass::OWN_LIGHT_PART_SCREEN))) || !p_rb_data->has_normal_roughness()) {
		return;
	}
	RendererRD::VisbufPass::OwnLightInputs own_light;
	_fill_own_light_inputs(p_render_data, p_rb, p_uniform_buffer_index, true, own_light);
	RendererRD::VisbufPass::execute_resolve_pass(p_render_data, p_rb, p_rb->get_internal_texture(0), p_rb_data->get_normal_roughness(0), RID(), default_sky_sh_buffer, RID(), dfg_lut.texture, RendererRD::VisbufPass::HazeInputs(), own_light);
}

bool RenderForwardClustered::_clusters_can_give_mirror(const RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb) const {
	return GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_mirror_inputs") &&
			cluster_draw.mode == CLUSTERS_RESOLVE &&
			get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_DISABLED &&
			!p_rb->get_history_cut() &&
			(scene_state.ubo.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SSR) &&
			GLOBAL_GET_CACHED(int, "rendering/environment/screen_space_reflection/backend") != 1 &&
			(ss_effects->ssr_is_half_size() || GLOBAL_GET_CACHED(bool, "rendering/environment/screen_space_lighting/legacy_last_frame_source")) &&
			(GLOBAL_GET_CACHED(uint32_t, "rendering/occlusion/visbuf_own_light_parts") & RendererRD::VisbufPass::OWN_LIGHT_PART_SCREEN) &&
			p_rb->get_view_count() == 1 &&
			(!environment_get_ssao_enabled(p_render_data->environment) || !_ssao_needs_normals(p_render_data->scene_data->view_projection[0]));
}

void RenderForwardClustered::_prepare_late_mirror(Ref<RenderSceneBuffersRD> p_rb, Ref<RenderBufferDataForwardClustered> p_rb_data) {
	if (!p_rb->has_texture(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE) && !p_rb->has_texture(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE)) {
		ss_effects->allocate_last_frame_buffer(p_rb, false, true);
	}
	ss_effects->ssr_allocate_buffers(p_rb, p_rb_data->ss_effects_data.ssr, p_rb->get_base_data_format());
}

void RenderForwardClustered::_draw_late_mirror(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, Ref<RenderBufferDataForwardClustered> p_rb_data) {
	RID exposure_texture;
	const float exposure = _get_screen_space_exposure(p_render_data, exposure_texture);
	const RID normal_roughness = p_rb_data->get_normal_roughness(0);
	const RenderSceneDataRD *scene_data = p_render_data->scene_data;
	RendererRD::SSEffects::SSRRenderBuffers &ssr_buffers = p_rb_data->ss_effects_data.ssr;
	ssr_buffers.source_depth_mip = p_rb->has_texture(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE) ? 1 : 0;
	_process_ssr(p_rb, p_render_data->environment, &normal_roughness, scene_data->view_projection, scene_data->view_eye_offset, scene_data->cam_transform, exposure, exposure_texture, false);
	ssr_buffers.source_depth_mip = 0;
	const RID black = RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	RendererRD::VisbufPass::add_screen_mirror(p_rb, p_rb->get_internal_texture(0), ss_effects->ssr_get_output(p_rb, p_rb_data->ss_effects_data.ssr),
			p_rb->has_texture(RB_SCOPE_SSR, RB_MIP_LEVEL) ? p_rb->get_texture(RB_SCOPE_SSR, RB_MIP_LEVEL) : black, exposure_texture, exposure,
			(scene_state.ubo.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_RESOLVE_SSR) != 0u);
}

void RenderForwardClustered::_execute_visbuf_resolve(RenderDataRD *p_render_data, Ref<RenderSceneBuffersRD> p_rb, Ref<RenderBufferDataForwardClustered> p_rb_data, uint32_t p_uniform_buffer_index, RID p_opaque_fb, BitField<RD::DrawFlags> &r_draw_flags, const Vector<Color> &p_clear, RID p_radiance_texture, bool p_separate_specular, bool p_using_motion_pass, bool p_clear_alpha) {
	RENDER_TIMESTAMP("VisBuf Colour Clear");
	RD::get_singleton()->draw_list_begin(p_opaque_fb, r_draw_flags, p_clear, 0.0f, 0u, p_render_data->render_region);
	RD::get_singleton()->draw_list_end();
	r_draw_flags = RD::DRAW_DEFAULT_ALL;
	RID nr_tex = p_rb_data.is_valid() && p_rb_data->has_normal_roughness() ? p_rb_data->get_normal_roughness(0) : RID();
	RID vel_tex = !p_using_motion_pass && p_rb->has_velocity_buffer(false) ? p_rb->get_velocity_buffer(false, 0) : RID();
	RID sh_buf = default_sky_sh_buffer;
	if (is_environment(p_render_data->environment) && environment_get_ambient_sky_sh(p_render_data->environment)) {
		RID sky_rid = environment_get_sky(p_render_data->environment);
		if (sky_rid.is_valid()) {
			RID sb = sky.sky_get_sh_buffer(sky_rid);
			if (sb.is_valid()) {
				sh_buf = sb;
			}
		}
	}
	RendererRD::VisbufPass::HazeInputs haze;
	if (p_render_data->water_fog_mask.is_valid() && RD::get_singleton()->texture_is_valid(p_render_data->water_fog_mask)) {
		haze.water_mask = p_render_data->water_fog_mask;
	}
	const bool aerial_on = scene_state.ubo.aerial_perspective_enabled;
	if (is_environment(p_render_data->environment) && environment_get_fog_enabled(p_render_data->environment)) {
		const RID env = p_render_data->environment;
		const Color fc = environment_get_fog_light_color(env).srgb_to_linear() * environment_get_fog_light_energy(env);
		const float z_far = p_render_data->scene_data->z_far;
		const float fog_end = environment_get_fog_depth_end(env) > 0.0f ? environment_get_fog_depth_end(env) : z_far;
		haze.color_density[0] = fc.r;
		haze.color_density[1] = fc.g;
		haze.color_density[2] = fc.b;
		haze.color_density[3] = environment_get_fog_density(env);
		haze.params[0] = aerial_on ? 0.0f : environment_get_fog_aerial_perspective(env);
		haze.params[1] = MIN(environment_get_fog_depth_begin(env), fog_end - 0.001f);
		haze.params[2] = fog_end;
		haze.params[3] = environment_get_fog_mode(env) == RSE::ENV_FOG_MODE_DEPTH ? environment_get_fog_depth_curve(env) : -1.0f;
		haze.height[0] = environment_get_fog_height(env);
		haze.height[1] = environment_get_fog_height_density(env);
		haze.height[2] = environment_get_fog_sun_scatter(env);
		haze.height[3] = 1.0f;
		haze.volume[3] = z_far;
	}
	if (aerial_on) {
		haze.aerial_texture = _get_aerial_perspective_texture(p_render_data->environment);
		haze.aerial[0] = scene_state.ubo.aerial_perspective_inv_distance;
		haze.aerial[1] = scene_state.ubo.aerial_perspective_exposure;
		haze.aerial[2] = float(RD::get_singleton()->texture_get_format(haze.aerial_texture).depth);
	}
	haze.aerial[3] = fog_use_legacy_blending_get() ? 1.0f : 0.0f;
	if (scene_state.ubo.volumetric_fog_enabled) {
		Ref<RendererRD::Fog::VolumetricFog> fog = p_rb->get_custom_data(RB_SCOPE_FOG);
		haze.volume_texture = fog->fog_map;
		haze.volume[0] = scene_state.ubo.volumetric_fog_inv_length;
		haze.volume[1] = scene_state.ubo.volumetric_fog_detail_spread;
		haze.volume[2] = 1.0f;
	}
	RendererRD::VisbufPass::OwnLightInputs own_light;
	_fill_own_light_inputs(p_render_data, p_rb, p_uniform_buffer_index, false, own_light);
	RendererRD::VisbufPass::execute_resolve_pass(p_render_data, p_rb, p_rb->get_internal_texture(0), nr_tex, vel_tex, sh_buf, p_radiance_texture, dfg_lut.texture, haze, own_light, p_separate_specular, p_clear_alpha);
}
