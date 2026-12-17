/**************************************************************************/
/*  baker_far_shadow_raster.cpp                                           */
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

#include "baker_far_shadow_raster.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace GardenBaker {

namespace {

constexpr int FAR_SHADOW_MAX_STEPS = 1 << 15;

struct Vec3 {
	double x;
	double y;
	double z;
};

Vec3 far_shadow_apply(const double *p_m, float p_x, float p_y, float p_z) {
	const double x = p_x, y = p_y, z = p_z;
	return { p_m[0] * x + p_m[1] * y + p_m[2] * z + p_m[3],
		p_m[4] * x + p_m[5] * y + p_m[6] * z + p_m[7],
		p_m[8] * x + p_m[9] * y + p_m[10] * z + p_m[11] };
}

Vec3 far_shadow_sub(const Vec3 &p_a, const Vec3 &p_b) {
	return { p_a.x - p_b.x, p_a.y - p_b.y, p_a.z - p_b.z };
}

double far_shadow_length(const Vec3 &p_v) {
	return std::sqrt(p_v.x * p_v.x + p_v.y * p_v.y + p_v.z * p_v.z);
}

int64_t far_shadow_to_int64(double p_v) {
	if (std::isnan(p_v)) {
		return 0;
	}
	if (p_v >= 9223372036854775807.0) {
		return INT64_MAX;
	}
	if (p_v <= -9223372036854775808.0) {
		return INT64_MIN;
	}
	return (int64_t)p_v;
}

struct AlphaMask {
	PackedByteArray data;
	int size = 0;
	int channels = 0;

	int wrap(int64_t p_i) const {
		const int64_t m = p_i % size;
		return (int)(m < 0 ? m + size : m);
	}

	double at(int p_x, int p_y, int p_channel) const {
		return data[((int64_t)p_y * size + p_x) * channels + p_channel] / 255.0;
	}

	double sample(double p_u, double p_v, int p_channel) const {
		const double x = p_u * size - 0.5, y = p_v * size - 0.5;
		const double fx = std::floor(x), fy = std::floor(y);
		const double tx = x - fx, ty = y - fy;
		const int x0 = wrap(far_shadow_to_int64(fx)), y0 = wrap(far_shadow_to_int64(fy));
		const int x1 = x0 + 1 == size ? 0 : x0 + 1, y1 = y0 + 1 == size ? 0 : y0 + 1;
		const double a = at(x0, y0, p_channel), b = at(x1, y0, p_channel), d = at(x0, y1, p_channel), e = at(x1, y1, p_channel);
		return (a * (1 - tx) + b * tx) * (1 - ty) + (d * (1 - tx) + e * tx) * ty;
	}
};

struct AlphaTests {
	PackedFloat32Array uvs;
	PackedFloat32Array alphas;
	PackedInt32Array tri_test;
	PackedInt32Array test_mask;
	PackedInt32Array test_channel;
	PackedFloat32Array test_threshold;
	PackedByteArray test_dither;
	std::vector<AlphaMask> masks;

	bool load_masks(const Array &p_data, const PackedInt32Array &p_sizes, const PackedInt32Array &p_channels) {
		masks.resize(p_data.size());
		for (int i = 0; i < p_data.size(); i++) {
			AlphaMask &mask = masks[i];
			mask.data = p_data[i];
			mask.size = p_sizes[i];
			mask.channels = p_channels[i];
			if (mask.size < 1 || mask.channels < 1 || mask.data.size() / mask.channels / mask.size < mask.size) {
				return false;
			}
		}
		return true;
	}

	bool tests_valid(int64_t p_tests) const {
		for (int64_t i = 0; i < p_tests; i++) {
			const int m = test_mask[i];
			if (m < -1 || m >= (int)masks.size() || (m >= 0 && (test_channel[i] < 0 || test_channel[i] >= masks[m].channels))) {
				return false;
			}
		}
		return true;
	}

	bool triangles_valid(int64_t p_triangles, int64_t p_tests) const {
		for (int64_t t = 0; t < p_triangles; t++) {
			if (tri_test[t] < -1 || tri_test[t] >= p_tests) {
				return false;
			}
		}
		return true;
	}

