/**************************************************************************/
/*  baker_sun_cookie.cpp                                                  */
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

#include "baker_sun_cookie.h"

#include "garden_texture_baker.h"

#include "core/math/vector3.h"
#include "core/object/worker_thread_pool.h"
#include "core/variant/array.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <vector>

namespace GardenBaker {
namespace {

constexpr double k_build_height = 0.055;
constexpr double k_fade_meters = 10.0;
constexpr double k_texel_target = 0.016;
constexpr double k_pad = 0.5;
constexpr int k_min_size = 256;
constexpr int k_max_size = 4096;
constexpr uint16_t k_own = 0xFFFFu;

struct Vec2d {
	double x = 0.0;
	double y = 0.0;
};

struct Tri3 {
	Vector3 v[3];
};

struct Tri2 {
	Vec2d v[3];
};

struct Opening {
	float value = 1.0f;
	bool hole = false;
	std::vector<Tri3> tris;
};

struct BoundaryEdge {
	double a = 0.0;
	double c = 0.0;
	double ea = 0.0;
	double ec = 0.0;
	double inv_len = 0.0;
};

struct EdgeGrid {
	std::vector<BoundaryEdge> edges;
	double min_a = 0.0;
	double min_c = 0.0;
	double inv_cell = 0.0;
	int cols = 0;
	int rows = 0;
	std::vector<std::vector<uint32_t>> cells;
};

struct Box {
	int x = 0;
	int y = 0;
	int w = 0;
	int h = 0;
};

struct V3Key {
	float x, y, z;
	bool operator<(const V3Key &o) const {
		if (x != o.x) {
			return x < o.x;
		}
		if (y != o.y) {
			return y < o.y;
		}
		return z < o.z;
	}
	bool operator==(const V3Key &o) const { return x == o.x && y == o.y && z == o.z; }
};

struct EdgeKey {
	V3Key a, b;
	bool operator<(const EdgeKey &o) const {
		if (!(a == o.a)) {
			return a < o.a;
		}
		return b < o.b;
	}
};

EdgeKey make_edge_key(const Vector3 &p_a, const Vector3 &p_b) {
	const V3Key ka{ float(p_a.x), float(p_a.y), float(p_a.z) };
	const V3Key kb{ float(p_b.x), float(p_b.y), float(p_b.z) };
	return (kb < ka) ? EdgeKey{ kb, ka } : EdgeKey{ ka, kb };
}

int round_up_pow2(int p_v) {
	int n = 1;
	while (n < p_v && n < k_max_size) {
		n <<= 1;
	}
	return std::clamp(n, k_min_size, k_max_size);
}

double edge_dist_sq(const BoundaryEdge &p_e, double p_a, double p_c) {
	const double s = std::clamp(((p_a - p_e.a) * p_e.ea + (p_c - p_e.c) * p_e.ec) * p_e.inv_len, 0.0, 1.0);
	const double da = p_e.a + s * p_e.ea - p_a;
	const double dc = p_e.c + s * p_e.ec - p_c;
	return da * da + dc * dc;
}

EdgeGrid build_edge_grid(std::vector<BoundaryEdge> p_edges) {
	EdgeGrid grid;
	grid.edges = std::move(p_edges);
	if (grid.edges.size() <= 16) {
		return grid;
	}
	double min_a = std::numeric_limits<double>::max();
	double min_c = std::numeric_limits<double>::max();
	double max_a = std::numeric_limits<double>::lowest();
	double max_c = std::numeric_limits<double>::lowest();
	for (const BoundaryEdge &e : grid.edges) {
		min_a = std::min(min_a, std::min(e.a, e.a + e.ea));
		max_a = std::max(max_a, std::max(e.a, e.a + e.ea));
		min_c = std::min(min_c, std::min(e.c, e.c + e.ec));
		max_c = std::max(max_c, std::max(e.c, e.c + e.ec));
	}
	const double span = std::max(max_a - min_a, max_c - min_c);
	if (!(span > 1e-9)) {
		return grid;
	}
	const int dim = std::clamp(static_cast<int>(std::sqrt(double(grid.edges.size()))), 4, 64);
	const double cell = span / dim;
	grid.min_a = min_a;
	grid.min_c = min_c;
	grid.inv_cell = 1.0 / cell;
	grid.cols = std::clamp(static_cast<int>(std::ceil((max_a - min_a) * grid.inv_cell)) + 1, 1, 64);
	grid.rows = std::clamp(static_cast<int>(std::ceil((max_c - min_c) * grid.inv_cell)) + 1, 1, 64);
	grid.cells.resize(size_t(grid.cols) * grid.rows);
	for (uint32_t idx = 0; idx < grid.edges.size(); idx++) {
		const BoundaryEdge &e = grid.edges[idx];
		const int c0 = std::clamp(int(std::floor((std::min(e.a, e.a + e.ea) - min_a) * grid.inv_cell)), 0, grid.cols - 1);
		const int c1 = std::clamp(int(std::floor((std::max(e.a, e.a + e.ea) - min_a) * grid.inv_cell)), 0, grid.cols - 1);
		const int r0 = std::clamp(int(std::floor((std::min(e.c, e.c + e.ec) - min_c) * grid.inv_cell)), 0, grid.rows - 1);
		const int r1 = std::clamp(int(std::floor((std::max(e.c, e.c + e.ec) - min_c) * grid.inv_cell)), 0, grid.rows - 1);
		for (int r = r0; r <= r1; r++) {
			for (int c = c0; c <= c1; c++) {
				grid.cells[size_t(r) * grid.cols + c].push_back(idx);
			}
		}
	}
	return grid;
}

double nearest_edge_dist_sq(const EdgeGrid &p_grid, double p_a, double p_c) {
	double best = std::numeric_limits<double>::max();
	if (p_grid.cells.empty()) {
		for (const BoundaryEdge &e : p_grid.edges) {
			best = std::min(best, edge_dist_sq(e, p_a, p_c));
		}
		return best;
	}
	const int gx = std::clamp(int(std::floor((p_a - p_grid.min_a) * p_grid.inv_cell)), 0, p_grid.cols - 1);
	const int gy = std::clamp(int(std::floor((p_c - p_grid.min_c) * p_grid.inv_cell)), 0, p_grid.rows - 1);
	const double cell = 1.0 / p_grid.inv_cell;
	const int max_rad = std::max(p_grid.cols, p_grid.rows);
	for (int rad = 0; rad <= max_rad; rad++) {
		if (rad > 1) {
			const double lb = (rad - 1) * cell;
			if (lb * lb >= best) {
				break;
			}
		}
		const int x0 = std::max(0, gx - rad);
		const int x1 = std::min(p_grid.cols - 1, gx + rad);
		const int y0 = std::max(0, gy - rad);
		const int y1 = std::min(p_grid.rows - 1, gy + rad);
		for (int y = y0; y <= y1; y++) {
			for (int x = x0; x <= x1; x++) {
				if (rad > 0 && x != x0 && x != x1 && y != y0 && y != y1) {
					continue;
				}
				for (uint32_t idx : p_grid.cells[size_t(y) * p_grid.cols + x]) {
					best = std::min(best, edge_dist_sq(p_grid.edges[idx], p_a, p_c));
				}
			}
		}
	}
	return best;
}

std::vector<Vec2d> convex_hull(std::vector<Vec2d> p_pts) {
	std::sort(p_pts.begin(), p_pts.end(), [](const Vec2d &a, const Vec2d &b) {
		return a.x != b.x ? a.x < b.x : a.y < b.y;
	});
	p_pts.erase(std::unique(p_pts.begin(), p_pts.end(), [](const Vec2d &a, const Vec2d &b) {
		return a.x == b.x && a.y == b.y;
	}),
			p_pts.end());
	if (p_pts.size() < 3) {
		return p_pts;
	}
	auto cross = [](const Vec2d &o, const Vec2d &a, const Vec2d &b) {
		return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
	};
	std::vector<Vec2d> hull;
	hull.reserve(p_pts.size() * 2);
	for (const Vec2d &p : p_pts) {
		while (hull.size() >= 2 && cross(hull[hull.size() - 2], hull.back(), p) <= 0.0) {
			hull.pop_back();
		}
		hull.push_back(p);
	}
	const size_t lower_sz = hull.size() + 1;
	for (int i = int(p_pts.size()) - 2; i >= 0; i--) {
		const Vec2d &p = p_pts[i];
		while (hull.size() >= lower_sz && cross(hull[hull.size() - 2], hull.back(), p) <= 0.0) {
			hull.pop_back();
		}
		hull.push_back(p);
	}
	hull.pop_back();
	return hull;
}

void rasterize_span(std::vector<uint8_t> &r_mask, const Box &p_box, const Tri2 &p_t) {
	const double lo = std::min({ p_t.v[0].y, p_t.v[1].y, p_t.v[2].y });
	const double hi = std::max({ p_t.v[0].y, p_t.v[1].y, p_t.v[2].y });
	const int ja = std::max(p_box.y, int(std::ceil(lo - 0.5)));
	const int jb = std::min(p_box.y + p_box.h - 1, int(std::floor(hi - 0.5)));
	for (int j = ja; j <= jb; j++) {
		const double y = j + 0.5;
		double left = std::numeric_limits<double>::max();
		double right = std::numeric_limits<double>::lowest();
		for (int e = 0; e < 3; e++) {
			const Vec2d &a = p_t.v[e];
			const Vec2d &b = p_t.v[(e + 1) % 3];
			if (((a.y <= y && y <= b.y) || (b.y <= y && y <= a.y)) && a.y != b.y) {
				const double x = a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y);
				left = std::min(left, x);
				right = std::max(right, x);
			}
		}
		if (left > right) {
			continue;
		}
		const int ia = std::max(p_box.x, int(std::ceil(left - 0.5)));
		const int ib = std::min(p_box.x + p_box.w - 1, int(std::floor(right - 0.5)));
		uint8_t *row = r_mask.data() + size_t(j - p_box.y) * p_box.w;
		for (int i = ia; i <= ib; i++) {
			row[i - p_box.x] = 1;
		}
	}
}

Box rasterize_cover(const std::vector<Tri2> &p_tris, int p_size, std::vector<uint8_t> &r_mask) {
	r_mask.clear();
	if (p_tris.empty()) {
		return Box{};
	}
	double min_x = std::numeric_limits<double>::max();
	double min_y = std::numeric_limits<double>::max();
	double max_x = std::numeric_limits<double>::lowest();
	double max_y = std::numeric_limits<double>::lowest();
	for (const Tri2 &t : p_tris) {
		for (int k = 0; k < 3; k++) {
			min_x = std::min(min_x, t.v[k].x);
			max_x = std::max(max_x, t.v[k].x);
			min_y = std::min(min_y, t.v[k].y);
			max_y = std::max(max_y, t.v[k].y);
		}
	}
	const int i0 = std::max(0, int(std::floor(min_x)) - 1);
	const int i1 = std::min(p_size - 1, int(std::ceil(max_x)) + 1);
	const int j0 = std::max(0, int(std::floor(min_y)) - 1);
	const int j1 = std::min(p_size - 1, int(std::ceil(max_y)) + 1);
	if (i1 < i0 || j1 < j0) {
		return Box{};
	}
	const Box box{ i0, j0, i1 - i0 + 1, j1 - j0 + 1 };
	r_mask.assign(size_t(box.w) * box.h, 0);
	for (const Tri2 &t : p_tris) {
		rasterize_span(r_mask, box, t);
	}
	return box;
}

bool patch_plane(const Array &p_patches, double &r_plane) {
	double y_sum = 0.0;
	int64_t y_count = 0;
	for (int i = 0; i < p_patches.size(); i++) {
		const PackedVector3Array verts = Dictionary(p_patches[i]).get("vertices", PackedVector3Array());
		for (int v = 0; v < verts.size(); v++) {
			y_sum += verts[v].y;
			y_count++;
		}
	}
	if (y_count == 0) {
		return false;
	}
	r_plane = y_sum / double(y_count);
	return true;
}

bool triangle_indices_valid(int p_i0, int p_i1, int p_i2, int p_count) {
	return p_i0 >= 0 && p_i1 >= 0 && p_i2 >= 0 && p_i0 < p_count && p_i1 < p_count && p_i2 < p_count;
}

bool append_patch(const Dictionary &p_patch, double p_plane, double p_height, double &r_spread, std::vector<Opening> &r_openings) {
	const float alpha = float(p_patch.get("alpha", 0.0f));
	const PackedVector3Array verts = p_patch.get("vertices", PackedVector3Array());
	const PackedInt32Array indices = p_patch.get("indices", PackedInt32Array());
	for (int v = 0; v < verts.size(); v++) {
		r_spread = std::max(r_spread, std::abs(p_plane - double(verts[v].y)));
	}
	Opening op;
	op.value = std::isnan(alpha) ? 0.0f : float(std::pow(std::clamp(1.0 - double(alpha), 0.0, 1.0), p_height));
	op.hole = false;
	const int tri_count = indices.size() / 3;
	op.tris.reserve(tri_count);
	for (int t = 0; t < tri_count; t++) {
		const int i0 = indices[3 * t];
		const int i1 = indices[3 * t + 1];
		const int i2 = indices[3 * t + 2];
		if (!triangle_indices_valid(i0, i1, i2, verts.size())) {
			return false;
		}
		op.tris.push_back(Tri3{ { verts[i0], verts[i1], verts[i2] } });
	}
	r_openings.push_back(std::move(op));
	return true;
}

void append_holes(const Array &p_holes, std::vector<Opening> &r_openings) {
	for (int i = 0; i < p_holes.size(); i++) {
		const PackedVector3Array h = p_holes[i];
		if (h.size() < 3) {
			continue;
		}
		Opening op;
		op.value = 1.0f;
		op.hole = true;
		for (int k = 1; k + 1 < h.size(); k++) {
			op.tris.push_back(Tri3{ { h[0], h[k], h[k + 1] } });
		}
		r_openings.push_back(std::move(op));
	}
}

bool parse_openings(const Dictionary &p_spec, double p_height, std::vector<Opening> &r_openings, double &r_plane, double &r_spread) {
	const Array patches = p_spec.get("patches", Array());
	if (patches.is_empty() || !patch_plane(patches, r_plane)) {
		return false;
	}
	r_spread = 0.0;
	for (int i = 0; i < patches.size(); i++) {
		if (!append_patch(Dictionary(patches[i]), r_plane, p_height, r_spread, r_openings)) {
			return false;
		}
	}
	const Array holes = p_spec.get("holes", Array());
	append_holes(holes, r_openings);
	return r_openings.size() < size_t(k_own - 1);
}

struct CookieTransform {
	double plane = 0.0;
	double height = 0.0;
	double sx = 0.0;
	double sz = 0.0;
	double ax = 1.0;
	double az = 0.0;
	double x0 = 0.0;
	double z0 = 0.0;
	double per_meter = 1.0;

