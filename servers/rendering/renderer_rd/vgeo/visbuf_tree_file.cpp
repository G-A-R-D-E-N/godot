/**************************************************************************/
/*  visbuf_tree_file.cpp                                                  */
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

#include "visbuf_tree_file.h"

#include "core/templates/sort_array.h"

#include <thirdparty/meshoptimizer/meshoptimizer.h>

#include <cstring>

using namespace RendererRD;

uint32_t VisbufTreeFile::View::get_vertex(uint32_t p_index) const {
	if (head->vertex_number_size == 2u) {
		return reinterpret_cast<const uint16_t *>(vertex_numbers)[p_index];
	}
	return reinterpret_cast<const uint32_t *>(vertex_numbers)[p_index];
}

uint64_t VisbufTreeFile::hash_settings(const VisbufClusterDag::Config &p_config) {
	uint32_t words[10] = {
		VERSION,
		VisbufClusterDag::REDUCER_VERSION,
		p_config.max_verts,
		p_config.max_tris,
		p_config.target_group_size,
		p_config.max_levels,
		p_config.min_group_triangles,
		uint32_t(p_config.lock_open_edges) | (uint32_t(p_config.vertex_surface != nullptr) << 1u),
	};
	memcpy(&words[8], &p_config.simplify_ratio, sizeof(float));
	memcpy(&words[9], &p_config.lost_area_weight, sizeof(float));
	uint64_t hash = 14695981039346656037ull;
	for (uint32_t word : words) {
		for (uint32_t shift = 0; shift < 32u; shift += 8u) {
			hash = (hash ^ ((word >> shift) & 0xFFu)) * 1099511628211ull;
		}
	}
	return hash;
}

static uint32_t _align4(uint32_t p_bytes) {
	return (p_bytes + 3u) & ~3u;
}

static void _write_block(const VisbufClusterDag::Result &p_tree, const LocalVector<uint32_t> &p_order, const VisbufTreeFile::SetSurface &p_surface,
		VisbufTreeHead p_head, LocalVector<uint8_t> &r_bytes) {
	const uint32_t start = r_bytes.size();
	p_head.clusters = p_order.size();
	LocalVector<float> spheres;
	spheres.reserve(p_order.size() * 12u);
	for (uint32_t ci : p_order) {
		const VisbufClusterDag::Cluster &c = p_tree.clusters[ci];
		p_head.vertex_numbers += c.vertices.size();
		p_head.triangle_bytes += _align4(c.triangles.size());
		p_head.levels = MAX(p_head.levels, c.lod_level + 1u);
		for (const float *sphere : { c.bound_sphere, c.lod_bounds, c.parent_lod_bounds }) {
			for (uint32_t k = 0; k < 4u; k++) {
				spheres.push_back(sphere[k]);
			}
		}
	}
	const meshopt_Bounds whole = meshopt_computeSphereBounds(spheres.ptr(), spheres.size() / 4u, 4u * sizeof(float), spheres.ptr() + 3, 4u * sizeof(float));
	memcpy(p_head.sphere, whole.center, 3u * sizeof(float));
	p_head.sphere[3] = whole.radius * 1.001f;
	p_head.vertex_number_size = p_head.source_vertices + p_head.extra_vertices < 65536u ? 2u : 4u;
	p_head.cluster_start = sizeof(VisbufTreeHead);
	p_head.vertex_number_start = p_head.cluster_start + p_head.clusters * sizeof(VisbufTreeCluster);
	p_head.triangle_start = p_head.vertex_number_start + _align4(p_head.vertex_numbers * p_head.vertex_number_size);
	p_head.extra_start = p_head.triangle_start + p_head.triangle_bytes;
	p_head.extra_source_start = p_head.extra_start + p_head.extra_vertices * sizeof(VisbufResidentVertexGpu);
	const uint32_t end = p_head.extra_source_start + p_head.extra_vertices * sizeof(uint32_t);
	p_head.total_size = (end + 15u) & ~15u;
	r_bytes.resize_initialized(start + p_head.total_size);
	uint8_t *block = r_bytes.ptr() + start;
	memcpy(block, &p_head, sizeof(p_head));

	uint32_t vertex_start = 0u;
	uint32_t triangle_start = 0u;
	for (uint32_t i = 0; i < p_order.size(); i++) {
		const VisbufClusterDag::Cluster &c = p_tree.clusters[p_order[i]];
		VisbufTreeCluster out = {};
		memcpy(out.bound_sphere, c.bound_sphere, sizeof(out.bound_sphere));
		memcpy(out.lod_bounds, c.lod_bounds, sizeof(out.lod_bounds));
		memcpy(out.parent_lod_bounds, c.parent_lod_bounds, sizeof(out.parent_lod_bounds));
		out.vertex_start = vertex_start;
		out.triangle_start = triangle_start;
		out.vertex_count = c.vertices.size();
		out.triangle_count = c.triangles.size() / 3u;
		out.lod_error = c.lod_error;
		out.parent_error = c.parent_error;
		out.mesh_surface = p_head.mesh_surface;
		memcpy(block + p_head.cluster_start + i * sizeof(VisbufTreeCluster), &out, sizeof(out));
		uint8_t *vnum_dst = block + p_head.vertex_number_start + vertex_start * p_head.vertex_number_size;
		if (p_head.vertex_number_size == 2u) {
			for (uint32_t v = 0; v < c.vertices.size(); v++) {
				const uint16_t number = uint16_t(c.vertices[v] - p_surface.first_vertex);
				memcpy(vnum_dst + v * 2u, &number, sizeof(uint16_t));
			}
		} else {
			for (uint32_t v = 0; v < c.vertices.size(); v++) {
				const uint32_t number = c.vertices[v] - p_surface.first_vertex;
				memcpy(vnum_dst + v * 4u, &number, sizeof(uint32_t));
			}
		}
		memcpy(block + p_head.triangle_start + triangle_start, c.triangles.ptr(), c.triangles.size());
		vertex_start += c.vertices.size();
		triangle_start += _align4(c.triangles.size());
	}
	if (p_head.extra_vertices > 0u) {
		memcpy(block + p_head.extra_start, p_surface.extra.ptr(), p_head.extra_vertices * sizeof(VisbufResidentVertexGpu));
		memcpy(block + p_head.extra_source_start, p_surface.extra_source.ptr(), p_head.extra_vertices * sizeof(uint32_t));
	}
}

