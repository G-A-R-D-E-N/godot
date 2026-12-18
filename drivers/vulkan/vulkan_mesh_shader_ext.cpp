/**************************************************************************/
/*  vulkan_mesh_shader_ext.cpp                                            */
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

#include "drivers/vulkan/rendering_device_driver_vulkan.h"

#include "core/string/print_string.h"

void RenderingDeviceDriverVulkan::_probe_mesh_shader_capabilities() {
	const RenderingContextDriverVulkan::Functions &functions = context_driver->functions_get();
	const bool spirv_1_4_available = (physical_device_properties.apiVersion >= VK_API_VERSION_1_2) || enabled_device_extension_names.has(VK_KHR_SPIRV_1_4_EXTENSION_NAME);
	const bool config_enabled = vulkan_mesh_shader_enabled_by_config();
	vulkan_mesh_shader_probe_capabilities(
			physical_device,
			functions.GetPhysicalDeviceFeatures2,
			functions.GetPhysicalDeviceProperties2,
			enabled_device_extension_names.has(VK_EXT_MESH_SHADER_EXTENSION_NAME),
			spirv_1_4_available,
			mesh_shader_capabilities);

	print_line(vformat(
			"VGEO_MESH_SHADER_TELEMETRY enabled=%d supported=%d max_task_wg=%d max_mesh_verts=%d max_mesh_prims=%d",
			config_enabled ? 1 : 0,
			mesh_shader_capabilities.supported ? 1 : 0,
			mesh_shader_capabilities.max_task_work_group_count[0],
			mesh_shader_capabilities.max_mesh_output_vertices,
			mesh_shader_capabilities.max_mesh_output_primitives));

	if (mesh_shader_capabilities.supported) {
		print_verbose("- Vulkan Mesh Shaders (VK_EXT_mesh_shader) supported:");
		print_verbose(vformat("  maxTaskWorkGroupCount: (%d, %d, %d)", mesh_shader_capabilities.max_task_work_group_count[0], mesh_shader_capabilities.max_task_work_group_count[1], mesh_shader_capabilities.max_task_work_group_count[2]));
		print_verbose(vformat("  maxMeshOutputVertices: %d, maxMeshOutputPrimitives: %d", mesh_shader_capabilities.max_mesh_output_vertices, mesh_shader_capabilities.max_mesh_output_primitives));
		print_verbose(vformat("  maxPreferredTaskWorkGroupInvocations: %d, maxPreferredMeshWorkGroupInvocations: %d", mesh_shader_capabilities.max_preferred_task_work_group_invocations, mesh_shader_capabilities.max_preferred_mesh_work_group_invocations));
	} else if (!config_enabled) {
		print_verbose("- Vulkan Mesh Shaders disabled by configuration (--disable-mesh-shaders or OPENCW_MESH_SHADER=0)");
	} else {
		print_verbose("- Vulkan Mesh Shaders not supported");
	}
}

bool RenderingDeviceDriverVulkan::_validate_mesh_shader_pipeline_stages(const void *p_shader_info, bool &r_has_mesh_stage) const {
	const ShaderInfo *shader_info = static_cast<const ShaderInfo *>(p_shader_info);
	bool has_task_stage = false;
	bool has_mesh_stage = false;
	bool has_legacy_geom_stage = false;
	for (uint32_t i = 0; i < shader_info->vk_stages_create_info.size(); i++) {
		const VkShaderStageFlagBits st = shader_info->vk_stages_create_info[i].stage;
		if (st == VK_SHADER_STAGE_TASK_BIT_EXT) {
			has_task_stage = true;
		} else if (st == VK_SHADER_STAGE_MESH_BIT_EXT) {
			has_mesh_stage = true;
		} else if (st == VK_SHADER_STAGE_VERTEX_BIT || st == VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT || st == VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT || st == VK_SHADER_STAGE_GEOMETRY_BIT) {
			has_legacy_geom_stage = true;
		}
	}
	r_has_mesh_stage = has_mesh_stage;
	if (!has_task_stage && !has_mesh_stage) {
		return true;
	}
	ERR_FAIL_COND_V_MSG(!mesh_shader_capabilities.supported, false, "VK_EXT_mesh_shader is not supported on this device.");
	ERR_FAIL_COND_V_MSG(!has_mesh_stage, false, "Vulkan task shader pipeline must include a mesh shader stage.");
	ERR_FAIL_COND_V_MSG(has_legacy_geom_stage, false, "Vulkan mesh shader pipeline cannot include vertex, tessellation, or geometry stages.");
	return true;
}

