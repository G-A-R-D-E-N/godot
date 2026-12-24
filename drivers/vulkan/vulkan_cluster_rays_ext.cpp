/**************************************************************************/
/*  vulkan_cluster_rays_ext.cpp                                           */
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

#include "drivers/vulkan/vulkan_cluster_rays_ext.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "drivers/vulkan/vulkan_ser_types.h"

static constexpr const char *CLUSTER_RAYS_SETTING = "rendering/rendering_device/vulkan/cluster_rays";
static constexpr const char *CLUSTER_RAYS_ENVIRONMENT = "OPENCW_CLUSTER_RAYS";
static constexpr uint32_t CLUSTER_RECORD_COUNT_LIMIT = 511;
static constexpr uint32_t CLUSTER_RECORD_TRUNCATE_BITS_LIMIT = 63;
static constexpr uint32_t CLUSTER_RECORD_GEOMETRY_INDEX_LIMIT = (1 << 24) - 1;
static constexpr uint32_t TOP_LEVEL_ALIGNMENT = 256;

static_assert(sizeof(VkClusterAccelerationStructureBuildTriangleClusterInfoNV) == 64);
static_assert(sizeof(VkClusterAccelerationStructureBuildClustersBottomLevelInfoNV) == 16);
static_assert(sizeof(VkPartitionedAccelerationStructureWriteInstanceDataNV) == 104);
static_assert(sizeof(VkPartitionedAccelerationStructureUpdateInstanceDataNV) == 16);
static_assert(sizeof(VkPartitionedAccelerationStructureWritePartitionTranslationDataNV) == 16);
static_assert(sizeof(VkBuildPartitionedAccelerationStructureIndirectCommandNV) == 24);

static_assert(uint32_t(ClusterRays::CLUSTER_INDEX_FORMAT_8_BIT) == uint32_t(VK_CLUSTER_ACCELERATION_STRUCTURE_INDEX_FORMAT_8BIT_NV));
static_assert(uint32_t(ClusterRays::CLUSTER_INDEX_FORMAT_16_BIT) == uint32_t(VK_CLUSTER_ACCELERATION_STRUCTURE_INDEX_FORMAT_16BIT_NV));
static_assert(uint32_t(ClusterRays::CLUSTER_INDEX_FORMAT_32_BIT) == uint32_t(VK_CLUSTER_ACCELERATION_STRUCTURE_INDEX_FORMAT_32BIT_NV));
static_assert(uint32_t(ClusterRays::BUILD_MODE_IMPLICIT_DESTINATIONS) == uint32_t(VK_CLUSTER_ACCELERATION_STRUCTURE_OP_MODE_IMPLICIT_DESTINATIONS_NV));
static_assert(uint32_t(ClusterRays::BUILD_MODE_EXPLICIT_DESTINATIONS) == uint32_t(VK_CLUSTER_ACCELERATION_STRUCTURE_OP_MODE_EXPLICIT_DESTINATIONS_NV));
static_assert(uint32_t(ClusterRays::BUILD_MODE_COMPUTE_SIZES) == uint32_t(VK_CLUSTER_ACCELERATION_STRUCTURE_OP_MODE_COMPUTE_SIZES_NV));
static_assert(uint32_t(ClusterRays::TOP_LEVEL_OP_WRITE_INSTANCE) == uint32_t(VK_PARTITIONED_ACCELERATION_STRUCTURE_OP_TYPE_WRITE_INSTANCE_NV));
static_assert(uint32_t(ClusterRays::TOP_LEVEL_OP_SET_BOTTOM_LEVEL) == uint32_t(VK_PARTITIONED_ACCELERATION_STRUCTURE_OP_TYPE_UPDATE_INSTANCE_NV));
static_assert(uint32_t(ClusterRays::TOP_LEVEL_OP_SET_PARTITION_OFFSET) == uint32_t(VK_PARTITIONED_ACCELERATION_STRUCTURE_OP_TYPE_WRITE_PARTITION_TRANSLATION_NV));
static_assert(ClusterRays::GLOBAL_PARTITION == VK_PARTITIONED_ACCELERATION_STRUCTURE_PARTITION_INDEX_GLOBAL_NV);
static_assert(uint32_t(RenderingDeviceCommons::ACCELERATION_STRUCTURE_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT) == uint32_t(VK_PARTITIONED_ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_FACING_CULL_DISABLE_BIT_NV));
static_assert(uint32_t(RenderingDeviceCommons::ACCELERATION_STRUCTURE_INSTANCE_TRIANGLE_FLIP_FACING_BIT) == uint32_t(VK_PARTITIONED_ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_FLIP_FACING_BIT_NV));
static_assert(uint32_t(RenderingDeviceCommons::ACCELERATION_STRUCTURE_INSTANCE_FORCE_OPAQUE_BIT) == uint32_t(VK_PARTITIONED_ACCELERATION_STRUCTURE_INSTANCE_FLAG_FORCE_OPAQUE_BIT_NV));
static_assert(uint32_t(RenderingDeviceCommons::ACCELERATION_STRUCTURE_INSTANCE_FORCE_NO_OPAQUE_BIT) == uint32_t(VK_PARTITIONED_ACCELERATION_STRUCTURE_INSTANCE_FLAG_FORCE_NO_OPAQUE_BIT_NV));

