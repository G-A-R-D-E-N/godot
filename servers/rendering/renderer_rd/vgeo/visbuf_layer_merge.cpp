/**************************************************************************/
/*  visbuf_layer_merge.cpp                                                */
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

#include "visbuf_layer_merge.h"

#include "core/templates/sort_array.h"

#include <thirdparty/meshoptimizer/meshoptimizer.h>

using namespace RendererRD;

namespace {

constexpr uint32_t MAX_LAYERS = VisbufLayerMerge::MAX_LAYERS;
constexpr uint32_t NO_VERTEX = UINT32_MAX;

struct LayerTriangle {
	uint32_t place[3];
	uint32_t vertex[3];
	uint32_t surface;
	uint32_t number;

	bool is_at_same_place(const LayerTriangle &p_other) const {
		return place[0] == p_other.place[0] && place[1] == p_other.place[1] && place[2] == p_other.place[2];
	}
	bool operator<(const LayerTriangle &p_other) const {
		for (uint32_t k = 0; k < 3u; k++) {
			if (place[k] != p_other.place[k]) {
				return place[k] < p_other.place[k];
			}
		}
		return surface != p_other.surface ? surface < p_other.surface : number < p_other.number;
	}
};

struct Stack {
	uint32_t surfaces[MAX_LAYERS];

	bool operator==(const Stack &p_other) const {
		for (uint32_t k = 0; k < MAX_LAYERS; k++) {
			if (surfaces[k] != p_other.surfaces[k]) {
				return false;
			}
		}
		return true;
	}
};

struct StackCorner {
	uint32_t stack;
	uint32_t vertices[MAX_LAYERS];
	uint32_t index;

	bool is_same_vertex(const StackCorner &p_other) const {
		for (uint32_t k = 0; k < MAX_LAYERS; k++) {
			if (vertices[k] != p_other.vertices[k]) {
				return false;
			}
		}
		return stack == p_other.stack;
	}
	bool operator<(const StackCorner &p_other) const {
		if (stack != p_other.stack) {
			return stack < p_other.stack;
		}
		for (uint32_t k = 0; k < MAX_LAYERS; k++) {
			if (vertices[k] != p_other.vertices[k]) {
				return vertices[k] < p_other.vertices[k];
			}
		}
		return index < p_other.index;
	}
};

struct StackedTriangle {
	uint32_t first_number;
	uint32_t stack;
	uint32_t vertices[MAX_LAYERS][3];

	bool operator<(const StackedTriangle &p_other) const { return first_number < p_other.first_number; }
};

} // namespace

static void _sort_triangles(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count, const uint32_t *p_indices, uint32_t p_index_count,
		const uint32_t *p_vertex_surface, LocalVector<LayerTriangle> &r_triangles) {
	LocalVector<unsigned int> same_position;
	same_position.resize(p_vertex_count);
	meshopt_generatePositionRemap(same_position.ptr(), &p_vertices[0].px, p_vertex_count, sizeof(VisbufResidentVertexGpu));
	r_triangles.resize(p_index_count / 3u);
	for (uint32_t t = 0; t < r_triangles.size(); t++) {
		const uint32_t *corners = p_indices + t * 3u;
		const uint32_t places[3] = { same_position[corners[0]], same_position[corners[1]], same_position[corners[2]] };
		uint32_t first = places[1] < places[0] ? 1u : 0u;
		first = places[2] < places[first] ? 2u : first;
		LayerTriangle &triangle = r_triangles[t];
		for (uint32_t k = 0; k < 3u; k++) {
			triangle.place[k] = places[(first + k) % 3u];
			triangle.vertex[k] = corners[(first + k) % 3u];
		}
		triangle.surface = p_vertex_surface[corners[0]];
		triangle.number = t;
	}
	SortArray<LayerTriangle> sorter;
	sorter.sort(r_triangles.ptr(), r_triangles.size());
}

