/**************************************************************************/
/*  visbuf_cluster_dag_cache.cpp                                          */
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

#include "visbuf_cluster_dag_cache.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/os/thread.h"

#include <algorithm>
#include <atomic>
#include <cstring>

using namespace RendererRD;

namespace {

constexpr uint64_t FNV_OFFSET = 14695981039346656037ull;
constexpr uint64_t FNV_PRIME = 1099511628211ull;

static inline uint64_t _fnv_bytes(uint64_t p_h, const void *p_data, size_t p_len) {
	const uint8_t *b = static_cast<const uint8_t *>(p_data);
	for (size_t i = 0; i < p_len; i++) {
		p_h ^= uint64_t(b[i]);
		p_h *= FNV_PRIME;
	}
	return p_h;
}

struct DagFileHeader {
	uint32_t magic;
	uint32_t version;
	uint64_t key;
	uint32_t vertex_count;
	uint32_t cluster_count;
	uint32_t level_count;
	uint32_t lod0_count;
	uint32_t root_count;
	uint32_t reserved;
};

struct DagClusterRecord {
	float bound_sphere[4];
	float normal_cone[4];
	float lod_bounds[4];
	float parent_lod_bounds[4];
	float lod_error;
	float parent_error;
	uint32_t lod_level;
	uint32_t group_id;
	uint32_t parent_group_id;
	uint32_t vert_count;
	uint32_t tri_byte_count;
	uint32_t pad0;
};

static String _entry_path(const String &p_dir, uint64_t p_key) {
	const String hex = String::num_uint64(p_key, 16).lpad(16, "0");
	return p_dir.path_join(hex + ".vdag");
}

static void _prune_cache_if_needed(const String &p_cache_dir, uint32_t p_max_files) {
	static std::atomic<uint32_t> store_counter = { 0u };
	if ((store_counter.fetch_add(1u, std::memory_order_relaxed) & 255u) != 0u) {
		return;
	}
	Ref<DirAccess> da = DirAccess::open(p_cache_dir);
	if (da.is_null() || da->list_dir_begin() != OK) {
		return;
	}
	struct CacheFile {
		String name;
		uint64_t mtime;
	};
	LocalVector<CacheFile> files;
	for (String fname = da->get_next(); !fname.is_empty(); fname = da->get_next()) {
		if (!da->current_is_dir() && fname.ends_with(".vdag")) {
			files.push_back({ fname, FileAccess::get_modified_time(p_cache_dir.path_join(fname)) });
		}
	}
	da->list_dir_end();
	if (files.size() <= p_max_files) {
		return;
	}
	const uint32_t target = (p_max_files * 3u) / 4u;
	const uint32_t to_remove = files.size() - target;
	std::nth_element(files.ptr(), files.ptr() + to_remove, files.ptr() + files.size(),
			[](const CacheFile &p_a, const CacheFile &p_b) { return p_a.mtime < p_b.mtime; });
	for (uint32_t i = 0; i < to_remove; i++) {
		da->remove(files[i].name);
	}
}

} // namespace

bool VisbufClusterDagCache::is_enabled() {
	static const bool enabled = []() -> bool {
		if (OS::get_singleton() && OS::get_singleton()->has_environment("OPENCW_VISBUF_DAG_CACHE")) {
			const String val = OS::get_singleton()->get_environment("OPENCW_VISBUF_DAG_CACHE").strip_edges().to_lower();
			if (val == "0" || val == "false" || val == "no" || val == "off") {
				return false;
			}
			if (val == "1" || val == "true" || val == "yes" || val == "on") {
				return true;
			}
		}
		if (ProjectSettings::get_singleton() && ProjectSettings::get_singleton()->has_setting("rendering/occlusion/visbuf_dag_cache")) {
			return bool(ProjectSettings::get_singleton()->get_setting("rendering/occlusion/visbuf_dag_cache"));
		}
		return true;
	}();
	return enabled;
}

String VisbufClusterDagCache::get_cache_dir() {
	if (OS::get_singleton() && OS::get_singleton()->has_environment("OPENCW_VISBUF_DAG_CACHE_DIR")) {
		const String env_dir = OS::get_singleton()->get_environment("OPENCW_VISBUF_DAG_CACHE_DIR").strip_edges();
		if (!env_dir.is_empty()) {
			return env_dir;
		}
	}
	if (OS::get_singleton()) {
		const String user_dir = OS::get_singleton()->get_user_data_dir();
		if (!user_dir.is_empty()) {
			return user_dir.path_join("vgeo_dag_cache");
		}
	}
	return String();
}

