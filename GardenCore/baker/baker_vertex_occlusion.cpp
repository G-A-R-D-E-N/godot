/**************************************************************************/
/*  baker_vertex_occlusion.cpp                                            */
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

#include "baker_vertex_occlusion.h"
#include "baker_vertex_occlusion_internal.h"

#include "core/object/worker_thread_pool.h"

#include <cstring>

namespace GardenBaker {

namespace {

using namespace occ_detail;

void eval_sah_axis(const BvhBuildState &p_st, const SahAxisReq &p_req, SahBest &r_best) {
	int counts[BVH_SAH_BINS] = {};
	Vec3f lo[BVH_SAH_BINS], hi[BVH_SAH_BINS];
	for (int b = 0; b < BVH_SAH_BINS; b++) {
		lo[b] = { F_INF, F_INF, F_INF };
		hi[b] = { -F_INF, -F_INF, -F_INF };
	}
	const float inv_extent_bins = static_cast<float>(BVH_SAH_BINS) / p_req.extent;
	for (int i = p_req.start; i < p_req.start + p_req.count; i++) {
		const size_t t = static_cast<size_t>(p_st.order[static_cast<size_t>(i)]);
		const int b = sah_bin_idx_scaled(p_st.centroids[t].axis(p_req.axis), p_req.origin, inv_extent_bins);
		counts[b]++;
		lo[b] = Vec3f::vmin(lo[b], p_st.tri_min[t]);
		hi[b] = Vec3f::vmax(hi[b], p_st.tri_max[t]);
	}
	float right_area[BVH_SAH_BINS] = {};
	int right_count[BVH_SAH_BINS] = {};
	Vec3f rlo = { F_INF, F_INF, F_INF }, rhi = { -F_INF, -F_INF, -F_INF };
	for (int b = BVH_SAH_BINS - 1, rn = 0; b > 0; b--) {
		rlo = Vec3f::vmin(rlo, lo[b]);
		rhi = Vec3f::vmax(rhi, hi[b]);
		rn += counts[b];
		right_count[b] = rn;
		right_area[b] = half_area(rlo, rhi);
	}
	Vec3f llo = { F_INF, F_INF, F_INF }, lhi = { -F_INF, -F_INF, -F_INF };
	for (int b = 1, ln = 0; b < BVH_SAH_BINS; b++) {
		llo = Vec3f::vmin(llo, lo[b - 1]);
		lhi = Vec3f::vmax(lhi, hi[b - 1]);
		ln += counts[b - 1];
		if (ln == 0 || right_count[b] == 0) {
			continue;
		}
		const float cost = half_area(llo, lhi) * static_cast<float>(ln) + right_area[b] * static_cast<float>(right_count[b]);
		if (cost < r_best.cost) {
			r_best = { cost, p_req.axis, b };
		}
	}
}

int sah_partition(BvhBuildState &r_st, int p_start, int p_count, const Bounds3 &p_cb) {
	SahBest best;
	for (int axis = 0; axis < 3; axis++) {
		const float origin = p_cb.bmin.axis(axis);
		const float extent = p_cb.bmax.axis(axis) - origin;
		if (extent > 0.0f) {
			eval_sah_axis(r_st, { p_start, p_count, axis, origin, extent }, best);
		}
	}
	if (best.axis < 0) {
		return -1;
	}
	const float origin = p_cb.bmin.axis(best.axis);
	const float extent = p_cb.bmax.axis(best.axis) - origin;
	const float inv_extent_bins = static_cast<float>(BVH_SAH_BINS) / extent;
	int mid = p_start;
	for (int i = p_start; i < p_start + p_count; i++) {
		const size_t t = static_cast<size_t>(r_st.order[static_cast<size_t>(i)]);
		if (sah_bin_idx_scaled(r_st.centroids[t].axis(best.axis), origin, inv_extent_bins) < best.bin) {
			std::swap(r_st.order[static_cast<size_t>(i)], r_st.order[static_cast<size_t>(mid)]);
			mid++;
		}
	}
	return (mid == p_start || mid == p_start + p_count) ? -1 : mid;
}

int midpoint_partition(BvhBuildState &r_st, int p_start, int p_count, const Bounds3 &p_cb) {
	const Vec3f ext = p_cb.bmax - p_cb.bmin;
	const int axis = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
	const float split = (p_cb.bmin.axis(axis) + p_cb.bmax.axis(axis)) * 0.5f;
	int mid = p_start;
	for (int i = p_start; i < p_start + p_count; i++) {
		const size_t t = static_cast<size_t>(r_st.order[static_cast<size_t>(i)]);
		if (r_st.centroids[t].axis(axis) < split) {
			std::swap(r_st.order[static_cast<size_t>(i)], r_st.order[static_cast<size_t>(mid)]);
			mid++;
		}
	}
	if (mid == p_start || mid == p_start + p_count) {
		const std::vector<Vec3f> &cents = r_st.centroids;
		mid = p_start + p_count / 2;
		std::nth_element(r_st.order.begin() + p_start, r_st.order.begin() + mid, r_st.order.begin() + p_start + p_count, [&cents, axis](int32_t p_a, int32_t p_b) {
			return cents[static_cast<size_t>(p_a)].axis(axis) < cents[static_cast<size_t>(p_b)].axis(axis);
		});
	}
	return mid;
}

int32_t build_bvh_node(BvhBuildState &r_st, int p_start, int p_count, int p_depth) {
	Vec3f bmin = { F_INF, F_INF, F_INF }, bmax = { -F_INF, -F_INF, -F_INF };
	Bounds3 cbounds;
	const Vec3f *tmin = r_st.tri_min.data(), *tmax = r_st.tri_max.data(), *cent = r_st.centroids.data();
	const int32_t *ord = r_st.order.data();
	for (int i = p_start; i < p_start + p_count; i++) {
		const size_t t = static_cast<size_t>(ord[i]);
		bmin = Vec3f::vmin(bmin, tmin[t]);
		bmax = Vec3f::vmax(bmax, tmax[t]);
		cbounds.bmin = Vec3f::vmin(cbounds.bmin, cent[t]);
		cbounds.bmax = Vec3f::vmax(cbounds.bmax, cent[t]);
	}
	cbounds.valid = true;
	const int32_t index = static_cast<int32_t>(r_st.nodes.size());
	const Vec3f pad = { BVH_PAD, BVH_PAD, BVH_PAD };
	r_st.nodes.push_back({ bmin - pad, p_start, bmax + pad, p_count });
	if (p_count <= BVH_LEAF_SIZE || p_depth >= BVH_MAX_DEPTH) {
		return index;
	}
	int mid = r_st.use_sah ? sah_partition(r_st, p_start, p_count, cbounds) : -1;
	if (mid < 0) {
		mid = midpoint_partition(r_st, p_start, p_count, cbounds);
	}
	(void)build_bvh_node(r_st, p_start, mid - p_start, p_depth + 1);
	const int32_t right_idx = build_bvh_node(r_st, mid, p_start + p_count - mid, p_depth + 1);
	r_st.nodes[static_cast<size_t>(index)].child_or_start = right_idx;
	r_st.nodes[static_cast<size_t>(index)].count = 0;
	return index;
}

void build_flat_bvh(BvhBuildState &r_st, bool p_use_sah, FlatBvh &r_bvh) {
	r_bvh.tris.clear();
	r_bvh.nodes.clear();
	const int count = static_cast<int>(r_st.src_tris.size());
	if (count == 0) {
		return;
	}
	r_st.use_sah = p_use_sah;
	r_st.order.resize(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		r_st.order[static_cast<size_t>(i)] = i;
	}
	r_st.nodes.clear();
	r_st.nodes.reserve(static_cast<size_t>(std::max(1, count)));
	build_bvh_node(r_st, 0, count, 0);
	r_bvh.nodes = std::move(r_st.nodes);
	r_bvh.tris.resize(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		r_bvh.tris[static_cast<size_t>(i)] = r_st.src_tris[static_cast<size_t>(r_st.order[static_cast<size_t>(i)])];
	}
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

inline void intersect_tri(const BvhTri *p_tris, int p_idx, const RaySpec &p_ray, RayHit &r_hit) {
	const BvhTri &tri = p_tris[p_idx];
	const Vec3f p = p_ray.dir.cross(tri.e2);
	const float det = tri.e1.dot(p);
	const bool back = det > 0.0f;
	if (det == 0.0f || (back && (tri.flags & OCC_FLAG_TWO_SIDED) == 0)) {
		return;
	}
	const Vec3f s = p_ray.origin - tri.a;
	const float u_num = s.dot(p);
	if (!tri_u_inside(u_num, det, back)) {
		return;
	}
	const Vec3f q = s.cross(tri.e1);
	const float v_num = p_ray.dir.dot(q);
	if (!tri_bary_inside(u_num, v_num, det, back)) {
		return;
	}
	const float t_num = tri.e2.dot(q);
	if (back) {
		if (t_num < p_ray.t_min * det || t_num > r_hit.t * det || t_num < p_ray.back_face_min * det) {
			return;
		}
	} else {
		if (t_num > p_ray.t_min * det || t_num < r_hit.t * det) {
			return;
		}
	}
	const float hit_t = t_num / det;
	if (!(hit_t > p_ray.t_min && hit_t <= r_hit.t) || (back && hit_t < p_ray.back_face_min)) {
		return;
	}
	const bool tie_opaque = r_hit.tri >= 0 && p_tris[r_hit.tri].see_through != 0 && tri.see_through == 0;
	if (hit_t < r_hit.t || tie_opaque) {
		r_hit = { hit_t, p_idx };
	}
}

inline void intersect_leaf(const BvhTri *p_tris, const BvhNode &p_node, const RaySpec &p_ray, RayHit &r_hit) {
	const int end = p_node.child_or_start + p_node.count;
	for (int i = p_node.child_or_start; i < end; i++) {
		intersect_tri(p_tris, i, p_ray, r_hit);
	}
}

inline int32_t step_bvh_children(const BvhNode *p_nodes, int32_t p_idx, const RaySpec &p_ray, BvhTraverseState &r_st, float p_best_t) {
	const int32_t left = p_idx + 1, right = p_nodes[p_idx].child_or_start;
	float enter_l = 0.0f, enter_r = 0.0f;
	const bool hit_l = slab_enter(p_nodes[left], p_ray, r_st, p_best_t, enter_l);
	const bool hit_r = slab_enter(p_nodes[right], p_ray, r_st, p_best_t, enter_r);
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

inline void init_bvh_traverse_state(const Vec3f &p_origin, const Vec3f &p_dir, BvhTraverseState &r_st) {
	r_st.inv = { 1.0f / non_zero(p_dir.x), 1.0f / non_zero(p_dir.y), 1.0f / non_zero(p_dir.z) };
#if GARDEN_OCC_SSE2
	r_st.orig_v = _mm_set_ps(0.0f, p_origin.z, p_origin.y, p_origin.x);
	r_st.inv_v = _mm_set_ps(1.0f, r_st.inv.z, r_st.inv.y, r_st.inv.x);
#endif
}

bool intersect_bvh_with_state(const FlatBvh &p_bvh, const RaySpec &p_ray, BvhTraverseState &r_st, RayHit &r_hit) {
	r_hit = { p_ray.t_max, -1 };
	if (p_bvh.tris.empty() || p_bvh.nodes.empty()) {
		return false;
	}
	r_st.sp = 0;
	float root_enter = 0.0f;
	const BvhNode *nodes = p_bvh.nodes.data();
	const BvhTri *tris = p_bvh.tris.data();
	if (!slab_enter(nodes[0], p_ray, r_st, r_hit.t, root_enter)) {
		return false;
	}
	int32_t cur = 0;
	while (true) {
		const BvhNode &node = nodes[cur];
		if (node.count > 0) {
			intersect_leaf(tris, node, p_ray, r_hit);
			cur = -1;
		} else {
			cur = step_bvh_children(nodes, cur, p_ray, r_st, r_hit.t);
		}
		while (cur < 0 && r_st.sp > 0) {
			r_st.sp--;
			if (r_st.stack_enter[r_st.sp] <= r_hit.t) {
				cur = r_st.stack_idx[r_st.sp];
			}
		}
		if (cur < 0) {
			break;
		}
	}
	return r_hit.tri >= 0;
}

void init_kernel(const FlatBvh &p_bvh, const OcclusionParams &p_params, ObscuranceKernel &r_k) {
	r_k.bvh = &p_bvh;
	r_k.params = p_params;
	r_k.inv_radius = 1.0f / p_params.radius;
	r_k.inv_sample_area = 1.0f / (OCC_SAMPLE_AREA * p_params.radius * p_params.radius);
	r_k.inv_rays_d = 1.0 / static_cast<double>(p_params.rays);
	r_k.inv_rays_f = 1.0f / static_cast<float>(p_params.rays);
	r_k.cos_tbl.resize(static_cast<size_t>(p_params.rays));
	r_k.sin_tbl.resize(static_cast<size_t>(p_params.rays));
	for (int i = 0; i < p_params.rays; i++) {
		const double ang = static_cast<double>(i) * OCC_GOLDEN;
		r_k.cos_tbl[static_cast<size_t>(i)] = std::cos(ang);
		r_k.sin_tbl[static_cast<size_t>(i)] = std::sin(ang);
	}
}

float trace_ray(const ObscuranceKernel &p_k, const Vec3f &p_origin, const Vec3f &p_dir) {
	float transmit = 1.0f, stopped = 0.0f, from = -0.5f * p_k.params.bias;
	const float radius = p_k.params.radius;
	const float inv_radius = p_k.inv_radius;
	const BvhTri *tris = p_k.bvh->tris.data();
	BvhTraverseState st;
	init_bvh_traverse_state(p_origin, p_dir, st);
	for (int layer = 0; layer <= OCC_MAX_ALPHA_LAYERS; layer++) {
		RayHit hit;
		if (!intersect_bvh_with_state(*p_k.bvh, { p_origin, p_dir, from, radius, p_k.params.bias }, st, hit)) {
			return stopped + transmit;
		}
		const float open = std::clamp(hit.t * inv_radius, 0.0f, 1.0f);
		const float opacity = tris[static_cast<size_t>(hit.tri)].resolved_opacity;
		if (opacity >= 1.0f || layer == OCC_MAX_ALPHA_LAYERS) {
			return stopped + transmit * open;
		}
		stopped += transmit * opacity * open;
		transmit *= 1.0f - opacity;
		from = hit.t + OCC_ALPHA_SKIP;
	}
	return stopped + transmit;
}

float sample_point(const ObscuranceKernel &p_k, const Vec3f &p_pos, const Vec3f &p_norm) {
	if (!p_pos.is_finite()) {
		return 1.0f;
	}
	const Vec3f n = (p_norm.is_finite() && p_norm.len_sq() >= 1e-12f) ? p_norm.normalized() : Vec3f{ 0.0f, 1.0f, 0.0f };
	const Vec3f t = (std::fabs(n.y) < 0.9f ? Vec3f{ n.z, 0.0f, -n.x } : Vec3f{ 0.0f, -n.z, n.y }).normalized();
	const Vec3f b = n.cross(t), origin = p_pos + n * p_k.params.bias;
	double rot = 0.0, jit = 0.0;
	hash_point(p_pos, rot, jit);
	const double cr = std::cos(rot * OCC_TWO_PI), sr = std::sin(rot * OCC_TWO_PI);
	const int rays = p_k.params.rays;
	const double inv_rays = p_k.inv_rays_d;
	const double *cos_ptr = p_k.cos_tbl.data();
	const double *sin_ptr = p_k.sin_tbl.data();
	float open = 0.0f;
	for (int k = 0; k < rays; k++) {
		const double u = (static_cast<double>(k) + jit) * inv_rays, r = std::sqrt(u);
		const double ck = cos_ptr[k], sk = sin_ptr[k];
		const float x = static_cast<float>(r * (ck * cr - sk * sr)), y = static_cast<float>(r * (sk * cr + ck * sr));
		const float z = static_cast<float>(std::sqrt(std::max(0.0, 1.0 - u)));
		open += trace_ray(p_k, origin, t * x + b * y + n * z);
	}
	return open * p_k.inv_rays_f;
}

void sample_single_triangle(const ObscuranceKernel &p_k, const MeshData &p_mesh, int p_t, float *r_sum6) {
	const int vcount = static_cast<int>(p_mesh.positions.size());
	const int32_t i0 = p_mesh.indices[static_cast<size_t>(p_t) * 3 + 0];
	const int32_t i1 = p_mesh.indices[static_cast<size_t>(p_t) * 3 + 1];
	const int32_t i2 = p_mesh.indices[static_cast<size_t>(p_t) * 3 + 2];
	if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= vcount || i1 >= vcount || i2 >= vcount) {
		return;
	}
	const Vec3f p0 = p_mesh.positions[static_cast<size_t>(i0)], p1 = p_mesh.positions[static_cast<size_t>(i1)], p2 = p_mesh.positions[static_cast<size_t>(i2)];
	const float area = 0.5f * (p1 - p0).cross(p2 - p0).len();
	if (!(area > 0.0f) || !std::isfinite(area)) {
		return;
	}
	const float raw_samples = std::ceil(area * p_k.inv_sample_area);
	const int n = static_cast<int>(std::clamp(raw_samples, 1.0f, static_cast<float>(OCC_MAX_TRIANGLE_SAMPLES)));
	const Vec3f n0 = p_mesh.normals[static_cast<size_t>(i0)], n1 = p_mesh.normals[static_cast<size_t>(i1)], n2 = p_mesh.normals[static_cast<size_t>(i2)];
	if (n == 1) {
		constexpr float THIRD = 1.0f / 3.0f;
		const float open = sample_point(p_k, (p0 + p1 + p2) * THIRD, (n0 + n1 + n2) * THIRD);
		const float w3 = area * THIRD;
		r_sum6[0] = r_sum6[1] = r_sum6[2] = w3 * open;
		r_sum6[3] = r_sum6[4] = r_sum6[5] = w3;
		return;
	}
	const float inv_n = 1.0f / static_cast<float>(n);
	const float w = area * inv_n;
	for (int k = 0; k < n; k++) {
		const float root = std::sqrt((static_cast<float>(k) + 0.5f) * inv_n);
		const float raw_v = 0.5f + static_cast<float>(k) * 0.618034f;
		const float v = raw_v - std::floor(raw_v);
		const float b1 = root * (1.0f - v), b2 = root * v, b0 = 1.0f - b1 - b2;
		const float open = sample_point(p_k, p0 * b0 + p1 * b1 + p2 * b2, n0 * b0 + n1 * b1 + n2 * b2);
		r_sum6[0] += w * b0 * open;
		r_sum6[1] += w * b1 * open;
		r_sum6[2] += w * b2 * open;
		r_sum6[3] += w * b0;
		r_sum6[4] += w * b1;
		r_sum6[5] += w * b2;
	}
}

void eval_tri_chunk_cb(void *p_ud, uint32_t p_chunk) {
	const TriChunkCtx *ctx = static_cast<const TriChunkCtx *>(p_ud);
	const int begin = static_cast<int>(p_chunk) * OCC_TRI_CHUNK_SIZE;
	const int end = std::min(begin + OCC_TRI_CHUNK_SIZE, ctx->tri_count);
	for (int t = begin; t < end; t++) {
		sample_single_triangle(*ctx->kernel, *ctx->mesh, t, ctx->sums + static_cast<size_t>(t) * 6);
	}
}

bool can_use_worker_pool(int p_items) {
	WorkerThreadPool *wtp = p_items > 1 ? WorkerThreadPool::get_singleton() : nullptr;
	if (wtp == nullptr || wtp->get_thread_count() <= 1) {
		return false;
	}
	return wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID && wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

void bake_mesh_openness(const ObscuranceKernel &p_k, const MeshData &p_mesh, bool p_allow_parallel, std::vector<double> &r_out) {
	const int vcount = static_cast<int>(p_mesh.positions.size());
	r_out.assign(static_cast<size_t>(vcount), 1.0);
	if (vcount == 0 || p_k.bvh->tris.empty()) {
		return;
	}
	const int tri_count = static_cast<int>(p_mesh.indices.size()) / 3;
	const int chunks = (tri_count + OCC_TRI_CHUNK_SIZE - 1) / OCC_TRI_CHUNK_SIZE;
	std::vector<double> value(static_cast<size_t>(vcount), 0.0), weight(static_cast<size_t>(vcount), 0.0);
	if (p_allow_parallel && p_k.params.parallel && tri_count >= OCC_PARALLEL_TRI_THRESHOLD && can_use_worker_pool(chunks)) {
		std::vector<float> sums(static_cast<size_t>(tri_count) * 6, 0.0f);
		TriChunkCtx ctx{ &p_k, &p_mesh, sums.data(), tri_count };
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&eval_tri_chunk_cb, &ctx, chunks, -1, true, "GardenVertexOcc");
		wtp->wait_for_group_task_completion(gid);
		for (int t = 0; t < tri_count; t++) {
			const int32_t i0 = p_mesh.indices[static_cast<size_t>(t) * 3 + 0];
			const int32_t i1 = p_mesh.indices[static_cast<size_t>(t) * 3 + 1];
			const int32_t i2 = p_mesh.indices[static_cast<size_t>(t) * 3 + 2];
			if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= vcount || i1 >= vcount || i2 >= vcount) {
				continue;
			}
			const float *s = sums.data() + static_cast<size_t>(t) * 6;
			value[static_cast<size_t>(i0)] += s[0];
			value[static_cast<size_t>(i1)] += s[1];
			value[static_cast<size_t>(i2)] += s[2];
			weight[static_cast<size_t>(i0)] += s[3];
			weight[static_cast<size_t>(i1)] += s[4];
			weight[static_cast<size_t>(i2)] += s[5];
		}
	} else {
		for (int t = 0; t < tri_count; t++) {
			float s[6] = {};
			sample_single_triangle(p_k, p_mesh, t, s);
			const int32_t i0 = p_mesh.indices[static_cast<size_t>(t) * 3 + 0];
			const int32_t i1 = p_mesh.indices[static_cast<size_t>(t) * 3 + 1];
			const int32_t i2 = p_mesh.indices[static_cast<size_t>(t) * 3 + 2];
			if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= vcount || i1 >= vcount || i2 >= vcount) {
				continue;
			}
			value[static_cast<size_t>(i0)] += s[0];
			value[static_cast<size_t>(i1)] += s[1];
			value[static_cast<size_t>(i2)] += s[2];
			weight[static_cast<size_t>(i0)] += s[3];
			weight[static_cast<size_t>(i1)] += s[4];
			weight[static_cast<size_t>(i2)] += s[5];
		}
	}
	for (int i = 0; i < vcount; i++) {
		const size_t idx = static_cast<size_t>(i);
		const double open = weight[idx] > 0.0 ? (value[idx] / weight[idx]) : static_cast<double>(sample_point(p_k, p_mesh.positions[idx], p_mesh.normals[idx]));
		r_out[idx] = std::clamp(open, 0.0, 1.0);
	}
}

void add_occluder_tri(BvhBuildState &r_st, const Vec3f p_v[3], uint8_t p_flags, uint8_t p_opacity) {
	if (!p_v[0].is_finite() || !p_v[1].is_finite() || !p_v[2].is_finite()) {
		return;
	}
	const bool is_alpha = (p_flags & OCC_FLAG_ALPHA_TESTED) != 0;
	const bool is_trans = (p_flags & OCC_FLAG_TRANSMISSIVE) != 0 && p_opacity < OCC_OPAQUE_BYTE;
	const bool see_through = is_alpha || is_trans;
	const float res_op = (see_through && p_opacity < OCC_OPAQUE_BYTE) ? (static_cast<float>(p_opacity) / 255.0f) : (is_alpha ? OCC_ALPHA_OPACITY : 1.0f);
	r_st.src_tris.push_back({ p_v[0], p_v[1] - p_v[0], p_v[2] - p_v[0], p_flags, static_cast<uint8_t>(see_through ? 1 : 0), 0, 0, res_op });
	r_st.tri_min.push_back(Vec3f::vmin(p_v[0], Vec3f::vmin(p_v[1], p_v[2])));
	r_st.tri_max.push_back(Vec3f::vmax(p_v[0], Vec3f::vmax(p_v[1], p_v[2])));
	r_st.centroids.push_back((p_v[0] + p_v[1] + p_v[2]) * (1.0f / 3.0f));
}

void append_mesh_occluders(const MeshData &p_mesh, BvhBuildState &r_st) {
	if (!p_mesh.is_occluder) {
		return;
	}
	const int vcount = static_cast<int>(p_mesh.positions.size()), tri_count = static_cast<int>(p_mesh.indices.size()) / 3;
	const bool has_tf = static_cast<int>(p_mesh.tri_flags.size()) >= tri_count, has_to = static_cast<int>(p_mesh.tri_opacity.size()) >= tri_count;
	const size_t cap = r_st.src_tris.size() + static_cast<size_t>(tri_count);
	r_st.src_tris.reserve(cap);
	r_st.tri_min.reserve(cap);
	r_st.tri_max.reserve(cap);
	r_st.centroids.reserve(cap);
	for (int t = 0; t < tri_count; t++) {
		const int32_t i0 = p_mesh.indices[static_cast<size_t>(t) * 3 + 0], i1 = p_mesh.indices[static_cast<size_t>(t) * 3 + 1], i2 = p_mesh.indices[static_cast<size_t>(t) * 3 + 2];
		if (i0 < 0 || i1 < 0 || i2 < 0 || i0 >= vcount || i1 >= vcount || i2 >= vcount) {
			continue;
		}
		const Vec3f verts[3] = { p_mesh.positions[static_cast<size_t>(i0)], p_mesh.positions[static_cast<size_t>(i1)], p_mesh.positions[static_cast<size_t>(i2)] };
		add_occluder_tri(r_st, verts, has_tf ? p_mesh.tri_flags[static_cast<size_t>(t)] : p_mesh.scalar_flags, has_to ? p_mesh.tri_opacity[static_cast<size_t>(t)] : p_mesh.scalar_opacity);
	}
}

void append_explicit_occluders(const Dictionary &p_opts, BvhBuildState &r_st) {
	const PackedVector3Array corners = p_opts.get("occluder_corners", PackedVector3Array());
	const PackedByteArray flags = p_opts.get("occluder_flags", PackedByteArray()), opacity = p_opts.get("occluder_opacity", PackedByteArray());
	const int tri_count = static_cast<int>(corners.size()) / 3, fsize = static_cast<int>(flags.size()), osize = static_cast<int>(opacity.size());
	const size_t cap = r_st.src_tris.size() + static_cast<size_t>(tri_count);
	r_st.src_tris.reserve(cap);
	r_st.tri_min.reserve(cap);
	r_st.tri_max.reserve(cap);
	r_st.centroids.reserve(cap);
	for (int t = 0; t < tri_count; t++) {
		const Vec3f verts[3] = { Vec3f::from(corners.ptr()[t * 3]), Vec3f::from(corners.ptr()[t * 3 + 1]), Vec3f::from(corners.ptr()[t * 3 + 2]) };
		add_occluder_tri(r_st, verts, (t < fsize) ? flags.ptr()[t] : static_cast<uint8_t>(0), (t < osize) ? opacity.ptr()[t] : OCC_OPAQUE_BYTE);
	}
}

OcclusionParams parse_occlusion_params(const Dictionary &p_opts) {
	OcclusionParams p;
	p.radius = float(p_opts.get("radius", 0.0f));
	if (p_opts.has("bias")) {
		const float b = float(p_opts.get("bias", -1.0f));
		if (b >= 0.0f && std::isfinite(b)) {
			p.bias = b;
			p.has_explicit_bias = true;
		}
	}
	p.rays = std::clamp(int(p_opts.get("rays", OCC_DEFAULT_RAYS)), 1, OCC_MAX_RAYS);
	p.surface_area_splits = bool(p_opts.get("surface_area_splits", false));
	p.parallel = bool(p_opts.get("parallel", true));
	p.output_rgba8 = bool(p_opts.get("output_rgba8", false));
	if (p_opts.has("bbox_min") && p_opts.has("bbox_max")) {
		p.bbox_min = Vec3f::from(Vector3(p_opts.get("bbox_min", Vector3())));
		p.bbox_max = Vec3f::from(Vector3(p_opts.get("bbox_max", Vector3())));
		p.has_bbox = p.bbox_min.is_finite() && p.bbox_max.is_finite();
	}
	return p;
}

void resolve_radius_and_bias(OcclusionParams &r_p, const Bounds3 &p_bounds) {
	if (!(r_p.radius > 0.0f) || !std::isfinite(r_p.radius)) {
		r_p.radius = r_p.has_bbox ? compute_mesh_radius(r_p.bbox_min, r_p.bbox_max) : (p_bounds.valid ? compute_mesh_radius(p_bounds.bmin, p_bounds.bmax) : OCC_MIN_MESH_RADIUS);
	}
	if (!r_p.has_explicit_bias) {
		r_p.bias = r_p.radius * OCC_BIAS_FRACTION;
	}
}

void copy_mesh_arrays(const PackedVector3Array &p_pos, const PackedVector3Array &p_norm, const PackedInt32Array &p_idx, MeshData &r_mesh, Bounds3 &r_bounds) {
	const int vcount = static_cast<int>(p_pos.size()), ncount = static_cast<int>(p_norm.size()), icount = static_cast<int>(p_idx.size());
	r_mesh.positions.resize(static_cast<size_t>(vcount));
	r_mesh.normals.resize(static_cast<size_t>(vcount));
	for (int i = 0; i < vcount; i++) {
		const Vec3f pos = Vec3f::from(p_pos.ptr()[i]);
		r_mesh.positions[static_cast<size_t>(i)] = pos;
		r_mesh.normals[static_cast<size_t>(i)] = (i < ncount) ? Vec3f::from(p_norm.ptr()[i]) : Vec3f{ 0.0f, 1.0f, 0.0f };
		r_bounds.expand(pos);
	}
	r_mesh.indices.resize(static_cast<size_t>(icount));
	if (icount > 0) {
		std::memcpy(r_mesh.indices.data(), p_idx.ptr(), static_cast<size_t>(icount) * sizeof(int32_t));
	}
}

void copy_mesh_tri_attrs(const Dictionary &p_d, MeshData &r_mesh) {
	r_mesh.is_occluder = bool(p_d.get("is_occluder", true));
	uint8_t flags = static_cast<uint8_t>(int(p_d.get("flags", 0)) & 0xFF);
	if (bool(p_d.get("alpha_tested", false))) {
		flags |= OCC_FLAG_ALPHA_TESTED;
	}
	if (bool(p_d.get("two_sided", false))) {
		flags |= OCC_FLAG_TWO_SIDED;
	}
	r_mesh.scalar_flags = flags;
	r_mesh.scalar_opacity = static_cast<uint8_t>(std::clamp(int(p_d.get("opacity", OCC_OPAQUE_BYTE)), 0, 255));
	if (p_d.has("triangle_flags")) {
		const PackedByteArray tf = p_d.get("triangle_flags", PackedByteArray());
		r_mesh.tri_flags.assign(tf.ptr(), tf.ptr() + tf.size());
	}
	if (p_d.has("triangle_opacity")) {
		const PackedByteArray to = p_d.get("triangle_opacity", PackedByteArray());
		r_mesh.tri_opacity.assign(to.ptr(), to.ptr() + to.size());
	}
}

void load_shape_dict(const Dictionary &p_d, MeshData &r_mesh, Bounds3 &r_bounds) {
	copy_mesh_arrays(p_d.get("positions", PackedVector3Array()), p_d.get("normals", PackedVector3Array()), p_d.get("indices", PackedInt32Array()), r_mesh, r_bounds);
	copy_mesh_tri_attrs(p_d, r_mesh);
}

PackedFloat32Array pack_openness_f32(const std::vector<double> &p_open) {
	PackedFloat32Array out;
	if (p_open.empty() || out.resize(static_cast<int64_t>(p_open.size())) != OK) {
		return out;
	}
	float *dst = out.ptrw();
	for (size_t i = 0; i < p_open.size(); i++) {
		dst[i] = static_cast<float>(p_open[i]);
	}
	return out;
}

PackedByteArray pack_openness_rgba8(const std::vector<double> &p_open) {
	PackedByteArray out;
	if (p_open.empty() || out.resize(static_cast<int64_t>(p_open.size() * 4)) != OK) {
		return out;
	}
	uint8_t *dst = out.ptrw();
	for (size_t i = 0; i < p_open.size(); i++) {
		dst[i * 4 + 0] = static_cast<uint8_t>(std::clamp<int64_t>(round_to_even_i64(p_open[i] * 255.0), 0, 255));
		dst[i * 4 + 1] = OCC_NEUTRAL_TINT;
		dst[i * 4 + 2] = OCC_NEUTRAL_TINT;
		dst[i * 4 + 3] = OCC_NEUTRAL_TINT;
	}
	return out;
}

void parse_batch_spec(const Dictionary &p_spec, BatchSpecJob &r_job) {
	r_job.params = parse_occlusion_params(p_spec);
	r_job.has_explicit_occluders = p_spec.has("occluder_corners");
	if (r_job.has_explicit_occluders) {
		append_explicit_occluders(p_spec, r_job.builder);
	}
	if (p_spec.has("shapes")) {
		r_job.multi_shape = true;
		const Array shapes_arr = p_spec.get("shapes", Array());
		r_job.shapes.resize(static_cast<size_t>(shapes_arr.size()));
		for (int s = 0; s < shapes_arr.size(); s++) {
			load_shape_dict(Dictionary(shapes_arr[s]), r_job.shapes[static_cast<size_t>(s)], r_job.bounds);
		}
	} else {
		r_job.multi_shape = false;
		r_job.shapes.resize(1);
		load_shape_dict(p_spec, r_job.shapes[0], r_job.bounds);
	}
	resolve_radius_and_bias(r_job.params, r_job.bounds);
}

void execute_batch_job(BatchSpecJob &r_job, bool p_allow_inner_parallel) {
	if (!r_job.has_explicit_occluders) {
		for (const MeshData &md : r_job.shapes) {
			append_mesh_occluders(md, r_job.builder);
		}
	}
	FlatBvh bvh;
	build_flat_bvh(r_job.builder, r_job.params.surface_area_splits, bvh);
	ObscuranceKernel kernel;
	init_kernel(bvh, r_job.params, kernel);
	r_job.results.resize(r_job.shapes.size());
	for (size_t s = 0; s < r_job.shapes.size(); s++) {
		bake_mesh_openness(kernel, r_job.shapes[s], p_allow_inner_parallel, r_job.results[s]);
	}
}

void batch_job_cb(void *p_ud, uint32_t p_idx) {
	execute_batch_job(static_cast<BatchSpecJob *>(p_ud)[p_idx], false);
}

Variant pack_single_result(const std::vector<double> &p_open, bool p_rgba8) {
	return p_rgba8 ? Variant(pack_openness_rgba8(p_open)) : Variant(pack_openness_f32(p_open));
}

} // namespace