bool VisbufTreeFile::write_set(const VisbufClusterDag::Result &p_tree, const LocalVector<SetSurface> &p_surfaces,
		const uint8_t p_set_hash[16], uint64_t p_settings_hash, LocalVector<uint8_t> &r_bytes) {
	struct ByParentError {
		const LocalVector<VisbufClusterDag::Cluster> *clusters = nullptr;
		bool operator()(uint32_t p_a, uint32_t p_b) const {
			const float a = (*clusters)[p_a].parent_error;
			const float b = (*clusters)[p_b].parent_error;
			return a != b ? a > b : p_a < p_b;
		}
	};
	LocalVector<LocalVector<uint32_t>> orders;
	orders.resize(p_surfaces.size());
	if (p_surfaces.size() == 1u) {
		orders[0].reserve(p_tree.clusters.size());
	}
	for (uint32_t ci = 0; ci < p_tree.clusters.size(); ci++) {
		const VisbufClusterDag::Cluster &c = p_tree.clusters[ci];
		if (c.surface >= p_surfaces.size()) {
			return false;
		}
		const SetSurface &surface = p_surfaces[c.surface];
		for (uint32_t v = 0; v < c.vertices.size(); v++) {
			const uint32_t vertex = c.vertices[v];
			if (vertex < surface.first_vertex || vertex - surface.first_vertex >= surface.source_vertices + surface.extra.size()) {
				return false;
			}
		}
		orders[c.surface].push_back(ci);
	}
	for (uint32_t s = 0; s < p_surfaces.size(); s++) {
		const SetSurface &surface = p_surfaces[s];
		if (orders[s].is_empty() || surface.extra.size() != surface.extra_source.size()) {
			return false;
		}
		SortArray<uint32_t, ByParentError> sorter{ { &p_tree.clusters } };
		sorter.sort(orders[s].ptr(), orders[s].size());
		VisbufTreeHead head = {};
		head.magic = BLOCK_MAGIC;
		head.version = VERSION;
		head.head_size = sizeof(VisbufTreeHead);
		memcpy(head.source_hash, surface.source_hash, sizeof(head.source_hash));
		memcpy(head.set_hash, p_set_hash, sizeof(head.set_hash));
		head.settings_hash = p_settings_hash;
		head.mesh_surface = surface.mesh_surface;
		head.set_index = s;
		head.set_count = p_surfaces.size();
		head.source_vertices = surface.source_vertices;
		head.source_triangles = surface.source_triangles;
		head.extra_vertices = surface.extra.size();
		_write_block(p_tree, orders[s], surface, head, r_bytes);
	}
	return true;
}

