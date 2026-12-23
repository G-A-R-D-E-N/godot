/**************************************************************************/
/*  baker_hair_strands_internal.h                                         */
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
#include <unordered_map>
#include <vector>

namespace GardenBaker::HairInternal {

constexpr int k_attribute_floats = 8;
constexpr int k_strand_record_bytes = 36;
constexpr int k_max_guides = 65535;
constexpr int k_max_strands = 262144;
constexpr int k_min_points = 2;
constexpr int k_max_points = 64;
constexpr int64_t k_max_raster_texels = 16777216;
constexpr int64_t k_max_shell_cells = 4096;
constexpr int64_t k_max_insert_cells = 4096;
constexpr double k_skin_cap = 0.03;
constexpr double k_skin_cell = 0.02;

struct Vec2d {
	double x = 0.0;
	double y = 0.0;
	Vec2d operator+(const Vec2d &o) const { return { x + o.x, y + o.y }; }
	Vec2d operator-(const Vec2d &o) const { return { x - o.x, y - o.y }; }
	Vec2d operator*(double s) const { return { x * s, y * s }; }
};

struct Vec3d {
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
	Vec3d operator+(const Vec3d &o) const { return { x + o.x, y + o.y, z + o.z }; }
	Vec3d operator-(const Vec3d &o) const { return { x - o.x, y - o.y, z - o.z }; }
	Vec3d operator*(double s) const { return { x * s, y * s, z * s }; }
	Vec3d operator/(double s) const { return { x / s, y / s, z / s }; }
	Vec3d &operator+=(const Vec3d &o) {
		x += o.x;
		y += o.y;
		z += o.z;
		return *this;
	}
	Vec3d operator-() const { return { -x, -y, -z }; }
	double dot(const Vec3d &o) const { return x * o.x + y * o.y + z * o.z; }
	Vec3d cross(const Vec3d &o) const {
		return { y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x };
	}
	double len_sq() const { return dot(*this); }
	double len() const { return std::sqrt(len_sq()); }
	Vec3d lerp(const Vec3d &o, double t) const { return *this + (o - *this) * t; }
	Vec3d normalized() const {
		const double l = len();
		return l > 0.0 ? (*this / l) : Vec3d{};
	}
};

struct Quatd {
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;
	double w = 1.0;
};

struct CellKey {
	int32_t x = 0;
	int32_t y = 0;
	int32_t z = 0;
	bool operator==(const CellKey &o) const { return x == o.x && y == o.y && z == o.z; }
};

struct CellKeyHash {
	size_t operator()(const CellKey &k) const {
		uint64_t h = uint64_t(uint32_t(k.x)) * 0x9e3779b185ebca87ULL;
		h ^= uint64_t(uint32_t(k.y)) * 0xc2b2ae3d27d4eb4fULL;
		h ^= uint64_t(uint32_t(k.z)) * 0x165667b19e3779f9ULL;
		return size_t(h ^ (h >> 32));
	}
};

struct ClosestHit {
	Vec3d p;
	double u = 1.0;
	double v = 0.0;
	double w = 0.0;
};

struct HairOptions {
	double coverage = 1.5;
	int budget = 65536;
	int guide_points = 24;
	int strand_points = 24;
	double guide_spacing = 0.01;
	int max_guides = 6;
	double alpha_cut = 0.25;
	double min_length = 0.01;
	double lift = 0.0015;
	double root_width = 0.0001;
	double tip_width = 0.000065;
	double snap_max = 0.015;
	double snap_fade = 0.3;
	double snap_lift = 0.0005;
	uint32_t seed = 2287u;
	double bind_cell = 0.004;
	double bind_reach = 0.03;
	double guide_root_radius = 0.00012;
	double guide_tip_radius = 0.000040;
	int stiff_segments = 4;
	uint8_t stiff_strength = 255;
	uint8_t soft_strength = 195;
};

struct CardSurface {
	std::vector<Vec3d> pos;
	std::vector<Vec3d> nrm;
	std::vector<Vec3d> tan;
	std::vector<float> tan_sign;
	std::vector<Vec2d> uv;
	std::vector<Vec2d> c0;
	std::vector<Vec2d> tex;
	std::vector<float> vertex_alpha;
	std::vector<int32_t> tri;
	const uint8_t *rgba = nullptr;
	int width = 0;
	int height = 0;

