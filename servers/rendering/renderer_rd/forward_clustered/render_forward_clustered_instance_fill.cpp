/**************************************************************************/
/*  render_forward_clustered_instance_fill.cpp                            */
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

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_TEXTURE_STREAMING_ENABLED
#include "modules/texture_streaming/texture_streaming.h"
#endif

using namespace RendererSceneRenderImplementation;

void RenderForwardClustered::SceneState::grow_instance_buffer(RenderListType p_render_list, uint32_t p_req_element_count, bool p_append) {
	if (p_req_element_count > 0) {
		if (instance_buffer[p_render_list].get_size(0u) < p_req_element_count * sizeof(SceneState::InstanceData)) {
			instance_buffer[p_render_list].uninit();
			uint32_t new_size = Math::nearest_power_of_2_templated(MAX(uint64_t(INSTANCE_DATA_BUFFER_MIN_SIZE), p_req_element_count));
			instance_buffer[p_render_list].set_storage_size(0u, new_size * sizeof(SceneState::InstanceData));
			curr_gpu_ptr[p_render_list] = nullptr;
		}

		const bool must_remap = instance_buffer[p_render_list].prepare_for_map(p_append);
		if (must_remap) {
			curr_gpu_ptr[p_render_list] = nullptr;
		}
	}
}

template <typename TInst, typename TData>
static _FORCE_INLINE_ void _store_instance_transforms(const TInst *p_inst, TData &r_data) {
	if (likely(p_inst->store_transform_cache)) {
		RendererRD::MaterialStorage::store_transform_transposed_3x4(p_inst->transform, r_data.transform);
#ifdef REAL_T_IS_DOUBLE
		RendererRD::MaterialStorage::split_double(p_inst->transform.origin.x, &r_data.transform[3], &r_data.model_precision[0]);
		RendererRD::MaterialStorage::split_double(p_inst->transform.origin.y, &r_data.transform[7], &r_data.model_precision[1]);
		RendererRD::MaterialStorage::split_double(p_inst->transform.origin.z, &r_data.transform[11], &r_data.model_precision[2]);
#endif
		if (likely(p_inst->transform_status == TInst::TransformStatus::NONE)) {
			memcpy(r_data.prev_transform, r_data.transform, sizeof(r_data.transform));
#ifdef REAL_T_IS_DOUBLE
			memcpy(r_data.prev_model_precision, r_data.model_precision, sizeof(r_data.model_precision));
#endif
		} else {
			RendererRD::MaterialStorage::store_transform_transposed_3x4(p_inst->prev_transform, r_data.prev_transform);
#ifdef REAL_T_IS_DOUBLE
			RendererRD::MaterialStorage::split_double(p_inst->prev_transform.origin.x, &r_data.prev_transform[3], &r_data.prev_model_precision[0]);
			RendererRD::MaterialStorage::split_double(p_inst->prev_transform.origin.y, &r_data.prev_transform[7], &r_data.prev_model_precision[1]);
			RendererRD::MaterialStorage::split_double(p_inst->prev_transform.origin.z, &r_data.prev_transform[11], &r_data.prev_model_precision[2]);
#endif
		}
	} else {
		static constexpr float IDENTITY_3X4[12] = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f };
		memcpy(r_data.transform, IDENTITY_3X4, sizeof(r_data.transform));
		memcpy(r_data.prev_transform, IDENTITY_3X4, sizeof(r_data.prev_transform));
#ifdef REAL_T_IS_DOUBLE
		memset(r_data.model_precision, 0, sizeof(r_data.model_precision));
		memset(r_data.prev_model_precision, 0, sizeof(r_data.prev_model_precision));
#endif
	}
}

template <typename TRenderList>
static _FORCE_INLINE_ void _flush_repeat_run(TRenderList *p_rl, uint32_t p_end_index, uint32_t p_repeats) {
	for (uint32_t j = 1; j <= p_repeats; j++) {
		p_rl->element_info[p_end_index - j].repeat = j;
	}
}

