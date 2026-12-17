/**************************************************************************/
/*  baker_proxy_texture.h                                                 */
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

#include "baker_proxy_math.h"

#include <algorithm>
#include <cstdint>

namespace GardenScenery {

constexpr uint32_t MATERIAL_ALPHA_TEST_BIT = 1;
constexpr uint32_t MATERIAL_DECAL_BIT = 2;
constexpr uint32_t MATERIAL_SMOOTHNESS_IN_G_BIT = 4;
constexpr uint32_t MATERIAL_PACKED_SMOOTH_SPEC_BIT = 8;
constexpr uint32_t MATERIAL_OVERLAY_BIT = 16;
constexpr uint32_t MATERIAL_CULL_BACK_BIT = 32;
constexpr uint32_t MATERIAL_EMISSION_SCALED_BIT = 64;
constexpr uint32_t MATERIAL_SPECULAR_FROM_DIFFUSE_BIT = 128;
constexpr uint32_t MATERIAL_SPECULAR_COLOR_FROM_WEIGHT_BIT = 256;

// Invariant: rgba is null for an absent texture, else width*height RGBA8 texels.
struct ProxyTexture {
	const uint8_t *rgba{ nullptr };
	int32_t width{ 0 };
	int32_t height{ 0 };
};

struct ProxyMaterial {
	ProxyTexture albedo;
	ProxyTexture normal;
	ProxyTexture smooth_spec;
	ProxyTexture overlay_palette;
	ProxyTexture emission_mask;
	double overlay_row{ 0 };
	double base_weight{ 0 };
	double emission[3]{};
	double specular_from_diffuse[3]{};
	float alpha_threshold{ 0 };
	float smoothness{ 0 };
	float specular{ 0 };
	uint32_t flags{ 0 };
};

inline bool has(const ProxyMaterial &m, uint32_t flag) {
	return (m.flags & flag) != 0;
}

inline bool emits(const ProxyMaterial &m) {
	return std::max(m.emission[0], std::max(m.emission[1], m.emission[2])) > 0;
}

inline double texel(const ProxyTexture &t, int64_t i, const float *decode) {
	return decode != nullptr ? static_cast<double>(decode[t.rgba[i]]) : t.rgba[i] / 255.0;
}

inline float sample_wrapped(const ProxyTexture &t, double u, double v, int c, const float *decode) {
	const double x = u * t.width - 0.5, y = v * t.height - 0.5;
	const double fx = std::floor(x), fy = std::floor(y);
	const double tx = x - fx, ty = y - fy;
	const auto wrap = [](int64_t i, int n) {
		const int64_t m = i % n;
		return static_cast<int>(m < 0 ? m + n : m);
	};
	const int x0 = wrap(to_integer(fx), t.width), y0 = wrap(to_integer(fy), t.height);
	const int x1 = x0 + 1 == t.width ? 0 : x0 + 1, y1 = y0 + 1 == t.height ? 0 : y0 + 1;
	const int64_t w = t.width;
	const double a = texel(t, (y0 * w + x0) * 4 + c, decode), b = texel(t, (y0 * w + x1) * 4 + c, decode);
	const double d = texel(t, (y1 * w + x0) * 4 + c, decode), e = texel(t, (y1 * w + x1) * 4 + c, decode);
	return static_cast<float>((a * (1 - tx) + b * tx) * (1 - ty) + (d * (1 - tx) + e * tx) * ty);
}

inline double sample_clamped(const ProxyTexture &t, double u, double v, int c) {
	const double x = std::clamp(u, 0.0, 1.0) * t.width - 0.5, y = std::clamp(v, 0.0, 1.0) * t.height - 0.5;
	const double fx = std::floor(x), fy = std::floor(y), tx = x - fx, ty = y - fy;
	const int x0 = static_cast<int>(std::clamp<int64_t>(to_integer(fx), 0, t.width - 1));
	const int y0 = static_cast<int>(std::clamp<int64_t>(to_integer(fy), 0, t.height - 1));
	int x1 = std::min(x0 + 1, t.width - 1), y1 = std::min(y0 + 1, t.height - 1);
	if (fx < 0) {
		x1 = x0;
	}
	if (fy < 0) {
		y1 = y0;
	}
	const int64_t w = t.width;
	const double a = texel(t, (y0 * w + x0) * 4 + c, nullptr), b = texel(t, (y0 * w + x1) * 4 + c, nullptr);
	const double d = texel(t, (y1 * w + x0) * 4 + c, nullptr), e = texel(t, (y1 * w + x1) * 4 + c, nullptr);
	return (a * (1 - tx) + b * tx) * (1 - ty) + (d * (1 - tx) + e * tx) * ty;
}

} // namespace GardenScenery
