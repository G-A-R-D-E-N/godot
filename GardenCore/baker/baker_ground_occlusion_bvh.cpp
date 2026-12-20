/**************************************************************************/
/*  baker_ground_occlusion_bvh.cpp                                        */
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

#include "baker_ground_occlusion_internal.h"

namespace GardenBaker {
namespace gocc_detail {
namespace {

inline bool slab_enter(const BvhNode &p_node, const RaySpec &p_ray, const TraverseState &p_st, float p_tmax, float &r_enter) {
#if GARDEN_GOCC_SSE2
	const __m128 t0 = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(&p_node.bmin.x), p_st.orig_v), p_st.inv_v);
	const __m128 t1 = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(&p_node.bmax.x), p_st.orig_v), p_st.inv_v);
	const __m128 nv = _mm_min_ps(t0, t1);
	const __m128 fv = _mm_max_ps(t0, t1);
	const __m128 ny = _mm_shuffle_ps(nv, nv, _MM_SHUFFLE(1, 1, 1, 1));
	const __m128 nz = _mm_shuffle_ps(nv, nv, _MM_SHUFFLE(2, 2, 2, 2));
	const __m128 fy = _mm_shuffle_ps(fv, fv, _MM_SHUFFLE(1, 1, 1, 1));
	const __m128 fz = _mm_shuffle_ps(fv, fv, _MM_SHUFFLE(2, 2, 2, 2));
	const __m128 ev = _mm_max_ss(_mm_set_ss(p_ray.t_min), _mm_max_ss(nv, _mm_max_ss(ny, nz)));
	const __m128 xv = _mm_min_ss(_mm_set_ss(p_tmax), _mm_min_ss(fv, _mm_min_ss(fy, fz)));
	r_enter = _mm_cvtss_f32(ev);
	return _mm_comile_ss(ev, xv) != 0;
#else
	const float t0x = (p_node.bmin.x - p_ray.origin.x) * p_st.inv.x;
	const float t1x = (p_node.bmax.x - p_ray.origin.x) * p_st.inv.x;
	const float t0y = (p_node.bmin.y - p_ray.origin.y) * p_st.inv.y;
	const float t1y = (p_node.bmax.y - p_ray.origin.y) * p_st.inv.y;
	const float t0z = (p_node.bmin.z - p_ray.origin.z) * p_st.inv.z;
	const float t1z = (p_node.bmax.z - p_ray.origin.z) * p_st.inv.z;
	r_enter = std::max(p_ray.t_min, std::max(std::min(t0x, t1x), std::max(std::min(t0y, t1y), std::min(t0z, t1z))));
	const float exit_t = std::min(p_tmax, std::min(std::max(t0x, t1x), std::min(std::max(t0y, t1y), std::max(t0z, t1z))));
	return r_enter <= exit_t;
#endif
}

void init_sah_bins(SahBins &r_bins) {
	for (int b = 0; b < k_sah_bins; b++) {
		r_bins.counts[b] = 0;
		r_bins.lo[b] = { k_inf, k_inf, k_inf };
		r_bins.hi[b] = { -k_inf, -k_inf, -k_inf };
	}
}

void fill_sah_bins(const BvhBuildState &p_st, const SahSpan &p_span, int p_axis, SahBins &r_bins) {
	init_sah_bins(r_bins);
	const float origin = p_span.cmin.axis(p_axis);
	const float extent = p_span.cmax.axis(p_axis) - origin;
	for (int i = p_span.start; i < p_span.start + p_span.count; i++) {
		const size_t t = static_cast<size_t>(p_st.order[static_cast<size_t>(i)]);
		const int b = sah_bin_idx(p_st.centroids[t].axis(p_axis), origin, extent);
		r_bins.counts[b]++;
		r_bins.lo[b] = Vec3f::vmin(r_bins.lo[b], p_st.tri_min[t]);
		r_bins.hi[b] = Vec3f::vmax(r_bins.hi[b], p_st.tri_max[t]);
	}
}