struct VulkanClusterBuildInput {
	VkClusterAccelerationStructureTriangleClusterInputNV clusters = {};
	VkClusterAccelerationStructureClustersBottomLevelInputNV bottom_levels = {};
	VkClusterAccelerationStructureInputInfoNV info = {};
};

struct VulkanTopLevelInput {
	VkPartitionedAccelerationStructureFlagsNV flags = {};
	VkPartitionedAccelerationStructureInstancesInputNV info = {};
};

static uint64_t _align_address(uint64_t p_address, uint64_t p_alignment) {
	return p_alignment > 1 ? (p_address + (p_alignment - 1)) & ~(p_alignment - 1) : p_address;
}

static bool _is_aligned(uint64_t p_address, uint64_t p_alignment) {
	return _align_address(p_address, p_alignment) == p_address;
}

static uint32_t _total_or_product(uint32_t p_total, uint32_t p_count, uint32_t p_each) {
	return p_total != 0 ? p_total : uint32_t(MIN(uint64_t(p_count) * uint64_t(p_each), uint64_t(UINT32_MAX)));
}

static VkBuildAccelerationStructureFlagsKHR _build_flags(BitField<RenderingDeviceCommons::AccelerationStructureFlagBits> p_flags) {
	p_flags.clear_flag(RenderingDeviceCommons::ACCELERATION_STRUCTURE_RAY_QUERY_ONLY_BIT);
	return VkBuildAccelerationStructureFlagsKHR(uint32_t(p_flags));
}

static VkFormat _position_format(RenderingDeviceCommons::DataFormat p_format) {
	switch (p_format) {
		case RenderingDeviceCommons::DATA_FORMAT_R32G32B32_SFLOAT:
			return VK_FORMAT_R32G32B32_SFLOAT;
		case RenderingDeviceCommons::DATA_FORMAT_R16G16B16A16_SFLOAT:
			return VK_FORMAT_R16G16B16A16_SFLOAT;
		case RenderingDeviceCommons::DATA_FORMAT_R16G16B16A16_SNORM:
			return VK_FORMAT_R16G16B16A16_SNORM;
		default:
			return VK_FORMAT_UNDEFINED;
	}
}

static bool _fill_build_input(const VulkanClusterRaysCapabilities &p_caps, const ClusterRays::BuildInput &p_input, VulkanClusterBuildInput &r_input) {
	ERR_FAIL_COND_V_MSG(p_input.max_count == 0, false, "A cluster build needs at least one record.");

	r_input.info.sType = VK_STRUCTURE_TYPE_CLUSTER_ACCELERATION_STRUCTURE_INPUT_INFO_NV;
	r_input.info.maxAccelerationStructureCount = p_input.max_count;
	r_input.info.flags = _build_flags(p_input.flags);
	r_input.info.opMode = VkClusterAccelerationStructureOpModeNV(p_input.mode);

	if (p_input.op == ClusterRays::BUILD_OP_BOTTOM_LEVELS) {
		ERR_FAIL_COND_V_MSG(p_input.max_clusters_per_bottom_level == 0, false, "A bottom level build needs the largest number of clusters in one bottom level.");
		r_input.bottom_levels.sType = VK_STRUCTURE_TYPE_CLUSTER_ACCELERATION_STRUCTURE_CLUSTERS_BOTTOM_LEVEL_INPUT_NV;
		r_input.bottom_levels.maxTotalClusterCount = _total_or_product(p_input.max_total_clusters, p_input.max_count, p_input.max_clusters_per_bottom_level);
		r_input.bottom_levels.maxClusterCountPerAccelerationStructure = p_input.max_clusters_per_bottom_level;
		r_input.info.opType = VK_CLUSTER_ACCELERATION_STRUCTURE_OP_TYPE_BUILD_CLUSTERS_BOTTOM_LEVEL_NV;
		r_input.info.opInput.pClustersBottomLevel = &r_input.bottom_levels;
		return true;
	}

	const VkFormat vertex_format = _position_format(p_input.vertex_format);
	ERR_FAIL_COND_V_MSG(vertex_format == VK_FORMAT_UNDEFINED, false, "The vertex format is not usable for clusters of an acceleration structure.");
	ERR_FAIL_COND_V_MSG(p_input.max_triangles_per_cluster == 0 || p_input.max_triangles_per_cluster > p_caps.max_triangles_per_cluster, false, vformat("%d triangles per cluster do not fit the limit of the device (%d).", p_input.max_triangles_per_cluster, p_caps.max_triangles_per_cluster));
	ERR_FAIL_COND_V_MSG(p_input.max_vertices_per_cluster == 0 || p_input.max_vertices_per_cluster > p_caps.max_vertices_per_cluster, false, vformat("%d vertices per cluster do not fit the limit of the device (%d).", p_input.max_vertices_per_cluster, p_caps.max_vertices_per_cluster));
	ERR_FAIL_COND_V_MSG(p_input.max_geometry_index > p_caps.max_cluster_geometry_index, false, vformat("Geometry index %d does not fit the limit of the device (%d).", p_input.max_geometry_index, p_caps.max_cluster_geometry_index));

	r_input.clusters.sType = VK_STRUCTURE_TYPE_CLUSTER_ACCELERATION_STRUCTURE_TRIANGLE_CLUSTER_INPUT_NV;
	r_input.clusters.vertexFormat = vertex_format;
	r_input.clusters.maxGeometryIndexValue = p_input.max_geometry_index;
	r_input.clusters.maxClusterUniqueGeometryCount = 1;
	r_input.clusters.maxClusterTriangleCount = p_input.max_triangles_per_cluster;
	r_input.clusters.maxClusterVertexCount = p_input.max_vertices_per_cluster;
	r_input.clusters.maxTotalTriangleCount = _total_or_product(p_input.max_total_triangles, p_input.max_count, p_input.max_triangles_per_cluster);
	r_input.clusters.maxTotalVertexCount = _total_or_product(p_input.max_total_vertices, p_input.max_count, p_input.max_vertices_per_cluster);
	r_input.clusters.minPositionTruncateBitCount = p_input.min_position_truncate_bits;
	r_input.info.opType = VK_CLUSTER_ACCELERATION_STRUCTURE_OP_TYPE_BUILD_TRIANGLE_CLUSTER_NV;
	r_input.info.opInput.pTriangleClusters = &r_input.clusters;
	return true;
}

