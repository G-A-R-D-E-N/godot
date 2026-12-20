/**************************************************************************/
/*  baker_hair_skin_grid.cpp                                              */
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

#include "baker_hair_skin_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace GardenBaker {
namespace hair_skin_detail {
namespace {

struct Bary2d {
	double u = 0.0;
	double v = 0.0;
};

struct TriVoronoiState {
	const Vec3d &q;
	const SkinTri &tri;
	Vec3d ab;
	Vec3d ac;
	double d1 = 0.0;
	double d2 = 0.0;
	double d3 = 0.0;
	double d4 = 0.0;
	double d5 = 0.0;
	double d6 = 0.0;
	double va = 0.0;
	double vb = 0.0;
	double vc = 0.0;
};

uint64_t hash_cell_key(const CellKey &p_k) {
	uint64_t h = uint64_t(p_k.x) * 0x9E3779B97F4A7C15ULL;
	h ^= uint64_t(p_k.y) * 0xBF58476D1CE4E5B9ULL;
	h ^= uint64_t(p_k.z) * 0x94D049BB133111EBULL;
	h ^= h >> 30;
	h *= 0xBF58476D1CE4E5B9ULL;
	h ^= h >> 27;
	h *= 0x94D049BB133111EBULL;
	h ^= h >> 31;
	return h;
}

bool tri_fits_cell_budget(const CellKey &p_lo, const CellKey &p_hi) {
	const int64_t dx = p_hi.x - p_lo.x + 1;
	const int64_t dy = p_hi.y - p_lo.y + 1;
	const int64_t dz = p_hi.z - p_lo.z + 1;
	return dx <= k_max_tri_axis_cells && dy <= k_max_tri_axis_cells &&
			dz <= k_max_tri_axis_cells && (dx * dy * dz) <= k_max_tri_cells;
}

void append_tri_cells(uint32_t p_tri_idx, HairSkinGrid &r_grid, std::vector<CellEntry> &r_entries) {
	const SkinTri &tri = r_grid.tris[p_tri_idx];
	Vec3d tri_min = tri.a;
	Vec3d tri_max = tri.a;
	expand_bounds(tri.b, tri_min, tri_max);
	expand_bounds(tri.c, tri_min, tri_max);
	if (!vec_fits_grid(tri_min, r_grid.inv_cell) || !vec_fits_grid(tri_max, r_grid.inv_cell)) {
		r_grid.overflow_tris.push_back(p_tri_idx);
		return;
	}
	const CellKey lo = cell_of(tri_min, r_grid.inv_cell);
	const CellKey hi = cell_of(tri_max, r_grid.inv_cell);
	if (!tri_fits_cell_budget(lo, hi)) {
		r_grid.overflow_tris.push_back(p_tri_idx);
		return;
	}
	expand_cell_bounds(lo, r_grid.grid_min, r_grid.grid_max);
	expand_cell_bounds(hi, r_grid.grid_min, r_grid.grid_max);
	for (int64_t x = lo.x; x <= hi.x; x++) {
		for (int64_t y = lo.y; y <= hi.y; y++) {
			for (int64_t z = lo.z; z <= hi.z; z++) {
				r_entries.push_back(CellEntry{ CellKey{ x, y, z }, p_tri_idx });
			}
		}
	}
}

void build_hash_table(HairSkinGrid &r_grid) {
	if (r_grid.buckets.empty()) {
		return;
	}
	size_t cap = 16;
	const size_t min_cap = r_grid.buckets.size() * 2;
	while (cap < min_cap) {
		cap <<= 1;
	}
	r_grid.hash_table.assign(cap, -1);
	r_grid.hash_mask = cap - 1;
	for (size_t i = 0; i < r_grid.buckets.size(); i++) {
		size_t slot = size_t(hash_cell_key(r_grid.buckets[i].key)) & r_grid.hash_mask;
		while (r_grid.hash_table[slot] >= 0) {
			slot = (slot + 1) & r_grid.hash_mask;
		}
		r_grid.hash_table[slot] = int32_t(i);
	}
}

const CellBucket *find_bucket(const HairSkinGrid &p_grid, const CellKey &p_key) {
	if (p_grid.hash_table.empty()) {
		return nullptr;
	}
	size_t slot = size_t(hash_cell_key(p_key)) & p_grid.hash_mask;
	while (true) {
		const int32_t idx = p_grid.hash_table[slot];
		if (idx < 0) {
			return nullptr;
		}
		if (p_grid.buckets[idx].key == p_key) {
			return &p_grid.buckets[idx];
		}
		slot = (slot + 1) & p_grid.hash_mask;
	}
}

ClosestHit make_hit(const Vec3d &p_q, const Vec3d &p_pt, const Bary2d &p_uv, int32_t p_tri) {
	ClosestHit hit;
	hit.point = p_pt;
	hit.u = p_uv.u;
	hit.v = p_uv.v;
	hit.w = 1.0 - p_uv.u - p_uv.v;
	hit.dist_sq = vec3_dist_sq(p_pt, p_q);
	hit.tri_index = p_tri;
	hit.found = true;
	return hit;
}

double safe_ratio(double p_num, double p_den) {
	return (p_den != 0.0) ? (p_num / p_den) : 0.0;
}

bool try_region_ab(TriVoronoiState &r_st, ClosestHit &r_out) {
	const Vec3d ap = vec3_sub(r_st.q, r_st.tri.a);
	r_st.d1 = vec3_dot(r_st.ab, ap);
	r_st.d2 = vec3_dot(r_st.ac, ap);
	if (r_st.d1 <= 0.0 && r_st.d2 <= 0.0) {
		r_out = make_hit(r_st.q, r_st.tri.a, { 1.0, 0.0 }, r_st.tri.orig_index);
		return true;
	}
	const Vec3d bp = vec3_sub(r_st.q, r_st.tri.b);
	r_st.d3 = vec3_dot(r_st.ab, bp);
	r_st.d4 = vec3_dot(r_st.ac, bp);
	if (r_st.d3 >= 0.0 && r_st.d4 <= r_st.d3) {
		r_out = make_hit(r_st.q, r_st.tri.b, { 0.0, 1.0 }, r_st.tri.orig_index);
		return true;
	}
	r_st.vc = r_st.d1 * r_st.d4 - r_st.d3 * r_st.d2;
	if (r_st.vc <= 0.0 && r_st.d1 >= 0.0 && r_st.d3 <= 0.0) {
		const double t = safe_ratio(r_st.d1, r_st.d1 - r_st.d3);
		r_out = make_hit(r_st.q, vec3_add(r_st.tri.a, vec3_scale(r_st.ab, t)), { 1.0 - t, t }, r_st.tri.orig_index);
		return true;
	}
	return false;
}

bool try_region_c_edges(TriVoronoiState &r_st, ClosestHit &r_out) {
	const Vec3d cp = vec3_sub(r_st.q, r_st.tri.c);
	r_st.d5 = vec3_dot(r_st.ab, cp);
	r_st.d6 = vec3_dot(r_st.ac, cp);
	if (r_st.d6 >= 0.0 && r_st.d5 <= r_st.d6) {
		r_out = make_hit(r_st.q, r_st.tri.c, { 0.0, 0.0 }, r_st.tri.orig_index);
		return true;
	}
	r_st.vb = r_st.d5 * r_st.d2 - r_st.d1 * r_st.d6;
	if (r_st.vb <= 0.0 && r_st.d2 >= 0.0 && r_st.d6 <= 0.0) {
		const double t = safe_ratio(r_st.d2, r_st.d2 - r_st.d6);
		r_out = make_hit(r_st.q, vec3_add(r_st.tri.a, vec3_scale(r_st.ac, t)), { 1.0 - t, 0.0 }, r_st.tri.orig_index);
		return true;
	}
	r_st.va = r_st.d3 * r_st.d6 - r_st.d5 * r_st.d4;
	if (r_st.va <= 0.0 && (r_st.d4 - r_st.d3) >= 0.0 && (r_st.d5 - r_st.d6) >= 0.0) {
		const double t = safe_ratio(r_st.d4 - r_st.d3, (r_st.d4 - r_st.d3) + (r_st.d5 - r_st.d6));
		r_out = make_hit(r_st.q, vec3_add(r_st.tri.b, vec3_scale(vec3_sub(r_st.tri.c, r_st.tri.b), t)), { 0.0, 1.0 - t }, r_st.tri.orig_index);
		return true;
	}
	return false;
}

ClosestHit closest_interior(const TriVoronoiState &p_st) {
	const double sum = p_st.va + p_st.vb + p_st.vc;
	if (sum == 0.0) {
		return make_hit(p_st.q, p_st.tri.a, { 1.0, 0.0 }, p_st.tri.orig_index);
	}
	const double inv = 1.0 / sum;
	const double sv = p_st.vb * inv;
	const double sw = p_st.vc * inv;
	const Vec3d pt = vec3_add(p_st.tri.a, vec3_add(vec3_scale(p_st.ab, sv), vec3_scale(p_st.ac, sw)));
	return make_hit(p_st.q, pt, { 1.0 - sv - sw, sv }, p_st.tri.orig_index);
}

ClosestHit closest_on_triangle(const Vec3d &p_q, const SkinTri &p_tri) {
	TriVoronoiState st{ p_q, p_tri, vec3_sub(p_tri.b, p_tri.a), vec3_sub(p_tri.c, p_tri.a) };
	ClosestHit out;
	if (try_region_ab(st, out) || try_region_c_edges(st, out)) {
		return out;
	}
	return closest_interior(st);
}

void update_best_hit(const SkinTri &p_tri, QueryProbe &r_probe) {
	const ClosestHit cand = closest_on_triangle(r_probe.q, p_tri);
	if (r_probe.best.found) {
		if (cand.dist_sq < r_probe.best.dist_sq) {
			r_probe.best = cand;
		}
		return;
	}
	const double reach_sq = r_probe.reach * r_probe.reach;
	const bool within = (r_probe.reach == 0.0) ? (cand.dist_sq <= 0.0) : (cand.dist_sq < reach_sq);
	if (within) {
		r_probe.best = cand;
	}
}

void scan_cell(const HairSkinGrid &p_grid, const CellKey &p_key, QueryProbe &r_probe) {
	const CellBucket *bucket = find_bucket(p_grid, p_key);
	if (!bucket) {
		return;
	}
	const uint32_t end = bucket->offset + bucket->count;
	for (uint32_t i = bucket->offset; i < end; i++) {
		update_best_hit(p_grid.tris[p_grid.tri_list[i]], r_probe);
	}
}

void scan_shell_z_caps(const HairSkinGrid &p_grid, const CellKey &p_xy, int64_t p_zlo, int64_t p_zhi, int64_t p_z0, int64_t p_z1, QueryProbe &r_probe) {
	if (p_zlo >= p_z0 && p_zlo <= p_z1) {
		scan_cell(p_grid, CellKey{ p_xy.x, p_xy.y, p_zlo }, r_probe);
	}
	if (p_zhi >= p_z0 && p_zhi <= p_z1) {
		scan_cell(p_grid, CellKey{ p_xy.x, p_xy.y, p_zhi }, r_probe);
	}
}

void scan_shell(const HairSkinGrid &p_grid, const CellKey &p_center, int64_t p_r, QueryProbe &r_probe) {
	const int64_t x0 = std::max(p_center.x - p_r, p_grid.grid_min.x);
	const int64_t x1 = std::min(p_center.x + p_r, p_grid.grid_max.x);
	const int64_t y0 = std::max(p_center.y - p_r, p_grid.grid_min.y);
	const int64_t y1 = std::min(p_center.y + p_r, p_grid.grid_max.y);
	const int64_t z0 = std::max(p_center.z - p_r, p_grid.grid_min.z);
	const int64_t z1 = std::min(p_center.z + p_r, p_grid.grid_max.z);
	if (x0 > x1 || y0 > y1 || z0 > z1) {
		return;
	}
	for (int64_t x = x0; x <= x1; x++) {
		const bool on_x = std::abs(x - p_center.x) == p_r;
		for (int64_t y = y0; y <= y1; y++) {
			if (on_x || std::abs(y - p_center.y) == p_r) {
				for (int64_t z = z0; z <= z1; z++) {
					scan_cell(p_grid, CellKey{ x, y, z }, r_probe);
				}
			} else {
				scan_shell_z_caps(p_grid, CellKey{ x, y, 0 }, p_center.z - p_r, p_center.z + p_r, z0, z1, r_probe);
			}
		}
	}
}

void scan_all_tris(const HairSkinGrid &p_grid, QueryProbe &r_probe) {
	for (const SkinTri &tri : p_grid.tris) {
		update_best_hit(tri, r_probe);
	}
}

int64_t reach_to_cell_radius(double p_reach, double p_inv_cell) {
	const double reach_d = std::ceil(p_reach * p_inv_cell);
	if (reach_d >= double(INT64_MAX / 2)) {
		return INT64_MAX / 2;
	}
	return std::max<int64_t>(1, int64_t(reach_d));
}

double shell_cell_count(int64_t p_r) {
	if (p_r <= 0) {
		return 1.0;
	}
	const double dr = double(p_r);
	return 24.0 * dr * dr + 2.0;
}

double shell_cell_budget(const HairSkinGrid &p_grid) {
	return std::min(double(k_max_shell_cells), double(p_grid.tris.size()) * 4.0);
}

bool shell_hit_confirmed(const QueryProbe &p_probe, int64_t p_r, double p_cell_size) {
	if (!p_probe.best.found) {
		return false;
	}
	const double safe_lb = std::max(0.0, double(p_r) - 1e-6) * p_cell_size;
	return p_probe.best.dist_sq <= safe_lb * safe_lb;
}

void scan_shell_or_center(const HairSkinGrid &p_grid, const CellKey &p_center, int64_t p_r, QueryProbe &r_probe) {
	if (p_r == 0) {
		scan_cell(p_grid, p_center, r_probe);
	} else {
		scan_shell(p_grid, p_center, p_r, r_probe);
	}
}

void scan_overflow_tris(const HairSkinGrid &p_grid, QueryProbe &r_probe) {
	for (uint32_t idx : p_grid.overflow_tris) {
		update_best_hit(p_grid.tris[idx], r_probe);
	}
}

void search_shells(const HairSkinGrid &p_grid, const CellKey &p_center, int64_t p_r_start, int64_t p_r_limit, QueryProbe &r_probe) {
	const double cell_budget = shell_cell_budget(p_grid);
	if (shell_cell_count(p_r_start) > cell_budget) {
		scan_all_tris(p_grid, r_probe);
		return;
	}
	const int64_t r_shell_end = std::min(p_r_limit, p_r_start + k_max_shell_steps);
	double visited_cells = 0.0;
	for (int64_t r = p_r_start; r <= r_shell_end; r++) {
		const double shell_cells = shell_cell_count(r);
		if (visited_cells + shell_cells > cell_budget) {
			scan_all_tris(p_grid, r_probe);
			return;
		}
		visited_cells += shell_cells;
		scan_shell_or_center(p_grid, p_center, r, r_probe);
		if (shell_hit_confirmed(r_probe, r, p_grid.cell_size)) {
			return;
		}
	}
	if (r_shell_end < p_r_limit) {
		scan_all_tris(p_grid, r_probe);
	}
}

} // namespace

void build_spatial_hash(HairSkinGrid &r_grid) {
	if (r_grid.tris.empty()) {
		return;
	}
	std::vector<CellEntry> entries;
	entries.reserve(r_grid.tris.size() * 2);
	for (uint32_t t = 0; t < uint32_t(r_grid.tris.size()); t++) {
		append_tri_cells(t, r_grid, entries);
	}
	if (entries.empty()) {
		return;
	}
	std::sort(entries.begin(), entries.end(), [](const CellEntry &p_a, const CellEntry &p_b) {
		if (!(p_a.key == p_b.key)) {
			return p_a.key < p_b.key;
		}
		return p_a.tri_idx < p_b.tri_idx;
	});
	r_grid.tri_list.resize(entries.size());
	for (size_t i = 0; i < entries.size(); i++) {
		r_grid.tri_list[i] = entries[i].tri_idx;
		if (r_grid.buckets.empty() || !(r_grid.buckets.back().key == entries[i].key)) {
			r_grid.buckets.push_back(CellBucket{ entries[i].key, uint32_t(i), 1 });
		} else {
			r_grid.buckets.back().count++;
		}
	}
	build_hash_table(r_grid);
}

void query_single_point(const HairSkinGrid &p_grid, QueryProbe &r_probe) {
	if (p_grid.tris.empty() || !vec3_is_finite(r_probe.q)) {
		return;
	}
	if (!within_mesh_reach(p_grid, r_probe.q, r_probe.reach)) {
		return;
	}
	scan_overflow_tris(p_grid, r_probe);
	if (p_grid.buckets.empty()) {
		return;
	}
	if (!vec_fits_grid(r_probe.q, p_grid.inv_cell)) {
		scan_all_tris(p_grid, r_probe);
		return;
	}
	const CellKey center = cell_of(r_probe.q, p_grid.inv_cell);
	const int64_t reach_cells = reach_to_cell_radius(r_probe.reach, p_grid.inv_cell);
	const int64_t r_start = chebyshev_dist_to_box(center, p_grid.grid_min, p_grid.grid_max);
	const int64_t r_bound = chebyshev_max_to_box(center, p_grid.grid_min, p_grid.grid_max);
	const int64_t r_limit = std::min(reach_cells, r_bound);
	if (r_start > r_limit) {
		return;
	}
	search_shells(p_grid, center, r_start, r_limit, r_probe);
}

} // namespace hair_skin_detail
} // namespace GardenBaker
