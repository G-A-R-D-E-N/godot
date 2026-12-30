/**************************************************************************/
/*  pipeline_cache_temps.h                                                */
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

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"

inline void remove_stale_pipeline_cache_temps(const String &p_cache_path, uint64_t p_now) {
	const uint64_t stale_seconds = 3600;
	const String base_dir = p_cache_path.get_base_dir();
	const String prefix = p_cache_path.get_file() + ".";
	Ref<DirAccess> dir = DirAccess::open(base_dir);
	if (dir.is_null()) {
		return;
	}
	for (const String &name : dir->get_files()) {
		if (!name.begins_with(prefix) || !name.ends_with(".tmp")) {
			continue;
		}
		const uint64_t modified = FileAccess::get_modified_time(base_dir.path_join(name));
		if (modified > 0 && p_now > modified && p_now - modified > stale_seconds) {
			dir->remove(name);
		}
	}
}

inline uint64_t pipeline_cache_size_limit(int64_t p_max_size_mb) {
	const uint64_t largest_loadable = (uint64_t)UINT32_MAX - 16ULL * 1024ULL * 1024ULL;
	return p_max_size_mb > 0 ? MIN((uint64_t)p_max_size_mb * 1024ULL * 1024ULL, largest_loadable) : largest_loadable;
}

inline uint64_t pipeline_cache_unsaved_growth(uint64_t p_size, uint64_t p_persisted_size, uint64_t p_submitted_size, bool p_closing) {
	const uint64_t covered_size = p_closing ? p_persisted_size : MAX(p_persisted_size, p_submitted_size);
	return p_size > covered_size ? p_size - covered_size : 0;
}

inline bool pipeline_cache_headroom_save_due(uint64_t p_growth, uint64_t p_covered_size, uint64_t p_limit) {
	return p_covered_size < p_limit && p_growth >= MAX((p_limit - p_covered_size) / 2, p_limit / 64);
}

inline bool replace_pipeline_cache_file(const String &p_cache_path, const Vector<uint8_t> &p_blob, uint64_t p_limit) {
	if ((uint64_t)p_blob.size() >= p_limit) {
		return false;
	}
	remove_stale_pipeline_cache_temps(p_cache_path, (uint64_t)OS::get_singleton()->get_unix_time());

	const String temp_path = p_cache_path + "." + itos(OS::get_singleton()->get_process_id()) + ".tmp";
	Ref<DirAccess> dir = DirAccess::create_for_path(temp_path);
	ERR_FAIL_COND_V(dir.is_null(), false);
	bool written = false;
	{
		Ref<FileAccess> f = FileAccess::open(temp_path, FileAccess::WRITE, nullptr);
		if (f.is_valid()) {
			written = f->store_buffer(p_blob);
			f->flush();
			written = written && f->get_error() == OK;
		}
	}
	if (!written || FileAccess::get_size(temp_path) != (int64_t)p_blob.size() || dir->rename(temp_path, p_cache_path) != OK) {
		dir->remove(temp_path);
		return false;
	}
	return true;
}