	Vec2d on_plane(const Vector3 &p) const {
		return { double(p.x) + (plane - double(p.y)) * sx, double(p.z) + (plane - double(p.y)) * sz };
	}
	Vec2d texel(const Vector3 &p) const {
		const Vec2d q = on_plane(p);
		return { (q.x - x0) * per_meter, (q.y - z0) * per_meter };
	}
	Vec2d metric(const Vector3 &p) const {
		const Vec2d q = on_plane(p);
		return { (q.x * ax + q.y * az) * height, q.y * ax - q.x * az };
	}
};

EdgeGrid build_opening_boundary(const Opening &p_op, const CookieTransform &p_xf) {
	std::map<EdgeKey, int> counts;
	std::vector<const Tri3 *> proper;
	proper.reserve(p_op.tris.size());
	for (const Tri3 &t : p_op.tris) {
		if (t.v[0] == t.v[1] || t.v[1] == t.v[2] || t.v[2] == t.v[0]) {
			continue;
		}
		proper.push_back(&t);
		for (int e = 0; e < 3; e++) {
			counts[make_edge_key(t.v[e], t.v[(e + 1) % 3])]++;
		}
	}
	std::vector<BoundaryEdge> edges;
	for (const Tri3 *t : proper) {
		for (int e = 0; e < 3; e++) {
			if (counts[make_edge_key(t->v[e], t->v[(e + 1) % 3])] != 1) {
				continue;
			}
			const Vec2d m0 = p_xf.metric(t->v[e]);
			const Vec2d m1 = p_xf.metric(t->v[(e + 1) % 3]);
			const double ea = m1.x - m0.x;
			const double ec = m1.y - m0.y;
			const double len = ea * ea + ec * ec;
			edges.push_back(BoundaryEdge{ m0.x, m0.y, ea, ec, len > 0.0 ? 1.0 / len : 0.0 });
		}
	}
	return build_edge_grid(std::move(edges));
}

struct MetricAffine {
	double a0 = 0.0;
	double c0 = 0.0;
	double ai = 0.0;
	double aj = 0.0;
	double ci = 0.0;
	double cj = 0.0;
};

struct GrowRowJob {
	const Box *box = nullptr;
	const std::vector<uint8_t> *mask = nullptr;
	const std::vector<EdgeGrid> *grids = nullptr;
	float *texels = nullptr;
	uint16_t *owner = nullptr;
	int size = 0;
	int opening_idx = 0;
	float value = 1.0f;
	MetricAffine aff;
};

void grow_row_worker(void *p_userdata, uint32_t p_row) {
	auto *job = static_cast<GrowRowJob *>(p_userdata);
	const int j = int(p_row);
	const uint16_t id = uint16_t(job->opening_idx + 1);
	const uint8_t *mask_row = job->mask->data() + size_t(j) * job->box->w;
	const int gy = job->box->y + j;
	const int row_base = gy * job->size + job->box->x;
	for (int i = 0; i < job->box->w; i++) {
		if (mask_row[i] == 0) {
			continue;
		}
		const int index = row_base + i;
		const uint16_t was = job->owner[index];
		if (was == k_own || was == id) {
			continue;
		}
		if (was != 0) {
			const int gx = job->box->x + i;
			const double pa = job->aff.a0 + gx * job->aff.ai + gy * job->aff.aj;
			const double pc = job->aff.c0 + gx * job->aff.ci + gy * job->aff.cj;
			if (nearest_edge_dist_sq((*job->grids)[job->opening_idx], pa, pc) >= nearest_edge_dist_sq((*job->grids)[was - 1], pa, pc)) {
				continue;
			}
		}
		job->owner[index] = id;
		job->texels[index] = job->value;
	}
}

struct BakeParams {
	Vector3 dir;
	double top = 0.0;
	double step_rad = 0.0;
	double reach = 0.0;
	int max_threads = 0;
};

struct PlaneBounds {
	double min_x = std::numeric_limits<double>::max();
	double min_z = std::numeric_limits<double>::max();
	double max_x = std::numeric_limits<double>::lowest();
	double max_z = std::numeric_limits<double>::lowest();
};

struct CookieLayout {
	double along = 0.0;
	double across = 0.0;
	double scale = 0.0;
	int size = 0;
};

struct CookieBuffers {
	int size = 0;
	float *texels = nullptr;
	std::vector<uint16_t> owner;
};

bool read_bake_params(const Dictionary &p_spec, BakeParams &r_params) {
	const Vector3 to_light = p_spec.get("to_light", Vector3());
	r_params.top = double(p_spec.get("top", 0.0));
	r_params.step_rad = double(p_spec.get("step_rad", 0.0));
	r_params.reach = double(p_spec.get("reach", -1.0));
	r_params.max_threads = int(p_spec.get("max_threads", 0));
	if (!std::isfinite(to_light.y) || !std::isfinite(r_params.top) || !std::isfinite(r_params.step_rad) || !std::isfinite(r_params.reach) || r_params.reach < 0.0) {
		return false;
	}
	r_params.dir = to_light.normalized();
	return double(r_params.dir.y) > k_build_height;
}

PlaneBounds plane_bounds(const std::vector<Opening> &p_openings, const CookieTransform &p_xf) {
	PlaneBounds b;
	for (const Opening &op : p_openings) {
		for (const Tri3 &t : op.tris) {
			for (int k = 0; k < 3; k++) {
				const Vec2d q = p_xf.on_plane(t.v[k]);
				b.min_x = std::min(b.min_x, q.x);
				b.max_x = std::max(b.max_x, q.x);
				b.min_z = std::min(b.min_z, q.y);
				b.max_z = std::max(b.max_z, q.y);
			}
		}
	}
	return b;
}

bool plan_layout(const BakeParams &p_params, const PlaneBounds &p_b, double p_spread, CookieTransform &r_xf, CookieLayout &r_layout) {
	if (!(p_b.min_x <= p_b.max_x) || !(p_b.min_z <= p_b.max_z)) {
		return false;
	}
	const double low = std::sin(std::max(std::asin(r_xf.height) - std::abs(p_params.step_rad), 1e-3));
	const double band = p_params.reach + p_spread * std::abs(p_params.step_rad) / low;
	const double along = band / r_xf.height;
	const double across = band;
	const double slope = std::sqrt(r_xf.sx * r_xf.sx + r_xf.sz * r_xf.sz);
	if (slope > 1e-9) {
		r_xf.ax = r_xf.sx / slope;
		r_xf.az = r_xf.sz / slope;
	}
	const double pad_x = k_pad + std::sqrt(along * along * r_xf.ax * r_xf.ax + across * across * r_xf.az * r_xf.az);
	const double pad_z = k_pad + std::sqrt(along * along * r_xf.az * r_xf.az + across * across * r_xf.ax * r_xf.ax);
	if (!std::isfinite(p_b.min_x + p_b.max_x + p_b.min_z + p_b.max_z + pad_x + pad_z + r_xf.plane + p_spread)) {
		return false;
	}
	const double scale = std::max(p_b.max_x - p_b.min_x + 2.0 * pad_x, p_b.max_z - p_b.min_z + 2.0 * pad_z);
	const int size = round_up_pow2(int(std::min(std::ceil(scale / k_texel_target), double(k_max_size))));
	r_xf.per_meter = double(size) / scale;
	r_xf.x0 = (p_b.min_x + p_b.max_x - scale) * 0.5;
	r_xf.z0 = (p_b.min_z + p_b.max_z - scale) * 0.5;
	r_layout.along = along;
	r_layout.across = across;
	r_layout.scale = scale;
	r_layout.size = size;
	return true;
}

std::array<Vec2d, 4> grow_corners(const CookieTransform &p_xf, const CookieLayout &p_layout) {
	const double along = p_layout.along;
	const double across = p_layout.across;
	return { {
			{ (along * p_xf.ax - across * p_xf.az) * p_xf.per_meter, (along * p_xf.az + across * p_xf.ax) * p_xf.per_meter },
			{ (along * p_xf.ax + across * p_xf.az) * p_xf.per_meter, (along * p_xf.az - across * p_xf.ax) * p_xf.per_meter },
			{ (-along * p_xf.ax - across * p_xf.az) * p_xf.per_meter, (-along * p_xf.az + across * p_xf.ax) * p_xf.per_meter },
			{ (-along * p_xf.ax + across * p_xf.az) * p_xf.per_meter, (-along * p_xf.az - across * p_xf.ax) * p_xf.per_meter },
	} };
}

MetricAffine metric_affine(const CookieTransform &p_xf) {
	MetricAffine m;
	m.a0 = ((p_xf.x0 + 0.5 / p_xf.per_meter) * p_xf.ax + (p_xf.z0 + 0.5 / p_xf.per_meter) * p_xf.az) * p_xf.height;
	m.c0 = (p_xf.z0 + 0.5 / p_xf.per_meter) * p_xf.ax - (p_xf.x0 + 0.5 / p_xf.per_meter) * p_xf.az;
	m.ai = p_xf.ax * p_xf.height / p_xf.per_meter;
	m.aj = p_xf.az * p_xf.height / p_xf.per_meter;
	m.ci = -p_xf.az / p_xf.per_meter;
	m.cj = p_xf.ax / p_xf.per_meter;
	return m;
}

void paint_opening(const Opening &p_op, const CookieTransform &p_xf, CookieBuffers &r_buf, std::vector<uint8_t> &r_mask) {
	std::vector<Tri2> proj;
	proj.reserve(p_op.tris.size());
	for (const Tri3 &t : p_op.tris) {
		proj.push_back(Tri2{ { p_xf.texel(t.v[0]), p_xf.texel(t.v[1]), p_xf.texel(t.v[2]) } });
	}
	const Box box = rasterize_cover(proj, r_buf.size, r_mask);
	for (int j = 0; j < box.h; j++) {
		for (int i = 0; i < box.w; i++) {
			if (r_mask[size_t(j) * box.w + i] == 0) {
				continue;
			}
			const int idx = (box.y + j) * r_buf.size + box.x + i;
			r_buf.texels[idx] = p_op.hole ? 1.0f : r_buf.texels[idx] * p_op.value;
			r_buf.owner[idx] = k_own;
		}
	}
}

std::vector<Tri2> grown_triangles(const Opening &p_op, const CookieTransform &p_xf, const std::array<Vec2d, 4> &p_corners) {
	std::vector<Tri2> grown;
	std::vector<Vec2d> pts;
	pts.reserve(12);
	for (const Tri3 &t : p_op.tris) {
		pts.clear();
		for (int v = 0; v < 3; v++) {
			const Vec2d q = p_xf.texel(t.v[v]);
			for (const Vec2d &c : p_corners) {
				pts.push_back({ q.x + c.x, q.y + c.y });
			}
		}
		const std::vector<Vec2d> hull = convex_hull(std::move(pts));
		for (size_t h = 1; h + 1 < hull.size(); h++) {
			grown.push_back(Tri2{ { hull[0], hull[h], hull[h + 1] } });
		}
	}
	return grown;
}

void run_grow_job(GrowRowJob &r_job, int p_rows, int p_max_threads) {
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	const bool nested = pool && pool->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID;
	if (p_rows < 32 || p_max_threads == 1 || !pool || nested) {
		for (int r = 0; r < p_rows; r++) {
			grow_row_worker(&r_job, uint32_t(r));
		}
		return;
	}
	const int cap = std::max(1, std::min(p_rows, pool->get_thread_count()));
	const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(&grow_row_worker, &r_job, p_rows, tasks, true, "GardenBakerSunCookie");
	pool->wait_for_group_task_completion(gid);
}

void paint_openings(const std::vector<Opening> &p_openings, const CookieTransform &p_xf, CookieBuffers &r_buf) {
	std::vector<uint8_t> mask;
	for (const Opening &op : p_openings) {
		paint_opening(op, p_xf, r_buf, mask);
	}
}

void grow_openings(const std::vector<Opening> &p_openings, const std::vector<EdgeGrid> &p_grids, const CookieTransform &p_xf, const std::array<Vec2d, 4> &p_corners, CookieBuffers &r_buf, int p_max_threads) {
	const MetricAffine aff = metric_affine(p_xf);
	std::vector<uint8_t> mask;
	for (int k = 0; k < int(p_openings.size()); k++) {
		const std::vector<Tri2> grown = grown_triangles(p_openings[k], p_xf, p_corners);
		const Box box = rasterize_cover(grown, r_buf.size, mask);
		if (box.w <= 0 || box.h <= 0) {
			continue;
		}
		GrowRowJob job{ &box, &mask, &p_grids, r_buf.texels, r_buf.owner.data(), r_buf.size, k, p_openings[k].value, aff };
		run_grow_job(job, box.h, p_max_threads);
	}
}

Dictionary make_result(const CookieTransform &p_xf, const CookieLayout &p_layout, double p_top, const PackedFloat32Array &p_texels) {
	Dictionary result;
	result["ok"] = true;
	result["size"] = p_layout.size;
	result["texels"] = p_texels;
	result["scale"] = p_layout.scale;
	result["min_x"] = p_xf.x0;
	result["min_z"] = p_xf.z0;
	result["plane_y"] = p_xf.plane;
	result["height"] = p_xf.height;
	result["altitude"] = p_top + k_fade_meters + 1.0;
	result["grow_along"] = p_layout.along;
	result["grow_across"] = p_layout.across;
	return result;
}

} // namespace

