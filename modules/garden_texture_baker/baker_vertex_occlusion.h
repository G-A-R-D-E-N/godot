/**************************************************************************/
/*  baker_vertex_occlusion.h                                              */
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

#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <xmmintrin.h>
#define GARDEN_OCC_SSE2 1
#else
#define GARDEN_OCC_SSE2 0
#endif

namespace GardenBaker {

constexpr uint8_t OCC_FLAG_ALPHA_TESTED = 1;
constexpr uint8_t OCC_FLAG_TWO_SIDED = 2;
constexpr uint8_t OCC_FLAG_TRANSMISSIVE = 4;
constexpr uint8_t OCC_OPAQUE_BYTE = 255;
constexpr uint8_t OCC_NEUTRAL_TINT = 128;

namespace occ_detail {

constexpr float F_INF = std::numeric_limits<float>::infinity();
constexpr int BVH_LEAF_SIZE = 4;
constexpr int BVH_MAX_DEPTH = 48;
constexpr int BVH_SAH_BINS = 16;
constexpr int BVH_STACK_CAP = 64;
constexpr float BVH_PAD = 2e-3f;

constexpr int OCC_DEFAULT_RAYS = 24;
constexpr int OCC_MAX_RAYS = 4096;
constexpr int OCC_MAX_TRIANGLE_SAMPLES = 16;
constexpr int OCC_MAX_ALPHA_LAYERS = 6;
constexpr int OCC_PARALLEL_TRI_THRESHOLD = 256;
constexpr int OCC_TRI_CHUNK_SIZE = 64;
constexpr float OCC_BIAS_FRACTION = 0.002f;
constexpr float OCC_RADIUS_PER_DIAGONAL = 0.25f;
constexpr float OCC_MIN_MESH_RADIUS = 0.05f;
constexpr float OCC_MAX_MESH_RADIUS = 2.0f;
constexpr float OCC_SAMPLE_AREA = 0.25f;
constexpr float OCC_ALPHA_OPACITY = 0.5f;
constexpr float OCC_ALPHA_SKIP = 1e-3f;
constexpr double OCC_GOLDEN = 2.399963229728653;
constexpr double OCC_TWO_PI = 6.28318530717958647692;

struct Vec3f {
	float x = 0.0f, y = 0.0f, z = 0.0f;
	inline Vec3f operator+(const Vec3f &p_o) const { return { x + p_o.x, y + p_o.y, z + p_o.z }; }
	inline Vec3f operator-(const Vec3f &p_o) const { return { x - p_o.x, y - p_o.y, z - p_o.z }; }
	inline Vec3f operator*(float p_s) const { return { x * p_s, y * p_s, z * p_s }; }
	inline float dot(const Vec3f &p_o) const { return x * p_o.x + y * p_o.y + z * p_o.z; }
	inline Vec3f cross(const Vec3f &p_o) const { return { y * p_o.z - z * p_o.y, z * p_o.x - x * p_o.z, x * p_o.y - y * p_o.x }; }
	inline float len_sq() const { return x * x + y * y + z * z; }
	inline float len() const { return std::sqrt(len_sq()); }
	inline float axis(int p_a) const { return p_a == 0 ? x : (p_a == 1 ? y : z); }
	inline bool is_finite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
	inline Vec3f normalized() const {
		const float l = len();
		return l > 0.0f ? (*this * (1.0f / l)) : Vec3f{ 0.0f, 1.0f, 0.0f };
	}
	static inline Vec3f from(const Vector3 &p_v) { return { static_cast<float>(p_v.x), static_cast<float>(p_v.y), static_cast<float>(p_v.z) }; }
	static inline Vec3f vmin(const Vec3f &p_a, const Vec3f &p_b) { return { p_a.x < p_b.x ? p_a.x : p_b.x, p_a.y < p_b.y ? p_a.y : p_b.y, p_a.z < p_b.z ? p_a.z : p_b.z }; }
	static inline Vec3f vmax(const Vec3f &p_a, const Vec3f &p_b) { return { p_a.x > p_b.x ? p_a.x : p_b.x, p_a.y > p_b.y ? p_a.y : p_b.y, p_a.z > p_b.z ? p_a.z : p_b.z }; }
};

struct Bounds3 {
	Vec3f bmin = { F_INF, F_INF, F_INF };
	Vec3f bmax = { -F_INF, -F_INF, -F_INF };
	bool valid = false;
	inline void expand(const Vec3f &p_v) {
		if (p_v.is_finite()) {
			bmin = valid ? Vec3f::vmin(bmin, p_v) : p_v;
			bmax = valid ? Vec3f::vmax(bmax, p_v) : p_v;
			valid = true;
		}
	}
};

struct BvhTri {
	Vec3f a;
	Vec3f e1;
	Vec3f e2;
	uint8_t flags = 0;
	uint8_t see_through = 0;
	uint8_t pad0 = 0;
	uint8_t pad1 = 0;
	float resolved_opacity = 1.0f;
};

struct BvhNode {
	Vec3f bmin;
	int32_t child_or_start = 0;
	Vec3f bmax;
	int32_t count = 0;
};
static_assert(sizeof(BvhNode) == 32, "BvhNode must stay 32 bytes for cache density");

struct FlatBvh {
	std::vector<BvhTri> tris;
	std::vector<BvhNode> nodes;
};

struct OcclusionParams {
	float radius = 0.0f;
	float bias = 0.0f;
	int rays = OCC_DEFAULT_RAYS;
	bool has_explicit_bias = false;
	bool surface_area_splits = false;
	bool parallel = true;
	bool output_rgba8 = false;
	bool has_bbox = false;
	Vec3f bbox_min;
	Vec3f bbox_max;
};

struct BvhBuildState {
	std::vector<BvhTri> src_tris;
	std::vector<Vec3f> tri_min;
	std::vector<Vec3f> tri_max;
	std::vector<Vec3f> centroids;
	std::vector<int32_t> order;
	std::vector<BvhNode> nodes;
	bool use_sah = false;
};

struct SahBest {
	float cost = F_INF;
	int axis = -1;
	int bin = 0;
};

struct SahAxisReq {
	int start = 0;
	int count = 0;
	int axis = 0;
	float origin = 0.0f;
	float extent = 0.0f;
};

struct RaySpec {
	Vec3f origin;
	Vec3f dir;
	float t_min = 0.0f;
	float t_max = 0.0f;
	float back_face_min = 0.0f;
};

struct RayHit {
	float t = 0.0f;
	int32_t tri = -1;
};

struct BvhTraverseState {
#if GARDEN_OCC_SSE2
	__m128 orig_v;
	__m128 inv_v;
#endif
	Vec3f inv;
	int sp = 0;
	int32_t stack_idx[BVH_STACK_CAP];
	float stack_enter[BVH_STACK_CAP];