	bool load(const Dictionary &p_tests, int64_t p_triangles) {
		if (p_tests.is_empty()) {
			return true;
		}
		uvs = p_tests.get("uvs", PackedFloat32Array());
		alphas = p_tests.get("alphas", PackedFloat32Array());
		tri_test = p_tests.get("tri_test", PackedInt32Array());
		test_mask = p_tests.get("test_mask", PackedInt32Array());
		test_channel = p_tests.get("test_channel", PackedInt32Array());
		test_threshold = p_tests.get("test_threshold", PackedFloat32Array());
		test_dither = p_tests.get("test_dither", PackedByteArray());
		const Array data = p_tests.get("masks", Array());
		const PackedInt32Array sizes = p_tests.get("mask_size", PackedInt32Array());
		const PackedInt32Array channels = p_tests.get("mask_channels", PackedInt32Array());
		const int64_t tests = test_mask.size();
		if (uvs.size() != p_triangles * 6 || alphas.size() != p_triangles * 3 || tri_test.size() != p_triangles ||
				test_channel.size() != tests || test_threshold.size() != tests || test_dither.size() != tests ||
				sizes.size() != data.size() || channels.size() != data.size()) {
			return false;
		}
		return load_masks(data, sizes, channels) && tests_valid(tests) && triangles_valid(p_triangles, tests);
	}

	int test_of(int64_t p_triangle) const {
		return tri_test.is_empty() ? -1 : tri_test[p_triangle];
	}

	bool passes(int p_test, int64_t p_triangle, double p_u, double p_v, double p_gate) const {
		const double w = 1 - p_u - p_v;
		const float *uv = uvs.ptr() + p_triangle * 6;
		const double tu = w * uv[0] + p_u * uv[2] + p_v * uv[4];
		const double tv = w * uv[1] + p_u * uv[3] + p_v * uv[5];
		const int m = test_mask[p_test];
		const double texel = m < 0 ? 1.0 : masks[m].sample(tu, tv, test_channel[p_test]);
		if (test_dither[p_test] != 0) {
			return texel > p_gate;
		}
		const float *a = alphas.ptr() + p_triangle * 3;
		const double alpha = w * a[0] + p_u * a[1] + p_v * a[2];
		return texel * alpha >= test_threshold[p_test];
	}
};

struct RasterCanvas {
	// Truncates a double to an index in [0, p_max]; NaN and negatives map to 0, so the cast is always defined.
	static int clamp_index(double p_value, int p_max) {
		if (!(p_value > 0)) {
			return 0;
		}
		return p_value >= p_max ? p_max : (int)p_value;
	}

	int min_x = 0;
	int min_y = 0;
	int max_x = 0;
	int max_y = 0;
	int texels = 0;
	int subs = 0;
	double cell = 0;
	double texel = 0;
	double spacing = 0;
	size_t per_cell = 0;
	int64_t samples = 0;
	std::vector<float> top;
	std::vector<float> bottom;
	std::vector<uint16_t> mask;
	AlphaTests tests;

	double gate(int p_triangle, int p_cell_x, int p_cell_y, int p_texel, int p_bit) const {
		uint64_t h = (uint64_t)(uint32_t)p_triangle * 0x9E3779B97F4A7C15ULL;
		h ^= (uint64_t)(uint32_t)p_cell_x * 0xC2B2AE3D27D4EB4FULL;
		h ^= (uint64_t)(uint32_t)p_cell_y * 0x165667B19E3779F9ULL;
		h ^= (uint64_t)((uint32_t)p_texel * (uint32_t)subs * (uint32_t)subs + (uint32_t)p_bit) * 0x27D4EB2F165667C5ULL;
		h ^= h >> 29;
		h *= 0xBF58476D1CE4E5B9ULL;
		h ^= h >> 32;
		return (double)(h >> 11) * (1.0 / (double)(1ULL << 53));
	}

	bool locate(double p_east, double p_north, int &r_cell_x, int &r_cell_y, int &r_texel, int &r_bit) const {
		const double fx = std::floor(p_east / cell), fy = std::floor(p_north / cell);
		// Written as a negated conjunction so a NaN coordinate is rejected before any integer conversion.
		if (!(fx >= min_x && fx <= max_x && fy >= min_y && fy <= max_y)) {
			return false;
		}
		const int cx = (int)fx, cy = (int)fy;
		const double tx = (p_east - cx * cell) / texel, ty = (p_north - cy * cell) / texel;
		const int i = clamp_index(tx, texels - 1), j = clamp_index(ty, texels - 1);
		const int sx = clamp_index((tx - i) * subs, subs - 1), sy = clamp_index((ty - j) * subs, subs - 1);
		r_cell_x = cx;
		r_cell_y = cy;
		r_texel = j * texels + i;
		r_bit = sy * subs + sx;
		return true;
	}