void sweep_sah_axis(const SahBins &p_bins, int p_axis, SahBest &r_best) {
	float right_area[k_sah_bins] = {};
	int right_count[k_sah_bins] = {};
	Vec3f rlo = { k_inf, k_inf, k_inf };
	Vec3f rhi = { -k_inf, -k_inf, -k_inf };
	for (int b = k_sah_bins - 1, rn = 0; b > 0; b--) {
		rlo = Vec3f::vmin(rlo, p_bins.lo[b]);
		rhi = Vec3f::vmax(rhi, p_bins.hi[b]);
		rn += p_bins.counts[b];
		right_count[b] = rn;
		right_area[b] = half_area(rlo, rhi);
	}
	Vec3f llo = { k_inf, k_inf, k_inf };
	Vec3f lhi = { -k_inf, -k_inf, -k_inf };
	for (int b = 1, ln = 0; b < k_sah_bins; b++) {
		llo = Vec3f::vmin(llo, p_bins.lo[b - 1]);
		lhi = Vec3f::vmax(lhi, p_bins.hi[b - 1]);
		ln += p_bins.counts[b - 1];
		if (ln == 0 || right_count[b] == 0) {
			continue;
		}
		const float cost = half_area(llo, lhi) * static_cast<float>(ln) + right_area[b] * static_cast<float>(right_count[b]);
		if (cost < r_best.cost) {
			r_best = { cost, p_axis, b };
		}
	}
}

int sah_partition(BvhBuildState &r_st, const SahSpan &p_span) {
	SahBest best;
	SahBins bins;
	for (int axis = 0; axis < 3; axis++) {
		if (p_span.cmax.axis(axis) - p_span.cmin.axis(axis) > 0.0f) {
			fill_sah_bins(r_st, p_span, axis, bins);
			sweep_sah_axis(bins, axis, best);
		}
	}
	if (best.axis < 0) {
		return -1;
	}
	const float origin = p_span.cmin.axis(best.axis);
	const float extent = p_span.cmax.axis(best.axis) - origin;
	int mid = p_span.start;
	for (int i = p_span.start; i < p_span.start + p_span.count; i++) {
		const size_t t = static_cast<size_t>(r_st.order[static_cast<size_t>(i)]);
		if (sah_bin_idx(r_st.centroids[t].axis(best.axis), origin, extent) < best.bin) {
			std::swap(r_st.order[static_cast<size_t>(i)], r_st.order[static_cast<size_t>(mid)]);
			mid++;
		}
	}
	return (mid == p_span.start || mid == p_span.start + p_span.count) ? -1 : mid;
}

int longest_axis(const Vec3f &p_ext) {
	if (p_ext.x >= p_ext.y && p_ext.x >= p_ext.z) {
		return 0;
	}
	return p_ext.y >= p_ext.z ? 1 : 2;
}

int midpoint_partition(BvhBuildState &r_st, const SahSpan &p_span) {
	const int axis = longest_axis(p_span.cmax - p_span.cmin);
	const float split = (p_span.cmin.axis(axis) + p_span.cmax.axis(axis)) * 0.5f;
	int mid = p_span.start;
	for (int i = p_span.start; i < p_span.start + p_span.count; i++) {
		const size_t t = static_cast<size_t>(r_st.order[static_cast<size_t>(i)]);
		if (r_st.centroids[t].axis(axis) < split) {
			std::swap(r_st.order[static_cast<size_t>(i)], r_st.order[static_cast<size_t>(mid)]);
			mid++;
		}
	}
	if (mid == p_span.start || mid == p_span.start + p_span.count) {
		const std::vector<Vec3f> &cents = r_st.centroids;
		std::sort(r_st.order.begin() + p_span.start, r_st.order.begin() + p_span.start + p_span.count, [&cents, axis](int32_t p_a, int32_t p_b) {
			return cents[static_cast<size_t>(p_a)].axis(axis) < cents[static_cast<size_t>(p_b)].axis(axis);
		});
		mid = p_span.start + p_span.count / 2;
	}
	return mid;
}

SahSpan compute_node_bounds(const BvhBuildState &p_st, int p_start, int p_count, Vec3f &r_bmin, Vec3f &r_bmax) {
	r_bmin = { k_inf, k_inf, k_inf };
	r_bmax = { -k_inf, -k_inf, -k_inf };
	SahSpan span{ p_start, p_count, { k_inf, k_inf, k_inf }, { -k_inf, -k_inf, -k_inf } };
	for (int i = p_start; i < p_start + p_count; i++) {
		const size_t t = static_cast<size_t>(p_st.order[static_cast<size_t>(i)]);
		r_bmin = Vec3f::vmin(r_bmin, p_st.tri_min[t]);
		r_bmax = Vec3f::vmax(r_bmax, p_st.tri_max[t]);
		span.cmin = Vec3f::vmin(span.cmin, p_st.centroids[t]);
		span.cmax = Vec3f::vmax(span.cmax, p_st.centroids[t]);
	}
	return span;
}

