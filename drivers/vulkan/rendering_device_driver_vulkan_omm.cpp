/**************************************************************************/
/*  rendering_device_driver_vulkan_omm.cpp                                */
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

#include "core/config/project_settings.h"
#include "drivers/vulkan/rendering_device_driver_vulkan.h"

bool vulkan_omm_setting_enabled() {
	const ProjectSettings *ps = ProjectSettings::get_singleton();
	return ps != nullptr && ps->has_setting("rendering/global_illumination/ray_scene/hardware_omm") && bool(ps->get("rendering/global_illumination/ray_scene/hardware_omm"));
}

void vulkan_omm_chain_device_features(bool p_supported, VulkanOmmDeviceFeatures &r_features, void *&r_next) {
	if (!p_supported) {
		return;
	}
	r_features.sync_2 = {};
	r_features.sync_2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR;
	r_features.sync_2.pNext = r_next;
	r_features.sync_2.synchronization2 = VK_TRUE;
	r_features.omm = {};
	r_features.omm.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT;
	r_features.omm.pNext = &r_features.sync_2;
	r_features.omm.micromap = VK_TRUE;
	r_next = &r_features.omm;
}

#if VULKAN_RAYTRACING_ENABLED
static VkDeviceAddress _omm_align_up_address(VkDeviceAddress p_address, VkDeviceAddress p_alignment) {
	return (p_address + (p_alignment - 1)) & ~(p_alignment - 1);
}
#endif

void RenderingDeviceDriverVulkan::_load_opacity_micromap_functions() {
	if (!opacity_micromap_support) {
		return;
	}
	const RenderingContextDriverVulkan::Functions &functions = context_driver->functions_get();
	device_functions.omm.CreateMicromapEXT = PFN_vkCreateMicromapEXT(functions.GetDeviceProcAddr(vk_device, "vkCreateMicromapEXT"));
	device_functions.omm.DestroyMicromapEXT = PFN_vkDestroyMicromapEXT(functions.GetDeviceProcAddr(vk_device, "vkDestroyMicromapEXT"));
	device_functions.omm.GetMicromapBuildSizesEXT = PFN_vkGetMicromapBuildSizesEXT(functions.GetDeviceProcAddr(vk_device, "vkGetMicromapBuildSizesEXT"));
	device_functions.omm.CmdBuildMicromapsEXT = PFN_vkCmdBuildMicromapsEXT(functions.GetDeviceProcAddr(vk_device, "vkCmdBuildMicromapsEXT"));
	device_functions.omm.CmdPipelineBarrier2 = PFN_vkCmdPipelineBarrier2(functions.GetDeviceProcAddr(vk_device, "vkCmdPipelineBarrier2"));
	if (device_functions.omm.CmdPipelineBarrier2 == nullptr) {
		device_functions.omm.CmdPipelineBarrier2 = PFN_vkCmdPipelineBarrier2(functions.GetDeviceProcAddr(vk_device, "vkCmdPipelineBarrier2KHR"));
	}
	if (!device_functions.omm.CreateMicromapEXT || !device_functions.omm.DestroyMicromapEXT || !device_functions.omm.GetMicromapBuildSizesEXT || !device_functions.omm.CmdBuildMicromapsEXT || !device_functions.omm.CmdPipelineBarrier2) {
		opacity_micromap_support = false;
	}
}

