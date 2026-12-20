/**************************************************************************/
/*  baker_hlod_ao_self_bvh.cpp                                            */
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

#include "baker_hlod_ao_self_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace GardenBaker {
namespace hlod_ao_self_detail {
namespace {

struct Aabb {
	float bmin[3] = {
		std::numeric_limits<float>::max(),
		std::numeric_limits<float>::max(),
		std::numeric_limits<float>::max(),
	};
	float bmax[3] = {
		-std::numeric_limits<float>::max(),
		-std::numeric_limits<float>::max(),
		-std::numeric_limits<float>::max(),
	};
};

struct BinSet {
	std::array<int32_t, 3 * k_bvh_bins> counts{};
	std::array<Aabb, 3 * k_bvh_bins> bounds{};
};

struct BuildWork {
	std::vector<Aabb> boxes;
	std::vector<float> centers;
	std::vector<int32_t> order;
	std::vector<GardenScenery::BvhNode> nodes;
};

struct SplitChoice {
	int axis = -1;
	int bin = 0;
	double cost = std::numeric_limits<double>::max();
};

float round_down_f(double p_v) {
	const float f = static_cast<float>(p_v);
	if (static_cast<double>(f) > p_v) {
		return std::nextafter(f, -std::numeric_limits<float>::infinity());
	}
	return f;
}

float round_up_f(double p_v) {
	const float f = static_cast<float>(p_v);
	if (static_cast<double>(f) < p_v) {
		return std::nextafter(f, std::numeric_limits<float>::infinity());
	}
	return f;
}

void grow_box(Aabb &r_dst, const Aabb &p_src) {
	for (int k = 0; k < 3; k++) {
		r_dst.bmin[k] = std::min(r_dst.bmin[k], p_src.bmin[k]);
		r_dst.bmax[k] = std::max(r_dst.bmax[k], p_src.bmax[k]);
	}
}

void grow_point(Aabb &r_dst, const float *p_pt) {
	for (int k = 0; k < 3; k++) {
		r_dst.bmin[k] = std::min(r_dst.bmin[k], p_pt[k]);
		r_dst.bmax[k] = std::max(r_dst.bmax[k], p_pt[k]);
	}
}

double box_area(const Aabb &p_b) {
	const double x = static_cast<double>(p_b.bmax[0]) - p_b.bmin[0];
	const double y = static_cast<double>(p_b.bmax[1]) - p_b.bmin[1];
	const double z = static_cast<double>(p_b.bmax[2]) - p_b.bmin[2];
	return 2.0 * (x * y + y * z + z * x);
}

int bin_of(float p_c, float p_min, float p_scale) {
	const int b = static_cast<int>((p_c - p_min) * p_scale);
	return std::clamp(b, 0, k_bvh_bins - 1);
}

void prepare_tri_bounds(const double *p_tris, int64_t p_count, BuildWork &r_work) {
	for (int64_t t = 0; t < p_count; t++) {
		const double *v = p_tris + static_cast<std::size_t>(t) * 9;
		Aabb box;
		for (int k = 0; k < 3; k++) {
			const double dmin = std::min({ v[k], v[k + 3], v[k + 6] });
			const double dmax = std::max({ v[k], v[k + 3], v[k + 6] });
			box.bmin[k] = round_down_f(dmin);
			box.bmax[k] = round_up_f(dmax);
			r_work.centers[static_cast<std::size_t>(t) * 3 + k] = static_cast<float>(0.5 * (dmin + dmax));
		}
		r_work.boxes[static_cast<std::size_t>(t)] = box;
		r_work.order[static_cast<std::size_t>(t)] = static_cast<int32_t>(t);
	}
}

void measure_range(const BuildWork &p_work, int32_t p_start, int32_t p_count, Aabb &r_box, Aabb &r_cent) {
	for (int32_t i = p_start; i < p_start + p_count; i++) {
		const int32_t t = p_work.order[static_cast<std::size_t>(i)];
		grow_box(r_box, p_work.boxes[static_cast<std::size_t>(t)]);
		grow_point(r_cent, &p_work.centers[static_cast<std::size_t>(t) * 3]);
	}
}

void fill_bins(const BuildWork &p_work, int32_t p_start, int32_t p_count, const float *p_lows, const float *p_scales, BinSet &r_bins) {
	for (int32_t i = p_start; i < p_start + p_count; i++) {
		const int32_t t = p_work.order[static_cast<std::size_t>(i)];
		const float *c = &p_work.centers[static_cast<std::size_t>(t) * 3];
		for (int k = 0; k < 3; k++) {
			if (p_scales[k] <= 0.0f) {
				continue;
			}
			const int at = k * k_bvh_bins + bin_of(c[k], p_lows[k], p_scales[k]);
			r_bins.counts[at]++;
			grow_box(r_bins.bounds[at], p_work.boxes[static_cast<std::size_t>(t)]);
		}
	}
}

void sweep_axis_splits(const BinSet &p_bins, int p_axis, int32_t p_count, double p_parent_area, SplitChoice &r_best) {
	std::array<double, k_bvh_bins - 1> left_cost{};
	Aabb acc;
	int32_t n = 0;
	for (int b = 0; b < k_bvh_bins - 1; b++) {
		const int at = p_axis * k_bvh_bins + b;
		n += p_bins.counts[at];
		if (p_bins.counts[at] > 0) {
			grow_box(acc, p_bins.bounds[at]);
		}
		left_cost[b] = n == 0 ? 0.0 : box_area(acc) * n;
	}
	acc = Aabb{};
	n = 0;
	for (int b = k_bvh_bins - 1; b > 0; b--) {
		const int at = p_axis * k_bvh_bins + b;
		n += p_bins.counts[at];
		if (p_bins.counts[at] > 0) {
			grow_box(acc, p_bins.bounds[at]);
		}
		if (n == 0 || n == p_count) {
			continue;
		}
		const double cost = k_bvh_trav_cost + k_bvh_isect_cost * (left_cost[b - 1] + box_area(acc) * n) / p_parent_area;
		if (cost < r_best.cost) {
			r_best = { p_axis, b, cost };
		}
	}
}

SplitChoice find_best_split(const BinSet &p_bins, double p_parent_area, int32_t p_count, const float *p_scales) {
	const double parent = std::max(p_parent_area, 1e-30);
	SplitChoice best;
	for (int k = 0; k < 3; k++) {
		if (p_scales[k] > 0.0f) {
			sweep_axis_splits(p_bins, k, p_count, parent, best);
		}
	}
	return best;
}

int32_t partition_order(BuildWork &r_work, int32_t p_start, int32_t p_count, const SplitChoice &p_split, float p_low, float p_scale) {
	int32_t i = p_start;
	int32_t j = p_start + p_count - 1;
	while (i <= j) {
		const int32_t t = r_work.order[static_cast<std::size_t>(i)];
		const float c = r_work.centers[static_cast<std::size_t>(t) * 3 + p_split.axis];
		if (bin_of(c, p_low, p_scale) < p_split.bin) {
			i++;
			continue;
		}
		r_work.order[static_cast<std::size_t>(i)] = r_work.order[static_cast<std::size_t>(j)];
		r_work.order[static_cast<std::size_t>(j)] = t;
		j--;
	}
	return (i == p_start || i == p_start + p_count) ? p_start + p_count / 2 : i;
}

void write_node_box(GardenScenery::BvhNode &r_node, const Aabb &p_box) {
	r_node.min_x = p_box.bmin[0];
	r_node.min_y = p_box.bmin[1];
	r_node.min_z = p_box.bmin[2];
	r_node.max_x = p_box.bmax[0];
	r_node.max_y = p_box.bmax[1];
	r_node.max_z = p_box.bmax[2];
}

void build_node(BuildWork &r_work, int32_t p_ni, int32_t p_start, int32_t p_count, int p_depth) {
	Aabb box;
	Aabb cent;
	measure_range(r_work, p_start, p_count, box, cent);
	write_node_box(r_work.nodes[static_cast<std::size_t>(p_ni)], box);
	if (p_count <= k_bvh_max_leaf || p_depth >= k_bvh_max_depth) {
		r_work.nodes[static_cast<std::size_t>(p_ni)].first = p_start;
		r_work.nodes[static_cast<std::size_t>(p_ni)].count = p_count;
		return;
	}
	float lows[3] = { cent.bmin[0], cent.bmin[1], cent.bmin[2] };
	float scales[3];
	for (int k = 0; k < 3; k++) {
		scales[k] = cent.bmax[k] > cent.bmin[k] ? static_cast<float>(k_bvh_bins) / (cent.bmax[k] - cent.bmin[k]) : 0.0f;
	}
	BinSet bins;
	fill_bins(r_work, p_start, p_count, lows, scales, bins);
	const SplitChoice split = find_best_split(bins, box_area(box), p_count, scales);
	const int32_t mid = split.axis < 0 ? p_start + p_count / 2 : partition_order(r_work, p_start, p_count, split, lows[split.axis], scales[split.axis]);
	const int32_t left = static_cast<int32_t>(r_work.nodes.size());
	r_work.nodes.resize(static_cast<std::size_t>(left) + 2);
	r_work.nodes[static_cast<std::size_t>(p_ni)].first = left;
	r_work.nodes[static_cast<std::size_t>(p_ni)].count = 0;
	build_node(r_work, left, p_start, mid - p_start, p_depth + 1);
	build_node(r_work, left + 1, mid, p_start + p_count - mid, p_depth + 1);
}

inline double sq3(double p_x, double p_y, double p_z) {
	return p_x * p_x + p_y * p_y + p_z * p_z;
}

double box_dist_sq(const GardenScenery::BvhNode &p_n, const double *p_pt) {
	double dx = p_n.min_x - p_pt[0];
	double dy = p_n.min_y - p_pt[1];
	double dz = p_n.min_z - p_pt[2];
	if (dx < 0.0) {
		dx = std::max(0.0, p_pt[0] - p_n.max_x);
	}
	if (dy < 0.0) {
		dy = std::max(0.0, p_pt[1] - p_n.max_y);
	}
	if (dz < 0.0) {
		dz = std::max(0.0, p_pt[2] - p_n.max_z);
	}
	return sq3(dx, dy, dz);
}

double closest_bary_fallback(const double *p_pt, const double *p_t, double &r_u, double &r_v) {
	const double da = sq3(p_pt[0] - p_t[0], p_pt[1] - p_t[1], p_pt[2] - p_t[2]);
	const double db = sq3(p_pt[0] - p_t[3], p_pt[1] - p_t[4], p_pt[2] - p_t[5]);
	const double dc = sq3(p_pt[0] - p_t[6], p_pt[1] - p_t[7], p_pt[2] - p_t[8]);
	if (da <= db && da <= dc) {
		r_u = 0.0;
		r_v = 0.0;
		return da;
	}
	if (db <= dc) {
		r_u = 1.0;
		r_v = 0.0;
		return db;
	}
	r_u = 0.0;
	r_v = 1.0;
	return dc;
}

struct TriEdges {
	double ab[3];
	double ac[3];
	double ap[3];
	double bp[3];
	double cp[3];
};

double dot3(const double *p_a, const double *p_b) {
	return p_a[0] * p_b[0] + p_a[1] * p_b[1] + p_a[2] * p_b[2];
}

TriEdges make_tri_edges(const double *p_pt, const double *p_t) {
	TriEdges e;
	for (int k = 0; k < 3; k++) {
		e.ab[k] = p_t[3 + k] - p_t[k];
		e.ac[k] = p_t[6 + k] - p_t[k];
		e.ap[k] = p_pt[k] - p_t[k];
		e.bp[k] = p_pt[k] - p_t[3 + k];
		e.cp[k] = p_pt[k] - p_t[6 + k];
	}
	return e;
}

bool closest_ab_or_a(const TriEdges &p_e, double p_d1, double p_d2, double &r_u, double &r_v, double &r_dist) {
	if (p_d1 <= 0.0 && p_d2 <= 0.0) {
		r_u = 0.0;
		r_v = 0.0;
		r_dist = sq3(p_e.ap[0], p_e.ap[1], p_e.ap[2]);
		return true;
	}
	const double d3 = dot3(p_e.ab, p_e.bp);
	const double d4 = dot3(p_e.ac, p_e.bp);
	if (d3 >= 0.0 && d4 <= d3) {
		r_u = 1.0;
		r_v = 0.0;
		r_dist = sq3(p_e.bp[0], p_e.bp[1], p_e.bp[2]);
		return true;
	}
	const double vc = p_d1 * d4 - d3 * p_d2;
	if (vc <= 0.0 && p_d1 >= 0.0 && d3 <= 0.0) {
		r_u = p_d1 / (p_d1 - d3);
		r_v = 0.0;
		r_dist = sq3(p_e.ap[0] - r_u * p_e.ab[0], p_e.ap[1] - r_u * p_e.ab[1], p_e.ap[2] - r_u * p_e.ab[2]);
		return true;
	}
	return false;
}

bool closest_ac_bc_or_c(const TriEdges &p_e, double p_d1, double p_d2, double &r_u, double &r_v, double &r_dist) {
	const double d3 = dot3(p_e.ab, p_e.bp);
	const double d4 = dot3(p_e.ac, p_e.bp);
	const double d5 = dot3(p_e.ab, p_e.cp);
	const double d6 = dot3(p_e.ac, p_e.cp);
	if (d6 >= 0.0 && d5 <= d6) {
		r_u = 0.0;
		r_v = 1.0;
		r_dist = sq3(p_e.cp[0], p_e.cp[1], p_e.cp[2]);
		return true;
	}
	const double vb = d5 * p_d2 - p_d1 * d6;
	if (vb <= 0.0 && p_d2 >= 0.0 && d6 <= 0.0) {
		r_u = 0.0;
		r_v = p_d2 / (p_d2 - d6);
		r_dist = sq3(p_e.ap[0] - r_v * p_e.ac[0], p_e.ap[1] - r_v * p_e.ac[1], p_e.ap[2] - r_v * p_e.ac[2]);
		return true;
	}
	const double va = d3 * d6 - d5 * d4;
	if (va <= 0.0 && d4 - d3 >= 0.0 && d5 - d6 >= 0.0) {
		const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
		r_u = 1.0 - w;
		r_v = w;
		r_dist = sq3(p_e.bp[0] - w * (p_e.ac[0] - p_e.ab[0]), p_e.bp[1] - w * (p_e.ac[1] - p_e.ab[1]), p_e.bp[2] - w * (p_e.ac[2] - p_e.ab[2]));
		return true;
	}
	return false;
}

double closest_interior(const TriEdges &p_e, const double *p_pt, const double *p_t, double &r_u, double &r_v) {
	const double d1 = dot3(p_e.ab, p_e.ap);
	const double d2 = dot3(p_e.ac, p_e.ap);
	const double d3 = dot3(p_e.ab, p_e.bp);
	const double d4 = dot3(p_e.ac, p_e.bp);
	const double d5 = dot3(p_e.ab, p_e.cp);
	const double d6 = dot3(p_e.ac, p_e.cp);
	const double vc = d1 * d4 - d3 * d2;
	const double vb = d5 * d2 - d1 * d6;
	const double denom = (d3 * d6 - d5 * d4) + vb + vc;
	if (denom == 0.0) {
		return closest_bary_fallback(p_pt, p_t, r_u, r_v);
	}
	r_u = vb / denom;
	r_v = vc / denom;
	return sq3(p_e.ap[0] - p_e.ab[0] * r_u - p_e.ac[0] * r_v, p_e.ap[1] - p_e.ab[1] * r_u - p_e.ac[1] * r_v, p_e.ap[2] - p_e.ab[2] * r_u - p_e.ac[2] * r_v);
}

double closest_on_triangle(const double *p_pt, const double *p_t, double &r_u, double &r_v) {
	const TriEdges e = make_tri_edges(p_pt, p_t);
	const double d1 = dot3(e.ab, e.ap);
	const double d2 = dot3(e.ac, e.ap);
	double dist = 0.0;
	if (closest_ab_or_a(e, d1, d2, r_u, r_v, dist)) {
		return dist;
	}
	if (closest_ac_bc_or_c(e, d1, d2, r_u, r_v, dist)) {
		return dist;
	}
	return closest_interior(e, p_pt, p_t, r_u, r_v);
}

void test_leaf_closest(const OwnedBvh &p_bvh, const GardenScenery::BvhNode &p_n, const double *p_pt, const NormalPenalty &p_pen, double &r_best, PointHit &r_hit) {
	for (int32_t i = p_n.first; i < p_n.first + p_n.count; i++) {
		double u = 0.0;
		double v = 0.0;
		const double d = closest_on_triangle(p_pt, p_bvh.triangles.data() + static_cast<std::size_t>(i) * 9, u, v);
		if (d >= r_best) {
			continue;
		}
		const int32_t tri_id = p_bvh.ids[static_cast<std::size_t>(i)];
		const double score = d + p_pen.of(tri_id);
		if (score < r_best) {
			r_best = score;
			r_hit = { d, tri_id, u, v };
		}
	}
}

void insert_neighbour(double p_d, int32_t p_j, double *r_near_d, int32_t *r_near_i, int &r_found) {
	if (r_found == k_fill_neighbours && p_d >= r_near_d[r_found - 1]) {
		return;
	}
	int at = r_found < k_fill_neighbours ? r_found++ : r_found - 1;
	while (at > 0 && r_near_d[at - 1] > p_d) {
		r_near_d[at] = r_near_d[at - 1];
		r_near_i[at] = r_near_i[at - 1];
		at--;
	}
	r_near_d[at] = p_d;
	r_near_i[at] = p_j;
}

float idw_value(const double *p_pos, const float *p_vals, const std::vector<int32_t> &p_by_x, const std::vector<double> &p_xs, int64_t p_idx) {
	const double *pt = p_pos + static_cast<std::size_t>(p_idx) * 3;
	const auto it = std::lower_bound(p_xs.begin(), p_xs.end(), pt[0]);
	int64_t hi = static_cast<int64_t>(it - p_xs.begin());
	int64_t lo = hi - 1;
	double near_d[k_fill_neighbours]{};
	int32_t near_i[k_fill_neighbours]{};
	int found = 0;
	while (lo >= 0 || hi < static_cast<int64_t>(p_xs.size())) {
		const double left = lo >= 0 ? pt[0] - p_xs[static_cast<std::size_t>(lo)] : std::numeric_limits<double>::max();
		const double right = hi < static_cast<int64_t>(p_xs.size()) ? p_xs[static_cast<std::size_t>(hi)] - pt[0] : std::numeric_limits<double>::max();
		const int32_t j = left <= right ? p_by_x[static_cast<std::size_t>(lo--)] : p_by_x[static_cast<std::size_t>(hi++)];
		const double gap = left <= right ? left : right;
		if (found == k_fill_neighbours && gap * gap >= near_d[found - 1]) {
			break;
		}
		const double *pj = p_pos + static_cast<std::size_t>(j) * 3;
		insert_neighbour(gap * gap + (pj[1] - pt[1]) * (pj[1] - pt[1]) + (pj[2] - pt[2]) * (pj[2] - pt[2]), j, near_d, near_i, found);
	}
	double sum = 0.0;
	double weight = 0.0;
	constexpr double k_soft_sq = k_fill_softening * k_fill_softening;
	for (int q = 0; q < found; q++) {
		const double w = 1.0 / (near_d[q] + k_soft_sq);
		sum += w * p_vals[near_i[q]];
		weight += w;
	}
	return static_cast<float>(sum / weight);
}

} // namespace

bool build_bvh(const double *p_triangles, int64_t p_tri_count, OwnedBvh &r_bvh) {
	r_bvh = OwnedBvh{};
	if (p_tri_count == 0) {
		return true;
	}
	if (p_tri_count < 0 || p_tri_count > std::numeric_limits<int32_t>::max() / 2) {
		return false;
	}
	BuildWork work;
	work.boxes.resize(static_cast<std::size_t>(p_tri_count));
	work.centers.resize(static_cast<std::size_t>(p_tri_count) * 3);
	work.order.resize(static_cast<std::size_t>(p_tri_count));
	work.nodes.reserve(static_cast<std::size_t>(p_tri_count) * 2);
	work.nodes.resize(1);
	prepare_tri_bounds(p_triangles, p_tri_count, work);
	build_node(work, 0, 0, static_cast<int32_t>(p_tri_count), 0);

	r_bvh.nodes = std::move(work.nodes);
	r_bvh.ids = std::move(work.order);
	r_bvh.triangles.resize(static_cast<std::size_t>(p_tri_count) * 9);
	for (int64_t i = 0; i < p_tri_count; i++) {
		const std::size_t src = static_cast<std::size_t>(r_bvh.ids[static_cast<std::size_t>(i)]) * 9;
		std::memcpy(r_bvh.triangles.data() + static_cast<std::size_t>(i) * 9, p_triangles + src, sizeof(double) * 9);
	}
	return GardenScenery::valid_bvh(r_bvh.view(), static_cast<int>(p_tri_count));
}

struct BvhStack {
	std::array<int32_t, GardenScenery::BVH_TRACE_STACK> nodes{};
	std::array<double, GardenScenery::BVH_TRACE_STACK> keys{};
	int sp = 0;

