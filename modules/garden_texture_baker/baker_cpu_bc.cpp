/**************************************************************************/
/*  baker_cpu_bc.cpp                                                      */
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

#include "baker_cpu_bc.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace GardenBaker {

namespace {

constexpr uint8_t kBc7Weights4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };
constexpr uint8_t kBc7Weights3[8] = { 0, 9, 18, 27, 37, 46, 55, 64 };

// Standard BC7 2-subset partition table (first 64 masks, 16 bits each) and anchor indices.
constexpr uint16_t kBc7Part2Masks[64] = {
	0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80,
	0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8, 0xFF00, 0xFFF0, 0xF000,
	0xF710, 0x008E, 0x7100, 0x08CE, 0x008C, 0x7310, 0x3100, 0x8CCE,
	0x088C, 0x3110, 0x6666, 0x366C, 0x17E8, 0x0FF0, 0x718E, 0x399C,
	0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696, 0xA55A,
	0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x0660,
	0x0272, 0x04E4, 0x4E40, 0x2720, 0xC936, 0x936C, 0x39C6, 0x639C,
	0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0x0FCC, 0x7744, 0xEE22,
};

constexpr uint8_t kBc7Part2Anchors[64] = {
	15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15,
	15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
	15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6,
	6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15,
};

inline uint8_t clamp_round_u8(float p_v) {
	const float c = p_v < 0.0f ? 0.0f : (p_v > 255.0f ? 255.0f : p_v);
	return static_cast<uint8_t>(std::floor(c + 0.5f));
}

inline uint16_t pack_rgb565(uint8_t p_r, uint8_t p_g, uint8_t p_b) {
	const uint16_t r5 = static_cast<uint16_t>((p_r * 31 + 127) / 255);
	const uint16_t g6 = static_cast<uint16_t>((p_g * 63 + 127) / 255);
	const uint16_t b5 = static_cast<uint16_t>((p_b * 31 + 127) / 255);
	return static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
}

inline void unpack_rgb565(uint16_t p_c, uint8_t &r_r, uint8_t &r_g, uint8_t &r_b) {
	const uint32_t r5 = (p_c >> 11) & 31u;
	const uint32_t g6 = (p_c >> 5) & 63u;
	const uint32_t b5 = p_c & 31u;
	r_r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
	r_g = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
	r_b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
}

void extract_block_rgba8(const uint8_t *p_img, int p_w, int p_h, int p_bx, int p_by, uint8_t r_block[64]) {
	for (int py = 0; py < 4; py++) {
		const int sy = std::min(p_h - 1, p_by * 4 + py);
		for (int px = 0; px < 4; px++) {
			const int sx = std::min(p_w - 1, p_bx * 4 + px);
			const int src = (sy * p_w + sx) * 4;
			const int dst = (py * 4 + px) * 4;
			r_block[dst + 0] = p_img[src + 0];
			r_block[dst + 1] = p_img[src + 1];
			r_block[dst + 2] = p_img[src + 2];
			r_block[dst + 3] = p_img[src + 3];
		}
	}
}

// --- BC4 / RGTC ---

