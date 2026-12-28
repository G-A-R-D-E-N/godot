/**************************************************************************/
/*  vulkan_pipeline_store.cpp                                             */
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

#include "drivers/vulkan/vulkan_pipeline_store.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/string/print_string.h"
#include "core/templates/hashfuncs.h"

bool VulkanPipelineStore::is_wanted() {
	return (bool)GLOBAL_GET("rendering/rendering_device/pipeline_cache/enable") && (bool)GLOBAL_GET("rendering/rendering_device/pipeline_cache/one_file_per_pipeline");
}

Vector<uint8_t> VulkanPipelineStore::pack(LocalVector<Entry> &r_entries, const LocalVector<Vector<uint8_t>> &p_data) {
	ERR_FAIL_COND_V(r_entries.is_empty() || r_entries.size() > MAX_ENTRIES || r_entries.size() != p_data.size(), Vector<uint8_t>());
	uint64_t end = sizeof(Header) + r_entries.size() * sizeof(Entry);
	for (uint32_t i = 0; i < r_entries.size(); i++) {
		r_entries[i].offset = Math::division_round_up(end, DATA_ALIGNMENT) * DATA_ALIGNMENT;
		r_entries[i].size = p_data[i].size();
		end = r_entries[i].offset + r_entries[i].size;
	}

	Vector<uint8_t> file;
	ERR_FAIL_COND_V(file.resize_initialized(end) != OK, Vector<uint8_t>());
	uint8_t *w = file.ptrw();
	memcpy(w + sizeof(Header), r_entries.ptr(), r_entries.size() * sizeof(Entry));
	for (uint32_t i = 0; i < r_entries.size(); i++) {
		if (r_entries[i].size > 0) {
			memcpy(w + r_entries[i].offset, p_data[i].ptr(), r_entries[i].size);
		}
	}
	Header header;
	header.count = r_entries.size();
	header.hash = hash_murmur3_buffer(w + sizeof(Header), end - sizeof(Header), header.count);
	memcpy(w, &header, sizeof(Header));
	return file;
}

bool VulkanPipelineStore::unpack(const Vector<uint8_t> &p_file, LocalVector<Entry> &r_entries) {
	r_entries.clear();
	const uint64_t size = p_file.size();
	if (size < sizeof(Header)) {
		return false;
	}
	const Header expected;
	Header header;
	memcpy(&header, p_file.ptr(), sizeof(Header));
	if (header.magic != expected.magic || header.version != expected.version || header.count == 0 || header.count > MAX_ENTRIES) {
		return false;
	}
	const uint64_t data_start = sizeof(Header) + header.count * sizeof(Entry);
	if (size < data_start || header.hash != hash_murmur3_buffer(p_file.ptr() + sizeof(Header), size - sizeof(Header), header.count)) {
		return false;
	}
	r_entries.resize(header.count);
	memcpy(r_entries.ptr(), p_file.ptr() + sizeof(Header), header.count * sizeof(Entry));
	for (const Entry &entry : r_entries) {
		if (entry.key_size > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR || entry.offset < data_start || entry.offset > size || entry.size > size - entry.offset) {
			r_entries.clear();
			return false;
		}
	}
	return true;
}

void VulkanPipelineStore::remove_old_files(const String &p_folder, const String &p_key, uint64_t p_now) {
	constexpr uint64_t LEFTOVER_AFTER_SECONDS = 3600;
	constexpr uint64_t UNUSED_AFTER_SECONDS = 30 * 24 * 3600;
	auto is_older_than = [&](const String &p_path, uint64_t p_seconds) {
		const uint64_t modified = FileAccess::get_modified_time(p_path);
		return modified > 0 && p_now > modified && p_now - modified > p_seconds;
	};
	for (const String &key : DirAccess::get_directories_at(p_folder)) {
		const String path = p_folder.path_join(key);
		const bool is_unused = key != p_key && is_older_than(path.path_join(USED_FILE), UNUSED_AFTER_SECONDS);
		bool is_empty = true;
		for (const String &name : DirAccess::get_files_at(path)) {
			if (name != USED_FILE && (is_unused || (name.ends_with(".tmp") && is_older_than(path.path_join(name), LEFTOVER_AFTER_SECONDS)))) {
				is_empty = DirAccess::remove_absolute(path.path_join(name)) == OK && is_empty;
			}
		}
		if (is_unused && is_empty) {
			DirAccess::remove_absolute(path.path_join(USED_FILE));
			DirAccess::remove_absolute(path);
		}
	}
}

void VulkanPipelineStore::probe(VkPhysicalDevice p_physical_device, PFN_vkGetPhysicalDeviceFeatures2 p_get_features2, bool p_extensions_enabled) {
	supported = false;
	if (!p_extensions_enabled || p_get_features2 == nullptr) {
		return;
	}
	maintenance_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_5_FEATURES;
	maintenance_features.pNext = nullptr;
	binary_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_BINARY_FEATURES_KHR;
	binary_features.pNext = &maintenance_features;
	VkPhysicalDeviceFeatures2 features = {};
	features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
	features.pNext = &binary_features;
	p_get_features2(p_physical_device, &features);
	supported = maintenance_features.maintenance5 && binary_features.pipelineBinaries;
}

