/**************************************************************************/
/*  baker_room_portal_internal.h                                          */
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
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace GardenBaker {
namespace room_portal_detail {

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

	float entry(const Vec3f &p_o, const Vec3f &p_d) const;
	void world_bounds(Vec3f &r_min, Vec3f &r_max) const;
	bool may_overlap(const Vec3f &p_min, const Vec3f &p_max, float p_grow) const;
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

class TriangleBvh {
	std::vector<BvhNode> nodes;
	std::vector<TriData> tris;

	LeakHit hit_tri(int32_t p_idx, const RayQuery &p_ray) const;
	int push_children(std::array<int32_t, 128> &r_stack, int p_top, int32_t p_left, const Vec3f &p_o, const Vec3f &p_inv) const;
	void trace_leak_leaf(const BvhNode &p_node, const RayQuery &p_ray, const std::vector<LeakSurface> &p_surfaces, float &r_block, LeakTraceOut &r_out) const;

public:
	void build(const std::vector<Vec3f> &p_corners, const std::vector<int32_t> &p_surfaces);
	float leak(const RayQuery &p_ray, const std::vector<LeakSurface> &p_surfaces, LeakTraceOut &r_out) const;
	float shell(const Vec3f &p_o, const Vec3f &p_d, const std::vector<LeakSurface> &p_surfaces, bool &r_shown) const;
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

std::vector<SamplePoint> filter_candidates(const RoomPortalScene &p_scene, const TriangleBvh &p_bvh, const std::vector<SamplePoint> &p_candidates);
std::vector<uint8_t> trace_all_samples(const RoomPortalScene &p_scene, const TriangleBvh &p_bvh, const std::vector<SamplePoint> &p_samples);

} // namespace room_portal_detail
} // namespace GardenBaker