static uint32_t _find_stack(LocalVector<Stack> &r_stacks, const Stack &p_stack) {
	for (uint32_t i = 0; i < r_stacks.size(); i++) {
		if (r_stacks[i] == p_stack) {
			return i;
		}
	}
	r_stacks.push_back(p_stack);
	return r_stacks.size() - 1u;
}

static bool _stack_triangles(const LocalVector<LayerTriangle> &p_triangles, LocalVector<Stack> &r_stacks, LocalVector<StackedTriangle> &r_stacked) {
	bool has_layers = false;
	LocalVector<uint32_t> waiting;
	LocalVector<uint32_t> left;
	for (uint32_t start = 0; start < p_triangles.size();) {
		uint32_t end = start + 1u;
		while (end < p_triangles.size() && p_triangles[end].is_at_same_place(p_triangles[start])) {
			end++;
		}
		const LayerTriangle &one = p_triangles[start];
		const bool is_line = one.place[0] == one.place[1] || one.place[1] == one.place[2] || one.place[0] == one.place[2];
		waiting.clear();
		for (uint32_t i = start; i < end; i++) {
			waiting.push_back(i);
		}
		while (!waiting.is_empty()) {
			Stack stack;
			StackedTriangle stacked;
			stacked.first_number = UINT32_MAX;
			for (uint32_t k = 0; k < MAX_LAYERS; k++) {
				stack.surfaces[k] = UINT32_MAX;
				stacked.vertices[k][0] = stacked.vertices[k][1] = stacked.vertices[k][2] = NO_VERTEX;
			}
			uint32_t layers = 0u;
			left.clear();
			for (const uint32_t i : waiting) {
				const LayerTriangle &triangle = p_triangles[i];
				const bool fits = layers == 0u || (!is_line && layers < MAX_LAYERS && stack.surfaces[layers - 1u] != triangle.surface);
				if (!fits) {
					left.push_back(i);
					continue;
				}
				stack.surfaces[layers] = triangle.surface;
				for (uint32_t k = 0; k < 3u; k++) {
					stacked.vertices[layers][k] = triangle.vertex[k];
				}
				stacked.first_number = MIN(stacked.first_number, triangle.number);
				layers++;
			}
			has_layers = has_layers || layers > 1u;
			stacked.stack = _find_stack(r_stacks, stack);
			r_stacked.push_back(stacked);
			waiting = left;
		}
		start = end;
	}
	SortArray<StackedTriangle> sorter;
	sorter.sort(r_stacked.ptr(), r_stacked.size());
	return has_layers;
}

static void _split_layers(const LocalVector<VisbufClusterDag::Cluster> &p_clusters, const LocalVector<Stack> &p_stacks,
		const LocalVector<StackCorner> &p_merged, LocalVector<VisbufClusterDag::Cluster> &r_clusters) {
	for (const VisbufClusterDag::Cluster &cluster : p_clusters) {
		const Stack &stack = p_stacks[cluster.surface];
		for (uint32_t layer = 0; layer < MAX_LAYERS && stack.surfaces[layer] != UINT32_MAX; layer++) {
			VisbufClusterDag::Cluster part = cluster;
			part.surface = stack.surfaces[layer];
			part.vertices.clear();
			uint8_t new_place[256] = {};
			for (uint32_t v = 0; v < cluster.vertices.size(); v++) {
				const uint32_t vertex = p_merged[cluster.vertices[v]].vertices[layer];
				uint32_t place = 0;
				while (place < part.vertices.size() && part.vertices[place] != vertex) {
					place++;
				}
				if (place == part.vertices.size()) {
					part.vertices.push_back(vertex);
				}
				new_place[v] = uint8_t(place);
			}
			for (uint8_t &corner : part.triangles) {
				corner = new_place[corner];
			}
			r_clusters.push_back(part);
		}
	}
}

