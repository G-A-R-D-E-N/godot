/**************************************************************************/
/*  rendering_device_graph_encoded_draws.cpp                               */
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

#include "core/templates/prefetch.h"
#include "servers/rendering/rendering_device_graph.h"

static constexpr uint32_t _align_encoded(uint32_t p_size) {
	return (p_size + 7u) & 0xFFFFFFF8u;
}

uint32_t RenderingDeviceGraph::encoded_size(const EncodedDraws &p_draws) {
	return _align_encoded(p_draws.data.size());
}

template <typename T>
T *RenderingDeviceGraph::_encode_instruction(EncodedDraws &r_draws, DrawListInstruction::Type p_type, uint32_t p_extra_bytes) {
	const uint32_t offset = encoded_size(r_draws);
	r_draws.data.resize_initialized(offset + sizeof(T) + p_extra_bytes);
	T *instruction = reinterpret_cast<T *>(&r_draws.data[offset]);
	instruction->type = p_type;
	return instruction;
}

void RenderingDeviceGraph::encode_bind_vertex_buffers(EncodedDraws &r_draws, Span<RDD::BufferID> p_buffers, Span<uint64_t> p_offsets) {
	const uint32_t count = p_buffers.size();
	DrawListBindVertexBuffersInstruction *instruction = _encode_instruction<DrawListBindVertexBuffersInstruction>(r_draws, DrawListInstruction::TYPE_BIND_VERTEX_BUFFERS, count * (sizeof(RDD::BufferID) + sizeof(uint64_t)));
	instruction->vertex_buffers_count = count;
	for (uint32_t i = 0; i < count; i++) {
		instruction->vertex_buffers()[i] = p_buffers[i];
		instruction->vertex_buffer_offsets()[i] = p_offsets[i];
	}
	if (count > 0) {
		r_draws.stages.set_flag(RDD::PIPELINE_STAGE_VERTEX_INPUT_BIT);
	}
}

void RenderingDeviceGraph::encode_bind_index_buffer(EncodedDraws &r_draws, RDD::BufferID p_buffer, RDD::IndexBufferFormat p_format, uint32_t p_offset) {
	DrawListBindIndexBufferInstruction *instruction = _encode_instruction<DrawListBindIndexBufferInstruction>(r_draws, DrawListInstruction::TYPE_BIND_INDEX_BUFFER);
	instruction->buffer = p_buffer;
	instruction->format = p_format;
	instruction->offset = p_offset;
	if (p_buffer.id != 0) {
		r_draws.stages.set_flag(RDD::PIPELINE_STAGE_VERTEX_INPUT_BIT);
	}
}

void RenderingDeviceGraph::encode_bind_pipeline(EncodedDraws &r_draws, RDD::PipelineID p_pipeline, BitField<RDD::PipelineStageBits> p_stages) {
	_encode_instruction<DrawListBindPipelineInstruction>(r_draws, DrawListInstruction::TYPE_BIND_PIPELINE)->pipeline = p_pipeline;
	r_draws.stages = r_draws.stages | p_stages;
}

void RenderingDeviceGraph::encode_bind_uniform_set(EncodedDraws &r_draws, RDD::ShaderID p_shader, RDD::UniformSetID p_uniform_set, uint32_t p_set_index) {
	DrawListBindUniformSetsInstruction *instruction = _encode_instruction<DrawListBindUniformSetsInstruction>(r_draws, DrawListInstruction::TYPE_BIND_UNIFORM_SETS, sizeof(RDD::UniformSetID));
	instruction->shader = p_shader;
	instruction->first_set_index = p_set_index;
	instruction->set_count = 1;
	instruction->uniform_set_ids()[0] = p_uniform_set;
}

void RenderingDeviceGraph::encode_push_and_draw_indexed(EncodedDraws &r_draws, RDD::ShaderID p_shader, const void *p_data, uint32_t p_data_size, uint32_t p_index_count, uint32_t p_instance_count) {
	DrawListSetPushConstantInstruction *push = _encode_instruction<DrawListSetPushConstantInstruction>(r_draws, DrawListInstruction::TYPE_SET_PUSH_CONSTANT, p_data_size);
	push->size = p_data_size;
	push->shader = p_shader;
	memcpy(push->data(), p_data, p_data_size);
	DrawListDrawIndexedInstruction *draw = _encode_instruction<DrawListDrawIndexedInstruction>(r_draws, DrawListInstruction::TYPE_DRAW_INDEXED);
	draw->index_count = p_index_count;
	draw->instance_count = p_instance_count;
}