Dictionary bake_sun_cookie(const Dictionary &p_spec) {
	Dictionary fail;
	fail["ok"] = false;
	BakeParams params;
	if (!read_bake_params(p_spec, params)) {
		return fail;
	}
	CookieTransform xf;
	xf.height = params.dir.y;
	xf.sx = double(params.dir.x) / xf.height;
	xf.sz = double(params.dir.z) / xf.height;
	std::vector<Opening> openings;
	double spread = 0.0;
	if (!parse_openings(p_spec, xf.height, openings, xf.plane, spread)) {
		return fail;
	}
	CookieLayout layout;
	if (!plan_layout(params, plane_bounds(openings, xf), spread, xf, layout)) {
		return fail;
	}
	const std::array<Vec2d, 4> corners = grow_corners(xf, layout);

	std::vector<EdgeGrid> grids;
	grids.reserve(openings.size());
	for (const Opening &op : openings) {
		grids.push_back(build_opening_boundary(op, xf));
	}

	PackedFloat32Array texels;
	texels.resize(int64_t(layout.size) * layout.size);
	CookieBuffers buf;
	buf.size = layout.size;
	buf.texels = texels.ptrw();
	std::fill(buf.texels, buf.texels + size_t(layout.size) * layout.size, 1.0f);
	buf.owner.assign(size_t(layout.size) * layout.size, 0);

	paint_openings(openings, xf, buf);
	grow_openings(openings, grids, xf, corners, buf, params.max_threads);
	return make_result(xf, layout, params.top, texels);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_sun_cookie(const Dictionary &p_spec) {
	return GardenBaker::bake_sun_cookie(p_spec);
}