PackedFloat32Array bake_vertex_occlusion(
		const PackedVector3Array &p_positions,
		const PackedVector3Array &p_normals,
		const PackedInt32Array &p_indices,
		const Dictionary &p_options) {
	if (p_positions.is_empty()) {
		return PackedFloat32Array();
	}
	BatchSpecJob job;
	job.params = parse_occlusion_params(p_options);
	job.has_explicit_occluders = p_options.has("occluder_corners");
	if (job.has_explicit_occluders) {
		append_explicit_occluders(p_options, job.builder);
	}
	job.shapes.resize(1);
	copy_mesh_arrays(p_positions, p_normals, p_indices, job.shapes[0], job.bounds);
	copy_mesh_tri_attrs(p_options, job.shapes[0]);
	resolve_radius_and_bias(job.params, job.bounds);
	execute_batch_job(job, true);
	return pack_openness_f32(job.results[0]);
}

Array bake_vertex_occlusion_batch(const Array &p_specs) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}
	std::vector<BatchSpecJob> jobs(static_cast<size_t>(count));
	bool allow_outer = true;
	for (int i = 0; i < count; i++) {
		parse_batch_spec(Dictionary(p_specs[i]), jobs[static_cast<size_t>(i)]);
		allow_outer = allow_outer && jobs[static_cast<size_t>(i)].params.parallel;
	}
	if (count == 1) {
		execute_batch_job(jobs[0], true);
	} else if (allow_outer && can_use_worker_pool(count)) {
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&batch_job_cb, jobs.data(), count, -1, true, "GardenVertexOccBatch");
		wtp->wait_for_group_task_completion(gid);
	} else {
		for (int i = 0; i < count; i++) {
			execute_batch_job(jobs[static_cast<size_t>(i)], true);
		}
	}
	out.resize(count);
	for (int i = 0; i < count; i++) {
		const BatchSpecJob &job = jobs[static_cast<size_t>(i)];
		if (!job.multi_shape) {
			out[i] = pack_single_result(job.results[0], job.params.output_rgba8);
			continue;
		}
		Array shape_out;
		shape_out.resize(static_cast<int>(job.results.size()));
		for (size_t s = 0; s < job.results.size(); s++) {
			shape_out[static_cast<int>(s)] = pack_single_result(job.results[s], job.params.output_rgba8);
		}
		out[i] = shape_out;
	}
	return out;
}

} // namespace GardenBaker
