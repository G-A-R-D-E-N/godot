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
	return proj >= dist * p_cos_half - radius * sin_half;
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

} // namespace

Dictionary select_quadtree_lod_batch(const Dictionary &p_spec) {
	Dictionary out;
	const PackedInt32Array roots = p_spec.get("roots", PackedInt32Array());
	const PackedInt32Array levels = p_spec.get("levels", PackedInt32Array());
	const PackedInt32Array xs = p_spec.get("xs", PackedInt32Array());
	const PackedInt32Array ys = p_spec.get("ys", PackedInt32Array());
	const PackedVector3Array bmin = p_spec.get("bounds_min", PackedVector3Array());
	const PackedVector3Array bmax = p_spec.get("bounds_max", PackedVector3Array());
	const PackedInt32Array ch_off = p_spec.get("children_offsets", PackedInt32Array());
	const PackedInt32Array ch_idx = p_spec.get("children_indices", PackedInt32Array());
	const PackedFloat64Array split_ranges = p_spec.get("split_ranges", PackedFloat64Array());
	const Vector3 cam = p_spec.get("camera", Vector3());
	const double range_scale = double(p_spec.get("range_scale", 1.0));
	const int32_t min_level = int32_t(p_spec.get("min_level", 0));

	const int n = levels.size();
	if (n == 0 || xs.size() != n || ys.size() != n || bmin.size() != n || bmax.size() != n || ch_off.size() != n + 1) {
		out["node_indices"] = PackedInt32Array();
		out["edge_flags"] = PackedInt32Array();
		return out;
	}

	std::vector<int32_t> stack;
	stack.reserve(size_t(roots.size()) * 4);
	for (int i = roots.size() - 1; i >= 0; i--) {
		const int32_t r = roots[i];
		if (r >= 0 && r < n) {
			stack.push_back(r);
		}
	}

	std::vector<int32_t> visible;
	HashMap<uint64_t, int32_t> tile_map;
	int32_t max_level = min_level;
	while (!stack.empty()) {
		const int32_t id = stack.back();
		stack.pop_back();
		const int32_t lv = levels[id];
		max_level = std::max(max_level, lv);
		const int32_t c0 = ch_off[id];
		const int32_t c1 = ch_off[id + 1];
		const bool has_children = (c0 >= 0 && c1 > c0 && c1 <= ch_idx.size());
		const int range_idx = lv - min_level;
		const double split_dist = (range_idx >= 0 && range_idx < split_ranges.size()) ? split_ranges[range_idx] * range_scale : 0.0;
		const double dist = aabb_distance_to(bmin[id], bmax[id], cam);
		if (has_children && dist < split_dist) {
			for (int32_t c = c1 - 1; c >= c0; c--) {
				const int32_t child = ch_idx[c];
				if (child >= 0 && child < n) {
					stack.push_back(child);
				}
			}
		} else {
			visible.push_back(id);
			tile_map.insert(pack_tile_key(lv, xs[id], ys[id]), id);
		}
	}

	PackedInt32Array indices_out;
	PackedInt32Array flags_out;
	indices_out.resize(int(visible.size()));
	flags_out.resize(int(visible.size()));
	for (size_t i = 0; i < visible.size(); i++) {
		const int32_t id = visible[i];
		const int32_t lv = levels[id];
		const int32_t x = xs[id];
		const int32_t y = ys[id];
		int32_t mask = 0;
		if (has_coarser_neighbor(tile_map, lv, x, y, 1, 0, max_level)) {
			mask |= 1;
		}
		if (has_coarser_neighbor(tile_map, lv, x, y, -1, 0, max_level)) {
			mask |= 2;
		}
		if (has_coarser_neighbor(tile_map, lv, x, y, 0, 1, max_level)) {
			mask |= 4;
		}
		if (has_coarser_neighbor(tile_map, lv, x, y, 0, -1, max_level)) {
			mask |= 8;
		}
		indices_out.set(int(i), id);
		flags_out.set(int(i), mask);
	}
	out["node_indices"] = indices_out;
	out["edge_flags"] = flags_out;
	return out;
}