bool RenderingDeviceDriverVulkan::_limit_get_mesh_shader(Limit p_limit, uint64_t &r_value) const {
	switch (p_limit) {
		case LIMIT_MAX_TASK_WORKGROUP_COUNT_X:
			r_value = mesh_shader_capabilities.max_task_work_group_count[0];
			return true;
		case LIMIT_MAX_TASK_WORKGROUP_COUNT_Y:
			r_value = mesh_shader_capabilities.max_task_work_group_count[1];
			return true;
		case LIMIT_MAX_TASK_WORKGROUP_COUNT_Z:
			r_value = mesh_shader_capabilities.max_task_work_group_count[2];
			return true;
		case LIMIT_MAX_MESH_WORKGROUP_COUNT_X:
			r_value = mesh_shader_capabilities.max_mesh_work_group_count[0];
			return true;
		case LIMIT_MAX_MESH_WORKGROUP_COUNT_Y:
			r_value = mesh_shader_capabilities.max_mesh_work_group_count[1];
			return true;
		case LIMIT_MAX_MESH_WORKGROUP_COUNT_Z:
			r_value = mesh_shader_capabilities.max_mesh_work_group_count[2];
			return true;
		case LIMIT_MAX_MESH_OUTPUT_VERTICES:
			r_value = mesh_shader_capabilities.max_mesh_output_vertices;
			return true;
		case LIMIT_MAX_MESH_OUTPUT_PRIMITIVES:
			r_value = mesh_shader_capabilities.max_mesh_output_primitives;
			return true;
		case LIMIT_MAX_PREFERRED_TASK_WORKGROUP_INVOCATIONS:
			r_value = mesh_shader_capabilities.max_preferred_task_work_group_invocations;
			return true;
		case LIMIT_MAX_PREFERRED_MESH_WORKGROUP_INVOCATIONS:
			r_value = mesh_shader_capabilities.max_preferred_mesh_work_group_invocations;
			return true;
		default:
			return false;
	}
}

static void _log_mesh_shader_draw_telemetry(uint64_t p_draws) {
	if (p_draws == 1 || (p_draws % 1000) == 0) {
		print_line(vformat("VGEO_MESH_SHADER_TELEMETRY mesh_shader_draws=%d", p_draws));
	}
}

void RenderingDeviceDriverVulkan::command_render_draw_mesh_tasks(CommandBufferID p_cmd_buffer, uint32_t p_group_count_x, uint32_t p_group_count_y, uint32_t p_group_count_z) {
	ERR_FAIL_COND_MSG(!mesh_shader_capabilities.supported || device_functions.mesh_shader.CmdDrawMeshTasksEXT == nullptr, "VK_EXT_mesh_shader is not supported on this device.");
	const CommandBufferInfo *command_buffer = (const CommandBufferInfo *)p_cmd_buffer.id;
	device_functions.mesh_shader.CmdDrawMeshTasksEXT(command_buffer->vk_command_buffer, p_group_count_x, p_group_count_y, p_group_count_z);
	mesh_shader_capabilities.mesh_shader_draws++;
	_log_mesh_shader_draw_telemetry(mesh_shader_capabilities.mesh_shader_draws);
}

void RenderingDeviceDriverVulkan::command_render_draw_mesh_tasks_indirect(CommandBufferID p_cmd_buffer, BufferID p_indirect_buffer, uint64_t p_offset, uint32_t p_draw_count, uint32_t p_stride) {
	ERR_FAIL_COND_MSG(!mesh_shader_capabilities.supported || device_functions.mesh_shader.CmdDrawMeshTasksIndirectEXT == nullptr, "VK_EXT_mesh_shader indirect draw is not supported on this device.");
	const CommandBufferInfo *command_buffer = (const CommandBufferInfo *)p_cmd_buffer.id;
	const BufferInfo *buf_info = (const BufferInfo *)p_indirect_buffer.id;
	device_functions.mesh_shader.CmdDrawMeshTasksIndirectEXT(command_buffer->vk_command_buffer, buf_info->vk_buffer, p_offset, p_draw_count, p_stride);
	mesh_shader_capabilities.mesh_shader_draws++;
	_log_mesh_shader_draw_telemetry(mesh_shader_capabilities.mesh_shader_draws);
}

void RenderingDeviceDriverVulkan::command_render_draw_mesh_tasks_indirect_count(CommandBufferID p_cmd_buffer, BufferID p_indirect_buffer, uint64_t p_offset, BufferID p_count_buffer, uint64_t p_count_buffer_offset, uint32_t p_max_draw_count, uint32_t p_stride) {
	ERR_FAIL_COND_MSG(!mesh_shader_capabilities.supported || device_functions.mesh_shader.CmdDrawMeshTasksIndirectCountEXT == nullptr, "VK_EXT_mesh_shader indirect count draw is not supported on this device.");
	const CommandBufferInfo *command_buffer = (const CommandBufferInfo *)p_cmd_buffer.id;
	const BufferInfo *indirect_buf_info = (const BufferInfo *)p_indirect_buffer.id;
	const BufferInfo *count_buf_info = (const BufferInfo *)p_count_buffer.id;
	device_functions.mesh_shader.CmdDrawMeshTasksIndirectCountEXT(command_buffer->vk_command_buffer, indirect_buf_info->vk_buffer, p_offset, count_buf_info->vk_buffer, p_count_buffer_offset, p_max_draw_count, p_stride);
	mesh_shader_capabilities.mesh_shader_draws++;
	_log_mesh_shader_draw_telemetry(mesh_shader_capabilities.mesh_shader_draws);
}
