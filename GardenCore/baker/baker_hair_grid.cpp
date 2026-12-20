/**************************************************************************/
/*  baker_hair_grid.cpp                                                   */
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

#include "baker_hair_strands_internal.h"

#include <limits>

namespace GardenBaker::HairInternal {
namespace {

int64_t shell_cell_count(int64_t p_r) {
	return p_r == 0 ? 1 : (24 * p_r * p_r + 2);
}

bool valid_cell_coord(double p_v, double p_min, double p_max) {
	return std::isfinite(p_v) && p_v >= p_min && p_v <= p_max;
}

bool cell_span_ok(int64_t p_nx, int64_t p_ny, int64_t p_nz) {
	if (p_nx <= 0 || p_ny <= 0 || p_nz <= 0) {
		return false;
	}
	if (p_nx > k_max_insert_cells || p_ny > k_max_insert_cells || p_nz > k_max_insert_cells) {
		return false;
	}
	return p_nx * p_ny <= k_max_insert_cells && (p_nx * p_ny) * p_nz <= k_max_insert_cells;
}

void tri_bounds(const Vec3d &a, const Vec3d &b, const Vec3d &c, Vec3d &r_lo, Vec3d &r_hi) {
	r_lo = { std::min({ a.x, b.x, c.x }), std::min({ a.y, b.y, c.y }), std::min({ a.z, b.z, c.z }) };
	r_hi = { std::max({ a.x, b.x, c.x }), std::max({ a.y, b.y, c.y }), std::max({ a.z, b.z, c.z }) };
}

void insert_tri_cells(
		std::unordered_map<CellKey, std::vector<int32_t>, CellKeyHash> &r_cells,
		std::vector<int32_t> &r_overflow,
		int32_t p_t,
		const Vec3d &p_a,
		const Vec3d &p_b,
		const Vec3d &p_c,
		double p_cell) {
	Vec3d lo, hi;
	tri_bounds(p_a, p_b, p_c, lo, hi);
	CellKey klo, khi;
	if (!cell_key_range_ok(lo, hi, p_cell, klo, khi)) {
		r_overflow.push_back(p_t);
		return;
	}
	for (int32_t x = klo.x; x <= khi.x; x++) {
		for (int32_t y = klo.y; y <= khi.y; y++) {
			for (int32_t z = klo.z; z <= khi.z; z++) {
				r_cells[{ x, y, z }].push_back(p_t);
			}
		}
	}
}

void scan_grid_list(const TriGrid &p_g, const Vec3d &p_q, const std::vector<int32_t> &p_list, double &r_best, int32_t &r_tri, double &r_u, double &r_v) {
	for (int32_t t : p_list) {
		const int32_t o = t * 3;
		const ClosestHit h = closest_on_triangle(p_q, p_g.pos[p_g.idx[o]], p_g.pos[p_g.idx[o + 1]], p_g.pos[p_g.idx[o + 2]]);
		const double d2 = (h.p - p_q).len_sq();
		if (d2 < r_best) {
			r_best = d2;
			r_tri = t;
			r_u = h.u;
			r_v = h.v;
		}
	}
}

void scan_grid_all(const TriGrid &p_g, const Vec3d &p_q, double &r_best, int32_t &r_tri, double &r_u, double &r_v) {
	for (int32_t t = 0; t < p_g.tri_count; t++) {
		if (!p_g.valid_tri[size_t(t)]) {
			continue;
		}
		const int32_t o = t * 3;
		const ClosestHit h = closest_on_triangle(p_q, p_g.pos[p_g.idx[o]], p_g.pos[p_g.idx[o + 1]], p_g.pos[p_g.idx[o + 2]]);
		const double d2 = (h.p - p_q).len_sq();
		if (d2 < r_best) {
			r_best = d2;
			r_tri = t;
			r_u = h.u;
			r_v = h.v;
		}
	}
}

void scan_grid_shell(const TriGrid &p_g, const Vec3d &p_q, const CellKey &p_c, int32_t p_r, double &r_best, int32_t &r_tri, double &r_u, double &r_v) {
	for (int32_t dx = -p_r; dx <= p_r; dx++) {
		for (int32_t dy = -p_r; dy <= p_r; dy++) {
			for (int32_t dz = -p_r; dz <= p_r; dz++) {
				if (std::max({ std::abs(dx), std::abs(dy), std::abs(dz) }) != p_r) {
					continue;
				}
				const auto it = p_g.cells.find({ p_c.x + dx, p_c.y + dy, p_c.z + dz });
				if (it != p_g.cells.end()) {
					scan_grid_list(p_g, p_q, it->second, r_best, r_tri, r_u, r_v);
				}
			}
		}
	}
}

void scan_skin_list(const SkinSurface &p_s, const Vec3d &p_q, const std::vector<int32_t> &p_list, double &r_best, int32_t &r_tri, Vec3d &r_pt) {
	for (int32_t t : p_list) {
		const Tri3 &tr = p_s.tris[size_t(t)];
		const ClosestHit h = closest_on_triangle(p_q, tr.a, tr.b, tr.c);
		const double d2 = (h.p - p_q).len_sq();
		if (d2 < r_best) {
			r_best = d2;
			r_tri = t;
			r_pt = h.p;
		}
	}
}

void scan_skin_all(const SkinSurface &p_s, const Vec3d &p_q, double &r_best, int32_t &r_tri, Vec3d &r_pt) {
	for (int32_t t = 0; t < int32_t(p_s.tris.size()); t++) {
		const Tri3 &tr = p_s.tris[size_t(t)];
		const ClosestHit h = closest_on_triangle(p_q, tr.a, tr.b, tr.c);
		const double d2 = (h.p - p_q).len_sq();
		if (d2 < r_best) {
			r_best = d2;
			r_tri = t;
			r_pt = h.p;
		}
	}
}

void skin_box_scan(const SkinSurface &p_s, const Vec3d &p_q, const CellKey &p_c, int32_t p_r, double &r_best, int32_t &r_tri, Vec3d &r_pt) {
	const int64_t side = int64_t(p_r) * 2 + 1;
	if (p_r > 7 || side * side * side > k_max_shell_cells) {
		scan_skin_all(p_s, p_q, r_best, r_tri, r_pt);
		return;
	}
	for (int32_t dx = -p_r; dx <= p_r; dx++) {
		for (int32_t dy = -p_r; dy <= p_r; dy++) {
			for (int32_t dz = -p_r; dz <= p_r; dz++) {
				const auto it = p_s.cells.find({ p_c.x + dx, p_c.y + dy, p_c.z + dz });
				if (it != p_s.cells.end()) {
					scan_skin_list(p_s, p_q, it->second, r_best, r_tri, r_pt);
				}
			}
		}
	}
	scan_skin_list(p_s, p_q, p_s.overflow_tris, r_best, r_tri, r_pt);
}

Quatd quat_normalize(const Quatd &q) {
	const double l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
	return l > 0.0 ? Quatd{ q.x / l, q.y / l, q.z / l, q.w / l } : Quatd{};
}

Quatd basis_to_quat(const Vec3d &p_x, const Vec3d &p_y, const Vec3d &p_z) {
	const double tr = p_x.x + p_y.y + p_z.z;
	if (tr > 0.0) {
		const double s = std::sqrt(tr + 1.0), inv = 0.5 / s;
		return quat_normalize({ (p_y.z - p_z.y) * inv, (p_z.x - p_x.z) * inv, (p_x.y - p_y.x) * inv, s * 0.5 });
	}
	if (p_x.x >= p_y.y && p_x.x >= p_z.z) {
		const double s = std::sqrt(1.0 + p_x.x - p_y.y - p_z.z), inv = 0.5 / s;
		return quat_normalize({ s * 0.5, (p_x.y + p_y.x) * inv, (p_x.z + p_z.x) * inv, (p_y.z - p_z.y) * inv });
	}
	if (p_y.y > p_z.z) {
		const double s = std::sqrt(1.0 - p_x.x + p_y.y - p_z.z), inv = 0.5 / s;
		return quat_normalize({ (p_x.y + p_y.x) * inv, s * 0.5, (p_y.z + p_z.y) * inv, (p_z.x - p_x.z) * inv });
	}
	const double s = std::sqrt(1.0 - p_x.x - p_y.y + p_z.z), inv = 0.5 / s;
	return quat_normalize({ (p_x.z + p_z.x) * inv, (p_y.z + p_z.y) * inv, s * 0.5, (p_x.y - p_y.x) * inv });
}

bool try_closest_vertex(double d1, double d2, double d3, double d4, double d5, double d6, const Vec3d &a, const Vec3d &b, const Vec3d &c, ClosestHit &r_out) {
	if (d1 <= 0.0 && d2 <= 0.0) {
		r_out = { a, 1.0, 0.0, 0.0 };
		return true;
	}
	if (d3 >= 0.0 && d4 <= d3) {
		r_out = { b, 0.0, 1.0, 0.0 };
		return true;
	}
	if (d6 >= 0.0 && d5 <= d6) {
		r_out = { c, 0.0, 0.0, 1.0 };
		return true;
	}
	return false;
}

ClosestHit closest_on_edge(const Vec3d &p_a, const Vec3d &p_b, double p_t, int p_edge) {
	const Vec3d pt = p_a + (p_b - p_a) * p_t;
	if (p_edge == 0) {
		return { pt, 1.0 - p_t, p_t, 0.0 };
	}
	return p_edge == 1 ? ClosestHit{ pt, 1.0 - p_t, 0.0, p_t } : ClosestHit{ pt, 0.0, 1.0 - p_t, p_t };
}

} // namespace

CellKey cell_key(const Vec3d &p, double p_cell) {
	return {
		static_cast<int32_t>(std::floor(p.x / p_cell)),
		static_cast<int32_t>(std::floor(p.y / p_cell)),
		static_cast<int32_t>(std::floor(p.z / p_cell)),
	};
}

bool cell_key_range_ok(const Vec3d &p_lo, const Vec3d &p_hi, double p_cell, CellKey &r_lo, CellKey &r_hi) {
	const double dmin = double(std::numeric_limits<int32_t>::min() / 2);
	const double dmax = double(std::numeric_limits<int32_t>::max() / 2);
	const double lx = std::floor(p_lo.x / p_cell), ly = std::floor(p_lo.y / p_cell), lz = std::floor(p_lo.z / p_cell);
	const double hx = std::floor(p_hi.x / p_cell), hy = std::floor(p_hi.y / p_cell), hz = std::floor(p_hi.z / p_cell);
	const bool ok_lo = valid_cell_coord(lx, dmin, dmax) && valid_cell_coord(ly, dmin, dmax) && valid_cell_coord(lz, dmin, dmax);
	const bool ok_hi = valid_cell_coord(hx, dmin, dmax) && valid_cell_coord(hy, dmin, dmax) && valid_cell_coord(hz, dmin, dmax);
	if (!ok_lo || !ok_hi || !cell_span_ok(int64_t(hx) - int64_t(lx) + 1, int64_t(hy) - int64_t(ly) + 1, int64_t(hz) - int64_t(lz) + 1)) {
		return false;
	}
	r_lo = { int32_t(lx), int32_t(ly), int32_t(lz) };
	r_hi = { int32_t(hx), int32_t(hy), int32_t(hz) };
	return true;
}

bool try_edge_ab_ac(double vc, double vb, double d1, double d2, double d3, double d6, const Vec3d &a, const Vec3d &b, const Vec3d &c, ClosestHit &r_out) {
	if (vc <= 0.0 && d1 >= 0.0 && d3 <= 0.0) {
		r_out = closest_on_edge(a, b, d1 - d3 != 0.0 ? d1 / (d1 - d3) : 0.0, 0);
		return true;
	}
	if (vb <= 0.0 && d2 >= 0.0 && d6 <= 0.0) {
		r_out = closest_on_edge(a, c, d2 - d6 != 0.0 ? d2 / (d2 - d6) : 0.0, 1);
		return true;
	}
	return false;
}

bool try_closest_edge(double d1, double d2, double d3, double d4, double d5, double d6, const Vec3d &a, const Vec3d &b, const Vec3d &c, ClosestHit &r_out) {
	const double vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
	if (try_edge_ab_ac(vc, vb, d1, d2, d3, d6, a, b, c, r_out)) {
		return true;
	}
	if (va <= 0.0 && d4 - d3 >= 0.0 && d5 - d6 >= 0.0) {
		const double den = (d4 - d3) + (d5 - d6);
		r_out = closest_on_edge(b, c, den != 0.0 ? (d4 - d3) / den : 0.0, 2);
		return true;
	}
	return false;
}

ClosestHit closest_on_triangle(const Vec3d &p, const Vec3d &a, const Vec3d &b, const Vec3d &c) {
	const Vec3d ab = b - a, ac = c - a;
	const double d1 = ab.dot(p - a), d2 = ac.dot(p - a);
	const double d3 = ab.dot(p - b), d4 = ac.dot(p - b);
	const double d5 = ab.dot(p - c), d6 = ac.dot(p - c);
	ClosestHit hit;
	if (try_closest_vertex(d1, d2, d3, d4, d5, d6, a, b, c, hit) || try_closest_edge(d1, d2, d3, d4, d5, d6, a, b, c, hit)) {
		return hit;
	}
	const double vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
	const double sum = va + vb + vc;
	if (sum == 0.0) {
		return { a, 1.0, 0.0, 0.0 };
	}
	const double sv = vb / sum, sw = vc / sum;
	return { a + ab * sv + ac * sw, 1.0 - sv - sw, sv, sw };
}

void TriGrid::build(const std::vector<Vec3d> &p_pos, const std::vector<int32_t> &p_idx, double p_cell) {
	pos = p_pos.data();
	idx = p_idx.data();
	tri_count = int32_t(p_idx.size() / 3);
	cell = p_cell > 0.0 ? p_cell : 0.004;
	cells.clear();
	overflow_tris.clear();
	valid_tri.assign(size_t(tri_count), 0);
	for (int32_t t = 0; t < tri_count; t++) {
		const Vec3d &a = pos[idx[t * 3]], &b = pos[idx[t * 3 + 1]], &c = pos[idx[t * 3 + 2]];
		if ((b - a).cross(c - a).len_sq() <= 1e-18) {
			continue;
		}
		valid_tri[size_t(t)] = 1;
		insert_tri_cells(cells, overflow_tris, t, a, b, c, cell);
	}
}

bool TriGrid::nearest(const Vec3d &p_q, double p_max_dist, int32_t &r_tri, double &r_u, double &r_v) const {
	r_tri = -1;
	r_u = 0.0;
	r_v = 0.0;
	if (tri_count == 0 || p_max_dist < 0.0) {
		return false;
	}
	double best = p_max_dist * p_max_dist;
	const double ratio = std::ceil(p_max_dist / cell);
	if (!std::isfinite(ratio) || ratio > 12.0) {
		scan_grid_all(*this, p_q, best, r_tri, r_u, r_v);
		return r_tri >= 0;
	}
	const CellKey center = cell_key(p_q, cell);
	int64_t visited = 0;
	scan_grid_list(*this, p_q, overflow_tris, best, r_tri, r_u, r_v);
	for (int32_t r = 0; r <= int32_t(ratio); r++) {
		visited += shell_cell_count(r);
		if (visited > k_max_shell_cells) {
			scan_grid_all(*this, p_q, best, r_tri, r_u, r_v);
			break;
		}
		scan_grid_shell(*this, p_q, center, r, best, r_tri, r_u, r_v);
		if (r_tri >= 0 && std::sqrt(best) <= double(r) * cell) {
			break;
		}
	}
	return r_tri >= 0;
}

bool SkinSurface::build(const std::vector<Vec3d> &p_pos, const std::vector<int32_t> &p_idx) {
	tris.clear();
	cells.clear();
	overflow_tris.clear();
	const int32_t count = int32_t(p_idx.size() / 3);
	for (int32_t t = 0; t < count; t++) {
		const Vec3d &a = p_pos[size_t(p_idx[size_t(t) * 3])];
		const Vec3d &b = p_pos[size_t(p_idx[size_t(t) * 3 + 1])];
		const Vec3d &c = p_pos[size_t(p_idx[size_t(t) * 3 + 2])];
		if (!((b - a).cross(c - a).len_sq() > 1e-18)) {
			continue;
		}
		const int32_t ti = int32_t(tris.size());
		tris.push_back({ a, b, c });
		insert_tri_cells(cells, overflow_tris, ti, a, b, c, k_skin_cell);
	}
	return !tris.empty();
}

bool SkinSurface::nearest(const Vec3d &p_q, double p_max_dist, Vec3d &r_pt, Vec3d &r_nrm) const {
	r_pt = p_q;
	r_nrm = { 0.0, 1.0, 0.0 };
	if (tris.empty() || p_max_dist < 0.0) {
		return false;
	}
	double best = p_max_dist * p_max_dist;
	int32_t best_tri = -1;
	const double ratio = std::ceil(p_max_dist / k_skin_cell);
	if (!std::isfinite(ratio) || ratio > 7.0) {
		scan_skin_all(*this, p_q, best, best_tri, r_pt);
	} else {
		skin_box_scan(*this, p_q, cell_key(p_q, k_skin_cell), std::max(1, int32_t(ratio)), best, best_tri, r_pt);
	}
	if (best_tri < 0) {
		return false;
	}
	const Tri3 &tr = tris[size_t(best_tri)];
	const Vec3d n = (tr.b - tr.a).cross(tr.c - tr.a).normalized();
	r_nrm = n.dot(r_pt) < 0.0 ? -n : n;
	return true;
}

double SkinSurface::distance(const Vec3d &p_q, double p_cap) const {
	Vec3d pt, nrm;
	return nearest(p_q, p_cap, pt, nrm) ? (pt - p_q).len() : p_cap;
}

double radical_inverse(uint32_t p_k) {
	p_k = (p_k << 16) | (p_k >> 16);
	p_k = ((p_k & 0x00ff00ffu) << 8) | ((p_k & 0xff00ff00u) >> 8);
	p_k = ((p_k & 0x0f0f0f0fu) << 4) | ((p_k & 0xf0f0f0f0u) >> 4);
	p_k = ((p_k & 0x33333333u) << 2) | ((p_k & 0xccccccccu) >> 2);
	p_k = ((p_k & 0x55555555u) << 1) | ((p_k & 0xaaaaaaaau) >> 1);
	return double(p_k) * 2.3283064365386963e-10;
}

Vec2d to_tex(int p_case, double p_p, double p_q) {
	if (p_case <= 1) {
		return { p_p, p_case == 0 ? p_q : -p_q };
	}
	return p_case == 2 ? Vec2d{ p_q, p_p } : Vec2d{ -p_q, p_p };
}

Vec2d to_canon(int p_case, const Vec2d &p_t) {
	if (p_case <= 1) {
		return { p_t.x, p_case == 0 ? p_t.y : -p_t.y };
	}
	return p_case == 2 ? Vec2d{ p_t.y, p_t.x } : Vec2d{ p_t.y, -p_t.x };
}

float pack_tangent(const Vec3d &p_n, const Vec3d &p_t, float p_sign) {
	const Vec3d ref = std::fabs(p_n.y) < 0.99 ? Vec3d{ 0.0, 1.0, 0.0 } : Vec3d{ 1.0, 0.0, 0.0 };
	const Vec3d e1 = ref.cross(p_n).normalized();
	const Vec3d e2 = p_n.cross(e1);
	const Vec3d tp = p_t - p_n * p_n.dot(p_t);
	const double theta = tp.len_sq() > 1e-12 ? std::atan2(tp.dot(e2), tp.dot(e1)) : 0.0;
	return float((p_sign < 0.0f ? -1.0 : 1.0) * (theta + 4.0));
}

Quatd direction_frame(const Vec3d &p_z) {
	const Vec3d up = std::fabs(p_z.y) < 0.9 ? Vec3d{ 0.0, 1.0, 0.0 } : Vec3d{ 1.0, 0.0, 0.0 };
	const Vec3d x = up.cross(p_z).normalized();
	const Vec3d y = p_z.cross(x).normalized();
	return basis_to_quat(x, y, p_z);
}

} // namespace GardenBaker::HairInternal
