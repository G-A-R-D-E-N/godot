/**************************************************************************/
/*  vulkan_vma_reserve.cpp                                                */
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

#include "vulkan_vma_reserve.h"

#include "core/config/project_settings.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/variant/variant.h"

VKAPI_ATTR void VKAPI_CALL vulkan_query_memory_budget(VkPhysicalDevice p_device, VkPhysicalDeviceMemoryProperties2 *r_properties) {
	struct Query {
		Mutex mutex;
		VkPhysicalDeviceMemoryBudgetPropertiesEXT last = {};
		uint64_t last_usec = 0;
		bool running = false;
	};
	static Query query;
	static const uint64_t interval = uint64_t(MAX(0, int(GLOBAL_GET("rendering/rendering_device/vulkan/memory_budget_query_interval_ms")))) * 1000;
	VkPhysicalDeviceMemoryBudgetPropertiesEXT *budget = static_cast<VkPhysicalDeviceMemoryBudgetPropertiesEXT *>(r_properties->pNext);
	if (budget == nullptr || budget->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT || budget->pNext != nullptr) {
		vkGetPhysicalDeviceMemoryProperties2(p_device, r_properties);
		return;
	}
	const uint64_t begin = OS::get_singleton()->get_ticks_usec();
	{
		MutexLock lock(query.mutex);
		if (interval > 0 && query.last_usec != 0 && (query.running || begin - query.last_usec < interval)) {
			*budget = query.last;
			return;
		}
		query.running = true;
	}
	vkGetPhysicalDeviceMemoryProperties2(p_device, r_properties);
	const uint64_t end = OS::get_singleton()->get_ticks_usec();
	MutexLock lock(query.mutex);
	query.last = *budget;
	query.last_usec = end;
	query.running = false;
}

static void _create_reserve_pool(VmaAllocator p_allocator, const VmaAllocationCreateInfo &p_alloc, VkBufferUsageFlags p_usage, int64_t p_setting_mb, uint32_t p_auto_sixteenths, VkDeviceSize p_block_size, VmaPool &r_pool, uint32_t &r_type) {
	VkBufferCreateInfo probe = {};
	probe.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	probe.size = 1024 * 1024;
	probe.usage = p_usage;
	uint32_t type_index = UINT32_MAX;
	if (vmaFindMemoryTypeIndexForBufferInfo(p_allocator, &probe, &p_alloc, &type_index) != VK_SUCCESS) {
		return;
	}
	const VkPhysicalDeviceMemoryProperties *memory_properties = nullptr;
	vmaGetMemoryProperties(p_allocator, &memory_properties);
	const VkMemoryType &memory_type = memory_properties->memoryTypes[type_index];
	const VkDeviceSize heap_size = memory_properties->memoryHeaps[memory_type.heapIndex].size;
	const VkDeviceSize auto_min_heap_size = 10ull * 1024 * 1024 * 1024;
	if (!(memory_type.propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) || heap_size <= 1024ull * 1024 * 1024 || (p_setting_mb < 0 && heap_size < auto_min_heap_size)) {
		return;
	}
	const VkDeviceSize reserve_bytes = p_setting_mb >= 0 ? VkDeviceSize(p_setting_mb) * 1024 * 1024 : heap_size / 16 * p_auto_sixteenths;
	const size_t block_count = size_t(MIN(reserve_bytes, heap_size / 2) / p_block_size);
	if (block_count == 0) {
		return;
	}
	VmaPoolCreateInfo pci = {};
	pci.memoryTypeIndex = type_index;
	pci.minBlockCount = block_count;
	pci.maxBlockCount = SIZE_MAX;
	pci.priority = 0.5f;
	const VkResult err = vmaCreatePool(p_allocator, &pci, &r_pool);
	if (err != VK_SUCCESS) {
		r_pool = VK_NULL_HANDLE;
		WARN_PRINT(vformat("Couldn't reserve %d MiB of Vulkan device memory in memory type %d (VkResult error %d).", int64_t(block_count * p_block_size / 1048576), type_index, err));
		return;
	}
	r_type = type_index;
	print_verbose(vformat("Vulkan: Reserved %d MiB of device memory in memory type %d.", int64_t(block_count * p_block_size / 1048576), type_index));
}

static VmaPool _match_buffer_pool(VmaAllocator p_allocator, const VkBufferCreateInfo &p_create_info, const VmaAllocationCreateInfo &p_alloc, VmaPool p_pool, uint32_t p_type) {
	if (p_pool == VK_NULL_HANDLE) {
		return VK_NULL_HANDLE;
	}
	uint32_t type_index = UINT32_MAX;
	if (vmaFindMemoryTypeIndexForBufferInfo(p_allocator, &p_create_info, &p_alloc, &type_index) != VK_SUCCESS || type_index != p_type) {
		return VK_NULL_HANDLE;
	}
	return p_pool;
}

