/**************************************************************************/
/*  baker_room_portal.cpp                                                 */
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

#include "baker_room_portal.h"

#include "GardenCore/baker/garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/array.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace GardenBaker {
namespace {

constexpr float k_inf = std::numeric_limits<float>::infinity();
constexpr float k_min_t = 1e-4f;
constexpr float k_eps = 1e-12f;
constexpr float k_golden = 0.618034f;
constexpr float k_pi = 3.14159265358979323846f;
constexpr double k_turns[3] = { 0.8191725133961645, 0.6710436067037893, 0.5497004779019703 };
constexpr int k_bvh_leaf_size = 4;
constexpr int k_bvh_bins = 16;
constexpr int k_bvh_max_depth = 56;
constexpr int k_max_directions = 65536;
constexpr int64_t k_max_room_candidates = 1000000;

constexpr int k_flag_front = 1;
constexpr int k_flag_back = 2;
constexpr int k_flag_blocks = 4;
constexpr int k_default_surface_flags = k_flag_front | k_flag_blocks;

struct Vec3f {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

inline Vec3f operator+(const Vec3f &p_a, const Vec3f &p_b) {
	return { p_a.x + p_b.x, p_a.y + p_b.y, p_a.z + p_b.z };
}

inline Vec3f operator-(const Vec3f &p_a, const Vec3f &p_b) {
	return { p_a.x - p_b.x, p_a.y - p_b.y, p_a.z - p_b.z };
}

inline Vec3f operator*(const Vec3f &p_a, const Vec3f &p_b) {
	return { p_a.x * p_b.x, p_a.y * p_b.y, p_a.z * p_b.z };
}

inline Vec3f operator*(const Vec3f &p_a, float p_s) {
	return { p_a.x * p_s, p_a.y * p_s, p_a.z * p_s };
}

inline float dot(const Vec3f &p_a, const Vec3f &p_b) {
	return p_a.x * p_b.x + p_a.y * p_b.y + p_a.z * p_b.z;
}

inline Vec3f cross(const Vec3f &p_a, const Vec3f &p_b) {
	return {
		p_a.y * p_b.z - p_a.z * p_b.y,
		p_a.z * p_b.x - p_a.x * p_b.z,
		p_a.x * p_b.y - p_a.y * p_b.x,
	};
}

inline Vec3f min_v(const Vec3f &p_a, const Vec3f &p_b) {
	return { std::min(p_a.x, p_b.x), std::min(p_a.y, p_b.y), std::min(p_a.z, p_b.z) };
}

inline Vec3f max_v(const Vec3f &p_a, const Vec3f &p_b) {
	return { std::max(p_a.x, p_b.x), std::max(p_a.y, p_b.y), std::max(p_a.z, p_b.z) };
}

inline Vec3f abs_v(const Vec3f &p_v) {
	return { std::fabs(p_v.x), std::fabs(p_v.y), std::fabs(p_v.z) };
}

inline float axis_of(const Vec3f &p_v, int p_axis) {
	return p_axis == 0 ? p_v.x : (p_axis == 1 ? p_v.y : p_v.z);
}

inline float length_sq(const Vec3f &p_v) {
	return p_v.x * p_v.x + p_v.y * p_v.y + p_v.z * p_v.z;
}

inline bool is_finite_v(const Vec3f &p_v) {
	return std::isfinite(p_v.x) && std::isfinite(p_v.y) && std::isfinite(p_v.z);
}

struct Quatf {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	float w = 1.0f;

	Quatf conj() const { return { -x, -y, -z, w }; }

	Vec3f rotate(const Vec3f &p_v) const {
		const Vec3f qv{ x, y, z };
		const Vec3f t = cross(qv, p_v) * 2.0f;
		return p_v + t * w + cross(qv, t);
	}
};

struct OrientedBox {
	Vec3f centre;
	Quatf rot;
	Vec3f half;

	Vec3f local(const Vec3f &p_p) const {
		return rot.conj().rotate(p_p - centre);
	}

	bool contains(const Vec3f &p_p) const {
		const Vec3f l = abs_v(local(p_p));
		return l.x <= half.x && l.y <= half.y && l.z <= half.z;
	}

	float entry(const Vec3f &p_o, const Vec3f &p_d) const {
		const Vec3f lo = local(p_o);
		const Vec3f ld = rot.conj().rotate(p_d);
		float enter = 0.0f;
		float exit_t = k_inf;
		for (int axis = 0; axis < 3; axis++) {
			const float p = axis_of(lo, axis);
			const float v = axis_of(ld, axis);
			const float h = axis_of(half, axis);
			if (std::fabs(v) < k_eps) {
				if (p < -h || p > h) {
					return k_inf;
				}
				continue;
			}
			const float t0 = (-h - p) / v;
			const float t1 = (h - p) / v;
			enter = std::max(enter, std::min(t0, t1));
			exit_t = std::min(exit_t, std::max(t0, t1));
			if (enter > exit_t) {
				return k_inf;
			}
		}
		return enter;
	}

	void world_bounds(Vec3f &r_min, Vec3f &r_max) const {
		r_min = { k_inf, k_inf, k_inf };
		r_max = { -k_inf, -k_inf, -k_inf };
		for (int i = 0; i < 8; i++) {
			const Vec3f corner{
				(i & 1) != 0 ? half.x : -half.x,
				(i & 2) != 0 ? half.y : -half.y,
				(i & 4) != 0 ? half.z : -half.z,
			};
			const Vec3f w = centre + rot.rotate(corner);
			r_min = min_v(r_min, w);
			r_max = max_v(r_max, w);
		}
	}

