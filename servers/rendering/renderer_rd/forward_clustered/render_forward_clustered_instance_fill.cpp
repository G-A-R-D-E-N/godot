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
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_TEXTURE_STREAMING_ENABLED
#include "modules/texture_streaming/texture_streaming.h"
#endif

using namespace RendererSceneRenderImplementation;

bool RenderForwardClustered::SceneState::fits_instance_buffers() {
	static const bool fits = GLOBAL_GET("rendering/limits/forward_renderer/fit_instance_buffers");
	return fits;
}

void RenderForwardClustered::SceneState::upload_kept_instance_data(RenderListType p_render_list, uint32_t p_element_count) {
	ERR_FAIL_COND(p_element_count == 0 || p_element_count > kept_instance_data.size());
	grow_instance_buffer(p_render_list, p_element_count, false);
	curr_gpu_ptr[p_render_list] = reinterpret_cast<InstanceData *>(instance_buffer[p_render_list].map_raw_for_upload(0u));
	ERR_FAIL_NULL(curr_gpu_ptr[p_render_list]);
	memcpy(curr_gpu_ptr[p_render_list], kept_instance_data.ptr(), p_element_count * sizeof(InstanceData));
}

void RenderForwardClustered::SceneState::grow_instance_buffer(RenderListType p_render_list, uint32_t p_req_element_count, bool p_append) {
	if (p_req_element_count > 0) {
		if (fits_instance_buffers()) {
			DEV_ASSERT(!p_append);
			const uint32_t places = FittedUmaSizes::round_up(p_req_element_count, INSTANCE_DATA_BUFFER_MIN_SIZE);
			static const bool one_copy = GLOBAL_GET("rendering/limits/forward_renderer/keep_one_copy_of_instance_buffers");
			instance_buffer[p_render_list].prepare_for_map_fitted(places * sizeof(SceneState::InstanceData), MultiUmaBufferType::STORAGE, one_copy);
			curr_gpu_ptr[p_render_list] = nullptr;
			return;
		}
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

void RenderForwardClustered::FillPart::clear() {
	for (LocalVector<GeometryInstanceSurfaceDataCache *> &list : surfaces) {
		list.clear();
	}
	turns.clear();
	used = 0;
	primitives = 0;
}

void RenderForwardClustered::FillPart::wait_for_turn(GeometryInstanceForwardClustered *p_instance) {
	Turn turn;
	turn.instance = p_instance;
	for (int i = 0; i < RENDER_LIST_MAX; i++) {
		turn.surfaces_before[i] = surfaces[i].size();
	}
	turns.push_back(turn);
}

void RenderForwardClustered::FillPart::move_to(RenderList *p_lists, uint32_t *r_taken, const uint32_t *p_until) const {
	for (int i = 0; i < RENDER_LIST_MAX; i++) {
		const uint32_t until = p_until ? p_until[i] : surfaces[i].size();
		if (until > r_taken[i]) {
			LocalVector<GeometryInstanceSurfaceDataCache *> &elements = p_lists[i].elements;
			const uint32_t first = elements.size();
			elements.resize(first + until - r_taken[i]);
			memcpy(elements.ptr() + first, surfaces[i].ptr() + r_taken[i], sizeof(GeometryInstanceSurfaceDataCache *) * (until - r_taken[i]));
			r_taken[i] = until;
		}
	}
}

uint32_t RenderForwardClustered::_get_fill_part_count(uint32_t p_instances) {
	if (!GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/fill_lists_on_workers")) {
		return 1;
	}
	return CLAMP(p_instances / MIN_INSTANCES_PER_FILL_PART, 1u, MAX_FILL_PARTS);
}

void RenderForwardClustered::RenderList::sort_by_key_from_last_order(bool p_depth_last) {
	static const bool check = !OS::get_singleton()->get_environment("GARDEN_SORT_CHECK").is_empty();
	if (unlikely(check)) {
		static uint64_t lists = 0;
		static uint64_t wrong = 0;
		uint64_t before = 0;
		uint64_t after = 0;
		for (const GeometryInstanceSurfaceDataCache *surface : elements) {
			before += uint64_t(hash_murmur3_one_64(uint64_t(surface)));
		}
		RendererForwardClusteredFastPath::sort_by_key_from_last_order(elements.ptr(), elements.size(), sort_scratch, last_order, p_depth_last);
		for (const GeometryInstanceSurfaceDataCache *surface : elements) {
			after += uint64_t(hash_murmur3_one_64(uint64_t(surface)));
		}
		wrong += RendererForwardClusteredFastPath::count_out_of_order(elements.ptr(), elements.size(), sort_scratch, p_depth_last) + (before != after);
		if (++lists % 1000 == 0) {
			print_line(vformat("[GARDEN_SORT_CHECK] lists=%d wrong=%d surfaces=%d moved=%d full_sorts=%d", (int64_t)lists, (int64_t)wrong, (int64_t)last_order.total, (int64_t)last_order.total_moved, (int64_t)last_order.full_sorts));
		}
		return;
	}
	RendererForwardClusteredFastPath::sort_by_key_from_last_order(elements.ptr(), elements.size(), sort_scratch, last_order, p_depth_last);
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

void RenderForwardClustered::_store_instance_data(const GeometryInstanceSurfaceDataCache *p_surface, uint32_t p_feedback_index, InstanceSurfaceBounds &r_bounds, SceneState::InstanceData &r_data) {
	const GeometryInstanceForwardClustered *inst = p_surface->owner;
	_store_instance_transforms(inst, r_data);

	r_data.flags = inst->flags_cache;
	r_data.gi_offset = inst->gi_offset_cache;
	r_data.layer_mask = inst->layer_mask;
	r_data.instance_uniforms_ofs = uint32_t(inst->shader_uniforms_offset);
	r_data.set_lightmap_uv_scale(inst->lightmap_uv_scale);

	if (p_surface->surface != r_bounds.surface) {
		RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
		r_bounds.surface = p_surface->surface;
		if (mesh_storage->mesh_surface_get_format(p_surface->surface) & RSE::ARRAY_FLAG_COMPRESS_ATTRIBUTES) {
			r_bounds.aabb = mesh_storage->mesh_surface_get_aabb(p_surface->surface);
			r_bounds.uv_scale = mesh_storage->mesh_surface_get_uv_scale(p_surface->surface);
		} else {
			r_bounds.aabb = AABB(Vector3(0.0, 0.0, 0.0), Vector3(1.0, 1.0, 1.0));
			r_bounds.uv_scale = Vector4(0.0, 0.0, 0.0, 0.0);
		}
	}

	r_data.set_compressed_aabb(r_bounds.aabb);
	r_data.material_feedback_index = p_feedback_index;
	r_data.set_uv_scale(r_bounds.uv_scale);
}

_FORCE_INLINE_ void RenderForwardClustered::_read_ahead_instance(GeometryInstanceSurfaceDataCache *const *p_surfaces, uint32_t p_index, uint32_t p_count, bool p_whole) {
	if (p_index + 10 < p_count) {
		const GeometryInstanceSurfaceDataCache *next = p_surfaces[p_index + 10];
		prefetch_read(next, 48);
		prefetch_read(&next->owner);
		prefetch_read(&next->surface);
	}
	if (p_index + 5 < p_count) {
		const GeometryInstanceForwardClustered *next = p_surfaces[p_index + 5]->owner;
		if (p_whole) {
			prefetch_read(next, uint32_t(reinterpret_cast<uintptr_t>(&next->voxel_gi_instances) - reinterpret_cast<uintptr_t>(next)));
		} else {
			prefetch_read(&next->flags_cache);
			prefetch_read(&next->mirror);
			prefetch_read(&next->dithered_fade_cache);
		}
	}
}

void RenderForwardClustered::_run_instance_write_job(void *p_job) {
	const InstanceWriteJob *job = static_cast<const InstanceWriteJob *>(p_job);
	const bool check = !job->expected.is_empty();
	uint32_t wrong = 0;
	InstanceSurfaceBounds bounds;
	for (uint32_t i = 0; i < job->count; i++) {
		if (job->read_ahead) {
			_read_ahead_instance(job->surfaces, i, job->count, true);
		}
		SceneState::InstanceData data;
		if (unlikely(check)) {
			memset(&data, 0, sizeof(data));
		}
		_store_instance_data(job->surfaces[i], job->feedback_indices[i], bounds, data);
		if (unlikely(check)) {
			wrong += memcmp(&data, &job->expected[i], sizeof(data)) != 0;
		}
		job->destination[i] = data;
	}
	if (unlikely(check)) {
		static SafeNumeric<uint64_t> jobs;
		static SafeNumeric<uint64_t> total;
		static SafeNumeric<uint64_t> total_wrong;
		total.add(job->count);
		total_wrong.add(wrong);
		if (jobs.increment() % 500 == 0 || wrong > 0) {
			print_line(vformat("[GARDEN_FILL_CHECK] objects=%d wrong=%d", (int64_t)total.get(), (int64_t)total_wrong.get()));
		}
	}
}

void RenderForwardClustered::_list_lamp_bounds(const RenderDataRD *p_render_data) {
	lamp_bounds.clear();
	lamp_bounds_version++;
	checks_lamp_reach = p_render_data->lights != nullptr && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/lamp_code_only_in_reach");
	if (!checks_lamp_reach) {
		return;
	}
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	for (uint32_t i = 0; i < p_render_data->lights->size(); i++) {
		const RID light = (*p_render_data->lights)[i];
		if (light_storage->owns_light_instance(light) && light_storage->light_get_type(light_storage->light_instance_get_base_light(light)) != RSE::LIGHT_DIRECTIONAL) {
			lamp_bounds.push_back(light_storage->light_instance_get_base_aabb(light).abs().grow(1.0));
		}
	}
}

bool RenderForwardClustered::_is_out_of_lamp_reach(GeometryInstanceForwardClustered *p_instance) const {
	if (p_instance->lamp_bounds_version != lamp_bounds_version) {
		p_instance->lamp_bounds_version = lamp_bounds_version;
		p_instance->out_of_lamp_reach = !(p_instance->base_flags & (INSTANCE_DATA_FLAG_PARTICLES | INSTANCE_DATA_FLAG_MULTIMESH_INDIRECT));
		for (uint32_t i = 0; i < lamp_bounds.size() && p_instance->out_of_lamp_reach; i++) {
			p_instance->out_of_lamp_reach = !lamp_bounds[i].intersects_inclusive(p_instance->transformed_aabb);
		}
	}
	return p_instance->out_of_lamp_reach;
}

void RenderForwardClustered::_fill_instance_data(RenderListType p_render_list, int *p_render_info, uint32_t p_offset, int32_t p_max_elements, bool p_update_buffer, bool p_shadow_merge) {
	RenderList *rl = &render_list[p_render_list];
	uint32_t element_total = p_max_elements >= 0 ? uint32_t(p_max_elements) : rl->elements.size();

	rl->element_info.resize(p_offset + element_total);
	if (element_total == 0u) {
		return;
	}

	if (p_render_list == RENDER_LIST_OPAQUE) {
		RenderingDevice::get_singleton()->buffer_write_tasks_wait();
	}
	const bool keeps_data = !p_update_buffer && SceneState::fits_instance_buffers();
	if (keeps_data) {
		scene_state.kept_instance_data.resize(p_offset + element_total);
	} else {
		scene_state.grow_instance_buffer(p_render_list, p_offset + element_total, p_offset != 0u);
		if (!scene_state.curr_gpu_ptr[p_render_list] && element_total > 0u) {
			element_total += p_offset;
			p_offset = 0u;
			scene_state.curr_gpu_ptr[p_render_list] = reinterpret_cast<SceneState::InstanceData *>(scene_state.instance_buffer[p_render_list].map_raw_for_upload(0u));
		}
	}

	if (p_render_info) {
		p_render_info[RSE::VIEWPORT_RENDER_INFO_OBJECTS_IN_FRAME] += element_total;
	}

#ifdef MODULE_TEXTURE_STREAMING_ENABLED
	TextureStreaming *texture_streaming = TextureStreaming::get_singleton();
	const void *prev_feedback_material = nullptr;
	uint32_t prev_feedback_index = UINT32_MAX;
#endif
	SceneState::InstanceData *gpu_ptr = (keeps_data ? scene_state.kept_instance_data.ptr() : scene_state.curr_gpu_ptr[p_render_list]) + p_offset;
	InstanceSurfaceBounds bounds;

	static constexpr uint32_t MIN_WORKER_ELEMENTS = 256;
	const bool on_worker = p_render_list == RENDER_LIST_OPAQUE && p_update_buffer && element_total >= MIN_WORKER_ELEMENTS && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/instance_data_on_worker");
	static const bool check_worker = !OS::get_singleton()->get_environment("GARDEN_FILL_CHECK").is_empty();
	const bool read_ahead = GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/read_ahead");
	if (on_worker) {
		instance_write_job.surfaces = rl->elements.ptr() + p_offset;
		instance_write_job.destination = gpu_ptr;
		instance_write_job.count = element_total;
		instance_write_job.read_ahead = read_ahead;
		instance_write_job.feedback_indices.resize(element_total);
		instance_write_job.expected.resize(check_worker ? element_total : 0);
	}

	uint32_t repeats = 0;
	GeometryInstanceSurfaceDataCache *prev_surface = nullptr;
	bool prev_dithered_fade = false;
	bool prev_out_of_reach = false;
	const bool checks_reach = checks_lamp_reach && p_render_list != RENDER_LIST_SECONDARY;
	const bool merge_across_depth = (p_render_list == RENDER_LIST_OPAQUE || p_render_list == RENDER_LIST_MOTION) && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/merge_draws_across_depth");
	const uint64_t merge_key_mask = merge_across_depth ? ~uint64_t(0xF000) : ~uint64_t(0);
	const uint32_t skin_from = p_render_list == RENDER_LIST_OPAQUE ? scene_state.skin_from : (p_render_list == RENDER_LIST_MOTION ? scene_state.motion_skin_from : UINT32_MAX);
	for (uint32_t i = 0; i < element_total; i++) {
		if (read_ahead) {
			_read_ahead_instance(rl->elements.ptr() + p_offset, i, element_total, !on_worker);
		}
		GeometryInstanceSurfaceDataCache *surface = rl->elements[i + p_offset];
		GeometryInstanceForwardClustered *inst = surface->owner;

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

		if (on_worker) {
			instance_write_job.feedback_indices[i] = material_feedback_index;
			if (unlikely(check_worker)) {
				memset(&instance_write_job.expected[i], 0, sizeof(SceneState::InstanceData));
				_store_instance_data(surface, material_feedback_index, bounds, instance_write_job.expected[i]);
			}
		} else {
			SceneState::InstanceData instance_data;
			_store_instance_data(surface, material_feedback_index, bounds, instance_data);
			if (p_render_list == RENDER_LIST_ALPHA && surface->edge_fade < 255) {
				const uint32_t fade = (instance_data.flags >> INSTANCE_DATA_FLAGS_FADE_SHIFT) * surface->edge_fade / 255;
				instance_data.flags = (instance_data.flags & ~INSTANCE_DATA_FLAGS_FADE_MASK) | (fade << INSTANCE_DATA_FLAGS_FADE_SHIFT);
			}
			gpu_ptr[i] = instance_data;
		}

		const bool cant_repeat = inst->flags_cache & INSTANCE_DATA_FLAG_MULTIMESH || inst->mesh_instance.is_valid();
		const bool dithered_fade = inst->dithered_fade_cache && p_render_list != RENDER_LIST_ALPHA && (p_render_list == RENDER_LIST_SECONDARY || !(surface->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA));

		const bool out_of_reach = checks_reach && _is_out_of_lamp_reach(inst);

		constexpr uint32_t SHADOW_MERGE_BASE_FLAGS_MASK = INSTANCE_DATA_FLAG_MULTIMESH | INSTANCE_DATA_FLAG_MULTIMESH_FORMAT_2D | INSTANCE_DATA_FLAG_MULTIMESH_HAS_COLOR | INSTANCE_DATA_FLAG_MULTIMESH_HAS_CUSTOM_DATA | INSTANCE_DATA_FLAG_PARTICLES | INSTANCE_DATA_FLAG_MULTIMESH_INDIRECT;
		const bool can_merge = !cant_repeat && p_offset + i != skin_from && (p_shadow_merge
				? RendererForwardClusteredFastPath::can_merge_shadow_surface<GeometryInstanceSurfaceDataCache, GeometryInstanceSurfaceDataCache::FLAG_USES_DOUBLE_SIDED_SHADOWS, GeometryInstanceSurfaceDataCache::FLAG_USES_PARTICLE_TRAILS, SHADOW_MERGE_BASE_FLAGS_MASK>(prev_surface, surface, prev_dithered_fade, dithered_fade, repeats, RenderElementInfo::MAX_REPEATS)
				: (prev_surface != nullptr && ((prev_surface->sort.sort_key1 ^ surface->sort.sort_key1) & merge_key_mask) == 0 && prev_surface->sort.sort_key2 == surface->sort.sort_key2 && prev_surface->uses_lightmap_specular == surface->uses_lightmap_specular && inst->mirror == prev_surface->owner->mirror && dithered_fade == prev_dithered_fade && out_of_reach == prev_out_of_reach && repeats < RenderElementInfo::MAX_REPEATS));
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

		rl->element_info[p_offset + i].value = uint32_t(surface->sort.sort_key1 & 0xFFF) | (uint32_t(surface->uses_lightmap_specular) << 12) | (uint32_t(dithered_fade) << 13) | (uint32_t(out_of_reach) << 14);
		prev_surface = cant_repeat ? nullptr : surface;
		prev_dithered_fade = dithered_fade;
		prev_out_of_reach = out_of_reach;
	}

	if (repeats > 0) {
		_flush_repeat_run(rl, p_offset + element_total, repeats);
	}

	if (on_worker) {
		RenderingDevice::get_singleton()->buffer_write_task_add(scene_state.instance_buffer[p_render_list]._get(0u), WorkerThreadPool::get_singleton()->add_native_task(&_run_instance_write_job, &instance_write_job, true));
	} else if (p_update_buffer && element_total > 0u) {
		RenderingDevice::get_singleton()->buffer_flush(scene_state.instance_buffer[p_render_list]._get(0u));
	}
}
