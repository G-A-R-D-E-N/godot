/**************************************************************************/
/*  baker_hair_scalp_cap_grid.cpp                                         */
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

#include "baker_hair_scalp_cap_internal.h"

namespace GardenBaker {
namespace scalp_cap_detail {

namespace {

bool scalar_to_coord(double p_v, double p_cell, int32_t &r_out) {
	const double s = std::floor(p_v / p_cell);
	if (!std::isfinite(s) || std::fabs(s) > double(k_max_cell_coord)) {
		return false;
	}
	r_out = int32_t(s);
	return true;
}

Vec3d tri_min(const SkinTri &p_tri) {
	return {
		std::min(p_tri.a.x, std::min(p_tri.b.x, p_tri.c.x)),
		std::min(p_tri.a.y, std::min(p_tri.b.y, p_tri.c.y)),
		std::min(p_tri.a.z, std::min(p_tri.b.z, p_tri.c.z)),
	};
}

Vec3d tri_max(const SkinTri &p_tri) {
	return {
		std::max(p_tri.a.x, std::max(p_tri.b.x, p_tri.c.x)),
		std::max(p_tri.a.y, std::max(p_tri.b.y, p_tri.c.y)),
		std::max(p_tri.a.z, std::max(p_tri.b.z, p_tri.c.z)),
	};
}

bool on_shell_face(const CellKey &p_k, const CellKey &p_c, int32_t p_shell) {
	const int64_t dx = std::abs(int64_t(p_k.x) - int64_t(p_c.x));
	const int64_t dy = std::abs(int64_t(p_k.y) - int64_t(p_c.y));
	const int64_t dz = std::abs(int64_t(p_k.z) - int64_t(p_c.z));
	return std::max(dx, std::max(dy, dz)) == int64_t(p_shell);
}

struct ClosestTerms {
	Vec3d ab;
	Vec3d ac;
	double d1 = 0.0;
	double d2 = 0.0;
	double d3 = 0.0;
	double d4 = 0.0;
	double d5 = 0.0;
	double d6 = 0.0;
};

ClosestTerms make_terms(const Vec3d &p_p, const Vec3d &p_a, const Vec3d &p_b, const Vec3d &p_c) {
	const Vec3d ab = p_b - p_a;
	const Vec3d ac = p_c - p_a;
	const Vec3d ap = p_p - p_a;
	const Vec3d bp = p_p - p_b;
	const Vec3d cp = p_p - p_c;
	return { ab, ac, dot(ab, ap), dot(ac, ap), dot(ab, bp), dot(ac, bp), dot(ab, cp), dot(ac, cp) };
}

double safe_ratio(double p_num, double p_den) {
	return p_den != 0.0 ? p_num / p_den : 0.0;
}

bool closest_edge_region(const Vec3d &p_a, const Vec3d &p_b, const Vec3d &p_c, const ClosestTerms &p_t, ClosestResult &r_out) {
	const double vc = p_t.d1 * p_t.d4 - p_t.d3 * p_t.d2;
	if (vc <= 0.0 && p_t.d1 >= 0.0 && p_t.d3 <= 0.0) {
		const double s = safe_ratio(p_t.d1, p_t.d1 - p_t.d3);
		r_out = { p_a + p_t.ab * s, 1.0 - s, s, 0.0 };
		return true;
	}
	const double vb = p_t.d5 * p_t.d2 - p_t.d1 * p_t.d6;
	if (vb <= 0.0 && p_t.d2 >= 0.0 && p_t.d6 <= 0.0) {
		const double s = safe_ratio(p_t.d2, p_t.d2 - p_t.d6);
		r_out = { p_a + p_t.ac * s, 1.0 - s, 0.0, s };
		return true;
	}
	const double va = p_t.d3 * p_t.d6 - p_t.d5 * p_t.d4;
	if (va <= 0.0 && (p_t.d4 - p_t.d3) >= 0.0 && (p_t.d5 - p_t.d6) >= 0.0) {
		const double s = safe_ratio(p_t.d4 - p_t.d3, (p_t.d4 - p_t.d3) + (p_t.d5 - p_t.d6));
		r_out = { p_b + (p_c - p_b) * s, 0.0, 1.0 - s, s };
		return true;
	}
	return false;
}

double add_cell_density(const std::vector<Vec3d> &p_pts, const std::vector<int32_t> &p_list, const Vec3d &p_q, double p_r_sq) {
	double sum = 0.0;
	for (int32_t idx : p_list) {
		const double w = 1.0 - length_sq(p_pts[size_t(idx)] - p_q) / p_r_sq;
		if (w > 0.0) {
			sum += w * w;
		}
	}
	return sum;
}

void push_cap_tri(const SubdivParams &p_s, const Vec3d &p_p0, const Vec3d &p_p1, const Vec3d &p_p2, std::vector<CapVertex> &r_out) {
	const double d0 = p_s.grid->density(p_p0);
	const double d1 = p_s.grid->density(p_p1);
	const double d2 = p_s.grid->density(p_p2);
	if (d0 <= 0.0 && d1 <= 0.0 && d2 <= 0.0) {
		return;
	}
	const Vec3d offset = p_s.norm * p_s.lift;
	r_out.push_back({ p_p0 + offset, p_s.norm, d0, p_s.keep });
	r_out.push_back({ p_p1 + offset, p_s.norm, d1, p_s.keep });
	r_out.push_back({ p_p2 + offset, p_s.norm, d2, p_s.keep });
}

Vec3d subdiv_point(const SubdivParams &p_s, int p_i, int p_j) {
	const double u = double(p_i) / double(p_s.div);
	const double v = double(p_j) / double(p_s.div);
	return p_s.tri->a + (p_s.tri->b - p_s.tri->a) * u + (p_s.tri->c - p_s.tri->a) * v;
}

} // namespace

bool to_cell_key(const Vec3d &p_pos, double p_cell, CellKey &r_key) {
	if (!(p_cell > 0.0) || !is_finite_v(p_pos)) {
		return false;
	}
	return scalar_to_coord(p_pos.x, p_cell, r_key.x) &&
			scalar_to_coord(p_pos.y, p_cell, r_key.y) &&
			scalar_to_coord(p_pos.z, p_cell, r_key.z);
}

bool cell_box_within_cap(const CellKey &p_lo, const CellKey &p_hi, int64_t p_cap) {
	const int64_t dx = int64_t(p_hi.x) - int64_t(p_lo.x) + 1;
	const int64_t dy = int64_t(p_hi.y) - int64_t(p_lo.y) + 1;
	const int64_t dz = int64_t(p_hi.z) - int64_t(p_lo.z) + 1;
	if (dx <= 0 || dy <= 0 || dz <= 0 || dx > p_cap || dy > p_cap || dz > p_cap) {
		return false;
	}
	if (dx > p_cap / dy) {
		return false;
	}
	return (dx * dy) <= (p_cap / dz);
}

ClosestResult closest_on_triangle(const Vec3d &p_p, const Vec3d &p_a, const Vec3d &p_b, const Vec3d &p_c) {
	const ClosestTerms t = make_terms(p_p, p_a, p_b, p_c);
	if (t.d1 <= 0.0 && t.d2 <= 0.0) {
		return { p_a, 1.0, 0.0, 0.0 };
	}
	if (t.d3 >= 0.0 && t.d4 <= t.d3) {
		return { p_b, 0.0, 1.0, 0.0 };
	}
	if (t.d6 >= 0.0 && t.d5 <= t.d6) {
		return { p_c, 0.0, 0.0, 1.0 };
	}
	ClosestResult edge;
	if (closest_edge_region(p_a, p_b, p_c, t, edge)) {
		return edge;
	}
	const double vc = t.d1 * t.d4 - t.d3 * t.d2;
	const double vb = t.d5 * t.d2 - t.d1 * t.d6;
	const double va = t.d3 * t.d6 - t.d5 * t.d4;
	const double sum = va + vb + vc;
	if (sum == 0.0) {
		return { p_a, 1.0, 0.0, 0.0 };
	}
	const double sv = vb / sum;
	const double sw = vc / sum;
	return { p_a + t.ab * sv + t.ac * sw, 1.0 - sv - sw, sv, sw };
}

void SkinGrid::build(const std::vector<SkinTri> &p_tris, double p_cell) {
	tris = &p_tris;
	cell = p_cell;
	cells.clear();
	overflow_tris.clear();
	for (size_t i = 0; i < p_tris.size(); i++) {
		insert_tri(int32_t(i), p_tris[i]);
	}
}

void SkinGrid::insert_tri(int32_t p_local_idx, const SkinTri &p_tri) {
	CellKey lo, hi;
	if (!to_cell_key(tri_min(p_tri), cell, lo) || !to_cell_key(tri_max(p_tri), cell, hi) || !cell_box_within_cap(lo, hi, k_max_shell_cells)) {
		overflow_tris.push_back(p_local_idx);
		return;
	}
	for (int32_t x = lo.x; x <= hi.x; x++) {
		for (int32_t y = lo.y; y <= hi.y; y++) {
			for (int32_t z = lo.z; z <= hi.z; z++) {
				cells[{ x, y, z }].push_back(p_local_idx);
			}
		}
	}
}

void SkinGrid::scan_list(const std::vector<int32_t> &p_list, const Vec3d &p_query, NearestHit &r_best) const {
	for (int32_t idx : p_list) {
		const SkinTri &tri = (*tris)[size_t(idx)];
		const ClosestResult c = closest_on_triangle(p_query, tri.a, tri.b, tri.c);
		const double d2 = length_sq(c.point - p_query);
		if (!(d2 < r_best.dist_sq)) {
			continue;
		}
		r_best = { true, tri.orig_index, c.point, c.u, c.v, c.w, d2 };
	}
}

void SkinGrid::scan_shell(const CellKey &p_c, int32_t p_s, const Vec3d &p_q, NearestHit &r_best, int64_t &r_visited) const {
	for (int32_t x = p_c.x - p_s; x <= p_c.x + p_s && r_visited < k_max_shell_cells; x++) {
		for (int32_t y = p_c.y - p_s; y <= p_c.y + p_s && r_visited < k_max_shell_cells; y++) {
			for (int32_t z = p_c.z - p_s; z <= p_c.z + p_s && r_visited < k_max_shell_cells; z++) {
				const CellKey k{ x, y, z };
				if (!on_shell_face(k, p_c, p_s)) {
					continue;
				}
				r_visited++;
				const auto it = cells.find(k);
				if (it != cells.end()) {
					scan_list(it->second, p_q, r_best);
				}
			}
		}
	}
}

NearestHit SkinGrid::nearest(const Vec3d &p_query, double p_max_dist) const {
	NearestHit best;
	best.dist_sq = p_max_dist * p_max_dist;
	if (!tris || tris->empty() || !(p_max_dist >= 0.0)) {
		return best;
	}
	scan_list(overflow_tris, p_query, best);
	CellKey center;
	if (!to_cell_key(p_query, cell, center)) {
		return best;
	}
	const int32_t reach = std::max(1, int32_t(std::min(double(k_max_shell_cells), std::ceil(p_max_dist / cell))));
	int64_t visited = 0;
	for (int32_t s = 0; s <= reach && visited < k_max_shell_cells; s++) {
		scan_shell(center, s, p_query, best, visited);
		if (best.found && std::sqrt(best.dist_sq) <= double(s) * cell) {
			break;
		}
	}
	return best;
}

void PointGrid::build(const std::vector<Vec3d> &p_points, double p_cell) {
	points = &p_points;
	cell = p_cell;
	radius_sq = p_cell * p_cell;
	cells.clear();
	for (size_t i = 0; i < p_points.size(); i++) {
		CellKey k;
		if (to_cell_key(p_points[i], cell, k)) {
			cells[k].push_back(int32_t(i));
		}
	}
}

bool PointGrid::near_triangle(const SkinTri &p_tri) const {
	CellKey lo, hi;
	if (!to_cell_key(tri_min(p_tri), cell, lo) || !to_cell_key(tri_max(p_tri), cell, hi)) {
		return false;
	}
	const CellKey pad_lo{ lo.x - 1, lo.y - 1, lo.z - 1 };
	const CellKey pad_hi{ hi.x + 1, hi.y + 1, hi.z + 1 };
	if (!cell_box_within_cap(pad_lo, pad_hi, k_max_shell_cells)) {
		return true;
	}
	for (int32_t x = pad_lo.x; x <= pad_hi.x; x++) {
		for (int32_t y = pad_lo.y; y <= pad_hi.y; y++) {
			for (int32_t z = pad_lo.z; z <= pad_hi.z; z++) {
				if (cells.find({ x, y, z }) != cells.end()) {
					return true;
				}
			}
		}
	}
	return false;
}

double PointGrid::density(const Vec3d &p_query) const {
	CellKey c;
	if (!points || !to_cell_key(p_query, cell, c)) {
		return 0.0;
	}
	double sum = 0.0;
	for (int32_t x = c.x - 1; x <= c.x + 1; x++) {
		for (int32_t y = c.y - 1; y <= c.y + 1; y++) {
			for (int32_t z = c.z - 1; z <= c.z + 1; z++) {
				const auto it = cells.find({ x, y, z });
				if (it != cells.end()) {
					sum += add_cell_density(*points, it->second, p_query, radius_sq);
				}
			}
		}
	}
	return sum;
}

double PointGrid::nearest_dist_sq(const Vec3d &p_query, double p_hold_sq) const {
	double best = std::numeric_limits<double>::infinity();
	CellKey c;
	if (!points || !to_cell_key(p_query, cell, c)) {
		return best;
	}
	for (int32_t x = c.x - 1; x <= c.x + 1; x++) {
		for (int32_t y = c.y - 1; y <= c.y + 1; y++) {
			for (int32_t z = c.z - 1; z <= c.z + 1; z++) {
				const auto it = cells.find({ x, y, z });
				if (it == cells.end()) {
					continue;
				}
				for (int32_t idx : it->second) {
					best = std::min(best, length_sq((*points)[size_t(idx)] - p_query));
				}
				if (best <= p_hold_sq) {
					return best;
				}
			}
		}
	}
	return best;
}

double neighbour_root_weight(const RootCellMap &p_roots, const Vec3d &p_q, double p_cell, double p_r_sq) {
	CellKey c;
	if (!to_cell_key(p_q, p_cell, c)) {
		return 0.0;
	}
	double wsum = 0.0;
	for (int32_t x = c.x - 3; x <= c.x + 3; x++) {
		for (int32_t y = c.y - 3; y <= c.y + 3; y++) {
			for (int32_t z = c.z - 3; z <= c.z + 3; z++) {
				const auto it = p_roots.find({ x, y, z });
				if (it == p_roots.end()) {
					continue;
				}
				const double t = length_sq(it->second.sum / double(it->second.count) - p_q) / p_r_sq;
				if (t < 1.0) {
					wsum += double(it->second.count) * (1.0 - t) * (1.0 - t);
				}
			}
		}
	}
	return wsum;
}

Vec3d tri_oriented_normal(const SkinTri &p_tri, const Vec3d &p_centre) {
	Vec3d n = normalized(cross(p_tri.b - p_tri.a, p_tri.c - p_tri.a));
	const Vec3d tri_c = (p_tri.a + p_tri.b + p_tri.c) / 3.0;
	if (dot(n, tri_c - p_centre) < 0.0) {
		n = n * -1.0;
	}
	return n;
}

void emit_subdivided_tri(const SubdivParams &p_s, std::vector<CapVertex> &r_out) {
	for (int i = 0; i < p_s.div; i++) {
		for (int j = 0; j < p_s.div - i; j++) {
			const Vec3d p00 = subdiv_point(p_s, i, j);
			const Vec3d p10 = subdiv_point(p_s, i + 1, j);
			const Vec3d p01 = subdiv_point(p_s, i, j + 1);
			push_cap_tri(p_s, p00, p10, p01, r_out);
			if (i + j < p_s.div - 1) {
				push_cap_tri(p_s, p10, subdiv_point(p_s, i + 1, j + 1), p01, r_out);
			}
		}
	}
}

} // namespace scalp_cap_detail
} // namespace GardenBaker
