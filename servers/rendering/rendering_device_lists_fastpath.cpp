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

#include "core/os/thread.h"
#include "servers/rendering/rendering_device.h"

bool RenderingDevice::draw_list_try_bind_uniform_set(DrawListID p_list, RID p_uniform_set, uint32_t p_index) {
	ERR_FAIL_COND_V_MSG(render_thread_id != Thread::get_caller_id(), false, String("This function (") + String(__func__) + String(") can only be called from the render thread. "));
	ERR_FAIL_COND_V(!draw_list.active, false);
#ifdef DEBUG_ENABLED
	ERR_FAIL_COND_V_MSG(p_index >= driver_max_bound_uniform_sets || p_index >= MAX_UNIFORM_SETS, false,
			"Attempting to bind a descriptor set (" + itos(p_index) + ") greater than what the hardware supports (" + itos(driver_max_bound_uniform_sets) + ").");
#endif
	UniformSet *uniform_set = uniform_set_owner.get_or_null(p_uniform_set);
	if (unlikely(uniform_set == nullptr)) {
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

	for (uint32_t i = first_set_index; i < compute_list.state.set_count; i++) {
		if (compute_list.state.sets[i].pipeline_expected_format == 0 || compute_list.state.sets[i].bound) {
			continue;
		}
		UniformSet *uniform_set = compute_list.state.sets[i].uniform_set_ptr;
		if (p_allow_batching) {
			if (valid_set_count > 0 && i - last_set_index > 1) {
				draw_graph.add_compute_list_bind_uniform_sets(compute_list.state.pipeline_shader_driver_id, VectorView<RDD::UniformSetID>(valid_descriptor_ids, valid_set_count), first_set_index, valid_set_count);
				first_set_index = i;
				valid_set_count = 1;
				valid_descriptor_ids[0] = compute_list.state.sets[i].uniform_set_driver_id;
			} else {
				if (valid_set_count == 0) {
					first_set_index = i;
				}
				valid_descriptor_ids[valid_set_count++] = compute_list.state.sets[i].uniform_set_driver_id;
			}
			last_set_index = i;
		} else {
			draw_graph.add_compute_list_bind_uniform_set(compute_list.state.pipeline_shader_driver_id, compute_list.state.sets[i].uniform_set_driver_id, i);
		}
		_uniform_set_update_shared(uniform_set);
		_uniform_set_update_clears(uniform_set);
		draw_graph.add_compute_list_usages(uniform_set->draw_trackers, uniform_set->draw_trackers_usage);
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