float eval_rgtc_palette(const float p_vals[16], uint8_t p_e0, uint8_t p_e1, uint8_t r_idx[16]) {
	float pal[8];
	pal[0] = static_cast<float>(p_e0);
	pal[1] = static_cast<float>(p_e1);
	if (p_e0 > p_e1) {
		for (int i = 1; i <= 6; i++) {
			pal[i + 1] = ((7 - i) * pal[0] + i * pal[1]) / 7.0f;
		}
	} else {
		for (int i = 1; i <= 4; i++) {
			pal[i + 1] = ((5 - i) * pal[0] + i * pal[1]) / 5.0f;
		}
		pal[6] = 0.0f;
		pal[7] = 255.0f;
	}

	float sse = 0.0f;
	for (int i = 0; i < 16; i++) {
		float best_d = 1e30f;
		uint8_t best_k = 0;
		for (uint8_t k = 0; k < 8; k++) {
			const float d = p_vals[i] - pal[k];
			const float d2 = d * d;
			if (d2 < best_d) {
				best_d = d2;
				best_k = k;
			}
		}
		r_idx[i] = best_k;
		sse += best_d;
	}
	return sse;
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

	uint8_t best_e0 = clamp_round_u8(hi);
	uint8_t best_e1 = clamp_round_u8(lo);
	if (best_e0 == best_e1) {
		uint8_t zeros[16] = {};
		pack_bc4_block(best_e0, best_e1, zeros, r_out);
		return 0.0f;
	}

	uint8_t best_idx[16] = {};
	float best_sse = eval_rgtc_palette(p_vals, best_e0, best_e1, best_idx);

	// 8-endpoint mode: EndpointWindow = 4 + 3-pass least-squares refit.
	const int lo_min = std::max(0, static_cast<int>(std::floor(lo)) - 4);
	const int lo_max = std::min(255, static_cast<int>(std::ceil(lo)) + 4);
	const int hi_min = std::max(0, static_cast<int>(std::floor(hi)) - 4);
	const int hi_max = std::min(255, static_cast<int>(std::ceil(hi)) + 4);

	for (int e0 = hi_min; e0 <= hi_max; e0++) {
		for (int e1 = lo_min; e1 <= lo_max; e1++) {
			if (e0 <= e1) {
				continue;
			}
			uint8_t idx[16];
			const float sse = eval_rgtc_palette(p_vals, static_cast<uint8_t>(e0), static_cast<uint8_t>(e1), idx);
			if (sse < best_sse) {
				best_sse = sse;
				best_e0 = static_cast<uint8_t>(e0);
				best_e1 = static_cast<uint8_t>(e1);
				std::memcpy(best_idx, idx, 16);
			}
		}
	}

	// 3-pass local neighborhood refit.
	for (int pass = 0; pass < 3; pass++) {
		const int base0 = best_e0;
		const int base1 = best_e1;
		bool improved = false;
		for (int d0 = -1; d0 <= 1; d0++) {
			for (int d1 = -1; d1 <= 1; d1++) {
				const int c0 = base0 + d0;
				const int c1 = base1 + d1;
				if (c0 < 0 || c0 > 255 || c1 < 0 || c1 > 255 || c0 <= c1) {
					continue;
				}
				uint8_t idx[16];
				const float sse = eval_rgtc_palette(p_vals, static_cast<uint8_t>(c0), static_cast<uint8_t>(c1), idx);
				if (sse < best_sse) {
					best_sse = sse;
					best_e0 = static_cast<uint8_t>(c0);
					best_e1 = static_cast<uint8_t>(c1);
					std::memcpy(best_idx, idx, 16);
					improved = true;
				}
			}
		}
		if (!improved) {
			break;
		}
	}

	// 6-endpoint mode when extremes (0 or 255) are present.
	if (has_extreme) {
		float mid_lo = 255.0f;
		float mid_hi = 0.0f;
		for (int i = 0; i < 16; i++) {
			if (p_vals[i] > 0.5f && p_vals[i] < 254.5f) {
				mid_lo = std::min(mid_lo, p_vals[i]);
				mid_hi = std::max(mid_hi, p_vals[i]);
			}
		}
		if (mid_lo <= mid_hi) {
			const uint8_t c0 = clamp_round_u8(mid_lo);
			const uint8_t c1 = clamp_round_u8(mid_hi);
			uint8_t idx[16];
			const float sse = eval_rgtc_palette(p_vals, c0, c1, idx);
			if (sse < best_sse) {
				best_sse = sse;
				best_e0 = c0;
				best_e1 = c1;
				std::memcpy(best_idx, idx, 16);
			}
		}
	}

	pack_bc4_block(best_e0, best_e1, best_idx, r_out);
	return best_sse;
}

// --- BC1 / BC2 / BC3 ---

void fit_rgb_pca_axis(const uint8_t p_rgba[64], float r_mean[3], float r_axis[3]) {
	r_mean[0] = r_mean[1] = r_mean[2] = 0.0f;
	for (int i = 0; i < 16; i++) {
		r_mean[0] += p_rgba[i * 4 + 0];
		r_mean[1] += p_rgba[i * 4 + 1];
		r_mean[2] += p_rgba[i * 4 + 2];
	}
	r_mean[0] /= 16.0f;
	r_mean[1] /= 16.0f;
	r_mean[2] /= 16.0f;

	float cov[6] = {};
	for (int i = 0; i < 16; i++) {
		const float dr = p_rgba[i * 4 + 0] - r_mean[0];
		const float dg = p_rgba[i * 4 + 1] - r_mean[1];
		const float db = p_rgba[i * 4 + 2] - r_mean[2];
		cov[0] += dr * dr;
		cov[1] += dr * dg;
		cov[2] += dr * db;
		cov[3] += dg * dg;
		cov[4] += dg * db;
		cov[5] += db * db;
	}

	r_axis[0] = 0.577f;
	r_axis[1] = 0.577f;
	r_axis[2] = 0.577f;
	for (int it = 0; it < 8; it++) {
		const float nx = cov[0] * r_axis[0] + cov[1] * r_axis[1] + cov[2] * r_axis[2];
		const float ny = cov[1] * r_axis[0] + cov[3] * r_axis[1] + cov[4] * r_axis[2];
		const float nz = cov[2] * r_axis[0] + cov[4] * r_axis[1] + cov[5] * r_axis[2];
		const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
		if (len <= 1e-6f) {
			break;
		}
		r_axis[0] = nx / len;
		r_axis[1] = ny / len;
		r_axis[2] = nz / len;
	}
}