int32_t build_bvh_node(BvhBuildState &r_st, int p_start, int p_count, int p_depth) {
	Vec3f bmin;
	Vec3f bmax;
	const SahSpan span = compute_node_bounds(r_st, p_start, p_count, bmin, bmax);
	const int32_t index = static_cast<int32_t>(r_st.nodes.size());
	const Vec3f pad = { k_bvh_pad, k_bvh_pad, k_bvh_pad };
	r_st.nodes.push_back({ bmin - pad, p_start, bmax + pad, p_count });
	if (p_count <= k_leaf_size || p_depth >= k_max_depth) {
		return index;
	}
	int mid = r_st.use_sah ? sah_partition(r_st, span) : -1;
	if (mid < 0) {
		mid = midpoint_partition(r_st, span);
	}
	(void)build_bvh_node(r_st, p_start, mid - p_start, p_depth + 1);
	const int32_t right_idx = build_bvh_node(r_st, mid, p_start + p_count - mid, p_depth + 1);
	r_st.nodes[static_cast<size_t>(index)].child_or_start = right_idx;
	r_st.nodes[static_cast<size_t>(index)].count = 0;
	return index;
}

inline bool tri_u_inside(float p_u, float p_det, bool p_back) {
	return p_back ? (p_u >= 0.0f && p_u <= p_det) : (p_u <= 0.0f && p_u >= p_det);
}

inline bool tri_bary_inside(float p_u, float p_v, float p_det, bool p_back) {
	if (p_back) {
		return p_u >= 0.0f && p_v >= 0.0f && p_u + p_v <= p_det;
	}
	return p_u <= 0.0f && p_v <= 0.0f && p_u + p_v >= p_det;
}

inline bool should_replace_hit(const BvhTri *p_tris, int p_idx, float p_t, const RayHit &p_hit) {
	if (p_t < p_hit.t) {
		return true;
	}
	return p_hit.tri >= 0 && p_tris[p_hit.tri].see_through != 0 && p_tris[p_idx].see_through == 0;
}

inline bool hit_t_valid(float p_t, bool p_back, const RaySpec &p_ray, float p_best_t) {
	if (!(p_t > p_ray.t_min && p_t <= p_best_t)) {
		return false;
	}
	return !p_back || p_t >= p_ray.back_face_min;
}

inline void intersect_tri(const BvhTri *p_tris, int p_idx, const RaySpec &p_ray, RayHit &r_hit) {
	const BvhTri &tri = p_tris[p_idx];
	const Vec3f p = p_ray.dir.cross(tri.e2);
	const float det = tri.e1.dot(p);
	const bool back = det > 0.0f;
	if (det == 0.0f || (back && (tri.flags & k_flag_two_sided) == 0)) {
		return;
	}
	const Vec3f s = p_ray.origin - tri.a;
	const float u_num = s.dot(p);
	if (!tri_u_inside(u_num, det, back)) {
		return;
	}
	const Vec3f q = s.cross(tri.e1);
	if (!tri_bary_inside(u_num, p_ray.dir.dot(q), det, back)) {
		return;
	}
	const float hit_t = tri.e2.dot(q) / det;
	if (hit_t_valid(hit_t, back, p_ray, r_hit.t) && should_replace_hit(p_tris, p_idx, hit_t, r_hit)) {
		r_hit = { hit_t, p_idx };
	}
}

inline void intersect_leaf(const FlatBvh &p_bvh, const BvhNode &p_node, const RaySpec &p_ray, RayHit &r_hit) {
	const int end = p_node.child_or_start + p_node.count;
	const BvhTri *tris = p_bvh.tris.data();
	for (int i = p_node.child_or_start; i < end; i++) {
		intersect_tri(tris, i, p_ray, r_hit);
	}
}

