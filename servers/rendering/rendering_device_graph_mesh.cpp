/**************************************************************************/
/*  rendering_device_graph_mesh.cpp                                       */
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

struct DrawListDrawMeshTasksInstruction : RenderingDeviceGraph::DrawListInstruction {
	uint32_t group_count_x = 0;
	uint32_t group_count_y = 0;
	uint32_t group_count_z = 0;
};

struct DrawListDrawMeshTasksIndirectInstruction : RenderingDeviceGraph::DrawListInstruction {
	RDD::BufferID buffer;
	uint32_t offset = 0;
	uint32_t draw_count = 0;
	uint32_t stride = 0;
};

struct DrawListDrawMeshTasksIndirectCountInstruction : RenderingDeviceGraph::DrawListInstruction {
	RDD::BufferID buffer;
	uint32_t offset = 0;
	RDD::BufferID count_buffer;
	uint32_t count_buffer_offset = 0;
	uint32_t max_draw_count = 0;
	uint32_t stride = 0;
};

uint32_t RenderingDeviceGraph::_run_draw_list_mesh_instruction(RDD::CommandBufferID p_command_buffer, const DrawListInstruction *p_instruction) {
	switch (p_instruction->type) {
		case DrawListInstruction::TYPE_DRAW_MESH_TASKS: {
			const DrawListDrawMeshTasksInstruction *inst = reinterpret_cast<const DrawListDrawMeshTasksInstruction *>(p_instruction);
			driver->command_render_draw_mesh_tasks(p_command_buffer, inst->group_count_x, inst->group_count_y, inst->group_count_z);
			return sizeof(DrawListDrawMeshTasksInstruction);
		}
		case DrawListInstruction::TYPE_DRAW_MESH_TASKS_INDIRECT: {
			const DrawListDrawMeshTasksIndirectInstruction *inst = reinterpret_cast<const DrawListDrawMeshTasksIndirectInstruction *>(p_instruction);
			driver->command_render_draw_mesh_tasks_indirect(p_command_buffer, inst->buffer, inst->offset, inst->draw_count, inst->stride);
			return sizeof(DrawListDrawMeshTasksIndirectInstruction);
		}
		case DrawListInstruction::TYPE_DRAW_MESH_TASKS_INDIRECT_COUNT: {
			const DrawListDrawMeshTasksIndirectCountInstruction *inst = reinterpret_cast<const DrawListDrawMeshTasksIndirectCountInstruction *>(p_instruction);
			driver->command_render_draw_mesh_tasks_indirect_count(p_command_buffer, inst->buffer, inst->offset, inst->count_buffer, inst->count_buffer_offset, inst->max_draw_count, inst->stride);
			return sizeof(DrawListDrawMeshTasksIndirectCountInstruction);
		}
		default:
			return 0;
	}
}

void RenderingDeviceGraph::add_draw_list_draw_mesh_tasks(uint32_t p_group_count_x, uint32_t p_group_count_y, uint32_t p_group_count_z) {
	DrawListDrawMeshTasksInstruction *instruction = reinterpret_cast<DrawListDrawMeshTasksInstruction *>(_allocate_draw_list_instruction(sizeof(DrawListDrawMeshTasksInstruction)));
	instruction->type = DrawListInstruction::TYPE_DRAW_MESH_TASKS;
	instruction->group_count_x = p_group_count_x;
	instruction->group_count_y = p_group_count_y;
	instruction->group_count_z = p_group_count_z;
}

void RenderingDeviceGraph::add_draw_list_draw_mesh_tasks_indirect(RDD::BufferID p_buffer, uint32_t p_offset, uint32_t p_draw_count, uint32_t p_stride) {
	DrawListDrawMeshTasksIndirectInstruction *instruction = reinterpret_cast<DrawListDrawMeshTasksIndirectInstruction *>(_allocate_draw_list_instruction(sizeof(DrawListDrawMeshTasksIndirectInstruction)));
	instruction->type = DrawListInstruction::TYPE_DRAW_MESH_TASKS_INDIRECT;
	instruction->buffer = p_buffer;
	instruction->offset = p_offset;
	instruction->draw_count = p_draw_count;
	instruction->stride = p_stride;
	draw_instruction_list.stages.set_flag(RDD::PIPELINE_STAGE_DRAW_INDIRECT_BIT);
}

void RenderingDeviceGraph::add_draw_list_draw_mesh_tasks_indirect_count(RDD::BufferID p_buffer, uint32_t p_offset, RDD::BufferID p_count_buffer, uint32_t p_count_buffer_offset, uint32_t p_max_draw_count, uint32_t p_stride) {
	DrawListDrawMeshTasksIndirectCountInstruction *instruction = reinterpret_cast<DrawListDrawMeshTasksIndirectCountInstruction *>(_allocate_draw_list_instruction(sizeof(DrawListDrawMeshTasksIndirectCountInstruction)));
	instruction->type = DrawListInstruction::TYPE_DRAW_MESH_TASKS_INDIRECT_COUNT;
	instruction->buffer = p_buffer;
	instruction->offset = p_offset;
	instruction->count_buffer = p_count_buffer;
	instruction->count_buffer_offset = p_count_buffer_offset;
	instruction->max_draw_count = p_max_draw_count;
	instruction->stride = p_stride;
	draw_instruction_list.stages.set_flag(RDD::PIPELINE_STAGE_DRAW_INDIRECT_BIT);
}