void VulkanPipelineStore::attach_device_create_pnext(void *&r_pnext) {
	if (!supported) {
		return;
	}
	maintenance_features.pNext = r_pnext;
	binary_features.pNext = &maintenance_features;
	r_pnext = &binary_features;
}

bool VulkanPipelineStore::open(VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc_addr, const String &p_folder) {
	if (!supported || p_get_device_proc_addr == nullptr) {
		return false;
	}
	GetPipelineKeyKHR = (PFN_vkGetPipelineKeyKHR)p_get_device_proc_addr(p_device, "vkGetPipelineKeyKHR");
	CreatePipelineBinariesKHR = (PFN_vkCreatePipelineBinariesKHR)p_get_device_proc_addr(p_device, "vkCreatePipelineBinariesKHR");
	DestroyPipelineBinaryKHR = (PFN_vkDestroyPipelineBinaryKHR)p_get_device_proc_addr(p_device, "vkDestroyPipelineBinaryKHR");
	GetPipelineBinaryDataKHR = (PFN_vkGetPipelineBinaryDataKHR)p_get_device_proc_addr(p_device, "vkGetPipelineBinaryDataKHR");
	ReleaseCapturedPipelineDataKHR = (PFN_vkReleaseCapturedPipelineDataKHR)p_get_device_proc_addr(p_device, "vkReleaseCapturedPipelineDataKHR");
	if (GetPipelineKeyKHR == nullptr || CreatePipelineBinariesKHR == nullptr || DestroyPipelineBinaryKHR == nullptr || GetPipelineBinaryDataKHR == nullptr || ReleaseCapturedPipelineDataKHR == nullptr) {
		return false;
	}

	VkPipelineBinaryKeyKHR driver_key = {};
	driver_key.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR;
	if (GetPipelineKeyKHR(p_device, nullptr, &driver_key) != VK_SUCCESS || driver_key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return false;
	}
	const String key = String::hex_encode_buffer(driver_key.key, driver_key.keySize);
	folder = p_folder.path_join(key);
	if (DirAccess::make_dir_recursive_absolute(folder) != OK) {
		WARN_PRINT(vformat("Couldn't create the folder '%s' for compiled pipelines.", folder));
		return false;
	}
	const Ref<FileAccess> used = FileAccess::open(folder.path_join(USED_FILE), FileAccess::WRITE);
	if (used.is_valid()) {
		used->store_8(0);
	}
	remove_old_files(p_folder, key, (uint64_t)OS::get_singleton()->get_unix_time());
	device = p_device;
	return true;
}

void VulkanPipelineStore::close() {
	if (!is_open()) {
		return;
	}
	print_verbose(vformat("Pipeline store: %d pipelines read (%.1f MiB in %.1f ms), %d written (%.1f MiB).", (int64_t)read_count.get(), read_bytes.get() / 1048576.0, read_usec.get() / 1000.0, (int64_t)written_count.get(), written_bytes.get() / 1048576.0));
	device = VK_NULL_HANDLE;
}

String VulkanPipelineStore::_get_path(const void *p_create_info) const {
	VkPipelineCreateInfoKHR info = {};
	info.sType = VK_STRUCTURE_TYPE_PIPELINE_CREATE_INFO_KHR;
	info.pNext = const_cast<void *>(p_create_info);
	VkPipelineBinaryKeyKHR key = {};
	key.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR;
	if (GetPipelineKeyKHR(device, &info, &key) != VK_SUCCESS || key.keySize == 0 || key.keySize > VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR) {
		return String();
	}
	return folder.path_join(String::hex_encode_buffer(key.key, key.keySize) + ".bin");
}