inline int32_t step_children(const FlatBvh &p_bvh, int32_t p_idx, const RaySpec &p_ray, TraverseState &r_st, float p_tmax) {
	const BvhNode *nodes = p_bvh.nodes.data();
	const int32_t left = p_idx + 1;
	const int32_t right = nodes[p_idx].child_or_start;
	float enter_l = 0.0f;
	float enter_r = 0.0f;
	const bool hit_l = slab_enter(nodes[left], p_ray, r_st, p_tmax, enter_l);
	const bool hit_r = slab_enter(nodes[right], p_ray, r_st, p_tmax, enter_r);
	if (hit_l && hit_r) {
		if (enter_l <= enter_r) {
			r_st.push(right, enter_r);
			return left;
		}
		r_st.push(left, enter_l);
		return right;
	}
	return hit_l ? left : (hit_r ? right : -1);
}

BvhTri make_bvh_tri(const TriInput &p_in) {
	const bool is_alpha = (p_in.flags & k_flag_alpha_tested) != 0;
	const bool is_trans = (p_in.flags & k_flag_transmissive) != 0 && p_in.opacity < k_opaque_byte;
	const bool see_through = is_alpha || is_trans;
	const float op = (see_through && p_in.opacity < k_opaque_byte)
			? (static_cast<float>(p_in.opacity) / 255.0f)
			: (is_alpha ? k_alpha_opacity : 1.0f);
	return { p_in.a, p_in.b - p_in.a, p_in.c - p_in.a, p_in.flags, static_cast<uint8_t>(see_through ? 1 : 0), static_cast<uint8_t>(is_trans ? 1 : 0), 0, op };
}

void populate_build_state(const std::vector<TriInput> &p_tris, BvhBuildState &r_st) {
	const size_t count = p_tris.size();
	r_st.src_tris.reserve(count);
	r_st.tri_min.reserve(count);
	r_st.tri_max.reserve(count);
	r_st.centroids.reserve(count);
	r_st.order.resize(count);
	for (size_t i = 0; i < count; i++) {
		const TriInput &in = p_tris[i];
		r_st.src_tris.push_back(make_bvh_tri(in));
		r_st.tri_min.push_back(Vec3f::vmin(in.a, Vec3f::vmin(in.b, in.c)));
		r_st.tri_max.push_back(Vec3f::vmax(in.a, Vec3f::vmax(in.b, in.c)));
		r_st.centroids.push_back((in.a + in.b + in.c) * (1.0f / 3.0f));
		r_st.order[i] = static_cast<int32_t>(i);
	}
}

void init_traverse_state(const RaySpec &p_ray, TraverseState &r_st) {
	r_st.inv = { 1.0f / non_zero(p_ray.dir.x), 1.0f / non_zero(p_ray.dir.y), 1.0f / non_zero(p_ray.dir.z) };
#if GARDEN_GOCC_SSE2
	r_st.orig_v = _mm_set_ps(0.0f, p_ray.origin.z, p_ray.origin.y, p_ray.origin.x);
	r_st.inv_v = _mm_set_ps(1.0f, r_st.inv.z, r_st.inv.y, r_st.inv.x);
#endif
	r_st.sp = 0;
}

} // namespace

void build_ground_bvh(const std::vector<TriInput> &p_tris, bool p_use_sah, FlatBvh &r_bvh) {
	r_bvh.tris.clear();
	r_bvh.nodes.clear();
	if (p_tris.empty()) {
		return;
	}
	BvhBuildState st;
	st.use_sah = p_use_sah;
	populate_build_state(p_tris, st);
	st.nodes.reserve(std::max<size_t>(1, p_tris.size()));
	(void)build_bvh_node(st, 0, static_cast<int>(p_tris.size()), 0);
	r_bvh.nodes = std::move(st.nodes);
	r_bvh.tris.resize(p_tris.size());
	for (size_t i = 0; i < p_tris.size(); i++) {
		r_bvh.tris[i] = st.src_tris[static_cast<size_t>(st.order[i])];
	}
}

void init_ground_kernel(const FlatBvh &p_bvh, float p_radius, float p_bias, int p_rays, GroundKernel &r_kernel) {
	r_kernel.bvh = &p_bvh;
	r_kernel.radius = p_radius;
	r_kernel.bias = p_bias;
	r_kernel.rays = p_rays;
	r_kernel.cos_tbl.resize(static_cast<size_t>(p_rays));
	r_kernel.sin_tbl.resize(static_cast<size_t>(p_rays));
	for (int i = 0; i < p_rays; i++) {
		const double ang = static_cast<double>(i) * k_golden;
		r_kernel.cos_tbl[static_cast<size_t>(i)] = std::cos(ang);
		r_kernel.sin_tbl[static_cast<size_t>(i)] = std::sin(ang);
	}
}

