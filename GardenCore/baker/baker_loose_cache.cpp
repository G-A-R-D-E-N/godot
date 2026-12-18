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

#include "garden_texture_baker.h"

#include "core/io/dir_access.h"
#include "core/os/mutex.h"
#include "core/templates/hash_map.h"
#include "core/templates/vector.h"

#include <memory>

namespace GardenBaker {
namespace {

struct DirListing {
	bool exists = false;
	HashMap<String, Vector<String>> dirs;
	HashMap<String, Vector<String>> files;
};

struct LooseCacheSession {
	Mutex mutex;
	Vector<String> roots;
	HashMap<String, DirListing> dir_cache;
	HashMap<String, String> path_cache;
};

Mutex g_sessions_mutex;
int64_t g_next_session_id = 1;
HashMap<int64_t, std::shared_ptr<LooseCacheSession>> g_sessions;

String normalize_rel(const String &p_raw) {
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

void insert_sorted_unique(HashMap<String, Vector<String>> &r_map, const String &p_folded, const String &p_exact) {
	Vector<String> &list = r_map[p_folded];
	if (!list.has(p_exact)) {
		list.push_back(p_exact);
		list.sort();
	}
}

const DirListing &get_dir_listing(LooseCacheSession &r_session, const String &p_dir_path) {
	if (DirListing *hit = r_session.dir_cache.getptr(p_dir_path)) {
		return *hit;
	}
	DirListing listing;
	Ref<DirAccess> da = DirAccess::open(p_dir_path);
	if (da.is_valid()) {
		listing.exists = true;
		da->set_include_hidden(true);
		da->set_include_navigational(false);
		if (da->list_dir_begin() == OK) {
			String name = da->get_next();
			while (!name.is_empty()) {
				const String folded = name.to_lower();
				if (da->current_is_dir()) {
					insert_sorted_unique(listing.dirs, folded, name);
				} else {
					insert_sorted_unique(listing.files, folded, name);
				}
				name = da->get_next();
			}
			da->list_dir_end();
		}
	}
	r_session.dir_cache.insert(p_dir_path, listing);
	return *r_session.dir_cache.getptr(p_dir_path);
}

String locate_in_dir(LooseCacheSession &r_session, const String &p_dir, const PackedStringArray &p_parts, int p_index) {
	if (p_index >= p_parts.size()) {
		return String();
	}
	const String &seg = p_parts[p_index];
	if (seg.is_empty() || seg == "." || seg == "..") {
		return String();
	}
	const DirListing &listing = get_dir_listing(r_session, p_dir);
	if (!listing.exists) {
		return String();
	}
	const String folded = seg.to_lower();
	const bool last = (p_index == p_parts.size() - 1);
	if (last) {
		const Vector<String> *file_hits = listing.files.getptr(folded);
		if (!file_hits || file_hits->is_empty()) {
			return String();
		}
		if (file_hits->has(seg)) {
			return p_dir.path_join(seg);
		}
		return p_dir.path_join((*file_hits)[0]);
	}
	const Vector<String> *dir_hits = listing.dirs.getptr(folded);
	if (!dir_hits || dir_hits->is_empty()) {
		return String();
	}
	if (dir_hits->has(seg)) {
		const String found = locate_in_dir(r_session, p_dir.path_join(seg), p_parts, p_index + 1);
		if (!found.is_empty()) {
			return found;
		}
	}
	for (int i = 0; i < dir_hits->size(); i++) {
		const String &candidate = (*dir_hits)[i];
		if (candidate == seg) {
			continue;
		}
		const String found = locate_in_dir(r_session, p_dir.path_join(candidate), p_parts, p_index + 1);
		if (!found.is_empty()) {
			return found;
		}
	}
	return String();
}

String locate_single_key(LooseCacheSession &r_session, const String &p_raw) {
	const String norm = normalize_rel(p_raw);
	if (norm.is_empty() || norm.contains(":")) {
		return String();
	}
	const String cache_key = norm.to_lower();
	if (const String *hit = r_session.path_cache.getptr(cache_key)) {
		return *hit;
	}
	const PackedStringArray parts = cache_key.split("/", false);
	String resolved;
	for (int r = 0; r < r_session.roots.size(); r++) {
		resolved = locate_in_dir(r_session, r_session.roots[r], parts, 0);
		if (!resolved.is_empty()) {
			break;
		}
	}
	r_session.path_cache.insert(cache_key, resolved);
	return resolved;
}

} // namespace

int64_t open_loose_cache_session(const PackedStringArray &p_roots) {
	auto session = std::make_shared<LooseCacheSession>();
	for (int i = 0; i < p_roots.size(); i++) {
		const String root = p_roots[i].strip_edges();
		if (!root.is_empty()) {
			session->roots.push_back(root);
		}
	}
	MutexLock lock(g_sessions_mutex);
	const int64_t id = g_next_session_id++;
	g_sessions.insert(id, session);
	return id;
}

String locate_loose_cached(int64_t p_session_id, const PackedStringArray &p_rel_paths) {
	std::shared_ptr<LooseCacheSession> session;
	{
		MutexLock lock(g_sessions_mutex);
		auto *found = g_sessions.getptr(p_session_id);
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
	MutexLock lock(g_sessions_mutex);
	g_sessions.erase(p_session_id);
}

} // namespace GardenBaker

int64_t GardenTextureBaker::open_loose_cache_session(const PackedStringArray &p_roots) {
	return GardenBaker::open_loose_cache_session(p_roots);
}

String GardenTextureBaker::locate_loose_cached(int64_t p_session_id, const PackedStringArray &p_rel_paths) {
	return GardenBaker::locate_loose_cached(p_session_id, p_rel_paths);
}

void GardenTextureBaker::close_loose_cache_session(int64_t p_session_id) {
	GardenBaker::close_loose_cache_session(p_session_id);
}