	bool pop(double p_best, int32_t &r_ni) {
		while (sp > 0) {
			sp--;
			if (keys[sp] < p_best) {
				r_ni = nodes[sp];
				return true;
			}
		}
		return false;
	}
};

bool descend_internal(const OwnedBvh &p_bvh, const double *p_pos, double p_best, BvhStack &r_stack, int32_t &r_ni) {
	const GardenScenery::BvhNode &n = p_bvh.nodes[static_cast<std::size_t>(r_ni)];
	int32_t near_i = n.first;
	int32_t far_i = n.first + 1;
	double d0 = box_dist_sq(p_bvh.nodes[static_cast<std::size_t>(near_i)], p_pos);
	double d1 = box_dist_sq(p_bvh.nodes[static_cast<std::size_t>(far_i)], p_pos);
	if (d1 < d0) {
		std::swap(d0, d1);
		std::swap(near_i, far_i);
	}
	if (d0 >= p_best) {
		return false;
	}
	if (d1 < p_best && r_stack.sp < GardenScenery::BVH_TRACE_STACK) {
		r_stack.nodes[r_stack.sp] = far_i;
		r_stack.keys[r_stack.sp] = d1;
		r_stack.sp++;
	}
	r_ni = near_i;
	return true;
}

bool bvh_closest(const OwnedBvh &p_bvh, const double *p_pos, const NormalPenalty &p_penalty, PointHit &r_hit) {
	r_hit = PointHit{};
	if (p_bvh.ids.empty() || p_bvh.nodes.empty()) {
		return false;
	}
	BvhStack stack;
	int32_t ni = 0;
	double best = std::numeric_limits<double>::max();
	while (true) {
		const GardenScenery::BvhNode &n = p_bvh.nodes[static_cast<std::size_t>(ni)];
		if (n.count > 0) {
			test_leaf_closest(p_bvh, n, p_pos, p_penalty, best, r_hit);
		} else if (descend_internal(p_bvh, p_pos, best, stack, ni)) {
			continue;
		}
		if (!stack.pop(best, ni)) {
			return r_hit.triangle >= 0;
		}
	}
}

int64_t fill_invalid_idw(const double *p_positions, float *p_values, const uint8_t *p_valid, int64_t p_count) {
	int64_t valid_count = 0;
	for (int64_t i = 0; i < p_count; i++) {
		valid_count += p_valid[i] != 0 ? 1 : 0;
	}
	if (valid_count == p_count) {
		return 0;
	}
	if (valid_count == 0) {
		std::fill_n(p_values, p_count, static_cast<float>(k_neutral_value));
		return p_count;
	}
	std::vector<int32_t> by_x;
	by_x.reserve(static_cast<std::size_t>(valid_count));
	for (int64_t i = 0; i < p_count; i++) {
		if (p_valid[i] != 0) {
			by_x.push_back(static_cast<int32_t>(i));
		}
	}
	std::sort(by_x.begin(), by_x.end(), [p_positions](int32_t p_a, int32_t p_b) {
		return p_positions[static_cast<std::size_t>(p_a) * 3] < p_positions[static_cast<std::size_t>(p_b) * 3];
	});
	std::vector<double> xs(by_x.size());
	for (std::size_t j = 0; j < by_x.size(); j++) {
		xs[j] = p_positions[static_cast<std::size_t>(by_x[j]) * 3];
	}
	for (int64_t i = 0; i < p_count; i++) {
		if (p_valid[i] == 0) {
			p_values[i] = idw_value(p_positions, p_values, by_x, xs, i);
		}
	}
	return 0;
}

} // namespace hlod_ao_self_detail
} // namespace GardenBaker
