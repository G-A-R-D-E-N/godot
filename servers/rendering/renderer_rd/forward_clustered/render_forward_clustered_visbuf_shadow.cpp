/**************************************************************************/
/*  render_forward_clustered_visbuf_shadow.cpp                            */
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

#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_shadow_view.h"

using namespace RendererSceneRenderImplementation;

bool RenderForwardClustered::_try_submit_visbuf_shadow(GeometryInstanceForwardClustered *p_inst, GeometryInstanceSurfaceDataCache *p_surf, const RendererRD::MeshStorage *p_mesh_storage) {
	const SceneShaderForwardClustered::ShaderData *shader = p_surf->shader;
	if ((p_surf->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA) || p_inst->mesh_instance.is_valid() || (p_inst->base_flags & INSTANCE_DATA_FLAG_PARTICLES) || p_inst->dithered_fade_cache || p_surf->drawn_in_passes || p_surf->material == nullptr || shader == nullptr) {
		return false;
	}
	const bool cut_out = shader->uses_alpha_clip || shader->uses_discard;
	const bool needs_material = cut_out || shader->uses_vertex;
	if (!shader->cluster_eligible) {
		return false;
	}
	uint32_t meshlet_offset = 0;
	uint32_t meshlet_count = 0;
	float tree_error = 0.0f;
	if (!p_mesh_storage->mesh_surface_get_visbuf_meshlets(p_surf->surface, meshlet_offset, meshlet_count, tree_error)) {
		return false;
	}
	uint32_t material_id = UINT32_MAX;
	if (needs_material) {
		const uint64_t epoch = RendererRD::VisbufPass::get_live_material_epoch();
		if (p_surf->material->visbuf_shadow_epoch != epoch) {
			material_id = RendererRD::VisbufPass::resolve_live_material_id(p_surf->material->get_self(), shader->uses_vertex, cut_out, true);
			p_surf->material->visbuf_shadow_id = material_id;
			p_surf->material->visbuf_shadow_epoch = epoch;
		} else {
			material_id = p_surf->material->visbuf_shadow_id;
		}
	} else {
		material_id = RendererRD::VisbufPass::get_blank_material_id();
	}
	if (material_id == UINT32_MAX) {
		return false;
	}
	const bool double_sided = shader->cull_mode == RSE::CULL_MODE_DISABLED || (p_surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_DOUBLE_SIDED_SHADOWS);
	const RID multimesh = (p_inst->base_flags & INSTANCE_DATA_FLAG_MULTIMESH) ? p_inst->data->base : RID();
	if (cut_out && shader->reads_color && multimesh.is_valid() && p_mesh_storage->multimesh_uses_colors(multimesh)) {
		return false;
	}
	const bool is_cached_map = scene_state.shadow_cache_override.override_fb.is_valid();
	if ((is_cached_map || p_inst->kept_index == UINT32_MAX) && !RendererRD::VisbufPass::has_fine_step(&p_inst->visbuf_placements, p_inst->transform, multimesh, p_inst->transformed_aabb, p_inst->lod_model_scale, meshlet_offset, tree_error, !is_cached_map, p_surf->in_cluster_list)) {
		return false;
	}
	if (!RendererRD::VisbufShadowView::try_submit_surface(p_inst->visbuf_placements, p_inst->transform, multimesh, meshlet_offset, meshlet_count, tree_error, material_id, double_sided, cut_out)) {
		return false;
	}
	visbuf_shadow_surfaces.push_back(p_surf);
	return true;
}

int32_t RenderForwardClustered::_end_visbuf_shadow_round(const RenderSceneDataRD &p_light_view, const Size2i &p_size, bool p_flip_cull, bool p_use_pancake) {
	RendererRD::VisbufShadowView::Light light;
	light.projection = p_light_view.get_cam_projection();
	light.transform = p_light_view.cam_transform;
	light.size = p_size;
	const Rect2i &tiles = scene_state.shadow_cache_override.tiles;
	if (tiles.has_area()) {
		const real_t side = DirectionalCascadeCache::TILES_PER_SIDE;
		light.drawn_part = Rect2(Vector2(tiles.position) / side, Vector2(tiles.size) / side);
	}
	light.least_batches = MAX(GLOBAL_GET_CACHED(int, "rendering/occlusion/visbuf_shadow_least_objects"), 0);
	light.is_kept = scene_state.shadow_cache_override.override_fb.is_valid();
	light.flips_winding = p_flip_cull;
	light.flattens_near_casters = p_use_pancake;
	const int32_t round = RendererRD::VisbufShadowView::end_round(light);
	if (round < 0) {
		for (GeometryInstanceSurfaceDataCache *surf : visbuf_shadow_surfaces) {
			render_list[RENDER_LIST_SECONDARY].add_element(surf);
		}
	}
	visbuf_shadow_surfaces.clear();
	return round;
}
