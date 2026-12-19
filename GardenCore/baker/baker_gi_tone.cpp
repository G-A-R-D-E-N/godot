/**************************************************************************/
/*  baker_gi_tone.cpp                                                     */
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

#include "baker_gi_tone.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace GardenBaker {

namespace {

// Same float formula as C# Srgb.ToLinear(float), which PackedMipChain uses for the HLOD byte table.
float srgb_to_linear_float(float p_c) {
	return p_c <= 0.04045f ? p_c / 12.92f : std::pow((p_c + 0.055f) / 1.055f, 2.4f);
}

const std::array<float, 256> &srgb_byte_table() {
	static const std::array<float, 256> table = [] {
		std::array<float, 256> t{};
		for (int i = 0; i < 256; i++) {
			t[size_t(i)] = srgb_to_linear_float(float(i) / 255.0f);
		}
		return t;
	}();
	return table;
}

} // namespace

bool tone_from_rgba8(const ToneRequest &p_request, ToneDownsample &r_out) {
	const uint8_t *rgba8 = p_request.rgba8;
	const int width = p_request.width;
	const int height = p_request.height;
	if (rgba8 == nullptr || width <= 0 || height <= 0) {
		return false;
	}
	if (p_request.rgba8_size < int64_t(width) * height * 4) {
		return false;
	}
	const int w = std::min(width, std::max(1, p_request.max_size));
	const int h = std::min(height, std::max(1, p_request.max_size));
	const size_t pixels = size_t(w) * size_t(h);
	std::vector<double> sum(pixels * 3, 0.0);
	std::vector<double> covered(pixels, 0.0);
	std::vector<int> total(pixels, 0);
	int threshold = 0;
	if (p_request.alpha_threshold > 0.0f) {
		// C# float alphaThreshold * 255, then ceil(x - 1e-4) in double, clamped to [0, 256].
		const double t = std::ceil(double(p_request.alpha_threshold * 255.0f) - 1e-4);
		threshold = int(std::min(std::max(t, 0.0), 256.0));
	}
	const bool linear = p_request.linear;
	const bool alpha_weighted = p_request.alpha_weighted;
	const std::array<float, 256> &srgb = srgb_byte_table();
	auto channel = [&srgb, linear](uint8_t p_value) -> double {
		return linear ? p_value / 255.0 : double(srgb[p_value]);
	};
	for (int y = 0; y < height; y++) {
		const int64_t oy = int64_t(y) * h / height;
		for (int x = 0; x < width; x++) {
			const size_t o = size_t(oy * w + int64_t(x) * w / width);
			const int64_t s = (int64_t(y) * width + x) * 4;
			total[o]++;
			if (rgba8[s + 3] < threshold) {
				continue;
			}
			const double weight = alpha_weighted ? rgba8[s + 3] / 255.0 : 1.0;
			covered[o] += weight;
			sum[o * 3] += weight * channel(rgba8[s]);
			sum[o * 3 + 1] += weight * channel(rgba8[s + 1]);
			sum[o * 3 + 2] += weight * channel(rgba8[s + 2]);
		}
	}
	r_out.width = w;
	r_out.height = h;
	r_out.colour.assign(pixels * 3, 0.0f);
	r_out.coverage.assign(pixels, 0.0f);
	for (size_t i = 0; i < pixels; i++) {
		if (total[i] == 0) {
			continue;
		}
		r_out.coverage[i] = float(covered[i] / total[i]);
		for (size_t c = 0; c < 3; c++) {
			r_out.colour[i * 3 + c] = float(sum[i * 3 + c] / total[i]);
		}
	}
	return true;
}

void tone_opacity_remap_rgba8(uint8_t *p_rgba8, int64_t p_rgba8_size, float p_low, float p_high) {
	for (int64_t i = 0; i + 3 < p_rgba8_size; i += 4) {
		// C#: low + (high - low) * a / 255.0, clamped to [0, 1], then Math.Round (ties to even).
		const double v = double(p_low) + double((p_high - p_low) * float(p_rgba8[i + 3])) / 255.0;
		const double clamped = std::min(std::max(v, 0.0), 1.0);
		const uint8_t value = uint8_t(std::nearbyint(clamped * 255.0));
		p_rgba8[i] = value;
		p_rgba8[i + 1] = value;
		p_rgba8[i + 2] = value;
		p_rgba8[i + 3] = 255;
	}
}

} // namespace GardenBaker
