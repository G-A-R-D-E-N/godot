/**************************************************************************/
/*  baker_hair_skin.cpp                                                   */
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

#include "baker_hair_skin.h"

#include "garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace GardenBaker {
namespace {

constexpr double k_default_cell_size = 0.02;
constexpr double k_default_reach = 0.03;
constexpr double k_degenerate_cross_sq = 1e-18;
constexpr double k_max_coord_cells = 1e9;
constexpr int64_t k_max_tri_axis_cells = 256;
constexpr int64_t k_max_tri_cells = 4096;
constexpr int64_t k_max_shell_steps = 32;
constexpr int64_t k_max_shell_cells = 4096;
constexpr int64_t k_chunk_size = 64;

struct Vec3d {
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
};

Vec3d vec3_sub(const Vec3d &p_a, const Vec3d &p_b) {
	return { p_a.x - p_b.x, p_a.y - p_b.y, p_a.z - p_b.z };
}

Vec3d vec3_add(const Vec3d &p_a, const Vec3d &p_b) {
	return { p_a.x + p_b.x, p_a.y + p_b.y, p_a.z + p_b.z };
}

Vec3d vec3_scale(const Vec3d &p_a, double p_s) {
	return { p_a.x * p_s, p_a.y * p_s, p_a.z * p_s };
}

double vec3_dot(const Vec3d &p_a, const Vec3d &p_b) {
	return p_a.x * p_b.x + p_a.y * p_b.y + p_a.z * p_b.z;
}

Vec3d vec3_cross(const Vec3d &p_a, const Vec3d &p_b) {
	return {
		p_a.y * p_b.z - p_a.z * p_b.y,
		p_a.z * p_b.x - p_a.x * p_b.z,
		p_a.x * p_b.y - p_a.y * p_b.x,
	};
}

double vec3_len_sq(const Vec3d &p_a) {
	return vec3_dot(p_a, p_a);
}

double vec3_dist_sq(const Vec3d &p_a, const Vec3d &p_b) {
	return vec3_len_sq(vec3_sub(p_a, p_b));
}

bool vec3_is_finite(const Vec3d &p_v) {
	return std::isfinite(p_v.x) && std::isfinite(p_v.y) && std::isfinite(p_v.z);
}

struct SkinTri {
	Vec3d a;
	Vec3d b;
	Vec3d c;
	int32_t orig_index = -1;
};

struct ClosestHit {
	Vec3d point;
	double u = 0.0;
	double v = 0.0;
	double w = 0.0;
	double dist_sq = 0.0;
	int32_t tri_index = -1;
	bool found = false;
};

struct CellKey {
	int64_t x = 0;
	int64_t y = 0;
	int64_t z = 0;

	bool operator==(const CellKey &p_other) const {
		return x == p_other.x && y == p_other.y && z == p_other.z;
	}