void encode_bc1_color_block(const uint8_t p_rgba[64], uint8_t r_out[8]) {
	float mean[3];
	float axis[3];
	fit_rgb_pca_axis(p_rgba, mean, axis);

	float min_t = 1e30f;
	float max_t = -1e30f;
	int min_i = 0;
	int max_i = 0;
	for (int i = 0; i < 16; i++) {
		const float t = (p_rgba[i * 4 + 0] - mean[0]) * axis[0] +
				(p_rgba[i * 4 + 1] - mean[1]) * axis[1] +
				(p_rgba[i * 4 + 2] - mean[2]) * axis[2];
		if (t < min_t) {
			min_t = t;
			min_i = i;
		}
		if (t > max_t) {
			max_t = t;
			max_i = i;
		}
	}

	uint16_t c0 = pack_rgb565(p_rgba[max_i * 4 + 0], p_rgba[max_i * 4 + 1], p_rgba[max_i * 4 + 2]);
	uint16_t c1 = pack_rgb565(p_rgba[min_i * 4 + 0], p_rgba[min_i * 4 + 1], p_rgba[min_i * 4 + 2]);
	if (c0 < c1) {
		std::swap(c0, c1);
	}

	// 3-pass least-squares endpoint refit in 4-color mode.
	uint8_t pal[4][3];
	uint32_t indices = 0;
	for (int pass = 0; pass < 3; pass++) {
		unpack_rgb565(c0, pal[0][0], pal[0][1], pal[0][2]);
		unpack_rgb565(c1, pal[1][0], pal[1][1], pal[1][2]);
		for (int ch = 0; ch < 3; ch++) {
			pal[2][ch] = static_cast<uint8_t>((2 * pal[0][ch] + pal[1][ch] + 1) / 3);
			pal[3][ch] = static_cast<uint8_t>((pal[0][ch] + 2 * pal[1][ch] + 1) / 3);
		}

		indices = 0;
		float a00 = 0.0f, a01 = 0.0f, a11 = 0.0f;
		float b0[3] = {}, b1[3] = {};
		const float w0_tbl[4] = { 1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f };

		for (int i = 0; i < 16; i++) {
			int best_k = 0;
			int best_err = 1 << 30;
			for (int k = 0; k < 4; k++) {
				const int dr = static_cast<int>(p_rgba[i * 4 + 0]) - pal[k][0];
				const int dg = static_cast<int>(p_rgba[i * 4 + 1]) - pal[k][1];
				const int db = static_cast<int>(p_rgba[i * 4 + 2]) - pal[k][2];
				const int err = dr * dr + dg * dg + db * db;
				if (err < best_err) {
					best_err = err;
					best_k = k;
				}
			}
			indices |= (static_cast<uint32_t>(best_k) << (i * 2));
			const float w0 = w0_tbl[best_k];
			const float w1 = 1.0f - w0;
			a00 += w0 * w0;
			a01 += w0 * w1;
			a11 += w1 * w1;
			for (int ch = 0; ch < 3; ch++) {
				b0[ch] += w0 * p_rgba[i * 4 + ch];
				b1[ch] += w1 * p_rgba[i * 4 + ch];
			}
		}

		const float det = a00 * a11 - a01 * a01;
		if (det <= 1e-4f) {
			break;
		}
		uint8_t nc0[3], nc1[3];
		for (int ch = 0; ch < 3; ch++) {
			nc0[ch] = clamp_round_u8((a11 * b0[ch] - a01 * b1[ch]) / det);
			nc1[ch] = clamp_round_u8((-a01 * b0[ch] + a00 * b1[ch]) / det);
		}
		uint16_t q0 = pack_rgb565(nc0[0], nc0[1], nc0[2]);
		uint16_t q1 = pack_rgb565(nc1[0], nc1[1], nc1[2]);
		if (q0 < q1) {
			std::swap(q0, q1);
		}
		if (q0 == c0 && q1 == c1) {
			break;
		}
		c0 = q0;
		c1 = q1;
	}

	// Recompute final indices for final endpoints.
	unpack_rgb565(c0, pal[0][0], pal[0][1], pal[0][2]);
	unpack_rgb565(c1, pal[1][0], pal[1][1], pal[1][2]);
	if (c0 > c1) {
		for (int ch = 0; ch < 3; ch++) {
			pal[2][ch] = static_cast<uint8_t>((2 * pal[0][ch] + pal[1][ch] + 1) / 3);
			pal[3][ch] = static_cast<uint8_t>((pal[0][ch] + 2 * pal[1][ch] + 1) / 3);
		}
	} else {
		for (int ch = 0; ch < 3; ch++) {
			pal[2][ch] = static_cast<uint8_t>((pal[0][ch] + pal[1][ch]) / 2);
			pal[3][ch] = 0;
		}
	}
	indices = 0;
	const int pal_n = (c0 > c1) ? 4 : 3;
	for (int i = 0; i < 16; i++) {
		int best_k = 0;
		int best_err = 1 << 30;
		for (int k = 0; k < pal_n; k++) {
			const int dr = static_cast<int>(p_rgba[i * 4 + 0]) - pal[k][0];
			const int dg = static_cast<int>(p_rgba[i * 4 + 1]) - pal[k][1];
			const int db = static_cast<int>(p_rgba[i * 4 + 2]) - pal[k][2];
			const int err = dr * dr + dg * dg + db * db;
			if (err < best_err) {
				best_err = err;
				best_k = k;
			}
		}
		indices |= (static_cast<uint32_t>(best_k) << (i * 2));
	}

	r_out[0] = static_cast<uint8_t>(c0 & 0xFFu);
	r_out[1] = static_cast<uint8_t>((c0 >> 8) & 0xFFu);
	r_out[2] = static_cast<uint8_t>(c1 & 0xFFu);
	r_out[3] = static_cast<uint8_t>((c1 >> 8) & 0xFFu);
	r_out[4] = static_cast<uint8_t>(indices & 0xFFu);
	r_out[5] = static_cast<uint8_t>((indices >> 8) & 0xFFu);
	r_out[6] = static_cast<uint8_t>((indices >> 16) & 0xFFu);
	r_out[7] = static_cast<uint8_t>((indices >> 24) & 0xFFu);
}

