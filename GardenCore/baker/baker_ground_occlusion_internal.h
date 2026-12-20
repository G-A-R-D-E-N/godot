/**************************************************************************/
/*  baker_ground_occlusion_internal.h                                     */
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

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <xmmintrin.h>
#define GARDEN_GOCC_SSE2 1
#else
#define GARDEN_GOCC_SSE2 0
#endif

namespace GardenBaker {
namespace gocc_detail {

constexpr float k_inf = std::numeric_limits<float>::infinity();
constexpr int k_leaf_size = 4;
constexpr int k_max_depth = 48;
constexpr int k_sah_bins = 16;
constexpr int k_stack_cap = 64;
constexpr float k_bvh_pad = 2e-3f;

constexpr int k_max_quads = 256;
constexpr int k_max_samples_per_quad = 32;
constexpr int k_max_resolution = 2048;
constexpr int64_t k_max_texels = 4194304;
constexpr int64_t k_max_triangles = 2000000;
constexpr int k_max_rays = 4096;
constexpr int k_max_alpha_layers = 6;
constexpr int k_parallel_row_threshold = 8;

constexpr float k_bias_fraction = 0.002f;
constexpr float k_alpha_opacity = 0.5f;
constexpr float k_alpha_skip = 1e-3f;
constexpr double k_golden = 2.399963229728653;
constexpr double k_two_pi = 6.28318530717958647692;

constexpr uint8_t k_flag_alpha_tested = 1;
constexpr uint8_t k_flag_two_sided = 2;
constexpr uint8_t k_flag_transmissive = 4;
constexpr uint8_t k_opaque_byte = 255;

struct Vec3f {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	inline Vec3f operator+(const Vec3f &p_o) const { return { x + p_o.x, y + p_o.y, z + p_o.z }; }
	inline Vec3f operator-(const Vec3f &p_o) const { return { x - p_o.x, y - p_o.y, z - p_o.z }; }
	inline Vec3f operator-() const { return { -x, -y, -z }; }
	inline Vec3f operator*(float p_s) const { return { x * p_s, y * p_s, z * p_s }; }
	inline float dot(const Vec3f &p_o) const { return x * p_o.x + y * p_o.y + z * p_o.z; }
	inline Vec3f cross(const Vec3f &p_o) const {
		return { y * p_o.z - z * p_o.y, z * p_o.x - x * p_o.z, x * p_o.y - y * p_o.x };
	}
	inline float len_sq() const { return x * x + y * y + z * z; }
	inline float len() const { return std::sqrt(len_sq()); }
	inline float axis(int p_a) const { return p_a == 0 ? x : (p_a == 1 ? y : z); }
	inline bool is_finite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
	inline Vec3f normalized() const {
		const float l = len();
		return l > 0.0f ? (*this * (1.0f / l)) : Vec3f{ 0.0f, 1.0f, 0.0f };
	}
	static inline Vec3f vmin(const Vec3f &p_a, const Vec3f &p_b) {
		return { std::min(p_a.x, p_b.x), std::min(p_a.y, p_b.y), std::min(p_a.z, p_b.z) };
	}
	static inline Vec3f vmax(const Vec3f &p_a, const Vec3f &p_b) {
		return { std::max(p_a.x, p_b.x), std::max(p_a.y, p_b.y), std::max(p_a.z, p_b.z) };
	}
};

struct TriInput {
	Vec3f a;
	Vec3f b;
	Vec3f c;
	uint8_t flags = 0;
	uint8_t opacity = k_opaque_byte;
};

struct BvhTri {
	Vec3f a;
	Vec3f e1;
	Vec3f e2;
	uint8_t flags = 0;
	uint8_t see_through = 0;
	uint8_t transmissive = 0;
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

struct SahBins {
	int counts[k_sah_bins] = {};
	Vec3f lo[k_sah_bins];
	Vec3f hi[k_sah_bins];
};

struct SahBest {
	float cost = k_inf;
	int axis = -1;
	int bin = 0;
};

struct SahSpan {
	int start = 0;
	int count = 0;
	Vec3f cmin;
	Vec3f cmax;
};

struct BvhBuildState {
	std::vector<BvhTri> src_tris;
	std::vector<Vec3f> tri_min;
	std::vector<Vec3f> tri_max;
	std::vector<Vec3f> centroids;
	std::vector<int32_t> order;
	std::vector<BvhNode> nodes;
	bool use_sah = true;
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

struct TraverseState {
#if GARDEN_GOCC_SSE2
	__m128 orig_v;
	__m128 inv_v;
#endif
	Vec3f inv;
	int sp = 0;
	int32_t stack_idx[k_stack_cap];
	float stack_enter[k_stack_cap];

	inline void push(int32_t p_idx, float p_enter) {
		if (sp < k_stack_cap) {
			stack_idx[sp] = p_idx;
			stack_enter[sp] = p_enter;
			sp++;
		}
	}
};

struct GroundKernel {
	const FlatBvh *bvh = nullptr;
	float radius = 10.0f;
	float bias = 0.02f;
	int rays = 24;
	std::vector<double> cos_tbl;
	std::vector<double> sin_tbl;
};

struct SurfacePoint {
	Vec3f pos;
	Vec3f normal;
};

inline float non_zero(float p_v) {
	return std::fabs(p_v) < 1e-20f ? (p_v < 0.0f ? -1e-20f : 1e-20f) : p_v;
}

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
	constexpr double k_inv_24 = 1.0 / static_cast<double>(1ULL << 24);
	uint64_t h = mix_u64(static_cast<uint64_t>(round_to_even_i64(static_cast<double>(p_p.x) * 1000.0)));
	h = mix_u64(h ^ static_cast<uint64_t>(round_to_even_i64(static_cast<double>(p_p.y) * 1000.0)));
	h = mix_u64(h ^ static_cast<uint64_t>(round_to_even_i64(static_cast<double>(p_p.z) * 1000.0)));
	r_rot = static_cast<double>(h >> 40) * k_inv_24;
	r_jit = static_cast<double>((h >> 16) & 0xFFFFFFULL) * k_inv_24;
}

inline float half_area(const Vec3f &p_lo, const Vec3f &p_hi) {
	const float dx = std::max(p_hi.x - p_lo.x, 0.0f);
	const float dy = std::max(p_hi.y - p_lo.y, 0.0f);
	const float dz = std::max(p_hi.z - p_lo.z, 0.0f);
	return dx * dy + dy * dz + dz * dx;
}

inline int sah_bin_idx(float p_val, float p_origin, float p_extent) {
	const float raw = (p_val - p_origin) / p_extent * static_cast<float>(k_sah_bins);
	return std::clamp(static_cast<int>(raw), 0, k_sah_bins - 1);
}

void build_ground_bvh(const std::vector<TriInput> &p_tris, bool p_use_sah, FlatBvh &r_bvh);
void init_ground_kernel(const FlatBvh &p_bvh, float p_radius, float p_bias, int p_rays, GroundKernel &r_kernel);
bool intersect_ground_bvh(const FlatBvh &p_bvh, const RaySpec &p_ray, RayHit &r_hit);
float trace_ground_ray(const GroundKernel &p_k, const Vec3f &p_origin, const Vec3f &p_dir);
float sample_ground_point(const GroundKernel &p_k, const SurfacePoint &p_sp);

} // namespace gocc_detail
} // namespace GardenBaker
