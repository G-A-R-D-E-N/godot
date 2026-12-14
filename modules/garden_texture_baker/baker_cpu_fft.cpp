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
#include <cmath>
#include <cstring>

namespace GardenBaker {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kMinNz = 0.05;

struct ComplexD {
	double re = 0.0;
	double im = 0.0;
};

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

void fft_1d_radix2(ComplexD *p_data, int p_n, bool p_inverse) {
	// Bit-reversal permutation.
	for (int i = 1, j = 0; i < p_n; i++) {
		int bit = p_n >> 1;
		for (; j & bit; bit >>= 1) {
			j ^= bit;
		}
		j ^= bit;
		if (i < j) {
			std::swap(p_data[i], p_data[j]);
		}
	}

	const double sign = p_inverse ? 1.0 : -1.0;
	for (int len = 2; len <= p_n; len <<= 1) {
		const double ang = sign * kTwoPi / static_cast<double>(len);
		const ComplexD wlen{ std::cos(ang), std::sin(ang) };
		for (int i = 0; i < p_n; i += len) {
			ComplexD w{ 1.0, 0.0 };
			const int half = len >> 1;
			for (int j = 0; j < half; j++) {
				const ComplexD u = p_data[i + j];
				const ComplexD v_src = p_data[i + j + half];
				const ComplexD v{ v_src.re * w.re - v_src.im * w.im, v_src.re * w.im + v_src.im * w.re };
				p_data[i + j] = { u.re + v.re, u.im + v.im };
				p_data[i + j + half] = { u.re - v.re, u.im - v.im };
				w = { w.re * wlen.re - w.im * wlen.im, w.re * wlen.im + w.im * wlen.re };
			}
		}
	}

	if (p_inverse) {
		const double inv_n = 1.0 / static_cast<double>(p_n);
		for (int i = 0; i < p_n; i++) {
			p_data[i].re *= inv_n;
			p_data[i].im *= inv_n;
		}
	}
}

void fft_2d_inplace(Vector<ComplexD> &r_grid, int p_w, int p_h, bool p_inverse) {
	ComplexD *data = r_grid.ptrw();
	for (int y = 0; y < p_h; y++) {
		fft_1d_radix2(data + y * p_w, p_w, p_inverse);
	}
	Vector<ComplexD> col;
	col.resize(p_h);
	ComplexD *col_ptr = col.ptrw();
	for (int x = 0; x < p_w; x++) {
		for (int y = 0; y < p_h; y++) {
			col_ptr[y] = data[y * p_w + x];
		}
		fft_1d_radix2(col_ptr, p_h, p_inverse);
		for (int y = 0; y < p_h; y++) {
			data[y * p_w + x] = col_ptr[y];
		}
	}
}

struct SlopeSampleContext {
	const uint8_t *src = nullptr;
	int64_t src_size = 0;
	int src_w = 0;
	int src_h = 0;
	int dst_w = 0;
	int dst_h = 0;
	int bpp = 4;
	int factor = 1;
	double y_sign = -1.0;
};

void accumulate_cell_slope(const SlopeSampleContext &p_ctx, int p_r, int p_c, double &r_p, double &r_q) {
	double sum_p = 0.0;
	double sum_q = 0.0;
	const int base_y = (p_r * p_ctx.src_h) / p_ctx.dst_h;
	const int base_x = (p_c * p_ctx.src_w) / p_ctx.dst_w;
	for (int dy = 0; dy < p_ctx.factor; dy++) {
		const int64_t sy = std::min<int64_t>(int64_t(p_ctx.src_h) - 1, int64_t(base_y) + dy);
		for (int dx = 0; dx < p_ctx.factor; dx++) {
			const int64_t sx = std::min<int64_t>(int64_t(p_ctx.src_w) - 1, int64_t(base_x) + dx);
			const int64_t off = (sy * int64_t(p_ctx.src_w) + sx) * int64_t(p_ctx.bpp);
			if (off < 0 || off + 1 >= int64_t(p_ctx.src_size)) {
				continue;
			}
			const double nx = (static_cast<double>(p_ctx.src[off + 0]) / 255.0) * 2.0 - 1.0;
			const double ny = (static_cast<double>(p_ctx.src[off + 1]) / 255.0) * 2.0 - 1.0;
			const double nz = std::sqrt(std::max(0.0, 1.0 - nx * nx - ny * ny));
			if (nz > kMinNz) {
				sum_p += -nx / nz;
				sum_q += p_ctx.y_sign * ny / nz;
			}
		}
	}
	const double inv_area = 1.0 / static_cast<double>(p_ctx.factor * p_ctx.factor);
	r_p = sum_p * inv_area;
	r_q = sum_q * inv_area;
}

void build_staggered_slope_pair(const NormalToHeightJob &p_job, int p_w, int p_h, int p_factor, Vector<ComplexD> &r_z) {
	Vector<double> p_grid;
	Vector<double> q_grid;
	p_grid.resize(p_w * p_h);
	q_grid.resize(p_w * p_h);
	double *p_ptr = p_grid.ptrw();
	double *q_ptr = q_grid.ptrw();

	const SlopeSampleContext ctx{
		p_job.normal_pixels.ptr(),
		p_job.normal_pixels.size(),
		p_job.width,
		p_job.height,
		p_w,
		p_h,
		std::max(2, p_job.bytes_per_pixel),
		p_factor,
		p_job.green_down ? -1.0 : 1.0,
	};

	for (int r = 0; r < p_h; r++) {
		for (int c = 0; c < p_w; c++) {
			accumulate_cell_slope(ctx, r, c, p_ptr[r * p_w + c], q_ptr[r * p_w + c]);
		}
	}

	// Pack staggered half-cell gradients into real/imag of complex array (Fft2RealPair).
	r_z.resize(p_w * p_h);
	ComplexD *z_ptr = r_z.ptrw();
	for (int r = 0; r < p_h; r++) {
		const int rn = (r + 1) % p_h;
		for (int c = 0; c < p_w; c++) {
			const int cn = (c + 1) % p_w;
			const double gx = 0.5 * (p_ptr[r * p_w + c] + p_ptr[r * p_w + cn]);
			const double gy = 0.5 * (q_ptr[r * p_w + c] + q_ptr[rn * p_w + c]);
			z_ptr[r * p_w + c] = { gx, gy };
		}
	}
}

double solve_poisson_spectrum(const Vector<ComplexD> &p_z_freq, int p_w, int p_h, float p_low_cut_fraction, Vector<ComplexD> &r_h_freq) {
	r_h_freq.resize(p_w * p_h);
	const ComplexD *zf = p_z_freq.ptr();
	ComplexD *hf = r_h_freq.ptrw();

	const double d = 1.0 / static_cast<double>(std::max(p_w, p_h));
	const double sigma_cells = p_low_cut_fraction > 0.0f ? static_cast<double>(p_low_cut_fraction) * static_cast<double>(std::max(p_w, p_h)) : 0.0;
	const double two_pi_sq_sig2 = 2.0 * kPi * kPi * sigma_cells * sigma_cells;

	double missed_energy = 0.0;
	double total_energy = 0.0;

	for (int ky = 0; ky < p_h; ky++) {
		const int ky_neg = (p_h - ky) % p_h;
		const double ay = kTwoPi * static_cast<double>(ky) / static_cast<double>(p_h);
		const ComplexD fy{ (std::cos(ay) - 1.0) / d, std::sin(ay) / d };
		const int ky_signed = (ky <= p_h / 2) ? ky : (ky - p_h);
		const double fy_norm = static_cast<double>(ky_signed) / static_cast<double>(p_h);

		for (int kx = 0; kx < p_w; kx++) {
			const int idx = ky * p_w + kx;
			if (kx == 0 && ky == 0) {
				hf[0] = { 0.0, 0.0 };
				continue;
			}
			const int kx_neg = (p_w - kx) % p_w;
			const ComplexD zk = zf[idx];
			const ComplexD zm = zf[ky_neg * p_w + kx_neg];
			const ComplexD zm_conj{ zm.re, -zm.im };

			// Unpack Hermitian real-pair FFT: Gx = 0.5*(Z(k) + conj(Z(-k))), Gy = -0.5i*(Z(k) - conj(Z(-k))).
			const ComplexD gx{ 0.5 * (zk.re + zm_conj.re), 0.5 * (zk.im + zm_conj.im) };
			const ComplexD diff{ zk.re - zm_conj.re, zk.im - zm_conj.im };
			const ComplexD gy{ 0.5 * diff.im, -0.5 * diff.re };

			const double ax = kTwoPi * static_cast<double>(kx) / static_cast<double>(p_w);
			const ComplexD fx{ (std::cos(ax) - 1.0) / d, std::sin(ax) / d };

			const double denom = (fx.re * fx.re + fx.im * fx.im) + (fy.re * fy.re + fy.im * fy.im);
			if (denom <= 1e-18) {
				hf[idx] = { 0.0, 0.0 };
				continue;
			}

			// conj(fx)*gx + conj(fy)*gy
			const ComplexD num{
				(fx.re * gx.re + fx.im * gx.im) + (fy.re * gy.re + fy.im * gy.im),
				(fx.re * gx.im - fx.im * gx.re) + (fy.re * gy.im - fy.im * gy.re),
			};
			ComplexD h{ num.re / denom, num.im / denom };

			// Slope residual energy: |fx*h - gx|^2 + |fy*h - gy|^2 vs |gx|^2 + |gy|^2.
			const ComplexD r_x{ (fx.re * h.re - fx.im * h.im) - gx.re, (fx.re * h.im + fx.im * h.re) - gx.im };
			const ComplexD r_y{ (fy.re * h.re - fy.im * h.im) - gy.re, (fy.re * h.im + fy.im * h.re) - gy.im };
			missed_energy += (r_x.re * r_x.re + r_x.im * r_x.im) + (r_y.re * r_y.re + r_y.im * r_y.im);
			total_energy += (gx.re * gx.re + gx.im * gx.im) + (gy.re * gy.re + gy.im * gy.im);

			if (sigma_cells > 0.0) {
				const int kx_signed = (kx <= p_w / 2) ? kx : (kx - p_w);
				const double fx_norm = static_cast<double>(kx_signed) / static_cast<double>(p_w);
				const double keep = 1.0 - std::exp(-two_pi_sq_sig2 * (fx_norm * fx_norm + fy_norm * fy_norm));
				h.re *= keep;
				h.im *= keep;
			}
			hf[idx] = h;
		}
	}

	return total_energy > 1e-18 ? std::sqrt(missed_energy / total_energy) : 0.0;
}

void compute_quantiles_and_normalize(const Vector<double> &p_centered, float p_clip_tail, NormalHeightSolveOutput &r_out) {
	const int n = p_centered.size();
	r_out.raw_heights.resize(n);
	r_out.normalized_heights.resize(n);

	double low = 0.0;
	double high = 0.0;
	if (n > 0) {
		if (p_clip_tail > 0.0f && p_clip_tail < 0.5f) {
			Vector<double> scratch = p_centered;
			double *arr = scratch.ptrw();
			const int lo_idx = std::max(0, std::min(n - 1, static_cast<int>(std::floor(static_cast<double>(p_clip_tail) * (n - 1)))));
			const int hi_idx = std::max(lo_idx, std::min(n - 1, static_cast<int>(std::ceil((1.0 - static_cast<double>(p_clip_tail)) * (n - 1)))));
			std::nth_element(arr, arr + lo_idx, arr + n);
			low = arr[lo_idx];
			std::nth_element(arr + lo_idx, arr + hi_idx, arr + n);
			high = arr[hi_idx];
		} else {
			low = p_centered[0];
			high = p_centered[0];
			for (int i = 1; i < n; i++) {
				low = std::min(low, p_centered[i]);
				high = std::max(high, p_centered[i]);
			}
		}
	}

	const double scale = high - low;
	r_out.scale = static_cast<float>(scale);
	r_out.reference_offset = (scale > 0.0) ? static_cast<float>((high + low) * 0.5) : 0.5f;

	float *raw_ptr = r_out.raw_heights.ptrw();
	float *norm_ptr = r_out.normalized_heights.ptrw();
	for (int i = 0; i < n; i++) {
		raw_ptr[i] = static_cast<float>(p_centered[i]);
		if (scale > 0.0) {
			const double t = (p_centered[i] - low) / scale;
			norm_ptr[i] = static_cast<float>(t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t));
		} else {
			norm_ptr[i] = 0.0f;
		}
	}
}

} // namespace

