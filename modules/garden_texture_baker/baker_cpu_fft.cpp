/**************************************************************************/
/*  baker_cpu_fft.cpp                                                     */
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

#include "baker_cpu_fft.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define GARDEN_BAKER_HAS_SSE2 1
#include <emmintrin.h>
#else
#define GARDEN_BAKER_HAS_SSE2 0
#endif

namespace GardenBaker {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr float kMinNzF = 0.05f;
constexpr int kMaxFftLog2 = 11; // Supports up to 2048.
constexpr int kMaxFftSize = 1 << kMaxFftLog2;
constexpr int kQuantHistBins = 2048;
constexpr size_t kTlsMaxRetainedElems = 1024u * 1024u;

struct FftPlan1D {
	int n = 0;
	std::vector<uint16_t> bitrev;
	std::vector<float> tw_re_fwd;
	std::vector<float> tw_im_fwd;
	std::vector<float> tw_re_inv;
	std::vector<float> tw_im_inv;
};

struct FftTables {
	FftPlan1D plans[kMaxFftLog2 + 1];
	float u8_to_norm[256] = {};

	FftTables() {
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
};

const FftTables &get_fft_tables() {
	static const FftTables tables;
	return tables;
}

int pow2_log2(int p_n) {
	int lg = 0;
	while ((1 << lg) < p_n && lg < kMaxFftLog2) {
		lg++;
	}
	return lg;
}

int next_pow2_clamped(int p_val, int p_max_val) {
	int max_pow2 = 2;
	while ((max_pow2 << 1) <= p_max_val) {
		max_pow2 <<= 1;
	}
	int v = 2;
	while (v < p_val && v < max_pow2) {
		v <<= 1;
	}
	return std::min(v, max_pow2);
}

struct ThreadFftScratch {
	std::vector<float> a_re;
	std::vector<float> a_im;
	std::vector<float> b_re;
	std::vector<float> b_im;
	std::vector<float> row_p;
	std::vector<float> row_q0;
	std::vector<float> row_q_cur;
	std::vector<float> row_q_next;
	std::vector<float> fx_re;
	std::vector<float> fx_im;
	std::vector<float> fy_re;
	std::vector<float> fy_im;
	std::vector<float> fy_mag2;
	std::vector<float> keep_x;
	std::vector<float> keep_y;
	std::vector<float> bucket_lo;
	std::vector<float> bucket_hi;

	void ensure_grid(size_t p_n) {
		if (a_re.size() < p_n) {
			a_re.resize(p_n);
			a_im.resize(p_n);
			b_re.resize(p_n);
			b_im.resize(p_n);
		}
	}

