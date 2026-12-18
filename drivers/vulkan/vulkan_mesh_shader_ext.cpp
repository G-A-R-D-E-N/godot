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

#include "drivers/vulkan/vulkan_mesh_shader_ext.h"

#include "core/string/print_string.h"
#include "servers/rendering/rendering_device_commons.h"

uint32_t vulkan_mesh_shader_subgroup_stage_flags(VkShaderStageFlags p_supported_stages) {
	uint32_t flags = 0;
	if (p_supported_stages & VK_SHADER_STAGE_TASK_BIT_EXT) {
		flags += RenderingDeviceCommons::SHADER_STAGE_TASK_BIT;
	}
	if (p_supported_stages & VK_SHADER_STAGE_MESH_BIT_EXT) {
		flags += RenderingDeviceCommons::SHADER_STAGE_MESH_BIT;
	}
	return flags;
}

void vulkan_mesh_shader_log_probe(bool p_config_enabled, const VulkanMeshShaderCapabilities &p_caps) {
	print_verbose(vformat(
			"VGEO_MESH_SHADER_TELEMETRY enabled=%d supported=%d max_task_wg=%d max_mesh_verts=%d max_mesh_prims=%d",
			p_config_enabled ? 1 : 0,
			p_caps.supported ? 1 : 0,
			p_caps.max_task_work_group_count[0],
			p_caps.max_mesh_output_vertices,
			p_caps.max_mesh_output_primitives));

	if (p_caps.supported) {
		print_verbose("- Vulkan Mesh Shaders (VK_EXT_mesh_shader) supported:");
		print_verbose(vformat("  maxTaskWorkGroupCount: (%d, %d, %d)", p_caps.max_task_work_group_count[0], p_caps.max_task_work_group_count[1], p_caps.max_task_work_group_count[2]));
		print_verbose(vformat("  maxMeshOutputVertices: %d, maxMeshOutputPrimitives: %d", p_caps.max_mesh_output_vertices, p_caps.max_mesh_output_primitives));
		print_verbose(vformat("  maxPreferredTaskWorkGroupInvocations: %d, maxPreferredMeshWorkGroupInvocations: %d", p_caps.max_preferred_task_work_group_invocations, p_caps.max_preferred_mesh_work_group_invocations));
	} else if (!p_config_enabled) {
		print_verbose("- Vulkan Mesh Shaders disabled by configuration (--disable-mesh-shaders or OPENCW_MESH_SHADER=0)");
	} else {
		print_verbose("- Vulkan Mesh Shaders not supported");
	}
}

bool vulkan_mesh_shader_validate_stages(const VulkanMeshShaderCapabilities &p_caps, const VkPipelineShaderStageCreateInfo *p_stages, uint32_t p_count, bool &r_has_mesh_stage) {
	bool has_task_stage = false;
	bool has_mesh_stage = false;
	bool has_legacy_geom_stage = false;
	for (uint32_t i = 0; i < p_count; i++) {
		const VkShaderStageFlagBits st = p_stages[i].stage;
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
	ERR_FAIL_COND_V_MSG(!p_caps.supported, false, "VK_EXT_mesh_shader is not supported on this device.");
	ERR_FAIL_COND_V_MSG(!has_mesh_stage, false, "Vulkan task shader pipeline must include a mesh shader stage.");
	ERR_FAIL_COND_V_MSG(has_legacy_geom_stage, false, "Vulkan mesh shader pipeline cannot include vertex, tessellation, or geometry stages.");
	return true;
}

bool vulkan_mesh_shader_limit_get(const VulkanMeshShaderCapabilities &p_caps, uint32_t p_limit, uint64_t &r_value) {
	switch (p_limit) {
		case RenderingDeviceCommons::LIMIT_MAX_TASK_WORKGROUP_COUNT_X:
			r_value = p_caps.max_task_work_group_count[0];
			return true;
		case RenderingDeviceCommons::LIMIT_MAX_TASK_WORKGROUP_COUNT_Y:
			r_value = p_caps.max_task_work_group_count[1];
			return true;
		case RenderingDeviceCommons::LIMIT_MAX_TASK_WORKGROUP_COUNT_Z:
			r_value = p_caps.max_task_work_group_count[2];
			return true;
		case RenderingDeviceCommons::LIMIT_MAX_MESH_WORKGROUP_COUNT_X:
			r_value = p_caps.max_mesh_work_group_count[0];
			return true;
		case RenderingDeviceCommons::LIMIT_MAX_MESH_WORKGROUP_COUNT_Y:
			r_value = p_caps.max_mesh_work_group_count[1];
			return true;
		case RenderingDeviceCommons::LIMIT_MAX_MESH_WORKGROUP_COUNT_Z:
			r_value = p_caps.max_mesh_work_group_count[2];
			return true;
		case RenderingDeviceCommons::LIMIT_MAX_MESH_OUTPUT_VERTICES:
			r_value = p_caps.max_mesh_output_vertices;
			return true;
		case RenderingDeviceCommons::LIMIT_MAX_MESH_OUTPUT_PRIMITIVES:
			r_value = p_caps.max_mesh_output_primitives;
			return true;
		case RenderingDeviceCommons::LIMIT_MAX_PREFERRED_TASK_WORKGROUP_INVOCATIONS:
			r_value = p_caps.max_preferred_task_work_group_invocations;
			return true;
		case RenderingDeviceCommons::LIMIT_MAX_PREFERRED_MESH_WORKGROUP_INVOCATIONS:
			r_value = p_caps.max_preferred_mesh_work_group_invocations;
			return true;
		default:
			return false;
	}
}

void vulkan_mesh_shader_cmd_draw(const VulkanMeshShaderCapabilities &p_caps, const VulkanMeshShaderFunctions &p_funcs, VkCommandBuffer p_cmd, uint32_t p_x, uint32_t p_y, uint32_t p_z) {
	ERR_FAIL_COND_MSG(!p_caps.supported || p_funcs.CmdDrawMeshTasksEXT == nullptr, "VK_EXT_mesh_shader is not supported on this device.");
	p_funcs.CmdDrawMeshTasksEXT(p_cmd, p_x, p_y, p_z);
}

void vulkan_mesh_shader_cmd_draw_indirect(const VulkanMeshShaderCapabilities &p_caps, const VulkanMeshShaderFunctions &p_funcs, VkCommandBuffer p_cmd, VkBuffer p_buf, uint64_t p_off, uint32_t p_cnt, uint32_t p_stride) {
	ERR_FAIL_COND_MSG(!p_caps.supported || p_funcs.CmdDrawMeshTasksIndirectEXT == nullptr, "VK_EXT_mesh_shader indirect draw is not supported on this device.");
	p_funcs.CmdDrawMeshTasksIndirectEXT(p_cmd, p_buf, p_off, p_cnt, p_stride);
}

void vulkan_mesh_shader_cmd_draw_indirect_count(const VulkanMeshShaderCapabilities &p_caps, const VulkanMeshShaderFunctions &p_funcs, VkCommandBuffer p_cmd, VkBuffer p_buf, uint64_t p_off, VkBuffer p_cnt_buf, uint64_t p_cnt_off, uint32_t p_max, uint32_t p_stride) {
	ERR_FAIL_COND_MSG(!p_caps.supported || p_funcs.CmdDrawMeshTasksIndirectCountEXT == nullptr, "VK_EXT_mesh_shader indirect count draw is not supported on this device.");
	p_funcs.CmdDrawMeshTasksIndirectCountEXT(p_cmd, p_buf, p_off, p_cnt_buf, p_cnt_off, p_max, p_stride);
}