void RenderForwardClustered::_fill_instance_data(RenderListType p_render_list, int *p_render_info, uint32_t p_offset, int32_t p_max_elements, bool p_update_buffer, bool p_shadow_merge) {
	RenderList *rl = &render_list[p_render_list];
	uint32_t element_total = p_max_elements >= 0 ? uint32_t(p_max_elements) : rl->elements.size();

	rl->element_info.resize(p_offset + element_total);
	if (element_total == 0u) {
		return;
	}

	scene_state.grow_instance_buffer(p_render_list, p_offset + element_total, p_offset != 0u);
	if (!scene_state.curr_gpu_ptr[p_render_list] && element_total > 0u) {
		element_total += p_offset;
		p_offset = 0u;
		scene_state.curr_gpu_ptr[p_render_list] = reinterpret_cast<SceneState::InstanceData *>(scene_state.instance_buffer[p_render_list].map_raw_for_upload(0u));
	}

	if (p_render_info) {
		p_render_info[RSE::VIEWPORT_RENDER_INFO_OBJECTS_IN_FRAME] += element_total;
	}

	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
#ifdef MODULE_TEXTURE_STREAMING_ENABLED
	TextureStreaming *texture_streaming = TextureStreaming::get_singleton();
	const void *prev_feedback_material = nullptr;
	uint32_t prev_feedback_index = UINT32_MAX;
#endif
	SceneState::InstanceData *gpu_ptr = scene_state.curr_gpu_ptr[p_render_list] + p_offset;
	void *prev_mesh_surface = nullptr;
	AABB cached_surface_aabb(Vector3(0.0, 0.0, 0.0), Vector3(1.0, 1.0, 1.0));
	Vector4 cached_uv_scale(0.0, 0.0, 0.0, 0.0);

	uint32_t repeats = 0;
	GeometryInstanceSurfaceDataCache *prev_surface = nullptr;
	bool prev_dithered_fade = false;
	const bool merge_across_depth = (p_render_list == RENDER_LIST_OPAQUE || p_render_list == RENDER_LIST_MOTION) && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/merge_draws_across_depth");
	const uint64_t merge_key_mask = merge_across_depth ? ~uint64_t(0xF000) : ~uint64_t(0);
	for (uint32_t i = 0; i < element_total; i++) {
		GeometryInstanceSurfaceDataCache *surface = rl->elements[i + p_offset];
		GeometryInstanceForwardClustered *inst = surface->owner;

		SceneState::InstanceData instance_data;
		_store_instance_transforms(inst, instance_data);

		instance_data.flags = inst->flags_cache;
		instance_data.gi_offset = inst->gi_offset_cache;
		instance_data.layer_mask = inst->layer_mask;
		instance_data.instance_uniforms_ofs = uint32_t(inst->shader_uniforms_offset);
		instance_data.set_lightmap_uv_scale(inst->lightmap_uv_scale);

		if (surface->surface != prev_mesh_surface) {
			prev_mesh_surface = surface->surface;
			uint64_t format = mesh_storage->mesh_surface_get_format(surface->surface);
			if (format & RSE::ARRAY_FLAG_COMPRESS_ATTRIBUTES) {
				cached_surface_aabb = mesh_storage->mesh_surface_get_aabb(surface->surface);
				cached_uv_scale = mesh_storage->mesh_surface_get_uv_scale(surface->surface);
			} else {
				cached_surface_aabb = AABB(Vector3(0.0, 0.0, 0.0), Vector3(1.0, 1.0, 1.0));
				cached_uv_scale = Vector4(0.0, 0.0, 0.0, 0.0);
			}
		}

		uint32_t material_feedback_index = UINT32_MAX;
#ifdef MODULE_TEXTURE_STREAMING_ENABLED
		if (surface->material == prev_feedback_material) {
			material_feedback_index = prev_feedback_index;
		} else {
			prev_feedback_material = surface->material;
			if (surface->material->material_feedback_rid.is_valid()) {
				material_feedback_index = texture_streaming->feedback_buffer_material_index(surface->material->material_feedback_rid);
			}
			prev_feedback_index = material_feedback_index;
		}
#endif

		instance_data.set_compressed_aabb(cached_surface_aabb);
		instance_data.material_feedback_index = material_feedback_index;
		instance_data.set_uv_scale(cached_uv_scale);

		gpu_ptr[i] = instance_data;

		const bool cant_repeat = instance_data.flags & INSTANCE_DATA_FLAG_MULTIMESH || inst->mesh_instance.is_valid();
		const bool dithered_fade = inst->dithered_fade_cache && p_render_list != RENDER_LIST_ALPHA && (p_render_list == RENDER_LIST_SECONDARY || !(surface->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA));

		constexpr uint32_t SHADOW_MERGE_BASE_FLAGS_MASK = INSTANCE_DATA_FLAG_MULTIMESH | INSTANCE_DATA_FLAG_MULTIMESH_FORMAT_2D | INSTANCE_DATA_FLAG_MULTIMESH_HAS_COLOR | INSTANCE_DATA_FLAG_MULTIMESH_HAS_CUSTOM_DATA | INSTANCE_DATA_FLAG_PARTICLES | INSTANCE_DATA_FLAG_MULTIMESH_INDIRECT;
		const bool can_merge = !cant_repeat && (p_shadow_merge
				? RendererForwardClusteredFastPath::can_merge_shadow_surface<GeometryInstanceSurfaceDataCache, GeometryInstanceSurfaceDataCache::FLAG_USES_DOUBLE_SIDED_SHADOWS, GeometryInstanceSurfaceDataCache::FLAG_USES_PARTICLE_TRAILS, SHADOW_MERGE_BASE_FLAGS_MASK>(prev_surface, surface, prev_dithered_fade, dithered_fade, repeats, RenderElementInfo::MAX_REPEATS)
				: (prev_surface != nullptr && ((prev_surface->sort.sort_key1 ^ surface->sort.sort_key1) & merge_key_mask) == 0 && prev_surface->sort.sort_key2 == surface->sort.sort_key2 && prev_surface->uses_lightmap_specular == surface->uses_lightmap_specular && inst->mirror == prev_surface->owner->mirror && dithered_fade == prev_dithered_fade && repeats < RenderElementInfo::MAX_REPEATS));
		if (can_merge) {
			repeats++;
		} else {
			if (repeats > 0) {
				_flush_repeat_run(rl, p_offset + i, repeats);
			}
			repeats = 1;
			if (p_render_info) {
				p_render_info[RSE::VIEWPORT_RENDER_INFO_DRAW_CALLS_IN_FRAME]++;
			}
		}

		rl->element_info[p_offset + i].value = uint32_t(surface->sort.sort_key1 & 0xFFF) | (uint32_t(surface->uses_lightmap_specular) << 12) | (uint32_t(dithered_fade) << 13);
		prev_surface = cant_repeat ? nullptr : surface;
		prev_dithered_fade = dithered_fade;
	}

	if (repeats > 0) {
		_flush_repeat_run(rl, p_offset + element_total, repeats);
	}

	if (p_update_buffer && element_total > 0u) {
		RenderingDevice::get_singleton()->buffer_flush(scene_state.instance_buffer[p_render_list]._get(0u));
	}
}
