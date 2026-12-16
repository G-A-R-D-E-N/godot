/**************************************************************************/
/*  baker_proxy_bvh.h                                                     */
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

#include "baker_proxy_math.h"

#include <cstddef>

namespace GardenScenery {

// Invariant: one more than the deepest tree validation accepts, plus slack for the pushed sibling.
constexpr int BVH_TRACE_STACK = 64;

// Invariant: a node with count > 0 is a leaf over triangles first .. first+count-1; otherwise its children are first and first+1.
struct BvhNode {
	float min_x;
	float min_y;
	float min_z;
	int32_t first;
	float max_x;
	float max_y;
	float max_z;
	int32_t count;
};
static_assert(sizeof(BvhNode) == 32, "the caller sends 32 byte nodes");

// Invariant: triangles are 9 doubles each in leaf order, and ids maps a leaf slot back to its source triangle.
struct Bvh {
	const BvhNode *nodes{ nullptr };
	const double *triangles{ nullptr };
	const int32_t *ids{ nullptr };
	int32_t node_count{ 0 };
	int32_t triangle_count{ 0 };
};

struct Ray {
	Vec origin;
	Vec direction;
	double t_min{ 0 };
	double t_max{ 0 };
	double slack{ 0 };
};

bool valid_bvh(const Bvh &bvh, int id_limit);

namespace trace_detail {

inline double non_zero(double v) {
	return v > -1e-12 && v < 1e-12 ? (v < 0 ? -1e-12 : 1e-12) : v;
}

struct Slabs {
	Vec origin;
	double ix, iy, iz;
	bool nx, ny, nz;
	double start;

	explicit Slabs(const Ray &ray) :
			origin(ray.origin),
			ix(1 / non_zero(ray.direction.x)),
			iy(1 / non_zero(ray.direction.y)),
			iz(1 / non_zero(ray.direction.z)),
			nx(ix < 0),
			ny(iy < 0),
			nz(iz < 0),
			start(ray.t_min - ray.slack < 0 ? ray.t_min - ray.slack : 0) {}

	bool enter(const BvhNode &n, double best, double &lo) const {
		lo = ((nx ? n.max_x : n.min_x) - origin.x) * ix;
		double hi = ((nx ? n.min_x : n.max_x) - origin.x) * ix;
		double a = ((ny ? n.max_y : n.min_y) - origin.y) * iy, b = ((ny ? n.min_y : n.max_y) - origin.y) * iy;
		if (a > lo) {
			lo = a;
		}
		if (b < hi) {
			hi = b;
		}
		a = ((nz ? n.max_z : n.min_z) - origin.z) * iz;
		b = ((nz ? n.min_z : n.max_z) - origin.z) * iz;
		if (a > lo) {
			lo = a;
		}
		if (b < hi) {
			hi = b;
		}
		if (lo < start) {
			lo = start;
		}
		return hi + 1e-9 * (hi < 0 ? -hi : hi) >= lo && lo <= best;
	}
};

struct State {
	int stack[BVH_TRACE_STACK];
	double keys[BVH_TRACE_STACK];
	int sp{ 0 };
	double best{ 0 };
	bool found{ false };
};

inline bool leaf_triangle(const double *p, const Ray &ray, Hit &out) {
	const Vec o = ray.origin, d = ray.direction;
	const double ax = p[0], ay = p[1], az = p[2];
	const double e1x = p[3] - ax, e1y = p[4] - ay, e1z = p[5] - az;
	const double e2x = p[6] - ax, e2y = p[7] - ay, e2z = p[8] - az;
	const double px = d.y * e2z - d.z * e2y, py = d.z * e2x - d.x * e2z, pz = d.x * e2y - d.y * e2x;
	const double det = e1x * px + e1y * py + e1z * pz;
	if (det > -1e-12 && det < 1e-12) {
		return false;
	}
	const double inv = 1 / det;
	const double sx = o.x - ax, sy = o.y - ay, sz = o.z - az;
	const double u = (sx * px + sy * py + sz * pz) * inv;
	if (u < 0 || u > 1) {
		return false;
	}
	const double qx = sy * e1z - sz * e1y, qy = sz * e1x - sx * e1z, qz = sx * e1y - sy * e1x;
	const double v = (d.x * qx + d.y * qy + d.z * qz) * inv;
	if (v < 0 || u + v > 1) {
		return false;
	}
	out.t = (e2x * qx + e2y * qy + e2z * qz) * inv;
	out.u = u;
	out.v = v;
	out.back = det > 0;
	return true;
}

template <class Accept>
void leaf(const Bvh &bvh, const BvhNode &n, const Ray &ray, Accept &accept, State &state, Hit &hit) {
	const double front_min = ray.t_min - ray.slack, back_min = ray.t_min + ray.slack;
	for (int i = n.first, end = n.first + n.count; i < end; i++) {
		Hit candidate;
		if (!leaf_triangle(bvh.triangles + static_cast<std::size_t>(i) * 9, ray, candidate)) {
			continue;
		}
		if (candidate.t > state.best || candidate.t <= (candidate.back ? back_min : front_min)) {
			continue;
		}
		candidate.tri = bvh.ids[i];
		if (!accept(candidate.tri)) {
			continue;
		}
		state.found = true;
		state.best = candidate.t;
		hit = candidate;
	}
}

inline int children(const Bvh &bvh, int c, const Slabs &slabs, State &state) {
	double l_lo = 0, r_lo = 0;
	const bool l_hit = slabs.enter(bvh.nodes[c], state.best, l_lo), r_hit = slabs.enter(bvh.nodes[c + 1], state.best, r_lo);
	if (l_hit && r_hit) {
		const bool left_first = l_lo <= r_lo;
		state.stack[state.sp] = left_first ? c + 1 : c;
		state.keys[state.sp] = left_first ? r_lo : l_lo;
		state.sp++;
		return left_first ? c : c + 1;
	}
	return l_hit ? c : (r_hit ? c + 1 : -1);
}

} // namespace trace_detail

// Constraint: the tree must have passed valid_bvh.
template <class Accept>
bool trace(const Bvh &bvh, const Ray &ray, Accept &&accept, Hit &hit) {
	hit = Hit{};
	if (bvh.triangle_count == 0) {
		return false;
	}
	const trace_detail::Slabs slabs(ray);
	trace_detail::State state;
	state.best = ray.t_max;
	double root_lo = 0;
	if (!slabs.enter(bvh.nodes[0], state.best, root_lo)) {
		return false;
	}
	int ni = 0;
	while (ni >= 0) {
		const BvhNode &n = bvh.nodes[ni];
		if (n.count > 0) {
			trace_detail::leaf(bvh, n, ray, accept, state, hit);
			ni = -1;
		} else {
			ni = trace_detail::children(bvh, n.first, slabs, state);
		}
		while (ni < 0 && state.sp > 0) {
			state.sp--;
			if (state.keys[state.sp] <= state.best) {
				ni = state.stack[state.sp];
			}
		}
	}
	return state.found;
}

} // namespace GardenScenery
