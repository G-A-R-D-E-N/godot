/**************************************************************************/
/*  render_forward_clustered_prepared_lists.cpp                           */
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
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"
#include "core/templates/prefetch.h"
#include "servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/rendering_server_default.h"

using namespace RendererSceneRenderImplementation;

void RenderForwardClustered::PreparedList::check(uint32_t p_element, const RD::FastDrawItem &p_item, const void *p_push) {
	uint32_t chunk_index = p_element / CHUNK_ELEMENTS;
	stat_checked++;
	if (chunk_index >= chunk_count) {
		stat_wrong++;
		return;
	}
	while (chunk_index > 0 && p_element < chunks[chunk_index].from) {
		chunk_index--;
	}
	const Chunk &chunk = chunks[chunk_index];
	const RD::FastDrawItem *chunk_items = items.ptr() + chunk_index * CHUNK_ELEMENTS;
	uint32_t slow_index = 0;
	for (uint32_t i = 0; i < chunk.count; i++) {
		const bool slow = slow_index < chunk.slow_count && chunk.slow[slow_index] == i;
		slow_index += slow;
		if (chunk_items[i].push_data[0] != p_element + (slow ? 0u : params.element_offset)) {
			continue;
		}
		if (slow) {
			stat_slow++;
			return;
		}
		const RD::FastDrawItem &item = chunk_items[i];
		const bool same = item.vertex_array == p_item.vertex_array && item.index_array == p_item.index_array && item.pipeline == p_item.pipeline && item.xforms_uniform_set == p_item.xforms_uniform_set && item.material_uniform_set == p_item.material_uniform_set &&
				item.instance_count == p_item.instance_count && item.use_indices == p_item.use_indices && memcmp(item.push_data, p_push, sizeof(item.push_data)) == 0;
		stat_wrong += !same;
		stat_items++;
		compare_matched++;
		return;
	}
	stat_wrong++;
}

