/**************************************************************************/
/*  vulkan_pipeline_store.h                                               */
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

#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/templates/safe_refcount.h"
#include "core/templates/vector.h"

#include <drivers/vulkan/godot_vulkan.h>

class VulkanPipelineStore {
public:
	struct Entry {
		uint8_t key[VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR] = {};
		uint32_t key_size = 0;
		uint32_t reserved = 0;
		uint64_t offset = 0;
		uint64_t size = 0;
	};

private:
	struct Header {
		uint32_t magic = 0x53504447;
		uint32_t version = 1;
		uint32_t count = 0;
		uint32_t hash = 0;
	};

	static constexpr uint32_t MAX_ENTRIES = 64;
	static constexpr uint64_t DATA_ALIGNMENT = 16;
	static constexpr const char *USED_FILE = "used";

	VkDevice device = VK_NULL_HANDLE;
	String folder;
	bool supported = false;
	VkPhysicalDeviceMaintenance5Features maintenance_features = {};
	VkPhysicalDevicePipelineBinaryFeaturesKHR binary_features = {};

	PFN_vkGetPipelineKeyKHR GetPipelineKeyKHR = nullptr;
	PFN_vkCreatePipelineBinariesKHR CreatePipelineBinariesKHR = nullptr;
	PFN_vkDestroyPipelineBinaryKHR DestroyPipelineBinaryKHR = nullptr;
	PFN_vkGetPipelineBinaryDataKHR GetPipelineBinaryDataKHR = nullptr;
	PFN_vkReleaseCapturedPipelineDataKHR ReleaseCapturedPipelineDataKHR = nullptr;

	SafeNumeric<uint64_t> read_count;
	SafeNumeric<uint64_t> read_bytes;
	SafeNumeric<uint64_t> read_usec;
	SafeNumeric<uint64_t> written_count;
	SafeNumeric<uint64_t> written_bytes;

	String _get_path(const void *p_create_info) const;
	bool _load(const String &p_path, LocalVector<VkPipelineBinaryKHR> &r_binaries);
	void _save(const String &p_path, VkPipeline p_pipeline, const VkAllocationCallbacks *p_allocator);
	void _free(const LocalVector<VkPipelineBinaryKHR> &p_binaries) const;

public:
	static bool is_wanted();
	static Vector<uint8_t> pack(LocalVector<Entry> &r_entries, const LocalVector<Vector<uint8_t>> &p_data);
	static bool unpack(const Vector<uint8_t> &p_file, LocalVector<Entry> &r_entries);
	static void remove_old_files(const String &p_folder, const String &p_key, uint64_t p_now);

	void probe(VkPhysicalDevice p_physical_device, PFN_vkGetPhysicalDeviceFeatures2 p_get_features2, bool p_extensions_enabled);
	void attach_device_create_pnext(void *&r_pnext);
	bool open(VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc_addr, const String &p_folder);
	void close();
	_FORCE_INLINE_ bool is_open() const { return device != VK_NULL_HANDLE; }

	template <typename CreateInfo, typename Create>
	VkResult create_pipeline(CreateInfo &r_create_info, const VkPipeline &p_pipeline, const VkAllocationCallbacks *p_allocator, Create p_create) {
		const String path = _get_path(&r_create_info);
		LocalVector<VkPipelineBinaryKHR> binaries;
		if (!path.is_empty() && _load(path, binaries)) {
			VkPipelineBinaryInfoKHR binary_info = {};
			binary_info.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_INFO_KHR;
			binary_info.pNext = r_create_info.pNext;
			binary_info.binaryCount = binaries.size();
			binary_info.pPipelineBinaries = binaries.ptr();
			r_create_info.pNext = &binary_info;
			const VkResult err = p_create(VK_NULL_HANDLE);
			r_create_info.pNext = binary_info.pNext;
			_free(binaries);
			if (err == VK_SUCCESS) {
				return err;
			}
		}
		if (path.is_empty()) {
			return p_create(VK_NULL_HANDLE);
		}

		VkPipelineCreateFlags2CreateInfo flags_info = {};
		flags_info.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_FLAGS_2_CREATE_INFO;
		flags_info.pNext = r_create_info.pNext;
		flags_info.flags = VkPipelineCreateFlags2(r_create_info.flags) | VK_PIPELINE_CREATE_2_CAPTURE_DATA_BIT_KHR;
		r_create_info.pNext = &flags_info;
		const VkResult err = p_create(VK_NULL_HANDLE);
		r_create_info.pNext = flags_info.pNext;
		if (err == VK_SUCCESS) {
			_save(path, p_pipeline, p_allocator);
		}
		return err;
	}
};
