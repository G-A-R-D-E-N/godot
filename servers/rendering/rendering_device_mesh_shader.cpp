/**************************************************************************/
/*  rendering_device_mesh_shader.cpp                                      */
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

#include "servers/rendering/rendering_device.h"

#include "core/object/class_db.h"
#include "core/os/thread.h"

bool RenderingDevice::_validate_render_pipeline_pre_raster_stages(const Shader *p_shader, VertexFormatID p_vertex_format) const {
	const bool has_vertex_stage = p_shader->stage_bits.has_flag(RDD::PIPELINE_STAGE_VERTEX_SHADER_BIT);
	const bool has_tess_stage = p_shader->stage_bits.has_flag(RDD::PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT) ||
			p_shader->stage_bits.has_flag(RDD::PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT);
	const bool has_task_stage = p_shader->stage_bits.has_flag(RDD::PIPELINE_STAGE_TASK_SHADER_BIT);
	const bool has_mesh_stage = p_shader->stage_bits.has_flag(RDD::PIPELINE_STAGE_MESH_SHADER_BIT);
	ERR_FAIL_COND_V_MSG(!has_vertex_stage && !has_mesh_stage, false, "Pre-raster shader (vertex or mesh shader) is not provided for pipeline creation.");
	if (has_task_stage || has_mesh_stage) {
		ERR_FAIL_COND_V_MSG(!driver->has_feature(RDD::SUPPORTS_MESH_SHADERS), false, "Device does not support mesh shaders (VK_EXT_mesh_shader).");
		ERR_FAIL_COND_V_MSG(!has_mesh_stage, false, "Task shader requires a mesh shader stage in the same render pipeline.");
		ERR_FAIL_COND_V_MSG(has_vertex_stage || has_tess_stage, false, "Mesh shader pipelines cannot mix task/mesh stages with vertex or tessellation stages.");
		ERR_FAIL_COND_V_MSG(p_vertex_format != INVALID_ID, false, "Mesh shader pipelines must use INVALID_ID for vertex format.");
	}
	return true;
}

bool RenderingDevice::_draw_list_prepare_mesh_draw() {
#ifdef DEBUG_ENABLED
	ERR_FAIL_COND_V_MSG(!draw_list.validation.pipeline_active, false, "No render pipeline was set before attempting to draw mesh tasks.");
	if (draw_list.validation.pipeline_push_constant_size > 0) {
		ERR_FAIL_COND_V_MSG(!draw_list.validation.pipeline_push_constant_supplied, false,
				"The shader in this pipeline requires a push constant to be set before drawing, but it's not present.");
	}
#endif

	for (uint32_t i = 0; i < draw_list.state.set_count; i++) {
		if (draw_list.state.sets[i].pipeline_expected_format == 0) {
			continue;
		}
#ifdef DEBUG_ENABLED
		if (draw_list.state.sets[i].pipeline_expected_format != draw_list.state.sets[i].uniform_set_format) {
			if (draw_list.state.sets[i].uniform_set_format == 0) {
				ERR_FAIL_V_MSG(false, vformat("Uniforms were never supplied for set (%d) at the time of drawing mesh tasks, which are required by the pipeline.", i));
			} else if (uniform_set_owner.owns(draw_list.state.sets[i].uniform_set)) {
				UniformSet *us = uniform_set_owner.get_or_null(draw_list.state.sets[i].uniform_set);
				const String us_info = us ? vformat("(%d):\n%s\n", i, _shader_uniform_debug(us->shader_id, us->shader_set)) : vformat("(%d, which was just freed) ", i);
				ERR_FAIL_V_MSG(false, vformat("Uniforms supplied for set %sare not the same format as required by the pipeline shader. Pipeline shader requires the following bindings:\n%s", us_info, _shader_uniform_debug(draw_list.state.pipeline_shader)));
			} else {
				ERR_FAIL_V_MSG(false, vformat("Uniforms supplied for set (%d, which was just freed) are not the same format as required by the pipeline shader. Pipeline shader requires the following bindings:\n%s", i, _shader_uniform_debug(draw_list.state.pipeline_shader)));
			}
		}
#endif
		if (!driver_honors_pipeline_barriers) {
			draw_graph.add_draw_list_uniform_set_prepare_for_use(draw_list.state.pipeline_shader_driver_id, draw_list.state.sets[i].uniform_set_driver_id, i);
		}
		if (!draw_list.state.sets[i].bound) {
			UniformSet *uniform_set = draw_list.state.sets[i].uniform_set_ptr;
			ERR_FAIL_NULL_V(uniform_set, false);
			draw_graph.add_draw_list_bind_uniform_set(draw_list.state.pipeline_shader_driver_id, draw_list.state.sets[i].uniform_set_driver_id, i);
			if (unlikely(!uniform_set->shared_textures_to_update.is_empty())) {
				_uniform_set_update_shared(uniform_set);
			}
			if (unlikely(!uniform_set->pending_clear_textures.is_empty())) {
				_uniform_set_update_clears(uniform_set);
			}
			if (unlikely(!uniform_set->draw_trackers.is_empty())) {
				draw_graph.add_draw_list_usages(uniform_set->draw_trackers, uniform_set->draw_trackers_usage);
			}
			draw_list.state.sets[i].bound = true;
		}
	}
	return true;
}

