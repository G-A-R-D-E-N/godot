/**************************************************************************/
/*  rendering_device_graph_mesh.h                                         */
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

#pragma once

#include "servers/rendering/rendering_device_driver.h"

struct RDGDrawMeshTasksInstruction {
	int type = 0;
	uint32_t group_count_x = 0;
	uint32_t group_count_y = 0;
	uint32_t group_count_z = 0;
};

struct RDGDrawMeshTasksIndirectInstruction {
	int type = 0;
	RDD::BufferID buffer;
	uint32_t offset = 0;
	uint32_t draw_count = 0;
	uint32_t stride = 0;
};

struct RDGDrawMeshTasksIndirectCountInstruction {
	int type = 0;
	RDD::BufferID buffer;
	uint32_t offset = 0;
	RDD::BufferID count_buffer;
	uint32_t count_buffer_offset = 0;
	uint32_t max_draw_count = 0;
	uint32_t stride = 0;
};

struct RDGDrawMeshTasksIndirectCountParams {
	RDD::BufferID buffer;
	uint32_t offset = 0;
	RDD::BufferID count_buffer;
	uint32_t count_buffer_offset = 0;
	uint32_t max_draw_count = 0;
	uint32_t stride = 0;
};

void rdg_init_draw_mesh_tasks(void *p_dst, int p_type, uint32_t p_group_count_x, uint32_t p_group_count_y, uint32_t p_group_count_z);
void rdg_init_draw_mesh_tasks_indirect(void *p_dst, int p_type, RDD::BufferID p_buffer, uint32_t p_offset, uint32_t p_draw_count, uint32_t p_stride);
void rdg_init_draw_mesh_tasks_indirect_count(void *p_dst, int p_type, const RDGDrawMeshTasksIndirectCountParams &p_params);
uint32_t rdg_run_draw_list_mesh_instruction(RDD *p_driver, RDD::CommandBufferID p_command_buffer, uint32_t p_mesh_op, const void *p_instruction);
