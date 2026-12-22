/**************************************************************************/
/*  compat_os.cpp                                                         */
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
#include "core/io/file_access.h"
#include "core/os/os.h"

#include <chrono>
#include <cstring>
#include <string>

#if !defined(_WIN32)
#include <dlfcn.h>
#include <unistd.h>
#endif

OS *OS::get_singleton() {
	static OS instance;
	return &instance;
}

int OS::get_process_id() const {
#if defined(_WIN32)
	return static_cast<int>(GetCurrentProcessId());
#else
	return static_cast<int>(getpid());
#endif
}

uint64_t OS::get_ticks_usec() const {
	static const auto start = std::chrono::steady_clock::now();
	const auto now = std::chrono::steady_clock::now();
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now - start).count());
}

uint64_t OS::get_ticks_msec() const {
	return get_ticks_usec() / 1000ULL;
}

Error OS::open_dynamic_library(const String &p_path, void *&r_library_handle, GDExtensionData *p_data) {
	r_library_handle = nullptr;
#if defined(_WIN32)
	const std::wstring wpath = GardenCompat::utf8_to_wide(p_path);
	if (wpath.empty()) {
		return ERR_CANT_OPEN;
	}
	HMODULE mod = nullptr;
	if (p_data != nullptr && p_data->also_set_library_path) {
		const DWORD needed = GetFullPathNameW(wpath.c_str(), 0, nullptr, nullptr);
		if (needed == 0) {
			return ERR_CANT_OPEN;
		}
		std::wstring full_path(static_cast<size_t>(needed), L'\0');
		const DWORD written = GetFullPathNameW(wpath.c_str(), needed, full_path.data(), nullptr);
		if (written == 0 || written >= needed) {
			return ERR_CANT_OPEN;
		}
		full_path.resize(static_cast<size_t>(written));
		mod = LoadLibraryExW(full_path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
	} else {
		mod = LoadLibraryW(wpath.c_str());
	}
	if (mod == nullptr) {
		return ERR_CANT_OPEN;
	}
	r_library_handle = static_cast<void *>(mod);
	return OK;
#else
	(void)p_data;
	std::string path = p_path.std_string();
	if (!path.empty() && path[0] != '/' && path.find('/') == std::string::npos && FileAccess::exists(p_path)) {
		// dlopen searches library paths when given a bare filename; restore "./" so relative files resolve from cwd.
		path.insert(0, "./");
	}
	void *handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
	if (handle == nullptr) {
		return ERR_CANT_OPEN;
	}
	r_library_handle = handle;
	return OK;
#endif
}

Error OS::close_dynamic_library(void *p_library_handle) {
	if (p_library_handle == nullptr) {
		return OK;
	}
#if defined(_WIN32)
	FreeLibrary(static_cast<HMODULE>(p_library_handle));
#else
	dlclose(p_library_handle);
#endif
	return OK;
}

Error OS::get_dynamic_library_symbol_handle(void *p_library_handle, const String &p_name, void *&r_symbol_handle, bool p_optional) {
	(void)p_optional;
	r_symbol_handle = nullptr;
	if (p_library_handle == nullptr) {
		return ERR_INVALID_PARAMETER;
	}
#if defined(_WIN32)
	FARPROC sym = GetProcAddress(static_cast<HMODULE>(p_library_handle), p_name.std_string().c_str());
	if (sym == nullptr) {
		return ERR_DOES_NOT_EXIST;
	}
	static_assert(sizeof(FARPROC) == sizeof(void *), "function pointer size mismatch");
	std::memcpy(&r_symbol_handle, &sym, sizeof(void *));
	return OK;
#else
	void *sym = dlsym(p_library_handle, p_name.std_string().c_str());
	if (sym == nullptr) {
		return ERR_DOES_NOT_EXIST;
	}
	r_symbol_handle = sym;
	return OK;
#endif
}