PackedInt32Array select_hlod_nodes_batch(const Dictionary &p_spec) {
	PackedInt32Array out;
	const PackedInt32Array roots = p_spec.get("roots", PackedInt32Array());
	const PackedInt32Array parents = p_spec.get("parents", PackedInt32Array());
	const PackedInt32Array levels = p_spec.get("levels", PackedInt32Array());
	const PackedVector3Array sub_min = p_spec.get("subtree_min", PackedVector3Array());
	const PackedVector3Array sub_max = p_spec.get("subtree_max", PackedVector3Array());
	const PackedVector3Array node_min = p_spec.get("node_min", PackedVector3Array());
	const PackedVector3Array node_max = p_spec.get("node_max", PackedVector3Array());
	const PackedByteArray has_rec = p_spec.get("has_record", PackedByteArray());
	const PackedByteArray resident = p_spec.get("resident_flags", PackedByteArray());
	const PackedInt32Array ch_off = p_spec.get("children_offsets", PackedInt32Array());
	const PackedInt32Array ch_idx = p_spec.get("children_indices", PackedInt32Array());
	const PackedInt32Array pinned = p_spec.get("pinned_indices", PackedInt32Array());
	const PackedFloat64Array level_ranges = p_spec.get("level_ranges", PackedFloat64Array());

	const int n = levels.size();
	if (n == 0 || parents.size() != n || sub_min.size() != n || sub_max.size() != n || node_min.size() != n || node_max.size() != n || has_rec.size() != n || ch_off.size() != n + 1) {
		return out;
	}

	const Vector3 cam = p_spec.get("camera", Vector3());
	const double scale = double(p_spec.get("range_scale", 1.0));
	const double outside_scale = double(p_spec.get("outside_scale", scale));
	const double prefetch = double(p_spec.get("prefetch", 0.0));
	const double hysteresis = double(p_spec.get("hysteresis", 0.0));
	const bool use_cone = bool(p_spec.get("use_view_cone", false)) && outside_scale < scale;
	const Vector3 view_fwd = Vector3(p_spec.get("view_forward", Vector3(0, 0, -1))).normalized();
	const double cos_half = double(p_spec.get("view_cos_half_angle", -1.0));

	auto scale_for = [&](const Vector3 &p_mn, const Vector3 &p_mx) {
		return (use_cone && !view_cone_sees(cam, view_fwd, cos_half, p_mn, p_mx)) ? outside_scale : scale;
	};
	auto want_range = [&](int32_t p_lv, double p_sc) {
		const double base = (p_lv >= 0 && p_lv < level_ranges.size()) ? level_ranges[p_lv] : 0.0;
		return base * p_sc * (1.0 + prefetch);
	};

	std::vector<uint8_t> wanted(n, 0);
	std::vector<int32_t> stack;
	for (int i = roots.size() - 1; i >= 0; i--) {
		if (roots[i] >= 0 && roots[i] < n) {
			stack.push_back(roots[i]);
		}
	}
	while (!stack.empty()) {
		const int32_t id = stack.back();
		stack.pop_back();
		const int32_t lv = levels[id];
		const double sub_keep = want_range(lv, scale_for(sub_min[id], sub_max[id])) * (1.0 + hysteresis);
		if (aabb_distance_to(sub_min[id], sub_max[id], cam) > sub_keep) {
			continue;
		}
		if (has_rec[id] != 0) {
			const double sc = scale_for(node_min[id], node_max[id]);
			const bool is_res = (id < resident.size() && resident[id] != 0);
			const double lim = want_range(lv, sc) * (is_res ? (1.0 + hysteresis) : 1.0);
			if (aabb_distance_to(node_min[id], node_max[id], cam) <= lim) {
				wanted[id] = 1;
			}
		}
		const int32_t c0 = ch_off[id];
		const int32_t c1 = ch_off[id + 1];
		if (c0 >= 0 && c1 > c0 && c1 <= ch_idx.size()) {
			for (int32_t c = c1 - 1; c >= c0; c--) {
				const int32_t child = ch_idx[c];
				if (child >= 0 && child < n) {
					stack.push_back(child);
				}
			}
		}
	}
	for (int i = 0; i < pinned.size(); i++) {
		if (pinned[i] >= 0 && pinned[i] < n) {
			wanted[pinned[i]] = 1;
		}
	}
	// Ancestor closure: every wanted node keeps its ancestor chain wanted.
	for (int i = 0; i < n; i++) {
		if (wanted[i] == 0) {
			continue;
		}
		int32_t p = parents[i];
		int guard = 0;
		while (p >= 0 && p < n && wanted[p] == 0 && guard++ < 64) {
			wanted[p] = 1;
			p = parents[p];
		}
	}
	for (int i = 0; i < n; i++) {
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