bool VulkanPipelineStore::_load(const String &p_path, LocalVector<VkPipelineBinaryKHR> &r_binaries) {
	if (!FileAccess::exists(p_path)) {
		return false;
	}
	const uint64_t start_usec = OS::get_singleton()->get_ticks_usec();
	const Vector<uint8_t> file = FileAccess::get_file_as_bytes(p_path);
	LocalVector<Entry> entries;
	if (!unpack(file, entries)) {
		return false;
	}
	LocalVector<VkPipelineBinaryKeyKHR> keys;
	LocalVector<VkPipelineBinaryDataKHR> data;
	keys.resize(entries.size());
	data.resize(entries.size());
	r_binaries.resize(entries.size());
	for (uint32_t i = 0; i < entries.size(); i++) {
		keys[i] = {};
		keys[i].sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR;
		keys[i].keySize = entries[i].key_size;
		memcpy(keys[i].key, entries[i].key, entries[i].key_size);
		data[i].dataSize = entries[i].size;
		data[i].pData = const_cast<uint8_t *>(file.ptr() + entries[i].offset);
		r_binaries[i] = VK_NULL_HANDLE;
	}
	VkPipelineBinaryKeysAndDataKHR keys_and_data = {};
	keys_and_data.binaryCount = entries.size();
	keys_and_data.pPipelineBinaryKeys = keys.ptr();
	keys_and_data.pPipelineBinaryData = data.ptr();
	VkPipelineBinaryCreateInfoKHR create_info = {};
	create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR;
	create_info.pKeysAndDataInfo = &keys_and_data;
	VkPipelineBinaryHandlesInfoKHR handles = {};
	handles.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR;
	handles.pipelineBinaryCount = r_binaries.size();
	handles.pPipelineBinaries = r_binaries.ptr();
	if (CreatePipelineBinariesKHR(device, &create_info, nullptr, &handles) != VK_SUCCESS) {
		_free(r_binaries);
		r_binaries.clear();
		return false;
	}
	read_count.increment();
	read_bytes.add(file.size());
	read_usec.add(OS::get_singleton()->get_ticks_usec() - start_usec);
	return true;
}

void VulkanPipelineStore::_save(const String &p_path, VkPipeline p_pipeline, const VkAllocationCallbacks *p_allocator) {
	VkPipelineBinaryCreateInfoKHR create_info = {};
	create_info.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR;
	create_info.pipeline = p_pipeline;
	VkPipelineBinaryHandlesInfoKHR handles = {};
	handles.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR;
	LocalVector<VkPipelineBinaryKHR> binaries;
	VkResult err = CreatePipelineBinariesKHR(device, &create_info, nullptr, &handles);
	if (err == VK_SUCCESS && handles.pipelineBinaryCount > 0) {
		binaries.resize_initialized(handles.pipelineBinaryCount);
		handles.pPipelineBinaries = binaries.ptr();
		err = CreatePipelineBinariesKHR(device, &create_info, nullptr, &handles);
	}

	LocalVector<Entry> entries;
	LocalVector<Vector<uint8_t>> data;
	entries.resize(binaries.size());
	data.resize(binaries.size());
	for (uint32_t i = 0; i < binaries.size() && err == VK_SUCCESS; i++) {
		VkPipelineBinaryDataInfoKHR data_info = {};
		data_info.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_DATA_INFO_KHR;
		data_info.pipelineBinary = binaries[i];
		VkPipelineBinaryKeyKHR key = {};
		key.sType = VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR;
		size_t size = 0;
		err = GetPipelineBinaryDataKHR(device, &data_info, &key, &size, nullptr);
		if (err != VK_SUCCESS) {
			break;
		}
		data[i].resize(size);
		err = GetPipelineBinaryDataKHR(device, &data_info, &key, &size, data[i].ptrw());
		entries[i].key_size = MIN(key.keySize, VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR);
		memcpy(entries[i].key, key.key, entries[i].key_size);
	}
	_free(binaries);
	VkReleaseCapturedPipelineDataInfoKHR release_info = {};
	release_info.sType = VK_STRUCTURE_TYPE_RELEASE_CAPTURED_PIPELINE_DATA_INFO_KHR;
	release_info.pipeline = p_pipeline;
	ReleaseCapturedPipelineDataKHR(device, &release_info, p_allocator);
	const Vector<uint8_t> file = err == VK_SUCCESS && !entries.is_empty() ? pack(entries, data) : Vector<uint8_t>();
	if (file.is_empty()) {
		WARN_PRINT_ONCE(vformat("The Vulkan driver doesn't give out the data of a compiled pipeline (VkResult error %d). It is compiled again at the next start.", err));
		return;
	}

	const String temp_path = vformat("%s.%d.%d.tmp", p_path, OS::get_singleton()->get_process_id(), (int64_t)Thread::get_caller_id());
	bool written = false;
	{
		Ref<FileAccess> f = FileAccess::open(temp_path, FileAccess::WRITE);
		written = f.is_valid() && f->store_buffer(file) && f->get_error() == OK;
	}
	Ref<DirAccess> dir = DirAccess::create_for_path(temp_path);
	if (!written || dir.is_null() || FileAccess::get_size(temp_path) != (int64_t)file.size() || dir->rename(temp_path, p_path) != OK) {
		if (dir.is_valid()) {
			dir->remove(temp_path);
		}
		if (!FileAccess::exists(p_path)) {
			WARN_PRINT_ONCE(vformat("Couldn't save a compiled pipeline to '%s'. It is compiled again at the next start.", p_path));
		}
		return;
	}
	written_count.increment();
	written_bytes.add(file.size());
}

void VulkanPipelineStore::_free(const LocalVector<VkPipelineBinaryKHR> &p_binaries) const {
	for (VkPipelineBinaryKHR binary : p_binaries) {
		if (binary != VK_NULL_HANDLE) {
			DestroyPipelineBinaryKHR(device, binary, nullptr);
		}
	}
}