	bool may_overlap(const Vec3f &p_min, const Vec3f &p_max, float p_grow) const {
		const Vec3f e = (p_max - p_min) * 0.5f + Vec3f{ p_grow, p_grow, p_grow };
		const Vec3f t = centre - (p_min + p_max) * 0.5f;
		const Vec3f ax = rot.rotate({ 1.0f, 0.0f, 0.0f });
		const Vec3f ay = rot.rotate({ 0.0f, 1.0f, 0.0f });
		const Vec3f az = rot.rotate({ 0.0f, 0.0f, 1.0f });
		const Vec3f r = abs_v(ax) * half.x + abs_v(ay) * half.y + abs_v(az) * half.z;
		if (std::fabs(t.x) > e.x + r.x || std::fabs(t.y) > e.y + r.y || std::fabs(t.z) > e.z + r.z) {
			return false;
		}
		const auto within = [&](const Vec3f &p_axis, float p_h) {
			return std::fabs(dot(t, p_axis)) <= p_h + dot(e, abs_v(p_axis));
		};
		return within(ax, half.x) && within(ay, half.y) && within(az, half.z);
	}
};

struct LeakSurface {
	int32_t object = -1;
	bool front = true;
	bool back = false;
	bool blocks = true;
};

struct BvhNode {
	Vec3f bmin;
	int32_t start = 0;
	Vec3f bmax;
	int32_t count = 0;
};

struct TriData {
	Vec3f a;
	Vec3f e1;
	Vec3f e2;
	int32_t surface = 0;
};

struct RayQuery {
	Vec3f o;
	Vec3f d;
};

struct LeakHit {
	float t = k_inf;
	bool front = false;
	bool valid = false;
};

struct LeakTraceOut {
	std::vector<std::pair<float, int32_t>> *drawn = nullptr;
	int32_t blocker = -1;
	float cross = k_inf;
	int32_t crossing = -1;
};

struct RayResult {
	float block = k_inf;
	int32_t blocker = -1;
	float cross = k_inf;
	float portal = k_inf;
};

struct BvhBuildState {
	std::vector<Vec3f> lo;
	std::vector<Vec3f> hi;
	std::vector<Vec3f> mid;
	std::vector<int32_t> order;
};

struct BvhRange {
	int32_t node = 0;
	int32_t from = 0;
	int32_t to = 0;
	int32_t depth = 0;
};

inline float box_area(const Vec3f &p_min, const Vec3f &p_max) {
	const Vec3f d = p_max - p_min;
	return d.x * d.y + d.y * d.z + d.z * d.x;
}

inline int bvh_bin(float p_v, float p_start, float p_width) {
	const int b = int((p_v - p_start) / p_width * float(k_bvh_bins));
	return std::clamp(b, 0, k_bvh_bins - 1);
}

inline float nudge_zero(float p_v) {
	return std::fabs(p_v) < k_eps ? (p_v < 0.0f ? -k_eps : k_eps) : p_v;
}

inline Vec3f inverse_dir(const Vec3f &p_d) {
	return { 1.0f / nudge_zero(p_d.x), 1.0f / nudge_zero(p_d.y), 1.0f / nudge_zero(p_d.z) };
}

inline float enter_aabb(const BvhNode &p_node, const Vec3f &p_o, const Vec3f &p_inv, float p_limit) {
	const Vec3f t0 = (p_node.bmin - p_o) * p_inv;
	const Vec3f t1 = (p_node.bmax - p_o) * p_inv;
	const Vec3f near_v = min_v(t0, t1);
	const Vec3f far_v = max_v(t0, t1);
	const float enter = std::max(std::max(near_v.x, near_v.y), std::max(near_v.z, 0.0f));
	const float exit_t = std::min(std::min(far_v.x, far_v.y), std::min(far_v.z, p_limit));
	return enter <= exit_t ? enter : k_inf;
}

int split_bvh_range(BvhBuildState &r_st, int32_t p_from, int32_t p_to, const Vec3f &p_cmin, const Vec3f &p_cmax) {
	const Vec3f extent = p_cmax - p_cmin;
	const int axis = (extent.x >= extent.y && extent.x >= extent.z) ? 0 : (extent.y >= extent.z ? 1 : 2);
	const float start = axis_of(p_cmin, axis);
	const float width = axis_of(extent, axis);
	if (!(width > 0.0f)) {
		return -1;
	}

	std::array<int32_t, k_bvh_bins> count{};
	std::array<Vec3f, k_bvh_bins> bmin;
	std::array<Vec3f, k_bvh_bins> bmax;
	bmin.fill({ k_inf, k_inf, k_inf });
	bmax.fill({ -k_inf, -k_inf, -k_inf });

	for (int32_t i = p_from; i < p_to; i++) {
		const int32_t t = r_st.order[i];
		const int b = bvh_bin(axis_of(r_st.mid[t], axis), start, width);
		count[b]++;
		bmin[b] = min_v(bmin[b], r_st.lo[t]);
		bmax[b] = max_v(bmax[b], r_st.hi[t]);
	}

	std::array<float, k_bvh_bins> left_cost{};
	Vec3f run_min{ k_inf, k_inf, k_inf };
	Vec3f run_max{ -k_inf, -k_inf, -k_inf };
	int32_t run = 0;
	for (int b = 0; b < k_bvh_bins - 1; b++) {
		run += count[b];
		if (count[b] > 0) {
			run_min = min_v(run_min, bmin[b]);
			run_max = max_v(run_max, bmax[b]);
		}
		left_cost[b] = run == 0 ? 0.0f : box_area(run_min, run_max) * float(run);
	}

	run_min = { k_inf, k_inf, k_inf };
	run_max = { -k_inf, -k_inf, -k_inf };
	run = 0;
	int best = -1;
	float best_cost = k_inf;
	for (int b = k_bvh_bins - 1; b > 0; b--) {
		run += count[b];
		if (count[b] > 0) {
			run_min = min_v(run_min, bmin[b]);
			run_max = max_v(run_max, bmax[b]);
		}
		const int32_t left_count = (p_to - p_from) - run;
		if (run == 0 || left_count == 0) {
			continue;
		}
		const float cost = left_cost[b - 1] + box_area(run_min, run_max) * float(run);
		if (cost < best_cost) {
			best_cost = cost;
			best = b;
		}
	}
	if (best < 0) {
		return -1;
	}

	int32_t i0 = p_from;
	int32_t i1 = p_to - 1;
	while (i0 <= i1) {
		if (bvh_bin(axis_of(r_st.mid[r_st.order[i0]], axis), start, width) < best) {
			i0++;
		} else {
			std::swap(r_st.order[i0], r_st.order[i1]);
			i1--;
		}
	}
	return (i0 == p_from || i0 == p_to) ? -1 : i0;
}

class TriangleBvh {
	std::vector<BvhNode> nodes;
	std::vector<TriData> tris;

