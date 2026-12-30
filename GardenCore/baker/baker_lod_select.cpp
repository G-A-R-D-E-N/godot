/**************************************************************************/
/*  baker_lod_select.cpp                                                  */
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

#include "baker_lod_select.h"

#include "garden_texture_baker.h"

#include "core/math/vector3.h"
#include "core/templates/hash_map.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace GardenBaker {
namespace {

double aabb_distance_to(const Vector3 &p_min, const Vector3 &p_max, const Vector3 &p_cam) {
	const double dx = std::max({ double(p_min.x) - double(p_cam.x), 0.0, double(p_cam.x) - double(p_max.x) });
	const double dy = std::max({ double(p_min.y) - double(p_cam.y), 0.0, double(p_cam.y) - double(p_max.y) });
	const double dz = std::max({ double(p_min.z) - double(p_cam.z), 0.0, double(p_cam.z) - double(p_max.z) });
	return std::sqrt(dx * dx + dy * dy + dz * dz);
}

bool view_cone_sees(const Vector3 &p_cam, const Vector3 &p_fwd, double p_cos_half, const Vector3 &p_min, const Vector3 &p_max) {
	const Vector3 center = (p_min + p_max) * 0.5f;
	const double radius = double((p_max - p_min).length()) * 0.5;
	const Vector3 to_center = center - p_cam;
	const double dist = double(to_center.length());
	if (dist <= radius + 1e-6) {
		return true;
	}
	const double sin_half = std::sqrt(std::max(0.0, 1.0 - p_cos_half * p_cos_half));
	const double proj = double(to_center.dot(p_fwd));
	const double reach = p_cos_half > 0.0 ? std::sqrt(std::max(0.0, dist * dist - radius * radius)) : dist;
	return proj >= reach * p_cos_half - radius * sin_half;
}

uint64_t pack_tile_key(int32_t p_level, int32_t p_x, int32_t p_y) {
	const uint64_t lv = uint64_t(uint16_t(p_level + 128));
	const uint64_t ux = uint64_t(uint32_t(p_x) & 0xFFFFFFu);
	const uint64_t uy = uint64_t(uint32_t(p_y) & 0xFFFFFFu);
	return (lv << 48) | (ux << 24) | uy;
}

bool has_coarser_neighbor(const HashMap<uint64_t, int32_t> &p_selected, int32_t p_level, int32_t p_x, int32_t p_y, int32_t p_dx, int32_t p_dy, int32_t p_max_level) {
	int32_t nx = p_x + p_dx;
	int32_t ny = p_y + p_dy;
	for (int32_t lv = p_level + 1; lv <= p_max_level; lv++) {
		nx = (nx >= 0) ? (nx >> 1) : ((nx - 1) / 2);
		ny = (ny >= 0) ? (ny >> 1) : ((ny - 1) / 2);
		if (p_selected.has(pack_tile_key(lv, nx, ny))) {
			return true;
		}
	}
	return false;
}

bool node_has_children(const PackedInt32Array &p_ch_off, const PackedInt32Array &p_ch_idx, int32_t p_id) {
	const int32_t c0 = p_ch_off[p_id];
	const int32_t c1 = p_ch_off[p_id + 1];
	return c0 >= 0 && c1 > c0 && c1 <= p_ch_idx.size();
}

void push_roots(const PackedInt32Array &p_roots, int p_n, std::vector<int32_t> &r_stack) {
	for (int i = p_roots.size() - 1; i >= 0; i--) {
		if (p_roots[i] >= 0 && p_roots[i] < p_n) {
			r_stack.push_back(p_roots[i]);
		}
	}
}

void push_children(const PackedInt32Array &p_ch_off, const PackedInt32Array &p_ch_idx, int32_t p_id, int p_n, std::vector<int32_t> &r_stack) {
	if (!node_has_children(p_ch_off, p_ch_idx, p_id)) {
		return;
	}
	const int32_t c0 = p_ch_off[p_id];
	for (int32_t c = p_ch_off[p_id + 1] - 1; c >= c0; c--) {
		const int32_t child = p_ch_idx[c];
		if (child >= 0 && child < p_n) {
			r_stack.push_back(child);
		}
	}
}

struct QuadtreeSpec {
	PackedInt32Array roots;
	PackedInt32Array levels;
	PackedInt32Array xs;
	PackedInt32Array ys;
	PackedVector3Array bounds_min;
	PackedVector3Array bounds_max;
	PackedInt32Array children_offsets;
	PackedInt32Array children_indices;
	PackedFloat64Array split_ranges;
	Vector3 camera;
	double range_scale = 1.0;
	int32_t min_level = 0;
	int n = 0;
};

struct QuadtreeSelection {
	std::vector<int32_t> visible;
	HashMap<uint64_t, int32_t> tile_map;
	int32_t max_level = 0;
};

void parse_quadtree_spec(const Dictionary &p_spec, QuadtreeSpec &r_spec) {
	r_spec.roots = p_spec.get("roots", PackedInt32Array());
	r_spec.levels = p_spec.get("levels", PackedInt32Array());
	r_spec.xs = p_spec.get("xs", PackedInt32Array());
	r_spec.ys = p_spec.get("ys", PackedInt32Array());
	r_spec.bounds_min = p_spec.get("bounds_min", PackedVector3Array());
	r_spec.bounds_max = p_spec.get("bounds_max", PackedVector3Array());
	r_spec.children_offsets = p_spec.get("children_offsets", PackedInt32Array());
	r_spec.children_indices = p_spec.get("children_indices", PackedInt32Array());
	r_spec.split_ranges = p_spec.get("split_ranges", PackedFloat64Array());
	r_spec.camera = p_spec.get("camera", Vector3());
	r_spec.range_scale = double(p_spec.get("range_scale", 1.0));
	r_spec.min_level = int32_t(p_spec.get("min_level", 0));
	r_spec.n = r_spec.levels.size();
}

bool quadtree_spec_valid(const QuadtreeSpec &p_spec) {
	const int n = p_spec.n;
	return n != 0 && p_spec.xs.size() == n && p_spec.ys.size() == n && p_spec.bounds_min.size() == n && p_spec.bounds_max.size() == n && p_spec.children_offsets.size() == n + 1;
}

bool quadtree_node_splits(const QuadtreeSpec &p_spec, int32_t p_id) {
	if (!node_has_children(p_spec.children_offsets, p_spec.children_indices, p_id)) {
		return false;
	}
	const int range_idx = p_spec.levels[p_id] - p_spec.min_level;
	const double split_dist = (range_idx >= 0 && range_idx < p_spec.split_ranges.size()) ? p_spec.split_ranges[range_idx] * p_spec.range_scale : 0.0;
	return aabb_distance_to(p_spec.bounds_min[p_id], p_spec.bounds_max[p_id], p_spec.camera) < split_dist;
}

void traverse_quadtree(const QuadtreeSpec &p_spec, QuadtreeSelection &r_sel) {
	std::vector<int32_t> stack;
	stack.reserve(size_t(p_spec.roots.size()) * 4);
	push_roots(p_spec.roots, p_spec.n, stack);
	std::vector<uint8_t> seen(p_spec.n, 0);
	r_sel.max_level = p_spec.min_level;
	while (!stack.empty()) {
		const int32_t id = stack.back();
		stack.pop_back();
		if (seen[id] != 0) {
			continue;
		}
		seen[id] = 1;
		const int32_t lv = p_spec.levels[id];
		r_sel.max_level = std::max(r_sel.max_level, lv);
		if (quadtree_node_splits(p_spec, id)) {
			push_children(p_spec.children_offsets, p_spec.children_indices, id, p_spec.n, stack);
		} else {
			r_sel.visible.push_back(id);
			r_sel.tile_map.insert(pack_tile_key(lv, p_spec.xs[id], p_spec.ys[id]), id);
		}
	}
}

int32_t coarser_edge_mask(const HashMap<uint64_t, int32_t> &p_selected, int32_t p_level, int32_t p_x, int32_t p_y, int32_t p_max_level) {
	constexpr int32_t dirs[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
	int32_t mask = 0;
	for (int k = 0; k < 4; k++) {
		if (has_coarser_neighbor(p_selected, p_level, p_x, p_y, dirs[k][0], dirs[k][1], p_max_level)) {
			mask |= 1 << k;
		}
	}
	return mask;
}

Dictionary quadtree_result(const QuadtreeSpec &p_spec, const QuadtreeSelection &p_sel) {
	PackedInt32Array indices_out;
	PackedInt32Array flags_out;
	indices_out.resize(int(p_sel.visible.size()));
	flags_out.resize(int(p_sel.visible.size()));
	for (size_t i = 0; i < p_sel.visible.size(); i++) {
		const int32_t id = p_sel.visible[i];
		indices_out.set(int(i), id);
		flags_out.set(int(i), coarser_edge_mask(p_sel.tile_map, p_spec.levels[id], p_spec.xs[id], p_spec.ys[id], p_sel.max_level));
	}
	Dictionary out;
	out["node_indices"] = indices_out;
	out["edge_flags"] = flags_out;
	return out;
}

struct HlodSpec {
	PackedInt32Array roots;
	PackedInt32Array parents;
	PackedInt32Array levels;
	PackedVector3Array subtree_min;
	PackedVector3Array subtree_max;
	PackedVector3Array node_min;
	PackedVector3Array node_max;
	PackedByteArray has_record;
	PackedByteArray resident;
	PackedInt32Array children_offsets;
	PackedInt32Array children_indices;
	PackedInt32Array pinned;
	PackedFloat64Array level_ranges;
	Vector3 camera;
	Vector3 view_forward;
	double scale = 1.0;
	double outside_scale = 1.0;
	double prefetch = 0.0;
	double hysteresis = 0.0;
	double cos_half = -1.0;
	bool use_cone = false;
	int n = 0;

	double scale_for(const Vector3 &p_mn, const Vector3 &p_mx) const {
		return (use_cone && !view_cone_sees(camera, view_forward, cos_half, p_mn, p_mx)) ? outside_scale : scale;
	}

	double want_range(int32_t p_lv, double p_sc) const {
		const double base = (p_lv >= 0 && p_lv < level_ranges.size()) ? level_ranges[p_lv] : 0.0;
		return base * p_sc * (1.0 + prefetch);
	}

	bool subtree_out_of_range(int32_t p_id) const {
		const double sub_keep = want_range(levels[p_id], scale_for(subtree_min[p_id], subtree_max[p_id])) * (1.0 + hysteresis);
		return aabb_distance_to(subtree_min[p_id], subtree_max[p_id], camera) > sub_keep;
	}

	bool node_in_range(int32_t p_id) const {
		const double sc = scale_for(node_min[p_id], node_max[p_id]);
		const bool is_res = (p_id < resident.size() && resident[p_id] != 0);
		const double lim = want_range(levels[p_id], sc) * (is_res ? (1.0 + hysteresis) : 1.0);
		return aabb_distance_to(node_min[p_id], node_max[p_id], camera) <= lim;
	}
};

void parse_hlod_spec(const Dictionary &p_spec, HlodSpec &r_spec) {
	r_spec.roots = p_spec.get("roots", PackedInt32Array());
	r_spec.parents = p_spec.get("parents", PackedInt32Array());
	r_spec.levels = p_spec.get("levels", PackedInt32Array());
	r_spec.subtree_min = p_spec.get("subtree_min", PackedVector3Array());
	r_spec.subtree_max = p_spec.get("subtree_max", PackedVector3Array());
	r_spec.node_min = p_spec.get("node_min", PackedVector3Array());
	r_spec.node_max = p_spec.get("node_max", PackedVector3Array());
	r_spec.has_record = p_spec.get("has_record", PackedByteArray());
	r_spec.resident = p_spec.get("resident_flags", PackedByteArray());
	r_spec.children_offsets = p_spec.get("children_offsets", PackedInt32Array());
	r_spec.children_indices = p_spec.get("children_indices", PackedInt32Array());
	r_spec.pinned = p_spec.get("pinned_indices", PackedInt32Array());
	r_spec.level_ranges = p_spec.get("level_ranges", PackedFloat64Array());
	r_spec.n = r_spec.levels.size();
	r_spec.camera = p_spec.get("camera", Vector3());
	r_spec.scale = double(p_spec.get("range_scale", 1.0));
	r_spec.outside_scale = double(p_spec.get("outside_scale", r_spec.scale));
	r_spec.prefetch = double(p_spec.get("prefetch", 0.0));
	r_spec.hysteresis = double(p_spec.get("hysteresis", 0.0));
	r_spec.use_cone = bool(p_spec.get("use_view_cone", false)) && r_spec.outside_scale < r_spec.scale;
	r_spec.view_forward = Vector3(p_spec.get("view_forward", Vector3(0, 0, -1))).normalized();
	r_spec.cos_half = double(p_spec.get("view_cos_half_angle", -1.0));
}

bool hlod_spec_valid(const HlodSpec &p_spec) {
	const int n = p_spec.n;
	return n != 0 && p_spec.parents.size() == n && p_spec.subtree_min.size() == n && p_spec.subtree_max.size() == n && p_spec.node_min.size() == n && p_spec.node_max.size() == n && p_spec.has_record.size() == n && p_spec.children_offsets.size() == n + 1;
}

void mark_wanted_by_distance(const HlodSpec &p_spec, std::vector<uint8_t> &r_wanted) {
	std::vector<int32_t> stack;
	std::vector<uint8_t> seen(p_spec.n, 0);
	push_roots(p_spec.roots, p_spec.n, stack);
	while (!stack.empty()) {
		const int32_t id = stack.back();
		stack.pop_back();
		if (seen[id] != 0) {
			continue;
		}
		seen[id] = 1;
		if (p_spec.subtree_out_of_range(id)) {
			continue;
		}
		if (p_spec.has_record[id] != 0 && p_spec.node_in_range(id)) {
			r_wanted[id] = 1;
		}
		push_children(p_spec.children_offsets, p_spec.children_indices, id, p_spec.n, stack);
	}
}

void mark_pinned_wanted(const HlodSpec &p_spec, std::vector<uint8_t> &r_wanted) {
	for (int i = 0; i < p_spec.pinned.size(); i++) {
		if (p_spec.pinned[i] >= 0 && p_spec.pinned[i] < p_spec.n) {
			r_wanted[p_spec.pinned[i]] = 1;
		}
	}
}

void close_wanted_ancestors(const HlodSpec &p_spec, std::vector<uint8_t> &r_wanted) {
	const int n = p_spec.n;
	for (int i = 0; i < n; i++) {
		if (r_wanted[i] == 0) {
			continue;
		}
		int32_t p = p_spec.parents[i];
		int guard = 0;
		while (p >= 0 && p < n && r_wanted[p] == 0 && guard++ < 64) {
			r_wanted[p] = 1;
			p = p_spec.parents[p];
		}
	}
}

} // namespace

Dictionary select_quadtree_lod_batch(const Dictionary &p_spec) {
	QuadtreeSpec spec;
	parse_quadtree_spec(p_spec, spec);
	if (!quadtree_spec_valid(spec)) {
		Dictionary out;
		out["node_indices"] = PackedInt32Array();
		out["edge_flags"] = PackedInt32Array();
		return out;
	}
	QuadtreeSelection sel;
	traverse_quadtree(spec, sel);
	return quadtree_result(spec, sel);
}

PackedInt32Array select_hlod_nodes_batch(const Dictionary &p_spec) {
	PackedInt32Array out;
	HlodSpec spec;
	parse_hlod_spec(p_spec, spec);
	if (!hlod_spec_valid(spec)) {
		return out;
	}
	std::vector<uint8_t> wanted(spec.n, 0);
	mark_wanted_by_distance(spec, wanted);
	mark_pinned_wanted(spec, wanted);
	close_wanted_ancestors(spec, wanted);
	for (int i = 0; i < spec.n; i++) {
		if (wanted[i] != 0) {
			out.push_back(i);
		}
	}
	return out;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::select_quadtree_lod_batch(const Dictionary &p_spec) {
	return GardenBaker::select_quadtree_lod_batch(p_spec);
}

PackedInt32Array GardenTextureBaker::select_hlod_nodes_batch(const Dictionary &p_spec) {
	return GardenBaker::select_hlod_nodes_batch(p_spec);
}
