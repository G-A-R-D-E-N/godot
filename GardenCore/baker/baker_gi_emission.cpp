/**************************************************************************/
/*  baker_gi_emission.cpp                                                 */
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

#include "baker_gi_emission.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace GardenBaker {

namespace {

// Float table, built in double then narrowed, to match the C# EmissionFootprint table.
// Function-local static init is thread-safe (the baker runs on worker threads).
const float *linear_byte_table() {
	static const std::array<float, 256> table = [] {
		std::array<float, 256> t{};
		for (int i = 0; i < 256; i++) {
			const double s = static_cast<double>(i) / 255.0;
			const double lin = s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4);
			t[size_t(i)] = static_cast<float>(lin);
		}
		return t;
	}();
	return table.data();
}

double triangle_area(const float *p_p, int64_t p_a, int64_t p_b, int64_t p_c) {
	const double ex = double(p_p[p_b * 3]) - double(p_p[p_a * 3]);
	const double ey = double(p_p[p_b * 3 + 1]) - double(p_p[p_a * 3 + 1]);
	const double ez = double(p_p[p_b * 3 + 2]) - double(p_p[p_a * 3 + 2]);
	const double fx = double(p_p[p_c * 3]) - double(p_p[p_a * 3]);
	const double fy = double(p_p[p_c * 3 + 1]) - double(p_p[p_a * 3 + 1]);
	const double fz = double(p_p[p_c * 3 + 2]) - double(p_p[p_a * 3 + 2]);
	const double cx = ey * fz - ez * fy;
	const double cy = ez * fx - ex * fz;
	const double cz = ex * fy - ey * fx;
	return 0.5 * std::sqrt(cx * cx + cy * cy + cz * cz);
}

// Mirrors EmissionFootprint.SamplesPerSide: an out-of-range double to int cast wraps to int.MinValue in C#, which clamps to 2.
int samples_per_side(double p_texels) {
	const double side = std::ceil(std::sqrt(2.0 * p_texels));
	if (side >= 2147483648.0) {
		return 2;
	}
	const int k = static_cast<int>(side);
	return k < 2 ? 2 : (k > 64 ? 64 : k);
}

void bilinear_moments(const uint8_t *p_rgba8, int p_width, int p_height, double p_u, double p_v, double r_acc[6]) {
	const float *linear = linear_byte_table();
	const double x = (p_u - std::floor(p_u)) * p_width - 0.5;
	const double y = (p_v - std::floor(p_v)) * p_height - 0.5;
	const int x0 = static_cast<int>(std::floor(x));
	const int y0 = static_cast<int>(std::floor(y));
	const double fx = x - x0;
	const double fy = y - y0;
	for (int j = 0; j < 2; j++) {
		for (int i = 0; i < 2; i++) {
			const double weight = (i == 0 ? 1 - fx : fx) * (j == 0 ? 1 - fy : fy);
			if (weight <= 0) {
				continue;
			}
			const int px = ((x0 + i) % p_width + p_width) % p_width;
			const int py = ((y0 + j) % p_height + p_height) % p_height;
			const uint8_t *o = p_rgba8 + (static_cast<int64_t>(py) * p_width + px) * 4;
			const double alpha = o[3] / 255.0;
			for (int ch = 0; ch < 3; ch++) {
				const double lin = linear[o[ch]];
				r_acc[ch] += weight * lin;
				r_acc[ch + 3] += weight * lin * alpha;
			}
		}
	}
}

bool mask_usable(const EmissionMask &p_mask) {
	return p_mask.rgba8 != nullptr && p_mask.width > 0 && p_mask.height > 0 && p_mask.size >= static_cast<int64_t>(p_mask.width) * p_mask.height * 4;
}

bool triangle_in_range(const int32_t *p_tri, int64_t p_verts) {
	for (int k = 0; k < 3; k++) {
		if (static_cast<uint32_t>(p_tri[k]) >= static_cast<uint64_t>(p_verts)) {
			return false;
		}
	}
	return true;
}

void transformed_uv(const SurfaceGeometry &p_geometry, const UvTransform &p_uv, int64_t p_vertex, double &r_u, double &r_v) {
	r_u = p_geometry.uvs[p_vertex * 2] * p_uv.scale_u + p_uv.offset_u;
	r_v = p_geometry.uvs[p_vertex * 2 + 1] * p_uv.scale_v + p_uv.offset_v;
}