static bool _fill_top_level_input(const VulkanClusterRaysCapabilities &p_caps, const ClusterRays::TopLevelInput &p_input, VulkanTopLevelInput &r_input) {
	ERR_FAIL_COND_V_MSG(p_input.max_instances == 0, false, "A partitioned top level needs room for at least one instance.");
	ERR_FAIL_COND_V_MSG(p_input.partition_count > p_caps.max_partition_count, false, vformat("%d partitions do not fit the limit of the device (%d).", p_input.partition_count, p_caps.max_partition_count));

	r_input.info.sType = VK_STRUCTURE_TYPE_PARTITIONED_ACCELERATION_STRUCTURE_INSTANCES_INPUT_NV;
	r_input.info.flags = _build_flags(p_input.flags);
	r_input.info.instanceCount = p_input.max_instances;
	r_input.info.maxInstancePerPartitionCount = p_input.max_instances_per_partition;
	r_input.info.partitionCount = p_input.partition_count;
	r_input.info.maxInstanceInGlobalPartitionCount = p_input.max_instances_in_global_partition;
	if (p_input.partition_offsets) {
		r_input.flags.sType = VK_STRUCTURE_TYPE_PARTITIONED_ACCELERATION_STRUCTURE_FLAGS_NV;
		r_input.flags.enablePartitionTranslation = VK_TRUE;
		r_input.info.pNext = &r_input.flags;
	}
	return true;
}

static ClusterRays::BuildSizes _to_build_sizes(const VkAccelerationStructureBuildSizesInfoKHR &p_info, uint32_t p_scratch_alignment) {
	ClusterRays::BuildSizes sizes;
	sizes.structure = p_info.accelerationStructureSize;
	sizes.scratch = MAX(p_info.buildScratchSize, p_info.updateScratchSize) + p_scratch_alignment;
	return sizes;
}