bool VisbufTreeFile::open_block(const uint8_t *p_bytes, uint64_t p_size, View &r_view) {
	if (p_size < sizeof(VisbufTreeHead)) {
		return false;
	}
	const VisbufTreeHead *head = reinterpret_cast<const VisbufTreeHead *>(p_bytes);
	if (head->magic != BLOCK_MAGIC || head->version != VERSION || head->head_size != sizeof(VisbufTreeHead) || head->total_size > p_size) {
		return false;
	}
	if (head->vertex_number_size != 2u && head->vertex_number_size != 4u) {
		return false;
	}
	const uint64_t sections[5][2] = {
		{ head->cluster_start, uint64_t(head->clusters) * sizeof(VisbufTreeCluster) },
		{ head->vertex_number_start, uint64_t(head->vertex_numbers) * head->vertex_number_size },
		{ head->triangle_start, head->triangle_bytes },
		{ head->extra_start, uint64_t(head->extra_vertices) * sizeof(VisbufResidentVertexGpu) },
		{ head->extra_source_start, uint64_t(head->extra_vertices) * sizeof(uint32_t) },
	};
	for (const uint64_t(&section)[2] : sections) {
		if (section[0] < head->head_size || (section[0] & 3u) != 0u || section[0] + section[1] > head->total_size) {
			return false;
		}
	}
	r_view.head = head;
	r_view.clusters = reinterpret_cast<const VisbufTreeCluster *>(p_bytes + head->cluster_start);
	r_view.vertex_numbers = p_bytes + head->vertex_number_start;
	r_view.triangles = p_bytes + head->triangle_start;
	r_view.extra = reinterpret_cast<const VisbufResidentVertexGpu *>(p_bytes + head->extra_start);
	r_view.extra_source = reinterpret_cast<const uint32_t *>(p_bytes + head->extra_source_start);
	return true;
}

bool VisbufTreeFile::open_set(const uint8_t *p_bytes, uint64_t p_size, LocalVector<View> &r_blocks) {
	r_blocks.clear();
	uint64_t at = 0u;
	while (at < p_size) {
		View view;
		if (!open_block(p_bytes + at, p_size - at, view)) {
			return false;
		}
		const VisbufTreeHead *head = view.head;
		const VisbufTreeHead *first = r_blocks.is_empty() ? head : r_blocks[0].head;
		if (head->set_index != r_blocks.size() || head->set_count != first->set_count || head->settings_hash != first->settings_hash ||
				memcmp(head->set_hash, first->set_hash, sizeof(head->set_hash)) != 0) {
			return false;
		}
		if (r_blocks.is_empty() && first->set_count > 1u && uint64_t(first->set_count) * sizeof(VisbufTreeHead) <= p_size) {
			r_blocks.reserve(first->set_count);
		}
		r_blocks.push_back(view);
		at += head->total_size;
	}
	return !r_blocks.is_empty() && r_blocks.size() == r_blocks[0].head->set_count;
}

struct VisbufTreeGroupKey {
	uint32_t words[5];

	bool operator<(const VisbufTreeGroupKey &p_other) const {
		return memcmp(words, p_other.words, sizeof(words)) < 0;
	}
	bool operator==(const VisbufTreeGroupKey &p_other) const {
		return memcmp(words, p_other.words, sizeof(words)) == 0;
	}
};

static VisbufTreeGroupKey _group_key(const float p_sphere[4], float p_error) {
	VisbufTreeGroupKey key;
	memcpy(key.words, p_sphere, 4u * sizeof(float));
	memcpy(&key.words[4], &p_error, sizeof(float));
	return key;
}

static void _sort_unique(LocalVector<VisbufTreeGroupKey> &r_keys) {
	r_keys.sort();
	uint32_t kept = 0u;
	for (uint32_t i = 0; i < r_keys.size(); i++) {
		if (kept == 0u || !(r_keys[i] == r_keys[kept - 1u])) {
			r_keys[kept++] = r_keys[i];
		}
	}
	r_keys.resize(kept);
}