	void trim_if_oversized() {
		if (a_re.capacity() > kTlsMaxRetainedElems) {
			std::vector<float>().swap(a_re);
			std::vector<float>().swap(a_im);
			std::vector<float>().swap(b_re);
			std::vector<float>().swap(b_im);
		}
		if (bucket_lo.capacity() > 65536u) {
			std::vector<float>().swap(bucket_lo);
		}
		if (bucket_hi.capacity() > 65536u) {
			std::vector<float>().swap(bucket_hi);
		}
	}
};

ThreadFftScratch &get_tls_scratch() {
	thread_local ThreadFftScratch scratch;
	return scratch;
}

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

void transpose_blocked_f32(const float *p_src, float *r_dst, int p_src_w, int p_src_h) {
#if GARDEN_BAKER_HAS_SSE2
	if ((p_src_w & 3) == 0 && (p_src_h & 3) == 0) {
		constexpr int kTile = 32;
		for (int y0 = 0; y0 < p_src_h; y0 += kTile) {
			const int y1 = std::min(y0 + kTile, p_src_h);
			for (int x0 = 0; x0 < p_src_w; x0 += kTile) {
				const int x1 = std::min(x0 + kTile, p_src_w);
				for (int y = y0; y < y1; y += 4) {
					for (int x = x0; x < x1; x += 4) {
						__m128 r0 = _mm_loadu_ps(p_src + static_cast<size_t>(y + 0) * static_cast<size_t>(p_src_w) + x);
						__m128 r1 = _mm_loadu_ps(p_src + static_cast<size_t>(y + 1) * static_cast<size_t>(p_src_w) + x);
						__m128 r2 = _mm_loadu_ps(p_src + static_cast<size_t>(y + 2) * static_cast<size_t>(p_src_w) + x);
						__m128 r3 = _mm_loadu_ps(p_src + static_cast<size_t>(y + 3) * static_cast<size_t>(p_src_w) + x);
						_MM_TRANSPOSE4_PS(r0, r1, r2, r3);
						_mm_storeu_ps(r_dst + static_cast<size_t>(x + 0) * static_cast<size_t>(p_src_h) + y, r0);
						_mm_storeu_ps(r_dst + static_cast<size_t>(x + 1) * static_cast<size_t>(p_src_h) + y, r1);
						_mm_storeu_ps(r_dst + static_cast<size_t>(x + 2) * static_cast<size_t>(p_src_h) + y, r2);
						_mm_storeu_ps(r_dst + static_cast<size_t>(x + 3) * static_cast<size_t>(p_src_h) + y, r3);
					}
				}
			}
		}
		return;
	}
#endif
	constexpr int kTile = 32;
	for (int y0 = 0; y0 < p_src_h; y0 += kTile) {
		const int y1 = std::min(y0 + kTile, p_src_h);
		for (int x0 = 0; x0 < p_src_w; x0 += kTile) {
			const int x1 = std::min(x0 + kTile, p_src_w);
			for (int y = y0; y < y1; y++) {
				const float *src_row = p_src + static_cast<size_t>(y) * static_cast<size_t>(p_src_w);
				for (int x = x0; x < x1; x++) {
					r_dst[static_cast<size_t>(x) * static_cast<size_t>(p_src_h) + static_cast<size_t>(y)] = src_row[x];
				}
			}
		}
	}
}

struct SlopeRowCtx {
	const uint8_t *src = nullptr;
	int64_t src_size = 0;
	int src_w = 0;
	int src_h = 0;
	int dst_w = 0;
	int dst_h = 0;
	int bpp = 4;
	int factor = 1;
	float y_sign = -1.0f;
	bool fast_direct = false;
};

void compute_slope_row(const SlopeRowCtx &p_ctx, int p_r, float *r_p, float *r_q) {
	const float *lut = get_fft_tables().u8_to_norm;
	if (p_ctx.fast_direct) {
		const uint8_t *row_px = p_ctx.src + static_cast<int64_t>(p_r) * static_cast<int64_t>(p_ctx.src_w) * static_cast<int64_t>(p_ctx.bpp);
		const int bpp = p_ctx.bpp;
		const float y_sign = p_ctx.y_sign;
		for (int c = 0; c < p_ctx.dst_w; c++) {
			const uint8_t *px = row_px + static_cast<int64_t>(c) * static_cast<int64_t>(bpp);
			const float nx = lut[px[0]];
			const float ny = lut[px[1]];
			const float nz2 = 1.0f - nx * nx - ny * ny;
			const float nz = nz2 > 0.0f ? std::sqrt(nz2) : 0.0f;
			if (nz > kMinNzF) {
				const float inv_nz = 1.0f / nz;
				r_p[c] = -nx * inv_nz;
				r_q[c] = y_sign * ny * inv_nz;
			} else {
				r_p[c] = 0.0f;
				r_q[c] = 0.0f;
			}
		}
		return;
	}

	const float inv_area = 1.0f / static_cast<float>(p_ctx.factor * p_ctx.factor);
	const int base_y = (p_r * p_ctx.src_h) / p_ctx.dst_h;
	for (int c = 0; c < p_ctx.dst_w; c++) {
		float sum_p = 0.0f;
		float sum_q = 0.0f;
		const int base_x = (c * p_ctx.src_w) / p_ctx.dst_w;
		for (int dy = 0; dy < p_ctx.factor; dy++) {
			const int64_t sy = std::min<int64_t>(int64_t(p_ctx.src_h) - 1, int64_t(base_y) + dy);
			for (int dx = 0; dx < p_ctx.factor; dx++) {
				const int64_t sx = std::min<int64_t>(int64_t(p_ctx.src_w) - 1, int64_t(base_x) + dx);
				const int64_t off = (sy * int64_t(p_ctx.src_w) + sx) * int64_t(p_ctx.bpp);
				if (off < 0 || off + 1 >= p_ctx.src_size) {
					continue;
				}
				const float nx = lut[p_ctx.src[off + 0]];
				const float ny = lut[p_ctx.src[off + 1]];
				const float nz2 = 1.0f - nx * nx - ny * ny;
				const float nz = nz2 > 0.0f ? std::sqrt(nz2) : 0.0f;
				if (nz > kMinNzF) {
					const float inv_nz = 1.0f / nz;
					sum_p += -nx * inv_nz;
					sum_q += p_ctx.y_sign * ny * inv_nz;
				}
			}
		}
		r_p[c] = sum_p * inv_area;
		r_q[c] = sum_q * inv_area;
	}
}

void build_staggered_slope_pair(const NormalToHeightJob &p_job, int p_w, int p_h, int p_factor, ThreadFftScratch &r_s) {
	const int bpp = std::max(2, p_job.bytes_per_pixel);
	const int64_t req_bytes = static_cast<int64_t>(p_job.width) * static_cast<int64_t>(p_job.height) * static_cast<int64_t>(bpp);
	const SlopeRowCtx ctx{
		p_job.normal_pixels.ptr(),
		p_job.normal_pixels.size(),
		p_job.width,
		p_job.height,
		p_w,
		p_h,
		bpp,
		p_factor,
		p_job.green_down ? -1.0f : 1.0f,
		p_factor == 1 && p_job.width == p_w && p_job.height == p_h && p_job.normal_pixels.size() >= req_bytes,
	};

	r_s.row_p.resize(static_cast<size_t>(p_w));
	r_s.row_q0.resize(static_cast<size_t>(p_w));
	r_s.row_q_cur.resize(static_cast<size_t>(p_w));
	r_s.row_q_next.resize(static_cast<size_t>(p_w));
	r_s.fx_re.resize(static_cast<size_t>(p_w)); // Reuse as p_next during slope pass.

	float *p_cur = r_s.row_p.data();
	float *p_next = r_s.fx_re.data();
	float *q0 = r_s.row_q0.data();
	float *q_cur = r_s.row_q_cur.data();
	float *q_next = r_s.row_q_next.data();

	compute_slope_row(ctx, 0, p_cur, q0);
	std::memcpy(q_cur, q0, static_cast<size_t>(p_w) * sizeof(float));

	float *z_re = r_s.a_re.data();
	float *z_im = r_s.a_im.data();

	for (int r = 0; r < p_h; r++) {
		const float *q_below = q0;
		if (r + 1 < p_h) {
			compute_slope_row(ctx, r + 1, p_next, q_next);
			q_below = q_next;
		}
		float *dst_re = z_re + static_cast<size_t>(r) * static_cast<size_t>(p_w);
		float *dst_im = z_im + static_cast<size_t>(r) * static_cast<size_t>(p_w);
		for (int c = 0; c < p_w - 1; c++) {
			dst_re[c] = 0.5f * (p_cur[c] + p_cur[c + 1]);
			dst_im[c] = 0.5f * (q_cur[c] + q_below[c]);
		}
		dst_re[p_w - 1] = 0.5f * (p_cur[p_w - 1] + p_cur[0]);
		dst_im[p_w - 1] = 0.5f * (q_cur[p_w - 1] + q_below[p_w - 1]);

		if (r + 1 < p_h) {
			std::swap(p_cur, p_next);
			std::swap(q_cur, q_next);
		}
	}
}

void prepare_poisson_axes(int p_w, int p_h, float p_low_cut_fraction, ThreadFftScratch &r_s) {
	r_s.fx_re.resize(static_cast<size_t>(p_w));
	r_s.fx_im.resize(static_cast<size_t>(p_w));
	r_s.fy_re.resize(static_cast<size_t>(p_h));
	r_s.fy_im.resize(static_cast<size_t>(p_h));
	r_s.fy_mag2.resize(static_cast<size_t>(p_h));
	r_s.keep_x.resize(static_cast<size_t>(p_w));
	r_s.keep_y.resize(static_cast<size_t>(p_h));

	const double d_inv = static_cast<double>(std::max(p_w, p_h));
	const double sigma_cells = p_low_cut_fraction > 0.0f ? static_cast<double>(p_low_cut_fraction) * d_inv : 0.0;
	const double two_pi_sq_sig2 = 2.0 * kPi * kPi * sigma_cells * sigma_cells;

	for (int kx = 0; kx < p_w; kx++) {
		const double ax = kTwoPi * static_cast<double>(kx) / static_cast<double>(p_w);
		r_s.fx_re[static_cast<size_t>(kx)] = static_cast<float>((std::cos(ax) - 1.0) * d_inv);
		r_s.fx_im[static_cast<size_t>(kx)] = static_cast<float>(std::sin(ax) * d_inv);
		const int kx_s = (kx <= p_w / 2) ? kx : (kx - p_w);
		const double fn = static_cast<double>(kx_s) / static_cast<double>(p_w);
		r_s.keep_x[static_cast<size_t>(kx)] = sigma_cells > 0.0 ? static_cast<float>(std::exp(-two_pi_sq_sig2 * fn * fn)) : 0.0f;
	}
	for (int ky = 0; ky < p_h; ky++) {
		const double ay = kTwoPi * static_cast<double>(ky) / static_cast<double>(p_h);
		const float fyr = static_cast<float>((std::cos(ay) - 1.0) * d_inv);
		const float fyi = static_cast<float>(std::sin(ay) * d_inv);
		r_s.fy_re[static_cast<size_t>(ky)] = fyr;
		r_s.fy_im[static_cast<size_t>(ky)] = fyi;
		r_s.fy_mag2[static_cast<size_t>(ky)] = fyr * fyr + fyi * fyi;
		const int ky_s = (ky <= p_h / 2) ? ky : (ky - p_h);
		const double fn = static_cast<double>(ky_s) / static_cast<double>(p_h);
		r_s.keep_y[static_cast<size_t>(ky)] = sigma_cells > 0.0 ? static_cast<float>(std::exp(-two_pi_sq_sig2 * fn * fn)) : 0.0f;
	}
}

struct PoissonRowArgs {
	int w = 0;
	int h = 0;
	int kx = 0;
	int kx_neg = 0;
	bool mirror_pair = false;
	bool has_low_cut = false;
	const ThreadFftScratch *s = nullptr;
	float *hf_re = nullptr;
	float *hf_im = nullptr;
};

void solve_poisson_column_kx(const PoissonRowArgs &p_a, double &r_missed, double &r_total) {
	const int h = p_a.h;
	const float fxr = p_a.s->fx_re[static_cast<size_t>(p_a.kx)];
	const float fxi = p_a.s->fx_im[static_cast<size_t>(p_a.kx)];
	const float fx_mag2 = fxr * fxr + fxi * fxi;
	const float exp_x = p_a.s->keep_x[static_cast<size_t>(p_a.kx)];
	const float *fy_re_arr = p_a.s->fy_re.data();
	const float *fy_im_arr = p_a.s->fy_im.data();
	const float *fy_mag2_arr = p_a.s->fy_mag2.data();
	const float *ky_keep = p_a.s->keep_y.data();

	const size_t off_k = static_cast<size_t>(p_a.kx) * static_cast<size_t>(h);
	const size_t off_m = static_cast<size_t>(p_a.kx_neg) * static_cast<size_t>(h);
	const float *zk_re = p_a.s->b_re.data() + off_k;
	const float *zk_im = p_a.s->b_im.data() + off_k;
	const float *zm_re = p_a.s->b_re.data() + off_m;
	const float *zm_im = p_a.s->b_im.data() + off_m;
	float *hk_re = p_a.hf_re + off_k;
	float *hk_im = p_a.hf_im + off_k;

	float row_missed = 0.0f;
	float row_total = 0.0f;
	for (int ky = 0; ky < h; ky++) {
		if (p_a.kx == 0 && ky == 0) {
			hk_re[0] = 0.0f;
			hk_im[0] = 0.0f;
			continue;
		}
		const int ky_neg = (ky == 0) ? 0 : (h - ky);
		const float zkr = zk_re[ky];
		const float zki = zk_im[ky];
		const float zmr = zm_re[ky_neg];
		const float zmi = -zm_im[ky_neg];

		const float gxr = 0.5f * (zkr + zmr);
		const float gxi = 0.5f * (zki + zmi);
		const float gyr = 0.5f * (zki - zmi);
		const float gyi = -0.5f * (zkr - zmr);

		const float denom = fx_mag2 + fy_mag2_arr[ky];
		if (denom <= 1e-18f) {
			hk_re[ky] = 0.0f;
			hk_im[ky] = 0.0f;
			continue;
		}

		const float fyr = fy_re_arr[ky];
		const float fyi = fy_im_arr[ky];
		const float inv_denom = 1.0f / denom;
		const float hr = ((fxr * gxr + fxi * gxi) + (fyr * gyr + fyi * gyi)) * inv_denom;
		const float hi = ((fxr * gxi - fxi * gxr) + (fyr * gyi - fyi * gyr)) * inv_denom;

		const float rxr = (fxr * hr - fxi * hi) - gxr;
		const float rxi = (fxr * hi + fxi * hr) - gxi;
		const float ryr = (fyr * hr - fyi * hi) - gyr;
		const float ryi = (fyr * hi + fyi * hr) - gyi;
		row_missed += rxr * rxr + rxi * rxi + ryr * ryr + ryi * ryi;
		row_total += gxr * gxr + gxi * gxi + gyr * gyr + gyi * gyi;

		const float keep = p_a.has_low_cut ? (1.0f - exp_x * ky_keep[ky]) : 1.0f;
		hk_re[ky] = hr * keep;
		hk_im[ky] = hi * keep;
	}
	const double weight = p_a.mirror_pair ? 2.0 : 1.0;
	r_missed += static_cast<double>(row_missed) * weight;
	r_total += static_cast<double>(row_total) * weight;
}

// Solves Poisson spectrum directly in transposed (kx, ky) layout exploiting Hermitian symmetry.
// Reads from (b_re, b_im) and writes H_freq into (a_re, a_im).
double solve_poisson_spectrum_transposed(int p_w, int p_h, float p_low_cut_fraction, ThreadFftScratch &r_s) {
	prepare_poisson_axes(p_w, p_h, p_low_cut_fraction, r_s);

	double missed_energy = 0.0;
	double total_energy = 0.0;
	const int half_w = p_w >> 1;
	const bool has_low_cut = p_low_cut_fraction > 0.0f;

	for (int kx = 0; kx <= half_w; kx++) {
		const bool is_mirror = (kx > 0 && kx < half_w);
		const int kx_neg = (kx == 0) ? 0 : (p_w - kx);
		const PoissonRowArgs args{ p_w, p_h, kx, kx_neg, is_mirror, has_low_cut, &r_s, r_s.a_re.data(), r_s.a_im.data() };
		solve_poisson_column_kx(args, missed_energy, total_energy);
	}

	return total_energy > 1e-18 ? std::sqrt(missed_energy / total_energy) : 0.0;
}

inline int quant_bin_f32(float p_val, float p_min_v, float p_inv_span) {
	const int b = static_cast<int>((p_val - p_min_v) * p_inv_span);
	return b < 0 ? 0 : (b >= kQuantHistBins ? (kQuantHistBins - 1) : b);
}

struct QuantileRange {
	double low = 0.0;
	double high = 0.0;
};

QuantileRange find_exact_quantiles_f32(const float *p_vals, int p_n, float p_min_v, float p_max_v, float p_clip_tail, ThreadFftScratch &r_s) {
	QuantileRange range;
	if (p_n <= 0 || p_max_v <= p_min_v || !(p_clip_tail > 0.0f && p_clip_tail < 0.5f)) {
		range.low = static_cast<double>(p_min_v);
		range.high = static_cast<double>(p_max_v);
		return range;
	}

	const int lo_idx = std::max(0, std::min(p_n - 1, static_cast<int>(std::floor(static_cast<double>(p_clip_tail) * (p_n - 1)))));
	const int hi_idx = std::max(lo_idx, std::min(p_n - 1, static_cast<int>(std::ceil((1.0 - static_cast<double>(p_clip_tail)) * (p_n - 1)))));

	std::array<uint32_t, kQuantHistBins> hist{};
	const float inv_span = static_cast<float>(kQuantHistBins - 1) / (p_max_v - p_min_v);
	for (int i = 0; i < p_n; i++) {
		hist[static_cast<size_t>(quant_bin_f32(p_vals[i], p_min_v, inv_span))]++;
	}

	int b_lo = 0;
	int b_hi = 0;
	int before_lo = 0;
	int before_hi = 0;
	int acc = 0;
	bool found_lo = false;
	for (int b = 0; b < kQuantHistBins; b++) {
		const int cnt = static_cast<int>(hist[static_cast<size_t>(b)]);
		if (!found_lo && acc + cnt > lo_idx) {
			b_lo = b;
			before_lo = acc;
			found_lo = true;
		}
		if (acc + cnt > hi_idx) {
			b_hi = b;
			before_hi = acc;
			break;
		}
		acc += cnt;
	}

	r_s.bucket_lo.clear();
	r_s.bucket_hi.clear();
	r_s.bucket_lo.reserve(hist[static_cast<size_t>(b_lo)]);
	if (b_hi != b_lo) {
		r_s.bucket_hi.reserve(hist[static_cast<size_t>(b_hi)]);
	}
	for (int i = 0; i < p_n; i++) {
		const float v = p_vals[i];
		const int b = quant_bin_f32(v, p_min_v, inv_span);
		if (b == b_lo) {
			r_s.bucket_lo.push_back(v);
		} else if (b == b_hi) {
			r_s.bucket_hi.push_back(v);
		}
	}

	const int local_lo = lo_idx - before_lo;
	std::nth_element(r_s.bucket_lo.begin(), r_s.bucket_lo.begin() + local_lo, r_s.bucket_lo.end());
	range.low = static_cast<double>(r_s.bucket_lo[static_cast<size_t>(local_lo)]);

	if (b_hi == b_lo) {
		const int local_hi = hi_idx - before_lo;
		std::nth_element(r_s.bucket_lo.begin() + local_lo, r_s.bucket_lo.begin() + local_hi, r_s.bucket_lo.end());
		range.high = static_cast<double>(r_s.bucket_lo[static_cast<size_t>(local_hi)]);
	} else {
		const int local_hi = hi_idx - before_hi;
		std::nth_element(r_s.bucket_hi.begin(), r_s.bucket_hi.begin() + local_hi, r_s.bucket_hi.end());
		range.high = static_cast<double>(r_s.bucket_hi[static_cast<size_t>(local_hi)]);
	}
	return range;
}

} // namespace

void compute_normal_height_dims(int p_src_w, int p_src_h, int p_max_side, int &r_w, int &r_h, int &r_factor) {
	const int src_w = std::max(1, p_src_w);
	const int src_h = std::max(1, p_src_h);
	const int max_side = std::max(2, std::min(p_max_side > 0 ? p_max_side : 1024, kMaxFftSize));
	r_factor = std::min(std::max(1, std::max(src_w, src_h) / max_side), std::min(src_w, src_h));
	r_w = next_pow2_clamped(std::max(1, src_w / r_factor), max_side);
	r_h = next_pow2_clamped(std::max(1, src_h / r_factor), max_side);
}

void finalize_raw_heights_cpu(const float *p_raw_heights, int p_w, int p_h, float p_slope_residual, float p_clip_tail, NormalHeightSolveOutput &r_out) {
	const int n = p_w * p_h;
	r_out.width = p_w;
	r_out.height = p_h;
	r_out.slope_residual = p_slope_residual;
	r_out.raw_heights.resize(n);
	r_out.normalized_heights.resize(n);

	if (n <= 0 || p_raw_heights == nullptr) {
		r_out.scale = 0.0f;
		r_out.reference_offset = 0.5f;
		return;
	}

	double sum = 0.0;
	for (int i = 0; i < n; i++) {
		sum += static_cast<double>(p_raw_heights[i]);
	}
	const float mean_f = static_cast<float>(sum / static_cast<double>(n));

	float *raw_ptr = r_out.raw_heights.ptrw();
	float min_v = p_raw_heights[0] - mean_f;
	float max_v = min_v;
	raw_ptr[0] = min_v;
	for (int i = 1; i < n; i++) {
		const float c = p_raw_heights[i] - mean_f;
		raw_ptr[i] = c;
		min_v = std::min(min_v, c);
		max_v = std::max(max_v, c);
	}

	ThreadFftScratch &s = get_tls_scratch();
	const QuantileRange range = find_exact_quantiles_f32(raw_ptr, n, min_v, max_v, p_clip_tail, s);
	const double low = range.low;
	const double high = range.high;

	const double scale = high - low;
	r_out.scale = static_cast<float>(scale);
	r_out.reference_offset = (scale > 0.0) ? static_cast<float>((high + low) * 0.5) : 0.5f;

	float *norm_ptr = r_out.normalized_heights.ptrw();
	if (scale > 0.0) {
		const float lo_f = static_cast<float>(low);
		const float inv_scale_f = static_cast<float>(1.0 / scale);
		for (int i = 0; i < n; i++) {
			const float t = (raw_ptr[i] - lo_f) * inv_scale_f;
			norm_ptr[i] = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
		}
	} else {
		std::memset(norm_ptr, 0, static_cast<size_t>(n) * sizeof(float));
	}
}

void solve_normal_to_height_cpu(const NormalToHeightJob &p_job, NormalHeightSolveOutput &r_out) {
	int w = 0;
	int h = 0;
	int factor = 1;
	compute_normal_height_dims(p_job.width, p_job.height, p_job.max_side, w, h, factor);

	const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
	ThreadFftScratch &s = get_tls_scratch();
	s.ensure_grid(n);

	build_staggered_slope_pair(p_job, w, h, factor, s);

	const FftTables &tables = get_fft_tables();
	const FftPlan1D &plan_w = tables.plans[pow2_log2(w)];
	const FftPlan1D &plan_h = tables.plans[pow2_log2(h)];

	// Forward 2D FFT -> transposed (kx, ky) in (b_re, b_im).
	for (int y = 0; y < h; y++) {
		const size_t off = static_cast<size_t>(y) * static_cast<size_t>(w);
		fft_1d_row_f32(s.a_re.data() + off, s.a_im.data() + off, s.a_re.data() + off, s.a_im.data() + off, plan_w, false, 1.0f);
	}
	transpose_blocked_f32(s.a_re.data(), s.b_re.data(), w, h);
	transpose_blocked_f32(s.a_im.data(), s.b_im.data(), w, h);
	for (int x = 0; x < w; x++) {
		const size_t off = static_cast<size_t>(x) * static_cast<size_t>(h);
		fft_1d_row_f32(s.b_re.data() + off, s.b_im.data() + off, s.b_re.data() + off, s.b_im.data() + off, plan_h, false, 1.0f);
	}

	// Solve Poisson spectrum directly in transposed (kx, ky): reads b, writes a.
	const float residual = static_cast<float>(solve_poisson_spectrum_transposed(w, h, p_job.low_cut_fraction, s));

	// Inverse 2D FFT from Hermitian half-plane transposed (kx, ky) in a -> spatial real heights in a_re.
	// F(w - kx, y) = conj(F(kx, y)), so only kx = 0..w/2 need 1D IFFTs along ky.
	const int half_w = w >> 1;
	for (int x = 0; x <= half_w; x++) {
		const size_t off = static_cast<size_t>(x) * static_cast<size_t>(h);
		fft_1d_row_f32(s.a_re.data() + off, s.a_im.data() + off, s.a_re.data() + off, s.a_im.data() + off, plan_h, true, 1.0f);
		if (x > 0 && x < half_w) {
			const size_t off_m = static_cast<size_t>(w - x) * static_cast<size_t>(h);
			std::memcpy(s.a_re.data() + off_m, s.a_re.data() + off, static_cast<size_t>(h) * sizeof(float));
			const float *src_im = s.a_im.data() + off;
			float *dst_im = s.a_im.data() + off_m;
			for (int y = 0; y < h; y++) {
				dst_im[y] = -src_im[y];
			}
		}
	}
	transpose_blocked_f32(s.a_re.data(), s.b_re.data(), h, w);
	transpose_blocked_f32(s.a_im.data(), s.b_im.data(), h, w);

	// Pack pairs of Hermitian rows (y, y+1) into one complex 1D IFFT: C = F_y + i * F_{y+1}.
	const float inv_n = 1.0f / static_cast<float>(n);
	alignas(32) float pair_re[kMaxFftSize];
	alignas(32) float pair_im[kMaxFftSize];
	for (int y = 0; y < h; y += 2) {
		const size_t off0 = static_cast<size_t>(y) * static_cast<size_t>(w);
		const size_t off1 = off0 + static_cast<size_t>(w);
		const float *r0 = s.b_re.data() + off0;
		const float *i0 = s.b_im.data() + off0;
		const float *r1 = s.b_re.data() + off1;
		const float *i1 = s.b_im.data() + off1;
		for (int x = 0; x < w; x++) {
			pair_re[x] = r0[x] - i1[x];
			pair_im[x] = i0[x] + r1[x];
		}
		fft_1d_row_f32(pair_re, pair_im, s.a_re.data() + off0, s.a_re.data() + off1, plan_w, true, inv_n);
	}

	finalize_raw_heights_cpu(s.a_re.data(), w, h, residual, p_job.clip_tail, r_out);
	s.trim_if_oversized();
}

void encode_heights_to_r16(const Vector<float> &p_norm_heights, Vector<uint8_t> &r_out) {
	const int64_t n = p_norm_heights.size();
	r_out.resize(n * 2);
	uint8_t *dst = r_out.ptrw();
	const float *src = p_norm_heights.ptr();
	for (int64_t i = 0; i < n; i++) {
		const float c = src[i] < 0.0f ? 0.0f : (src[i] > 1.0f ? 1.0f : src[i]);
		const uint16_t u16 = static_cast<uint16_t>(std::floor(c * 65535.0f + 0.5f));
		dst[i * 2 + 0] = static_cast<uint8_t>(u16 & 0xFFu);
		dst[i * 2 + 1] = static_cast<uint8_t>((u16 >> 8) & 0xFFu);
	}
}

void encode_heights_to_r32f(const Vector<float> &p_raw_heights, Vector<uint8_t> &r_out) {
	const int64_t n = p_raw_heights.size();
	r_out.resize(n * 4);
	if (n > 0) {
		std::memcpy(r_out.ptrw(), p_raw_heights.ptr(), static_cast<size_t>(n) * sizeof(float));
	}
}

} // namespace GardenBaker