void encode_bc2_block(const uint8_t p_rgba[64], uint8_t r_out[16]) {
	for (int i = 0; i < 8; i++) {
		const uint8_t a0 = static_cast<uint8_t>((p_rgba[(i * 2 + 0) * 4 + 3] * 15 + 127) / 255);
		const uint8_t a1 = static_cast<uint8_t>((p_rgba[(i * 2 + 1) * 4 + 3] * 15 + 127) / 255);
		r_out[i] = static_cast<uint8_t>((a0 & 0x0Fu) | ((a1 & 0x0Fu) << 4));
	}
	encode_bc1_color_block(p_rgba, r_out + 8);
}

void encode_bc3_block(const uint8_t p_rgba[64], uint8_t r_out[16]) {
	float alpha[16];
	for (int i = 0; i < 16; i++) {
		alpha[i] = static_cast<float>(p_rgba[i * 4 + 3]);
	}
	encode_bc4_block(alpha, r_out);
	encode_bc1_color_block(p_rgba, r_out + 8);
}

// --- BC7 Bit Writer & Mode 6 / Mode 1 ---

struct BitWriter128 {
	uint64_t lo = 0;
	uint64_t hi = 0;
	int pos = 0;

	void write(uint32_t p_val, int p_bits) {
		const uint64_t mask = (p_bits >= 32) ? 0xFFFFFFFFull : ((1ull << p_bits) - 1ull);
		const uint64_t v = static_cast<uint64_t>(p_val) & mask;
		if (pos < 64) {
			lo |= (v << pos);
			if (pos + p_bits > 64) {
				hi |= (v >> (64 - pos));
			}
		} else {
			hi |= (v << (pos - 64));
		}
		pos += p_bits;
	}

	void store(uint8_t r_out[16]) const {
		for (int i = 0; i < 8; i++) {
			r_out[i] = static_cast<uint8_t>((lo >> (i * 8)) & 0xFFu);
			r_out[8 + i] = static_cast<uint8_t>((hi >> (i * 8)) & 0xFFu);
		}
	}
};

struct BitReader128 {
	uint64_t lo = 0;
	uint64_t hi = 0;
	int pos = 0;

	explicit BitReader128(const uint8_t p_in[16]) {
		for (int i = 0; i < 8; i++) {
			lo |= (static_cast<uint64_t>(p_in[i]) << (i * 8));
			hi |= (static_cast<uint64_t>(p_in[8 + i]) << (i * 8));
		}
	}

	uint32_t read(int p_bits) {
		uint64_t v = 0;
		if (pos < 64) {
			v = lo >> pos;
			if (pos + p_bits > 64) {
				v |= (hi << (64 - pos));
			}
		} else {
			v = hi >> (pos - 64);
		}
		pos += p_bits;
		return static_cast<uint32_t>(v & ((1ull << p_bits) - 1ull));
	}
};

inline uint8_t bc7_interp(uint8_t p_e0, uint8_t p_e1, uint8_t p_w) {
	return static_cast<uint8_t>(((64 - p_w) * p_e0 + p_w * p_e1 + 32) >> 6);
}

