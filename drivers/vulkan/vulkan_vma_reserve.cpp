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
#include "core/io/file_access.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/string/print_string.h"
#include "core/templates/local_vector.h"
#include "core/variant/variant.h"

static String _vma_statistics_text(const VmaDetailedStatistics &p_statistics) {
	const VmaStatistics &sum = p_statistics.statistics;
	const double mb = 1.0 / 1048576.0;
	return vformat("taken_mb=%.1f used_mb=%.1f empty_mb=%.1f blocks=%d pieces=%d holes=%d biggest_hole_mb=%.1f biggest_piece_mb=%.1f", double(sum.blockBytes) * mb, double(sum.allocationBytes) * mb, double(sum.blockBytes - sum.allocationBytes) * mb, sum.blockCount, sum.allocationCount, p_statistics.unusedRangeCount, double(p_statistics.unusedRangeSizeMax) * mb, double(p_statistics.allocationSizeMax) * mb);
}

void vma_print_memory_table(VmaAllocator p_allocator, VmaPool p_device_pool, VmaPool p_mappable_pool) {
	const VkPhysicalDeviceMemoryProperties *memory_properties = nullptr;
	vmaGetMemoryProperties(p_allocator, &memory_properties);
	VmaTotalStatistics table = {};
	vmaCalculateStatistics(p_allocator, &table);
	for (uint32_t i = 0; i < memory_properties->memoryTypeCount; i++) {
		if (table.memoryType[i].statistics.blockBytes > 0) {
			print_line(vformat("[GARDEN_VMA_TYPE] type=%d heap=%d flags=%d %s", i, memory_properties->memoryTypes[i].heapIndex, int64_t(memory_properties->memoryTypes[i].propertyFlags), _vma_statistics_text(table.memoryType[i])));
		}
	}
	const VmaPool pools[2] = { p_device_pool, p_mappable_pool };
	const char *names[2] = { "device", "mappable" };
	for (uint32_t i = 0; i < 2; i++) {
		if (pools[i] != VK_NULL_HANDLE) {
			VmaDetailedStatistics statistics = {};
			vmaCalculatePoolStatistics(p_allocator, pools[i], &statistics);
			print_line(vformat("[GARDEN_VMA_RESERVE] %s %s", names[i], _vma_statistics_text(statistics)));
		}
	}
}

bool vulkan_logs_driver_memory() {
	static const bool logs = !OS::get_singleton()->get_environment("GARDEN_DRIVER_MEMORY").is_empty();
	return logs;
}

bool vulkan_traces_memory() {
	static const bool traces = !OS::get_singleton()->get_environment("GARDEN_MEMORY_TRACE").is_empty();
	return traces;
}

void vulkan_trace_memory(VmaAllocation p_allocation, const VmaAllocationInfo *p_info, uint32_t p_alignment, uint32_t p_kind) {
	struct Record {
		uint64_t allocation = 0;
		uint64_t size = 0;
		uint32_t msec = 0;
		uint32_t alignment = 0;
		uint32_t kind = 0;
		uint32_t type = 0;
	};
	static Mutex mutex;
	static Ref<FileAccess> &file = *memnew(Ref<FileAccess>(FileAccess::open(OS::get_singleton()->get_environment("GARDEN_MEMORY_TRACE"), FileAccess::WRITE)));
	static LocalVector<Record> &records = *memnew(LocalVector<Record>);
	Record record;
	record.allocation = uint64_t(p_allocation);
	record.msec = uint32_t(OS::get_singleton()->get_ticks_msec());
	record.alignment = p_alignment;
	record.kind = p_kind;
	if (p_info != nullptr) {
		record.size = p_info->size;
		record.type = p_info->memoryType;
	}
	MutexLock lock(mutex);
	records.push_back(record);
	if (records.size() >= 4096) {
		if (file.is_valid()) {
			file->store_buffer(reinterpret_cast<const uint8_t *>(records.ptr()), records.size() * sizeof(Record));
			file->flush();
		}
		records.clear();
	}
}

bool vulkan_logs_pipeline_sizes() {
	static const bool logs = !OS::get_singleton()->get_environment("GARDEN_PIPELINE_SIZES").is_empty();
	return logs;
}