_FORCE_INLINE_ bool RenderForwardClustered::_prepare_element(const PreparedList &p_list, uint32_t p_element, RendererForwardClusteredFastPath::PipelineLookupCache<SceneShaderForwardClustered::ShaderData, SceneShaderForwardClustered::ShaderSpecialization, RSE::PrimitiveType, RD::PolygonCullMode, RD::VertexFormatID> &r_last, SceneShaderForwardClustered::ShaderData *&r_last_shader, RID &r_last_pipeline, bool &r_uses_time, RD::FastDrawItem &r_item) {
	const PreparedList::Params &params = p_list.params;
	const GeometryInstanceSurfaceDataCache *surf = p_list.elements[p_element];
	const GeometryInstanceForwardClustered *owner = surf->owner;
	const RenderElementInfo &info = p_list.element_info[p_element];
	const bool color = params.pass_mode == PASS_MODE_COLOR;
	const bool shadow_material = params.pass_mode == PASS_MODE_DEPTH;

	if (owner->mesh_instance.is_valid() || (surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_PARTICLE_TRAILS)) {
		return false;
	}
	if ((owner->base_flags & (INSTANCE_DATA_FLAG_PARTICLES | INSTANCE_DATA_FLAG_MULTIMESH_INDIRECT)) || (p_list.multimesh_motion_vectors && (owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH))) {
		return false;
	}
	if (surf->indirect_gen != p_list.indirect_generation) {
		return false;
	}
	std::atomic_thread_fence(std::memory_order_acquire);
	if (surf->indirect_flags & 5u) {
		return false;
	}
	SceneShaderForwardClustered::ShaderData *shader = shadow_material ? surf->shader_shadow : surf->shader;
	if ((!shadow_material && !surf->material->render_target_cache.is_empty()) || (shader->uses_point_size && p_list.emulate_point_size)) {
		return false;
	}

	SceneShaderForwardClustered::ShaderData::PipelineKey key;
	key.framebuffer_format_id = params.framebuffer_format;
	key.wireframe = params.force_wireframe;
	key.primitive_type = surf->primitive;
	SceneShaderForwardClustered::ShaderSpecialization specialization = params.base_specialization;
	specialization.multimesh = bool(owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH);
	specialization.multimesh_format_2d = bool(owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH_FORMAT_2D);
	specialization.multimesh_has_color = bool(owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH_HAS_COLOR);
	specialization.multimesh_has_custom_data = bool(owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH_HAS_CUSTOM_DATA);
	specialization.material_feedback = params.use_material_feedback && surf->material->material_feedback_rid.is_valid();
	specialization.dithered_instance_fade = info.uses_dithered_fade;

	if (color) {
		specialization.use_light_soft_shadows = info.uses_softshadow;
		specialization.use_light_projector = info.uses_projector;
		specialization.out_of_lamp_reach = info.out_of_lamp_reach;
		specialization.use_directional_soft_shadows = params.use_directional_soft_shadow;
		specialization.use_lightmap_specular = info.uses_lightmap_specular;
		if (info.uses_lightmap) {
			key.color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_LIGHTMAP;
		} else {
			specialization.use_forward_gi = info.uses_forward_gi;
		}
		static constexpr uint32_t FLAG_PAIRS[][2] = {
			{ COLOR_PASS_FLAG_SEPARATE_SPECULAR, SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_SEPARATE_SPECULAR },
			{ COLOR_PASS_FLAG_SSS_RADIUS, SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_SSS_RADIUS },
			{ COLOR_PASS_FLAG_MOTION_VECTORS, SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_MOTION_VECTORS },
			{ COLOR_PASS_FLAG_TRANSPARENT, SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_TRANSPARENT },
			{ COLOR_PASS_FLAG_MULTIVIEW, SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_MULTIVIEW },
			{ COLOR_PASS_FLAG_BOUNCE_SOURCE, SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_BOUNCE_SOURCE },
			{ COLOR_PASS_FLAG_REFLECTION_SOURCE, SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_REFLECTION_SOURCE },
		};
		for (const uint32_t(&pair)[2] : FLAG_PAIRS) {
			if (params.color_pass_flags & pair[0]) {
				key.color_pass_flags |= pair[1];
			}
		}
		key.version = SceneShaderForwardClustered::PIPELINE_VERSION_COLOR_PASS;
	} else if (shadow_material) {
		key.version = params.view_count > 1 ? SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_MULTIVIEW : SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS;
	} else {
		key.version = params.view_count > 1 ? SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS_MULTIVIEW : SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS;
	}

	const uint64_t input_mask = shader->get_known_vertex_input_mask(key.version, key.color_pass_flags);
	const uint8_t vertex_flags = (key.color_pass_flags & SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_MOTION_VECTORS) ? 1u : 0u;
	const GeometryInstanceSurfaceDataCache::FastVertexCache &vertices = surf->fast_va[color ? 1 : 0];
	void *mesh_surface = shadow_material ? surf->surface_shadow : surf->surface;
	if (input_mask == 0 || vertices.surface != mesh_surface || vertices.input_mask != input_mask || vertices.flags != vertex_flags) {
		return false;
	}

	const bool mirror = params.reverse_cull ? !owner->mirror : owner->mirror;
	const RD::PolygonCullMode cull_mode = shader->get_cull_mode_from_cull_variant(mirror ? SceneShaderForwardClustered::ShaderData::CULL_VARIANT_REVERSED : SceneShaderForwardClustered::ShaderData::CULL_VARIANT_NORMAL);
	if (!r_last.matches(shader, r_last_shader, 0, key.primitive_type, cull_mode, vertices.vertex_format, key.color_pass_flags, specialization)) {
		key.vertex_format_id = vertices.vertex_format;
		key.shader_specialization = specialization;
		key.cull_mode = cull_mode;
		const RID *pipeline = p_list.pipelines.getptr({ shader->pipeline_generation, key.hash() });
		if (!pipeline) {
			return false;
		}
		r_last_shader = shader;
		r_last_pipeline = *pipeline;
		r_last.record(0, key.primitive_type, cull_mode, vertices.vertex_format, key.color_pass_flags, specialization);
	}

	r_uses_time = r_uses_time || shader->uses_time;
	r_item.vertex_array = vertices.vertex_array_rd;
	r_item.index_array = likely(info.lod_index == 0) ? RendererForwardClusteredFastPath::get_lod0_index_array(RendererRD::MeshStorage::get_singleton(), surf, shadow_material) : RendererRD::MeshStorage::get_singleton()->mesh_surface_get_index_array(mesh_surface, info.lod_index);
	if (unlikely(r_item.index_array.is_null()) && !RendererRD::MeshStorage::get_singleton()->mesh_surface_has_buffers(mesh_surface)) {
		return false;
	}
	r_item.pipeline = r_last_pipeline;
	r_item.xforms_uniform_set = owner->transforms_uniform_set;
	r_item.material_uniform_set = shadow_material ? surf->material_uniform_set_shadow : surf->material_uniform_set;
	r_item.push_data[0] = p_element + params.element_offset;
	r_item.push_data[1] = 0;
	r_item.push_data[2] = 0;
	r_item.push_data[3] = 0;
	r_item.instance_count = owner->instance_count > 1 ? owner->instance_count : info.repeat;
	r_item.use_indices = r_item.index_array.is_valid();
	return true;
}

