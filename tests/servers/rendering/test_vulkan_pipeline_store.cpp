/**************************************************************************/
/*  test_vulkan_pipeline_store.cpp                                        */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_vulkan_pipeline_store)

#if defined(RD_ENABLED) && defined(VULKAN_ENABLED)

#include "drivers/vulkan/vulkan_pipeline_store.h"

namespace TestVulkanPipelineStore {

static Vector<uint8_t> make_file(LocalVector<Vector<uint8_t>> &r_data) {
	LocalVector<VulkanPipelineStore::Entry> entries;
	entries.resize(3);
	r_data.resize(3);
	const int sizes[3] = { 5, 0, 4097 };
	for (int i = 0; i < 3; i++) {
		entries[i].key_size = 20 + i;
		memset(entries[i].key, 0x40 + i, entries[i].key_size);
		for (int j = 0; j < sizes[i]; j++) {
			r_data[i].push_back(uint8_t(j * 7 + i));
		}
	}
	return VulkanPipelineStore::pack(entries, r_data);
}

TEST_CASE("[VulkanPipelineStore] A packed file gives back every key and every byte") {
	LocalVector<Vector<uint8_t>> data;
	const Vector<uint8_t> file = make_file(data);
	LocalVector<VulkanPipelineStore::Entry> entries;
	REQUIRE(VulkanPipelineStore::unpack(file, entries));
	REQUIRE(entries.size() == 3);
	for (uint32_t i = 0; i < 3; i++) {
		CHECK(entries[i].key_size == 20 + i);
		CHECK(entries[i].key[0] == 0x40 + i);
		CHECK(entries[i].offset % 16 == 0);
		REQUIRE(entries[i].size == (uint64_t)data[i].size());
		CHECK(memcmp(file.ptr() + entries[i].offset, data[i].ptr(), data[i].size()) == 0);
	}
}

TEST_CASE("[VulkanPipelineStore] A damaged or shortened file is refused") {
	LocalVector<Vector<uint8_t>> data;
	const Vector<uint8_t> file = make_file(data);
	LocalVector<VulkanPipelineStore::Entry> entries;
	for (int64_t at = 0; at < file.size(); at += 37) {
		Vector<uint8_t> damaged = file;
		damaged.write[at] ^= 0x10;
		CHECK_FALSE(VulkanPipelineStore::unpack(damaged, entries));
		CHECK(entries.is_empty());
	}
	for (int64_t size = 0; size < file.size(); size += 61) {
		Vector<uint8_t> shortened = file;
		shortened.resize(size);
		CHECK_FALSE(VulkanPipelineStore::unpack(shortened, entries));
	}
}

} // namespace TestVulkanPipelineStore

#endif