	inline void push(int32_t p_idx, float p_enter) {
		if (sp < BVH_STACK_CAP) {
			stack_idx[sp] = p_idx;
			stack_enter[sp] = p_enter;
			sp++;
		}
	}
};

struct ObscuranceKernel {
	const FlatBvh *bvh = nullptr;
	OcclusionParams params;
	std::vector<double> cos_tbl;
	std::vector<double> sin_tbl;
};

struct MeshData {
	std::vector<Vec3f> positions;
	std::vector<Vec3f> normals;
	std::vector<int32_t> indices;
	std::vector<uint8_t> tri_flags;
	std::vector<uint8_t> tri_opacity;
	bool is_occluder = true;
	uint8_t scalar_flags = 0;
	uint8_t scalar_opacity = OCC_OPAQUE_BYTE;
};

struct TriChunkCtx {
	const ObscuranceKernel *kernel = nullptr;
	const MeshData *mesh = nullptr;
	float *sums = nullptr;
	int tri_count = 0;
};

struct BatchSpecJob {
	OcclusionParams params;
	Bounds3 bounds;
	BvhBuildState builder;
	bool has_explicit_occluders = false;
	bool multi_shape = false;
	std::vector<MeshData> shapes;
	std::vector<std::vector<double>> results;
};

inline float non_zero(float p_v) {
	return std::fabs(p_v) < 1e-20f ? (p_v < 0.0f ? -1e-20f : 1e-20f) : p_v;
}

inline float compute_mesh_radius(const Vec3f &p_min, const Vec3f &p_max) {
	const float diag = (p_max - p_min).len();
	return std::isfinite(diag) ? std::clamp(OCC_RADIUS_PER_DIAGONAL * diag, OCC_MIN_MESH_RADIUS, OCC_MAX_MESH_RADIUS) : OCC_MIN_MESH_RADIUS;
}

// Round-half-to-even matching C# Math.Round(double).
inline int64_t round_to_even_i64(double p_v) {
	if (!std::isfinite(p_v)) {
		return 0;
	}
	const double fl = std::floor(p_v);
	const double diff = p_v - fl;
	const int64_t fi = static_cast<int64_t>(fl);
	return (diff > 0.5 || (diff == 0.5 && (fi & 1LL) != 0)) ? (fi + 1) : fi;
}

inline uint64_t mix_u64(uint64_t p_z) {
	p_z += 0x9E3779B97F4A7C15ULL;
	p_z = (p_z ^ (p_z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	p_z = (p_z ^ (p_z >> 27)) * 0x94D049BB133111EBULL;
	return p_z ^ (p_z >> 31);
}

inline void hash_point(const Vec3f &p_p, double &r_rot, double &r_jit) {
	constexpr double INV_24 = 1.0 / static_cast<double>(1ULL << 24);
	uint64_t h = mix_u64(static_cast<uint64_t>(round_to_even_i64(static_cast<double>(p_p.x) * 1000.0)));
	h = mix_u64(h ^ static_cast<uint64_t>(round_to_even_i64(static_cast<double>(p_p.y) * 1000.0)));
	h = mix_u64(h ^ static_cast<uint64_t>(round_to_even_i64(static_cast<double>(p_p.z) * 1000.0)));
	r_rot = static_cast<double>(h >> 40) * INV_24;
	r_jit = static_cast<double>((h >> 16) & 0xFFFFFFULL) * INV_24;
}

inline float half_area(const Vec3f &p_lo, const Vec3f &p_hi) {
	const float dx = std::max(p_hi.x - p_lo.x, 0.0f);
	const float dy = std::max(p_hi.y - p_lo.y, 0.0f);
	const float dz = std::max(p_hi.z - p_lo.z, 0.0f);
	return dx * dy + dy * dz + dz * dx;
}

inline int sah_bin_idx(float p_val, float p_origin, float p_extent) {
	return std::clamp(static_cast<int>((p_val - p_origin) / p_extent * static_cast<float>(BVH_SAH_BINS)), 0, BVH_SAH_BINS - 1);
}

inline bool slab_enter(const BvhNode &p_node, const RaySpec &p_ray, const BvhTraverseState &p_st, float p_tmax, float &r_enter) {
#if GARDEN_OCC_SSE2
	const __m128 t0 = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(&p_node.bmin.x), p_st.orig_v), p_st.inv_v);
	const __m128 t1 = _mm_mul_ps(_mm_sub_ps(_mm_loadu_ps(&p_node.bmax.x), p_st.orig_v), p_st.inv_v);
	const __m128 nv = _mm_min_ps(t0, t1), fv = _mm_max_ps(t0, t1);
	const __m128 ny = _mm_shuffle_ps(nv, nv, _MM_SHUFFLE(1, 1, 1, 1)), nz = _mm_shuffle_ps(nv, nv, _MM_SHUFFLE(2, 2, 2, 2));
	const __m128 fy = _mm_shuffle_ps(fv, fv, _MM_SHUFFLE(1, 1, 1, 1)), fz = _mm_shuffle_ps(fv, fv, _MM_SHUFFLE(2, 2, 2, 2));
	const __m128 ev = _mm_max_ss(_mm_set_ss(p_ray.t_min), _mm_max_ss(nv, _mm_max_ss(ny, nz)));
	const __m128 xv = _mm_min_ss(_mm_set_ss(p_tmax), _mm_min_ss(fv, _mm_min_ss(fy, fz)));
	r_enter = _mm_cvtss_f32(ev);
	return _mm_comile_ss(ev, xv) != 0;
#else
	const float t0x = (p_node.bmin.x - p_ray.origin.x) * p_st.inv.x, t1x = (p_node.bmax.x - p_ray.origin.x) * p_st.inv.x;
	const float t0y = (p_node.bmin.y - p_ray.origin.y) * p_st.inv.y, t1y = (p_node.bmax.y - p_ray.origin.y) * p_st.inv.y;
	const float t0z = (p_node.bmin.z - p_ray.origin.z) * p_st.inv.z, t1z = (p_node.bmax.z - p_ray.origin.z) * p_st.inv.z;
	r_enter = std::max(p_ray.t_min, std::max(std::min(t0x, t1x), std::max(std::min(t0y, t1y), std::min(t0z, t1z))));
	const float exit_t = std::min(p_tmax, std::min(std::max(t0x, t1x), std::min(std::max(t0y, t1y), std::max(t0z, t1z))));
	return r_enter <= exit_t;
#endif
}

} // namespace occ_detail

PackedFloat32Array bake_vertex_occlusion(
		const PackedVector3Array &p_positions,
		const PackedVector3Array &p_normals,
		const PackedInt32Array &p_indices,
		const Dictionary &p_options = Dictionary());

Array bake_vertex_occlusion_batch(const Array &p_specs);

} // namespace GardenBaker