float encode_bc7_mode6_block(const uint8_t p_rgba[64], uint8_t r_out[16]) {
	float mean[4] = {};
	for (int i = 0; i < 16; i++) {
		for (int c = 0; c < 4; c++) {
			mean[c] += p_rgba[i * 4 + c];
		}
	}
	for (int c = 0; c < 4; c++) {
		mean[c] /= 16.0f;
	}

	// 4D power iteration for principal axis.
	float cov[4][4] = {};
	for (int i = 0; i < 16; i++) {
		float d[4];
		for (int c = 0; c < 4; c++) {
			d[c] = p_rgba[i * 4 + c] - mean[c];
		}
		for (int r = 0; r < 4; r++) {
			for (int c = 0; c < 4; c++) {
				cov[r][c] += d[r] * d[c];
			}
		}
	}

	float axis[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
	for (int it = 0; it < 4; it++) {
		float next[4] = {};
		for (int r = 0; r < 4; r++) {
			for (int c = 0; c < 4; c++) {
				next[r] += cov[r][c] * axis[c];
			}
		}
		const float len = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2] + next[3] * next[3]);
		if (len <= 1e-6f) {
			break;
		}
		for (int c = 0; c < 4; c++) {
			axis[c] = next[c] / len;
		}
	}

	float min_t = 1e30f;
	float max_t = -1e30f;
	int min_i = 0;
	int max_i = 0;
	for (int i = 0; i < 16; i++) {
		float t = 0.0f;
		for (int c = 0; c < 4; c++) {
			t += (p_rgba[i * 4 + c] - mean[c]) * axis[c];
		}
		if (t < min_t) {
			min_t = t;
			min_i = i;
		}
		if (t > max_t) {
			max_t = t;
			max_i = i;
		}
	}

	uint8_t ep0[4], ep1[4];
	for (int c = 0; c < 4; c++) {
		ep0[c] = p_rgba[min_i * 4 + c];
		ep1[c] = p_rgba[max_i * 4 + c];
	}

	// Quantize endpoints to 7 bits + P-bit (8-bit precision via ep0/ep1 LSB).
	uint8_t p0 = (ep0[0] + ep0[1] + ep0[2] + ep0[3]) & 1u;
	uint8_t p1 = (ep1[0] + ep1[1] + ep1[2] + ep1[3]) & 1u;
	uint8_t q0[4], q1[4];
	for (int c = 0; c < 4; c++) {
		q0[c] = static_cast<uint8_t>((ep0[c] & 0xFEu) | p0);
		q1[c] = static_cast<uint8_t>((ep1[c] & 0xFEu) | p1);
	}

	uint8_t idx[16];
	float sse = 0.0f;
	for (int i = 0; i < 16; i++) {
		int best_k = 0;
		int best_err = 1 << 30;
		for (int k = 0; k < 16; k++) {
			int err = 0;
			for (int c = 0; c < 4; c++) {
				const int diff = static_cast<int>(p_rgba[i * 4 + c]) - bc7_interp(q0[c], q1[c], kBc7Weights4[k]);
				err += diff * diff;
			}
			if (err < best_err) {
				best_err = err;
				best_k = k;
			}
		}
		idx[i] = static_cast<uint8_t>(best_k);
		sse += static_cast<float>(best_err);
	}

	// Anchor index 0 must have MSB = 0; swap endpoints and flip indices if needed.
	if (idx[0] >= 8) {
		for (int c = 0; c < 4; c++) {
			std::swap(q0[c], q1[c]);
		}
		std::swap(p0, p1);
		for (int i = 0; i < 16; i++) {
			idx[i] = static_cast<uint8_t>(15 - idx[i]);
		}
	}

	BitWriter128 bw;
	bw.write(1u << 6, 7); // Mode 6: 0000001
	for (int c = 0; c < 4; c++) {
		bw.write(q0[c] >> 1, 7);
		bw.write(q1[c] >> 1, 7);
	}
	bw.write(p0, 1);
	bw.write(p1, 1);
	bw.write(idx[0], 3);
	for (int i = 1; i < 16; i++) {
		bw.write(idx[i], 4);
	}
	bw.store(r_out);
	return sse;
}

float encode_bc7_mode1_partition(const uint8_t p_rgba[64], int p_part, uint8_t r_out[16]) {
	const uint16_t mask = kBc7Part2Masks[p_part];
	uint8_t q0[2][3], q1[2][3];
	uint8_t pbit[2] = { 0, 0 };

	for (int s = 0; s < 2; s++) {
		uint8_t lo[3] = { 255, 255, 255 };
		uint8_t hi[3] = { 0, 0, 0 };
		for (int i = 0; i < 16; i++) {
			if (((mask >> i) & 1) != s) {
				continue;
			}
			for (int c = 0; c < 3; c++) {
				lo[c] = std::min(lo[c], p_rgba[i * 4 + c]);
				hi[c] = std::max(hi[c], p_rgba[i * 4 + c]);
			}
		}
		pbit[s] = static_cast<uint8_t>(((lo[0] + hi[0] + lo[1] + hi[1]) >> 2) & 1u);
		for (int c = 0; c < 3; c++) {
			const uint8_t v0 = static_cast<uint8_t>((lo[c] >> 2) & 0x3Fu);
			const uint8_t v1 = static_cast<uint8_t>((hi[c] >> 2) & 0x3Fu);
			q0[s][c] = static_cast<uint8_t>((v0 << 2) | (pbit[s] << 1) | (v0 >> 5));
			q1[s][c] = static_cast<uint8_t>((v1 << 2) | (pbit[s] << 1) | (v1 >> 5));
		}
	}

	uint8_t idx[16];
	float sse = 0.0f;
	for (int i = 0; i < 16; i++) {
		const int s = (mask >> i) & 1;
		int best_k = 0;
		int best_err = 1 << 30;
		for (int k = 0; k < 8; k++) {
			int err = 0;
			for (int c = 0; c < 3; c++) {
				const int diff = static_cast<int>(p_rgba[i * 4 + c]) - bc7_interp(q0[s][c], q1[s][c], kBc7Weights3[k]);
				err += diff * diff;
			}
			if (err < best_err) {
				best_err = err;
				best_k = k;
			}
		}
		idx[i] = static_cast<uint8_t>(best_k);
		sse += static_cast<float>(best_err);
	}

	const int anchors[2] = { 0, kBc7Part2Anchors[p_part] };
	for (int s = 0; s < 2; s++) {
		if (idx[anchors[s]] >= 4) {
			for (int c = 0; c < 3; c++) {
				std::swap(q0[s][c], q1[s][c]);
			}
			for (int i = 0; i < 16; i++) {
				if (((mask >> i) & 1) == s) {
					idx[i] = static_cast<uint8_t>(7 - idx[i]);
				}
			}
		}
	}

	BitWriter128 bw;
	bw.write(1u << 1, 2); // Mode 1: 01
	bw.write(static_cast<uint32_t>(p_part), 6);
	for (int c = 0; c < 3; c++) {
		for (int s = 0; s < 2; s++) {
			bw.write(q0[s][c] >> 2, 6);
			bw.write(q1[s][c] >> 2, 6);
		}
	}
	bw.write(pbit[0], 1);
	bw.write(pbit[1], 1);
	for (int i = 0; i < 16; i++) {
		const bool is_anchor = (i == 0 || i == anchors[1]);
		bw.write(idx[i], is_anchor ? 2 : 3);
	}
	bw.store(r_out);
	return sse;
}

