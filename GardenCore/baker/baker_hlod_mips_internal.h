/**************************************************************************/
/*  baker_hlod_mips_internal.h                                            */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

#include "core/templates/vector.h"
#include "core/variant/dictionary.h"
#include "core/variant/typed_array.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace GardenBaker {
namespace hlod_mips_detail {

constexpr int kMaxDim = 16384;
constexpr int64_t kMaxFloats = int64_t(1) << 28;
constexpr int kMinParallelRows = 16;

struct FloatImg {
	int w = 0;
	int h = 0;
	Vector<float> data; // w * h * 4
};

struct MipOpts {
	bool rgb_is_srgb = false;
	bool is_normal = false;
	bool alpha_weighted = false;
	bool has_alpha_cov = false;
	bool snap_to_blocks = true;
	bool normals_are_vectors = false;
	bool spec_aa_roughness = false;
	bool emit_rgba8 = false;
	int in_channels = 4;
	int out_channels = 4;
	int target_size = 0;
	int source_limit_factor = 2;
	int alpha_regions = 16;
	int alpha_sweeps = 3;
	int smoothness_channel = 0;
	int max_threads = 0;
	float alpha_threshold = 0.0f;
	float smoothness_scale = 0.0f;
	float spec_aa_scale = 40.0f;
	float spec_aa_cap = 0.35f;
};

struct CoverageTargets {
	float threshold = 0.0f;
	int grid = 1;
	std::vector<float> coverage;
};

struct Tap {
	int i0 = 0;
	int i1 = 0;
	float t = 0.0f;
};

struct JobState {
	FloatImg source;
	FloatImg normals;
	MipOpts opts;
	bool used_mt = false;
};

using RowFn = void (*)(void *, int);

inline float clamp01(float p_v) {
	return std::clamp(p_v, 0.0f, 1.0f);
}

inline bool is_pow2(int p_v) {
	return p_v > 0 && (p_v & (p_v - 1)) == 0;
}

inline int alpha_cut(float p_threshold) {
	return int(std::ceil(p_threshold * 255.0f - 1e-3f));
}

inline int alpha_byte(float p_v) {
	return int(std::nearbyint(clamp01(p_v) * 255.0f));
}

inline float srgb_to_lin(float p_c) {
	const float c = clamp01(p_c);
	return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float lin_to_srgb(float p_c) {
	const float c = clamp01(p_c);
	return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

int floor_pow2(int p_v);
bool alloc_img(FloatImg &r_img, int p_w, int p_h);
void dispatch_rows(int p_rows, JobState &r_state, RowFn p_fn, void *p_ctx);
FloatImg map_image(const FloatImg &p_src, bool p_to_linear, bool p_is_normal, bool p_decode, JobState &r_state);
FloatImg halve_image(const FloatImg &p_src, bool p_weighted, JobState &r_state);

bool parse_opts(const Dictionary &p_spec, MipOpts &r_o, const char *&r_err);
bool parse_inputs(const Dictionary &p_spec, JobState &r_state, const char *&r_err);
bool all_finite(const float *p_ptr, int64_t p_count);

CoverageTargets compute_coverage_targets(const FloatImg &p_ref, float p_threshold, int p_regions);
bool preserve_and_snap(std::vector<FloatImg> &r_chain, const CoverageTargets &p_targets, JobState &r_state);
bool apply_specular_aa(std::vector<FloatImg> &r_chain, JobState &r_state);

} // namespace hlod_mips_detail
} // namespace GardenBaker
