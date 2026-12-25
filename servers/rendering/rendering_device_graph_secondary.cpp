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

#include "core/config/project_settings.h"
#include "core/os/os.h"

void RenderingDeviceGraph::initialize(RDD *p_driver, RenderPassCreationFunction p_render_pass_creation_function, uint32_t p_frame_count, RDD::CommandQueueFamilyID p_secondary_command_queue_family, uint32_t p_secondary_command_buffers_per_frame, bool p_early_secondary_recording) {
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

	early_secondary_recording = p_early_secondary_recording && p_secondary_command_buffers_per_frame > 0;
	early_secondary_live_switch = early_secondary_recording && !OS::get_singleton()->get_environment("GARDEN_LIVE_SWITCHES").is_empty();
	early_secondary_min_bytes = uint32_t(MAX(1, int(GLOBAL_GET("rendering/rendering_device/graph/early_secondary_min_kb")))) * 1024;
	early_secondary_chunk_bytes = uint32_t(MAX(1, int(GLOBAL_GET("rendering/rendering_device/graph/early_secondary_chunk_kb")))) * 1024;
	draw_list_times.enabled = !OS::get_singleton()->get_environment("GARDEN_END_PROF").is_empty();
}

BinaryMutex RenderingDeviceGraph::framebuffer_storage_mutex;

void RenderingDeviceGraph::initialize_replay(const RenderingDeviceGraph &p_recording) {
	driver = p_recording.driver;
	driver_workarounds = p_recording.driver_workarounds;
	render_pass_creation_function = p_recording.render_pass_creation_function;
	driver_honors_barriers = p_recording.driver_honors_barriers;
	driver_buffer_clears_with_copy_engine = p_recording.driver_buffer_clears_with_copy_engine;
	driver_texture_clears_with_copy_engine = p_recording.driver_texture_clears_with_copy_engine;
	driver_buffers_require_transitions = p_recording.driver_buffers_require_transitions;
	driver_textures_require_layout_transitions = p_recording.driver_textures_require_layout_transitions;
	draw_list_times.enabled = p_recording.draw_list_times.enabled;
	frames.resize(p_recording.frames.size());
}

void RenderingDeviceGraph::hand_over(RenderingDeviceGraph &r_replay) {
	SWAP(command_data, r_replay.command_data);
	SWAP(command_data_offsets, r_replay.command_data_offsets);
	SWAP(command_normalization_barriers, r_replay.command_normalization_barriers);
	SWAP(command_transition_barriers, r_replay.command_transition_barriers);
	SWAP(command_buffer_barriers, r_replay.command_buffer_barriers);
	SWAP(command_acceleration_structure_barriers, r_replay.command_acceleration_structure_barriers);
	SWAP(command_label_chars, r_replay.command_label_chars);
	SWAP(command_label_colors, r_replay.command_label_colors);
	SWAP(command_label_offsets, r_replay.command_label_offsets);
	SWAP(command_list_nodes, r_replay.command_list_nodes);
	SWAP(frames[frame], r_replay.frames[frame]);
	r_replay.command_count = command_count;
	r_replay.command_label_count = command_label_count;
	r_replay.frame = frame;
}

