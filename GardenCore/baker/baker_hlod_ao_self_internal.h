/**************************************************************************/
/*  baker_hlod_ao_self_internal.h                                         */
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

#include "baker_ao_occlusion.h"
#include "baker_proxy_bvh.h"

#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace GardenBaker {
namespace hlod_ao_self_detail {

constexpr double k_neutral_value = 1.0;
constexpr double k_default_radius = 60.0;
constexpr double k_default_bias = 0.05;
constexpr double k_default_enclosed_dist = 0.5;
constexpr double k_golden = 2.399963229728653;
constexpr double k_pi = 3.14159265358979323846;
constexpr double k_ground_lift = 0.1;
constexpr double k_alpha_opacity = 0.5;
constexpr double k_alpha_skip = 1e-3;
constexpr double k_back_face_tol = 0.2;
constexpr double k_escape_tol = 0.25;
constexpr double k_enclosed_frac = 0.6;
constexpr double k_coplanar_slack = 1e-3;
constexpr int32_t k_default_rays = 64;
constexpr int32_t k_max_alpha_layers = 6;
constexpr int32_t k_terrain_steps = 8;

constexpr int k_self_chunk = 256;
constexpr int k_fill_neighbours = 4;
constexpr double k_fill_softening = 0.05;

constexpr double k_transfer_normal_weight = 0.01;
constexpr double k_min_exponent = 1.0 / 3.0;
constexpr double k_max_exponent = 3.0;
constexpr int k_exponent_steps = 20;
constexpr int k_max_exponent_steps = 128;
constexpr int k_max_light_channels = 16;

constexpr int k_bvh_bins = 16;
constexpr int k_bvh_max_leaf = 8;
constexpr int k_bvh_max_depth = 60;
constexpr double k_bvh_trav_cost = 1.0;
constexpr double k_bvh_isect_cost = 1.0;

struct OwnedBvh {
	std::vector<GardenScenery::BvhNode> nodes;
	std::vector<double> triangles;
	std::vector<int32_t> ids;

	GardenScenery::Bvh view() const {
		GardenScenery::Bvh out;
		out.nodes = nodes.empty() ? nullptr : nodes.data();
		out.triangles = triangles.empty() ? nullptr : triangles.data();
		out.ids = ids.empty() ? nullptr : ids.data();
		out.node_count = static_cast<int32_t>(nodes.size());
		out.triangle_count = static_cast<int32_t>(ids.size());
		return out;
	}
};

struct NormalPenalty {
	const double *normals = nullptr;
	const uint8_t *alpha = nullptr;
	double scale = 0.0;
	double x = 0.0;
	double y = 0.0;
	double z = 0.0;

	double of(int32_t p_tri) const {
		const double *n = normals + static_cast<std::size_t>(p_tri) * 3;
		double d = n[0] * x + n[1] * y + n[2] * z;
		if (alpha != nullptr && alpha[p_tri] != 0) {
			d = std::abs(d);
		}
		return scale * 0.5 * (1.0 - d);
	}
};

struct PointHit {
	double distance_sq = std::numeric_limits<double>::max();
	int32_t triangle = -1;
	double u = 0.0;
	double v = 0.0;
};

struct SourceOcclusion {
	double area = 0.0;
	double sum = 0.0;
	double texel_sum = 0.0;

	double mean() const { return area > 0.0 ? sum / area : 0.0; }
	double texel_mean() const { return area > 0.0 ? texel_sum / area : 1.0; }
	double target_occlusion() const {
		const double tm = texel_mean();
		return tm >= 1.0 ? mean() : 1.0 - (1.0 - mean()) * tm;
	}
};

struct ExponentParams {
	double min_exp = k_min_exponent;
	double max_exp = k_max_exponent;
	int steps = k_exponent_steps;
};

inline Dictionary make_error(const char *p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = p_msg;
	return out;
}

inline bool safe_mul(int64_t p_a, int64_t p_b, int64_t &r_out) {
	if (p_a < 0 || p_b < 0) {
		return false;
	}
	if (p_a > 0 && p_b > std::numeric_limits<int64_t>::max() / p_a) {
		return false;
	}
	r_out = p_a * p_b;
	return true;
}

inline bool is_numeric(const Variant &p_v) {
	const Variant::Type t = p_v.get_type();
	return t == Variant::INT || t == Variant::FLOAT;
}

inline bool parse_double_opt(const Dictionary &p_spec, const char *p_key, double &r_val) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant v = p_spec[p_key];
	if (!is_numeric(v)) {
		return false;
	}
	const double d = static_cast<double>(v);
	if (!std::isfinite(d)) {
		return false;
	}
	r_val = d;
	return true;
}

inline bool parse_int_opt(const Dictionary &p_spec, const char *p_key, int64_t &r_val) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant v = p_spec[p_key];
	if (v.get_type() != Variant::INT) {
		return false;
	}
	r_val = static_cast<int64_t>(v);
	return true;
}

template <typename T>
inline bool all_finite(const T *p_ptr, int64_t p_count) {
	for (int64_t i = 0; i < p_count; i++) {
		if (!std::isfinite(static_cast<double>(p_ptr[i]))) {
			return false;
		}
	}
	return true;
}

inline bool all_nonneg_finite(const double *p_ptr, int64_t p_count) {
	for (int64_t i = 0; i < p_count; i++) {
		if (!std::isfinite(p_ptr[i]) || p_ptr[i] < 0.0) {
			return false;
		}
	}
	return true;
}

void dispatch_chunks(int64_t p_chunks, int p_max_threads, void (*p_fn)(void *, uint32_t), void *p_ctx);

bool build_bvh(const double *p_triangles, int64_t p_tri_count, OwnedBvh &r_bvh);

bool bvh_closest(const OwnedBvh &p_bvh, const double *p_pos, const NormalPenalty &p_penalty, PointHit &r_hit);

int64_t fill_invalid_idw(const double *p_positions, float *p_values, const uint8_t *p_valid, int64_t p_count);

double match_exponent(const double *p_areas, const float *p_corners, const float *p_texels, int64_t p_count, double p_target, const ExponentParams &p_params);

void raise_ao_values(float *p_values, int64_t p_count, double p_exponent);

Dictionary run_transfer_mode(const Dictionary &p_spec, int p_max_threads);

Dictionary run_match_exponent_mode(const Dictionary &p_spec);

} // namespace hlod_ao_self_detail
} // namespace GardenBaker
