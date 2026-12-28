/**************************************************************************/
/*  rendering_device_lists_fastpath.cpp                                   */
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
#include "core/os/thread.h"
#include "core/templates/prefetch.h"
#include "servers/rendering/rendering_device.h"

void RenderingDevice::draw_list_submit_fast_batch(DrawListID p_list, const FastDrawItem *p_items, uint32_t p_count, uint32_t p_xforms_set_index, uint32_t p_material_set_index, uint32_t p_push_size) {
	if (p_count == 0) {
		return;
	}
	ERR_FAIL_COND_MSG(render_thread_id != Thread::get_caller_id(), String("This function (") + String(__func__) + String(") can only be called from the render thread. "));
	ERR_FAIL_COND(!draw_list.active);

	draw_graph.reserve_draw_list_bytes(p_count * 160u);

	const bool fast_barriers = driver_honors_pipeline_barriers && descriptor_set_batching;
	static constexpr uint32_t FAR_AHEAD = 12;
	static constexpr uint32_t NEAR_AHEAD = 6;
	const bool read_ahead = p_count > FAR_AHEAD && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/read_ahead");
	struct Upcoming {
		const VertexArray *vertex_array = nullptr;
		const UniformSet *sets[2] = {};
	};
	Upcoming upcoming[16];
	for (uint32_t idx = 0; idx < p_count; idx++) {
		const FastDrawItem &item = p_items[idx];

		if (read_ahead) {
			if (idx + FAR_AHEAD < p_count) {
				const FastDrawItem &next = p_items[idx + FAR_AHEAD];
				const FastDrawItem &before = p_items[idx + FAR_AHEAD - 1];
				Upcoming &u = upcoming[(idx + FAR_AHEAD) % 16];
				u.vertex_array = next.vertex_array != before.vertex_array ? vertex_array_owner.get_address_unchecked(next.vertex_array) : nullptr;
				u.sets[0] = next.xforms_uniform_set != before.xforms_uniform_set ? uniform_set_owner.get_address_unchecked(next.xforms_uniform_set) : nullptr;
				u.sets[1] = next.material_uniform_set != before.material_uniform_set ? uniform_set_owner.get_address_unchecked(next.material_uniform_set) : nullptr;
				if (u.vertex_array) {
					prefetch_read(u.vertex_array, sizeof(VertexArray) + sizeof(uint32_t));
				}
				for (const UniformSet *set : u.sets) {
					if (set) {
						prefetch_read(set, sizeof(UniformSet) + sizeof(uint32_t));
					}
				}
				if (next.use_indices && next.index_array != before.index_array) {
					const IndexArray *index_array = index_array_owner.get_address_unchecked(next.index_array);
					if (index_array) {
						prefetch_read(index_array, sizeof(IndexArray) + sizeof(uint32_t));
					}
				}
			}
			if (idx + NEAR_AHEAD < p_count) {
				const Upcoming &u = upcoming[(idx + NEAR_AHEAD) % 16];
				if (u.vertex_array && u.vertex_array->buffers.ptr()) {
					prefetch_read(reinterpret_cast<const uint8_t *>(u.vertex_array->buffers.ptr()) - 16, 48);
					prefetch_read(reinterpret_cast<const uint8_t *>(u.vertex_array->offsets.ptr()) - 16, 48);
				}
				for (const UniformSet *set : u.sets) {
					if (set && set->draw_trackers.ptr()) {
						prefetch_read(reinterpret_cast<const uint8_t *>(set->draw_trackers.ptr()) - 16, 32);
						prefetch_read(reinterpret_cast<const uint8_t *>(set->draw_trackers_usage.ptr()) - 16, 32);
					}
				}
			}
		}

		if (item.vertex_array != draw_list.state.vertex_array) {
			VertexArray *va = vertex_array_owner.get_or_null(item.vertex_array);
			if (unlikely(va == nullptr)) {
				continue;
			}
			if (unlikely(va->buffers.size() > 32)) {
				ERR_PRINT("Vertex array buffer count exceeded the maximum supported binding count (32).");
				continue;
			}
			if (unlikely(!va->transfer_worker_indices.is_empty())) {
				_check_transfer_worker_vertex_array(va);
			}
			draw_list.state.vertex_array = item.vertex_array;
#ifdef DEBUG_ENABLED
			draw_list.validation.vertex_format = va->description;
			draw_list.validation.vertex_max_instances_allowed = va->max_instances_allowed;
#endif
			draw_list.validation.vertex_array_size = va->vertex_count;
			draw_graph.add_draw_list_bind_vertex_buffers(va->buffers, va->offsets, va->has_dynamic_buffers);
			for (int t = 0; t < va->draw_trackers.size(); t++) {
				draw_graph.add_draw_list_usage(va->draw_trackers[t], RDG::RESOURCE_USAGE_VERTEX_BUFFER_READ);
			}
		}

		if (item.use_indices && item.index_array != draw_list.state.index_array) {
			IndexArray *ia = index_array_owner.get_or_null(item.index_array);
			if (unlikely(ia == nullptr)) {
				continue;
			}
			if (unlikely(ia->transfer_worker_index != -1)) {
				_check_transfer_worker_index_array(ia);
			}
			draw_list.state.index_array = item.index_array;
#ifdef DEBUG_ENABLED
			draw_list.validation.index_array_max_index = ia->max_index;
#endif
			draw_list.validation.index_array_count = ia->indices;
			const uint64_t offset_bytes = ia->offset * (ia->format == INDEX_BUFFER_FORMAT_UINT16 ? sizeof(uint16_t) : sizeof(uint32_t));
			draw_graph.add_draw_list_bind_index_buffer(ia->driver_id, ia->format, offset_bytes);
			if (ia->draw_tracker != nullptr) {
				draw_graph.add_draw_list_usage(ia->draw_tracker, RDG::RESOURCE_USAGE_INDEX_BUFFER_READ);
			}
		}

		if (item.pipeline.is_valid() && item.pipeline != draw_list.state.pipeline) {
#ifndef DEBUG_ENABLED
			const RenderPipeline *pipeline = render_pipeline_owner.get_or_null(item.pipeline);
			if (likely(pipeline != nullptr && draw_list.state.pipeline_shader == pipeline->shader)) {
				draw_list.state.pipeline = item.pipeline;
				draw_graph.add_draw_list_bind_pipeline(pipeline->driver_id, pipeline->stage_bits);
			} else {
				draw_list_bind_render_pipeline(p_list, item.pipeline);
			}
#else
			draw_list_bind_render_pipeline(p_list, item.pipeline);
#endif
		}

		if (item.xforms_uniform_set.is_valid() && (draw_list.state.sets[p_xforms_set_index].uniform_set != item.xforms_uniform_set || !draw_list.state.sets[p_xforms_set_index].bound)) {
			UniformSet *us = uniform_set_owner.get_or_null(item.xforms_uniform_set);
			if (likely(us != nullptr && _uniform_set_get_ready(item.xforms_uniform_set, us))) {
				if (p_xforms_set_index > draw_list.state.set_count) {
					draw_list.state.set_count = p_xforms_set_index;
				}
				draw_list.state.sets[p_xforms_set_index].uniform_set_driver_id = us->driver_id;
				draw_list.state.sets[p_xforms_set_index].bound = false;
				draw_list.state.sets[p_xforms_set_index].uniform_set_format = us->format;
				draw_list.state.sets[p_xforms_set_index].uniform_set = item.xforms_uniform_set;
				draw_list.state.sets[p_xforms_set_index].uniform_set_ptr = us;
				draw_list.state.dirty_sets_mask |= (1u << p_xforms_set_index);
			}
		}

		if (item.material_uniform_set.is_valid() && (draw_list.state.sets[p_material_set_index].uniform_set != item.material_uniform_set || !draw_list.state.sets[p_material_set_index].bound)) {
			UniformSet *us = uniform_set_owner.get_or_null(item.material_uniform_set);
			if (likely(us != nullptr && _uniform_set_get_ready(item.material_uniform_set, us))) {
				if (p_material_set_index > draw_list.state.set_count) {
					draw_list.state.set_count = p_material_set_index;
				}
				draw_list.state.sets[p_material_set_index].uniform_set_driver_id = us->driver_id;
				draw_list.state.sets[p_material_set_index].bound = false;
				draw_list.state.sets[p_material_set_index].uniform_set_format = us->format;
				draw_list.state.sets[p_material_set_index].uniform_set = item.material_uniform_set;
				draw_list.state.sets[p_material_set_index].uniform_set_ptr = us;
				draw_list.state.dirty_sets_mask |= (1u << p_material_set_index);
			}
		}

		if (draw_list.state.dirty_sets_mask != 0) {
			if (likely(fast_barriers)) {
				uint32_t dmask = draw_list.state.dirty_sets_mask;
				while (dmask != 0) {
					const uint32_t lsb = dmask & (~dmask + 1u);
					const uint32_t s = Math::get_shift_from_power_of_2(lsb);
					dmask ^= lsb;
					if (s < draw_list.state.set_count && draw_list.state.sets[s].pipeline_expected_format != 0 && !draw_list.state.sets[s].bound) {
						UniformSet *us = draw_list.state.sets[s].uniform_set_ptr;
						if (likely(us != nullptr)) {
							if (unlikely(!us->shared_textures_to_update.is_empty())) {
								_uniform_set_update_shared(us);
							}
							if (unlikely(!us->pending_clear_textures.is_empty())) {
								_uniform_set_update_clears(us);
							}
							if (unlikely(!us->draw_trackers.is_empty())) {
								draw_graph.add_draw_list_usages(us->draw_trackers, us->draw_trackers_usage);
							}
							draw_list.state.sets[s].bound = true;
							draw_graph.add_draw_list_bind_uniform_sets(draw_list.state.pipeline_shader_driver_id, VectorView<RDD::UniformSetID>(&draw_list.state.sets[s].uniform_set_driver_id, 1), s, 1, us->has_dynamic_buffers);
						}
					}
				}
				draw_list.state.dirty_sets_mask = 0;
			} else {
				draw_list_set_push_constant(p_list, item.push_data, p_push_size);
				draw_list_draw(p_list, item.use_indices != 0, item.instance_count);
				continue;
			}
		}

		if (likely(p_push_size > 0 && item.use_indices)) {
			draw_graph.add_draw_list_push_and_draw_indexed(draw_list.state.pipeline_shader_driver_id, item.push_data, p_push_size, draw_list.validation.index_array_count, item.instance_count);
#ifdef DEBUG_ENABLED
			draw_list.validation.pipeline_push_constant_supplied = true;
#endif
		} else {
			if (p_push_size > 0) {
				draw_graph.add_draw_list_set_push_constant(draw_list.state.pipeline_shader_driver_id, item.push_data, p_push_size);
#ifdef DEBUG_ENABLED
				draw_list.validation.pipeline_push_constant_supplied = true;
#endif
			}
			if (item.use_indices) {
				draw_graph.add_draw_list_draw_indexed(draw_list.validation.index_array_count, item.instance_count, 0);
			} else {
				draw_graph.add_draw_list_draw(draw_list.validation.vertex_array_size, item.instance_count);
			}
		}
	}
}