void RenderForwardClustered::_prepare_chunk(PreparedList &p_list, uint32_t p_chunk) {
	PreparedList::Chunk &chunk = p_list.chunks[p_chunk];
	RD::FastDrawItem *items = p_list.items.ptr() + p_chunk * PreparedList::CHUNK_ELEMENTS;
	RendererForwardClusteredFastPath::PipelineLookupCache<SceneShaderForwardClustered::ShaderData, SceneShaderForwardClustered::ShaderSpecialization, RSE::PrimitiveType, RD::PolygonCullMode, RD::VertexFormatID> last;
	SceneShaderForwardClustered::ShaderData *last_shader = nullptr;
	RID last_pipeline;
	const bool color = p_list.params.pass_mode == PASS_MODE_COLOR;
	const bool shadow_material = p_list.params.pass_mode == PASS_MODE_DEPTH;
	uint32_t count = 0;
	uint32_t slow_count = 0;
	bool uses_time = false;
	for (uint32_t i = chunk.from; i < chunk.to; i++) {
		if (i + 10 < p_list.element_count) {
			prefetch_read(p_list.elements[i + 10], offsetof(GeometryInstanceSurfaceDataCache, compilation_dirty_element));
		}
		if (i + 5 < p_list.element_count) {
			const GeometryInstanceSurfaceDataCache *next = p_list.elements[i + 5];
			prefetch_read(&next->owner->base_flags, 24);
			prefetch_read(&next->owner->mirror);
			prefetch_read(&next->owner->transforms_uniform_set, 24);
			if (next->material) {
				prefetch_read(&next->material->material_feedback_rid);
			}
		}
		const GeometryInstanceSurfaceDataCache *surf = p_list.elements[i];
		if (color && surf->color_pass_inclusion_mask && (p_list.params.color_pass_flags & surf->color_pass_inclusion_mask) == 0) {
			continue;
		}
		if (surf->owner->instance_count == 0 || !(shadow_material ? surf->surface_shadow : surf->surface)) {
			continue;
		}
		const uint32_t repeat = p_list.element_info[i].repeat;
		if (!_prepare_element(p_list, i, last, last_shader, last_pipeline, uses_time, items[count])) {
			items[count].push_data[0] = i;
			items[count].instance_count = repeat;
			chunk.slow[slow_count++] = uint8_t(count);
		}
		count++;
		i += repeat - 1;
	}
	chunk.count = count;
	chunk.slow_count = slow_count;
	chunk.uses_time = uses_time;
	if (p_list.encode) {
		RD *rd = RD::get_singleton();
		if (rd->encode_fast_draws_begin(chunk.encoding, p_list.encode_without_materials)) {
			uint32_t next = 0;
			bool complete = true;
			for (uint32_t s = 0; s < slow_count && complete; s++) {
				complete = rd->encode_fast_draws(items, next, chunk.slow[s], TRANSFORMS_UNIFORM_SET, MATERIAL_UNIFORM_SET, PreparedList::PUSH_SIZE, chunk.encoding);
				next = chunk.slow[s] + 1u;
			}
			if (complete) {
				rd->encode_fast_draws(items, next, count, TRANSFORMS_UNIFORM_SET, MATERIAL_UNIFORM_SET, PreparedList::PUSH_SIZE, chunk.encoding);
			}
			rd->encode_fast_draws_end();
		}
	}
}

