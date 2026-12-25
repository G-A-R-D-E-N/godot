/**************************************************************************/
/*  vulkan_vma_reserve.h                                                  */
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

#include "core/os/mutex.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/safe_refcount.h"

#include "drivers/vulkan/godot_vulkan.h"

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4100 4127 4189 4324 4505)
#endif
#include "thirdparty/vulkan/vk_mem_alloc.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <cstdint>

uint64_t vma_get_allocated_bytes(VmaAllocator p_allocator);
void vma_print_memory_table(VmaAllocator p_allocator, VmaPool p_device_pool, VmaPool p_mappable_pool);
bool vulkan_logs_driver_memory();
bool vulkan_logs_pipeline_sizes();
bool vulkan_traces_memory();
void vulkan_trace_memory(VmaAllocation p_allocation, const VmaAllocationInfo *p_info, uint32_t p_alignment, uint32_t p_kind);
void vulkan_log_pipeline_size(VkDevice p_device, VkPipeline p_pipeline, const String &p_name, uint64_t p_start_usec);
void vulkan_log_driver_memory(VkPhysicalDevice p_device, VmaAllocator p_allocator, const char *p_after, const String &p_name);
VKAPI_ATTR void VKAPI_CALL vulkan_query_memory_budget(VkPhysicalDevice p_device, VkPhysicalDeviceMemoryProperties2 *r_properties);

struct VulkanVmaReservePools {
	VmaPool device_pool = VK_NULL_HANDLE;
	uint32_t device_type = UINT32_MAX;
	VmaPool mappable_pool = VK_NULL_HANDLE;
	uint32_t mappable_type = UINT32_MAX;
	VkDeviceSize image_min_size = 0;
	Mutex image_pools_mutex;
	HashMap<uint64_t, VmaPool> image_pools;
	uint32_t max_own_blocks = 0;
	SafeNumeric<uint32_t> own_blocks;

	void initialize(VmaAllocator p_allocator, bool p_mappable_supported, VkDeviceSize p_block_size, uint32_t p_max_allocations);
	void destroy(VmaAllocator p_allocator);

	VmaPool pool_for_device_buffer(VmaAllocator p_allocator, const VkBufferCreateInfo &p_create_info, const VmaAllocationCreateInfo &p_alloc) const;
	VmaPool pool_for_mappable_buffer(VmaAllocator p_allocator, const VkBufferCreateInfo &p_create_info, const VmaAllocationCreateInfo &p_alloc, VmaMemoryUsage p_vma_usage) const;
	VmaPool pool_for_device_image(VmaAllocator p_allocator, const VkImageCreateInfo &p_create_info, const VmaAllocationCreateInfo &p_alloc) const;
	bool has_own_block(uint64_t p_size) const { return image_min_size > 0 && p_size >= image_min_size && own_blocks.get() < max_own_blocks; }
	VmaPool pool_for_image(VmaAllocator p_allocator, const VkMemoryRequirements &p_requirements, const VmaAllocationCreateInfo &p_alloc);
};