static void _barrier_before_build(VkCommandBuffer p_cmd) {
	VkMemoryBarrier barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	const VkPipelineStageFlags dst_stages = VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
	vkCmdPipelineBarrier(p_cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, dst_stages, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}

static void _barrier_after_build(VkCommandBuffer p_cmd) {
	VkMemoryBarrier barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	vkCmdPipelineBarrier(p_cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}

bool vulkan_cluster_rays_enabled_by_config() {
#if VULKAN_RAYTRACING_ENABLED
	if (Engine::get_singleton() != nullptr && Engine::get_singleton()->is_cluster_rays_requested()) {
		return true;
	}
	if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment(CLUSTER_RAYS_ENVIRONMENT)) {
		const String value = OS::get_singleton()->get_environment(CLUSTER_RAYS_ENVIRONMENT).strip_edges().to_lower();
		if (value == "1" || value == "true" || value == "yes" || value == "on") {
			return true;
		}
		if (value == "0" || value == "false" || value == "no" || value == "off") {
			return false;
		}
	}
	const ProjectSettings *ps = ProjectSettings::get_singleton();
	return ps != nullptr && ps->has_setting(CLUSTER_RAYS_SETTING) && bool(ps->get_setting_with_override(CLUSTER_RAYS_SETTING));
#else
	return false;
#endif
}

void vulkan_cluster_rays_probe_capabilities(const VulkanClusterRaysProbeArgs &p_args, VulkanClusterRaysCapabilities &r_caps) {
	r_caps = {};
	r_caps.cluster_extension_enabled = p_args.cluster_extension_enabled;
	r_caps.partitioned_extension_enabled = p_args.partitioned_extension_enabled;
	if (!p_args.cluster_extension_enabled && !p_args.partitioned_extension_enabled) {
		return;
	}
	if (!p_args.acceleration_structures_supported || p_args.get_features2 == nullptr || p_args.get_properties2 == nullptr) {
		return;
	}

	VkPhysicalDeviceClusterAccelerationStructureFeaturesNV cluster_features = {};
	cluster_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CLUSTER_ACCELERATION_STRUCTURE_FEATURES_NV;
	VkPhysicalDevicePartitionedAccelerationStructureFeaturesNV partitioned_features = {};
	partitioned_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PARTITIONED_ACCELERATION_STRUCTURE_FEATURES_NV;
	VkPhysicalDeviceClusterAccelerationStructurePropertiesNV cluster_props = {};
	cluster_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CLUSTER_ACCELERATION_STRUCTURE_PROPERTIES_NV;
	VkPhysicalDevicePartitionedAccelerationStructurePropertiesNV partitioned_props = {};
	partitioned_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PARTITIONED_ACCELERATION_STRUCTURE_PROPERTIES_NV;

	VkPhysicalDeviceFeatures2 features2 = {};
	features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
	VkPhysicalDeviceProperties2 props2 = {};
	props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
	if (p_args.cluster_extension_enabled) {
		cluster_features.pNext = features2.pNext;
		features2.pNext = &cluster_features;
		cluster_props.pNext = props2.pNext;
		props2.pNext = &cluster_props;
	}
	if (p_args.partitioned_extension_enabled) {
		partitioned_features.pNext = features2.pNext;
		features2.pNext = &partitioned_features;
		partitioned_props.pNext = props2.pNext;
		props2.pNext = &partitioned_props;
	}
	p_args.get_features2(p_args.physical_device, &features2);
	p_args.get_properties2(p_args.physical_device, &props2);

	r_caps.clusters_supported = cluster_features.clusterAccelerationStructure == VK_TRUE;
	if (r_caps.clusters_supported) {
		r_caps.max_vertices_per_cluster = MIN(cluster_props.maxVerticesPerCluster, CLUSTER_RECORD_COUNT_LIMIT);
		r_caps.max_triangles_per_cluster = MIN(cluster_props.maxTrianglesPerCluster, CLUSTER_RECORD_COUNT_LIMIT);
		r_caps.max_cluster_geometry_index = cluster_props.maxClusterGeometryIndex;
		r_caps.cluster_scratch_alignment = cluster_props.clusterScratchByteAlignment;
		r_caps.cluster_alignment = cluster_props.clusterByteAlignment;
		r_caps.cluster_bottom_level_alignment = cluster_props.clusterBottomLevelByteAlignment;
	}

	r_caps.partitioned_supported = partitioned_features.partitionedAccelerationStructure == VK_TRUE;
	if (r_caps.partitioned_supported) {
		r_caps.max_partition_count = partitioned_props.maxPartitionCount;
		r_caps.top_level_scratch_alignment = p_args.scratch_alignment;
	}
}

void vulkan_cluster_rays_load_functions(VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc_addr, VulkanClusterRaysCapabilities &r_caps, VulkanClusterRaysFunctions &r_funcs) {
	r_funcs = {};
	if (p_get_device_proc_addr == nullptr) {
		r_caps.clusters_supported = false;
		r_caps.partitioned_supported = false;
		return;
	}
	if (r_caps.clusters_supported) {
		r_funcs.GetClusterAccelerationStructureBuildSizesNV = (PFN_vkGetClusterAccelerationStructureBuildSizesNV)p_get_device_proc_addr(p_device, "vkGetClusterAccelerationStructureBuildSizesNV");
		r_funcs.CmdBuildClusterAccelerationStructureIndirectNV = (PFN_vkCmdBuildClusterAccelerationStructureIndirectNV)p_get_device_proc_addr(p_device, "vkCmdBuildClusterAccelerationStructureIndirectNV");
		r_caps.clusters_supported = r_funcs.GetClusterAccelerationStructureBuildSizesNV != nullptr && r_funcs.CmdBuildClusterAccelerationStructureIndirectNV != nullptr;
	}
	if (r_caps.partitioned_supported) {
		r_funcs.GetPartitionedAccelerationStructuresBuildSizesNV = (PFN_vkGetPartitionedAccelerationStructuresBuildSizesNV)p_get_device_proc_addr(p_device, "vkGetPartitionedAccelerationStructuresBuildSizesNV");
		r_funcs.CmdBuildPartitionedAccelerationStructuresNV = (PFN_vkCmdBuildPartitionedAccelerationStructuresNV)p_get_device_proc_addr(p_device, "vkCmdBuildPartitionedAccelerationStructuresNV");
		r_caps.partitioned_supported = r_funcs.GetPartitionedAccelerationStructuresBuildSizesNV != nullptr && r_funcs.CmdBuildPartitionedAccelerationStructuresNV != nullptr;
	}
}

void vulkan_cluster_rays_log_probe(bool p_config_enabled, const VulkanClusterRaysCapabilities &p_caps) {
	if (!p_config_enabled) {
		print_verbose("- Vulkan cluster rays disabled by configuration (rendering/rendering_device/vulkan/cluster_rays, --cluster-rays or OPENCW_CLUSTER_RAYS=1)");
		return;
	}
	print_line(vformat(
			"VGEO_CLUSTER_RAYS_TELEMETRY clusters_ext=%d clusters=%d max_verts=%d max_tris=%d max_geometry_index=%d cluster_align=%d bottom_level_align=%d scratch_align=%d partitioned_ext=%d partitioned=%d max_partitions=%d",
			p_caps.cluster_extension_enabled ? 1 : 0,
			p_caps.clusters_supported ? 1 : 0,
			p_caps.max_vertices_per_cluster,
			p_caps.max_triangles_per_cluster,
			p_caps.max_cluster_geometry_index,
			p_caps.cluster_alignment,
			p_caps.cluster_bottom_level_alignment,
			p_caps.cluster_scratch_alignment,
			p_caps.partitioned_extension_enabled ? 1 : 0,
			p_caps.partitioned_supported ? 1 : 0,
			p_caps.max_partition_count));
}

ClusterRays::Limits vulkan_cluster_rays_get_limits(const VulkanClusterRaysCapabilities &p_caps) {
	ClusterRays::Limits limits;
	if (p_caps.clusters_supported) {
		limits.max_vertices_per_cluster = p_caps.max_vertices_per_cluster;
		limits.max_triangles_per_cluster = p_caps.max_triangles_per_cluster;
		limits.max_geometry_index = p_caps.max_cluster_geometry_index;
		limits.cluster_alignment = p_caps.cluster_alignment;
		limits.bottom_level_alignment = p_caps.cluster_bottom_level_alignment;
		limits.cluster_record_size = sizeof(VkClusterAccelerationStructureBuildTriangleClusterInfoNV);
		limits.bottom_level_record_size = sizeof(VkClusterAccelerationStructureBuildClustersBottomLevelInfoNV);
	}
	if (p_caps.partitioned_supported) {
		limits.max_partition_count = p_caps.max_partition_count;
		limits.top_level_alignment = TOP_LEVEL_ALIGNMENT;
		limits.instance_record_size = sizeof(VkPartitionedAccelerationStructureWriteInstanceDataNV);
		limits.instance_bottom_level_record_size = sizeof(VkPartitionedAccelerationStructureUpdateInstanceDataNV);
		limits.partition_offset_record_size = sizeof(VkPartitionedAccelerationStructureWritePartitionTranslationDataNV);
		limits.top_level_command_size = sizeof(VkBuildPartitionedAccelerationStructureIndirectCommandNV);
	}
	return limits;
}

ClusterRays::BuildSizes vulkan_cluster_rays_get_build_sizes(const VulkanClusterRaysCapabilities &p_caps, const VulkanClusterRaysFunctions &p_funcs, VkDevice p_device, const ClusterRays::BuildInput &p_input) {
	ERR_FAIL_COND_V_MSG(!p_caps.clusters_supported, ClusterRays::BuildSizes(), "VK_NV_cluster_acceleration_structure is not supported on this device.");
	VulkanClusterBuildInput input;
	if (!_fill_build_input(p_caps, p_input, input)) {
		return ClusterRays::BuildSizes();
	}
	VkAccelerationStructureBuildSizesInfoKHR size_info = {};
	size_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
	p_funcs.GetClusterAccelerationStructureBuildSizesNV(p_device, &input.info, &size_info);
	return _to_build_sizes(size_info, p_caps.cluster_scratch_alignment);
}

ClusterRays::BuildSizes vulkan_cluster_rays_get_top_level_sizes(const VulkanClusterRaysCapabilities &p_caps, const VulkanClusterRaysFunctions &p_funcs, VkDevice p_device, const ClusterRays::TopLevelInput &p_input) {
	ERR_FAIL_COND_V_MSG(!p_caps.partitioned_supported, ClusterRays::BuildSizes(), "VK_NV_partitioned_acceleration_structure is not supported on this device.");
	VulkanTopLevelInput input;
	if (!_fill_top_level_input(p_caps, p_input, input)) {
		return ClusterRays::BuildSizes();
	}
	VkAccelerationStructureBuildSizesInfoKHR size_info = {};
	size_info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
	p_funcs.GetPartitionedAccelerationStructuresBuildSizesNV(p_device, &input.info, &size_info);
	return _to_build_sizes(size_info, p_caps.top_level_scratch_alignment);
}

void vulkan_cluster_rays_cmd_build(const VulkanClusterRaysCapabilities &p_caps, const VulkanClusterRaysFunctions &p_funcs, VkCommandBuffer p_cmd, const ClusterRays::BuildInput &p_input, const ClusterRays::BuildAddresses &p_addresses) {
	ERR_FAIL_COND_MSG(!p_caps.clusters_supported, "VK_NV_cluster_acceleration_structure is not supported on this device.");
	ERR_FAIL_COND_MSG(p_addresses.records == 0 || p_addresses.count == 0 || p_addresses.scratch == 0, "A cluster build needs the addresses of its records, of their count and of the scratch memory.");

	const bool bottom_levels = p_input.op == ClusterRays::BUILD_OP_BOTTOM_LEVELS;
	switch (p_input.mode) {
		case ClusterRays::BUILD_MODE_IMPLICIT_DESTINATIONS: {
			ERR_FAIL_COND_MSG(p_addresses.destination == 0 || p_addresses.structure_addresses == 0, "A cluster build with implicit destinations needs the destination and room for the resulting addresses.");
			ERR_FAIL_COND_MSG(!_is_aligned(p_addresses.destination, bottom_levels ? p_caps.cluster_bottom_level_alignment : p_caps.cluster_alignment), "The destination of the cluster build is not aligned.");
		} break;
		case ClusterRays::BUILD_MODE_EXPLICIT_DESTINATIONS: {
			ERR_FAIL_COND_MSG(p_addresses.structure_addresses == 0, "A cluster build with explicit destinations needs the list of destination addresses.");
		} break;
		case ClusterRays::BUILD_MODE_COMPUTE_SIZES: {
			ERR_FAIL_COND_MSG(p_addresses.structure_sizes == 0, "A cluster build that only computes sizes needs room for the sizes.");
		} break;
	}

	VulkanClusterBuildInput input;
	if (!_fill_build_input(p_caps, p_input, input)) {
		return;
	}

	const uint32_t record_size = bottom_levels ? uint32_t(sizeof(VkClusterAccelerationStructureBuildClustersBottomLevelInfoNV)) : uint32_t(sizeof(VkClusterAccelerationStructureBuildTriangleClusterInfoNV));
	const uint32_t record_stride = p_addresses.records_stride != 0 ? p_addresses.records_stride : record_size;
	ERR_FAIL_COND_MSG(record_stride < record_size, "The stride of the cluster build records is too small.");

	VkClusterAccelerationStructureCommandsInfoNV commands_info = {};
	commands_info.sType = VK_STRUCTURE_TYPE_CLUSTER_ACCELERATION_STRUCTURE_COMMANDS_INFO_NV;
	commands_info.input = input.info;
	commands_info.scratchData = _align_address(p_addresses.scratch, p_caps.cluster_scratch_alignment);
	if (p_input.mode == ClusterRays::BUILD_MODE_IMPLICIT_DESTINATIONS) {
		commands_info.dstImplicitData = p_addresses.destination;
	}
	if (p_input.mode != ClusterRays::BUILD_MODE_COMPUTE_SIZES) {
		commands_info.dstAddressesArray.deviceAddress = p_addresses.structure_addresses;
		commands_info.dstAddressesArray.stride = sizeof(VkDeviceAddress);
		commands_info.dstAddressesArray.size = VkDeviceSize(p_input.max_count) * sizeof(VkDeviceAddress);
	}
	if (p_addresses.structure_sizes != 0) {
		commands_info.dstSizesArray.deviceAddress = p_addresses.structure_sizes;
		commands_info.dstSizesArray.stride = sizeof(uint32_t);
		commands_info.dstSizesArray.size = VkDeviceSize(p_input.max_count) * sizeof(uint32_t);
	}
	commands_info.srcInfosArray.deviceAddress = p_addresses.records;
	commands_info.srcInfosArray.stride = record_stride;
	commands_info.srcInfosArray.size = VkDeviceSize(p_input.max_count) * record_stride;
	commands_info.srcInfosCount = p_addresses.count;

	_barrier_before_build(p_cmd);
	p_funcs.CmdBuildClusterAccelerationStructureIndirectNV(p_cmd, &commands_info);
	_barrier_after_build(p_cmd);
}

void vulkan_cluster_rays_cmd_build_top_level(const VulkanClusterRaysCapabilities &p_caps, const VulkanClusterRaysFunctions &p_funcs, VkCommandBuffer p_cmd, const ClusterRays::TopLevelInput &p_input, const ClusterRays::TopLevelAddresses &p_addresses) {
	ERR_FAIL_COND_MSG(!p_caps.partitioned_supported, "VK_NV_partitioned_acceleration_structure is not supported on this device.");
	ERR_FAIL_COND_MSG(p_addresses.destination == 0 || p_addresses.scratch == 0 || p_addresses.commands == 0 || p_addresses.command_count == 0, "A partitioned top level build needs the addresses of the destination, the scratch memory, the commands and their count.");
	ERR_FAIL_COND_MSG(!_is_aligned(p_addresses.destination, TOP_LEVEL_ALIGNMENT) || !_is_aligned(p_addresses.source, TOP_LEVEL_ALIGNMENT), "The partitioned top level is not aligned.");

	VulkanTopLevelInput input;
	if (!_fill_top_level_input(p_caps, p_input, input)) {
		return;
	}

	VkBuildPartitionedAccelerationStructureInfoNV build_info = {};
	build_info.sType = VK_STRUCTURE_TYPE_BUILD_PARTITIONED_ACCELERATION_STRUCTURE_INFO_NV;
	build_info.input = input.info;
	build_info.srcAccelerationStructureData = p_addresses.source;
	build_info.dstAccelerationStructureData = p_addresses.destination;
	build_info.scratchData = _align_address(p_addresses.scratch, p_caps.top_level_scratch_alignment);
	build_info.srcInfos = p_addresses.commands;
	build_info.srcInfosCount = p_addresses.command_count;

	_barrier_before_build(p_cmd);
	p_funcs.CmdBuildPartitionedAccelerationStructuresNV(p_cmd, &build_info);
	_barrier_after_build(p_cmd);
}

bool vulkan_cluster_rays_write_record(const VulkanClusterRaysCapabilities &p_caps, uint8_t *r_record, const ClusterRays::ClusterRecord &p_record, const ClusterRays::BuildInput &p_input) {
	memset(r_record, 0, sizeof(VkClusterAccelerationStructureBuildTriangleClusterInfoNV));
	const uint32_t max_triangles = MIN(p_input.max_triangles_per_cluster, p_caps.max_triangles_per_cluster);
	const uint32_t max_vertices = MIN(p_input.max_vertices_per_cluster, p_caps.max_vertices_per_cluster);
	const uint32_t max_geometry_index = MIN(MIN(p_input.max_geometry_index, p_caps.max_cluster_geometry_index), CLUSTER_RECORD_GEOMETRY_INDEX_LIMIT);
	ERR_FAIL_COND_V_MSG(p_record.triangle_count > max_triangles || p_record.vertex_count > max_vertices, false, vformat("A cluster with %d triangles and %d vertices does not fit its build (%d and %d).", p_record.triangle_count, p_record.vertex_count, max_triangles, max_vertices));
	ERR_FAIL_COND_V_MSG(p_record.geometry_index > max_geometry_index, false, vformat("Geometry index %d of a cluster does not fit its build (%d).", p_record.geometry_index, max_geometry_index));
	ERR_FAIL_COND_V_MSG(p_record.position_truncate_bits < p_input.min_position_truncate_bits || p_record.position_truncate_bits > CLUSTER_RECORD_TRUNCATE_BITS_LIMIT, false, vformat("A cluster can not drop %d position bits, its build allows %d to %d.", p_record.position_truncate_bits, p_input.min_position_truncate_bits, CLUSTER_RECORD_TRUNCATE_BITS_LIMIT));
	ERR_FAIL_COND_V_MSG(p_record.vertex_stride > UINT16_MAX, false, "The vertex stride does not fit the cluster build record.");

	uint32_t geometry_flags = 0;
	if (p_record.cull_disabled) {
		geometry_flags |= VK_CLUSTER_ACCELERATION_STRUCTURE_GEOMETRY_CULL_DISABLE_BIT_NV;
	}
	if (p_record.geometry_flags.has_flag(RenderingDeviceCommons::ACCELERATION_STRUCTURE_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT)) {
		geometry_flags |= VK_CLUSTER_ACCELERATION_STRUCTURE_GEOMETRY_NO_DUPLICATE_ANYHIT_INVOCATION_BIT_NV;
	}
	if (p_record.geometry_flags.has_flag(RenderingDeviceCommons::ACCELERATION_STRUCTURE_GEOMETRY_OPAQUE_BIT)) {
		geometry_flags |= VK_CLUSTER_ACCELERATION_STRUCTURE_GEOMETRY_OPAQUE_BIT_NV;
	}

	VkClusterAccelerationStructureBuildTriangleClusterInfoNV record = {};
	record.clusterID = p_record.cluster_id;
	record.triangleCount = p_record.triangle_count;
	record.vertexCount = p_record.vertex_count;
	record.positionTruncateBitCount = p_record.position_truncate_bits;
	record.indexType = uint32_t(p_record.index_format);
	record.baseGeometryIndexAndGeometryFlags.geometryIndex = p_record.geometry_index;
	record.baseGeometryIndexAndGeometryFlags.geometryFlags = geometry_flags;
	record.indexBufferStride = uint16_t(p_record.index_format);
	record.vertexBufferStride = uint16_t(p_record.vertex_stride);
	record.indexBuffer = p_record.index_address;
	record.vertexBuffer = p_record.vertex_address;
	memcpy(r_record, &record, sizeof(record));
	return true;
}

bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::BottomLevelRecord &p_record) {
	VkClusterAccelerationStructureBuildClustersBottomLevelInfoNV record = {};
	record.clusterReferencesCount = p_record.cluster_count;
	record.clusterReferencesStride = p_record.cluster_addresses_stride;
	record.clusterReferences = p_record.cluster_addresses;
	memcpy(r_record, &record, sizeof(record));
	return true;
}

bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::InstanceRecord &p_record) {
	VkPartitionedAccelerationStructureWriteInstanceDataNV record = {};
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			record.transform.matrix[i][j] = float(p_record.transform.basis.rows[i][j]);
		}
		record.transform.matrix[i][3] = float(p_record.transform.origin[i]);
	}
	record.instanceID = p_record.id;
	record.instanceMask = p_record.mask;
	record.instanceContributionToHitGroupIndex = p_record.hit_sbt_offset;
	record.instanceFlags = VkPartitionedAccelerationStructureInstanceFlagsNV(uint32_t(p_record.flags));
	if (p_record.use_bounds) {
		const Vector3 bounds_end = p_record.bounds.position + p_record.bounds.size;
		for (int i = 0; i < 3; i++) {
			record.explicitAABB[i] = float(p_record.bounds.position[i]);
			record.explicitAABB[i + 3] = float(bounds_end[i]);
		}
		record.instanceFlags |= VK_PARTITIONED_ACCELERATION_STRUCTURE_INSTANCE_FLAG_ENABLE_EXPLICIT_BOUNDING_BOX_NV;
	}
	record.instanceIndex = p_record.instance_index;
	record.partitionIndex = p_record.partition_index;
	record.accelerationStructure = p_record.bottom_level_address;
	memcpy(r_record, &record, sizeof(record));
	return true;
}

bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::InstanceBottomLevelRecord &p_record) {
	memset(r_record, 0, sizeof(VkPartitionedAccelerationStructureUpdateInstanceDataNV));
	ERR_FAIL_COND_V_MSG(!p_record.instance_uses_bounds, false, "Only an instance that was written with its own bounds can get another bottom level. Write the whole instance instead.");
	VkPartitionedAccelerationStructureUpdateInstanceDataNV record = {};
	record.instanceIndex = p_record.instance_index;
	record.instanceContributionToHitGroupIndex = p_record.hit_sbt_offset;
	record.accelerationStructure = p_record.bottom_level_address;
	memcpy(r_record, &record, sizeof(record));
	return true;
}

bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::PartitionOffsetRecord &p_record) {
	VkPartitionedAccelerationStructureWritePartitionTranslationDataNV record = {};
	record.partitionIndex = p_record.partition_index;
	for (int i = 0; i < 3; i++) {
		record.partitionTranslation[i] = float(p_record.offset[i]);
	}
	memcpy(r_record, &record, sizeof(record));
	return true;
}

bool vulkan_cluster_rays_write_record(uint8_t *r_record, const ClusterRays::TopLevelCommand &p_record) {
	uint32_t record_size = 0;
	switch (p_record.op) {
		case ClusterRays::TOP_LEVEL_OP_WRITE_INSTANCE: {
			record_size = sizeof(VkPartitionedAccelerationStructureWriteInstanceDataNV);
		} break;
		case ClusterRays::TOP_LEVEL_OP_SET_BOTTOM_LEVEL: {
			record_size = sizeof(VkPartitionedAccelerationStructureUpdateInstanceDataNV);
		} break;
		case ClusterRays::TOP_LEVEL_OP_SET_PARTITION_OFFSET: {
			record_size = sizeof(VkPartitionedAccelerationStructureWritePartitionTranslationDataNV);
		} break;
	}

	VkBuildPartitionedAccelerationStructureIndirectCommandNV record = {};
	record.opType = VkPartitionedAccelerationStructureOpTypeNV(p_record.op);
	record.argCount = p_record.record_count;
	record.argData.startAddress = p_record.records;
	record.argData.strideInBytes = p_record.record_stride != 0 ? p_record.record_stride : record_size;
	memcpy(r_record, &record, sizeof(record));
	return true;
}
