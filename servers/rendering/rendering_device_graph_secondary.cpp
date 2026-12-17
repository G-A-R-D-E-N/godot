/**************************************************************************/
/*  rendering_device_graph_secondary.cpp                                  */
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

#include "servers/rendering/rendering_device_graph.h"

void RenderingDeviceGraph::initialize(RDD *p_driver, RenderPassCreationFunction p_render_pass_creation_function, uint32_t p_frame_count, RDD::CommandQueueFamilyID p_secondary_command_queue_family, uint32_t p_secondary_command_buffers_per_frame) {
	DEV_ASSERT(p_driver != nullptr);
	DEV_ASSERT(p_render_pass_creation_function != nullptr);
	DEV_ASSERT(p_frame_count > 0);

	driver = p_driver;
	driver_workarounds = p_driver->get_driver_workarounds();
	render_pass_creation_function = p_render_pass_creation_function;
	frames.resize(p_frame_count);

	for (uint32_t i = 0; i < p_frame_count; i++) {
		frames[i].secondary_command_buffers.resize(p_secondary_command_buffers_per_frame);

		for (uint32_t j = 0; j < p_secondary_command_buffers_per_frame; j++) {
			SecondaryCommandBuffer &secondary = frames[i].secondary_command_buffers[j];
			secondary.command_pool = driver->command_pool_create(p_secondary_command_queue_family, RDD::COMMAND_BUFFER_TYPE_SECONDARY);
			if (secondary.command_pool) {
				secondary.command_buffer = driver->command_buffer_create(secondary.command_pool);
			}
			secondary.task = WorkerThreadPool::INVALID_TASK_ID;
		}
	}

	driver_honors_barriers = driver->api_trait_get(RDD::API_TRAIT_HONORS_PIPELINE_BARRIERS);
	driver_buffer_clears_with_copy_engine = driver->api_trait_get(RDD::API_TRAIT_BUFFER_CLEARS_WITH_COPY_ENGINE);
	driver_texture_clears_with_copy_engine = driver->api_trait_get(RDD::API_TRAIT_TEXTURE_CLEARS_WITH_COPY_ENGINE);
	driver_buffers_require_transitions = driver->api_trait_get(RDD::API_TRAIT_BUFFERS_REQUIRE_TRANSITIONS);
	driver_textures_require_layout_transitions = driver->api_trait_get(RDD::API_TRAIT_TEXTURES_REQUIRE_LAYOUT_TRANSITIONS);
}

void RenderingDeviceGraph::finalize() {
	if (!frames.is_empty()) {
		_wait_for_secondary_command_buffer_tasks();
	}

	for (Frame &f : frames) {
		for (SecondaryCommandBuffer &secondary : f.secondary_command_buffers) {
			if (secondary.command_pool.id != 0) {
				driver->command_pool_free(secondary.command_pool);
			}
		}
	}

	frames.clear();
}

void RenderingDeviceGraph::begin_frame(uint32_t p_frame) {
	if (!frames.is_empty()) {
		frame = p_frame % frames.size();
		frames[frame].secondary_command_buffers_used = 0;
	}
}

void RenderingDeviceGraph::_run_secondary_command_buffer_task_static(void *p_userdata) {
	SecondaryCommandBuffer *sec = static_cast<SecondaryCommandBuffer *>(p_userdata);
	sec->graph->_run_secondary_command_buffer_task(sec);
}

void RenderingDeviceGraph::_run_secondary_command_buffer_task(SecondaryCommandBuffer *p_secondary) {
	p_secondary->recorded = false;
	if (!driver->command_pool_reset(p_secondary->command_pool)) {
		return;
	}
	if (!driver->command_buffer_begin_secondary(p_secondary->command_buffer, p_secondary->render_pass, 0, p_secondary->framebuffer)) {
		return;
	}
	const uint8_t *data = p_secondary->raw_instruction_data != nullptr ? p_secondary->raw_instruction_data : p_secondary->instruction_data.ptr();
	uint32_t size = p_secondary->raw_instruction_data != nullptr ? p_secondary->raw_instruction_data_size : p_secondary->instruction_data.size();
	_run_draw_list_command(p_secondary->command_buffer, data, size);
	driver->command_buffer_end(p_secondary->command_buffer);
	p_secondary->recorded = true;
}