void RenderingDeviceGraph::take_back(RenderingDeviceGraph &r_replay) {
	SWAP(frames[r_replay.frame], r_replay.frames[r_replay.frame]);
	if (unlikely(draw_list_times.enabled)) {
		DrawListTimes &replayed = r_replay.draw_list_times;
		draw_list_times.replay_on_own_thread = true;
		draw_list_times.chunks += replayed.chunks;
		draw_list_times.dispatch_usec += replayed.dispatch_usec;
		draw_list_times.wait_usec += replayed.wait_usec;
		draw_list_times.replay_usec += replayed.replay_usec;
		draw_list_times.own_chunk_usec += replayed.own_chunk_usec;
		draw_list_times.chunk_usec.add(replayed.chunk_usec.get());
		draw_list_times.empty_chunks.add(replayed.empty_chunks.get());
		replayed.chunks = 0;
		replayed.dispatch_usec = replayed.wait_usec = replayed.replay_usec = replayed.own_chunk_usec = 0;
		replayed.chunk_usec.set(0);
		replayed.empty_chunks.set(0);
	}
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

void RenderingDeviceGraph::begin_frame(uint32_t p_frame, bool p_new_picture) {
	if (!frames.is_empty()) {
		frame = p_frame % frames.size();
		frames[frame].secondary_command_buffers_used = 0;
		frames[frame].early_draw_lists_used = 0;
	}
	if (!p_new_picture) {
		return;
	}
	readers_share_transitions = GLOBAL_GET_CACHED(bool, "rendering/rendering_device/graph/readers_share_transitions");
	if (unlikely(early_secondary_live_switch)) {
		early_secondary_recording = GLOBAL_GET("rendering/rendering_device/graph/early_secondary_recording");
	}
	if (unlikely(draw_list_times.enabled)) {
		_print_draw_list_times();
	}
}

void RenderingDeviceGraph::_print_draw_list_times() {
	DrawListTimes &times = draw_list_times;
	times.owner = Thread::get_caller_id();
	times.frames++;
	const uint64_t now = OS::get_singleton()->get_ticks_usec();
	if (now - times.last_print >= 1000000) {
		const double per_frame = 1.0 / times.frames;
		String sizes;
		for (uint32_t i = 0; i < times.sizes_used; i++) {
			sizes += (i == 0 ? "" : ",") + itos(times.sizes[i] / 1024) + (times.sizes_early[i] ? "e" : "");
		}
		print_line(vformat("[GARDEN_DRAW_LISTS] frames=%d lists=%.1f kb=%.0f early=%.2f chunks=%.2f empty=%.2f | render thread: copy=%.1fus post=%.1fus dispatch=%.1fus wait=%.1fus replay=%.1fus, of dispatch and wait own chunks=%.1fus | workers: chunks=%.1fus | last frame, lists from 16 KB: %s",
				times.frames, times.lists * per_frame, times.bytes * per_frame / 1024.0, times.early_lists * per_frame, times.chunks * per_frame, times.empty_chunks.get() * per_frame,
				times.copy_usec * per_frame, times.post_usec * per_frame, times.dispatch_usec * per_frame, times.wait_usec * per_frame, times.replay_usec * per_frame, times.own_chunk_usec * per_frame, times.chunk_usec.get() * per_frame, sizes) + (times.replay_on_own_thread ? " | dispatch, wait and replay on the frame end thread" : ""));
		times.replay_on_own_thread = false;
		times.last_print = now;
		times.frames = times.lists = times.early_lists = times.chunks = 0;
		times.bytes = times.copy_usec = times.post_usec = times.dispatch_usec = times.wait_usec = times.replay_usec = times.own_chunk_usec = 0;
		times.chunk_usec.set(0);
		times.empty_chunks.set(0);
	}
	times.sizes_used = 0;
}

void RenderingDeviceGraph::_run_secondary_command_buffer_task_static(void *p_userdata) {
	SecondaryCommandBuffer *sec = static_cast<SecondaryCommandBuffer *>(p_userdata);
	sec->graph->_run_secondary_command_buffer_task(sec);
}

struct RenderingDeviceGraph::DrawListSplitState {
	static constexpr uint32_t MAX_SETS = 8;

	struct Slice {
		uint32_t offset = 0;
		uint32_t size = 0;
	};

	Slice pipeline;
	Slice vb;
	Slice ib;
	Slice viewport;
	Slice scissor;
	Slice line_width;
	Slice blend_constants;
	Slice push_constant;
	Slice set_bind[MAX_SETS];

	static _FORCE_INLINE_ uint32_t instruction_size(const RenderingDeviceGraph::DrawListInstruction *p_inst) {
		using DLI = RenderingDeviceGraph::DrawListInstruction;
		switch (p_inst->type) {
			case DLI::TYPE_BIND_INDEX_BUFFER:
				return sizeof(RenderingDeviceGraph::DrawListBindIndexBufferInstruction);
			case DLI::TYPE_BIND_PIPELINE:
				return sizeof(RenderingDeviceGraph::DrawListBindPipelineInstruction);
			case DLI::TYPE_BIND_UNIFORM_SETS: {
				const auto *u = reinterpret_cast<const RenderingDeviceGraph::DrawListBindUniformSetsInstruction *>(p_inst);
				return sizeof(RenderingDeviceGraph::DrawListBindUniformSetsInstruction) + sizeof(RDD::UniformSetID) * u->set_count;
			}
			case DLI::TYPE_BIND_VERTEX_BUFFERS: {
				const auto *v = reinterpret_cast<const RenderingDeviceGraph::DrawListBindVertexBuffersInstruction *>(p_inst);
				return sizeof(RenderingDeviceGraph::DrawListBindVertexBuffersInstruction) + (sizeof(RDD::BufferID) + sizeof(uint64_t)) * v->vertex_buffers_count;
			}
			case DLI::TYPE_CLEAR_ATTACHMENTS: {
				const auto *c = reinterpret_cast<const RenderingDeviceGraph::DrawListClearAttachmentsInstruction *>(p_inst);
				return sizeof(RenderingDeviceGraph::DrawListClearAttachmentsInstruction) + sizeof(RDD::AttachmentClear) * c->attachments_clear_count + sizeof(Rect2i) * c->attachments_clear_rect_count;
			}
			case DLI::TYPE_DRAW:
				return sizeof(RenderingDeviceGraph::DrawListDrawInstruction);
			case DLI::TYPE_DRAW_INDEXED:
				return sizeof(RenderingDeviceGraph::DrawListDrawIndexedInstruction);
			case DLI::TYPE_DRAW_INDIRECT:
				return sizeof(RenderingDeviceGraph::DrawListDrawIndirectInstruction);
			case DLI::TYPE_DRAW_INDEXED_INDIRECT:
				return sizeof(RenderingDeviceGraph::DrawListDrawIndexedIndirectInstruction);
			case DLI::TYPE_DRAW_INDIRECT_COUNT:
				return sizeof(RenderingDeviceGraph::DrawListDrawIndirectCountInstruction);
			case DLI::TYPE_DRAW_INDEXED_INDIRECT_COUNT:
				return sizeof(RenderingDeviceGraph::DrawListDrawIndexedIndirectCountInstruction);
			case DLI::TYPE_EXECUTE_COMMANDS:
				return sizeof(RenderingDeviceGraph::DrawListExecuteCommandsInstruction);
			case DLI::TYPE_NEXT_SUBPASS:
				return sizeof(RenderingDeviceGraph::DrawListNextSubpassInstruction);
			case DLI::TYPE_SET_BLEND_CONSTANTS:
				return sizeof(RenderingDeviceGraph::DrawListSetBlendConstantsInstruction);
			case DLI::TYPE_SET_LINE_WIDTH:
				return sizeof(RenderingDeviceGraph::DrawListSetLineWidthInstruction);
			case DLI::TYPE_SET_PUSH_CONSTANT: {
				const auto *p = reinterpret_cast<const RenderingDeviceGraph::DrawListSetPushConstantInstruction *>(p_inst);
				return sizeof(RenderingDeviceGraph::DrawListSetPushConstantInstruction) + p->size;
			}
			case DLI::TYPE_SET_SCISSOR:
				return sizeof(RenderingDeviceGraph::DrawListSetScissorInstruction);
			case DLI::TYPE_SET_VIEWPORT:
				return sizeof(RenderingDeviceGraph::DrawListSetViewportInstruction);
			case DLI::TYPE_UNIFORM_SET_PREPARE_FOR_USE:
				return sizeof(RenderingDeviceGraph::DrawListUniformSetPrepareForUseInstruction);
			default:
				return 0;
		}
	}

	static void append_aligned(LocalVector<uint8_t> &r_out, const uint8_t *p_src, uint32_t p_sz) {
		if (p_sz == 0) {
			return;
		}
		const uint32_t aligned = (p_sz + 7u) & ~7u;
		const uint32_t base = r_out.size();
		r_out.resize(base + aligned);
		memcpy(r_out.ptr() + base, p_src, p_sz);
		if (aligned > p_sz) {
			memset(r_out.ptr() + base + p_sz, 0, aligned - p_sz);
		}
	}

	void emit_preamble(const uint8_t *p_data, LocalVector<uint8_t> &r_out) const {
		r_out.clear();
		append_aligned(r_out, p_data + viewport.offset, viewport.size);
		append_aligned(r_out, p_data + scissor.offset, scissor.size);
		append_aligned(r_out, p_data + line_width.offset, line_width.size);
		append_aligned(r_out, p_data + blend_constants.offset, blend_constants.size);
		append_aligned(r_out, p_data + pipeline.offset, pipeline.size);
		append_aligned(r_out, p_data + vb.offset, vb.size);
		append_aligned(r_out, p_data + ib.offset, ib.size);
		Slice binds[MAX_SETS];
		uint32_t bind_count = 0;
		for (const Slice &bind : set_bind) {
			append_aligned(r_out, p_data + bind.offset, bind.size);
			uint32_t pos = bind_count;
			while (pos > 0 && binds[pos - 1].offset > bind.offset) {
				pos--;
			}
			if (bind.size == 0 || (pos > 0 && binds[pos - 1].offset == bind.offset)) {
				continue;
			}
			for (uint32_t i = bind_count++; i > pos; i--) {
				binds[i] = binds[i - 1];
			}
			binds[pos] = bind;
		}
		for (uint32_t i = 0; i < bind_count; i++) {
			append_aligned(r_out, p_data + binds[i].offset, binds[i].size);
		}
		append_aligned(r_out, p_data + push_constant.offset, push_constant.size);
	}
	static uint32_t plan_split(const uint8_t *p_base, uint32_t p_total, uint32_t p_want_chunks, uint32_t *r_chunk_starts, DrawListSplitState *r_snaps) {
		using DLI = RenderingDeviceGraph::DrawListInstruction;
		r_chunk_starts[0] = 0;
		DrawListSplitState st;
		uint32_t chunks_found = 1;
		uint32_t next_target = p_total / p_want_chunks;
		uint32_t cur = 0;

		while (cur < p_total) {
			const auto *inst = reinterpret_cast<const DLI *>(p_base + cur);
			const uint32_t sz = instruction_size(inst);
			if (sz == 0) {
				return 0;
			}
			switch (inst->type) {
				case DLI::TYPE_BIND_PIPELINE:
					st.pipeline = { cur, sz };
					break;
				case DLI::TYPE_BIND_VERTEX_BUFFERS:
					st.vb = { cur, sz };
					break;
				case DLI::TYPE_BIND_INDEX_BUFFER:
					st.ib = { cur, sz };
					break;
				case DLI::TYPE_SET_VIEWPORT:
					st.viewport = { cur, sz };
					break;
				case DLI::TYPE_SET_SCISSOR:
					st.scissor = { cur, sz };
					break;
				case DLI::TYPE_SET_LINE_WIDTH:
					st.line_width = { cur, sz };
					break;
				case DLI::TYPE_SET_BLEND_CONSTANTS:
					st.blend_constants = { cur, sz };
					break;
				case DLI::TYPE_SET_PUSH_CONSTANT:
					st.push_constant = { cur, sz };
					break;
				case DLI::TYPE_BIND_UNIFORM_SETS: {
					const auto *u = reinterpret_cast<const RenderingDeviceGraph::DrawListBindUniformSetsInstruction *>(inst);
					if (u->first_set_index + u->set_count > MAX_SETS) {
						return 0;
					}
					for (uint32_t k = 0; k < u->set_count; k++) {
						st.set_bind[u->first_set_index + k] = { cur, sz };
					}
				} break;
				case DLI::TYPE_CLEAR_ATTACHMENTS:
				case DLI::TYPE_EXECUTE_COMMANDS:
				case DLI::TYPE_NEXT_SUBPASS:
				case DLI::TYPE_UNIFORM_SET_PREPARE_FOR_USE:
					return 0;
				default:
					break;
			}
			const uint32_t next_cur = (cur + sz + 7u) & ~7u;
			const bool is_draw = (inst->type == DLI::TYPE_DRAW || inst->type == DLI::TYPE_DRAW_INDEXED ||
					inst->type == DLI::TYPE_DRAW_INDIRECT || inst->type == DLI::TYPE_DRAW_INDEXED_INDIRECT);
			if (is_draw && chunks_found < p_want_chunks && next_cur >= next_target && next_cur < p_total) {
				r_chunk_starts[chunks_found] = next_cur;
				r_snaps[chunks_found] = st;
				chunks_found++;
				next_target = (p_total * chunks_found) / p_want_chunks;
			}
			cur = next_cur;
		}
		return chunks_found;
	}

	static bool take_chunk(SecondaryCommandBuffer *r_secondary) {
		uint32_t starts[RecordedDrawListCommand::MAX_SECONDARY_PER_DRAW_LIST] = {};
		DrawListSplitState snaps[RecordedDrawListCommand::MAX_SECONDARY_PER_DRAW_LIST];
		const uint8_t *base = r_secondary->raw_instruction_data;
		const uint32_t total = r_secondary->raw_instruction_data_size;
		const uint32_t index = r_secondary->chunk_index;
		const uint32_t chunks_found = MAX(1u, plan_split(base, total, r_secondary->chunk_count, starts, snaps));
		if (index >= chunks_found) {
			return false;
		}
		if (index > 0) {
			snaps[index].emit_preamble(base, r_secondary->instruction_data);
		}
		r_secondary->raw_instruction_data = base + starts[index];
		r_secondary->raw_instruction_data_size = (index + 1 < chunks_found ? starts[index + 1] : total) - starts[index];
		return true;
	}

	static int32_t alloc_slot(Frame &r_frame) {
		uint32_t idx = r_frame.secondary_command_buffers_used;
		while (idx < r_frame.secondary_command_buffers.size() && (!r_frame.secondary_command_buffers[idx].command_pool || !r_frame.secondary_command_buffers[idx].command_buffer)) {
			idx++;
		}
		if (idx >= r_frame.secondary_command_buffers.size()) {
			return -1;
		}
		r_frame.secondary_command_buffers_used = idx + 1;
		return int32_t(idx);
	}

	static uint32_t alloc_chunks(Frame &r_frame, uint32_t p_chunks, int32_t *r_indices) {
		const uint32_t saved = r_frame.secondary_command_buffers_used;
		uint32_t got = 0;
		while (got < p_chunks) {
			int32_t idx = alloc_slot(r_frame);
			if (idx < 0) {
				break;
			}
			r_indices[got++] = idx;
		}
		if (got == p_chunks) {
			return p_chunks;
		}
		r_frame.secondary_command_buffers_used = saved;
		if (p_chunks == 1) {
			return 0;
		}
		int32_t idx = alloc_slot(r_frame);
		if (idx < 0) {
			return 0;
		}
		r_indices[0] = idx;
		return 1;
	}
};

void RenderingDeviceGraph::_run_secondary_command_buffer_task(SecondaryCommandBuffer *p_secondary) {
	const uint64_t start = unlikely(draw_list_times.enabled) ? OS::get_singleton()->get_ticks_usec() : 0;
	p_secondary->recorded = false;
	p_secondary->recorded = _record_secondary_command_buffer(p_secondary);
	if (unlikely(draw_list_times.enabled)) {
		const uint64_t usec = OS::get_singleton()->get_ticks_usec() - start;
		if (Thread::get_caller_id() == draw_list_times.owner) {
			draw_list_times.own_chunk_usec += usec;
		} else {
			draw_list_times.chunk_usec.add(usec);
		}
		draw_list_times.empty_chunks.add(p_secondary->empty ? 1 : 0);
	}
}

bool RenderingDeviceGraph::_record_secondary_command_buffer(SecondaryCommandBuffer *p_secondary) {
	p_secondary->empty = p_secondary->chunk_count > 1 && !DrawListSplitState::take_chunk(p_secondary);
	if (p_secondary->empty) {
		return true;
	}
	if (!driver->command_pool_reset(p_secondary->command_pool)) {
		return false;
	}
	if (!driver->command_buffer_begin_secondary(p_secondary->command_buffer, p_secondary->render_pass, 0, p_secondary->framebuffer)) {
		return false;
	}
	if (!p_secondary->instruction_data.is_empty()) {
		p_secondary->run_draw_list_cb(this, p_secondary->command_buffer, p_secondary->instruction_data.ptr(), p_secondary->instruction_data.size());
	}
	if (p_secondary->raw_instruction_data != nullptr && p_secondary->raw_instruction_data_size > 0) {
		p_secondary->run_draw_list_cb(this, p_secondary->command_buffer, p_secondary->raw_instruction_data, p_secondary->raw_instruction_data_size);
	}
	driver->command_buffer_end(p_secondary->command_buffer);
	return true;
}

uint32_t RenderingDeviceGraph::_get_early_secondary_slots() const {
	const Frame &f = frames[frame];
	const uint32_t share = draw_instruction_list.stages.has_flag(RDD::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT) ? 1 : 2;
	const uint32_t slots = f.secondary_command_buffers.size() / share;
	return f.early_draw_lists_used < Frame::MAX_EARLY_DRAW_LISTS / share && f.secondary_command_buffers_used < slots ? slots - f.secondary_command_buffers_used : 0;
}

void RenderingDeviceGraph::_record_draw_list_early(RecordedDrawListCommand *p_draw_list_command) {
	Frame &f = frames[frame];
	const uint32_t max_chunks = MIN(_get_early_secondary_slots(), uint32_t(RecordedDrawListCommand::MAX_SECONDARY_PER_DRAW_LIST));
	LocalVector<uint8_t> &data = f.early_draw_lists[f.early_draw_lists_used++];
	SWAP(data, draw_instruction_list.data);
	p_draw_list_command->early_instruction_data = data.ptr();

	RDD::RenderPassID render_pass;
	{
		MutexLock lock(framebuffer_storage_mutex);
		const HashMap<uint64_t, FramebufferStorage> &storage_map = p_draw_list_command->framebuffer_cache->storage_map;
		if (!storage_map.is_empty()) {
			render_pass = storage_map.begin()->value.render_pass;
		}
	}
	if (!render_pass) {
		RDD::FramebufferID framebuffer;
		_get_draw_list_render_pass_and_framebuffer(p_draw_list_command, render_pass, framebuffer);
	}
	if (!render_pass) {
		return;
	}

	const uint32_t want_chunks = CLAMP(data.size() / early_secondary_chunk_bytes, 1u, max_chunks);
	int32_t indices[RecordedDrawListCommand::MAX_SECONDARY_PER_DRAW_LIST];
	const uint32_t chunks = DrawListSplitState::alloc_chunks(f, want_chunks, indices);
	for (uint32_t i = 0; i < chunks; i++) {
		SecondaryCommandBuffer &sec = f.secondary_command_buffers[indices[i]];
		sec.graph = this;
		sec.run_draw_list_cb = [](RenderingDeviceGraph *p_graph, RDD::CommandBufferID p_command_buffer, const uint8_t *p_data, uint32_t p_size) { p_graph->_run_draw_list_command(p_command_buffer, p_data, p_size); };
		sec.render_pass = render_pass;
		sec.framebuffer = RDD::FramebufferID();
		sec.instruction_data.clear();
		sec.raw_instruction_data = data.ptr();
		sec.raw_instruction_data_size = data.size();
		sec.chunk_index = i;
		sec.chunk_count = chunks;
		sec.recorded = false;
		sec.task = WorkerThreadPool::get_singleton()->add_native_task(&_run_secondary_command_buffer_task_static, &sec, true);
		p_draw_list_command->secondary_indices[i] = indices[i];
	}
	p_draw_list_command->secondary_count = chunks;
	draw_list_times.early_lists++;
	draw_list_times.chunks += chunks;
}

void RenderingDeviceGraph::_dispatch_secondary_draw_lists(const RecordedCommandSort *p_sorted_commands, uint32_t p_sorted_commands_count, RunDrawListCallback p_run_cb, ResolveDrawListRpFbCallback p_resolve_cb) {
	if (!driver_honors_barriers || driver_buffers_require_transitions || frames.is_empty()) {
		return;
	}
	Frame &f = frames[frame];
	uint32_t avail = f.secondary_command_buffers.size() - f.secondary_command_buffers_used;
	if (avail < 2) {
		return;
	}

	constexpr uint32_t MIN_SECONDARY_BYTES = 131072;
	constexpr uint32_t MIN_SPLIT_BYTES = 262144;
	constexpr uint32_t MAX_CANDIDATES = 16;
	RecordedDrawListCommand *candidates[MAX_CANDIDATES];
	uint32_t cand_count = 0;
	uint32_t cap = MIN(avail, MAX_CANDIDATES);

	for (uint32_t i = 0; i < p_sorted_commands_count; i++) {
		uint32_t cmd_idx = p_sorted_commands[i].index;
		RecordedCommand *cmd = reinterpret_cast<RecordedCommand *>(&command_data[command_data_offsets[cmd_idx]]);
		if (cmd->type != RecordedCommand::TYPE_DRAW_LIST) {
			continue;
		}
		RecordedDrawListCommand *dl = static_cast<RecordedDrawListCommand *>(cmd);
		if (dl->instruction_data_size < MIN_SECONDARY_BYTES || dl->has_subpasses || dl->split_cmd_buffer || dl->secondary_count > 0) {
			continue;
		}
		if (cand_count < cap) {
			uint32_t pos = cand_count++;
			while (pos > 0 && candidates[pos - 1]->instruction_data_size < dl->instruction_data_size) {
				candidates[pos] = candidates[pos - 1];
				pos--;
			}
			candidates[pos] = dl;
		} else if (dl->instruction_data_size > candidates[cap - 1]->instruction_data_size) {
			uint32_t pos = cap - 1;
			while (pos > 0 && candidates[pos - 1]->instruction_data_size < dl->instruction_data_size) {
				candidates[pos] = candidates[pos - 1];
				pos--;
			}
			candidates[pos] = dl;
		}
	}

	if (cand_count == 0 || (cand_count == 1 && candidates[0]->instruction_data_size < MIN_SPLIT_BYTES)) {
		return;
	}

	SecondaryCommandBuffer *dispatched[MAX_CANDIDATES];
	uint32_t dispatched_count = 0;
	uint32_t largest = 0;

	for (uint32_t i = 0; i < cand_count && dispatched_count < MAX_CANDIDATES; i++) {
		RecordedDrawListCommand *dl = candidates[i];
		RDD::RenderPassID rp = dl->render_pass;
		RDD::FramebufferID fb = dl->framebuffer;
		if (dl->framebuffer_cache != nullptr) {
			p_resolve_cb(this, dl, rp, fb);
		}
		if (!rp || !fb) {
			continue;
		}

		const uint32_t free_slots = (f.secondary_command_buffers.size() > f.secondary_command_buffers_used)
				? (f.secondary_command_buffers.size() - f.secondary_command_buffers_used)
				: 0u;
		uint32_t reserved = 0;
		for (uint32_t j = i + 1; j < cand_count && candidates[j]->instruction_data_size >= MIN_SPLIT_BYTES; j++) {
			reserved++;
		}
		const uint32_t budget = MIN(free_slots, MAX_CANDIDATES - dispatched_count);
		uint32_t want_chunks = 1;
		if (dl->instruction_data_size >= MIN_SPLIT_BYTES && budget >= reserved + 2) {
			const uint32_t max_for_this = MIN(uint32_t(RecordedDrawListCommand::MAX_SECONDARY_PER_DRAW_LIST), budget - reserved);
			want_chunks = MIN(max_for_this, MAX(2u, dl->instruction_data_size / MIN_SPLIT_BYTES));
		}

		uint32_t chunk_starts[RecordedDrawListCommand::MAX_SECONDARY_PER_DRAW_LIST] = { 0 };
		DrawListSplitState snap[RecordedDrawListCommand::MAX_SECONDARY_PER_DRAW_LIST];
		uint32_t chunks_found = (want_chunks > 1) ? DrawListSplitState::plan_split(dl->instruction_data(), dl->instruction_data_size, want_chunks, chunk_starts, snap) : 1u;
		if (chunks_found <= 1 || dispatched_count + chunks_found > MAX_CANDIDATES) {
			chunks_found = 1;
		}

		int32_t sec_indices[RecordedDrawListCommand::MAX_SECONDARY_PER_DRAW_LIST];
		chunks_found = DrawListSplitState::alloc_chunks(f, chunks_found, sec_indices);
		if (chunks_found == 0) {
			break;
		}

		const uint8_t *base = dl->instruction_data();
		const uint32_t total = dl->instruction_data_size;
		dl->render_pass = rp;
		dl->framebuffer = fb;
		dl->framebuffer_cache = nullptr;
		dl->command_buffer_type = RDD::COMMAND_BUFFER_TYPE_SECONDARY;
		dl->secondary_count = chunks_found;
		for (uint32_t c = 0; c < chunks_found; c++) {
			SecondaryCommandBuffer &sec = f.secondary_command_buffers[sec_indices[c]];
			sec.graph = this;
			sec.run_draw_list_cb = p_run_cb;
			sec.render_pass = rp;
			sec.framebuffer = fb;
			if (c == 0) {
				sec.instruction_data.clear();
			} else {
				snap[c].emit_preamble(base, sec.instruction_data);
			}
			const uint32_t c_start = chunk_starts[c];
			const uint32_t c_end = (c + 1 < chunks_found) ? chunk_starts[c + 1] : total;
			sec.raw_instruction_data = base + c_start;
			sec.raw_instruction_data_size = c_end - c_start;
			sec.chunk_count = 1;
			sec.task = WorkerThreadPool::INVALID_TASK_ID;
			dl->secondary_indices[c] = sec_indices[c];
			if (dispatched_count > 0 && sec.raw_instruction_data_size > dispatched[largest]->raw_instruction_data_size) {
				largest = dispatched_count;
			}
			dispatched[dispatched_count++] = &sec;
		}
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
			WorkerThreadPool::get_singleton()->wait_for_task_completion_or_run_inline(task);
			task = WorkerThreadPool::INVALID_TASK_ID;
		}
	}
}