	int texel_index(double p_x, double p_y) const;
	float alpha_at(double p_x, double p_y) const;
	Vec3d colour_at(double p_x, double p_y) const;
};

struct Card {
	int index = 0;
	std::vector<int32_t> tris;
	int orient = 0;
	std::vector<Vec2d> q;
	int p0 = 0;
	int q0 = 0;
	std::vector<int32_t> first;
	std::vector<int32_t> last;
	std::vector<double> col_cdf;
	double vh0 = 0.0;
	double vh1 = 0.0;
	std::vector<double> ug;
	std::vector<std::vector<Vec3d>> guides;
	int g0 = 0;
	double weight = 0.0;
	double mean_length = 0.0;
};

struct AxisStats {
	int cards = 0;
	int no_hair = 0;
	int too_big = 0;
	int short_cards = 0;
};

struct Located {
	Vec3d pos;
	Vec2d uv;
	Vec2d c0;
	Vec3d nrm;
	Vec3d tan;
	float sign = 1.0f;
	float v_alpha = 1.0f;
};

struct Tri3 {
	Vec3d a;
	Vec3d b;
	Vec3d c;
};

struct TriGrid {
	const Vec3d *pos = nullptr;
	const int32_t *idx = nullptr;
	int32_t tri_count = 0;
	double cell = 0.004;
	std::unordered_map<CellKey, std::vector<int32_t>, CellKeyHash> cells;
	std::vector<int32_t> overflow_tris;
	std::vector<uint8_t> valid_tri;

	void build(const std::vector<Vec3d> &p_pos, const std::vector<int32_t> &p_idx, double p_cell);
	bool nearest(const Vec3d &p_q, double p_max_dist, int32_t &r_tri, double &r_u, double &r_v) const;
};

struct SkinSurface {
	std::vector<Tri3> tris;
	std::unordered_map<CellKey, std::vector<int32_t>, CellKeyHash> cells;
	std::vector<int32_t> overflow_tris;

	bool build(const std::vector<Vec3d> &p_pos, const std::vector<int32_t> &p_idx);
	bool nearest(const Vec3d &p_q, double p_max_dist, Vec3d &r_pt, Vec3d &r_nrm) const;
	double distance(const Vec3d &p_q, double p_cap) const;
};

struct StrandRng {
	uint64_t state = 0;

	explicit StrandRng(uint32_t p_seed, uint32_t p_card, uint32_t p_k) {
		state = (uint64_t(p_seed) << 32) ^ (uint64_t(p_card) * 0x9e3779b97f4a7c15ULL) ^ (uint64_t(p_k) + 0xbf58476d1ce4e5b9ULL);
	}
	uint64_t next_u64() {
		uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
		z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
		z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
		return z ^ (z >> 31);
	}
	double next_double() { return double(next_u64() >> 11) * (1.0 / 9007199254740992.0); }
	uint32_t next_u32() { return uint32_t(next_u64() >> 32); }
};

struct StrandRootData {
	int32_t g0 = 0;
	int32_t g1 = 0;
	int32_t g2 = 0;
	float w0 = 1.0f;
	float w1 = 0.0f;
	float w2 = 0.0f;
	float root_width = 0.0f;
	float tip_width = 0.0f;
	uint16_t colour_seed = 0;
	uint16_t clump_id = 0;
};

struct CardInput {
	const CardSurface *surface = nullptr;
	const SkinSurface *skin = nullptr;
	const HairOptions *opt = nullptr;
};

ClosestHit closest_on_triangle(const Vec3d &p, const Vec3d &a, const Vec3d &b, const Vec3d &c);
CellKey cell_key(const Vec3d &p, double p_cell);
bool cell_key_range_ok(const Vec3d &p_lo, const Vec3d &p_hi, double p_cell, CellKey &r_lo, CellKey &r_hi);
double radical_inverse(uint32_t p_k);
Vec2d to_tex(int p_case, double p_p, double p_q);
Vec2d to_canon(int p_case, const Vec2d &p_t);
Located locate_on_card(const CardSurface &p_s, const Card &p_c, double p_p, double p_q);
float pack_tangent(const Vec3d &p_n, const Vec3d &p_t, float p_sign);
Quatd direction_frame(const Vec3d &p_z);
std::vector<std::vector<int32_t>> weld_cards(const CardSurface &p_s);
bool analyse_card(const CardInput &p_in, const std::vector<int32_t> &p_tris, int p_index, AxisStats &r_st, Card &r_out);

} // namespace GardenBaker::HairInternal
