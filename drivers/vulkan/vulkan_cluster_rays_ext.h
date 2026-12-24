/**************************************************************************/
/*  vulkan_cluster_rays_ext.h                                             */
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

#include "servers/rendering/rendering_device_cluster_rays.h"

#include <drivers/vulkan/godot_vulkan.h>

struct VulkanClusterRaysCapabilities {
	bool cluster_extension_enabled = false;
	bool partitioned_extension_enabled = false;
	bool clusters_supported = false;
	bool partitioned_supported = false;

	uint32_t max_vertices_per_cluster = 0;
	uint32_t max_triangles_per_cluster = 0;
	uint32_t max_cluster_geometry_index = 0;
	uint32_t cluster_scratch_alignment = 0;
	uint32_t cluster_alignment = 0;
	uint32_t cluster_bottom_level_alignment = 0;

	uint32_t max_partition_count = 0;
	uint32_t top_level_scratch_alignment = 0;
};

struct VulkanClusterRaysFunctions {
	PFN_vkGetClusterAccelerationStructureBuildSizesNV GetClusterAccelerationStructureBuildSizesNV = nullptr;
	PFN_vkCmdBuildClusterAccelerationStructureIndirectNV CmdBuildClusterAccelerationStructureIndirectNV = nullptr;
	PFN_vkGetPartitionedAccelerationStructuresBuildSizesNV GetPartitionedAccelerationStructuresBuildSizesNV = nullptr;
	PFN_vkCmdBuildPartitionedAccelerationStructuresNV CmdBuildPartitionedAccelerationStructuresNV = nullptr;
};

struct VulkanClusterRaysDeviceChain {
	VkPhysicalDeviceClusterAccelerationStructureFeaturesNV cluster_features = {};
	VkPhysicalDevicePartitionedAccelerationStructureFeaturesNV partitioned_features = {};

	void attach_device_create_pnext(const VulkanClusterRaysCapabilities &p_caps, void *&r_pnext) {
		if (p_caps.clusters_supported) {
			cluster_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CLUSTER_ACCELERATION_STRUCTURE_FEATURES_NV;
			cluster_features.pNext = r_pnext;
			cluster_features.clusterAccelerationStructure = VK_TRUE;
			r_pnext = &cluster_features;
		}
		if (p_caps.partitioned_supported) {
			partitioned_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PARTITIONED_ACCELERATION_STRUCTURE_FEATURES_NV;
			partitioned_features.pNext = r_pnext;
			partitioned_features.partitionedAccelerationStructure = VK_TRUE;
			r_pnext = &partitioned_features;
		}
	}
};

struct VulkanClusterRaysPipelineChain {
	VkRayTracingPipelineClusterAccelerationStructureCreateInfoNV cluster_info = {};

	void attach_pipeline_create_pnext(const VulkanClusterRaysCapabilities &p_caps, const void *&r_pnext) {
		if (!p_caps.clusters_supported) {
			return;
		}
		cluster_info.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CLUSTER_ACCELERATION_STRUCTURE_CREATE_INFO_NV;
		cluster_info.pNext = const_cast<void *>(r_pnext);
		cluster_info.allowClusterAccelerationStructure = VK_TRUE;
		r_pnext = &cluster_info;
	}
};

struct VulkanClusterRaysProbeArgs {
	VkPhysicalDevice physical_device = VK_NULL_HANDLE;
	PFN_vkGetPhysicalDeviceFeatures2 get_features2 = nullptr;
	PFN_vkGetPhysicalDeviceProperties2 get_properties2 = nullptr;
	bool cluster_extension_enabled = false;
	bool partitioned_extension_enabled = false;
	bool acceleration_structures_supported = false;
	uint32_t scratch_alignment = 0;
};

bool vulkan_cluster_rays_enabled_by_config();
void vulkan_cluster_rays_probe_capabilities(const VulkanClusterRaysProbeArgs &p_args, VulkanClusterRaysCapabilities &r_caps);
void vulkan_cluster_rays_load_functions(VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc_addr, VulkanClusterRaysCapabilities &r_caps, VulkanClusterRaysFunctions &r_funcs);
void vulkan_cluster_rays_log_probe(bool p_config_enabled, const VulkanClusterRaysCapabilities &p_caps);

ClusterRays::Limits vulkan_cluster_rays_get_limits(const VulkanClusterRaysCapabilities &p_caps);
ClusterRays::BuildSizes vulkan_cluster_rays_get_build_sizes(const VulkanClusterRaysCapabilities &p_caps, const VulkanClusterRaysFunctions &p_funcs, VkDevice p_device, const ClusterRays::BuildInput &p_input);
ClusterRays::BuildSizes vulkan_cluster_rays_get_top_level_sizes(const VulkanClusterRaysCapabilities &p_caps, const VulkanClusterRaysFunctions &p_funcs, VkDevice p_device, const ClusterRays::TopLevelInput &p_input);
void vulkan_cluster_rays_cmd_build(const VulkanClusterRaysCapabilities &p_caps, const VulkanClusterRaysFunctions &p_funcs, VkCommandBuffer p_cmd, const ClusterRays::BuildInput &p_input, const ClusterRays::BuildAddresses &p_addresses);
void vulkan_cluster_rays_cmd_build_top_level(const VulkanClusterRaysCapabilities &p_caps, const VulkanClusterRaysFunctions &p_funcs, VkCommandBuffer p_cmd, const ClusterRays::TopLevelInput &p_input, const ClusterRays::TopLevelAddresses &p_addresses);

bool vulkan_cluster_rays_write_record(const VulkanClusterRaysCapabilities &p_caps, uint8_t *r_record, const ClusterRays::ClusterRecord &p_record, const ClusterRays::BuildInput &p_input);
bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::BottomLevelRecord &p_record);
bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::InstanceRecord &p_record);
bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::InstanceBottomLevelRecord &p_record);
bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::PartitionOffsetRecord &p_record);
bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::TopLevelCommand &p_record);
