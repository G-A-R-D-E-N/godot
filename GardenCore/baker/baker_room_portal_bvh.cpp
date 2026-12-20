/**************************************************************************/
/*  baker_room_portal_bvh.cpp                                             */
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

#include "baker_room_portal_internal.h"

#include "core/object/worker_thread_pool.h"

#include <atomic>

namespace GardenBaker {
namespace room_portal_detail {
namespace {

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

struct BvhAxis {
	int axis = 0;
	float start = 0.0f;
	float width = 0.0f;
};

struct BvhBins {
	std::array<int32_t, k_bvh_bins> count{};
	std::array<Vec3f, k_bvh_bins> bmin;
	std::array<Vec3f, k_bvh_bins> bmax;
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

BvhAxis pick_bvh_axis(const Vec3f &p_cmin, const Vec3f &p_cmax) {
	const Vec3f extent = p_cmax - p_cmin;
	const int axis = (extent.x >= extent.y && extent.x >= extent.z) ? 0 : (extent.y >= extent.z ? 1 : 2);
	return { axis, axis_of(p_cmin, axis), axis_of(extent, axis) };
}

void fill_bvh_bins(const BvhBuildState &p_st, const BvhRange &p_rng, const BvhAxis &p_ax, BvhBins &r_bins) {
	r_bins.bmin.fill({ k_inf, k_inf, k_inf });
	r_bins.bmax.fill({ -k_inf, -k_inf, -k_inf });
	for (int32_t i = p_rng.from; i < p_rng.to; i++) {
		const int32_t t = p_st.order[i];
		const int b = bvh_bin(axis_of(p_st.mid[t], p_ax.axis), p_ax.start, p_ax.width);
		r_bins.count[b]++;
		r_bins.bmin[b] = min_v(r_bins.bmin[b], p_st.lo[t]);
		r_bins.bmax[b] = max_v(r_bins.bmax[b], p_st.hi[t]);
	}
}

int choose_best_bvh_bin(const BvhBins &p_bins, int32_t p_total) {
	std::array<float, k_bvh_bins> left_cost{};
	Vec3f run_min{ k_inf, k_inf, k_inf };
	Vec3f run_max{ -k_inf, -k_inf, -k_inf };
	int32_t run = 0;
	for (int b = 0; b < k_bvh_bins - 1; b++) {
		run += p_bins.count[b];
		if (p_bins.count[b] > 0) {
			run_min = min_v(run_min, p_bins.bmin[b]);
			run_max = max_v(run_max, p_bins.bmax[b]);
		}
		left_cost[b] = run == 0 ? 0.0f : box_area(run_min, run_max) * float(run);
	}

	run_min = { k_inf, k_inf, k_inf };
	run_max = { -k_inf, -k_inf, -k_inf };
	run = 0;
	int best = -1;
	float best_cost = k_inf;
	for (int b = k_bvh_bins - 1; b > 0; b--) {
		run += p_bins.count[b];
		if (p_bins.count[b] > 0) {
			run_min = min_v(run_min, p_bins.bmin[b]);
			run_max = max_v(run_max, p_bins.bmax[b]);
		}
		const int32_t left_count = p_total - run;
		if (run == 0 || left_count == 0) {
			continue;
		}
		const float cost = left_cost[b - 1] + box_area(run_min, run_max) * float(run);
		if (cost < best_cost) {
			best_cost = cost;
			best = b;
		}
	}
	return best;
}

int32_t partition_bvh_order(BvhBuildState &r_st, const BvhRange &p_rng, const BvhAxis &p_ax, int p_best) {
	int32_t i0 = p_rng.from;
	int32_t i1 = p_rng.to - 1;
	while (i0 <= i1) {
		if (bvh_bin(axis_of(r_st.mid[r_st.order[i0]], p_ax.axis), p_ax.start, p_ax.width) < p_best) {
			i0++;
		} else {
			std::swap(r_st.order[i0], r_st.order[i1]);
			i1--;
		}
	}
	return (i0 == p_rng.from || i0 == p_rng.to) ? -1 : i0;
}

int32_t split_bvh_range(BvhBuildState &r_st, const BvhRange &p_rng, const Vec3f &p_cmin, const Vec3f &p_cmax) {
	const BvhAxis ax = pick_bvh_axis(p_cmin, p_cmax);
	if (!(ax.width > 0.0f)) {
		return -1;
	}
	BvhBins bins;
	fill_bvh_bins(r_st, p_rng, ax, bins);
	const int best = choose_best_bvh_bin(bins, p_rng.to - p_rng.from);
	if (best < 0) {
		return -1;
	}
	return partition_bvh_order(r_st, p_rng, ax, best);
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

} // namespace

float OrientedBox::entry(const Vec3f &p_o, const Vec3f &p_d) const {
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

void OrientedBox::world_bounds(Vec3f &r_min, Vec3f &r_max) const {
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

bool OrientedBox::may_overlap(const Vec3f &p_min, const Vec3f &p_max, float p_grow) const {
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

LeakHit TriangleBvh::hit_tri(int32_t p_idx, const RayQuery &p_ray) const {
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

int TriangleBvh::push_children(std::array<int32_t, 128> &r_stack, int p_top, int32_t p_left, const Vec3f &p_o, const Vec3f &p_inv) const {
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

void TriangleBvh::trace_leak_leaf(
		const BvhNode &p_node,
		const RayQuery &p_ray,
		const std::vector<LeakSurface> &p_surfaces,
		float &r_block,
		LeakTraceOut &r_out) const {
	for (int32_t i = p_node.start; i < p_node.start + p_node.count; i++) {
		const LeakHit h = hit_tri(i, p_ray);
		if (!h.valid || h.t >= r_block) {
			continue;
		}
		const int32_t surf_idx = tris[i].surface;
		const LeakSurface &s = p_surfaces[surf_idx];
		const bool shown = h.front ? s.front : s.back;
		if (shown && s.blocks) {
			r_block = h.t;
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

void TriangleBvh::build(const std::vector<Vec3f> &p_corners, const std::vector<int32_t> &p_surfaces) {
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
				: split_bvh_range(st, rng, cmin, cmax);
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

float TriangleBvh::leak(const RayQuery &p_ray, const std::vector<LeakSurface> &p_surfaces, LeakTraceOut &r_out) const {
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
		trace_leak_leaf(node, p_ray, p_surfaces, block, r_out);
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

float TriangleBvh::shell(const Vec3f &p_o, const Vec3f &p_d, const std::vector<LeakSurface> &p_surfaces, bool &r_shown) const {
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

} // namespace room_portal_detail
} // namespace GardenBaker