void solve_normal_to_height_cpu(const NormalToHeightJob &p_job, NormalHeightSolveOutput &r_out) {
	const int src_w = std::max(1, p_job.width);
	const int src_h = std::max(1, p_job.height);
	const int max_side = std::max(2, std::min(p_job.max_side > 0 ? p_job.max_side : 1024, 2048));
	const int factor = std::min(std::max(1, std::max(src_w, src_h) / max_side), std::min(src_w, src_h));
	const int w = next_pow2_clamped(std::max(1, src_w / factor), max_side);
	const int h = next_pow2_clamped(std::max(1, src_h / factor), max_side);

	r_out.width = w;
	r_out.height = h;

	Vector<ComplexD> z_grid;
	build_staggered_slope_pair(p_job, w, h, factor, z_grid);
	fft_2d_inplace(z_grid, w, h, false);

	Vector<ComplexD> h_freq;
	r_out.slope_residual = static_cast<float>(solve_poisson_spectrum(z_grid, w, h, p_job.low_cut_fraction, h_freq));
	fft_2d_inplace(h_freq, w, h, true);

	const int n = w * h;
	Vector<double> centered;
	centered.resize(n);
	double mean = 0.0;
	for (int i = 0; i < n; i++) {
		mean += h_freq[i].re;
	}
	mean /= static_cast<double>(std::max(1, n));
	double *c_ptr = centered.ptrw();
	for (int i = 0; i < n; i++) {
		c_ptr[i] = h_freq[i].re - mean;
	}

	compute_quantiles_and_normalize(centered, p_job.clip_tail, r_out);
}

void encode_heights_to_r16(const Vector<float> &p_norm_heights, Vector<uint8_t> &r_out) {
	const int n = p_norm_heights.size();
	r_out.resize(n * 2);
	uint8_t *dst = r_out.ptrw();
	const float *src = p_norm_heights.ptr();
	for (int i = 0; i < n; i++) {
		const float c = src[i] < 0.0f ? 0.0f : (src[i] > 1.0f ? 1.0f : src[i]);
		const uint16_t u16 = static_cast<uint16_t>(std::floor(c * 65535.0f + 0.5f));
		dst[i * 2 + 0] = static_cast<uint8_t>(u16 & 0xFFu);
		dst[i * 2 + 1] = static_cast<uint8_t>((u16 >> 8) & 0xFFu);
	}
}

void encode_heights_to_r32f(const Vector<float> &p_raw_heights, Vector<uint8_t> &r_out) {
	const int n = p_raw_heights.size();
	r_out.resize(n * 4);
	if (n > 0) {
		std::memcpy(r_out.ptrw(), p_raw_heights.ptr(), static_cast<size_t>(n) * sizeof(float));
	}
}

} // namespace GardenBaker
