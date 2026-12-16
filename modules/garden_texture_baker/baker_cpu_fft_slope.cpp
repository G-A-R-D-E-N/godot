/**************************************************************************/
/*  baker_cpu_fft_slope.cpp                                               */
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

namespace {

constexpr float kMinNzF = 0.05f;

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

inline void slope_row_direct(const SlopeRowCtx &p_ctx, const float *p_lut, int p_r, float *r_p, float *r_q) {
	const uint8_t *row_px = p_ctx.src + static_cast<int64_t>(p_r) * static_cast<int64_t>(p_ctx.src_w) * static_cast<int64_t>(p_ctx.bpp);
	const int bpp = p_ctx.bpp;
	const float y_sign = p_ctx.y_sign;
	for (int c = 0; c < p_ctx.dst_w; c++) {
		const uint8_t *px = row_px + static_cast<int64_t>(c) * static_cast<int64_t>(bpp);
		const float nx = p_lut[px[0]];
		const float ny = p_lut[px[1]];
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
}

inline void accumulate_box_sample(const SlopeRowCtx &p_ctx, const float *p_lut, int64_t p_sy, int64_t p_sx, float &r_sum_p, float &r_sum_q) {
	const int64_t off = (p_sy * int64_t(p_ctx.src_w) + p_sx) * int64_t(p_ctx.bpp);
	if (off < 0 || off + 1 >= p_ctx.src_size) {
		return;
	}
	const float nx = p_lut[p_ctx.src[off + 0]];
	const float ny = p_lut[p_ctx.src[off + 1]];
	const float nz2 = 1.0f - nx * nx - ny * ny;
	const float nz = nz2 > 0.0f ? std::sqrt(nz2) : 0.0f;
	if (nz > kMinNzF) {
		const float inv_nz = 1.0f / nz;
		r_sum_p += -nx * inv_nz;
		r_sum_q += p_ctx.y_sign * ny * inv_nz;
	}
}

inline void accumulate_box_pixel(const SlopeRowCtx &p_ctx, const float *p_lut, int p_base_y, int p_base_x, float &r_sum_p, float &r_sum_q) {
	for (int dy = 0; dy < p_ctx.factor; dy++) {
		const int64_t sy = std::min<int64_t>(int64_t(p_ctx.src_h) - 1, int64_t(p_base_y) + dy);
		for (int dx = 0; dx < p_ctx.factor; dx++) {
			const int64_t sx = std::min<int64_t>(int64_t(p_ctx.src_w) - 1, int64_t(p_base_x) + dx);
			accumulate_box_sample(p_ctx, p_lut, sy, sx, r_sum_p, r_sum_q);
		}
	}
}

void compute_slope_row(const SlopeRowCtx &p_ctx, int p_r, float *r_p, float *r_q) {
	const float *lut = get_fft_tables().u8_to_norm;
	if (p_ctx.fast_direct) {
		slope_row_direct(p_ctx, lut, p_r, r_p, r_q);
		return;
	}

	const float inv_area = 1.0f / static_cast<float>(p_ctx.factor * p_ctx.factor);
	const int base_y = (p_r * p_ctx.src_h) / p_ctx.dst_h;
	for (int c = 0; c < p_ctx.dst_w; c++) {
		float sum_p = 0.0f;
		float sum_q = 0.0f;
		const int base_x = (c * p_ctx.src_w) / p_ctx.dst_w;
		accumulate_box_pixel(p_ctx, lut, base_y, base_x, sum_p, sum_q);
		r_p[c] = sum_p * inv_area;
		r_q[c] = sum_q * inv_area;
	}
}

} // namespace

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

namespace {

constexpr float kLowCutSeriesBelow = 1e-3f;

void prepare_poisson_axes(int p_w, int p_h, float p_low_cut_fraction, ThreadFftScratch &r_s) {
	r_s.fx_re.resize(static_cast<size_t>(p_w));
	r_s.fx_im.resize(static_cast<size_t>(p_w));
	r_s.fy_re.resize(static_cast<size_t>(p_h));
	r_s.fy_im.resize(static_cast<size_t>(p_h));
	r_s.fy_mag2.resize(static_cast<size_t>(p_h));
	r_s.keep_x.resize(static_cast<size_t>(p_w));
	r_s.keep_y.resize(static_cast<size_t>(p_h));
	r_s.expo_x.resize(static_cast<size_t>(p_w));
	r_s.expo_y.resize(static_cast<size_t>(p_h));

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
		r_s.expo_x[static_cast<size_t>(kx)] = static_cast<float>(two_pi_sq_sig2 * fn * fn);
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
		r_s.expo_y[static_cast<size_t>(ky)] = static_cast<float>(two_pi_sq_sig2 * fn * fn);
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
	const float expo_x = p_a.s->expo_x[static_cast<size_t>(p_a.kx)];
	const float *fy_re_arr = p_a.s->fy_re.data();
	const float *fy_im_arr = p_a.s->fy_im.data();
	const float *fy_mag2_arr = p_a.s->fy_mag2.data();
	const float *ky_keep = p_a.s->keep_y.data();
	const float *ky_expo = p_a.s->expo_y.data();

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

		float keep = 1.0f;
		if (p_a.has_low_cut) {
			const float x = expo_x + ky_expo[ky];
			keep = x < kLowCutSeriesBelow ? x * (1.0f - 0.5f * x) : (1.0f - exp_x * ky_keep[ky]);
		}
		hk_re[ky] = hr * keep;
		hk_im[ky] = hi * keep;
	}
	const double weight = p_a.mirror_pair ? 2.0 : 1.0;
	r_missed += static_cast<double>(row_missed) * weight;
	r_total += static_cast<double>(row_total) * weight;
}

} // namespace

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

} // namespace FftInternal
} // namespace GardenBaker
