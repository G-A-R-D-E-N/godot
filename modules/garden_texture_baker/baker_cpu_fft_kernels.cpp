/**************************************************************************/
/*  baker_cpu_fft_kernels.cpp                                             */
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

#include "baker_cpu_fft_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace GardenBaker {
namespace FftInternal {

FftTables::FftTables() {
	for (int i = 0; i < 256; i++) {
		u8_to_norm[i] = static_cast<float>((static_cast<double>(i) / 255.0) * 2.0 - 1.0);
	}
	for (int lg = 1; lg <= kMaxFftLog2; lg++) {
		FftPlan1D &p = plans[lg];
		const int n = 1 << lg;
		p.n = n;
		p.bitrev.resize(static_cast<size_t>(n));
		for (int i = 0; i < n; i++) {
			int rev = 0;
			int x = i;
			for (int b = 0; b < lg; b++) {
				rev = (rev << 1) | (x & 1);
				x >>= 1;
			}
			p.bitrev[static_cast<size_t>(i)] = static_cast<uint16_t>(rev);
		}
		p.tw_re_fwd.resize(static_cast<size_t>(n));
		p.tw_im_fwd.resize(static_cast<size_t>(n));
		p.tw_re_inv.resize(static_cast<size_t>(n));
		p.tw_im_inv.resize(static_cast<size_t>(n));
		for (int half = 1; half < n; half <<= 1) {
			const double step = kTwoPi / static_cast<double>(half << 1);
			for (int j = 0; j < half; j++) {
				const double ang = step * static_cast<double>(j);
				const float c = static_cast<float>(std::cos(ang));
				const float s = static_cast<float>(std::sin(ang));
				const size_t idx = static_cast<size_t>(half + j);
				p.tw_re_fwd[idx] = c;
				p.tw_im_fwd[idx] = -s;
				p.tw_re_inv[idx] = c;
				p.tw_im_inv[idx] = s;
			}
		}
	}
}

const FftTables &get_fft_tables() {
	static const FftTables tables;
	return tables;
}

ThreadFftScratch &get_tls_scratch() {
	thread_local ThreadFftScratch scratch;
	return scratch;
}

namespace {

struct Radix4Twiddles {
	const float *w1_re;
	const float *w1_im;
	const float *w2_re;
	const float *w2_im;
};

inline void fft_radix4_stage(float *p_re, float *p_im, int p_n, int p_h1, const Radix4Twiddles &p_tw, bool p_inverse) {
	const float *tw1_re = p_tw.w1_re;
	const float *tw1_im = p_tw.w1_im;
	const float *tw2_re = p_tw.w2_re;
	const float *tw2_im = p_tw.w2_im;
	const int h2 = p_h1 << 1;
	const int h3 = h2 + p_h1;
	const int len4 = p_h1 << 2;
#if GARDEN_BAKER_HAS_SSE2
	const __m128 neg_zero = _mm_set1_ps(-0.0f);
	for (int i = 0; i < p_n; i += len4) {
		float *r0 = p_re + i;
		float *i0 = p_im + i;
		for (int j = 0; j < p_h1; j += 4) {
			const __m128 w1r = _mm_loadu_ps(tw1_re + j);
			const __m128 w1i = _mm_loadu_ps(tw1_im + j);
			const __m128 w2r = _mm_loadu_ps(tw2_re + j);
			const __m128 w2i = _mm_loadu_ps(tw2_im + j);

			const __m128 x0r = _mm_loadu_ps(r0 + j);
			const __m128 x0i = _mm_loadu_ps(i0 + j);
			const __m128 x1r = _mm_loadu_ps(r0 + j + p_h1);
			const __m128 x1i = _mm_loadu_ps(i0 + j + p_h1);
			const __m128 x2r = _mm_loadu_ps(r0 + j + h2);
			const __m128 x2i = _mm_loadu_ps(i0 + j + h2);
			const __m128 x3r = _mm_loadu_ps(r0 + j + h3);
			const __m128 x3i = _mm_loadu_ps(i0 + j + h3);

			const __m128 t1r = _mm_sub_ps(_mm_mul_ps(x1r, w1r), _mm_mul_ps(x1i, w1i));
			const __m128 t1i = _mm_add_ps(_mm_mul_ps(x1r, w1i), _mm_mul_ps(x1i, w1r));
			const __m128 t3r = _mm_sub_ps(_mm_mul_ps(x3r, w1r), _mm_mul_ps(x3i, w1i));
			const __m128 t3i = _mm_add_ps(_mm_mul_ps(x3r, w1i), _mm_mul_ps(x3i, w1r));

			const __m128 a0r = _mm_add_ps(x0r, t1r);
			const __m128 a0i = _mm_add_ps(x0i, t1i);
			const __m128 a1r = _mm_sub_ps(x0r, t1r);
			const __m128 a1i = _mm_sub_ps(x0i, t1i);
			const __m128 a2r = _mm_add_ps(x2r, t3r);
			const __m128 a2i = _mm_add_ps(x2i, t3i);
			const __m128 a3r = _mm_sub_ps(x2r, t3r);
			const __m128 a3i = _mm_sub_ps(x2i, t3i);

			const __m128 u2r = _mm_sub_ps(_mm_mul_ps(a2r, w2r), _mm_mul_ps(a2i, w2i));
			const __m128 u2i = _mm_add_ps(_mm_mul_ps(a2r, w2i), _mm_mul_ps(a2i, w2r));
			const __m128 v3r = _mm_sub_ps(_mm_mul_ps(a3r, w2r), _mm_mul_ps(a3i, w2i));
			const __m128 v3i = _mm_add_ps(_mm_mul_ps(a3r, w2i), _mm_mul_ps(a3i, w2r));

			const __m128 u3r = p_inverse ? _mm_xor_ps(v3i, neg_zero) : v3i;
			const __m128 u3i = p_inverse ? v3r : _mm_xor_ps(v3r, neg_zero);

			_mm_storeu_ps(r0 + j, _mm_add_ps(a0r, u2r));
			_mm_storeu_ps(i0 + j, _mm_add_ps(a0i, u2i));
			_mm_storeu_ps(r0 + j + h2, _mm_sub_ps(a0r, u2r));
			_mm_storeu_ps(i0 + j + h2, _mm_sub_ps(a0i, u2i));
			_mm_storeu_ps(r0 + j + p_h1, _mm_add_ps(a1r, u3r));
			_mm_storeu_ps(i0 + j + p_h1, _mm_add_ps(a1i, u3i));
			_mm_storeu_ps(r0 + j + h3, _mm_sub_ps(a1r, u3r));
			_mm_storeu_ps(i0 + j + h3, _mm_sub_ps(a1i, u3i));
		}
	}
#else
	const float s = p_inverse ? 1.0f : -1.0f;
	for (int i = 0; i < p_n; i += len4) {
		for (int j = 0; j < p_h1; j++) {
			const float w1r = tw1_re[j];
			const float w1i = tw1_im[j];
			const float w2r = tw2_re[j];
			const float w2i = tw2_im[j];

			const float x0r = p_re[i + j];
			const float x0i = p_im[i + j];
			const float x1r = p_re[i + j + p_h1];
			const float x1i = p_im[i + j + p_h1];
			const float x2r = p_re[i + j + h2];
			const float x2i = p_im[i + j + h2];
			const float x3r = p_re[i + j + h3];
			const float x3i = p_im[i + j + h3];

			const float t1r = x1r * w1r - x1i * w1i;
			const float t1i = x1r * w1i + x1i * w1r;
			const float t3r = x3r * w1r - x3i * w1i;
			const float t3i = x3r * w1i + x3i * w1r;

			const float a0r = x0r + t1r;
			const float a0i = x0i + t1i;
			const float a1r = x0r - t1r;
			const float a1i = x0i - t1i;
			const float a2r = x2r + t3r;
			const float a2i = x2i + t3i;
			const float a3r = x2r - t3r;
			const float a3i = x2i - t3i;

			const float u2r = a2r * w2r - a2i * w2i;
			const float u2i = a2r * w2i + a2i * w2r;
			const float v3r = a3r * w2r - a3i * w2i;
			const float v3i = a3r * w2i + a3i * w2r;
			const float u3r = -s * v3i;
			const float u3i = s * v3r;

			p_re[i + j] = a0r + u2r;
			p_im[i + j] = a0i + u2i;
			p_re[i + j + h2] = a0r - u2r;
			p_im[i + j + h2] = a0i - u2i;
			p_re[i + j + p_h1] = a1r + u3r;
			p_im[i + j + p_h1] = a1i + u3i;
			p_re[i + j + h3] = a1r - u3r;
			p_im[i + j + h3] = a1i - u3i;
		}
	}
#endif
}

void fft_radix2_stage(float *p_re, float *p_im, int p_n, int p_half, const float *p_tw_re, const float *p_tw_im) {
	const int len = p_half << 1;
#if GARDEN_BAKER_HAS_SSE2
	if (p_half >= 4) {
		for (int i = 0; i < p_n; i += len) {
			float *ur = p_re + i;
			float *ui = p_im + i;
			float *vr = ur + p_half;
			float *vi = ui + p_half;
			for (int j = 0; j < p_half; j += 4) {
				const __m128 wr = _mm_loadu_ps(p_tw_re + j);
				const __m128 wi = _mm_loadu_ps(p_tw_im + j);
				const __m128 ar = _mm_loadu_ps(ur + j);
				const __m128 ai = _mm_loadu_ps(ui + j);
				const __m128 br = _mm_loadu_ps(vr + j);
				const __m128 bi = _mm_loadu_ps(vi + j);
				const __m128 tr = _mm_sub_ps(_mm_mul_ps(br, wr), _mm_mul_ps(bi, wi));
				const __m128 ti = _mm_add_ps(_mm_mul_ps(br, wi), _mm_mul_ps(bi, wr));
				_mm_storeu_ps(ur + j, _mm_add_ps(ar, tr));
				_mm_storeu_ps(ui + j, _mm_add_ps(ai, ti));
				_mm_storeu_ps(vr + j, _mm_sub_ps(ar, tr));
				_mm_storeu_ps(vi + j, _mm_sub_ps(ai, ti));
			}
		}
		return;
	}
#endif
	for (int i = 0; i < p_n; i += len) {
		for (int j = 0; j < p_half; j++) {
			const float wr = p_tw_re[j];
			const float wi = p_tw_im[j];
			const float ar = p_re[i + j];
			const float ai = p_im[i + j];
			const float br = p_re[i + j + p_half];
			const float bi = p_im[i + j + p_half];
			const float tr = br * wr - bi * wi;
			const float ti = br * wi + bi * wr;
			p_re[i + j] = ar + tr;
			p_im[i + j] = ai + ti;
			p_re[i + j + p_half] = ar - tr;
			p_im[i + j + p_half] = ai - ti;
		}
	}
}

} // namespace

void fft_1d_row_f32(const float *p_in_re, const float *p_in_im, float *r_out_re, float *r_out_im,
		const FftPlan1D &p_plan, bool p_inverse, float p_out_scale) {
	const int n = p_plan.n;
	alignas(32) float lr[kMaxFftSize];
	alignas(32) float li[kMaxFftSize];
	const uint16_t *bitrev = p_plan.bitrev.data();

	for (int i = 0; i < n; i++) {
		const int r = static_cast<int>(bitrev[i]);
		lr[i] = p_in_re[r];
		li[i] = p_in_im[r];
	}

	// Stage len=2 (half=1): twiddle is (1, 0), zero multiplications.
	for (int i = 0; i < n; i += 2) {
		const float ar = lr[i];
		const float ai = li[i];
		const float br = lr[i + 1];
		const float bi = li[i + 1];
		lr[i] = ar + br;
		li[i] = ai + bi;
		lr[i + 1] = ar - br;
		li[i + 1] = ai - bi;
	}

	// Stage len=4 (half=2): twiddles are (1, 0) and (0, +-1), zero multiplications.
	if (n >= 4) {
		const float s = p_inverse ? 1.0f : -1.0f;
		for (int i = 0; i < n; i += 4) {
			const float a0r = lr[i];
			const float a0i = li[i];
			const float b0r = lr[i + 2];
			const float b0i = li[i + 2];
			lr[i] = a0r + b0r;
			li[i] = a0i + b0i;
			lr[i + 2] = a0r - b0r;
			li[i + 2] = a0i - b0i;

			const float a1r = lr[i + 1];
			const float a1i = li[i + 1];
			const float b1r = lr[i + 3];
			const float b1i = li[i + 3];
			const float tr = -s * b1i;
			const float ti = s * b1r;
			lr[i + 1] = a1r + tr;
			li[i + 1] = a1i + ti;
			lr[i + 3] = a1r - tr;
			li[i + 3] = a1i - ti;
		}
	}

	const float *tw_re_all = p_inverse ? p_plan.tw_re_inv.data() : p_plan.tw_re_fwd.data();
	const float *tw_im_all = p_inverse ? p_plan.tw_im_inv.data() : p_plan.tw_im_fwd.data();
	int half = 4;
	while ((half << 2) <= n) {
		const Radix4Twiddles tw{ tw_re_all + half, tw_im_all + half, tw_re_all + (half << 1), tw_im_all + (half << 1) };
		fft_radix4_stage(lr, li, n, half, tw, p_inverse);
		half <<= 2;
	}
	if (half < n) {
		fft_radix2_stage(lr, li, n, half, tw_re_all + half, tw_im_all + half);
	}

	if (p_out_scale == 1.0f) {
		std::memcpy(r_out_re, lr, static_cast<size_t>(n) * sizeof(float));
		if (r_out_im != nullptr) {
			std::memcpy(r_out_im, li, static_cast<size_t>(n) * sizeof(float));
		}
		return;
	}
#if GARDEN_BAKER_HAS_SSE2
	if ((n & 3) == 0) {
		const __m128 sc = _mm_set1_ps(p_out_scale);
		for (int i = 0; i < n; i += 4) {
			_mm_storeu_ps(r_out_re + i, _mm_mul_ps(_mm_load_ps(lr + i), sc));
		}
		if (r_out_im != nullptr) {
			for (int i = 0; i < n; i += 4) {
				_mm_storeu_ps(r_out_im + i, _mm_mul_ps(_mm_load_ps(li + i), sc));
			}
		}
		return;
	}
#endif
	for (int i = 0; i < n; i++) {
		r_out_re[i] = lr[i] * p_out_scale;
	}
	if (r_out_im != nullptr) {
		for (int i = 0; i < n; i++) {
			r_out_im[i] = li[i] * p_out_scale;
		}
	}
}

namespace {

struct TransposeTile {
	int src_w = 0;
	int src_h = 0;
	int x0 = 0;
	int x1 = 0;
	int y0 = 0;
	int y1 = 0;
};

#if GARDEN_BAKER_HAS_SSE2
void transpose_tile_sse(const float *p_src, float *r_dst, const TransposeTile &p_t) {
	for (int y = p_t.y0; y < p_t.y1; y += 4) {
		for (int x = p_t.x0; x < p_t.x1; x += 4) {
			__m128 r0 = _mm_loadu_ps(p_src + static_cast<size_t>(y + 0) * static_cast<size_t>(p_t.src_w) + x);
			__m128 r1 = _mm_loadu_ps(p_src + static_cast<size_t>(y + 1) * static_cast<size_t>(p_t.src_w) + x);
			__m128 r2 = _mm_loadu_ps(p_src + static_cast<size_t>(y + 2) * static_cast<size_t>(p_t.src_w) + x);
			__m128 r3 = _mm_loadu_ps(p_src + static_cast<size_t>(y + 3) * static_cast<size_t>(p_t.src_w) + x);
			_MM_TRANSPOSE4_PS(r0, r1, r2, r3);
			_mm_storeu_ps(r_dst + static_cast<size_t>(x + 0) * static_cast<size_t>(p_t.src_h) + y, r0);
			_mm_storeu_ps(r_dst + static_cast<size_t>(x + 1) * static_cast<size_t>(p_t.src_h) + y, r1);
			_mm_storeu_ps(r_dst + static_cast<size_t>(x + 2) * static_cast<size_t>(p_t.src_h) + y, r2);
			_mm_storeu_ps(r_dst + static_cast<size_t>(x + 3) * static_cast<size_t>(p_t.src_h) + y, r3);
		}
	}
}
#endif

void transpose_tile_scalar(const float *p_src, float *r_dst, const TransposeTile &p_t) {
	for (int y = p_t.y0; y < p_t.y1; y++) {
		const float *src_row = p_src + static_cast<size_t>(y) * static_cast<size_t>(p_t.src_w);
		for (int x = p_t.x0; x < p_t.x1; x++) {
			r_dst[static_cast<size_t>(x) * static_cast<size_t>(p_t.src_h) + static_cast<size_t>(y)] = src_row[x];
		}
	}
}

} // namespace

void transpose_blocked_f32(const float *p_src, float *r_dst, int p_src_w, int p_src_h) {
	constexpr int kTile = 32;
#if GARDEN_BAKER_HAS_SSE2
	if ((p_src_w & 3) == 0 && (p_src_h & 3) == 0) {
		for (int y0 = 0; y0 < p_src_h; y0 += kTile) {
			const int y1 = std::min(y0 + kTile, p_src_h);
			for (int x0 = 0; x0 < p_src_w; x0 += kTile) {
				const int x1 = std::min(x0 + kTile, p_src_w);
				transpose_tile_sse(p_src, r_dst, TransposeTile{ p_src_w, p_src_h, x0, x1, y0, y1 });
			}
		}
		return;
	}
#endif
	for (int y0 = 0; y0 < p_src_h; y0 += kTile) {
		const int y1 = std::min(y0 + kTile, p_src_h);
		for (int x0 = 0; x0 < p_src_w; x0 += kTile) {
			const int x1 = std::min(x0 + kTile, p_src_w);
			transpose_tile_scalar(p_src, r_dst, TransposeTile{ p_src_w, p_src_h, x0, x1, y0, y1 });
		}
	}
}

} // namespace FftInternal
} // namespace GardenBaker