void RenderingDeviceDriverVulkan::_attach_blas_opacity_micromap(AccelerationStructureInfo *p_accel_info, uint32_t p_geometry_index, const AccelerationStructureGeometry &p_geometry, VkAccelerationStructureGeometryKHR &r_vk_geometry) {
#if VULKAN_RAYTRACING_ENABLED
	if (!opacity_micromap_support || p_geometry.opacity_micromap == MicromapID()) {
		return;
	}
	if (p_accel_info->omm.omm_infos.is_empty()) {
		p_accel_info->omm.omm_infos.resize(p_accel_info->geometries.size());
		p_accel_info->omm.omm_usages.resize(p_accel_info->geometries.size());
	}
	MicromapInfo *omm = (MicromapInfo *)p_geometry.opacity_micromap.id;
	VkAccelerationStructureTrianglesOpacityMicromapEXT &vk_omm = p_accel_info->omm.omm_infos[p_geometry_index];
	vk_omm = {};
	vk_omm.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT;
	vk_omm.micromap = omm->vk_micromap;
	if (p_geometry.opacity_micromap_index_buffer != BufferID()) {
		vk_omm.indexType = (p_geometry.opacity_micromap_index_stride == 4) ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
		vk_omm.indexBuffer.deviceAddress = buffer_get_device_address(p_geometry.opacity_micromap_index_buffer) + p_geometry.opacity_micromap_index_offset;
		vk_omm.indexStride = p_geometry.opacity_micromap_index_stride;
	} else {
		vk_omm.indexType = VK_INDEX_TYPE_NONE_KHR;
	}
	p_accel_info->omm.omm_usages[p_geometry_index].resize(p_geometry.opacity_micromap_usage_counts.size());
	for (uint32_t u = 0; u < p_geometry.opacity_micromap_usage_counts.size(); u++) {
		p_accel_info->omm.omm_usages[p_geometry_index][u].count = p_geometry.opacity_micromap_usage_counts[u].count;
		p_accel_info->omm.omm_usages[p_geometry_index][u].subdivisionLevel = p_geometry.opacity_micromap_usage_counts[u].subdivision_level;
		p_accel_info->omm.omm_usages[p_geometry_index][u].format = p_geometry.opacity_micromap_usage_counts[u].format;
	}
	vk_omm.usageCountsCount = p_accel_info->omm.omm_usages[p_geometry_index].size();
	vk_omm.pUsageCounts = p_accel_info->omm.omm_usages[p_geometry_index].ptr();
	r_vk_geometry.geometry.triangles.pNext = &vk_omm;
	if (!omm->built) {
		p_accel_info->omm.pending_micromaps.push_back(omm);
	}
#endif
}

void RenderingDeviceDriverVulkan::_build_pending_micromaps(VkCommandBuffer p_cmd_buffer, AccelerationStructureInfo *p_accel_info) {
#if VULKAN_RAYTRACING_ENABLED
	if (!opacity_micromap_support || p_accel_info->omm.pending_micromaps.is_empty()) {
		return;
	}
	thread_local LocalVector<VkMicromapBuildInfoEXT> omm_builds;
	omm_builds.clear();
	for (uint32_t i = 0; i < p_accel_info->omm.pending_micromaps.size(); i++) {
		MicromapInfo *omm = p_accel_info->omm.pending_micromaps[i];
		if (omm && !omm->built && omm->vk_micromap != VK_NULL_HANDLE) {
			omm_builds.push_back(omm->build_info);
			omm->built = true;
		}
	}
	p_accel_info->omm.pending_micromaps.clear();
	if (omm_builds.is_empty()) {
		return;
	}

	VkMemoryBarrier2 pre_barrier = {};
	pre_barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
	pre_barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
	pre_barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
	pre_barrier.dstStageMask = VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
	pre_barrier.dstAccessMask = VK_ACCESS_2_MICROMAP_READ_BIT_EXT | VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
	VkDependencyInfo pre_dep = {};
	pre_dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	pre_dep.memoryBarrierCount = 1;
	pre_dep.pMemoryBarriers = &pre_barrier;
	device_functions.omm.CmdPipelineBarrier2(p_cmd_buffer, &pre_dep);

	device_functions.omm.CmdBuildMicromapsEXT(p_cmd_buffer, omm_builds.size(), omm_builds.ptr());

	VkMemoryBarrier2 barrier = {};
	barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
	barrier.srcStageMask = VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT;
	barrier.srcAccessMask = VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT;
	barrier.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
	barrier.dstAccessMask = VK_ACCESS_2_MICROMAP_READ_BIT_EXT;
	VkDependencyInfo dep = {};
	dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
	dep.memoryBarrierCount = 1;
	dep.pMemoryBarriers = &barrier;
	device_functions.omm.CmdPipelineBarrier2(p_cmd_buffer, &dep);
#endif
}