	LeakHit hit_tri(int32_t p_idx, const RayQuery &p_ray) const {
		const TriData &tri = tris[p_idx];
		const Vec3f p = cross(p_ray.d, tri.e2);
		const float det = dot(tri.e1, p);
		if (std::fabs(det) < k_eps) {
			return {};
		}
		const float inv = 1.0f / det;
		const Vec3f s = p_ray.o - tri.a;
		const float u = dot(s, p) * inv;
		if (u < 0.0f || u > 1.0f) {
			return {};
		}
		const Vec3f q = cross(s, tri.e1);
		const float v = dot(p_ray.d, q) * inv;
		if (v < 0.0f || u + v > 1.0f) {
			return {};
		}
		const float t = dot(tri.e2, q) * inv;
		if (t > k_min_t) {
			return { t, det < 0.0f, true };
		}
		return {};
	}

	int push_children(std::array<int32_t, 128> &r_stack, int p_top, int32_t p_left, const Vec3f &p_o, const Vec3f &p_inv) const {
		const float near_t = enter_aabb(nodes[p_left], p_o, p_inv, k_inf);
		const float far_t = enter_aabb(nodes[p_left + 1], p_o, p_inv, k_inf);
		const bool hit_l = std::isfinite(near_t);
		const bool hit_r = std::isfinite(far_t);
		if (hit_l && hit_r) {
			r_stack[p_top++] = near_t <= far_t ? p_left + 1 : p_left;
			r_stack[p_top++] = near_t <= far_t ? p_left : p_left + 1;
		} else if (hit_l) {
			r_stack[p_top++] = p_left;
		} else if (hit_r) {
			r_stack[p_top++] = p_left + 1;
		}
		return p_top;
	}

public:
	void build(const std::vector<Vec3f> &p_corners, const std::vector<int32_t> &p_surfaces) {
		nodes.clear();
		tris.clear();
		const int32_t n = int32_t(p_surfaces.size());
		if (n == 0) {
			return;
		}

		BvhBuildState st;
		st.lo.resize(n);
		st.hi.resize(n);
		st.mid.resize(n);
		st.order.resize(n);
		for (int32_t i = 0; i < n; i++) {
			const Vec3f &a = p_corners[size_t(i) * 3];
			const Vec3f &b = p_corners[size_t(i) * 3 + 1];
			const Vec3f &c = p_corners[size_t(i) * 3 + 2];
			st.lo[i] = min_v(a, min_v(b, c));
			st.hi[i] = max_v(a, max_v(b, c));
			st.mid[i] = (st.lo[i] + st.hi[i]) * 0.5f;
			st.order[i] = i;
		}

		nodes.reserve(std::max<size_t>(1, size_t(n) / 2));
		nodes.push_back(BvhNode{});
		std::vector<BvhRange> open;
		open.push_back({ 0, 0, n, 0 });

		while (!open.empty()) {
			const BvhRange rng = open.back();
			open.pop_back();
			Vec3f bmin{ k_inf, k_inf, k_inf };
			Vec3f bmax{ -k_inf, -k_inf, -k_inf };
			Vec3f cmin{ k_inf, k_inf, k_inf };
			Vec3f cmax{ -k_inf, -k_inf, -k_inf };
			for (int32_t i = rng.from; i < rng.to; i++) {
				const int32_t t = st.order[i];
				bmin = min_v(bmin, st.lo[t]);
				bmax = max_v(bmax, st.hi[t]);
				cmin = min_v(cmin, st.mid[t]);
				cmax = max_v(cmax, st.mid[t]);
			}
			const int32_t split = (rng.to - rng.from <= k_bvh_leaf_size || rng.depth >= k_bvh_max_depth)
					? -1
					: split_bvh_range(st, rng.from, rng.to, cmin, cmax);
			if (split < 0) {
				nodes[rng.node] = BvhNode{ bmin, rng.from, bmax, rng.to - rng.from };
				continue;
			}
			const int32_t left = int32_t(nodes.size());
			nodes.push_back(BvhNode{});
			nodes.push_back(BvhNode{});
			nodes[rng.node] = BvhNode{ bmin, left, bmax, 0 };
			open.push_back({ left, rng.from, split, rng.depth + 1 });
			open.push_back({ left + 1, split, rng.to, rng.depth + 1 });
		}

		tris.resize(n);
		for (int32_t i = 0; i < n; i++) {
			const int32_t t = st.order[i];
			const Vec3f &a = p_corners[size_t(t) * 3];
			tris[i] = TriData{
				a,
				p_corners[size_t(t) * 3 + 1] - a,
				p_corners[size_t(t) * 3 + 2] - a,
				p_surfaces[t],
			};
		}
	}

	float leak(const RayQuery &p_ray, const std::vector<LeakSurface> &p_surfaces, LeakTraceOut &r_out) const {
		r_out.drawn->clear();
		r_out.blocker = -1;
		r_out.cross = k_inf;
		r_out.crossing = -1;
		float block = k_inf;
		if (tris.empty()) {
			return block;
		}
		const Vec3f inv = inverse_dir(p_ray.d);
		std::array<int32_t, 128> stack{};
		int top = 0;
		stack[top++] = 0;
		while (top > 0) {
			const BvhNode &node = nodes[stack[--top]];
			if (!std::isfinite(enter_aabb(node, p_ray.o, inv, block))) {
				continue;
			}
			if (node.count == 0) {
				top = push_children(stack, top, node.start, p_ray.o, inv);
				continue;
			}
			for (int32_t i = node.start; i < node.start + node.count; i++) {
				const LeakHit h = hit_tri(i, p_ray);
				if (!h.valid || h.t >= block) {
					continue;
				}
				const int32_t surf_idx = tris[i].surface;
				const LeakSurface &s = p_surfaces[surf_idx];
				const bool shown = h.front ? s.front : s.back;
				if (shown && s.blocks) {
					block = h.t;
					r_out.blocker = surf_idx;
					continue;
				}
				if (h.t < r_out.cross) {
					r_out.cross = h.t;
					r_out.crossing = surf_idx;
				}
				if (shown) {
					r_out.drawn->push_back({ h.t, surf_idx });
				}
			}
		}
		if (r_out.cross >= block) {
			r_out.cross = k_inf;
			r_out.crossing = -1;
		}
		for (int64_t k = int64_t(r_out.drawn->size()) - 1; k >= 0; k--) {
			if ((*r_out.drawn)[size_t(k)].first >= block) {
				r_out.drawn->erase(r_out.drawn->begin() + k);
			}
		}
		return block;
	}

