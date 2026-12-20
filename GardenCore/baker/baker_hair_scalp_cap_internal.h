/**************************************************************************/
/*  baker_hair_scalp_cap_internal.h                                       */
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
#include <unordered_map>
#include <vector>

namespace GardenBaker {
namespace scalp_cap_detail {

constexpr int64_t k_max_shell_cells = 4096;
constexpr int64_t k_max_cell_coord = 100000000;
constexpr int k_min_projected_points = 16;
constexpr int k_max_subdiv = 32;
constexpr double k_tri_area_eps_sq = 1e-18;
constexpr double k_default_bind_cell = 0.02;

struct Vec3d {
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
};

inline Vec3d operator+(const Vec3d &p_a, const Vec3d &p_b) {
	return { p_a.x + p_b.x, p_a.y + p_b.y, p_a.z + p_b.z };
}

inline Vec3d operator-(const Vec3d &p_a, const Vec3d &p_b) {
	return { p_a.x - p_b.x, p_a.y - p_b.y, p_a.z - p_b.z };
}

inline Vec3d operator*(const Vec3d &p_a, double p_s) {
	return { p_a.x * p_s, p_a.y * p_s, p_a.z * p_s };
}

inline Vec3d operator/(const Vec3d &p_a, double p_s) {
	return { p_a.x / p_s, p_a.y / p_s, p_a.z / p_s };
}

inline double dot(const Vec3d &p_a, const Vec3d &p_b) {
	return p_a.x * p_b.x + p_a.y * p_b.y + p_a.z * p_b.z;
}

inline Vec3d cross(const Vec3d &p_a, const Vec3d &p_b) {
	return {
		p_a.y * p_b.z - p_a.z * p_b.y,
		p_a.z * p_b.x - p_a.x * p_b.z,
		p_a.x * p_b.y - p_a.y * p_b.x,
	};
}

inline double length_sq(const Vec3d &p_v) {
	return dot(p_v, p_v);
}

inline double length(const Vec3d &p_v) {
	return std::sqrt(length_sq(p_v));
}

inline bool is_finite_v(const Vec3d &p_v) {
	return std::isfinite(p_v.x) && std::isfinite(p_v.y) && std::isfinite(p_v.z);
}

inline Vec3d normalized(const Vec3d &p_v) {
	const double l = length(p_v);
	return l > 0.0 ? p_v / l : Vec3d{};
}

inline double smoothstep01(double p_t) {
	const double c = std::clamp(p_t, 0.0, 1.0);
	return c * c * (3.0 - 2.0 * c);
}

struct CellKey {
	int32_t x = 0;
	int32_t y = 0;
	int32_t z = 0;

	bool operator==(const CellKey &p_other) const {
		return x == p_other.x && y == p_other.y && z == p_other.z;
	}
};

struct CellKeyHash {
	size_t operator()(const CellKey &p_k) const {
		const uint64_t hx = uint64_t(uint32_t(p_k.x)) * 73856093ULL;
		const uint64_t hy = uint64_t(uint32_t(p_k.y)) * 19349663ULL;
		const uint64_t hz = uint64_t(uint32_t(p_k.z)) * 83492791ULL;
		return size_t(hx ^ hy ^ hz);
	}
};

struct SkinTri {
	Vec3d a;
	Vec3d b;
	Vec3d c;
	int32_t orig_index = -1;
};

struct ClosestResult {
	Vec3d point;
	double u = 0.0;
	double v = 0.0;
	double w = 0.0;
};

struct NearestHit {
	bool found = false;
	int32_t orig_tri = -1;
	Vec3d point;
	double u = 0.0;
	double v = 0.0;
	double w = 0.0;
	double dist_sq = 0.0;
};

struct RootAcc {
	Vec3d sum;
	int32_t count = 0;
};

struct ScalpCapConfig {
	int32_t max_strands = 12000;
	int32_t max_threads = 0;
	double reach = 0.01;
	double root_reach = 0.03;
	double up = 0.5;
	double lift = 0.0006;
	double radius = 0.004;
	double step = 0.002;
	double fade_mm = 0.0;
	double hold_mm = 0.0;
	double bind_cell = k_default_bind_cell;
	double bind_reach = 0.0;
	bool has_bind_reach = false;
};

struct ScalpCapInput {
	ScalpCapConfig cfg;
	std::vector<SkinTri> tris;
	std::vector<Vec3d> strand_points;
	int32_t strand_count = 0;
	int32_t strand_point_count = 1;
	int32_t take_strands = 0;
	int32_t proj_per_strand = 1;
};

struct CapVertex {
	Vec3d pos;
	Vec3d normal;
	double density = 0.0;
	double keep = 0.0;
};

struct ScalpCapStats {
	int64_t points_projected = 0;
	int64_t beyond_reach = 0;
	int64_t off_scalp = 0;
	int64_t roots_off_skin = 0;
	int64_t unbound_count = 0;
};

struct ScalpCapOutput {
	std::vector<CapVertex> verts;
	std::vector<float> uv_y;
	std::vector<int32_t> skin_tri;
	std::vector<float> skin_bary;
	ScalpCapStats stats;
};

using TriCellMap = std::unordered_map<CellKey, std::vector<int32_t>, CellKeyHash>;
using RootCellMap = std::unordered_map<CellKey, RootAcc, CellKeyHash>;
using PointCellMap = std::unordered_map<CellKey, std::vector<int32_t>, CellKeyHash>;

class SkinGrid {
public:
	const std::vector<SkinTri> *tris = nullptr;
	double cell = k_default_bind_cell;
	TriCellMap cells;
	std::vector<int32_t> overflow_tris;

	void build(const std::vector<SkinTri> &p_tris, double p_cell);
	NearestHit nearest(const Vec3d &p_query, double p_max_dist) const;

private:
	void insert_tri(int32_t p_local_idx, const SkinTri &p_tri);
	void scan_list(const std::vector<int32_t> &p_list, const Vec3d &p_query, NearestHit &r_best) const;
	void scan_shell(const CellKey &p_c, int32_t p_s, const Vec3d &p_q, NearestHit &r_best, int64_t &r_visited) const;
};

class PointGrid {
public:
	const std::vector<Vec3d> *points = nullptr;
	double cell = 0.004;
	double radius_sq = 0.000016;
	PointCellMap cells;

	void build(const std::vector<Vec3d> &p_points, double p_cell);
	bool near_triangle(const SkinTri &p_tri) const;
	double density(const Vec3d &p_query) const;
	double nearest_dist_sq(const Vec3d &p_query, double p_hold_sq) const;
};

struct SubdivParams {
	const SkinTri *tri = nullptr;
	int div = 1;
	Vec3d norm;
	double keep = 0.0;
	double lift = 0.0;
	const PointGrid *grid = nullptr;
};

bool to_cell_key(const Vec3d &p_pos, double p_cell, CellKey &r_key);
bool cell_box_within_cap(const CellKey &p_lo, const CellKey &p_hi, int64_t p_cap);
ClosestResult closest_on_triangle(const Vec3d &p_p, const Vec3d &p_a, const Vec3d &p_b, const Vec3d &p_c);
double neighbour_root_weight(const RootCellMap &p_roots, const Vec3d &p_q, double p_cell, double p_r_sq);
Vec3d tri_oriented_normal(const SkinTri &p_tri, const Vec3d &p_centre);
void emit_subdivided_tri(const SubdivParams &p_s, std::vector<CapVertex> &r_out);

} // namespace scalp_cap_detail
} // namespace GardenBaker
