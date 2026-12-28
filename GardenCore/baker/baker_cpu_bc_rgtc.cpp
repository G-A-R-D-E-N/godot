/**************************************************************************/
/*  baker_cpu_bc_rgtc.cpp                                                 */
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

#include "baker_cpu_bc_internal.h"

#include <cstring>

namespace GardenBaker {

namespace {

struct RgtcBest {
	uint8_t e0 = 0;
	uint8_t e1 = 0;
	uint8_t idx[16] = {};
	float sse = 1e30f;
};

float eval_rgtc_palette(const float p_vals[16], uint8_t p_e0, uint8_t p_e1, float p_best_sse, uint8_t r_idx[16]) {
	float pal[8];
	pal[0] = static_cast<float>(p_e0);
	pal[1] = static_cast<float>(p_e1);
	if (p_e0 > p_e1) {
		for (int i = 1; i <= 6; i++) {
			pal[i + 1] = ((7 - i) * pal[0] + i * pal[1]) / 7.0f;
		}
		static constexpr uint8_t kOrder[8] = { 0, 2, 3, 4, 5, 6, 7, 1 };
		const float inv_step = 7.0f / (pal[0] - pal[1]);
		float sse = 0.0f;
		for (int i = 0; i < 16; i++) {
			const float v = p_vals[i];
			uint8_t best_k = 0;
			float best_d = 0.0f;
			if (v >= pal[0]) {
				const float d = v - pal[0];
				best_d = d * d;
				best_k = 0;
			} else if (v <= pal[1]) {
				const float d = v - pal[1];
				best_d = d * d;
				best_k = 1;
			} else if (!(v > pal[1] && v < pal[0])) {
				return p_best_sse;
			} else {
				const float t = (pal[0] - v) * inv_step;
				int lo = static_cast<int>(t);
				if (lo < 0) {
					lo = 0;
				} else if (lo > 6) {
					lo = 6;
				}
				if (lo > 0 && v > pal[kOrder[lo]]) {
					lo--;
				} else if (lo < 6 && v < pal[kOrder[lo + 1]]) {
					lo++;
				}
				const uint8_t ka = kOrder[lo];
				const uint8_t kb = kOrder[lo + 1];
				const float da_v = v - pal[ka];
				const float db_v = v - pal[kb];
				const float da = da_v * da_v;
				const float db = db_v * db_v;
				if (da < db || (da == db && ka < kb)) {
					best_d = da;
					best_k = ka;
				} else {
					best_d = db;
					best_k = kb;
				}
			}
			r_idx[i] = best_k;
			sse += best_d;
			if (sse >= p_best_sse) {
				return sse;
			}
		}
		return sse;
	}

	for (int i = 1; i <= 4; i++) {
		pal[i + 1] = ((5 - i) * pal[0] + i * pal[1]) / 5.0f;
	}
	pal[6] = 0.0f;
	pal[7] = 255.0f;

	float sse = 0.0f;
	for (int i = 0; i < 16; i++) {
		float best_d = 1e30f;
		uint8_t best_k = 0;
		for (uint8_t k = 0; k < 8; k++) {
			const float d = p_vals[i] - pal[k];
			if (d * d < best_d) {
				best_d = d * d;
				best_k = k;
			}
		}
		r_idx[i] = best_k;
		sse += best_d;
		if (sse >= p_best_sse) {
			return sse;
		}
	}
	return sse;
}

void try_rgtc_candidate(const float p_vals[16], uint8_t p_e0, uint8_t p_e1, RgtcBest &r_best) {
	uint8_t idx[16];
	const float sse = eval_rgtc_palette(p_vals, p_e0, p_e1, r_best.sse, idx);
	if (sse < r_best.sse) {
		r_best.sse = sse;
		r_best.e0 = p_e0;
		r_best.e1 = p_e1;
		std::memcpy(r_best.idx, idx, 16);
	}
}

void search_rgtc_window(const float p_vals[16], float p_lo, float p_hi, uint8_t p_skip0, uint8_t p_skip1, RgtcBest &r_best) {
	const int lo_min = std::max(0, static_cast<int>(std::floor(p_lo)) - 4);
	const int lo_max = std::min(255, static_cast<int>(std::ceil(p_lo)) + 4);
	const int hi_min = std::max(0, static_cast<int>(std::floor(p_hi)) - 4);
	const int hi_max = std::min(255, static_cast<int>(std::ceil(p_hi)) + 4);

	for (int e0 = hi_min; e0 <= hi_max; e0++) {
		for (int e1 = lo_min; e1 <= lo_max; e1++) {
			if (e0 > e1 && (e0 != p_skip0 || e1 != p_skip1)) {
				try_rgtc_candidate(p_vals, static_cast<uint8_t>(e0), static_cast<uint8_t>(e1), r_best);
			}
		}
	}
}

bool refit_rgtc_step(const float p_vals[16], RgtcBest &r_best) {
	const int base0 = r_best.e0;
	const int base1 = r_best.e1;
	const float before = r_best.sse;
	for (int d0 = -1; d0 <= 1; d0++) {
		for (int d1 = -1; d1 <= 1; d1++) {
			if (d0 == 0 && d1 == 0) {
				continue;
			}
			const int c0 = base0 + d0;
			const int c1 = base1 + d1;
			if (c0 >= 0 && c0 <= 255 && c1 >= 0 && c1 <= 255 && c0 > c1) {
				try_rgtc_candidate(p_vals, static_cast<uint8_t>(c0), static_cast<uint8_t>(c1), r_best);
			}
		}
	}
	return r_best.sse < before;
}

void try_rgtc_6endpoint_mode(const float p_vals[16], RgtcBest &r_best) {
	float mid_lo = 255.0f;
	float mid_hi = 0.0f;
	for (int i = 0; i < 16; i++) {
		if (p_vals[i] > 0.5f && p_vals[i] < 254.5f) {
			mid_lo = std::min(mid_lo, p_vals[i]);
			mid_hi = std::max(mid_hi, p_vals[i]);
		}
	}
	if (mid_lo <= mid_hi) {
		try_rgtc_candidate(p_vals, bc_clamp_round_u8(mid_lo), bc_clamp_round_u8(mid_hi), r_best);
	}
}

void pack_bc4_block(uint8_t p_e0, uint8_t p_e1, const uint8_t p_idx[16], uint8_t r_out[8]) {
	r_out[0] = p_e0;
	r_out[1] = p_e1;
	uint64_t bits = 0;
	for (int i = 0; i < 16; i++) {
		bits |= (static_cast<uint64_t>(p_idx[i] & 7u) << (i * 3));
	}
	for (int b = 0; b < 6; b++) {
		r_out[2 + b] = static_cast<uint8_t>((bits >> (b * 8)) & 0xFFu);
	}
}

} // namespace

float encode_bc4_block(const float p_vals[16], uint8_t r_out[8]) {
	float lo = p_vals[0];
	float hi = p_vals[0];
	bool has_extreme = false;
	for (int i = 0; i < 16; i++) {
		lo = std::min(lo, p_vals[i]);
		hi = std::max(hi, p_vals[i]);
		if (p_vals[i] <= 0.5f || p_vals[i] >= 254.5f) {
			has_extreme = true;
		}
	}

	const uint8_t init0 = bc_clamp_round_u8(hi);
	const uint8_t init1 = bc_clamp_round_u8(lo);
	if (init0 == init1) {
		uint8_t zeros[16] = {};
		pack_bc4_block(init0, init1, zeros, r_out);
		float sse = 0.0f;
		const float ep = static_cast<float>(init0);
		for (int i = 0; i < 16; i++) {
			const float d = p_vals[i] - ep;
			sse += d * d;
		}
		return sse;
	}

	RgtcBest best;
	try_rgtc_candidate(p_vals, init0, init1, best);
	search_rgtc_window(p_vals, lo, hi, init0, init1, best);
	for (int pass = 0; pass < 3; pass++) {
		if (!refit_rgtc_step(p_vals, best)) {
			break;
		}
	}
	if (has_extreme) {
		try_rgtc_6endpoint_mode(p_vals, best);
	}
	pack_bc4_block(best.e0, best.e1, best.idx, r_out);
	return best.sse;
}

void decode_bc4_block(const uint8_t p_block[8], uint8_t r_chan[16]) {
	uint8_t pal[8];
	pal[0] = p_block[0];
	pal[1] = p_block[1];
	if (pal[0] > pal[1]) {
		for (int i = 1; i <= 6; i++) {
			pal[i + 1] = static_cast<uint8_t>(((7 - i) * pal[0] + i * pal[1] + 3) / 7);
		}
	} else {
		for (int i = 1; i <= 4; i++) {
			pal[i + 1] = static_cast<uint8_t>(((5 - i) * pal[0] + i * pal[1] + 2) / 5);
		}
		pal[6] = 0;
		pal[7] = 255;
	}
	uint64_t bits = 0;
	for (int b = 0; b < 6; b++) {
		bits |= (static_cast<uint64_t>(p_block[2 + b]) << (b * 8));
	}
	for (int i = 0; i < 16; i++) {
		r_chan[i] = pal[(bits >> (i * 3)) & 7u];
	}
}

} // namespace GardenBaker
