/**************************************************************************/
/*  compat_io.cpp                                                         */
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

#include "compat_win_utf8.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"

#include <cstdio>
#include <filesystem>

namespace {

namespace fs = std::filesystem;

fs::path path_from_utf8(const String &p_str) {
	return fs::u8path(p_str.std_string());
}

} // namespace

// ---------- FileAccess ----------

Ref<FileAccess> FileAccess::open(const String &p_path, int p_mode_flags, Error *r_error) {
	const int rw = p_mode_flags & 7;
	FILE *f = nullptr;
#if defined(_WIN32)
	const wchar_t *mode = L"rb";
	if (rw == WRITE) {
		mode = L"wb";
	} else if (rw == READ_WRITE) {
		mode = L"r+b";
	} else if (rw == WRITE_READ) {
		mode = L"w+b";
	}
	f = _wfopen(GardenCompat::utf8_to_wide(p_path).c_str(), mode);
#else
	const char *mode = "rb";
	if (rw == WRITE) {
		mode = "wb";
	} else if (rw == READ_WRITE) {
		mode = "r+b";
	} else if (rw == WRITE_READ) {
		mode = "w+b";
	}
	f = std::fopen(p_path.std_string().c_str(), mode);
#endif
	if (f == nullptr) {
		if (r_error != nullptr) {
			*r_error = (rw == READ) ? ERR_FILE_NOT_FOUND : ERR_CANT_CREATE;
		}
		return Ref<FileAccess>();
	}
	Ref<FileAccess> out;
	out.instantiate();
	out->fp = f;
	out->last_error = OK;
	if (r_error != nullptr) {
		*r_error = OK;
	}
	return out;
}

bool FileAccess::exists(const String &p_path) {
	std::error_code ec;
	return fs::exists(path_from_utf8(p_path), ec) && !ec;
}

int64_t FileAccess::get_size(const String &p_path) {
	std::error_code ec;
	const uintmax_t sz = fs::file_size(path_from_utf8(p_path), ec);
	return ec ? -1 : static_cast<int64_t>(sz);
}

bool FileAccess::store_buffer(const uint8_t *p_src, uint64_t p_length) {
	if (fp == nullptr) {
		last_error = ERR_FILE_CANT_WRITE;
		return false;
	}
	if (p_length == 0) {
		return true;
	}
	if (std::fwrite(p_src, 1, static_cast<size_t>(p_length), fp) != static_cast<size_t>(p_length)) {
		last_error = ERR_FILE_CANT_WRITE;
		return false;
	}
	return true;
}

void FileAccess::seek(uint64_t p_position) {
	if (fp == nullptr) {
		last_error = ERR_FILE_CANT_WRITE;
		return;
	}
#if defined(_WIN32)
	if (_fseeki64(fp, static_cast<long long>(p_position), SEEK_SET) != 0) {
		last_error = ERR_FILE_CANT_WRITE;
	}
#else
	if (fseeko(fp, static_cast<off_t>(p_position), SEEK_SET) != 0) {
		last_error = ERR_FILE_CANT_WRITE;
	}
#endif
}

void FileAccess::flush() {
	if (fp != nullptr && std::fflush(fp) != 0) {
		last_error = ERR_FILE_CANT_WRITE;
	}
}

void FileAccess::close() {
	if (fp != nullptr) {
		if (std::fclose(fp) != 0 && last_error == OK) {
			last_error = ERR_FILE_CANT_WRITE;
		}
		fp = nullptr;
	}
}

FileAccess::~FileAccess() {
	close();
}

// ---------- DirAccess ----------

bool DirAccess::dir_exists_absolute(const String &p_dir) {
	std::error_code ec;
	return fs::is_directory(path_from_utf8(p_dir), ec) && !ec;
}

Error DirAccess::make_dir_recursive_absolute(const String &p_dir) {
	std::error_code ec;
	const fs::path p = path_from_utf8(p_dir);
	if (fs::is_directory(p, ec)) {
		return OK;
	}
	ec.clear();
	fs::create_directories(p, ec);
	return ec ? ERR_CANT_CREATE : OK;
}

Error DirAccess::rename_absolute(const String &p_from, const String &p_to) {
#if defined(_WIN32)
	const std::wstring from_w = GardenCompat::utf8_to_wide(p_from);
	const std::wstring to_w = GardenCompat::utf8_to_wide(p_to);
	if (!MoveFileExW(from_w.c_str(), to_w.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
		return FAILED;
	}
	return OK;
#else
	std::error_code ec;
	fs::rename(path_from_utf8(p_from), path_from_utf8(p_to), ec);
	return ec ? FAILED : OK;
#endif
}

Error DirAccess::remove_absolute(const String &p_path) {
	std::error_code ec;
	fs::remove(path_from_utf8(p_path), ec);
	return ec ? FAILED : OK;
}
