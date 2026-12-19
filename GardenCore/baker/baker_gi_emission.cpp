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

} // namespace GardenBaker
