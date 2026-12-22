/**************************************************************************/
/*  baker_radicle_abi.cpp                                                 */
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

#include "baker_radicle_abi.h"

#include "core/os/mutex.h"
#include "core/os/os.h"

#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>

namespace GardenBaker {

namespace {

struct CachedRadicleLibrary {
	void *handle = nullptr;
	RadicleAbi abi;

	~CachedRadicleLibrary() {
		if (handle != nullptr) {
			OS *os = OS::get_singleton();
			if (os != nullptr) {
				os->close_dynamic_library(handle);
			}
			handle = nullptr;
		}
	}
};

struct RadicleAbiCache {
	Mutex mutex;
	std::unordered_map<std::string, std::shared_ptr<CachedRadicleLibrary>> libs;
};

RadicleAbiCache &get_abi_cache() {
	static RadicleAbiCache cache;
	return cache;
}

template <typename FnPtr>
bool load_sym(OS *p_os, void *p_handle, const char *p_name, FnPtr &r_fn, String &r_error) {
	void *sym = nullptr;
	const Error err = p_os->get_dynamic_library_symbol_handle(p_handle, String(p_name), sym, true);
	if (err != OK || sym == nullptr) {
		r_error = vformat("radicle symbol '%s' missing", p_name);
		return false;
	}
	static_assert(sizeof(FnPtr) == sizeof(void *), "function pointer size mismatch");
	std::memcpy(&r_fn, &sym, sizeof(FnPtr));
	return true;
}

bool load_core_and_mesh_syms(OS *p_os, void *p_handle, RadicleAbi &r_abi, String &r_error) {
	return load_sym(p_os, p_handle, "radicle_abi_version", r_abi.fn_abi_version, r_error) &&
			load_sym(p_os, p_handle, "radicle_abi_major", r_abi.fn_abi_major, r_error) &&
			load_sym(p_os, p_handle, "radicle_abi_minor", r_abi.fn_abi_minor, r_error) &&
			load_sym(p_os, p_handle, "radicle_last_error", r_abi.fn_last_error, r_error) &&
			load_sym(p_os, p_handle, "radicle_free_bytes", r_abi.fn_free_bytes, r_error) &&
			load_sym(p_os, p_handle, "radicle_free_floats", r_abi.fn_free_floats, r_error) &&
			load_sym(p_os, p_handle, "radicle_free_triangles", r_abi.fn_free_triangles, r_error) &&
			load_sym(p_os, p_handle, "radicle_free_node_refs", r_abi.fn_free_node_refs, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_read", r_abi.fn_nif_read, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_destroy", r_abi.fn_nif_destroy, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_mesh_read", r_abi.fn_nif_mesh_read, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_mesh_free", r_abi.fn_nif_mesh_free, r_error);
}

bool load_skin_syms(OS *p_os, void *p_handle, RadicleAbi &r_abi, String &r_error) {
	return load_sym(p_os, p_handle, "radicle_nif_node_count", r_abi.fn_nif_node_count, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_node_name", r_abi.fn_nif_node_name, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_node_parent", r_abi.fn_nif_node_parent, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_node_transform", r_abi.fn_nif_node_transform, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_shape_count", r_abi.fn_nif_shape_count, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_shape_name", r_abi.fn_nif_shape_name, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_shape_vertex_count", r_abi.fn_nif_shape_vertex_count, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_shape_triangles", r_abi.fn_nif_shape_triangles, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_shape_weights", r_abi.fn_nif_shape_weights, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_shape_bone_indices", r_abi.fn_nif_shape_bone_indices, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_shape_bone_count", r_abi.fn_nif_shape_bone_count, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_shape_bone_name", r_abi.fn_nif_shape_bone_name, r_error) &&
			load_sym(p_os, p_handle, "radicle_nif_shape_bone_transform", r_abi.fn_nif_shape_bone_transform, r_error);
}

bool load_collision_syms(OS *p_os, void *p_handle, RadicleAbi &r_abi, String &r_error) {
	return load_sym(p_os, p_handle, "radicle_nif_collision_plain", r_abi.fn_nif_collision_plain, r_error) &&
			load_sym(p_os, p_handle, "radicle_collision_plain_destroy", r_abi.fn_collision_plain_destroy, r_error) &&
			load_sym(p_os, p_handle, "radicle_collision_plain_body_count", r_abi.fn_collision_plain_body_count, r_error) &&
			load_sym(p_os, p_handle, "radicle_collision_plain_read_body", r_abi.fn_collision_plain_read_body, r_error) &&
			load_sym(p_os, p_handle, "radicle_collision_plain_body_owner", r_abi.fn_collision_plain_body_owner, r_error) &&
			load_sym(p_os, p_handle, "radicle_collision_plain_shape_count", r_abi.fn_collision_plain_shape_count, r_error) &&
			load_sym(p_os, p_handle, "radicle_collision_plain_read_shape", r_abi.fn_collision_plain_read_shape, r_error) &&
			load_sym(p_os, p_handle, "radicle_collision_plain_shape_points", r_abi.fn_collision_plain_shape_points, r_error) &&
			load_sym(p_os, p_handle, "radicle_collision_plain_shape_indices", r_abi.fn_collision_plain_shape_indices, r_error) &&
			load_sym(p_os, p_handle, "radicle_collision_plain_counts", r_abi.fn_collision_plain_counts, r_error);
}

// Minimum Radicle ABI minor for these exports is UNVERIFIED; the pinned 7.781 has them all.
bool load_asset_syms(OS *p_os, void *p_handle, RadicleAbi &r_abi, String &r_error) {
	return load_sym(p_os, p_handle, "radicle_ba2_open", r_abi.fn_ba2_open, r_error) &&
			load_sym(p_os, p_handle, "radicle_ba2_close", r_abi.fn_ba2_close, r_error) &&
			load_sym(p_os, p_handle, "radicle_ba2_get_info", r_abi.fn_ba2_get_info, r_error) &&
			load_sym(p_os, p_handle, "radicle_assets_open_roots", r_abi.fn_assets_open_roots, r_error) &&
			load_sym(p_os, p_handle, "radicle_assets_destroy", r_abi.fn_assets_destroy, r_error) &&
			load_sym(p_os, p_handle, "radicle_assets_locate_loose", r_abi.fn_assets_locate_loose, r_error) &&
			load_sym(p_os, p_handle, "radicle_assets_list", r_abi.fn_assets_list, r_error) &&
			load_sym(p_os, p_handle, "radicle_asset_list_count", r_abi.fn_asset_list_count, r_error) &&
			load_sym(p_os, p_handle, "radicle_asset_list_get", r_abi.fn_asset_list_get, r_error) &&
			load_sym(p_os, p_handle, "radicle_asset_list_destroy", r_abi.fn_asset_list_destroy, r_error) &&
			load_sym(p_os, p_handle, "radicle_asset_list_read", r_abi.fn_asset_list_read, r_error) &&
			load_sym(p_os, p_handle, "radicle_audio_decode_sound", r_abi.fn_audio_decode_sound, r_error);
}

bool load_cell_view_syms(OS *p_os, void *p_handle, RadicleAbi &r_abi) {
	String ignored;
	r_abi.has_cell_view = load_sym(p_os, p_handle, "radicle_env_find_cell_at_grid", r_abi.fn_env_find_cell_at_grid, ignored) &&
			load_sym(p_os, p_handle, "radicle_env_cell_view", r_abi.fn_env_cell_view, ignored) &&
			load_sym(p_os, p_handle, "radicle_cell_view_reference_count", r_abi.fn_cell_view_reference_count, ignored) &&
			load_sym(p_os, p_handle, "radicle_cell_view_reference", r_abi.fn_cell_view_reference, ignored) &&
			load_sym(p_os, p_handle, "radicle_cell_view_free", r_abi.fn_cell_view_free, ignored);
	return r_abi.has_cell_view;
}

bool verify_abi_version(RadicleAbi &r_abi, String &r_error) {
	r_abi.abi_major = r_abi.fn_abi_major();
	r_abi.abi_minor = r_abi.fn_abi_minor();
	r_abi.abi_version = r_abi.fn_abi_version();
	if (r_abi.abi_major != RADICLE_EXPECTED_ABI_MAJOR) {
		r_error = vformat("radicle ABI major mismatch: expected %d, got %d (v%d.%d)",
				static_cast<int>(RADICLE_EXPECTED_ABI_MAJOR),
				static_cast<int>(r_abi.abi_major),
				static_cast<int>(r_abi.abi_major),
				static_cast<int>(r_abi.abi_minor));
		return false;
	}
	return true;
}

} // namespace

bool acquire_radicle_abi(const String &p_lib_path, std::shared_ptr<const RadicleAbi> &r_abi, String &r_error) {
	r_abi.reset();
	if (p_lib_path.is_empty()) {
		r_error = "radicle_lib_path is empty";
		return false;
	}
	OS *os = OS::get_singleton();
	if (os == nullptr) {
		r_error = "OS singleton unavailable";
		return false;
	}

	const String norm_path = p_lib_path.simplify_path();
	const CharString utf8 = norm_path.utf8();
	const std::string key(utf8.get_data(), static_cast<size_t>(utf8.length()));

	RadicleAbiCache &cache = get_abi_cache();
	MutexLock lock(cache.mutex);
	auto it = cache.libs.find(key);
	if (it != cache.libs.end()) {
		r_abi = std::shared_ptr<const RadicleAbi>(it->second, &it->second->abi);
		return true;
	}

	void *handle = nullptr;
	OS::GDExtensionData data;
	data.also_set_library_path = true;
	const Error open_err = os->open_dynamic_library(norm_path, handle, &data);
	if (open_err != OK || handle == nullptr) {
		r_error = vformat("could not open radicle library '%s' (err %d)", norm_path, static_cast<int>(open_err));
		return false;
	}

	auto entry = std::make_shared<CachedRadicleLibrary>();
	entry->handle = handle;
	const bool ok = load_core_and_mesh_syms(os, handle, entry->abi, r_error) &&
			load_skin_syms(os, handle, entry->abi, r_error) &&
			load_collision_syms(os, handle, entry->abi, r_error) &&
			load_asset_syms(os, handle, entry->abi, r_error) &&
			verify_abi_version(entry->abi, r_error);
	if (ok) {
		load_cell_view_syms(os, handle, entry->abi);
	}
	if (!ok) {
		return false;
	}

	r_abi = std::shared_ptr<const RadicleAbi>(entry, &entry->abi);
	cache.libs.emplace(key, std::move(entry));
	return true;
}

bool acquire_radicle_abi(const String &p_lib_path, const RadicleAbi *&r_abi, String &r_error) {
	std::shared_ptr<const RadicleAbi> shared_abi;
	if (!acquire_radicle_abi(p_lib_path, shared_abi, r_error)) {
		r_abi = nullptr;
		return false;
	}
	r_abi = shared_abi.get();
	return true;
}

} // namespace GardenBaker
