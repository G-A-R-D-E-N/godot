/**************************************************************************/
/*  vulkan_mesh_shader_ext.h                                              */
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

#include "core/config/engine.h"
#include "core/os/os.h"

#include <drivers/vulkan/godot_vulkan.h>

struct VulkanMeshShaderCapabilities {
	bool extension_enabled = false;
	bool task_shader_supported = false;
	bool mesh_shader_supported = false;
	bool supported = false;

	uint32_t max_task_work_group_count[3] = { 0, 0, 0 };
	uint32_t max_mesh_work_group_count[3] = { 0, 0, 0 };
	uint32_t max_task_work_group_invocations = 0;
	uint32_t max_mesh_work_group_invocations = 0;
	uint32_t max_mesh_output_vertices = 0;
	uint32_t max_mesh_output_primitives = 0;
	uint32_t max_preferred_task_work_group_invocations = 0;
	uint32_t max_preferred_mesh_work_group_invocations = 0;
	uint32_t max_task_payload_size = 0;
};

struct VulkanMeshShaderFunctions {
	PFN_vkCmdDrawMeshTasksEXT CmdDrawMeshTasksEXT = nullptr;
	PFN_vkCmdDrawMeshTasksIndirectEXT CmdDrawMeshTasksIndirectEXT = nullptr;
	PFN_vkCmdDrawMeshTasksIndirectCountEXT CmdDrawMeshTasksIndirectCountEXT = nullptr;
};

struct VulkanMeshShaderDeviceChain {
	VkPhysicalDeviceMeshShaderFeaturesEXT features = {};

	void attach_device_create_pnext(const VulkanMeshShaderCapabilities &p_caps, void *&r_pnext) {
		if (!p_caps.supported) {
			return;
		}
		features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
		features.pNext = r_pnext;
		features.taskShader = p_caps.task_shader_supported ? VK_TRUE : VK_FALSE;
		features.meshShader = p_caps.mesh_shader_supported ? VK_TRUE : VK_FALSE;
		features.multiviewMeshShader = VK_FALSE;
		features.primitiveFragmentShadingRateMeshShader = VK_FALSE;
		features.meshShaderQueries = VK_FALSE;
		r_pnext = &features;
	}
};

inline bool vulkan_mesh_shader_enabled_by_config() {
	return !(Engine::get_singleton() != nullptr && Engine::get_singleton()->is_mesh_shaders_disabled());
}

inline void vulkan_mesh_shader_probe_capabilities(
		VkPhysicalDevice p_physical_device,
		PFN_vkGetPhysicalDeviceFeatures2 p_get_features2,
		PFN_vkGetPhysicalDeviceProperties2 p_get_properties2,
		bool p_extension_enabled,
		bool p_spirv_1_4_available,
		VulkanMeshShaderCapabilities &r_caps) {
	r_caps = {};
	r_caps.extension_enabled = p_extension_enabled;
	if (!p_extension_enabled || !p_spirv_1_4_available || !vulkan_mesh_shader_enabled_by_config()) {
		return;
	}
	if (p_get_features2 == nullptr || p_get_properties2 == nullptr) {
		return;
	}

	VkPhysicalDeviceMeshShaderFeaturesEXT mesh_features = {};
	mesh_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
	VkPhysicalDeviceFeatures2 features2 = {};
	features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
	features2.pNext = &mesh_features;
	p_get_features2(p_physical_device, &features2);

	r_caps.task_shader_supported = (mesh_features.taskShader == VK_TRUE);
	r_caps.mesh_shader_supported = (mesh_features.meshShader == VK_TRUE);
	r_caps.supported = r_caps.task_shader_supported && r_caps.mesh_shader_supported;
	if (!r_caps.supported) {
		return;
	}

	VkPhysicalDeviceMeshShaderPropertiesEXT mesh_props = {};
	mesh_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT;
	VkPhysicalDeviceProperties2 props2 = {};
	props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
	props2.pNext = &mesh_props;
	p_get_properties2(p_physical_device, &props2);

	for (int i = 0; i < 3; i++) {
		r_caps.max_task_work_group_count[i] = mesh_props.maxTaskWorkGroupCount[i];
		r_caps.max_mesh_work_group_count[i] = mesh_props.maxMeshWorkGroupCount[i];
	}
	r_caps.max_task_work_group_invocations = mesh_props.maxTaskWorkGroupInvocations;
	r_caps.max_mesh_work_group_invocations = mesh_props.maxMeshWorkGroupInvocations;
	r_caps.max_mesh_output_vertices = mesh_props.maxMeshOutputVertices;
	r_caps.max_mesh_output_primitives = mesh_props.maxMeshOutputPrimitives;
	r_caps.max_preferred_task_work_group_invocations = mesh_props.maxPreferredTaskWorkGroupInvocations;
	r_caps.max_preferred_mesh_work_group_invocations = mesh_props.maxPreferredMeshWorkGroupInvocations;
	r_caps.max_task_payload_size = mesh_props.maxTaskPayloadSize;
}