	bool operator<(const CellKey &p_other) const {
		if (x != p_other.x) {
			return x < p_other.x;
		}
		if (y != p_other.y) {
			return y < p_other.y;
		}
		return z < p_other.z;
	}
};

struct CellEntry {
	CellKey key;
	uint32_t tri_idx = 0;
};

struct CellBucket {
	CellKey key;
	uint32_t offset = 0;
	uint32_t count = 0;
};

struct HairSkinGrid {
	double cell_size = k_default_cell_size;
	double inv_cell = 1.0 / k_default_cell_size;
	Vec3d mesh_min{ std::numeric_limits<double>::max(), std::numeric_limits<double>::max(), std::numeric_limits<double>::max() };
	Vec3d mesh_max{ std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest() };
	CellKey grid_min{ std::numeric_limits<int64_t>::max(), std::numeric_limits<int64_t>::max(), std::numeric_limits<int64_t>::max() };
	CellKey grid_max{ std::numeric_limits<int64_t>::lowest(), std::numeric_limits<int64_t>::lowest(), std::numeric_limits<int64_t>::lowest() };
	std::vector<SkinTri> tris;
	std::vector<uint32_t> overflow_tris;
	std::vector<CellBucket> buckets;
	std::vector<uint32_t> tri_list;
	std::vector<int32_t> hash_table;
	size_t hash_mask = 0;
};

struct HairSkinSpec {
	PackedFloat32Array positions;
	PackedInt32Array indices;
	PackedFloat32Array queries;
	double reach = k_default_reach;
	double cell_size = k_default_cell_size;
	int max_threads = 0;
};

struct HairSkinOutputs {
	PackedInt32Array tri_indices;
	PackedFloat32Array nearest_positions;
	PackedFloat32Array distances;
	PackedFloat32Array barycentrics;
	int32_t *tri_ptr = nullptr;
	float *nearest_ptr = nullptr;
	float *dist_ptr = nullptr;
	float *bary_ptr = nullptr;
};

struct QueryProbe {
	Vec3d q;
	double reach = 0.0;
	ClosestHit best;
};

struct QueryTaskContext {
	const HairSkinGrid *grid = nullptr;
	const float *queries = nullptr;
	int64_t query_count = 0;
	double reach = 0.0;
	HairSkinOutputs *outputs = nullptr;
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

bool is_numeric_variant(const Variant &p_val) {
	const Variant::Type t = p_val.get_type();
	return t == Variant::FLOAT || t == Variant::INT;
}

bool parse_spec(const Dictionary &p_spec, HairSkinSpec &r_spec) {
	if (!p_spec.has("positions") || !p_spec.has("indices") || !p_spec.has("queries")) {
		return false;
	}
	const Variant pos_var = p_spec.get("positions", Variant());
	const Variant idx_var = p_spec.get("indices", Variant());
	const Variant qry_var = p_spec.get("queries", Variant());
	if (pos_var.get_type() != Variant::PACKED_FLOAT32_ARRAY ||
			idx_var.get_type() != Variant::PACKED_INT32_ARRAY ||
			qry_var.get_type() != Variant::PACKED_FLOAT32_ARRAY) {
		return false;
	}
	r_spec.positions = pos_var;
	r_spec.indices = idx_var;
	r_spec.queries = qry_var;
	if (r_spec.positions.size() < 9 || (r_spec.positions.size() % 3) != 0) {
		return false;
	}
	if (r_spec.indices.size() < 3 || (r_spec.indices.size() % 3) != 0) {
		return false;
	}
	if ((r_spec.queries.size() % 3) != 0) {
		return false;
	}
	if (p_spec.has("reach")) {
		const Variant reach_var = p_spec.get("reach", Variant());
		if (!is_numeric_variant(reach_var)) {
			return false;
		}
		r_spec.reach = double(reach_var);
	}
	if (p_spec.has("cell_size")) {
		const Variant cell_var = p_spec.get("cell_size", Variant());
		if (!is_numeric_variant(cell_var)) {
			return false;
		}
		r_spec.cell_size = double(cell_var);
	}
	r_spec.max_threads = int(p_spec.get("max_threads", 0));
	if (!std::isfinite(r_spec.reach) || r_spec.reach < 0.0) {
		return false;
	}
	if (!std::isfinite(r_spec.cell_size) || r_spec.cell_size <= 0.0) {
		return false;
	}
	return true;
}

Vec3d read_pos(const float *p_ptr, int64_t p_vertex) {
	const int64_t base = p_vertex * 3;
	return { double(p_ptr[base]), double(p_ptr[base + 1]), double(p_ptr[base + 2]) };
}

void expand_bounds(const Vec3d &p_v, Vec3d &r_min, Vec3d &r_max) {
	r_min.x = std::min(r_min.x, p_v.x);
	r_min.y = std::min(r_min.y, p_v.y);
	r_min.z = std::min(r_min.z, p_v.z);
	r_max.x = std::max(r_max.x, p_v.x);
	r_max.y = std::max(r_max.y, p_v.y);
	r_max.z = std::max(r_max.z, p_v.z);
}

bool extract_triangles(const HairSkinSpec &p_spec, HairSkinGrid &r_grid) {
	const int64_t vert_count = p_spec.positions.size() / 3;
	const int64_t tri_count = p_spec.indices.size() / 3;
	const float *pos_ptr = p_spec.positions.ptr();
	const int32_t *idx_ptr = p_spec.indices.ptr();

	r_grid.cell_size = p_spec.cell_size;
	r_grid.inv_cell = 1.0 / p_spec.cell_size;
	if (!std::isfinite(r_grid.inv_cell) || r_grid.inv_cell <= 0.0) {
		return false;
	}
	r_grid.tris.reserve(size_t(tri_count));

	for (int64_t t = 0; t < tri_count; t++) {
		const int32_t i0 = idx_ptr[t * 3 + 0];
		const int32_t i1 = idx_ptr[t * 3 + 1];
		const int32_t i2 = idx_ptr[t * 3 + 2];
		if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= vert_count || i1 >= vert_count || i2 >= vert_count) {
			return false;
		}
		const Vec3d a = read_pos(pos_ptr, i0);
		const Vec3d b = read_pos(pos_ptr, i1);
		const Vec3d c = read_pos(pos_ptr, i2);
		if (!vec3_is_finite(a) || !vec3_is_finite(b) || !vec3_is_finite(c)) {
			continue;
		}
		const double cross_sq = vec3_len_sq(vec3_cross(vec3_sub(b, a), vec3_sub(c, a)));
		if (!(cross_sq > k_degenerate_cross_sq)) {
			continue;
		}
		expand_bounds(a, r_grid.mesh_min, r_grid.mesh_max);
		expand_bounds(b, r_grid.mesh_min, r_grid.mesh_max);
		expand_bounds(c, r_grid.mesh_min, r_grid.mesh_max);
		r_grid.tris.push_back(SkinTri{ a, b, c, int32_t(t) });
	}
	return true;
}

bool vec_fits_grid(const Vec3d &p_v, double p_inv_cell) {
	return std::abs(p_v.x) * p_inv_cell <= k_max_coord_cells &&
			std::abs(p_v.y) * p_inv_cell <= k_max_coord_cells &&
			std::abs(p_v.z) * p_inv_cell <= k_max_coord_cells;
}

CellKey cell_of(const Vec3d &p_v, double p_inv_cell) {
	return {
		int64_t(std::floor(p_v.x * p_inv_cell)),
		int64_t(std::floor(p_v.y * p_inv_cell)),
		int64_t(std::floor(p_v.z * p_inv_cell)),
	};
}

void expand_cell_bounds(const CellKey &p_k, CellKey &r_min, CellKey &r_max) {
	r_min.x = std::min(r_min.x, p_k.x);
	r_min.y = std::min(r_min.y, p_k.y);
	r_min.z = std::min(r_min.z, p_k.z);
	r_max.x = std::max(r_max.x, p_k.x);
	r_max.y = std::max(r_max.y, p_k.y);
	r_max.z = std::max(r_max.z, p_k.z);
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
	const int64_t dx = hi.x - lo.x + 1;
	const int64_t dy = hi.y - lo.y + 1;
	const int64_t dz = hi.z - lo.z + 1;
	if (dx > k_max_tri_axis_cells || dy > k_max_tri_axis_cells || dz > k_max_tri_axis_cells || (dx * dy * dz) > k_max_tri_cells) {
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

struct Bary2d {
	double u = 0.0;
	double v = 0.0;
};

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

ClosestHit closest_on_triangle(const Vec3d &p_q, const SkinTri &p_tri) {
	const Vec3d &a = p_tri.a;
	const Vec3d &b = p_tri.b;
	const Vec3d &c = p_tri.c;
	const Vec3d ab = vec3_sub(b, a);
	const Vec3d ac = vec3_sub(c, a);
	const Vec3d ap = vec3_sub(p_q, a);
	const double d1 = vec3_dot(ab, ap);
	const double d2 = vec3_dot(ac, ap);
	if (d1 <= 0.0 && d2 <= 0.0) {
		return make_hit(p_q, a, { 1.0, 0.0 }, p_tri.orig_index);
	}

	const Vec3d bp = vec3_sub(p_q, b);
	const double d3 = vec3_dot(ab, bp);
	const double d4 = vec3_dot(ac, bp);
	if (d3 >= 0.0 && d4 <= d3) {
		return make_hit(p_q, b, { 0.0, 1.0 }, p_tri.orig_index);
	}

	const double vc = d1 * d4 - d3 * d2;
	if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
		const double t = (d1 - d3 != 0.0) ? (d1 / (d1 - d3)) : 0.0;
		return make_hit(p_q, vec3_add(a, vec3_scale(ab, t)), { 1.0 - t, t }, p_tri.orig_index);
	}

	const Vec3d cp = vec3_sub(p_q, c);
	const double d5 = vec3_dot(ab, cp);
	const double d6 = vec3_dot(ac, cp);
	if (d6 >= 0.0 && d5 <= d6) {
		return make_hit(p_q, c, { 0.0, 0.0 }, p_tri.orig_index);
	}

	const double vb = d5 * d2 - d1 * d6;
	if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
		const double t = (d2 - d6 != 0.0) ? (d2 / (d2 - d6)) : 0.0;
		return make_hit(p_q, vec3_add(a, vec3_scale(ac, t)), { 1.0 - t, 0.0 }, p_tri.orig_index);
	}

	const double va = d3 * d6 - d5 * d4;
	if (va <= 0.0 && (d4 - d3) >= 0.0 && (d5 - d6) >= 0.0) {
		const double den = (d4 - d3) + (d5 - d6);
		const double t = (den != 0.0) ? ((d4 - d3) / den) : 0.0;
		return make_hit(p_q, vec3_add(b, vec3_scale(vec3_sub(c, b), t)), { 0.0, 1.0 - t }, p_tri.orig_index);
	}

	const double sum = va + vb + vc;
	if (sum == 0.0) {
		return make_hit(p_q, a, { 1.0, 0.0 }, p_tri.orig_index);
	}
	const double inv = 1.0 / sum;
	const double sv = vb * inv;
	const double sw = vc * inv;
	const Vec3d pt = vec3_add(a, vec3_add(vec3_scale(ab, sv), vec3_scale(ac, sw)));
	return make_hit(p_q, pt, { 1.0 - sv - sw, sv }, p_tri.orig_index);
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
				const int64_t zlo = p_center.z - p_r;
				if (zlo >= z0 && zlo <= z1) {
					scan_cell(p_grid, CellKey{ x, y, zlo }, r_probe);
				}
				const int64_t zhi = p_center.z + p_r;
				if (zhi >= z0 && zhi <= z1) {
					scan_cell(p_grid, CellKey{ x, y, zhi }, r_probe);
				}
			}
		}
	}
}