void VulkanVmaReservePools::initialize(VmaAllocator p_allocator, bool p_mappable_supported, VkDeviceSize p_block_size, uint32_t p_max_allocations) {
	VmaAllocationCreateInfo device_alloc = {};
	device_alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	device_alloc.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	const VkBufferUsageFlags device_usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
	const int64_t reserve_mb = GLOBAL_GET("rendering/rendering_device/vulkan/memory_reserve_mb");
	image_min_size = VkDeviceSize(MAX(0, int(GLOBAL_GET("rendering/rendering_device/vulkan/separate_images_from_kb")))) * 1024;
	max_own_blocks = p_max_allocations / 2;
	_create_reserve_pool(p_allocator, device_alloc, device_usage, reserve_mb, 4, p_block_size, device_pool, device_type);
	if (p_mappable_supported) {
		VmaAllocationCreateInfo mappable_alloc = {};
		mappable_alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		mappable_alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
		mappable_alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
		mappable_alloc.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
		_create_reserve_pool(p_allocator, mappable_alloc, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, int64_t(GLOBAL_GET("rendering/rendering_device/vulkan/mappable_memory_reserve_mb")), 1, p_block_size, mappable_pool, mappable_type);
	}
}

void VulkanVmaReservePools::destroy(VmaAllocator p_allocator) {
	if (device_pool != VK_NULL_HANDLE) {
		vmaDestroyPool(p_allocator, device_pool);
		device_pool = VK_NULL_HANDLE;
	}
	if (mappable_pool != VK_NULL_HANDLE) {
		vmaDestroyPool(p_allocator, mappable_pool);
		mappable_pool = VK_NULL_HANDLE;
	}
	for (const KeyValue<uint64_t, VmaPool> &E : image_pools) {
		vmaDestroyPool(p_allocator, E.value);
	}
	image_pools.clear();
}

VmaPool VulkanVmaReservePools::pool_for_device_buffer(VmaAllocator p_allocator, const VkBufferCreateInfo &p_create_info, const VmaAllocationCreateInfo &p_alloc) const {
	return _match_buffer_pool(p_allocator, p_create_info, p_alloc, device_pool, device_type);
}

VmaPool VulkanVmaReservePools::pool_for_mappable_buffer(VmaAllocator p_allocator, const VkBufferCreateInfo &p_create_info, const VmaAllocationCreateInfo &p_alloc, VmaMemoryUsage p_vma_usage) const {
	if (mappable_pool == VK_NULL_HANDLE) {
		return VK_NULL_HANDLE;
	}
	VmaAllocationCreateInfo probe = p_alloc;
	probe.usage = p_vma_usage;
	return _match_buffer_pool(p_allocator, p_create_info, probe, mappable_pool, mappable_type);
}

VmaPool VulkanVmaReservePools::pool_for_device_image(VmaAllocator p_allocator, const VkImageCreateInfo &p_create_info, const VmaAllocationCreateInfo &p_alloc) const {
	if (device_pool == VK_NULL_HANDLE) {
		return VK_NULL_HANDLE;
	}
	VmaAllocationCreateInfo probe = p_alloc;
	probe.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	uint32_t mem_type_index = UINT32_MAX;
	if (vmaFindMemoryTypeIndexForImageInfo(p_allocator, &p_create_info, &probe, &mem_type_index) == VK_SUCCESS && mem_type_index == device_type) {
		return device_pool;
	}
	return VK_NULL_HANDLE;
}

VmaPool VulkanVmaReservePools::pool_for_image(VmaAllocator p_allocator, const VkMemoryRequirements &p_requirements, const VmaAllocationCreateInfo &p_alloc) {
	VmaAllocationCreateInfo wanted = {};
	wanted.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
	wanted.preferredFlags = p_alloc.preferredFlags;
	uint32_t type_index = UINT32_MAX;
	if (vmaFindMemoryTypeIndex(p_allocator, p_requirements.memoryTypeBits, &wanted, &type_index) != VK_SUCCESS) {
		return VK_NULL_HANDLE;
	}
	const uint64_t key = uint64_t(p_requirements.size) * VK_MAX_MEMORY_TYPES + type_index;
	MutexLock lock(image_pools_mutex);
	VmaPool *known = image_pools.getptr(key);
	if (known != nullptr) {
		return *known;
	}
	VmaPoolCreateInfo pci = {};
	pci.memoryTypeIndex = type_index;
	pci.blockSize = p_requirements.size;
	pci.maxBlockCount = SIZE_MAX;
	pci.priority = 0.5f;
	VmaPool pool = VK_NULL_HANDLE;
	const VkResult err = vmaCreatePool(p_allocator, &pci, &pool);
	ERR_FAIL_COND_V_MSG(err != VK_SUCCESS, VK_NULL_HANDLE, vformat("Couldn't create a memory pool for images of %d bytes (VkResult error %d).", int64_t(p_requirements.size), err));
	image_pools.insert(key, pool);
	return pool;
}