void RenderForwardClustered::_run_prepared_lists(void *p_self) {
	RenderForwardClustered *self = static_cast<RenderForwardClustered *>(p_self);
	for (PreparedList &list : self->prepared_lists) {
		for (uint32_t i = 0; i < list.chunk_count && !list.cancelled.load(std::memory_order_relaxed); i++) {
			uint32_t expected = PreparedList::CHUNK_FREE;
			if (list.chunks[i].state.compare_exchange_strong(expected, PreparedList::CHUNK_WORKER, std::memory_order_acq_rel)) {
				_prepare_chunk(list, i);
				list.chunks[i].state.store(PreparedList::CHUNK_READY, std::memory_order_release);
			}
		}
	}
}

void RenderForwardClustered::_start_prepared_lists() {
	static constexpr uint32_t MIN_ELEMENTS = 256;
	static constexpr uint32_t MAX_PIPELINES = 16384;
	static const int checking = OS::get_singleton()->get_environment("GARDEN_PREPARE_CHECK").to_int();
	static const bool live_switches = !OS::get_singleton()->get_environment("GARDEN_LIVE_SWITCHES").is_empty();
	const bool draw_with_ubershader = unlikely(live_switches) && int(ProjectSettings::get_singleton()->get_setting("garden_test/draw_with_ubershader", 0)) != 0;
	const RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	const bool encode = GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/encode_lists_on_worker") && RD::get_singleton()->can_encode_fast_draws();
	const bool encode_without_materials = GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/encode_draws_without_materials");
	bool any = false;

	ERR_FAIL_COND(prepared_task_count != 0);
	const bool leaves_depth_out = _was_left_out(last_color_left_out_frame.get(), RSG::rasterizer->get_frame_number());
	for (PreparedList &list : prepared_lists) {
		if (list.specialization_changes != scene_shader.default_specialization_changes || list.pipelines.size() > MAX_PIPELINES) {
			list.pipelines.clear();
			list.learned.clear();
			list.specialization_changes = scene_shader.default_specialization_changes;
		}
		for (const PreparedList::Learned &learned : list.learned) {
			list.pipelines[learned.ref] = learned.pipeline;
		}
		list.learned.clear();
		const RenderList &source = render_list[&list == &prepared_lists[PREPARED_PASS_ALPHA] ? RENDER_LIST_ALPHA : RENDER_LIST_OPAQUE];
		list.elements = source.elements.ptr();
		list.element_info = source.element_info.ptr();
		list.element_count = &list == &prepared_lists[PREPARED_PASS_COLOR] ? MIN(source.elements.size(), scene_state.skin_from) : source.elements.size();
		list.chunk_count = 0;
		list.params = list.last_params;
		list.multimesh_motion_vectors = mesh_storage->has_any_multimesh_motion_vectors();
		list.indirect_generation = mesh_storage->get_indirect_draw_generation();
		list.emulate_point_size = scene_shader.emulate_point_size;
		list.instance_count_changes = instance_count_changes;
		list.encode = encode;
		list.encode_without_materials = encode_without_materials;
		list.checking = checking;
		list.comparing = false;
		list.cancelled.store(false, std::memory_order_relaxed);

		const PassMode mode = list.params.pass_mode;
		if ((leaves_depth_out && &list == &prepared_lists[PREPARED_PASS_DEPTH]) || list.element_count < MIN_ELEMENTS || list.pipelines.is_empty() || draw_with_ubershader || get_debug_draw_mode() != RSE::VIEWPORT_DEBUG_DRAW_DISABLED || (mode != PASS_MODE_COLOR && mode != PASS_MODE_DEPTH && mode != PASS_MODE_DEPTH_NORMAL_ROUGHNESS)) {
			continue;
		}
		list.items.resize_uninitialized(list.element_count);
		list.chunk_count = MIN((list.element_count + PreparedList::CHUNK_ELEMENTS - 1) / PreparedList::CHUNK_ELEMENTS, PreparedList::MAX_CHUNKS);
		uint32_t from = 0;
		for (uint32_t i = 0; i < list.chunk_count; i++) {
			const uint32_t end = (i + 1) * PreparedList::CHUNK_ELEMENTS;
			PreparedList::Chunk &chunk = list.chunks[i];
			chunk.from = from;
			chunk.to = end >= list.element_count ? list.element_count : end - 1 + list.element_info[end - 1].repeat;
			from = chunk.to;
			chunk.state.store(PreparedList::CHUNK_FREE, std::memory_order_relaxed);
		}
		any = true;
	}
	if (any) {
		prepared_task_count = CLAMP(GLOBAL_GET_CACHED(int, "rendering/limits/forward_renderer/prepare_lists_tasks"), 1, int(MAX_PREPARED_TASKS));
		for (uint32_t i = 0; i < prepared_task_count; i++) {
			prepared_tasks[i] = WorkerThreadPool::get_singleton()->add_native_task(&_run_prepared_lists, this, true);
		}
	}
}