RDD::MicromapID RenderingDeviceDriverVulkan::opacity_micromap_create(VectorView<OpacityMicromapUsageCount> p_usage_counts, BufferID p_data_buffer, BufferID p_triangle_buffer) {
#if VULKAN_RAYTRACING_ENABLED
	ERR_FAIL_COND_V(!opacity_micromap_support || p_usage_counts.size() == 0, MicromapID());
	MicromapInfo *omm = VersatileResource::allocate<MicromapInfo>(resources_allocator);
	omm->usage_counts.resize(p_usage_counts.size());
	for (uint32_t i = 0; i < p_usage_counts.size(); i++) {
		omm->usage_counts[i].count = p_usage_counts[i].count;
		omm->usage_counts[i].subdivisionLevel = p_usage_counts[i].subdivision_level;
		omm->usage_counts[i].format = p_usage_counts[i].format;
	}

	omm->build_info = {};
	omm->build_info.sType = VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT;
	omm->build_info.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
	omm->build_info.flags = VK_BUILD_MICROMAP_PREFER_FAST_TRACE_BIT_EXT;
	omm->build_info.mode = VK_BUILD_MICROMAP_MODE_BUILD_EXT;
	omm->build_info.usageCountsCount = omm->usage_counts.size();
	omm->build_info.pUsageCounts = omm->usage_counts.ptr();
	omm->build_info.data.deviceAddress = buffer_get_device_address(p_data_buffer);
	omm->build_info.triangleArray.deviceAddress = buffer_get_device_address(p_triangle_buffer);
	omm->build_info.triangleArrayStride = sizeof(VkMicromapTriangleEXT);

	VkMicromapBuildSizesInfoEXT sizes = {};
	sizes.sType = VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT;
	device_functions.omm.GetMicromapBuildSizesEXT(vk_device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &omm->build_info, &sizes);
	if (sizes.micromapSize == 0) {
		VersatileResource::free(resources_allocator, omm);
		return MicromapID();
	}

	omm->buffer = buffer_create(sizes.micromapSize, RDD::BUFFER_USAGE_MICROMAP_STORAGE_BIT | RDD::BUFFER_USAGE_DEVICE_ADDRESS_BIT, RDD::MEMORY_ALLOCATION_TYPE_GPU, UINT64_MAX);
	if (!omm->buffer) {
		VersatileResource::free(resources_allocator, omm);
		return MicromapID();
	}
	omm->size = sizes.micromapSize;

	const uint64_t scratch_align = MAX<uint64_t>(acceleration_structure_capabilities.min_acceleration_structure_scratch_offset_alignment, 256u);
	omm->scratch_size = MAX<uint64_t>(sizes.buildScratchSize, 256u) + scratch_align;
	omm->scratch_buffer = buffer_create(omm->scratch_size, RDD::BUFFER_USAGE_STORAGE_BIT | RDD::BUFFER_USAGE_DEVICE_ADDRESS_BIT, RDD::MEMORY_ALLOCATION_TYPE_GPU, UINT64_MAX);
	if (!omm->scratch_buffer) {
		buffer_free(omm->buffer);
		VersatileResource::free(resources_allocator, omm);
		return MicromapID();
	}

	VkMicromapCreateInfoEXT create_info = {};
	create_info.sType = VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT;
	create_info.buffer = ((const BufferInfo *)omm->buffer.id)->vk_buffer;
	create_info.size = sizes.micromapSize;
	create_info.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
	VkResult err = device_functions.omm.CreateMicromapEXT(vk_device, &create_info, nullptr, &omm->vk_micromap);
	if (err != VK_SUCCESS) {
		omm->vk_micromap = VK_NULL_HANDLE;
		opacity_micromap_free(MicromapID(omm));
		return MicromapID();
	}

	omm->build_info.dstMicromap = omm->vk_micromap;
	omm->build_info.scratchData.deviceAddress = _omm_align_up_address(buffer_get_device_address(omm->scratch_buffer), scratch_align);
	return MicromapID(omm);
#else
	return MicromapID();
#endif
}

void RenderingDeviceDriverVulkan::opacity_micromap_free(MicromapID p_micromap) {
#if VULKAN_RAYTRACING_ENABLED
	MicromapInfo *omm = (MicromapInfo *)p_micromap.id;
	ERR_FAIL_NULL(omm);
	if (omm->vk_micromap != VK_NULL_HANDLE) {
		device_functions.omm.DestroyMicromapEXT(vk_device, omm->vk_micromap, nullptr);
	}
	if (omm->scratch_buffer) {
		buffer_free(omm->scratch_buffer);
	}
	if (omm->buffer) {
		buffer_free(omm->buffer);
	}
	VersatileResource::free(resources_allocator, omm);
#endif
}

