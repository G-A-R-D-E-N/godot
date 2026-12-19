/**************************************************************************/
/*  baker_hex_fft.cpp                                                     */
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

#include "baker_hex_fft.h"

#include "core/templates/vector.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace GardenBaker {

namespace {

// Same double as C# Math.PI.
constexpr double HEX_FFT_PI = 3.14159265358979323846;

struct FftPlan {
	Vector<double> cos_t;
	Vector<double> sin_t;
	Vector<int> rev;
};

bool is_pow2_dim(int p_n) {
	return p_n > 0 && (p_n & (p_n - 1)) == 0;
}

Error build_plan(int p_n, FftPlan &r_plan) {
	const int half = std::max(1, p_n / 2);
	if (r_plan.cos_t.resize(half) != OK || r_plan.sin_t.resize(half) != OK || r_plan.rev.resize(p_n) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	double *cos_w = r_plan.cos_t.ptrw();
	double *sin_w = r_plan.sin_t.ptrw();
	for (int k = 0; k < p_n / 2; k++) {
		const double t = 2 * HEX_FFT_PI * static_cast<double>(k) / static_cast<double>(p_n);
		cos_w[k] = std::cos(t);
		sin_w[k] = std::sin(t);
	}
	int bits = 0;
	while ((1 << bits) < p_n) {
		bits++;
	}
	int *rev_w = r_plan.rev.ptrw();
	for (int i = 0; i < p_n; i++) {
		int x = i;
		int y = 0;
		for (int b = 0; b < bits; b++) {
			y = (y << 1) | (x & 1);
			x >>= 1;
		}
		rev_w[i] = y;
	}
	return OK;
}

// Operation order matches the C# line for line; do not reassociate.
void fft_1d(double *p_re, double *p_im, int p_n, const FftPlan &p_plan, bool p_inverse) {
	const double *cos_t = p_plan.cos_t.ptr();
	const double *sin_t = p_plan.sin_t.ptr();
	const int *rev = p_plan.rev.ptr();
	for (int i = 0; i < p_n; i++) {
		const int j = rev[i];
		if (i < j) {
			std::swap(p_re[i], p_re[j]);
			std::swap(p_im[i], p_im[j]);
		}
	}
	if (p_n < 2) {
		return;
	}
	for (int i = 0; i < p_n; i += 2) {
		const double ar = p_re[i], ai = p_im[i], br = p_re[i + 1], bi = p_im[i + 1];
		p_re[i] = ar + br;
		p_im[i] = ai + bi;
		p_re[i + 1] = ar - br;
		p_im[i + 1] = ai - bi;
	}
	if (p_n < 4) {
		return;
	}
	const double sign = p_inverse ? 1.0 : -1.0;
	for (int i = 0; i < p_n; i += 4) {
		const double a0r = p_re[i], a0i = p_im[i], b0r = p_re[i + 2], b0i = p_im[i + 2];
		p_re[i] = a0r + b0r;
		p_im[i] = a0i + b0i;
		p_re[i + 2] = a0r - b0r;
		p_im[i + 2] = a0i - b0i;
		const double a1r = p_re[i + 1], a1i = p_im[i + 1], b1r = p_re[i + 3], b1i = p_im[i + 3];
		const double tr = -sign * b1i, ti = sign * b1r;
		p_re[i + 1] = a1r + tr;
		p_im[i + 1] = a1i + ti;
		p_re[i + 3] = a1r - tr;
		p_im[i + 3] = a1i - ti;
	}
	for (int span = 8; span <= p_n; span <<= 1) {
		const int half = span >> 1;
		const int step = p_n / span;
		for (int start = 0; start < p_n; start += span) {
			for (int k = 0; k < half; k++) {
				const double wr = cos_t[k * step], wi = sign * sin_t[k * step];
				const int a = start + k;
				const int b = a + half;
				const double tr = p_re[b] * wr - p_im[b] * wi;
				const double ti = p_re[b] * wi + p_im[b] * wr;
				p_re[b] = p_re[a] - tr;
				p_im[b] = p_im[a] - ti;
				p_re[a] += tr;
				p_im[a] += ti;
			}
		}
	}
}

} // namespace

Error hex_fft2(double *p_re, double *p_im, int p_width, int p_height, bool p_inverse) {
	if (p_re == nullptr || p_im == nullptr || !is_pow2_dim(p_width) || !is_pow2_dim(p_height)) {
		return ERR_INVALID_PARAMETER;
	}
	FftPlan plan_w;
	FftPlan plan_h;
	if (build_plan(p_width, plan_w) != OK || build_plan(p_height, plan_h) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	for (int r = 0; r < p_height; r++) {
		fft_1d(p_re + static_cast<int64_t>(r) * p_width, p_im + static_cast<int64_t>(r) * p_width, p_width, plan_w, p_inverse);
	}
	Vector<double> col_re;
	Vector<double> col_im;
	if (col_re.resize(p_height) != OK || col_im.resize(p_height) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	double *cr = col_re.ptrw();
	double *ci = col_im.ptrw();
	for (int c = 0; c < p_width; c++) {
		for (int r = 0; r < p_height; r++) {
			cr[r] = p_re[static_cast<int64_t>(r) * p_width + c];
			ci[r] = p_im[static_cast<int64_t>(r) * p_width + c];
		}
		fft_1d(cr, ci, p_height, plan_h, p_inverse);
		for (int r = 0; r < p_height; r++) {
			p_re[static_cast<int64_t>(r) * p_width + c] = cr[r];
			p_im[static_cast<int64_t>(r) * p_width + c] = ci[r];
		}
	}
	if (p_inverse) {
		const int total = p_width * p_height;
		const double scale = 1.0 / static_cast<double>(total);
		for (int i = 0; i < total; i++) {
			p_re[i] *= scale;
			p_im[i] *= scale;
		}
	}
	return OK;
}

} // namespace GardenBaker