	void mark(size_t p_cell, int p_texel, int p_bit, double p_up) {
		const size_t t = p_cell * per_cell + (size_t)p_texel;
		const float h = (float)p_up;
		if (h > top[t]) {
			top[t] = h;
		}
		if (h < bottom[t]) {
			bottom[t] = h;
		}
		mask[t] = (uint16_t)(mask[t] | (1u << p_bit));
		samples++;
	}

	void triangle(const Vec3 &p_a, const Vec3 &p_b, const Vec3 &p_c, int64_t p_source, int p_local) {
		const double ab = far_shadow_length(far_shadow_sub(p_b, p_a));
		const double bc = far_shadow_length(far_shadow_sub(p_c, p_b));
		const double ca = far_shadow_length(far_shadow_sub(p_a, p_c));
		if (!std::isfinite(ab) || !std::isfinite(bc) || !std::isfinite(ca)) {
			return;
		}
		const double edge = std::max(ab, std::max(bc, ca));
		const int test = tests.test_of(p_source);
		const int steps = (int)std::clamp(std::ceil(edge / spacing), 1.0, (double)FAR_SHADOW_MAX_STEPS);
		const double inv = 1.0 / steps;
		for (int i = 0; i <= steps; i++) {
			for (int j = 0; i + j <= steps; j++) {
				const double u = i * inv, v = j * inv, w = 1 - u - v;
				const double east = p_a.x * w + p_b.x * u + p_c.x * v, north = p_a.y * w + p_b.y * u + p_c.y * v;
				int cx = 0, cy = 0, texel_index = 0, bit = 0;
				if (!locate(east, north, cx, cy, texel_index, bit)) {
					continue;
				}
				if (test >= 0 && !tests.passes(test, p_source, u, v, gate(p_local, cx, cy, texel_index, bit))) {
					continue;
				}
				const size_t cell_index = (size_t)(cy - min_y) * (size_t)(max_x - min_x + 1) + (size_t)(cx - min_x);
				mark(cell_index, texel_index, bit, p_a.z * w + p_b.z * u + p_c.z * v);
			}
		}
	}
};

struct TriangleLayout {
	int64_t triangles = 0;
	std::vector<int64_t> mesh_start;
};

constexpr int64_t MAX_CANVAS_ELEMENTS = INT32_MAX;

bool positive_finite(double p_value) {
	return std::isfinite(p_value) && p_value > 0.0;
}

// True when cells * texels^2 fits the canvas limit; every product is checked before it is formed.
bool far_shadow_canvas_fits(const FarShadowRasterRequest &p_request) {
	const int64_t width = static_cast<int64_t>(p_request.max_cell_x) - p_request.min_cell_x + 1;
	const int64_t height = static_cast<int64_t>(p_request.max_cell_y) - p_request.min_cell_y + 1;
	if (width > MAX_CANVAS_ELEMENTS || height > MAX_CANVAS_ELEMENTS || width * height > MAX_CANVAS_ELEMENTS) {
		return false;
	}
	const int64_t per_cell = static_cast<int64_t>(p_request.texels_per_cell) * p_request.texels_per_cell;
	return width * height <= MAX_CANVAS_ELEMENTS / per_cell;
}

bool far_shadow_params_valid(const FarShadowRasterRequest &p_request) {
	if (!positive_finite(p_request.cell_metres) || !positive_finite(p_request.texel_metres) || !positive_finite(p_request.spacing)) {
		return false;
	}
	if (p_request.max_cell_x < p_request.min_cell_x || p_request.max_cell_y < p_request.min_cell_y || p_request.texels_per_cell <= 0) {
		return false;
	}
	return p_request.sub_samples > 0 && p_request.sub_samples <= 4 && far_shadow_canvas_fits(p_request);
}

bool far_shadow_layout(const FarShadowRasterRequest &p_request, TriangleLayout &r_layout) {
	const int64_t placements = p_request.placement_meshes.size();
	if (!far_shadow_params_valid(p_request) || p_request.matrices.size() != placements * 12) {
		return false;
	}
	for (int64_t i = 0; i < p_request.mesh_triangle_counts.size(); i++) {
		if (p_request.mesh_triangle_counts[i] < 0) {
			return false;
		}
		r_layout.mesh_start.push_back(r_layout.triangles);
		r_layout.triangles += p_request.mesh_triangle_counts[i];
	}
	if (p_request.positions.size() != r_layout.triangles * 9) {
		return false;
	}
	for (int64_t k = 0; k < placements; k++) {
		if (p_request.placement_meshes[k] < 0 || p_request.placement_meshes[k] >= p_request.mesh_triangle_counts.size()) {
			return false;
		}
	}
	return true;
}

void far_shadow_init_canvas(const FarShadowRasterRequest &p_request, RasterCanvas &r_canvas) {
	r_canvas.min_x = p_request.min_cell_x;
	r_canvas.min_y = p_request.min_cell_y;
	r_canvas.max_x = p_request.max_cell_x;
	r_canvas.max_y = p_request.max_cell_y;
	r_canvas.texels = p_request.texels_per_cell;
	r_canvas.subs = p_request.sub_samples;
	r_canvas.cell = p_request.cell_metres;
	r_canvas.texel = p_request.texel_metres;
	r_canvas.spacing = p_request.spacing;
	r_canvas.per_cell = (size_t)p_request.texels_per_cell * (size_t)p_request.texels_per_cell;
	const size_t cells = (size_t)((int64_t)p_request.max_cell_x - p_request.min_cell_x + 1) * (size_t)((int64_t)p_request.max_cell_y - p_request.min_cell_y + 1);
	r_canvas.top.assign(cells * r_canvas.per_cell, -INFINITY);
	r_canvas.bottom.assign(cells * r_canvas.per_cell, INFINITY);
	r_canvas.mask.assign(cells * r_canvas.per_cell, 0);
}

void far_shadow_rasterise(const FarShadowRasterRequest &p_request, const TriangleLayout &p_layout, RasterCanvas &r_canvas) {
	const int64_t placements = p_request.placement_meshes.size();
	const double e0 = p_request.min_cell_x * p_request.cell_metres, n0 = p_request.min_cell_y * p_request.cell_metres;
	const double e1 = (static_cast<double>(p_request.max_cell_x) + 1) * p_request.cell_metres, n1 = (static_cast<double>(p_request.max_cell_y) + 1) * p_request.cell_metres;
	const float *positions = p_request.positions.ptr();
	const double *matrices = p_request.matrices.ptr();
	for (int64_t k = 0; k < placements; k++) {
		const double *m = matrices + k * 12;
		const int mesh = p_request.placement_meshes[k];
		for (int t = 0; t < p_request.mesh_triangle_counts[mesh]; t++) {
			const int64_t source = p_layout.mesh_start[mesh] + t;
			const float *v = positions + source * 9;
			const Vec3 va = far_shadow_apply(m, v[0], v[1], v[2]);
			const Vec3 vb = far_shadow_apply(m, v[3], v[4], v[5]);
			const Vec3 vc = far_shadow_apply(m, v[6], v[7], v[8]);
			if (std::max(va.x, std::max(vb.x, vc.x)) < e0 || std::min(va.x, std::min(vb.x, vc.x)) > e1 ||
					std::max(va.y, std::max(vb.y, vc.y)) < n0 || std::min(va.y, std::min(vb.y, vc.y)) > n1) {
				continue;
			}
			r_canvas.triangle(va, vb, vc, source, t);
		}
	}
}

Dictionary far_shadow_pack(const RasterCanvas &p_canvas) {
	Dictionary out;
	PackedFloat32Array top;
	PackedFloat32Array bottom;
	PackedInt32Array mask;
	top.resize((int64_t)p_canvas.top.size());
	bottom.resize((int64_t)p_canvas.bottom.size());
	mask.resize((int64_t)p_canvas.mask.size());
	std::copy(p_canvas.top.begin(), p_canvas.top.end(), top.ptrw());
	std::copy(p_canvas.bottom.begin(), p_canvas.bottom.end(), bottom.ptrw());
	int32_t *mask_out = mask.ptrw();
	for (size_t i = 0; i < p_canvas.mask.size(); i++) {
		mask_out[i] = p_canvas.mask[i];
	}
	out["samples"] = p_canvas.samples;
	out["top"] = top;
	out["bottom"] = bottom;
	out["mask"] = mask;
	return out;
}

} // namespace

Dictionary far_shadow_raster_region(const FarShadowRasterRequest &p_request) {
	Dictionary out;
	TriangleLayout layout;
	if (!far_shadow_layout(p_request, layout)) {
		return out;
	}
	RasterCanvas canvas;
	if (!canvas.tests.load(p_request.tests, layout.triangles)) {
		return out;
	}
	far_shadow_init_canvas(p_request, canvas);
	far_shadow_rasterise(p_request, layout, canvas);
	return far_shadow_pack(canvas);
}

} // namespace GardenBaker