float encode_bc7_block(const uint8_t p_rgba[64], uint8_t r_out[16]) {
	float best_sse = encode_bc7_mode6_block(p_rgba, r_out);
	bool is_opaque = true;
	for (int i = 0; i < 16; i++) {
		if (p_rgba[i * 4 + 3] != 255) {
			is_opaque = false;
			break;
		}
	}
	if (is_opaque && best_sse > 480.0f) {
		uint8_t cand[16];
		for (int p = 0; p < 64; p++) {
			const float sse = encode_bc7_mode1_partition(p_rgba, p, cand);
			if (sse < best_sse) {
				best_sse = sse;
				std::memcpy(r_out, cand, 16);
			}
		}
	}
	return best_sse;
}

float block_sse_rgba(const uint8_t p_a[64], const uint8_t p_b[64]) {
	float sse = 0.0f;
	for (int i = 0; i < 64; i++) {
		const float d = static_cast<float>(p_a[i]) - static_cast<float>(p_b[i]);
		sse += d * d;
	}
	return sse;
}

float block_sse_rgtc(const float p_src[16], const uint8_t p_dec[16]) {
	float sse = 0.0f;
	for (int i = 0; i < 16; i++) {
		const float d = p_src[i] - static_cast<float>(p_dec[i]);
		sse += d * d;
	}
	return sse;
}

void apply_rdo_bc7(const uint8_t *p_rgba8, int p_w, int p_h, float p_lambda, Vector<uint8_t> &r_out) {
	const int bx_count = (p_w + 3) / 4;
	const int by_count = (p_h + 3) / 4;
	r_out.resize(bx_count * by_count * 16);
	uint8_t *dst = r_out.ptrw();

	const float max_block_sse = p_lambda * 640.0f;
	const float bonus = p_lambda * 480.0f;

	std::array<std::array<uint8_t, 16>, 16> history{};
	std::array<std::array<uint8_t, 64>, 16> history_dec{};
	int history_count = 0;
	int history_cursor = 0;

	for (int by = 0; by < by_count; by++) {
		for (int bx = 0; bx < bx_count; bx++) {
			uint8_t src[64];
			extract_block_rgba8(p_rgba8, p_w, p_h, bx, by, src);
			uint8_t best_blk[16];
			const float base_sse = encode_bc7_block(src, best_blk);
			float best_score = base_sse;

			if (p_lambda > 0.0f) {
				for (int h = 0; h < history_count; h++) {
					const float sse = block_sse_rgba(src, history_dec[h].data());
					if (sse <= base_sse + max_block_sse && (sse - bonus) < best_score) {
						best_score = sse - bonus;
						std::memcpy(best_blk, history[h].data(), 16);
					}
				}
			}

			std::memcpy(dst + (by * bx_count + bx) * 16, best_blk, 16);
			if (p_lambda > 0.0f) {
				std::memcpy(history[history_cursor].data(), best_blk, 16);
				decode_bc7_block(best_blk, history_dec[history_cursor].data());
				history_cursor = (history_cursor + 1) & 15;
				history_count = std::min(16, history_count + 1);
			}
		}
	}
}

void encode_rgtc_channel_plane(const float *p_vals_grid, int p_w, int p_h, int p_stride_blocks_bytes, int p_chan_offset, float p_lambda, float p_max_chan_mul, uint8_t *r_dst) {
	const int bx_count = (p_w + 3) / 4;
	const int by_count = (p_h + 3) / 4;
	const float max_chan_sse = p_lambda * p_max_chan_mul;
	const float bonus = p_lambda * 85.0f;

	std::array<std::array<uint8_t, 8>, 16> history{};
	std::array<std::array<uint8_t, 16>, 16> history_dec{};
	int history_count = 0;
	int history_cursor = 0;

	for (int by = 0; by < by_count; by++) {
		for (int bx = 0; bx < bx_count; bx++) {
			float vals[16];
			for (int py = 0; py < 4; py++) {
				const int sy = std::min(p_h - 1, by * 4 + py);
				for (int px = 0; px < 4; px++) {
					const int sx = std::min(p_w - 1, bx * 4 + px);
					vals[py * 4 + px] = p_vals_grid[sy * p_w + sx];
				}
			}

			uint8_t best_blk[8];
			const float base_sse = encode_bc4_block(vals, best_blk);
			float best_score = base_sse;

			if (p_lambda > 0.0f) {
				for (int h = 0; h < history_count; h++) {
					const float sse = block_sse_rgtc(vals, history_dec[h].data());
					if (sse <= base_sse + max_chan_sse && (sse - bonus) < best_score) {
						best_score = sse - bonus;
						std::memcpy(best_blk, history[h].data(), 8);
					}
				}
			}

			std::memcpy(r_dst + (by * bx_count + bx) * p_stride_blocks_bytes + p_chan_offset, best_blk, 8);
			if (p_lambda > 0.0f) {
				std::memcpy(history[history_cursor].data(), best_blk, 8);
				decode_bc4_block(best_blk, history_dec[history_cursor].data());
				history_cursor = (history_cursor + 1) & 15;
				history_count = std::min(16, history_count + 1);
			}
		}
	}
}

} // namespace