// Adds area * mean sampled moments of one triangle (3 indices) to r_sum and returns its area; returns 0 and adds nothing for an unusable triangle.
double accumulate_triangle(const EmissionMask &p_mask, const SurfaceGeometry &p_geometry, const UvTransform &p_uv, int64_t p_verts,
		const int32_t *p_tri, double r_sum[6]) {
	if (!triangle_in_range(p_tri, p_verts)) {
		return 0;
	}
	const int64_t a = p_tri[0], b = p_tri[1], c = p_tri[2];
	double ua, va, ub, vb, uc, vc;
	transformed_uv(p_geometry, p_uv, a, ua, va);
	transformed_uv(p_geometry, p_uv, b, ub, vb);
	transformed_uv(p_geometry, p_uv, c, uc, vc);
	const double area = triangle_area(p_geometry.positions, a, b, c);
	const double texels = 0.5 * std::abs((ub - ua) * (vc - va) - (uc - ua) * (vb - va)) * p_mask.width * p_mask.height;
	if (!(area > 0) || !std::isfinite(area) || !std::isfinite(texels)) {
		return 0;
	}
	const int k = samples_per_side(texels);
	double tri[6] = {};
	for (int u = 0; u < k; u++) {
		for (int v = 0; u + v < k; v++) {
			const double s = (u + 1.0 / 3) / k, t = (v + 1.0 / 3) / k;
			bilinear_moments(p_mask.rgba8, p_mask.width, p_mask.height, ua * (1 - s - t) + ub * s + uc * t, va * (1 - s - t) + vb * s + vc * t, tri);
		}
	}
	const double n = k * (k + 1) / 2.0;
	for (int ch = 0; ch < 6; ch++) {
		r_sum[ch] += area * tri[ch] / n;
	}
	return area;
}

} // namespace

bool emission_whole_moments(const uint8_t *p_rgba8, int64_t p_rgba8_size, int p_width, int p_height, double r_moments[6]) {
	if (p_rgba8 == nullptr || p_width <= 0 || p_height <= 0 || r_moments == nullptr) {
		return false;
	}
	const int64_t count = static_cast<int64_t>(p_width) * static_cast<int64_t>(p_height);
	if (p_rgba8_size < count * 4) {
		return false;
	}
	// Float arithmetic per texel, double accumulation: same order as EmissionFootprint.Whole.
	const float *linear = linear_byte_table();
	double r1 = 0, g1 = 0, b1 = 0, r2 = 0, g2 = 0, b2 = 0;
	for (int64_t i = 0; i < count; i++) {
		const uint8_t *px = p_rgba8 + i * 4;
		const float a = static_cast<float>(px[3]) / 255.0f;
		const float r = linear[px[0]];
		const float g = linear[px[1]];
		const float b = linear[px[2]];
		r1 += r;
		g1 += g;
		b1 += b;
		r2 += r * a;
		g2 += g * a;
		b2 += b * a;
	}
	const double n = static_cast<double>(count);
	r_moments[0] = r1 / n;
	r_moments[1] = g1 / n;
	r_moments[2] = b1 / n;
	r_moments[3] = r2 / n;
	r_moments[4] = g2 / n;
	r_moments[5] = b2 / n;
	return true;
}

bool emission_surface_moments(const EmissionMask &p_mask, const SurfaceGeometry &p_geometry, const UvTransform &p_uv, double r_moments[6]) {
	if (r_moments == nullptr || !mask_usable(p_mask) || p_geometry.positions == nullptr || p_geometry.uvs == nullptr || p_geometry.indices == nullptr) {
		return false;
	}
	const int64_t verts = std::min(p_geometry.position_floats / 3, p_geometry.uv_floats / 2);
	double total = 0;
	double sum[6] = {};
	for (int64_t i = 0; i + 2 < p_geometry.index_count; i += 3) {
		total += accumulate_triangle(p_mask, p_geometry, p_uv, verts, p_geometry.indices + i, sum);
	}
	if (!(total > 0)) {
		return false;
	}
	for (int ch = 0; ch < 6; ch++) {
		r_moments[ch] = sum[ch] / total;
	}
	return true;
}

} // namespace GardenBaker