void RenderingDevice::draw_list_draw_mesh_tasks(DrawListID p_list, uint32_t p_group_count_x, uint32_t p_group_count_y, uint32_t p_group_count_z) {
	ERR_FAIL_COND_MSG(render_thread_id != Thread::get_caller_id(), "RenderingDevice draw list calls must run on the render thread.");
	ERR_FAIL_COND(!draw_list.active);
	ERR_FAIL_COND_MSG(!driver->has_feature(RDD::SUPPORTS_MESH_SHADERS), "Device does not support mesh shaders.");

	if (p_group_count_x == 0 || p_group_count_y == 0 || p_group_count_z == 0) {
		return;
	}
	ERR_FAIL_COND_MSG(p_group_count_x > limit_get(LIMIT_MAX_TASK_WORKGROUP_COUNT_X) || p_group_count_y > limit_get(LIMIT_MAX_TASK_WORKGROUP_COUNT_Y) || p_group_count_z > limit_get(LIMIT_MAX_TASK_WORKGROUP_COUNT_Z), "Mesh task workgroup count exceeds device limits.");
	if (!_draw_list_prepare_mesh_draw()) {
		return;
	}

	draw_graph.add_draw_list_draw_mesh_tasks(p_group_count_x, p_group_count_y, p_group_count_z);
	draw_list.state.draw_count++;
}

void RenderingDevice::draw_list_draw_mesh_tasks_indirect(DrawListID p_list, RID p_buffer, uint32_t p_offset, uint32_t p_draw_count, uint32_t p_stride) {
	ERR_FAIL_COND_MSG(render_thread_id != Thread::get_caller_id(), "RenderingDevice draw list calls must run on the render thread.");
	ERR_FAIL_COND(!draw_list.active);
	ERR_FAIL_COND_MSG(!driver->has_feature(RDD::SUPPORTS_MESH_SHADERS), "Device does not support mesh shaders.");

	if (p_draw_count == 0) {
		return;
	}

	Buffer *buffer = storage_buffer_owner.get_or_null(p_buffer);
	ERR_FAIL_NULL(buffer);
	ERR_FAIL_COND_MSG(!buffer->usage.has_flag(RDD::BUFFER_USAGE_INDIRECT_BIT), "Buffer provided was not created to do indirect dispatch.");
	ERR_FAIL_COND_MSG((p_offset & 3u) != 0, "Offset must be a multiple of 4 bytes.");

	const uint32_t min_stride = 12u;
	const uint32_t stride = p_stride ? p_stride : min_stride;
	ERR_FAIL_COND_MSG(stride < min_stride || (stride & 3u) != 0, "Stride must be at least 12 bytes and a multiple of 4 bytes.");
	const uint64_t required_bytes = uint64_t(p_offset) + uint64_t(p_draw_count - 1) * uint64_t(stride) + uint64_t(min_stride);
	ERR_FAIL_COND_MSG(required_bytes > buffer->size, "Indirect buffer is too small for offset, stride, and draw_count.");

	if (!_draw_list_prepare_mesh_draw()) {
		return;
	}

	draw_graph.add_draw_list_draw_mesh_tasks_indirect(buffer->driver_id, p_offset, p_draw_count, stride);
	draw_list.state.draw_count++;
	if (buffer->draw_tracker != nullptr) {
		draw_graph.add_draw_list_usage(buffer->draw_tracker, RDG::RESOURCE_USAGE_INDIRECT_BUFFER_READ);
	}
	_check_transfer_worker_buffer(buffer);
}