bool intersect_ground_bvh(const FlatBvh &p_bvh, const RaySpec &p_ray, RayHit &r_hit) {
	r_hit = { p_ray.t_max, -1 };
	if (p_bvh.tris.empty() || p_bvh.nodes.empty()) {
		return false;
	}
	TraverseState st;
	init_traverse_state(p_ray, st);
	float root_enter = 0.0f;
	const BvhNode *nodes = p_bvh.nodes.data();
	if (!slab_enter(nodes[0], p_ray, st, r_hit.t, root_enter)) {
		return false;
	}
	int32_t cur = 0;
	while (cur >= 0) {
		const BvhNode &node = nodes[cur];
		if (node.count > 0) {
			intersect_leaf(p_bvh, node, p_ray, r_hit);
			cur = -1;
		} else {
			cur = step_children(p_bvh, cur, p_ray, st, r_hit.t);
		}
		while (cur < 0 && st.sp > 0) {
			st.sp--;
			if (st.stack_enter[st.sp] <= r_hit.t) {
				cur = st.stack_idx[st.sp];
			}
		}
	}
	return r_hit.tri >= 0;
}

float trace_ground_ray(const GroundKernel &p_k, const Vec3f &p_origin, const Vec3f &p_dir) {
	float transmit = 1.0f;
	float stopped = 0.0f;
	float from = -0.5f * p_k.bias;
	for (int layer = 0; layer <= k_max_alpha_layers; layer++) {
		RayHit hit;
		if (!intersect_ground_bvh(*p_k.bvh, { p_origin, p_dir, from, p_k.radius, p_k.bias }, hit)) {
			return stopped + transmit;
		}
		const float open = std::clamp(hit.t / p_k.radius, 0.0f, 1.0f);
		const float opacity = p_k.bvh->tris[static_cast<size_t>(hit.tri)].resolved_opacity;
		if (opacity >= 1.0f || layer == k_max_alpha_layers) {
			return stopped + transmit * open;
		}
		stopped += transmit * opacity * open;
		transmit *= 1.0f - opacity;
		from = hit.t + k_alpha_skip;
	}
	return stopped + transmit;
}

float sample_ground_point(const GroundKernel &p_k, const SurfacePoint &p_sp) {
	if (!p_sp.pos.is_finite()) {
		return 1.0f;
	}
	const Vec3f n = (p_sp.normal.is_finite() && p_sp.normal.len_sq() >= 1e-12f) ? p_sp.normal.normalized() : Vec3f{ 0.0f, 1.0f, 0.0f };
	const Vec3f t = (std::fabs(n.y) < 0.9f ? Vec3f{ n.z, 0.0f, -n.x } : Vec3f{ 0.0f, -n.z, n.y }).normalized();
	const Vec3f b = n.cross(t);
	const Vec3f origin = p_sp.pos + n * p_k.bias;
	double rot = 0.0;
	double jit = 0.0;
	hash_point(p_sp.pos, rot, jit);
	const double cr = std::cos(rot * k_two_pi);
	const double sr = std::sin(rot * k_two_pi);
	const double inv_rays = 1.0 / static_cast<double>(p_k.rays);
	float open = 0.0f;
	for (int k = 0; k < p_k.rays; k++) {
		const double u = (static_cast<double>(k) + jit) * inv_rays;
		const double r = std::sqrt(u);
		const double ck = p_k.cos_tbl[static_cast<size_t>(k)];
		const double sk = p_k.sin_tbl[static_cast<size_t>(k)];
		const float x = static_cast<float>(r * (ck * cr - sk * sr));
		const float y = static_cast<float>(r * (sk * cr + ck * sr));
		const float z = static_cast<float>(std::sqrt(std::max(0.0, 1.0 - u)));
		open += trace_ground_ray(p_k, origin, (t * x + b * y + n * z).normalized());
	}
	return open / static_cast<float>(p_k.rays);
}

} // namespace gocc_detail
} // namespace GardenBaker