static const char *_check_cluster(const VisbufTreeFile::View &p_block, const VisbufTreeCluster &p_cluster) {
	const VisbufTreeHead &head = *p_block.head;
	if (p_cluster.vertex_count < 3u || p_cluster.vertex_count > 64u || p_cluster.triangle_count < 1u || p_cluster.triangle_count > 124u) {
		return "a cluster has too many or too few vertices or triangles";
	}
	if (uint64_t(p_cluster.vertex_start) + p_cluster.vertex_count > head.vertex_numbers || (p_cluster.triangle_start & 3u) != 0u ||
			uint64_t(p_cluster.triangle_start) + p_cluster.triangle_count * 3u > head.triangle_bytes) {
		return "a cluster reaches past its section";
	}
	for (uint32_t v = 0; v < p_cluster.vertex_count; v++) {
		if (p_block.get_vertex(p_cluster.vertex_start + v) >= head.source_vertices + head.extra_vertices) {
			return "a vertex number is too large";
		}
	}
	for (uint32_t t = 0; t < p_cluster.triangle_count * 3u; t++) {
		if (p_block.triangles[p_cluster.triangle_start + t] >= p_cluster.vertex_count) {
			return "a triangle points past the vertices of its cluster";
		}
	}
	if (p_cluster.mesh_surface != head.mesh_surface) {
		return "a cluster belongs to another surface";
	}
	if (!(p_cluster.lod_error >= 0.0f) || !(p_cluster.parent_error > p_cluster.lod_error)) {
		return "the error does not grow towards the parent";
	}
	if (p_cluster.parent_error < VisbufClusterDag::ROOT_PARENT_ERROR) {
		float distance = 0.0f;
		for (uint32_t k = 0; k < 3u; k++) {
			const float d = p_cluster.lod_bounds[k] - p_cluster.parent_lod_bounds[k];
			distance += d * d;
		}
		if (Math::sqrt(distance) + p_cluster.lod_bounds[3] > p_cluster.parent_lod_bounds[3] * 1.001f + 1e-5f) {
			return "a parent sphere does not hold the sphere of its cluster";
		}
	}
	return nullptr;
}

const char *VisbufTreeFile::check_set(const LocalVector<View> &p_blocks) {
	uint32_t total_clusters = 0u;
	for (const View &block : p_blocks) {
		total_clusters += block.head->clusters;
	}
	LocalVector<VisbufTreeGroupKey> made;
	LocalVector<VisbufTreeGroupKey> used;
	made.reserve(total_clusters);
	used.reserve(total_clusters);
	for (const View &block : p_blocks) {
		for (uint32_t i = 0; i < block.head->clusters; i++) {
			const VisbufTreeCluster &c = block.clusters[i];
			if (const char *fault = _check_cluster(block, c)) {
				return fault;
			}
			if (i > 0u && c.parent_error > block.clusters[i - 1u].parent_error) {
				return "clusters are not sorted by parent error";
			}
			if (c.lod_error > 0.0f) {
				made.push_back(_group_key(c.lod_bounds, c.lod_error));
			}
			if (c.parent_error < VisbufClusterDag::ROOT_PARENT_ERROR) {
				used.push_back(_group_key(c.parent_lod_bounds, c.parent_error));
			}
		}
		for (uint32_t i = 0; i < block.head->extra_vertices; i++) {
			if (block.head->source_vertices > 0u && block.extra_source[i] >= block.head->source_vertices) {
				return "an extra vertex copies from a vertex that does not exist";
			}
		}
	}
	_sort_unique(made);
	_sort_unique(used);
	if (made.size() != used.size()) {
		return "a group has no parents or no children";
	}
	for (uint32_t i = 0; i < made.size(); i++) {
		if (!(made[i] == used[i])) {
			return "the parents of a group do not carry its sphere and error";
		}
	}
	return nullptr;
}

struct VisbufTreeByKey {
	bool operator()(const VisbufTreePackEntry &p_a, const VisbufTreePackEntry &p_b) const {
		return memcmp(p_a.mesh_key, p_b.mesh_key, sizeof(p_a.mesh_key)) < 0;
	}
};

void VisbufTreeFile::write_pack_index(LocalVector<VisbufTreePackEntry> &r_entries, uint64_t p_index_start, uint64_t p_total_size, VisbufTreePackHead &r_head) {
	SortArray<VisbufTreePackEntry, VisbufTreeByKey> sorter;
	sorter.sort(r_entries.ptr(), r_entries.size());
	r_head = {};
	r_head.magic = PACK_MAGIC;
	r_head.version = VERSION;
	r_head.head_size = sizeof(VisbufTreePackHead);
	r_head.set_count = r_entries.size();
	r_head.index_start = p_index_start;
	r_head.total_size = p_total_size;
}

const VisbufTreePackEntry *VisbufTreeFile::find_set(const VisbufTreePackEntry *p_entries, uint32_t p_count, const uint8_t p_mesh_key[16]) {
	uint32_t low = 0u;
	uint32_t high = p_count;
	while (low < high) {
		const uint32_t middle = (low + high) / 2u;
		const int order = memcmp(p_entries[middle].mesh_key, p_mesh_key, 16u);
		if (order == 0) {
			return &p_entries[middle];
		}
		if (order < 0) {
			low = middle + 1u;
		} else {
			high = middle;
		}
	}
	return nullptr;
}
