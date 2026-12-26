/**************************************************************************/
/*  visbuf_tree_pack.cpp                                                  */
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

#include "visbuf_tree_pack.h"

using namespace RendererRD;

template <typename T>
bool VisbufTreePack::_read_index(uint64_t p_start, uint32_t p_count, LocalVector<T> &r_entries) {
	const uint64_t bytes = uint64_t(p_count) * sizeof(T);
	if (p_start > file->get_length() || bytes > file->get_length() - p_start) {
		return false;
	}
	r_entries.resize(p_count);
	file->seek(p_start);
	if (file->get_buffer(reinterpret_cast<uint8_t *>(r_entries.ptr()), bytes) != bytes) {
		r_entries.clear();
	}
	return !r_entries.is_empty();
}

bool VisbufTreePack::open(const String &p_path, const String &p_names_root) {
	entries.clear();
	step_entries.clear();
	names_root = p_names_root;
	file = FileAccess::open(p_path, FileAccess::READ);
	ERR_FAIL_COND_V_MSG(file.is_null(), false, vformat("Cannot open the cluster trees in '%s'.", p_path));
	const uint64_t length = file->get_length();
	bool readable = false;
	if (file->get_32() == VisbufTreeSteps::PACK_MAGIC) {
		VisbufStepsPackHead head = {};
		file->seek(0);
		readable = file->get_buffer(reinterpret_cast<uint8_t *>(&head), sizeof(head)) == sizeof(head) &&
				head.version == VisbufTreeSteps::VERSION && head.head_size == sizeof(head) && head.total_size == length &&
				_read_index(head.index_start, head.name_count, step_entries);
	} else {
		VisbufTreePackHead head = {};
		file->seek(0);
		readable = file->get_buffer(reinterpret_cast<uint8_t *>(&head), sizeof(head)) == sizeof(head) &&
				head.magic == VisbufTreeFile::PACK_MAGIC && head.version == VisbufTreeFile::VERSION && head.head_size == sizeof(head) && head.total_size == length &&
				_read_index(head.index_start, head.set_count, entries);
	}
	ERR_FAIL_COND_V_MSG(!readable, false, vformat("'%s' does not hold cluster trees of this version.", p_path));
	return true;
}

template <typename T, typename F>
const T *VisbufTreePack::_find(const LocalVector<T> &p_entries, const String &p_mesh_path, F p_find) const {
	if (p_entries.is_empty() || p_mesh_path.is_empty()) {
		return nullptr;
	}
	const T *found = p_find(p_entries.ptr(), p_entries.size(), p_mesh_path.md5_buffer().ptr());
	if (found == nullptr && !names_root.is_empty() && !p_mesh_path.begins_with(names_root)) {
		const int folder = p_mesh_path.find("/meshes/");
		if (folder >= 0) {
			found = p_find(p_entries.ptr(), p_entries.size(), (names_root + p_mesh_path.substr(folder)).md5_buffer().ptr());
		}
	}
	return found;
}

const VisbufTreePackEntry *VisbufTreePack::find(const String &p_mesh_path) const {
	return _find(entries, p_mesh_path, &VisbufTreeFile::find_set);
}

const VisbufStepsPackEntry *VisbufTreePack::find_steps(const String &p_mesh_path) const {
	return _find(step_entries, p_mesh_path, &VisbufTreeSteps::find_set);
}

bool VisbufTreePack::_read(uint64_t p_start, uint32_t p_size, LocalVector<uint8_t> &r_bytes) {
	r_bytes.resize(p_size);
	MutexLock lock(file_mutex);
	file->seek(p_start);
	ERR_FAIL_COND_V_MSG(file->get_buffer(r_bytes.ptr(), p_size) != p_size, false, "Cannot read a saved cluster tree.");
	return true;
}

bool VisbufTreePack::read_front(const VisbufStepsPackEntry &p_entry, LocalVector<uint8_t> &r_front, VisbufTreeSteps::View &r_view) {
	if (!_read(p_entry.front, p_entry.front_bytes, r_front)) {
		return false;
	}
	ERR_FAIL_COND_V_MSG(!VisbufTreeSteps::open_front(r_front.ptr(), r_front.size(), r_view) || r_view.head->back_bytes != p_entry.back_bytes, false, "A saved cluster tree is damaged.");
	return true;
}

bool VisbufTreePack::read_back(const VisbufStepsPackEntry &p_entry, const VisbufTreeSteps::View &p_view, uint32_t p_step, LocalVector<uint8_t> &r_back) {
	ERR_FAIL_COND_V(p_step >= p_view.head->step_count, false);
	return p_step == 0u || _read(p_entry.back, uint32_t(p_view.steps[p_step].start + p_view.steps[p_step].byte_count), r_back);
}

bool VisbufTreePack::read_block(const VisbufTreePackEntry &p_entry, uint32_t p_surface, LocalVector<uint8_t> &r_bytes, VisbufTreeFile::View &r_view) {
	if (!_read(p_entry.start, p_entry.size, r_bytes)) {
		return false;
	}
	LocalVector<VisbufTreeFile::View> blocks;
	ERR_FAIL_COND_V_MSG(!VisbufTreeFile::open_set(r_bytes.ptr(), p_entry.size, blocks), false, "A saved cluster tree is damaged.");
	for (const VisbufTreeFile::View &block : blocks) {
		if (block.head->mesh_surface == p_surface) {
			r_view = block;
			return true;
		}
	}
	return false;
}