void RenderForwardClustered::_finish_prepared_lists(bool p_cancel) {
	if (prepared_task_count > 0) {
		if (p_cancel) {
			for (PreparedList &list : prepared_lists) {
				list.cancelled.store(true, std::memory_order_relaxed);
			}
		}
		for (uint32_t i = 0; i < prepared_task_count; i++) {
			WorkerThreadPool::get_singleton()->wait_for_task_completion_or_run_inline(prepared_tasks[i]);
		}
		prepared_task_count = 0;
	}
	if (!p_cancel) {
		return;
	}

	static const bool log = !OS::get_singleton()->get_environment("GARDEN_PREPARE_CHECK").is_empty() || !OS::get_singleton()->get_environment("OPENCW_RCPU_SPLIT").is_empty();
	if (unlikely(log)) {
		prepared_frames++;
		for (PreparedList &list : prepared_lists) {
			if (list.comparing && list.compare_expected != list.compare_matched) {
				list.stat_wrong += list.compare_expected > list.compare_matched ? list.compare_expected - list.compare_matched : 1u;
			}
		}
		const uint64_t now = OS::get_singleton()->get_ticks_usec();
		if (now - prepared_log_usec > 1000000u) {
			const double per_frame = 1.0 / double(prepared_frames);
			uint32_t waits = 0;
			uint32_t longest_wait = 0;
			RD::get_singleton()->take_encoding_waits(waits, longest_wait);
			for (PreparedList &list : prepared_lists) {
				print_line(vformat("[GARDEN_PREPARED] pass=%d frames=%d ready=%.1f taken=%.1f late=%.2f items=%.0f slow=%.0f other_pass=%d submit_us=%.0f slow_us=%.0f copied=%.0f runs=%.1f outdated=%d pipelines=%d checked=%d wrong=%d changes_held=%d longest_us=%d",
						int(list.last_params.pass_mode), (int64_t)prepared_frames, list.stat_ready * per_frame, list.stat_taken * per_frame, list.stat_late * per_frame, list.stat_items * per_frame, list.stat_slow * per_frame, (int64_t)list.stat_wrong_params,
						list.stat_submit_usec * per_frame, list.stat_slow_usec * per_frame, list.stat_copied * per_frame, list.stat_runs * per_frame, (int64_t)list.stat_outdated, (int64_t)list.pipelines.size(), (int64_t)list.stat_checked, (int64_t)list.stat_wrong, (int64_t)waits, (int64_t)longest_wait));
				list.stat_ready = list.stat_taken = list.stat_late = list.stat_items = list.stat_slow = list.stat_wrong_params = list.stat_submit_usec = list.stat_slow_usec = list.stat_copied = list.stat_runs = list.stat_outdated = 0;
			}
			prepared_log_usec = now;
			prepared_frames = 0;
		}
	}
}