inline void vulkan_mesh_shader_load_functions(
		VkDevice p_device,
		PFN_vkGetDeviceProcAddr p_get_device_proc_addr,
		VulkanMeshShaderCapabilities &r_caps,
		VulkanMeshShaderFunctions &r_funcs) {
	r_funcs = {};
	if (!r_caps.supported || p_get_device_proc_addr == nullptr) {
		r_caps.supported = false;
		return;
	}
	r_funcs.CmdDrawMeshTasksEXT = (PFN_vkCmdDrawMeshTasksEXT)p_get_device_proc_addr(p_device, "vkCmdDrawMeshTasksEXT");
	r_funcs.CmdDrawMeshTasksIndirectEXT = (PFN_vkCmdDrawMeshTasksIndirectEXT)p_get_device_proc_addr(p_device, "vkCmdDrawMeshTasksIndirectEXT");
	r_funcs.CmdDrawMeshTasksIndirectCountEXT = (PFN_vkCmdDrawMeshTasksIndirectCountEXT)p_get_device_proc_addr(p_device, "vkCmdDrawMeshTasksIndirectCountEXT");
	if (r_funcs.CmdDrawMeshTasksEXT == nullptr) {
		r_caps.supported = false;
	}
}

uint32_t vulkan_mesh_shader_subgroup_stage_flags(VkShaderStageFlags p_supported_stages);
void vulkan_mesh_shader_log_probe(bool p_config_enabled, const VulkanMeshShaderCapabilities &p_caps);
bool vulkan_mesh_shader_validate_stages(const VulkanMeshShaderCapabilities &p_caps, const VkPipelineShaderStageCreateInfo *p_stages, uint32_t p_count, bool &r_has_mesh_stage);
bool vulkan_mesh_shader_limit_get(const VulkanMeshShaderCapabilities &p_caps, uint32_t p_limit, uint64_t &r_value);
void vulkan_mesh_shader_cmd_draw(const VulkanMeshShaderCapabilities &p_caps, const VulkanMeshShaderFunctions &p_funcs, VkCommandBuffer p_cmd, uint32_t p_x, uint32_t p_y, uint32_t p_z);
void vulkan_mesh_shader_cmd_draw_indirect(const VulkanMeshShaderCapabilities &p_caps, const VulkanMeshShaderFunctions &p_funcs, VkCommandBuffer p_cmd, VkBuffer p_buf, uint64_t p_off, uint32_t p_cnt, uint32_t p_stride);
struct VulkanMeshShaderIndirectCountArgs {
	VkBuffer buffer = VK_NULL_HANDLE;
	uint64_t offset = 0;
	VkBuffer count_buffer = VK_NULL_HANDLE;
	uint64_t count_offset = 0;
	uint32_t max_draw_count = 0;
	uint32_t stride = 0;
};

void vulkan_mesh_shader_cmd_draw_indirect_count(const VulkanMeshShaderCapabilities &p_caps, const VulkanMeshShaderFunctions &p_funcs, VkCommandBuffer p_cmd, const VulkanMeshShaderIndirectCountArgs &p_args);
