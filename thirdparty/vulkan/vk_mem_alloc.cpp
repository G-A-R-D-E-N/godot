#define VMA_IMPLEMENTATION
#ifdef DEBUG_ENABLED
#ifndef _MSC_VER
#define _DEBUG
#endif
#endif
#include "vk_mem_alloc.h"

uint64_t vma_get_allocated_bytes(VmaAllocator p_allocator) {
	uint64_t bytes = 0;
	for (uint32_t i = 0; i < p_allocator->GetMemoryHeapCount(); i++) {
		bytes += p_allocator->m_Budget.m_AllocationBytes[i];
	}
	return bytes;
}