bool RenderingDevice::draw_list_try_bind_uniform_set(DrawListID p_list, RID p_uniform_set, uint32_t p_index) {
	ERR_FAIL_COND_V_MSG(render_thread_id != Thread::get_caller_id(), false, String("This function (") + String(__func__) + String(") can only be called from the render thread. "));
	ERR_FAIL_COND_V(!draw_list.active, false);
#ifdef DEBUG_ENABLED
	ERR_FAIL_COND_V_MSG(p_index >= driver_max_bound_uniform_sets || p_index >= MAX_UNIFORM_SETS, false,
			"Attempting to bind a descriptor set (" + itos(p_index) + ") greater than what the hardware supports (" + itos(driver_max_bound_uniform_sets) + ").");
#endif
	UniformSet *uniform_set = uniform_set_owner.get_or_null(p_uniform_set);
	if (unlikely(uniform_set == nullptr || !_uniform_set_get_ready(p_uniform_set, uniform_set))) {
		return false;
	}
	if (p_index > draw_list.state.set_count) {
		draw_list.state.set_count = p_index;
	}
	draw_list.state.sets[p_index].uniform_set_driver_id = uniform_set->driver_id;
	draw_list.state.sets[p_index].bound = false;
	draw_list.state.sets[p_index].uniform_set_format = uniform_set->format;
	draw_list.state.sets[p_index].uniform_set = p_uniform_set;
	draw_list.state.sets[p_index].uniform_set_ptr = uniform_set;
	draw_list.state.dirty_sets_mask |= (1u << p_index);
#ifdef DEBUG_ENABLED
	{
		uint32_t attachable_count = uniform_set->attachable_textures.size();
		const UniformSet::AttachableTexture *attachable_ptr = uniform_set->attachable_textures.ptr();
		uint32_t bound_count = draw_list_bound_textures.size();
		const RID *bound_ptr = draw_list_bound_textures.ptr();
		for (uint32_t i = 0; i < attachable_count; i++) {
			for (uint32_t j = 0; j < bound_count; j++) {
				ERR_FAIL_COND_V_MSG(attachable_ptr[i].texture == bound_ptr[j], false,
						"Attempted to use the same texture in framebuffer attachment and a uniform (set: " + itos(p_index) + ", binding: " + itos(attachable_ptr[i].bind) + "), this is not allowed.");
			}
		}
	}
#endif
	return true;
}

