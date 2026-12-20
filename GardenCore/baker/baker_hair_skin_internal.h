/**************************************************************************/
/*  baker_hair_skin_internal.h                                            */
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

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace GardenBaker {
namespace hair_skin_detail {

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

inline Vec3d vec3_sub(const Vec3d &p_a, const Vec3d &p_b) {
	return { p_a.x - p_b.x, p_a.y - p_b.y, p_a.z - p_b.z };
}

inline Vec3d vec3_add(const Vec3d &p_a, const Vec3d &p_b) {
	return { p_a.x + p_b.x, p_a.y + p_b.y, p_a.z + p_b.z };
}

inline Vec3d vec3_scale(const Vec3d &p_a, double p_s) {
	return { p_a.x * p_s, p_a.y * p_s, p_a.z * p_s };
}

inline double vec3_dot(const Vec3d &p_a, const Vec3d &p_b) {
	return p_a.x * p_b.x + p_a.y * p_b.y + p_a.z * p_b.z;
}

inline Vec3d vec3_cross(const Vec3d &p_a, const Vec3d &p_b) {
	return {
		p_a.y * p_b.z - p_a.z * p_b.y,
		p_a.z * p_b.x - p_a.x * p_b.z,
		p_a.x * p_b.y - p_a.y * p_b.x,
	};
}

inline double vec3_len_sq(const Vec3d &p_a) {
	return vec3_dot(p_a, p_a);
}

inline double vec3_dist_sq(const Vec3d &p_a, const Vec3d &p_b) {
	return vec3_len_sq(vec3_sub(p_a, p_b));
}

inline bool vec3_is_finite(const Vec3d &p_v) {
	return std::isfinite(p_v.x) && std::isfinite(p_v.y) && std::isfinite(p_v.z);
}

inline Vec3d read_pos(const float *p_ptr, int64_t p_vertex) {
	const int64_t base = p_vertex * 3;
	return { double(p_ptr[base]), double(p_ptr[base + 1]), double(p_ptr[base + 2]) };
}

inline void expand_bounds(const Vec3d &p_v, Vec3d &r_min, Vec3d &r_max) {
	r_min.x = std::min(r_min.x, p_v.x);
	r_min.y = std::min(r_min.y, p_v.y);
	r_min.z = std::min(r_min.z, p_v.z);
	r_max.x = std::max(r_max.x, p_v.x);
	r_max.y = std::max(r_max.y, p_v.y);
	r_max.z = std::max(r_max.z, p_v.z);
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

struct QueryProbe {
	Vec3d q;
	double reach = 0.0;
	ClosestHit best;
};

inline bool vec_fits_grid(const Vec3d &p_v, double p_inv_cell) {
	return std::abs(p_v.x) * p_inv_cell <= k_max_coord_cells &&
			std::abs(p_v.y) * p_inv_cell <= k_max_coord_cells &&
			std::abs(p_v.z) * p_inv_cell <= k_max_coord_cells;
}

inline CellKey cell_of(const Vec3d &p_v, double p_inv_cell) {
	return {
		int64_t(std::floor(p_v.x * p_inv_cell)),
		int64_t(std::floor(p_v.y * p_inv_cell)),
		int64_t(std::floor(p_v.z * p_inv_cell)),
	};
}

inline void expand_cell_bounds(const CellKey &p_k, CellKey &r_min, CellKey &r_max) {
	r_min.x = std::min(r_min.x, p_k.x);
	r_min.y = std::min(r_min.y, p_k.y);
	r_min.z = std::min(r_min.z, p_k.z);
	r_max.x = std::max(r_max.x, p_k.x);
	r_max.y = std::max(r_max.y, p_k.y);
	r_max.z = std::max(r_max.z, p_k.z);
}

inline int64_t axis_dist_to_range(int64_t p_c, int64_t p_lo, int64_t p_hi) {
	if (p_c < p_lo) {
		return p_lo - p_c;
	}
	if (p_c > p_hi) {
		return p_c - p_hi;
	}
	return 0;
}

inline int64_t chebyshev_dist_to_box(const CellKey &p_c, const CellKey &p_lo, const CellKey &p_hi) {
	return std::max({
			axis_dist_to_range(p_c.x, p_lo.x, p_hi.x),
			axis_dist_to_range(p_c.y, p_lo.y, p_hi.y),
			axis_dist_to_range(p_c.z, p_lo.z, p_hi.z),
	});
}

inline int64_t chebyshev_max_to_box(const CellKey &p_c, const CellKey &p_lo, const CellKey &p_hi) {
	return std::max({
			std::max(std::abs(p_c.x - p_lo.x), std::abs(p_c.x - p_hi.x)),
			std::max(std::abs(p_c.y - p_lo.y), std::abs(p_c.y - p_hi.y)),
			std::max(std::abs(p_c.z - p_lo.z), std::abs(p_c.z - p_hi.z)),
	});
}

inline bool axis_within_reach(double p_q, double p_lo, double p_hi, double p_reach) {
	return p_q >= p_lo - p_reach && p_q <= p_hi + p_reach;
}

inline bool within_mesh_reach(const HairSkinGrid &p_grid, const Vec3d &p_q, double p_reach) {
	return axis_within_reach(p_q.x, p_grid.mesh_min.x, p_grid.mesh_max.x, p_reach) &&
			axis_within_reach(p_q.y, p_grid.mesh_min.y, p_grid.mesh_max.y, p_reach) &&
			axis_within_reach(p_q.z, p_grid.mesh_min.z, p_grid.mesh_max.z, p_reach);
}

void build_spatial_hash(HairSkinGrid &r_grid);
void query_single_point(const HairSkinGrid &p_grid, QueryProbe &r_probe);

} // namespace hair_skin_detail
} // namespace GardenBaker