void RenderingDeviceGraph::encode_usage(EncodedDraws &r_draws, ResourceTracker *p_tracker, ResourceUsage p_usage) {
	uint32_t &recent = r_draws.recent[(uint64_t(p_tracker) >> 6) % EncodedDraws::RECENT];
	if (recent != 0 && r_draws.trackers[recent - 1] == p_tracker && r_draws.usages[recent - 1] == p_usage) {
		return;
	}
	r_draws.trackers.push_back(p_tracker);
	r_draws.usages.push_back(p_usage);
	recent = r_draws.trackers.size();
}

void RenderingDeviceGraph::add_draw_list_encoded_usages(const EncodedDraws &p_draws) {
	static constexpr uint32_t AHEAD = 8;
	draw_instruction_list.stages = draw_instruction_list.stages | p_draws.stages;
	const uint32_t count = p_draws.trackers.size();
	for (uint32_t i = 0; i < count; i++) {
		if (i + AHEAD < count) {
			prefetch_read(p_draws.trackers[i + AHEAD], sizeof(ResourceTracker));
		}
		add_draw_list_usage(p_draws.trackers[i], p_draws.usages[i]);
	}
}

void RenderingDeviceGraph::add_draw_list_encoded(const EncodedDraws &p_draws, uint32_t p_from, uint32_t p_to) {
	const uint32_t offset = _align_encoded(draw_instruction_list.data.size());
	draw_instruction_list.data.resize_uninitialized(offset + p_to - p_from);
	memcpy(draw_instruction_list.data.ptr() + offset, p_draws.data.ptr() + p_from, p_to - p_from);
}

RenderingDeviceGraph::EncodedCheck RenderingDeviceGraph::begin_encoded_check(uint32_t p_bytes) {
	const uint32_t size = draw_instruction_list.data.size();
	draw_instruction_list.data.reserve(size + p_bytes);
	memset(draw_instruction_list.data.ptr() + size, 0, p_bytes);
	EncodedCheck check;
	check.size = size;
	check.data_from = _align_encoded(size);
	check.trackers_from = draw_instruction_list.command_trackers.size();
	check.stages = draw_instruction_list.stages;
	return check;
}

uint32_t RenderingDeviceGraph::end_encoded_check(const EncodedDraws &p_draws, uint32_t p_from, uint32_t p_to, const EncodedCheck &p_check) {
	const uint32_t bytes = draw_instruction_list.data.size() - p_check.data_from;
	uint32_t wrong = bytes != p_to - p_from || memcmp(draw_instruction_list.data.ptr() + p_check.data_from, p_draws.data.ptr() + p_from, bytes) != 0;
	BitField<RDD::PipelineStageBits> missing = draw_instruction_list.stages;
	missing.clear_flag(p_check.stages);
	missing.clear_flag(p_draws.stages);
	wrong += !missing.is_empty();
	for (uint32_t i = p_check.trackers_from; i < draw_instruction_list.command_trackers.size(); i++) {
		int64_t found = p_draws.trackers.find(draw_instruction_list.command_trackers[i]);
		while (found >= 0 && p_draws.usages[found] != draw_instruction_list.command_tracker_usages[i]) {
			found = p_draws.trackers.find(draw_instruction_list.command_trackers[i], found + 1);
		}
		wrong += found < 0;
	}
	if (wrong == 0) {
		draw_instruction_list.data.resize_uninitialized(p_check.size);
		add_draw_list_encoded(p_draws, p_from, p_to);
		wrong += draw_instruction_list.data.size() != p_check.data_from + bytes || memcmp(draw_instruction_list.data.ptr() + p_check.data_from, p_draws.data.ptr() + p_from, bytes) != 0;
	}
	return wrong;
}

uint32_t RenderingDeviceGraph::check_encoded_usages(const EncodedDraws &p_draws) const {
	BitField<RDD::PipelineStageBits> missing = p_draws.stages;
	missing.clear_flag(draw_instruction_list.stages);
	uint32_t wrong = !missing.is_empty();
	for (const ResourceTracker *tracker : p_draws.trackers) {
		wrong += tracker->draw_list_index != draw_instruction_list.index;
	}
	return wrong;
}