bool RenderingDevice::_compute_list_bind_dirty_sets(bool p_allow_batching) {
	RDD::UniformSetID valid_descriptor_ids[MAX_UNIFORM_SETS];
	uint32_t valid_set_count = 0;
	uint32_t first_set_index = 0;
	uint32_t last_set_index = 0;
	bool found_first_set = false;

	for (uint32_t i = 0; i < compute_list.state.set_count; i++) {
		if (compute_list.state.sets[i].pipeline_expected_format == 0) {
			continue;
		}
		if (!compute_list.state.sets[i].bound) {
			ERR_FAIL_NULL_V(compute_list.state.sets[i].uniform_set_ptr, false);
			if (!found_first_set) {
				first_set_index = i;
				found_first_set = true;
			}
		}
	}

	if (!driver_honors_pipeline_barriers) {
		for (uint32_t i = 0; i < compute_list.state.set_count; i++) {
			if (compute_list.state.sets[i].pipeline_expected_format != 0) {
				draw_graph.add_compute_list_uniform_set_prepare_for_use(compute_list.state.pipeline_shader_driver_id, compute_list.state.sets[i].uniform_set_driver_id, i);
			}
		}
	}

	if (!found_first_set) {
		return true;
	}

	constexpr uint32_t MAX_BATCH_DYNAMIC_BUFFERS = 8u;
	uint32_t batch_dynamic_count = 0u;
	for (uint32_t i = first_set_index; i < compute_list.state.set_count; i++) {
		if (compute_list.state.sets[i].pipeline_expected_format == 0 || compute_list.state.sets[i].bound) {
			continue;
		}
		UniformSet *uniform_set = compute_list.state.sets[i].uniform_set_ptr;
		if (p_allow_batching) {
			if (valid_set_count > 0 && (i - last_set_index > 1 || batch_dynamic_count + uniform_set->dynamic_buffer_count > MAX_BATCH_DYNAMIC_BUFFERS)) {
				draw_graph.add_compute_list_bind_uniform_sets(compute_list.state.pipeline_shader_driver_id, VectorView<RDD::UniformSetID>(valid_descriptor_ids, valid_set_count), first_set_index, valid_set_count);
				first_set_index = i;
				valid_set_count = 1;
				valid_descriptor_ids[0] = compute_list.state.sets[i].uniform_set_driver_id;
				batch_dynamic_count = uniform_set->dynamic_buffer_count;
			} else {
				if (valid_set_count == 0) {
					first_set_index = i;
					batch_dynamic_count = 0u;
				}
				valid_descriptor_ids[valid_set_count++] = compute_list.state.sets[i].uniform_set_driver_id;
				batch_dynamic_count += uniform_set->dynamic_buffer_count;
			}
			last_set_index = i;
		} else {
			draw_graph.add_compute_list_bind_uniform_set(compute_list.state.pipeline_shader_driver_id, compute_list.state.sets[i].uniform_set_driver_id, i);
		}
		if (unlikely(!uniform_set->shared_textures_to_update.is_empty())) {
			_uniform_set_update_shared(uniform_set);
		}
		if (unlikely(!uniform_set->pending_clear_textures.is_empty())) {
			_uniform_set_update_clears(uniform_set);
		}
		if (unlikely(!uniform_set->draw_trackers.is_empty())) {
			draw_graph.add_compute_list_usages(uniform_set->draw_trackers, uniform_set->draw_trackers_usage);
		}
		compute_list.state.sets[i].bound = true;
	}

	if (valid_set_count > 0) {
		draw_graph.add_compute_list_bind_uniform_sets(compute_list.state.pipeline_shader_driver_id, VectorView<RDD::UniformSetID>(valid_descriptor_ids, valid_set_count), first_set_index, valid_set_count);
	}
	return true;
}

void RenderingDevice::_invalidate_cached_uniform_set(RID p_id) {
	if (unlikely(draw_list.active)) {
		for (uint32_t i = 0; i < MAX_UNIFORM_SETS; i++) {
			if (draw_list.state.sets[i].uniform_set == p_id) {
				draw_list.state.sets[i].uniform_set_ptr = nullptr;
			}
		}
	}
	if (unlikely(compute_list.active)) {
		for (uint32_t i = 0; i < MAX_UNIFORM_SETS; i++) {
			if (compute_list.state.sets[i].uniform_set == p_id) {
				compute_list.state.sets[i].uniform_set_ptr = nullptr;
			}
		}
	}
}