uint64_t RenderingDeviceDriverVulkan::opacity_micromap_get_size_bytes(MicromapID p_micromap) {
	const MicromapInfo *omm = (const MicromapInfo *)p_micromap.id;
	ERR_FAIL_NULL_V(omm, 0);
	return omm->size;
}

void RenderingDeviceDriverVulkan::command_acceleration_structure_size_query(CommandBufferID p_cmd_buffer, AccelerationStructureID p_acceleration_structure, QueryPoolID p_pool_id, uint32_t p_index) {
#if VULKAN_RAYTRACING_ENABLED
	const CommandBufferInfo *command_buffer = (const CommandBufferInfo *)p_cmd_buffer.id;
	const AccelerationStructureInfo *accel_info = (const AccelerationStructureInfo *)p_acceleration_structure.id;
	vkCmdResetQueryPool(command_buffer->vk_command_buffer, (VkQueryPool)p_pool_id.id, p_index, 1);
	device_functions.CmdWriteAccelerationStructuresPropertiesKHR(command_buffer->vk_command_buffer, 1, &accel_info->vk_acceleration_structure, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, (VkQueryPool)p_pool_id.id, p_index);
#endif
}

void RenderingDeviceDriverVulkan::command_copy_acceleration_structure_compact(CommandBufferID p_cmd_buffer, AccelerationStructureID p_source, AccelerationStructureID p_destination) {
#if VULKAN_RAYTRACING_ENABLED
	const CommandBufferInfo *command_buffer = (const CommandBufferInfo *)p_cmd_buffer.id;
	VkCopyAccelerationStructureInfoKHR copy_info = {};
	copy_info.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
	copy_info.src = ((const AccelerationStructureInfo *)p_source.id)->vk_acceleration_structure;
	copy_info.dst = ((const AccelerationStructureInfo *)p_destination.id)->vk_acceleration_structure;
	copy_info.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
	device_functions.CmdCopyAccelerationStructureKHR(command_buffer->vk_command_buffer, &copy_info);
#endif
}

void RenderingDeviceDriverVulkan::command_build_blas(CommandBufferID p_cmd_buffer, AccelerationStructureID p_acceleration_structure, BufferID p_scratch_buffer) {
#if VULKAN_RAYTRACING_ENABLED
	const CommandBufferInfo *command_buffer = (const CommandBufferInfo *)p_cmd_buffer.id;
	AccelerationStructureInfo *accel_info = (AccelerationStructureInfo *)p_acceleration_structure.id;

	_build_pending_micromaps(command_buffer->vk_command_buffer, accel_info);

	VkAccelerationStructureBuildGeometryInfoKHR *build_info = &accel_info->build_info;
	VkDeviceAddress scratch_address = buffer_get_device_address(p_scratch_buffer);
	build_info->scratchData.deviceAddress = _omm_align_up_address(scratch_address, accel_info->scratch_alignment);

	const VkAccelerationStructureBuildRangeInfoKHR *range_infos = accel_info->range_infos.ptr();

	device_functions.CmdBuildAccelerationStructuresKHR(command_buffer->vk_command_buffer, 1, build_info, &range_infos);
#endif
}

void RenderingDeviceDriverVulkan::command_update_blas(CommandBufferID p_cmd_buffer, AccelerationStructureID p_acceleration_structure, BufferID p_scratch_buffer) {
#if VULKAN_RAYTRACING_ENABLED
	const CommandBufferInfo *command_buffer = (const CommandBufferInfo *)p_cmd_buffer.id;
	const AccelerationStructureInfo *accel_info = (const AccelerationStructureInfo *)p_acceleration_structure.id;

	VkAccelerationStructureBuildGeometryInfoKHR build_info = accel_info->build_info;
	build_info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR;
	build_info.srcAccelerationStructure = accel_info->vk_acceleration_structure;
	build_info.dstAccelerationStructure = accel_info->vk_acceleration_structure;
	VkDeviceAddress scratch_address = buffer_get_device_address(p_scratch_buffer);
	build_info.scratchData.deviceAddress = _omm_align_up_address(scratch_address, accel_info->scratch_alignment);

	const VkAccelerationStructureBuildRangeInfoKHR *range_infos = accel_info->range_infos.ptr();

	device_functions.CmdBuildAccelerationStructuresKHR(command_buffer->vk_command_buffer, 1, &build_info, &range_infos);
#endif
}