uint64_t VisbufClusterDagCache::compute_key(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count,
		const uint32_t *p_indices, uint32_t p_index_count,
		const VisbufClusterDag::Config &p_config) {
	uint64_t h = FNV_OFFSET;
	h = _fnv_bytes(h, &FORMAT_VERSION, sizeof(FORMAT_VERSION));
	h = _fnv_bytes(h, &p_vertex_count, sizeof(p_vertex_count));
	h = _fnv_bytes(h, &p_index_count, sizeof(p_index_count));
	h = _fnv_bytes(h, &p_config.max_verts, sizeof(p_config.max_verts));
	h = _fnv_bytes(h, &p_config.max_tris, sizeof(p_config.max_tris));
	h = _fnv_bytes(h, &p_config.target_group_size, sizeof(p_config.target_group_size));
	h = _fnv_bytes(h, &p_config.max_levels, sizeof(p_config.max_levels));
	h = _fnv_bytes(h, &p_config.max_dag_clusters, sizeof(p_config.max_dag_clusters));
	h = _fnv_bytes(h, &p_config.simplify_ratio, sizeof(p_config.simplify_ratio));
	for (uint32_t v = 0; v < p_vertex_count; v++) {
		h = _fnv_bytes(h, &p_vertices[v].px, 3u * sizeof(float));
		h = _fnv_bytes(h, &p_vertices[v].normal_oct, sizeof(uint32_t));
	}
	h = _fnv_bytes(h, p_indices, size_t(p_index_count) * sizeof(uint32_t));
	return h;
}

bool VisbufClusterDagCache::try_load(const String &p_cache_dir, uint64_t p_key, uint32_t p_vertex_count,
		VisbufClusterDag::Result &r_result, const VisbufClusterDag::Config &p_config) {
	if (p_cache_dir.is_empty()) {
		return false;
	}
	const String path = _entry_path(p_cache_dir, p_key);
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::READ);
	if (f.is_null()) {
		return false;
	}
	const uint64_t file_len = f->get_length();
	if (file_len < sizeof(DagFileHeader)) {
		return false;
	}
	DagFileHeader hdr = {};
	if (f->get_buffer(reinterpret_cast<uint8_t *>(&hdr), sizeof(hdr)) != sizeof(hdr)) {
		return false;
	}
	if (hdr.magic != FORMAT_MAGIC || hdr.version != FORMAT_VERSION || hdr.key != p_key ||
			hdr.vertex_count != p_vertex_count || hdr.cluster_count == 0u || hdr.cluster_count > 65536u) {
		return false;
	}

	r_result.clusters.clear();
	r_result.clusters.reserve(hdr.cluster_count);
	for (uint32_t i = 0; i < hdr.cluster_count; i++) {
		DagClusterRecord rec = {};
		if (f->get_buffer(reinterpret_cast<uint8_t *>(&rec), sizeof(rec)) != sizeof(rec)) {
			r_result.clusters.clear();
			return false;
		}
		if (rec.vert_count < 3u || rec.vert_count > p_config.max_verts || rec.tri_byte_count < 3u ||
				rec.tri_byte_count > p_config.max_tris * 3u || (rec.tri_byte_count % 3u) != 0u) {
			r_result.clusters.clear();
			return false;
		}
		VisbufClusterDag::Cluster c;
		memcpy(c.bound_sphere, rec.bound_sphere, sizeof(rec.bound_sphere));
		memcpy(c.normal_cone, rec.normal_cone, sizeof(rec.normal_cone));
		memcpy(c.lod_bounds, rec.lod_bounds, sizeof(rec.lod_bounds));
		memcpy(c.parent_lod_bounds, rec.parent_lod_bounds, sizeof(rec.parent_lod_bounds));
		c.lod_error = rec.lod_error;
		c.parent_error = rec.parent_error;
		c.lod_level = rec.lod_level;
		c.group_id = rec.group_id;
		c.parent_group_id = rec.parent_group_id;

		c.vertices.resize(rec.vert_count);
		const uint64_t vbytes = uint64_t(rec.vert_count) * sizeof(uint32_t);
		if (f->get_buffer(reinterpret_cast<uint8_t *>(c.vertices.ptr()), vbytes) != vbytes) {
			r_result.clusters.clear();
			return false;
		}
		for (uint32_t v = 0; v < rec.vert_count; v++) {
			if (c.vertices[v] >= p_vertex_count) {
				r_result.clusters.clear();
				return false;
			}
		}
		c.triangles.resize(rec.tri_byte_count);
		if (f->get_buffer(c.triangles.ptr(), rec.tri_byte_count) != rec.tri_byte_count) {
			r_result.clusters.clear();
			return false;
		}
		for (uint32_t t = 0; t < rec.tri_byte_count; t++) {
			if (c.triangles[t] >= rec.vert_count) {
				r_result.clusters.clear();
				return false;
			}
		}
		r_result.clusters.push_back(std::move(c));
	}

	r_result.level_count = hdr.level_count;
	r_result.lod0_count = hdr.lod0_count;
	r_result.root_count = hdr.root_count;
	return true;
}