bool VisbufLayerMerge::build(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count,
		const uint32_t *p_indices, uint32_t p_index_count,
		VisbufClusterDag::Result &r_result, const VisbufClusterDag::Config &p_config) {
	if (!p_vertices || p_vertex_count < 3u || !p_indices || p_index_count < 3u || !p_config.vertex_surface) {
		return VisbufClusterDag::build(p_vertices, p_vertex_count, p_indices, p_index_count, r_result, p_config);
	}
	for (uint32_t i = 0; i < p_index_count; i++) {
		if (p_indices[i] >= p_vertex_count) {
			return VisbufClusterDag::build(p_vertices, p_vertex_count, p_indices, p_index_count, r_result, p_config);
		}
	}
	LocalVector<LayerTriangle> triangles;
	_sort_triangles(p_vertices, p_vertex_count, p_indices, p_index_count, p_config.vertex_surface, triangles);
	LocalVector<Stack> stacks;
	LocalVector<StackedTriangle> stacked;
	if (!_stack_triangles(triangles, stacks, stacked)) {
		return VisbufClusterDag::build(p_vertices, p_vertex_count, p_indices, p_index_count, r_result, p_config);
	}

	LocalVector<StackCorner> corners;
	corners.resize(stacked.size() * 3u);
	for (uint32_t t = 0; t < stacked.size(); t++) {
		for (uint32_t k = 0; k < 3u; k++) {
			StackCorner &corner = corners[t * 3u + k];
			corner.stack = stacked[t].stack;
			corner.index = t * 3u + k;
			for (uint32_t layer = 0; layer < MAX_LAYERS; layer++) {
				corner.vertices[layer] = stacked[t].vertices[layer][k];
			}
		}
	}
	SortArray<StackCorner> sorter;
	sorter.sort(corners.ptr(), corners.size());

	LocalVector<StackCorner> merged;
	LocalVector<uint32_t> indices;
	indices.resize(corners.size());
	for (const StackCorner &corner : corners) {
		if (merged.is_empty() || !merged[merged.size() - 1u].is_same_vertex(corner)) {
			merged.push_back(corner);
		}
		indices[corner.index] = merged.size() - 1u;
	}
	LocalVector<VisbufResidentVertexGpu> vertices;
	LocalVector<VisbufResidentVertexGpu> layer_vertices;
	LocalVector<uint32_t> vertex_surface;
	vertices.resize(merged.size());
	layer_vertices.resize(merged.size());
	vertex_surface.resize(merged.size());
	for (uint32_t v = 0; v < merged.size(); v++) {
		vertices[v] = p_vertices[merged[v].vertices[0]];
		vertex_surface[v] = merged[v].stack;
		layer_vertices[v] = vertices[v];
		layer_vertices[v].u = layer_vertices[v].v = 0.0f;
		layer_vertices[v].color_rgba8 = 0u;
		if (merged[v].vertices[1] != NO_VERTEX) {
			layer_vertices[v] = p_vertices[merged[v].vertices[1]];
		}
	}

	VisbufClusterDag::Config config = p_config;
	config.vertex_surface = vertex_surface.ptr();
	config.layer_vertices = layer_vertices.ptr();
	VisbufClusterDag::Result joined;
	if (!VisbufClusterDag::build(vertices.ptr(), vertices.size(), indices.ptr(), indices.size(), joined, config)) {
		r_result = std::move(joined);
		return false;
	}
	r_result = VisbufClusterDag::Result();
	r_result.level_count = joined.level_count;
	r_result.dropped_triangles = joined.dropped_triangles;
	r_result.fault = joined.fault;
	_split_layers(joined.clusters, stacks, merged, r_result.clusters);
	for (const VisbufClusterDag::Cluster &cluster : r_result.clusters) {
		r_result.lod0_count += cluster.lod_level == 0u ? 1u : 0u;
		r_result.root_count += cluster.parent_error >= VisbufClusterDag::ROOT_PARENT_ERROR ? 1u : 0u;
	}
	return true;
}