bool RenderForwardClustered::_render_prepared_list(RD::DrawListID p_draw_list, RD::FramebufferFormatID p_framebuffer_format, RenderListParameters *p_params) {
	PreparedList &list = *p_params->prepared;
	PreparedList::Params actual;
	actual.pass_mode = p_params->pass_mode;
	actual.color_pass_flags = p_params->color_pass_flags;
	actual.view_count = p_params->view_count;
	actual.framebuffer_format = p_framebuffer_format;
	actual.element_offset = p_params->element_offset;
	actual.base_specialization = p_params->base_specialization;
	actual.reverse_cull = p_params->reverse_cull;
	actual.force_wireframe = p_params->force_wireframe;
	actual.use_directional_soft_shadow = p_params->use_directional_soft_shadow;
	actual.use_material_feedback = p_params->use_material_feedback;
	if (list.element_count == uint32_t(p_params->element_count)) {
		list.last_params = actual;
	}
	if (list.chunk_count == 0) {
		return false;
	}
	if (!(list.params == actual) || list.elements != p_params->elements || list.element_info != p_params->element_info || list.element_count != uint32_t(p_params->element_count) || p_params->indirect_pass2_only ||
			list.specialization_changes != scene_shader.default_specialization_changes || list.instance_count_changes != instance_count_changes || list.indirect_generation != RendererRD::MeshStorage::get_singleton()->get_indirect_draw_generation()) {
		list.stat_wrong_params++;
		list.cancelled.store(true, std::memory_order_relaxed);
		return false;
	}
	if (unlikely(list.checking == 1)) {
		_finish_prepared_lists(false);
		list.comparing = true;
		list.compare_expected = 0;
		list.compare_matched = 0;
		for (uint32_t c = 0; c < list.chunk_count; c++) {
			list.compare_expected += list.chunks[c].count - list.chunks[c].slow_count;
			list.stat_ready += list.chunks[c].state.load(std::memory_order_acquire) == PreparedList::CHUNK_READY;
		}
		return false;
	}

	RD *rd = RD::get_singleton();
	rd->draw_list_bind_uniform_set(p_draw_list, render_base_uniform_set, SCENE_UNIFORM_SET);
	rd->draw_list_bind_uniform_set(p_draw_list, p_params->render_pass_uniform_set, RENDER_PASS_UNIFORM_SET);
	rd->draw_list_bind_uniform_set(p_draw_list, scene_shader.default_vec4_xform_uniform_set, TRANSFORMS_UNIFORM_SET);

	static const bool log = !OS::get_singleton()->get_environment("OPENCW_RCPU_SPLIT").is_empty();
	static constexpr uint32_t PUSH_SIZE = PreparedList::PUSH_SIZE;
	static_assert(PUSH_SIZE == sizeof(SceneState::PushConstant) - sizeof(SceneState::PushConstantUbershader));
	uint32_t slow_from = 0;
	uint32_t slow_to = 0;
	bool uses_time = false;
	const auto draw_slow = [&]() {
		if (slow_from == slow_to) {
			return;
		}
		const uint64_t start = unlikely(log) ? OS::get_singleton()->get_ticks_usec() : 0;
		_render_list(p_draw_list, p_framebuffer_format, p_params, slow_from, slow_to);
		if (unlikely(log)) {
			list.stat_slow_usec += OS::get_singleton()->get_ticks_usec() - start;
		}
		slow_from = slow_to;
	};
	const auto add_slow = [&](uint32_t p_from, uint32_t p_to) {
		if (slow_from != slow_to && slow_to != p_from) {
			draw_slow();
		}
		if (slow_from == slow_to) {
			slow_from = p_from;
		}
		slow_to = p_to;
	};
	const auto submit = [&](const RD::FastDrawItem *p_items, uint32_t p_from, uint32_t p_to, const RD::FastDrawEncoding *p_encoding, uint32_t &r_run) {
		if (p_from == p_to) {
			return;
		}
		draw_slow();
		const uint64_t start = unlikely(log) ? OS::get_singleton()->get_ticks_usec() : 0;
		if (!p_encoding) {
			rd->draw_list_submit_fast_batch(p_draw_list, p_items + p_from, p_to - p_from, TRANSFORMS_UNIFORM_SET, MATERIAL_UNIFORM_SET, PUSH_SIZE);
		} else {
			for (; r_run < p_encoding->runs.size() && p_encoding->runs[r_run].first < p_to; r_run++) {
				if (unlikely(list.checking)) {
					list.stat_wrong += rd->draw_list_check_fast_run(p_draw_list, p_items, *p_encoding, r_run, TRANSFORMS_UNIFORM_SET, MATERIAL_UNIFORM_SET, PUSH_SIZE);
					list.stat_checked += p_encoding->runs[r_run].count;
				} else {
					list.stat_copied += rd->draw_list_submit_fast_run(p_draw_list, p_items, *p_encoding, r_run, TRANSFORMS_UNIFORM_SET, MATERIAL_UNIFORM_SET, PUSH_SIZE);
				}
				list.stat_runs++;
			}
		}
		if (unlikely(log)) {
			list.stat_submit_usec += OS::get_singleton()->get_ticks_usec() - start;
		}
		list.stat_items += p_to - p_from;
	};

	for (uint32_t c = 0; c < list.chunk_count; c++) {
		PreparedList::Chunk &chunk = list.chunks[c];
		uint32_t state = PreparedList::CHUNK_FREE;
		if (!chunk.state.compare_exchange_strong(state, PreparedList::CHUNK_TAKEN, std::memory_order_acq_rel) && state == PreparedList::CHUNK_WORKER) {
			static constexpr uint64_t LONGEST_WAIT_USEC = 40;
			const uint64_t start = OS::get_singleton()->get_ticks_usec();
			do {
				state = chunk.state.load(std::memory_order_acquire);
			} while (state == PreparedList::CHUNK_WORKER && OS::get_singleton()->get_ticks_usec() - start < LONGEST_WAIT_USEC);
			list.stat_late += state == PreparedList::CHUNK_WORKER;
		}
		if (state != PreparedList::CHUNK_READY) {
			list.stat_taken++;
			if (chunk.from != chunk.to) {
				add_slow(chunk.from, chunk.to);
			}
			continue;
		}
		list.stat_ready++;
		uses_time = uses_time || chunk.uses_time;
		const RD::FastDrawItem *items = list.items.ptr() + c * PreparedList::CHUNK_ELEMENTS;
		const bool encoded = list.encode && rd->draw_list_use_encoding(chunk.encoding, list.checking != 0);
		const RD::FastDrawEncoding *encoding = encoded ? &chunk.encoding : nullptr;
		list.stat_outdated += list.encode && !encoded;
		uint32_t run = 0;
		uint32_t next = 0;
		for (uint32_t s = 0; s < chunk.slow_count; s++) {
			const uint32_t position = chunk.slow[s];
			submit(items, next, position, encoding, run);
			add_slow(items[position].push_data[0], items[position].push_data[0] + items[position].instance_count);
			next = position + 1;
		}
		list.stat_slow += chunk.slow_count;
		submit(items, next, chunk.count, encoding, run);
		if (unlikely(list.checking) && encoded) {
			list.stat_wrong += rd->draw_list_check_encoding(chunk.encoding);
		}
	}
	const uint32_t covered = list.chunks[list.chunk_count - 1].to;
	if (covered < list.element_count) {
		add_slow(covered, list.element_count);
	}
	draw_slow();
	if (uses_time) {
		RenderingServerDefault::redraw_request();
	}
	return true;
}
