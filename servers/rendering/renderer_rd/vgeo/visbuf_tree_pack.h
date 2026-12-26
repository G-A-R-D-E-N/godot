/**************************************************************************/
/*  visbuf_tree_pack.h                                                    */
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

#include "core/io/file_access.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_tree_file.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_tree_steps.h"

namespace RendererRD {

class VisbufTreePack {
	Ref<FileAccess> file;
	Mutex file_mutex;
	LocalVector<VisbufTreePackEntry> entries;
	LocalVector<VisbufStepsPackEntry> step_entries;
	String names_root;

	template <typename T, typename F>
	const T *_find(const LocalVector<T> &p_entries, const String &p_mesh_path, F p_find) const;
	template <typename T>
	bool _read_index(uint64_t p_start, uint32_t p_count, LocalVector<T> &r_entries);
	bool _read(uint64_t p_start, uint32_t p_size, LocalVector<uint8_t> &r_bytes);

public:
	bool open(const String &p_path, const String &p_names_root);
	uint32_t get_set_count() const { return entries.size() + step_entries.size(); }
	bool has_steps() const { return !step_entries.is_empty(); }
	const VisbufTreePackEntry *find(const String &p_mesh_path) const;
	bool read_block(const VisbufTreePackEntry &p_entry, uint32_t p_surface, LocalVector<uint8_t> &r_bytes, VisbufTreeFile::View &r_view);

	const VisbufStepsPackEntry *find_steps(const String &p_mesh_path) const;
	bool read_front(const VisbufStepsPackEntry &p_entry, LocalVector<uint8_t> &r_front, VisbufTreeSteps::View &r_view);
	bool read_back(const VisbufStepsPackEntry &p_entry, const VisbufTreeSteps::View &p_view, uint32_t p_step, LocalVector<uint8_t> &r_back);
};

} // namespace RendererRD
