/**************************************************************************/
/*  rendering_device_driver_vulkan_ser.cpp                                */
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

void RenderingDeviceDriverVulkan::_probe_ser_capabilities(const RenderingContextDriverVulkan::Functions &p_functions) {
	ser_caps = {};
	ser_mode = RAY_TRACING_INVOCATION_REORDER_MODE_NONE;
#if VULKAN_RAYTRACING_ENABLED
	ser_caps.ext_extension_enabled = enabled_device_extension_names.has(VK_EXT_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME);
	ser_caps.nv_extension_enabled = enabled_device_extension_names.has(VK_NV_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME);
	if (!ser_caps.ext_extension_enabled && !ser_caps.nv_extension_enabled) {
		return;
	}

	if (p_functions.GetPhysicalDeviceFeatures2 != nullptr) {
		void *next_feat = nullptr;
		VkPhysicalDeviceRayTracingInvocationReorderFeaturesEXT ext_feat = {};
		VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV nv_feat = {};
		if (ser_caps.ext_extension_enabled) {
			ext_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT;
			ext_feat.pNext = next_feat;
			next_feat = &ext_feat;
		}
		if (ser_caps.nv_extension_enabled) {
			nv_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_NV;
			nv_feat.pNext = next_feat;
			next_feat = &nv_feat;
		}
		VkPhysicalDeviceFeatures2 feat2 = {};
		feat2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		feat2.pNext = next_feat;
		p_functions.GetPhysicalDeviceFeatures2(physical_device, &feat2);
		ser_caps.ext_feature_supported = ser_caps.ext_extension_enabled && (ext_feat.rayTracingInvocationReorder == VK_TRUE);
		ser_caps.nv_feature_supported = ser_caps.nv_extension_enabled && (nv_feat.rayTracingInvocationReorder == VK_TRUE);
	}

	if (p_functions.GetPhysicalDeviceProperties2 != nullptr) {
		void *next_prop = nullptr;
		VkPhysicalDeviceRayTracingInvocationReorderPropertiesEXT ext_prop = {};
		VkPhysicalDeviceRayTracingInvocationReorderPropertiesNV nv_prop = {};
		if (ser_caps.ext_extension_enabled) {
			ext_prop.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_PROPERTIES_EXT;
			ext_prop.pNext = next_prop;
			next_prop = &ext_prop;
		}
		if (ser_caps.nv_extension_enabled) {
			nv_prop.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_PROPERTIES_NV;
			nv_prop.pNext = next_prop;
			next_prop = &nv_prop;
		}
		VkPhysicalDeviceProperties2 prop2 = {};
		prop2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		prop2.pNext = next_prop;
		p_functions.GetPhysicalDeviceProperties2(physical_device, &prop2);
		ser_caps.ext_reorder_hint = ext_prop.rayTracingInvocationReorderReorderingHint;
		ser_caps.nv_reorder_hint = nv_prop.rayTracingInvocationReorderReorderingHint;
	}

	ser_mode = VulkanSerCapabilities::resolve_mode(ser_caps);
#endif
}

RDD::RayTracingInvocationReorderMode RenderingDeviceDriverVulkan::get_ray_tracing_invocation_reorder_mode() const {
#if VULKAN_RAYTRACING_ENABLED
	if (!acceleration_structure_capabilities.acceleration_structure_support || !raytracing_capabilities.raytracing_pipeline_support) {
		return RAY_TRACING_INVOCATION_REORDER_MODE_NONE;
	}
	return ser_mode;
#else
	return RAY_TRACING_INVOCATION_REORDER_MODE_NONE;
#endif
}

void RenderingDeviceDriverVulkan::command_bind_raytracing_pipeline(CommandBufferID p_cmd_buffer, RaytracingPipelineID p_pipeline) {
	const CommandBufferInfo *command_buffer = (const CommandBufferInfo *)p_cmd_buffer.id;
	vkCmdBindPipeline(command_buffer->vk_command_buffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, (VkPipeline)p_pipeline.id);
}

void RenderingDeviceDriverVulkan::command_bind_raytracing_uniform_set(CommandBufferID p_cmd_buffer, UniformSetID p_uniform_set, ShaderID p_shader, uint32_t p_set_index) {
	const CommandBufferInfo *command_buffer = (const CommandBufferInfo *)p_cmd_buffer.id;
	const ShaderInfo *shader_info = (const ShaderInfo *)p_shader.id;
	const UniformSetInfo *usi = (const UniformSetInfo *)p_uniform_set.id;
	vkCmdBindDescriptorSets(command_buffer->vk_command_buffer, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, shader_info->vk_pipeline_layout, p_set_index, 1, &usi->vk_descriptor_set, 0, nullptr);
}

void RenderingDeviceDriverVulkan::acceleration_structure_size_query_pool_free(QueryPoolID p_pool_id) {
	vkDestroyQueryPool(vk_device, (VkQueryPool)p_pool_id.id, VKC::get_allocation_callbacks(VK_OBJECT_TYPE_QUERY_POOL));
}

bool RenderingDeviceDriverVulkan::acceleration_structure_size_query_get_result(QueryPoolID p_pool_id, uint32_t p_index, uint64_t *r_size) {
	const VkResult err = vkGetQueryPoolResults(vk_device, (VkQueryPool)p_pool_id.id, p_index, 1, sizeof(uint64_t), r_size, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
	return err == VK_SUCCESS;
}