void encode_mip_rgba8(const uint8_t *p_rgba8, int p_width, int p_height, BakeFormat p_format, float p_rdo_lambda, Vector<uint8_t> &r_out) {
	const int w = std::max(1, p_width);
	const int h = std::max(1, p_height);
	const int bx_count = (w + 3) / 4;
	const int by_count = (h + 3) / 4;

	switch (p_format) {
		case FORMAT_RGBA8: {
			r_out.resize(w * h * 4);
			std::memcpy(r_out.ptrw(), p_rgba8, static_cast<size_t>(w) * h * 4);
		} break;
		case FORMAT_R16: {
			r_out.resize(w * h * 2);
			uint8_t *dst = r_out.ptrw();
			for (int i = 0; i < w * h; i++) {
				const uint16_t v = static_cast<uint16_t>(p_rgba8[i * 4 + 0]) * 257u;
				dst[i * 2 + 0] = static_cast<uint8_t>(v & 0xFFu);
				dst[i * 2 + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
			}
		} break;
		case FORMAT_R32F: {
			r_out.resize(w * h * 4);
			float *dst = reinterpret_cast<float *>(r_out.ptrw());
			for (int i = 0; i < w * h; i++) {
				dst[i] = static_cast<float>(p_rgba8[i * 4 + 0]) / 255.0f;
			}
		} break;
		case FORMAT_BC1: {
			r_out.resize(bx_count * by_count * 8);
			uint8_t *dst = r_out.ptrw();
			for (int by = 0; by < by_count; by++) {
				for (int bx = 0; bx < bx_count; bx++) {
					uint8_t blk[64];
					extract_block_rgba8(p_rgba8, w, h, bx, by, blk);
					encode_bc1_color_block(blk, dst + (by * bx_count + bx) * 8);
				}
			}
		} break;
		case FORMAT_BC2: {
			r_out.resize(bx_count * by_count * 16);
			uint8_t *dst = r_out.ptrw();
			for (int by = 0; by < by_count; by++) {
				for (int bx = 0; bx < bx_count; bx++) {
					uint8_t blk[64];
					extract_block_rgba8(p_rgba8, w, h, bx, by, blk);
					encode_bc2_block(blk, dst + (by * bx_count + bx) * 16);
				}
			}
		} break;
		case FORMAT_BC3: {
			r_out.resize(bx_count * by_count * 16);
			uint8_t *dst = r_out.ptrw();
			for (int by = 0; by < by_count; by++) {
				for (int bx = 0; bx < bx_count; bx++) {
					uint8_t blk[64];
					extract_block_rgba8(p_rgba8, w, h, bx, by, blk);
					encode_bc3_block(blk, dst + (by * bx_count + bx) * 16);
				}
			}
		} break;
		case FORMAT_BC4: {
			Vector<float> r_plane;
			r_plane.resize(w * h);
			float *rp = r_plane.ptrw();
			for (int i = 0; i < w * h; i++) {
				rp[i] = static_cast<float>(p_rgba8[i * 4 + 0]);
			}
			r_out.resize(bx_count * by_count * 8);
			encode_rgtc_channel_plane(rp, w, h, 8, 0, p_rdo_lambda, 120.0f, r_out.ptrw());
		} break;
		case FORMAT_BC5: {
			Vector<float> r_plane, g_plane;
			r_plane.resize(w * h);
			g_plane.resize(w * h);
			float *rp = r_plane.ptrw();
			float *gp = g_plane.ptrw();
			for (int i = 0; i < w * h; i++) {
				rp[i] = static_cast<float>(p_rgba8[i * 4 + 0]);
				gp[i] = static_cast<float>(p_rgba8[i * 4 + 1]);
			}
			r_out.resize(bx_count * by_count * 16);
			encode_rgtc_channel_plane(rp, w, h, 16, 0, p_rdo_lambda, 28.0f, r_out.ptrw());
			encode_rgtc_channel_plane(gp, w, h, 16, 8, p_rdo_lambda, 28.0f, r_out.ptrw());
		} break;
		case FORMAT_BC7: {
			apply_rdo_bc7(p_rgba8, w, h, p_rdo_lambda, r_out);
		} break;
	}
}

void encode_bc4_from_float(const float *p_values, int p_width, int p_height, float p_rdo_lambda, Vector<uint8_t> &r_out) {
	const int w = std::max(1, p_width);
	const int h = std::max(1, p_height);
	const int bx_count = (w + 3) / 4;
	const int by_count = (h + 3) / 4;
	Vector<float> scaled;
	scaled.resize(w * h);
	float *sp = scaled.ptrw();
	for (int i = 0; i < w * h; i++) {
		const float c = p_values[i] < 0.0f ? 0.0f : (p_values[i] > 1.0f ? 1.0f : p_values[i]);
		sp[i] = c * 255.0f;
	}
	r_out.resize(bx_count * by_count * 8);
	encode_rgtc_channel_plane(sp, w, h, 8, 0, p_rdo_lambda, 120.0f, r_out.ptrw());
}

void decode_bc1_block(const uint8_t p_block[8], uint8_t r_rgba[64]) {
	const uint16_t c0 = static_cast<uint16_t>(p_block[0] | (p_block[1] << 8));
	const uint16_t c1 = static_cast<uint16_t>(p_block[2] | (p_block[3] << 8));
	uint8_t pal[4][4];
	unpack_rgb565(c0, pal[0][0], pal[0][1], pal[0][2]);
	unpack_rgb565(c1, pal[1][0], pal[1][1], pal[1][2]);
	pal[0][3] = 255;
	pal[1][3] = 255;
	if (c0 > c1) {
		for (int ch = 0; ch < 3; ch++) {
			pal[2][ch] = static_cast<uint8_t>((2 * pal[0][ch] + pal[1][ch] + 1) / 3);
			pal[3][ch] = static_cast<uint8_t>((pal[0][ch] + 2 * pal[1][ch] + 1) / 3);
		}
		pal[2][3] = 255;
		pal[3][3] = 255;
	} else {
		for (int ch = 0; ch < 3; ch++) {
			pal[2][ch] = static_cast<uint8_t>((pal[0][ch] + pal[1][ch]) / 2);
			pal[3][ch] = 0;
		}
		pal[2][3] = 255;
		pal[3][3] = 0;
	}

	const uint32_t idx = static_cast<uint32_t>(p_block[4]) |
			(static_cast<uint32_t>(p_block[5]) << 8) |
			(static_cast<uint32_t>(p_block[6]) << 16) |
			(static_cast<uint32_t>(p_block[7]) << 24);
	for (int i = 0; i < 16; i++) {
		const uint32_t k = (idx >> (i * 2)) & 3u;
		std::memcpy(r_rgba + i * 4, pal[k], 4);
	}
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

void decode_bc3_block(const uint8_t p_block[16], uint8_t r_rgba[64]) {
	uint8_t alpha[16];
	decode_bc4_block(p_block, alpha);
	decode_bc1_block(p_block + 8, r_rgba);
	for (int i = 0; i < 16; i++) {
		r_rgba[i * 4 + 3] = alpha[i];
	}
}

void decode_bc7_block(const uint8_t p_block[16], uint8_t r_rgba[64]) {
	BitReader128 br(p_block);
	int mode = 0;
	while (mode < 8 && br.read(1) == 0) {
		mode++;
	}
	if (mode == 6) {
		uint8_t e0[4], e1[4];
		for (int c = 0; c < 4; c++) {
			e0[c] = static_cast<uint8_t>(br.read(7) << 1);
			e1[c] = static_cast<uint8_t>(br.read(7) << 1);
		}
		const uint8_t p0 = static_cast<uint8_t>(br.read(1));
		const uint8_t p1 = static_cast<uint8_t>(br.read(1));
		for (int c = 0; c < 4; c++) {
			e0[c] |= p0;
			e1[c] |= p1;
		}
		for (int i = 0; i < 16; i++) {
			const uint32_t k = br.read(i == 0 ? 3 : 4);
			for (int c = 0; c < 4; c++) {
				r_rgba[i * 4 + c] = bc7_interp(e0[c], e1[c], kBc7Weights4[k]);
			}
		}
		return;
	}
	if (mode == 1) {
		const uint32_t part = br.read(6);
		const uint16_t mask = kBc7Part2Masks[part];
		const int anchor1 = kBc7Part2Anchors[part];
		uint8_t e0[2][3], e1[2][3];
		for (int c = 0; c < 3; c++) {
			for (int s = 0; s < 2; s++) {
				e0[s][c] = static_cast<uint8_t>(br.read(6));
				e1[s][c] = static_cast<uint8_t>(br.read(6));
			}
		}
		const uint8_t pbit[2] = { static_cast<uint8_t>(br.read(1)), static_cast<uint8_t>(br.read(1)) };
		for (int s = 0; s < 2; s++) {
			for (int c = 0; c < 3; c++) {
				e0[s][c] = static_cast<uint8_t>((e0[s][c] << 2) | (pbit[s] << 1) | (e0[s][c] >> 5));
				e1[s][c] = static_cast<uint8_t>((e1[s][c] << 2) | (pbit[s] << 1) | (e1[s][c] >> 5));
			}
		}
		for (int i = 0; i < 16; i++) {
			const int s = (mask >> i) & 1;
			const uint32_t k = br.read((i == 0 || i == anchor1) ? 2 : 3);
			for (int c = 0; c < 3; c++) {
				r_rgba[i * 4 + c] = bc7_interp(e0[s][c], e1[s][c], kBc7Weights3[k]);
			}
			r_rgba[i * 4 + 3] = 255;
		}
		return;
	}
	std::memset(r_rgba, 0, 64);
}

} // namespace GardenBaker