void RenderingDeviceGraph::_dispatch_secondary_draw_lists(const RecordedCommandSort *p_sorted_commands, uint32_t p_sorted_commands_count) {
	if (!driver_honors_barriers || driver_buffers_require_transitions || frames.is_empty()) {
		return;
	}
	Frame &f = frames[frame];
	uint32_t avail = f.secondary_command_buffers.size() - f.secondary_command_buffers_used;
	if (avail < 2) {
		return;
	}

	constexpr uint32_t MIN_SECONDARY_BYTES = 4096;
	constexpr uint32_t MAX_CANDIDATES = 16;
	RecordedDrawListCommand *candidates[MAX_CANDIDATES];
	uint32_t cand_count = 0;
	uint32_t cap = MIN(avail, MAX_CANDIDATES);

	for (uint32_t i = 0; i < p_sorted_commands_count && cand_count < cap; i++) {
		uint32_t cmd_idx = p_sorted_commands[i].index;
		RecordedCommand *cmd = reinterpret_cast<RecordedCommand *>(&command_data[command_data_offsets[cmd_idx]]);
		if (cmd->type != RecordedCommand::TYPE_DRAW_LIST) {
			continue;
		}
		RecordedDrawListCommand *dl = static_cast<RecordedDrawListCommand *>(cmd);
		if (dl->instruction_data_size < MIN_SECONDARY_BYTES || dl->has_subpasses || dl->split_cmd_buffer || dl->secondary_index >= 0) {
			continue;
		}
		candidates[cand_count++] = dl;
	}

	if (cand_count < 2) {
		return;
	}

	SecondaryCommandBuffer *dispatched[MAX_CANDIDATES];
	uint32_t dispatched_count = 0;
	uint32_t largest = 0;
	for (uint32_t i = 0; i < cand_count; i++) {
		RecordedDrawListCommand *dl = candidates[i];
		RDD::RenderPassID rp = dl->render_pass;
		RDD::FramebufferID fb = dl->framebuffer;
		if (dl->framebuffer_cache != nullptr) {
			_get_draw_list_render_pass_and_framebuffer(dl, rp, fb);
		}
		if (!rp || !fb) {
			continue;
		}
		uint32_t sec_idx = f.secondary_command_buffers_used;
		while (sec_idx < f.secondary_command_buffers.size() && (!f.secondary_command_buffers[sec_idx].command_pool || !f.secondary_command_buffers[sec_idx].command_buffer)) {
			sec_idx++;
		}
		if (sec_idx >= f.secondary_command_buffers.size()) {
			break;
		}
		f.secondary_command_buffers_used = sec_idx + 1;
		SecondaryCommandBuffer &sec = f.secondary_command_buffers[sec_idx];
		sec.graph = this;
		sec.render_pass = rp;
		sec.framebuffer = fb;
		sec.raw_instruction_data = dl->instruction_data();
		sec.raw_instruction_data_size = dl->instruction_data_size;
		sec.task = WorkerThreadPool::INVALID_TASK_ID;
		dl->render_pass = rp;
		dl->framebuffer = fb;
		dl->framebuffer_cache = nullptr;
		dl->command_buffer_type = RDD::COMMAND_BUFFER_TYPE_SECONDARY;
		dl->secondary_index = int32_t(sec_idx);
		if (dispatched_count > 0 && sec.raw_instruction_data_size > dispatched[largest]->raw_instruction_data_size) {
			largest = dispatched_count;
		}
		dispatched[dispatched_count++] = &sec;
	}

	if (dispatched_count == 0) {
		return;
	}
	if (largest != 0) {
		SWAP(dispatched[0], dispatched[largest]);
	}

	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	for (uint32_t i = 1; i < dispatched_count; i++) {
		dispatched[i]->task = pool->add_native_task(&_run_secondary_command_buffer_task_static, dispatched[i], true);
	}
	_run_secondary_command_buffer_task(dispatched[0]);
}

void RenderingDeviceGraph::_wait_for_secondary_command_buffer_tasks() {
	for (uint32_t i = 0; i < frames[frame].secondary_command_buffers_used; i++) {
		WorkerThreadPool::TaskID &task = frames[frame].secondary_command_buffers[i].task;
		if (task != WorkerThreadPool::INVALID_TASK_ID) {
			WorkerThreadPool::get_singleton()->wait_for_task_completion(task);
			task = WorkerThreadPool::INVALID_TASK_ID;
		}
	}
}