bool VisbufClusterDagCache::store(const String &p_cache_dir, uint64_t p_key, uint32_t p_vertex_count,
		const VisbufClusterDag::Result &p_result) {
	if (p_cache_dir.is_empty() || p_result.clusters.is_empty()) {
		return false;
	}
	if (DirAccess::make_dir_recursive_absolute(p_cache_dir) != OK) {
		return false;
	}
	const String final_path = _entry_path(p_cache_dir, p_key);
	const String tmp_path = final_path + "." + String::num_uint64(uint64_t(Thread::get_caller_id())) + ".tmp";

	{
		Ref<FileAccess> f = FileAccess::open(tmp_path, FileAccess::WRITE);
		if (f.is_null()) {
			return false;
		}
		DagFileHeader hdr = {};
		hdr.magic = FORMAT_MAGIC;
		hdr.version = FORMAT_VERSION;
		hdr.key = p_key;
		hdr.vertex_count = p_vertex_count;
		hdr.cluster_count = p_result.clusters.size();
		hdr.level_count = p_result.level_count;
		hdr.lod0_count = p_result.lod0_count;
		hdr.root_count = p_result.root_count;
		f->store_buffer(reinterpret_cast<const uint8_t *>(&hdr), sizeof(hdr));

		for (uint32_t i = 0; i < p_result.clusters.size(); i++) {
			const VisbufClusterDag::Cluster &c = p_result.clusters[i];
			DagClusterRecord rec = {};
			memcpy(rec.bound_sphere, c.bound_sphere, sizeof(rec.bound_sphere));
			memcpy(rec.normal_cone, c.normal_cone, sizeof(rec.normal_cone));
			memcpy(rec.lod_bounds, c.lod_bounds, sizeof(rec.lod_bounds));
			memcpy(rec.parent_lod_bounds, c.parent_lod_bounds, sizeof(rec.parent_lod_bounds));
			rec.lod_error = c.lod_error;
			rec.parent_error = c.parent_error;
			rec.lod_level = c.lod_level;
			rec.group_id = c.group_id;
			rec.parent_group_id = c.parent_group_id;
			rec.vert_count = c.vertices.size();
			rec.tri_byte_count = c.triangles.size();
			f->store_buffer(reinterpret_cast<const uint8_t *>(&rec), sizeof(rec));
			f->store_buffer(reinterpret_cast<const uint8_t *>(c.vertices.ptr()), uint64_t(c.vertices.size()) * sizeof(uint32_t));
			f->store_buffer(c.triangles.ptr(), c.triangles.size());
		}
	}

	Ref<DirAccess> da = DirAccess::open(p_cache_dir);
	if (da.is_null()) {
		return false;
	}
	if (da->rename(tmp_path, final_path) != OK) {
		da->remove(tmp_path);
		return false;
	}
	_prune_cache_if_needed(p_cache_dir, MAX_CACHE_FILES);
	return true;
}

bool VisbufClusterDagCache::build_or_load(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count,
		const uint32_t *p_indices, uint32_t p_index_count,
		VisbufClusterDag::Result &r_result, const VisbufClusterDag::Config &p_config) {
	if (!p_vertices || p_vertex_count < 3u || !p_indices || p_index_count < 3u) {
		return false;
	}
	const bool cache_on = is_enabled() && p_index_count >= p_config.max_tris * 3u;
	if (!cache_on) {
		return VisbufClusterDag::build(p_vertices, p_vertex_count, p_indices, p_index_count, r_result, p_config);
	}
	const String dir = get_cache_dir();
	const uint64_t key = compute_key(p_vertices, p_vertex_count, p_indices, p_index_count, p_config);
	if (try_load(dir, key, p_vertex_count, r_result, p_config)) {
		return true;
	}
	if (!VisbufClusterDag::build(p_vertices, p_vertex_count, p_indices, p_index_count, r_result, p_config)) {
		return false;
	}
	store(dir, key, p_vertex_count, r_result);
	return true;
}