int64_t axis_dist_to_range(int64_t p_c, int64_t p_lo, int64_t p_hi) {
	if (p_c < p_lo) {
		return p_lo - p_c;
	}
	if (p_c > p_hi) {
		return p_c - p_hi;
	}
	return 0;
}

int64_t chebyshev_dist_to_box(const CellKey &p_c, const CellKey &p_lo, const CellKey &p_hi) {
	return std::max({
			axis_dist_to_range(p_c.x, p_lo.x, p_hi.x),
			axis_dist_to_range(p_c.y, p_lo.y, p_hi.y),
			axis_dist_to_range(p_c.z, p_lo.z, p_hi.z),
	});
}

int64_t chebyshev_max_to_box(const CellKey &p_c, const CellKey &p_lo, const CellKey &p_hi) {
	return std::max({
			std::max(std::abs(p_c.x - p_lo.x), std::abs(p_c.x - p_hi.x)),
			std::max(std::abs(p_c.y - p_lo.y), std::abs(p_c.y - p_hi.y)),
			std::max(std::abs(p_c.z - p_lo.z), std::abs(p_c.z - p_hi.z)),
	});
}

void scan_all_tris(const HairSkinGrid &p_grid, QueryProbe &r_probe) {
	for (const SkinTri &tri : p_grid.tris) {
		update_best_hit(tri, r_probe);
	}
}

