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

#include "rendering_device_graph_mesh.h"

void rdg_init_draw_mesh_tasks(void *p_dst, int p_type, uint32_t p_group_count_x, uint32_t p_group_count_y, uint32_t p_group_count_z) {
	RDGDrawMeshTasksInstruction *inst = reinterpret_cast<RDGDrawMeshTasksInstruction *>(p_dst);
	inst->type = p_type;
	inst->group_count_x = p_group_count_x;
	inst->group_count_y = p_group_count_y;
	inst->group_count_z = p_group_count_z;
}

void rdg_init_draw_mesh_tasks_indirect(void *p_dst, int p_type, RDD::BufferID p_buffer, uint32_t p_offset, uint32_t p_draw_count, uint32_t p_stride) {
	RDGDrawMeshTasksIndirectInstruction *inst = reinterpret_cast<RDGDrawMeshTasksIndirectInstruction *>(p_dst);
	inst->type = p_type;
	inst->buffer = p_buffer;
	inst->offset = p_offset;
	inst->draw_count = p_draw_count;
	inst->stride = p_stride;
}

void rdg_init_draw_mesh_tasks_indirect_count(void *p_dst, int p_type, const RDGDrawMeshTasksIndirectCountParams &p_params) {
	RDGDrawMeshTasksIndirectCountInstruction *inst = reinterpret_cast<RDGDrawMeshTasksIndirectCountInstruction *>(p_dst);
	inst->type = p_type;
	inst->buffer = p_params.buffer;
	inst->offset = p_params.offset;
	inst->count_buffer = p_params.count_buffer;
	inst->count_buffer_offset = p_params.count_buffer_offset;
	inst->max_draw_count = p_params.max_draw_count;
	inst->stride = p_params.stride;
}

uint32_t rdg_run_draw_list_mesh_instruction(RDD *p_driver, RDD::CommandBufferID p_command_buffer, uint32_t p_mesh_op, const void *p_instruction) {
	switch (p_mesh_op) {
		case 0: {
			const RDGDrawMeshTasksInstruction *inst = reinterpret_cast<const RDGDrawMeshTasksInstruction *>(p_instruction);
			p_driver->command_render_draw_mesh_tasks(p_command_buffer, inst->group_count_x, inst->group_count_y, inst->group_count_z);
			return sizeof(RDGDrawMeshTasksInstruction);
		}
		case 1: {
			const RDGDrawMeshTasksIndirectInstruction *inst = reinterpret_cast<const RDGDrawMeshTasksIndirectInstruction *>(p_instruction);
			p_driver->command_render_draw_mesh_tasks_indirect(p_command_buffer, inst->buffer, inst->offset, inst->draw_count, inst->stride);
			return sizeof(RDGDrawMeshTasksIndirectInstruction);
		}
		case 2: {
			const RDGDrawMeshTasksIndirectCountInstruction *inst = reinterpret_cast<const RDGDrawMeshTasksIndirectCountInstruction *>(p_instruction);
			p_driver->command_render_draw_mesh_tasks_indirect_count(p_command_buffer, inst->buffer, inst->offset, inst->count_buffer, inst->count_buffer_offset, inst->max_draw_count, inst->stride);
			return sizeof(RDGDrawMeshTasksIndirectCountInstruction);
		}
		default:
			return 0;
	}
}
