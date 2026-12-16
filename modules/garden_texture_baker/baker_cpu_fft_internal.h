/**************************************************************************/
/*  baker_cpu_fft_internal.h                                              */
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

#include "baker_types.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define GARDEN_BAKER_HAS_SSE2 1
#include <emmintrin.h>
#else
#define GARDEN_BAKER_HAS_SSE2 0
#endif

namespace GardenBaker {
namespace FftInternal {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 6.28318530717958647692;
constexpr int kMaxFftLog2 = 11; // Supports up to 2048.
constexpr int kMaxFftSize = 1 << kMaxFftLog2;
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

	FftTables();
};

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
	std::vector<float> expo_x;
	std::vector<float> expo_y;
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

const FftTables &get_fft_tables();
ThreadFftScratch &get_tls_scratch();

void fft_1d_row_f32(const float *p_in_re, const float *p_in_im, float *r_out_re, float *r_out_im,
		const FftPlan1D &p_plan, bool p_inverse, float p_out_scale);
void transpose_blocked_f32(const float *p_src, float *r_dst, int p_src_w, int p_src_h);

void build_staggered_slope_pair(const NormalToHeightJob &p_job, int p_w, int p_h, int p_factor, ThreadFftScratch &r_s);
double solve_poisson_spectrum_transposed(int p_w, int p_h, float p_low_cut_fraction, ThreadFftScratch &r_s);

} // namespace FftInternal
} // namespace GardenBaker