void vulkan_log_pipeline_size(VkDevice p_device, VkPipeline p_pipeline, const String &p_name, uint64_t p_start_usec) {
	const uint64_t end_usec = OS::get_singleton()->get_ticks_usec();
	if (p_pipeline == VK_NULL_HANDLE || vkGetPipelineExecutablePropertiesKHR == nullptr || vkGetPipelineExecutableStatisticsKHR == nullptr) {
		return;
	}
	VkPipelineInfoKHR pipeline_info = {};
	pipeline_info.sType = VK_STRUCTURE_TYPE_PIPELINE_INFO_KHR;
	pipeline_info.pipeline = p_pipeline;
	uint32_t count = 0;
	vkGetPipelineExecutablePropertiesKHR(p_device, &pipeline_info, &count, nullptr);
	LocalVector<VkPipelineExecutablePropertiesKHR> programs;
	programs.resize(count);
	for (VkPipelineExecutablePropertiesKHR &program : programs) {
		program = {};
		program.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_PROPERTIES_KHR;
	}
	vkGetPipelineExecutablePropertiesKHR(p_device, &pipeline_info, &count, programs.ptr());
	for (uint32_t i = 0; i < count; i++) {
		VkPipelineExecutableInfoKHR info = {};
		info.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_INFO_KHR;
		info.pipeline = p_pipeline;
		info.executableIndex = i;
		uint32_t value_count = 0;
		vkGetPipelineExecutableStatisticsKHR(p_device, &info, &value_count, nullptr);
		LocalVector<VkPipelineExecutableStatisticKHR> values;
		values.resize(value_count);
		for (VkPipelineExecutableStatisticKHR &value : values) {
			value = {};
			value.sType = VK_STRUCTURE_TYPE_PIPELINE_EXECUTABLE_STATISTIC_KHR;
		}
		vkGetPipelineExecutableStatisticsKHR(p_device, &info, &value_count, values.ptr());
		String line;
		for (uint32_t j = 0; j < value_count; j++) {
			const VkPipelineExecutableStatisticKHR &value = values[j];
			const bool is_real = value.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_FLOAT64_KHR;
			line += " | " + String(value.name) + "=" + (is_real ? rtos(value.value.f64) : itos(value.format == VK_PIPELINE_EXECUTABLE_STATISTIC_FORMAT_BOOL32_KHR ? int64_t(value.value.b32) : value.value.i64));
		}
		print_line(vformat("[GARDEN_PIPELINE_SIZE] thread=%d at_ms=%d ms=%.1f name=%s part=%s stages=%x", int64_t(Thread::get_caller_id()), end_usec / 1000, double(end_usec - p_start_usec) * 0.001, p_name, String(programs[i].name), int64_t(programs[i].stages)) + line);
	}
}

void vulkan_log_driver_memory(VkPhysicalDevice p_device, VmaAllocator p_allocator, const char *p_after, const String &p_name) {
	if (likely(!vulkan_logs_driver_memory())) {
		return;
	}
	static const double step_mb = MAX(OS::get_singleton()->get_environment("GARDEN_DRIVER_MEMORY").to_float(), 1.0);
	static Mutex mutex;
	static double last_mb = 0.0;
	static uint32_t pipelines = 0;
	static uint32_t pools = 0;
	MutexLock lock(mutex);
	pipelines += p_after[0] == 'p';
	pools += p_after[0] == 'd';
	VkPhysicalDeviceMemoryBudgetPropertiesEXT budget = {};
	budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
	VkPhysicalDeviceMemoryProperties2 properties = {};
	properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
	properties.pNext = &budget;
	vkGetPhysicalDeviceMemoryProperties2(p_device, &properties);
	uint64_t blocks = 0;
	if (p_allocator != nullptr) {
		VmaBudget budgets[VK_MAX_MEMORY_HEAPS] = {};
		vmaGetHeapBudgets(p_allocator, budgets);
		blocks = budgets[0].statistics.blockBytes;
	}
	const double driver_mb = (double(budget.heapUsage[0]) - double(blocks)) / 1048576.0;
	if (Math::abs(driver_mb - last_mb) < step_mb) {
		return;
	}
	print_line(vformat("[GARDEN_DRIVER_STEP] mb=%.1f step=%.1f after=%s pipelines=%d pools=%d at_ms=%d name=%s", driver_mb, driver_mb - last_mb, p_after, pipelines, pools, int64_t(OS::get_singleton()->get_ticks_msec()), p_name));
	last_mb = driver_mb;
}

VKAPI_ATTR void VKAPI_CALL vulkan_query_memory_budget(VkPhysicalDevice p_device, VkPhysicalDeviceMemoryProperties2 *r_properties) {
	struct Query {
		Mutex mutex;
		VkPhysicalDeviceMemoryBudgetPropertiesEXT last = {};
		uint64_t last_usec = 0;
		bool running = false;
		uint32_t calls = 0;
		uint32_t reused = 0;
		uint64_t usec = 0;
		uint64_t worst = 0;
		uint64_t last_print = 0;
	};
	static Query query;
	static const uint64_t interval = uint64_t(MAX(0, int(GLOBAL_GET("rendering/rendering_device/vulkan/memory_budget_query_interval_ms")))) * 1000;
	static const bool log = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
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
			query.reused++;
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
	if (!log) {
		return;
	}
	query.calls++;
	query.usec += end - begin;
	query.worst = MAX(query.worst, end - begin);
	if (end - begin >= 5000 || end - query.last_print >= 1000000) {
		print_line(vformat("[GARDEN_BUDGET_QUERY] calls=%d ms=%.2f worst_ms=%.2f reused=%d last_on=%s", query.calls, (double)query.usec * 0.001, (double)query.worst * 0.001, query.reused, Thread::is_main_thread() ? "main" : "other"));
		query.calls = query.reused = 0;
		query.usec = query.worst = 0;
		query.last_print = end;
	}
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