void RenderingDevice::draw_list_draw_mesh_tasks_indirect_count(DrawListID p_list, RID p_buffer, uint32_t p_offset, RID p_count_buffer, uint32_t p_count_offset, uint32_t p_max_draw_count, uint32_t p_stride) {
	ERR_FAIL_COND_MSG(render_thread_id != Thread::get_caller_id(), "RenderingDevice draw list calls must run on the render thread.");
	ERR_FAIL_COND(!draw_list.active);
	ERR_FAIL_COND_MSG(!driver->has_feature(RDD::SUPPORTS_MESH_SHADERS), "Device does not support mesh shaders.");
	ERR_FAIL_COND_MSG(!driver->has_feature(RDD::SUPPORTS_DRAW_INDIRECT_COUNT), "Device does not support indirect draw count.");

	if (p_max_draw_count == 0) {
		return;
	}

	Buffer *buffer = storage_buffer_owner.get_or_null(p_buffer);
	ERR_FAIL_NULL(buffer);
	ERR_FAIL_COND_MSG(!buffer->usage.has_flag(RDD::BUFFER_USAGE_INDIRECT_BIT), "Buffer provided was not created to do indirect dispatch.");
	ERR_FAIL_COND_MSG((p_offset & 3u) != 0, "Offset must be a multiple of 4 bytes.");

	Buffer *count_buffer = storage_buffer_owner.get_or_null(p_count_buffer);
	ERR_FAIL_NULL(count_buffer);
	ERR_FAIL_COND_MSG(!count_buffer->usage.has_flag(RDD::BUFFER_USAGE_INDIRECT_BIT), "Count buffer provided was not created to do indirect dispatch.");
	ERR_FAIL_COND_MSG((p_count_offset & 3u) != 0, "Count offset must be a multiple of 4 bytes.");
	ERR_FAIL_COND_MSG(uint64_t(p_count_offset) + 4 > count_buffer->size, "Count offset provided (+4) is past the end of count buffer.");

	const uint32_t min_stride = 12u;
	const uint32_t stride = p_stride ? p_stride : min_stride;
	ERR_FAIL_COND_MSG(stride < min_stride || (stride & 3u) != 0, "Stride must be at least 12 bytes and a multiple of 4 bytes.");
	const uint64_t required_bytes = uint64_t(p_offset) + uint64_t(p_max_draw_count - 1) * uint64_t(stride) + uint64_t(min_stride);
	ERR_FAIL_COND_MSG(required_bytes > buffer->size, "Indirect buffer is too small for offset, stride, and max_draw_count.");

	if (!_draw_list_prepare_mesh_draw()) {
		return;
	}

	draw_graph.add_draw_list_draw_mesh_tasks_indirect_count(buffer->driver_id, p_offset, count_buffer->driver_id, p_count_offset, p_max_draw_count, stride);
	draw_list.state.draw_count++;
	if (buffer->draw_tracker != nullptr) {
		draw_graph.add_draw_list_usage(buffer->draw_tracker, RDG::RESOURCE_USAGE_INDIRECT_BUFFER_READ);
	}
	if (count_buffer->draw_tracker != nullptr) {
		draw_graph.add_draw_list_usage(count_buffer->draw_tracker, RDG::RESOURCE_USAGE_INDIRECT_BUFFER_READ);
	}
	_check_transfer_worker_buffer(buffer);
	_check_transfer_worker_buffer(count_buffer);
}

void RenderingDevice::_bind_mesh_shader_methods() {
	ClassDB::bind_method(D_METHOD("draw_list_draw_mesh_tasks", "draw_list", "group_count_x", "group_count_y", "group_count_z"), &RenderingDevice::draw_list_draw_mesh_tasks, DEFVAL(1), DEFVAL(1));
	ClassDB::bind_method(D_METHOD("draw_list_draw_mesh_tasks_indirect", "draw_list", "buffer", "offset", "draw_count", "stride"), &RenderingDevice::draw_list_draw_mesh_tasks_indirect, DEFVAL(0), DEFVAL(1), DEFVAL(0));
	ClassDB::bind_method(D_METHOD("draw_list_draw_mesh_tasks_indirect_count", "draw_list", "buffer", "offset", "count_buffer", "count_offset", "max_draw_count", "stride"), &RenderingDevice::draw_list_draw_mesh_tasks_indirect_count, DEFVAL(0));
	BIND_ENUM_CONSTANT(LIMIT_MAX_TASK_WORKGROUP_COUNT_X);
	BIND_ENUM_CONSTANT(LIMIT_MAX_TASK_WORKGROUP_COUNT_Y);
	BIND_ENUM_CONSTANT(LIMIT_MAX_TASK_WORKGROUP_COUNT_Z);
	BIND_ENUM_CONSTANT(LIMIT_MAX_MESH_WORKGROUP_COUNT_X);
	BIND_ENUM_CONSTANT(LIMIT_MAX_MESH_WORKGROUP_COUNT_Y);
	BIND_ENUM_CONSTANT(LIMIT_MAX_MESH_WORKGROUP_COUNT_Z);
	BIND_ENUM_CONSTANT(LIMIT_MAX_MESH_OUTPUT_VERTICES);
	BIND_ENUM_CONSTANT(LIMIT_MAX_MESH_OUTPUT_PRIMITIVES);
	BIND_ENUM_CONSTANT(LIMIT_MAX_PREFERRED_TASK_WORKGROUP_INVOCATIONS);
	BIND_ENUM_CONSTANT(LIMIT_MAX_PREFERRED_MESH_WORKGROUP_INVOCATIONS);
}
