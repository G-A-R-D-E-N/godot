/**************************************************************************/
/*  baker_loose_cache.cpp                                                 */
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

#include "baker_loose_cache.h"

#include "baker_radicle_abi.h"
#include "garden_texture_baker.h"

#include "core/os/mutex.h"
#include "core/templates/hash_map.h"

#include <memory>
#include <utility>

namespace GardenBaker {
namespace {

// Radicle assets handle over loose roots only (no archives). A session is not shared across threads.
// abi_owner MUST stay declared before assets so assets.reset() runs before the shared ABI/DLL ref drops.
struct LooseCacheSession {
	Mutex mutex;
	std::shared_ptr<const RadicleAbi> abi_owner;
	RadicleAssetsGuard assets;
	HashMap<String, String> path_cache;
};

using SessionMap = HashMap<int64_t, std::shared_ptr<LooseCacheSession>>;

struct SessionRegistry {
	Mutex mutex;
	int64_t next_session_id = 1;
	SessionMap sessions;
};

SessionRegistry &get_session_registry() {
	static SessionRegistry registry;
	return registry;
}

} // namespace

String normalize_loose_rel(const String &p_raw) {
	String norm = p_raw.strip_edges().replace("\\", "/");
	while (norm.begins_with("/")) {
		norm = norm.substr(1);
	}
	while (norm.ends_with("/")) {
		norm = norm.substr(0, norm.length() - 1);
	}
	if (norm.length() >= 5 && norm.substr(0, 5).to_lower() == "data/") {
		norm = norm.substr(5);
		while (norm.begins_with("/")) {
			norm = norm.substr(1);
		}
	}
	return norm;
}

String locate_loose_with_cache(HashMap<String, String> &r_cache, const String &p_raw, const std::function<String(const String &)> &p_locate) {
	const String norm = normalize_loose_rel(p_raw);
	if (norm.is_empty() || norm.contains(":")) {
		return String();
	}
	const String cache_key = norm.to_lower();
	if (const String *hit = r_cache.getptr(cache_key)) {
		return *hit;
	}
	const String resolved = p_locate(cache_key);
	r_cache.insert(cache_key, resolved);
	return resolved;
}

namespace {

String locate_single_key(LooseCacheSession &r_session, const String &p_raw) {
	const RadicleAbi *abi = r_session.assets.abi;
	radicle_assets *assets = r_session.assets.ptr;
	return locate_loose_with_cache(r_session.path_cache, p_raw, [abi, assets](const String &p_key) -> String {
		const CharString utf8 = p_key.utf8();
		uint8_t *host_path = nullptr;
		size_t host_path_size = 0;
		uint64_t file_size = 0;
		int64_t modified = 0;
		const RadicleStatus status = abi->fn_assets_locate_loose(assets, utf8.get_data(), &host_path, &host_path_size, &file_size, &modified);
		if (status != RADICLE_STATUS_OK || host_path == nullptr) {
			return String();
		}
		RadicleBytesGuard free_guard(abi, host_path);
		return String::utf8(reinterpret_cast<const char *>(host_path), static_cast<int>(host_path_size));
	});
}

} // namespace

int64_t open_loose_cache_session(const String &p_radicle_lib_path, const PackedStringArray &p_roots) {
	std::shared_ptr<const RadicleAbi> abi;
	String error;
	if (!acquire_radicle_abi(p_radicle_lib_path, abi, error)) {
		ERR_PRINT(vformat("loose cache: %s", error));
		return 0;
	}

	PackedStringArray roots;
	for (int i = 0; i < p_roots.size(); i++) {
		const String root = p_roots[i].strip_edges();
		if (!root.is_empty()) {
			roots.push_back(root);
		}
	}
	const RadicleUtf8Array root_arr(roots);
	radicle_assets *assets = nullptr;
	const RadicleStatus open_status = abi->fn_assets_open_roots(root_arr.data(), root_arr.size(), nullptr, 0, &assets);
	if (open_status != RADICLE_STATUS_OK) {
		ERR_PRINT(vformat("loose cache: radicle asset open failed: %s", abi->last_error_string(open_status)));
		return 0;
	}

	auto session = std::make_shared<LooseCacheSession>();
	session->assets.abi = abi.get();
	session->abi_owner = std::move(abi);
	session->assets.reset(assets);

	SessionRegistry &registry = get_session_registry();
	MutexLock lock(registry.mutex);
	const int64_t id = registry.next_session_id++;
	registry.sessions.insert(id, session);
	return id;
}

String locate_loose_cached(int64_t p_session_id, const PackedStringArray &p_rel_paths) {
	std::shared_ptr<LooseCacheSession> session;
	{
		SessionRegistry &registry = get_session_registry();
		MutexLock lock(registry.mutex);
		auto *found = registry.sessions.getptr(p_session_id);
		if (!found) {
			return String();
		}
		session = *found;
	}
	MutexLock session_lock(session->mutex);
	for (int i = 0; i < p_rel_paths.size(); i++) {
		const String hit = locate_single_key(*session, p_rel_paths[i]);
		if (!hit.is_empty()) {
			return hit;
		}
	}
	return String();
}

void close_loose_cache_session(int64_t p_session_id) {
	std::shared_ptr<LooseCacheSession> to_destroy;
	{
		SessionRegistry &registry = get_session_registry();
		MutexLock lock(registry.mutex);
		auto *found = registry.sessions.getptr(p_session_id);
		if (!found) {
			return;
		}
		to_destroy = std::move(*found);
		registry.sessions.erase(p_session_id);
	}
}

void clear_loose_cache_sessions() {
	SessionMap to_destroy;
	{
		SessionRegistry &registry = get_session_registry();
		MutexLock lock(registry.mutex);
		if (registry.sessions.is_empty()) {
			return;
		}
		to_destroy = std::move(registry.sessions);
	}
	// Destroy sessions and free the backing table outside the mutex.
}

} // namespace GardenBaker

int64_t GardenTextureBaker::open_loose_cache_session(const String &p_radicle_lib_path, const PackedStringArray &p_roots) {
	return GardenBaker::open_loose_cache_session(p_radicle_lib_path, p_roots);
}

String GardenTextureBaker::locate_loose_cached(int64_t p_session_id, const PackedStringArray &p_rel_paths) {
	return GardenBaker::locate_loose_cached(p_session_id, p_rel_paths);
}

void GardenTextureBaker::close_loose_cache_session(int64_t p_session_id) {
	GardenBaker::close_loose_cache_session(p_session_id);
}