bool axis_within_reach(double p_q, double p_lo, double p_hi, double p_reach) {
	return p_q >= p_lo - p_reach && p_q <= p_hi + p_reach;
}

bool within_mesh_reach(const HairSkinGrid &p_grid, const Vec3d &p_q, double p_reach) {
	return axis_within_reach(p_q.x, p_grid.mesh_min.x, p_grid.mesh_max.x, p_reach) &&
			axis_within_reach(p_q.y, p_grid.mesh_min.y, p_grid.mesh_max.y, p_reach) &&
			axis_within_reach(p_q.z, p_grid.mesh_min.z, p_grid.mesh_max.z, p_reach);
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

void write_query_output(const QueryTaskContext &p_ctx, int64_t p_index, const ClosestHit &p_hit) {
	HairSkinOutputs *out = p_ctx.outputs;
	const int64_t v_base = p_index * 3;
	if (!p_hit.found) {
		out->tri_ptr[p_index] = -1;
		out->dist_ptr[p_index] = float(p_ctx.reach);
		out->nearest_ptr[v_base + 0] = 0.0f;
		out->nearest_ptr[v_base + 1] = 0.0f;
		out->nearest_ptr[v_base + 2] = 0.0f;
		out->bary_ptr[v_base + 0] = 0.0f;
		out->bary_ptr[v_base + 1] = 0.0f;
		out->bary_ptr[v_base + 2] = 0.0f;
		return;
	}
	out->tri_ptr[p_index] = p_hit.tri_index;
	out->dist_ptr[p_index] = float(std::sqrt(p_hit.dist_sq));
	out->nearest_ptr[v_base + 0] = float(p_hit.point.x);
	out->nearest_ptr[v_base + 1] = float(p_hit.point.y);
	out->nearest_ptr[v_base + 2] = float(p_hit.point.z);
	out->bary_ptr[v_base + 0] = float(p_hit.u);
	out->bary_ptr[v_base + 1] = float(p_hit.v);
	out->bary_ptr[v_base + 2] = float(p_hit.w);
}

void query_chunk_worker(void *p_userdata, uint32_t p_chunk) {
	const auto *ctx = static_cast<const QueryTaskContext *>(p_userdata);
	const int64_t start = int64_t(p_chunk) * k_chunk_size;
	const int64_t end = std::min(start + k_chunk_size, ctx->query_count);
	for (int64_t i = start; i < end; i++) {
		QueryProbe probe;
		probe.q = read_pos(ctx->queries, i);
		probe.reach = ctx->reach;
		query_single_point(*ctx->grid, probe);
		write_query_output(*ctx, i, probe.best);
	}
}

bool allocate_outputs(int64_t p_query_count, HairSkinOutputs &r_out) {
	if (r_out.tri_indices.resize(p_query_count) != OK ||
			r_out.nearest_positions.resize(p_query_count * 3) != OK ||
			r_out.distances.resize(p_query_count) != OK ||
			r_out.barycentrics.resize(p_query_count * 3) != OK) {
		return false;
	}
	r_out.tri_ptr = r_out.tri_indices.ptrw();
	r_out.nearest_ptr = r_out.nearest_positions.ptrw();
	r_out.dist_ptr = r_out.distances.ptrw();
	r_out.bary_ptr = r_out.barycentrics.ptrw();
	return true;
}

void dispatch_queries(QueryTaskContext &r_ctx, int p_max_threads) {
	if (r_ctx.query_count <= 0) {
		return;
	}
	const int64_t chunks = (r_ctx.query_count + k_chunk_size - 1) / k_chunk_size;
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	const bool nested = pool &&
			(pool->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
					pool->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);
	if (chunks <= 1 || p_max_threads == 1 || !pool || nested || pool->get_thread_count() <= 1) {
		for (int64_t c = 0; c < chunks; c++) {
			query_chunk_worker(&r_ctx, uint32_t(c));
		}
		return;
	}
	const int cap = std::max(1, std::min(int(chunks), pool->get_thread_count()));
	const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(
			&query_chunk_worker,
			&r_ctx,
			int(chunks),
			tasks,
			true,
			"GardenBakerHairSkin");
	pool->wait_for_group_task_completion(gid);
}

Dictionary pack_result(const HairSkinOutputs &p_outputs, int64_t p_query_count) {
	int64_t hit_count = 0;
	for (int64_t i = 0; i < p_query_count; i++) {
		if (p_outputs.tri_ptr[i] >= 0) {
			hit_count++;
		}
	}
	Dictionary result;
	result["ok"] = true;
	result["tri_indices"] = p_outputs.tri_indices;
	result["nearest_positions"] = p_outputs.nearest_positions;
	result["distances"] = p_outputs.distances;
	result["barycentrics"] = p_outputs.barycentrics;
	result["hit_count"] = hit_count;
	return result;
}

} // namespace

Dictionary project_hair_skin_v1(const Dictionary &p_spec) {
	Dictionary fail;
	fail["ok"] = false;

	HairSkinSpec spec;
	if (!parse_spec(p_spec, spec)) {
		return fail;
	}

	HairSkinGrid grid;
	if (!extract_triangles(spec, grid)) {
		return fail;
	}
	build_spatial_hash(grid);

	const int64_t query_count = spec.queries.size() / 3;
	HairSkinOutputs outputs;
	if (!allocate_outputs(query_count, outputs)) {
		return fail;
	}

	QueryTaskContext ctx;
	ctx.grid = &grid;
	ctx.queries = spec.queries.ptr();
	ctx.query_count = query_count;
	ctx.reach = spec.reach;
	ctx.outputs = &outputs;

	dispatch_queries(ctx, spec.max_threads);
	return pack_result(outputs, query_count);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::project_hair_skin_v1(const Dictionary &p_spec) {
	return GardenBaker::project_hair_skin_v1(p_spec);
}
