/**************************************************************************/
/*  vulkan_omm_types.h                                                    */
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

#include "core/templates/local_vector.h"
#include "servers/rendering/rendering_device_driver.h"

#include <drivers/vulkan/godot_vulkan.h>

struct VulkanOmmDeviceFeatures {
	VkPhysicalDeviceSynchronization2FeaturesKHR sync_2 = {};
	VkPhysicalDeviceOpacityMicromapFeaturesEXT omm = {};
};

bool vulkan_omm_setting_enabled();
void vulkan_omm_chain_device_features(bool p_supported, VulkanOmmDeviceFeatures &r_features, void *&r_next);

struct VulkanMicromapFunctions {
	PFN_vkCreateMicromapEXT CreateMicromapEXT = nullptr;
	PFN_vkDestroyMicromapEXT DestroyMicromapEXT = nullptr;
	PFN_vkGetMicromapBuildSizesEXT GetMicromapBuildSizesEXT = nullptr;
	PFN_vkCmdBuildMicromapsEXT CmdBuildMicromapsEXT = nullptr;
	PFN_vkCmdPipelineBarrier2 CmdPipelineBarrier2 = nullptr;
};

struct VulkanMicromapInfo {
	VkMicromapEXT vk_micromap = VK_NULL_HANDLE;
	RenderingDeviceDriver::BufferID buffer;
	RenderingDeviceDriver::BufferID scratch_buffer;
	uint64_t size = 0;
	uint64_t scratch_size = 0;
	TightLocalVector<VkMicromapUsageEXT> usage_counts;
	VkMicromapBuildInfoEXT build_info = {};
	bool built = false;
};

struct VulkanAccelOmmState {
	TightLocalVector<VkAccelerationStructureTrianglesOpacityMicromapEXT> omm_infos;
	TightLocalVector<TightLocalVector<VkMicromapUsageEXT>> omm_usages;
	LocalVector<VulkanMicromapInfo *> pending_micromaps;
};

struct VulkanAccelerationStructureInfo {
	VkAccelerationStructureKHR vk_acceleration_structure = VK_NULL_HANDLE;
	RenderingDeviceDriver::BufferID buffer;
	uint32_t scratch_alignment = 0;
	uint32_t scratch_size = 0;
	uint64_t size = 0;
	VkDeviceAddress device_address = 0;
	TightLocalVector<VkAccelerationStructureGeometryKHR> geometries;
	VulkanAccelOmmState omm;
	VkAccelerationStructureBuildGeometryInfoKHR build_info = {};
	TightLocalVector<VkAccelerationStructureBuildRangeInfoKHR> range_infos;
};
