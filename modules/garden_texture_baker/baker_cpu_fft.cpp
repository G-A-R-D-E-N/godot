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

#include "baker_cpu_fft_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace GardenBaker {

using namespace FftInternal;

namespace {

constexpr int kQuantHistBins = 2048;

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

Error finalize_raw_heights_cpu(const float *p_raw_heights, int p_w, int p_h, float p_slope_residual, float p_clip_tail, NormalHeightSolveOutput &r_out) {
	const int n = p_w * p_h;
	r_out.width = p_w;
	r_out.height = p_h;
	r_out.slope_residual = p_slope_residual;
	if (r_out.raw_heights.resize(n) != OK || r_out.normalized_heights.resize(n) != OK) {
		return ERR_OUT_OF_MEMORY;
	}

	if (n <= 0 || p_raw_heights == nullptr) {
		r_out.scale = 0.0f;
		r_out.reference_offset = 0.5f;
		return OK;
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
	return OK;
}

Error solve_normal_to_height_cpu(const NormalToHeightJob &p_job, NormalHeightSolveOutput &r_out) {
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

	const Error err = finalize_raw_heights_cpu(s.a_re.data(), w, h, residual, p_job.clip_tail, r_out);
	s.trim_if_oversized();
	return err;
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
