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

bool VisbufTreePack::open(const String &p_path, const String &p_names_root) {
	entries.clear();
	names_root = p_names_root;
	file = FileAccess::open(p_path, FileAccess::READ);
	ERR_FAIL_COND_V_MSG(file.is_null(), false, vformat("Cannot open the cluster trees in '%s'.", p_path));
	VisbufTreePackHead head = {};
	const uint64_t length = file->get_length();
	const bool readable = file->get_buffer(reinterpret_cast<uint8_t *>(&head), sizeof(head)) == sizeof(head) &&
			head.magic == VisbufTreeFile::PACK_MAGIC && head.version == VisbufTreeFile::VERSION && head.head_size == sizeof(head) &&
			head.total_size == length && head.index_start <= length &&
			uint64_t(head.set_count) * sizeof(VisbufTreePackEntry) <= length - head.index_start;
	ERR_FAIL_COND_V_MSG(!readable, false, vformat("'%s' does not hold cluster trees of this version.", p_path));
	entries.resize(head.set_count);
	file->seek(head.index_start);
	const uint64_t index_bytes = uint64_t(head.set_count) * sizeof(VisbufTreePackEntry);
	if (file->get_buffer(reinterpret_cast<uint8_t *>(entries.ptr()), index_bytes) != index_bytes) {
		entries.clear();
		ERR_FAIL_V_MSG(false, vformat("Cannot read the list of cluster trees in '%s'.", p_path));
	}
	return !entries.is_empty();
}

const VisbufTreePackEntry *VisbufTreePack::find(const String &p_mesh_path) const {
	if (entries.is_empty() || p_mesh_path.is_empty()) {
		return nullptr;
	}
	const VisbufTreePackEntry *found = VisbufTreeFile::find_set(entries.ptr(), entries.size(), p_mesh_path.md5_buffer().ptr());
	if (found == nullptr && !names_root.is_empty() && !p_mesh_path.begins_with(names_root)) {
		const int folder = p_mesh_path.find("/meshes/");
		if (folder >= 0) {
			found = VisbufTreeFile::find_set(entries.ptr(), entries.size(), (names_root + p_mesh_path.substr(folder)).md5_buffer().ptr());
		}
	}
	return found;
}

bool VisbufTreePack::read_block(const VisbufTreePackEntry &p_entry, uint32_t p_surface, LocalVector<uint8_t> &r_bytes, VisbufTreeFile::View &r_view) {
	r_bytes.resize(p_entry.size);
	{
		MutexLock lock(file_mutex);
		file->seek(p_entry.start);
		ERR_FAIL_COND_V_MSG(file->get_buffer(r_bytes.ptr(), p_entry.size) != p_entry.size, false, "Cannot read a saved cluster tree.");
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