	float shell(const Vec3f &p_o, const Vec3f &p_d, const std::vector<LeakSurface> &p_surfaces, bool &r_shown) const {
		r_shown = false;
		float block = k_inf;
		if (tris.empty()) {
			return block;
		}
		const Vec3f inv = inverse_dir(p_d);
		const RayQuery ray{ p_o, p_d };
		std::array<int32_t, 128> stack{};
		int top = 0;
		stack[top++] = 0;
		while (top > 0) {
			const BvhNode &node = nodes[stack[--top]];
			if (!std::isfinite(enter_aabb(node, p_o, inv, block))) {
				continue;
			}
			if (node.count == 0) {
				top = push_children(stack, top, node.start, p_o, inv);
				continue;
			}
			for (int32_t i = node.start; i < node.start + node.count; i++) {
				const LeakHit h = hit_tri(i, ray);
				if (!h.valid || h.t >= block) {
					continue;
				}
				const LeakSurface &s = p_surfaces[tris[i].surface];
				if (!s.blocks) {
					continue;
				}
				block = h.t;
				r_shown = h.front ? s.front : s.back;
			}
		}
		return block;
	}
};

struct BakeConfig {
	float spacing = 1.25f;
	float infer_grow = 0.1f;
	int sample_budget = 256;
	int directions = 256;
	int shell_limit = 13;
	int max_threads = 0;
	bool filter_inside = true;
	bool apply_turn = true;
};

struct RoomPortalScene {
	BakeConfig cfg;
	std::vector<OrientedBox> rooms;
	std::vector<OrientedBox> portals;
	std::vector<std::vector<int32_t>> room_gates;
	std::vector<LeakSurface> surfaces;
	std::vector<std::vector<int32_t>> object_rooms;
	std::vector<Vec3f> corners;
	std::vector<int32_t> tri_surfaces;
	std::vector<Vec3f> explicit_points;
	std::vector<int32_t> explicit_rooms;
	std::vector<Vec3f> ray_dirs;
	int64_t tri_count = 0;
};

struct SamplePoint {
	int32_t room = 0;
	Vec3f point;
};

struct InsideJob {
	const TriangleBvh *bvh = nullptr;
	const std::vector<LeakSurface> *surfaces = nullptr;
	const std::vector<SamplePoint> *candidates = nullptr;
	const std::vector<Vec3f> *shell_dirs = nullptr;
	int shell_limit = 13;
	std::vector<uint8_t> *keep = nullptr;
};

struct TraceJob {
	const RoomPortalScene *scene = nullptr;
	const TriangleBvh *bvh = nullptr;
	const std::vector<SamplePoint> *samples = nullptr;
	const std::vector<Vec3f> *dirs = nullptr;
	std::vector<std::vector<uint8_t>> *thread_seen = nullptr;
	std::atomic<uint32_t> next_sample{ 0 };
};

bool parse_oriented_boxes(const PackedFloat32Array &p_data, std::vector<OrientedBox> &r_boxes) {
	if (p_data.size() % 10 != 0) {
		return false;
	}
	const int count = p_data.size() / 10;
	r_boxes.resize(count);
	const float *ptr = p_data.ptr();
	for (int i = 0; i < count; i++) {
		const float *b = ptr + size_t(i) * 10;
		for (int k = 0; k < 10; k++) {
			if (!std::isfinite(b[k])) {
				return false;
			}
		}
		const float qlen_sq = b[3] * b[3] + b[4] * b[4] + b[5] * b[5] + b[6] * b[6];
		if (!(qlen_sq > k_eps)) {
			return false;
		}
		const float inv_q = 1.0f / std::sqrt(qlen_sq);
		r_boxes[i].centre = { b[0], b[1], b[2] };
		r_boxes[i].rot = { b[3] * inv_q, b[4] * inv_q, b[5] * inv_q, b[6] * inv_q };
		r_boxes[i].half = abs_v({ b[7], b[8], b[9] });
	}
	return true;
}

void add_unique_gate(std::vector<int32_t> &r_gates, int32_t p_portal_idx) {
	for (int32_t existing : r_gates) {
		if (existing == p_portal_idx) {
			return;
		}
	}
	r_gates.push_back(p_portal_idx);
}

bool parse_portal_gates(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array portal_data = p_spec.get("portal_boxes", PackedFloat32Array());
	if (!parse_oriented_boxes(portal_data, r_scene.portals)) {
		return false;
	}
	const int32_t room_count = int32_t(r_scene.rooms.size());
	const int32_t portal_count = int32_t(r_scene.portals.size());
	r_scene.room_gates.assign(size_t(room_count), {});

	if (p_spec.has("portal_gate_rooms")) {
		const PackedInt32Array pairs = p_spec.get("portal_gate_rooms", PackedInt32Array());
		if (pairs.size() % 2 != 0) {
			return false;
		}
		for (int i = 0; i < pairs.size(); i += 2) {
			const int32_t r = pairs[i];
			const int32_t p = pairs[i + 1];
			if (r < 0 || r >= room_count || p < 0 || p >= portal_count) {
				return false;
			}
			add_unique_gate(r_scene.room_gates[size_t(r)], p);
		}
		return true;
	}

	if (p_spec.has("portal_ends")) {
		const PackedInt32Array ends = p_spec.get("portal_ends", PackedInt32Array());
		if (ends.size() != portal_count * 2) {
			return false;
		}
		for (int32_t p = 0; p < portal_count; p++) {
			const int32_t a = ends[p * 2];
			const int32_t b = ends[p * 2 + 1];
			if (a >= room_count || b >= room_count) {
				return false;
			}
			if (a >= 0) {
				add_unique_gate(r_scene.room_gates[size_t(a)], p);
			}
			if (b >= 0 && b != a) {
				add_unique_gate(r_scene.room_gates[size_t(b)], p);
			}
		}
		return true;
	}

	for (int32_t p = 0; p < portal_count; p++) {
		Vec3f pmin, pmax;
		r_scene.portals[size_t(p)].world_bounds(pmin, pmax);
		for (int32_t r = 0; r < room_count; r++) {
			if (r_scene.rooms[size_t(r)].may_overlap(pmin, pmax, r_scene.cfg.infer_grow)) {
				add_unique_gate(r_scene.room_gates[size_t(r)], p);
			}
		}
	}
	return true;
}

bool parse_candidates(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array pts = p_spec.get("candidate_points", PackedFloat32Array());
	const PackedInt32Array pt_rooms = p_spec.get("candidate_rooms", PackedInt32Array());
	if (pts.is_empty() && pt_rooms.is_empty()) {
		return true;
	}
	if (pts.size() % 3 != 0 || pt_rooms.size() != pts.size() / 3) {
		return false;
	}
	const int count = pt_rooms.size();
	const int32_t room_count = int32_t(r_scene.rooms.size());
	r_scene.explicit_points.resize(count);
	r_scene.explicit_rooms.resize(count);
	const float *ptr = pts.ptr();
	for (int i = 0; i < count; i++) {
		const Vec3f pt{ ptr[size_t(i) * 3], ptr[size_t(i) * 3 + 1], ptr[size_t(i) * 3 + 2] };
		const int32_t r = pt_rooms[i];
		if (!is_finite_v(pt) || r < 0 || r >= room_count) {
			return false;
		}
		r_scene.explicit_points[size_t(i)] = pt;
		r_scene.explicit_rooms[size_t(i)] = r;
	}
	return true;
}

bool parse_triangles(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array tri_verts = p_spec.get("triangle_vertices", PackedFloat32Array());
	const PackedFloat32Array verts = p_spec.get("vertices", PackedFloat32Array());
	const PackedInt32Array indices = p_spec.get("indices", PackedInt32Array());

	if (!tri_verts.is_empty()) {
		if (!verts.is_empty() || !indices.is_empty() || tri_verts.size() % 9 != 0) {
			return false;
		}
		const int corner_count = tri_verts.size() / 3;
		r_scene.corners.resize(corner_count);
		const float *ptr = tri_verts.ptr();
		for (int i = 0; i < corner_count; i++) {
			const Vec3f v{ ptr[size_t(i) * 3], ptr[size_t(i) * 3 + 1], ptr[size_t(i) * 3 + 2] };
			if (!is_finite_v(v)) {
				return false;
			}
			r_scene.corners[size_t(i)] = v;
		}
		r_scene.tri_count = tri_verts.size() / 9;
		return true;
	}

	if (verts.is_empty() && indices.is_empty()) {
		return true;
	}
	if (verts.size() % 3 != 0 || indices.size() % 3 != 0) {
		return false;
	}
	const int vert_count = verts.size() / 3;
	const float *vptr = verts.ptr();
	for (int i = 0; i < verts.size(); i++) {
		if (!std::isfinite(vptr[i])) {
			return false;
		}
	}
	r_scene.corners.resize(indices.size());
	for (int i = 0; i < indices.size(); i++) {
		const int32_t idx = indices[i];
		if (idx < 0 || idx >= vert_count) {
			return false;
		}
		r_scene.corners[size_t(i)] = {
			vptr[size_t(idx) * 3],
			vptr[size_t(idx) * 3 + 1],
			vptr[size_t(idx) * 3 + 2],
		};
	}
	r_scene.tri_count = indices.size() / 3;
	return true;
}

bool parse_surfaces_and_objects(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedInt32Array surf_objs = p_spec.get("surface_objects", PackedInt32Array());
	const PackedInt32Array surf_flags = p_spec.get("surface_flags", PackedInt32Array());
	const PackedInt32Array tri_surfs = p_spec.get("triangle_surfaces", PackedInt32Array());

	if (!surf_objs.is_empty() && !surf_flags.is_empty() && surf_objs.size() != surf_flags.size()) {
		return false;
	}
	int32_t surf_count = int32_t(std::max(surf_objs.size(), surf_flags.size()));
	if (surf_count == 0 && r_scene.tri_count > 0 && tri_surfs.is_empty()) {
		surf_count = 1;
	}
	r_scene.surfaces.resize(size_t(surf_count));
	for (int32_t s = 0; s < surf_count; s++) {
		const int32_t flags = surf_flags.is_empty() ? k_default_surface_flags : surf_flags[s];
		r_scene.surfaces[size_t(s)] = LeakSurface{
			surf_objs.is_empty() ? -1 : surf_objs[s],
			(flags & k_flag_front) != 0,
			(flags & k_flag_back) != 0,
			(flags & k_flag_blocks) != 0,
		};
	}

	if (r_scene.tri_count == 0) {
		if (!tri_surfs.is_empty()) {
			return false;
		}
	} else if (tri_surfs.is_empty()) {
		if (surf_count < 1) {
			return false;
		}
		r_scene.tri_surfaces.assign(size_t(r_scene.tri_count), 0);
	} else {
		if (int64_t(tri_surfs.size()) != r_scene.tri_count) {
			return false;
		}
		r_scene.tri_surfaces.resize(size_t(r_scene.tri_count));
		for (int64_t t = 0; t < r_scene.tri_count; t++) {
			const int32_t s = tri_surfs[t];
			if (s < 0 || s >= surf_count) {
				return false;
			}
			r_scene.tri_surfaces[size_t(t)] = s;
		}
	}

	const PackedInt32Array offsets = p_spec.get("object_room_offsets", PackedInt32Array());
	const PackedInt32Array obj_rooms = p_spec.get("object_rooms", PackedInt32Array());
	if (offsets.is_empty()) {
		return obj_rooms.is_empty();
	}
	if (offsets[0] != 0 || offsets[offsets.size() - 1] > obj_rooms.size()) {
		return false;
	}
	const int obj_count = offsets.size() - 1;
	r_scene.object_rooms.resize(size_t(obj_count));
	for (int o = 0; o < obj_count; o++) {
		const int32_t beg = offsets[o];
		const int32_t end = offsets[o + 1];
		if (beg < 0 || end < beg) {
			return false;
		}
		auto &dst = r_scene.object_rooms[size_t(o)];
		dst.reserve(size_t(end - beg));
		for (int32_t k = beg; k < end; k++) {
			dst.push_back(obj_rooms[k]);
		}
	}
	return true;
}

std::vector<Vec3f> build_sphere_directions(int p_count) {
	std::vector<Vec3f> dirs(static_cast<size_t>(p_count));
	for (int j = 0; j < p_count; j++) {
		const float y = 1.0f - 2.0f * (float(j) + 0.5f) / float(p_count);
		const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
		const float phi = 2.0f * k_pi * std::fmod(float(j) * k_golden, 1.0f);
		dirs[size_t(j)] = { r * std::cos(phi), y, r * std::sin(phi) };
	}
	return dirs;
}

bool parse_ray_directions(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array raw = p_spec.get("ray_directions", PackedFloat32Array());
	const bool has_apply_turn = p_spec.has("apply_turn");
	if (raw.is_empty()) {
		if (r_scene.cfg.directions < 1 || r_scene.cfg.directions > k_max_directions) {
			return false;
		}
		r_scene.cfg.apply_turn = has_apply_turn ? bool(p_spec.get("apply_turn", true)) : true;
		r_scene.ray_dirs = build_sphere_directions(r_scene.cfg.directions);
		return true;
	}
	if (raw.size() % 3 != 0) {
		return false;
	}
	const int count = raw.size() / 3;
	if (count < 1 || count > k_max_directions) {
		return false;
	}
	r_scene.ray_dirs.resize(size_t(count));
	const float *ptr = raw.ptr();
	for (int i = 0; i < count; i++) {
		const Vec3f d{ ptr[size_t(i) * 3], ptr[size_t(i) * 3 + 1], ptr[size_t(i) * 3 + 2] };
		const float lsq = length_sq(d);
		if (!is_finite_v(d) || !(lsq > k_eps)) {
			return false;
		}
		r_scene.ray_dirs[size_t(i)] = d * (1.0f / std::sqrt(lsq));
	}
	r_scene.cfg.apply_turn = has_apply_turn ? bool(p_spec.get("apply_turn", false)) : false;
	return true;
}

bool parse_room_portal_spec(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array room_data = p_spec.get("room_boxes", PackedFloat32Array());
	if (room_data.is_empty() || !parse_oriented_boxes(room_data, r_scene.rooms)) {
		return false;
	}
	r_scene.cfg.spacing = float(p_spec.get("spacing", 1.25f));
	r_scene.cfg.infer_grow = float(p_spec.get("infer_grow", 0.1f));
	r_scene.cfg.sample_budget = int(p_spec.get("sample_budget", 256));
	r_scene.cfg.directions = int(p_spec.get("directions", 256));
	r_scene.cfg.shell_limit = int(p_spec.get("shell_limit", 13));
	r_scene.cfg.max_threads = int(p_spec.get("max_threads", 0));
	r_scene.cfg.filter_inside = bool(p_spec.get("filter_inside", true));
	if (!std::isfinite(r_scene.cfg.spacing) || !std::isfinite(r_scene.cfg.infer_grow) || r_scene.cfg.infer_grow < 0.0f || r_scene.cfg.sample_budget < 1) {
		return false;
	}
	if (r_scene.cfg.spacing < 0.0f) {
		r_scene.cfg.spacing = 0.0f;
	}
	return parse_portal_gates(p_spec, r_scene) &&
			parse_candidates(p_spec, r_scene) &&
			parse_triangles(p_spec, r_scene) &&
			parse_surfaces_and_objects(p_spec, r_scene) &&
			parse_ray_directions(p_spec, r_scene);
}

std::vector<Vec3f> build_shell_directions() {
	std::vector<Vec3f> dirs;
	dirs.reserve(26);
	for (int x = -1; x <= 1; x++) {
		for (int y = -1; y <= 1; y++) {
			for (int z = -1; z <= 1; z++) {
				if (x == 0 && y == 0 && z == 0) {
					continue;
				}
				const Vec3f v{ float(x), float(y), float(z) };
				dirs.push_back(v * (1.0f / std::sqrt(length_sq(v))));
			}
		}
	}
	return dirs;
}

bool any_gate_contains(const RoomPortalScene &p_scene, int32_t p_room, const Vec3f &p_point) {
	for (int32_t gate_idx : p_scene.room_gates[size_t(p_room)]) {
		if (p_scene.portals[size_t(gate_idx)].contains(p_point)) {
			return true;
		}
	}
	return false;
}

bool add_grid_candidates(const RoomPortalScene &p_scene, int32_t p_room, std::vector<SamplePoint> &r_out) {
	const OrientedBox &box = p_scene.rooms[size_t(p_room)];
	const Vec3f h = box.half;
	const float volume = std::max(0.0f, 8.0f * h.x * h.y * h.z);
	const float s = std::max(p_scene.cfg.spacing, std::cbrtf(volume / float(p_scene.cfg.sample_budget)));
	const int nx = s > 0.0f ? std::max(1, int(std::ceil(2.0f * std::max(0.0f, h.x) / s))) : 1;
	const int ny = s > 0.0f ? std::max(1, int(std::ceil(2.0f * std::max(0.0f, h.y) / s))) : 1;
	const int nz = s > 0.0f ? std::max(1, int(std::ceil(2.0f * std::max(0.0f, h.z) / s))) : 1;
	if (int64_t(nx) * int64_t(ny) * int64_t(nz) > k_max_room_candidates) {
		return false;
	}
	for (int i = 0; i < nx; i++) {
		for (int j = 0; j < ny; j++) {
			for (int k = 0; k < nz; k++) {
				const Vec3f local{
					-h.x + (float(i) + 0.5f) * 2.0f * h.x / float(nx),
					-h.y + (float(j) + 0.5f) * 2.0f * h.y / float(ny),
					-h.z + (float(k) + 0.5f) * 2.0f * h.z / float(nz),
				};
				const Vec3f point = box.centre + box.rot.rotate(local);
				if (!any_gate_contains(p_scene, p_room, point)) {
					r_out.push_back({ p_room, point });
				}
			}
		}
	}
	return true;
}

bool build_candidates(const RoomPortalScene &p_scene, std::vector<SamplePoint> &r_candidates) {
	if (!p_scene.explicit_points.empty()) {
		r_candidates.resize(p_scene.explicit_points.size());
		for (size_t i = 0; i < p_scene.explicit_points.size(); i++) {
			r_candidates[i] = { p_scene.explicit_rooms[i], p_scene.explicit_points[i] };
		}
		return true;
	}
	for (int32_t r = 0; r < int32_t(p_scene.rooms.size()); r++) {
		if (!add_grid_candidates(p_scene, r, r_candidates)) {
			return false;
		}
	}
	return true;
}

bool point_inside_shell(const InsideJob &p_job, const Vec3f &p_pt) {
	int bad = 0;
	for (const Vec3f &d : *p_job.shell_dirs) {
		bool shown = false;
		const float t = p_job.bvh->shell(p_pt, d, *p_job.surfaces, shown);
		const bool open = !std::isfinite(t);
		if (d.y > 0.999f && !open && !shown) {
			return false;
		}
		if (open || !shown) {
			bad++;
		}
	}
	return bad < p_job.shell_limit;
}

void inside_worker(void *p_userdata, uint32_t p_idx) {
	const auto *job = static_cast<const InsideJob *>(p_userdata);
	(*job->keep)[p_idx] = point_inside_shell(*job, (*job->candidates)[p_idx].point) ? 1 : 0;
}

int compute_task_count(int p_item_count, int p_max_threads) {
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	const bool nested = pool && (pool->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID || pool->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);
	if (!pool || nested || p_max_threads == 1 || p_item_count <= 1) {
		return 1;
	}
	const int cap = std::max(1, std::min(p_item_count, pool->get_thread_count()));
	return p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
}

std::vector<SamplePoint> filter_candidates(const RoomPortalScene &p_scene, const TriangleBvh &p_bvh, const std::vector<SamplePoint> &p_candidates) {
	if (!p_scene.cfg.filter_inside || p_candidates.empty()) {
		return p_candidates;
	}
	const std::vector<Vec3f> shell_dirs = build_shell_directions();
	std::vector<uint8_t> keep(p_candidates.size(), 0);
	InsideJob job{ &p_bvh, &p_scene.surfaces, &p_candidates, &shell_dirs, p_scene.cfg.shell_limit, &keep };
	const int count = int(p_candidates.size());
	const int tasks = count < 16 ? 1 : compute_task_count(count, p_scene.cfg.max_threads);
	if (tasks <= 1) {
		for (int i = 0; i < count; i++) {
			inside_worker(&job, uint32_t(i));
		}
	} else {
		WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
		const WorkerThreadPool::GroupID gid = pool->add_native_group_task(&inside_worker, &job, count, tasks, true, "GardenBakerRoomPortalShell");
		pool->wait_for_group_task_completion(gid);
	}
	std::vector<SamplePoint> kept;
	kept.reserve(p_candidates.size());
	for (size_t i = 0; i < p_candidates.size(); i++) {
		if (keep[i] != 0) {
			kept.push_back(p_candidates[i]);
		}
	}
	return kept;
}

Quatf turn_quat(uint32_t p_i) {
	float u[3];
	for (int k = 0; k < 3; k++) {
		u[k] = float(std::fmod(0.5 + double(p_i) * k_turns[k], 1.0));
	}
	const float a = std::sqrt(std::max(0.0f, 1.0f - u[0]));
	const float b = std::sqrt(std::max(0.0f, u[0]));
	const float p = 2.0f * k_pi * u[1];
	const float q = 2.0f * k_pi * u[2];
	return { a * std::sin(p), a * std::cos(p), b * std::sin(q), b * std::cos(q) };
}

void mark_object_rooms(const RoomPortalScene &p_scene, int32_t p_obj, int32_t p_room, uint8_t *r_seen_row) {
	if (p_obj < 0 || size_t(p_obj) >= p_scene.object_rooms.size()) {
		return;
	}
	const std::vector<int32_t> &member = p_scene.object_rooms[size_t(p_obj)];
	if (member.empty()) {
		return;
	}
	for (int32_t x : member) {
		if (x == p_room) {
			return;
		}
	}
	const int32_t room_count = int32_t(p_scene.rooms.size());
	for (int32_t x : member) {
		if (x >= 0 && x < room_count) {
			r_seen_row[x] = 1;
		}
	}
}

RayResult trace_single_ray(
		const RoomPortalScene &p_scene,
		const TriangleBvh &p_bvh,
		const SamplePoint &p_sample,
		const Vec3f &p_dir,
		LeakTraceOut &r_trace) {
	RayResult res;
	res.block = p_bvh.leak(RayQuery{ p_sample.point, p_dir }, p_scene.surfaces, r_trace);
	res.blocker = r_trace.blocker;
	res.cross = r_trace.cross;
	for (int32_t gate_idx : p_scene.room_gates[size_t(p_sample.room)]) {
		const float t = p_scene.portals[size_t(gate_idx)].entry(p_sample.point, p_dir);
		if (t < res.portal) {
			res.portal = t;
		}
	}
	return res;
}

void record_seen(
		const RoomPortalScene &p_scene,
		const RayResult &p_ray,
		const std::vector<std::pair<float, int32_t>> &p_drawn,
		int32_t p_room,
		uint8_t *r_seen_row) {
	const bool leaked = p_ray.cross < p_ray.portal;
	if (p_ray.blocker >= 0 && (p_ray.block < p_ray.portal || leaked)) {
		mark_object_rooms(p_scene, p_scene.surfaces[size_t(p_ray.blocker)].object, p_room, r_seen_row);
	}
	for (const std::pair<float, int32_t> &entry : p_drawn) {
		if (entry.first < p_ray.portal || leaked) {
			mark_object_rooms(p_scene, p_scene.surfaces[size_t(entry.second)].object, p_room, r_seen_row);
		}
	}
}

void trace_worker(void *p_userdata, uint32_t p_task_idx) {
	auto *job = static_cast<TraceJob *>(p_userdata);
	const RoomPortalScene &scene = *job->scene;
	const size_t room_count = scene.rooms.size();
	uint8_t *seen = (*job->thread_seen)[p_task_idx].data();
	std::vector<std::pair<float, int32_t>> drawn;
	const uint32_t sample_count = uint32_t(job->samples->size());

	while (true) {
		const uint32_t idx = job->next_sample.fetch_add(1, std::memory_order_relaxed);
		if (idx >= sample_count) {
			break;
		}
		const SamplePoint &sp = (*job->samples)[idx];
		uint8_t *row = seen + size_t(sp.room) * room_count;
		const Quatf turn = scene.cfg.apply_turn ? turn_quat(idx) : Quatf{};
		for (const Vec3f &base_dir : *job->dirs) {
			const Vec3f dir = scene.cfg.apply_turn ? turn.rotate(base_dir) : base_dir;
			LeakTraceOut trace{ &drawn };
			const RayResult ray = trace_single_ray(scene, *job->bvh, sp, dir, trace);
			record_seen(scene, ray, drawn, sp.room, row);
		}
	}
}

std::vector<uint8_t> trace_all_samples(
		const RoomPortalScene &p_scene,
		const TriangleBvh &p_bvh,
		const std::vector<SamplePoint> &p_samples) {
	const size_t matrix_size = p_scene.rooms.size() * p_scene.rooms.size();
	std::vector<uint8_t> leak(matrix_size, 0);
	if (p_samples.empty()) {
		return leak;
	}
	const int tasks = compute_task_count(int(p_samples.size()), p_scene.cfg.max_threads);
	std::vector<std::vector<uint8_t>> thread_seen(size_t(tasks), std::vector<uint8_t>(matrix_size, 0));
	TraceJob job{ &p_scene, &p_bvh, &p_samples, &p_scene.ray_dirs, &thread_seen };
	if (tasks <= 1) {
		trace_worker(&job, 0);
	} else {
		WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
		const WorkerThreadPool::GroupID gid = pool->add_native_group_task(&trace_worker, &job, tasks, tasks, true, "GardenBakerRoomPortalTrace");
		pool->wait_for_group_task_completion(gid);
	}
	for (const std::vector<uint8_t> &local : thread_seen) {
		for (size_t k = 0; k < matrix_size; k++) {
			leak[k] |= local[k];
		}
	}
	return leak;
}

Dictionary build_result_dict(
		const RoomPortalScene &p_scene,
		const std::vector<SamplePoint> &p_kept,
		size_t p_candidate_count,
		const std::vector<uint8_t> &p_leak) {
	const int32_t room_count = int32_t(p_scene.rooms.size());
	std::vector<int32_t> per_room(size_t(room_count), 0);
	for (const SamplePoint &sp : p_kept) {
		per_room[size_t(sp.room)]++;
	}

	Array leaks_arr;
	leaks_arr.resize(room_count);
	PackedInt32Array samples_arr;
	samples_arr.resize(room_count);
	int32_t *samples_ptr = samples_arr.ptrw();
	int64_t pairs = 0;
	int64_t empty_rooms = 0;
	std::vector<int32_t> row_buf;
	row_buf.reserve(size_t(room_count));

	for (int32_t r = 0; r < room_count; r++) {
		samples_ptr[r] = per_room[size_t(r)];
		const bool is_empty = per_room[size_t(r)] == 0;
		if (is_empty) {
			empty_rooms++;
		}
		row_buf.clear();
		for (int32_t x = 0; x < room_count; x++) {
			if (x != r && (is_empty || p_leak[size_t(r) * size_t(room_count) + size_t(x)] != 0)) {
				row_buf.push_back(x);
			}
		}
		PackedInt32Array row;
		row.resize(int(row_buf.size()));
		if (!row_buf.empty()) {
			int32_t *row_ptr = row.ptrw();
			for (size_t i = 0; i < row_buf.size(); i++) {
				row_ptr[i] = row_buf[i];
			}
		}
		pairs += int64_t(row_buf.size());
		leaks_arr[r] = row;
	}

	Dictionary result;
	result["ok"] = true;
	result["leaks"] = leaks_arr;
	result["samples"] = samples_arr;
	result["candidates"] = int64_t(p_candidate_count);
	result["rays"] = int64_t(p_kept.size()) * int64_t(p_scene.ray_dirs.size());
	result["triangles"] = p_scene.tri_count;
	result["pairs"] = pairs;
	result["empty_rooms"] = empty_rooms;
	return result;
}

} // namespace

Dictionary bake_room_leaks_v1(const Dictionary &p_spec) {
	Dictionary fail;
	fail["ok"] = false;

	RoomPortalScene scene;
	if (!parse_room_portal_spec(p_spec, scene)) {
		return fail;
	}

	std::vector<SamplePoint> candidates;
	if (!build_candidates(scene, candidates)) {
		return fail;
	}

	TriangleBvh bvh;
	bvh.build(scene.corners, scene.tri_surfaces);

	const std::vector<SamplePoint> kept = filter_candidates(scene, bvh, candidates);
	const std::vector<uint8_t> leak = trace_all_samples(scene, bvh, kept);
	return build_result_dict(scene, kept, candidates.size(), leak);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_room_leaks_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_room_leaks_v1(p_spec);
}
