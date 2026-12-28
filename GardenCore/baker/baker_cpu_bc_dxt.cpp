/**************************************************************************/
/*  baker_cpu_bc_dxt.cpp                                                  */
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
#include <utility>

namespace GardenBaker {

namespace {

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

void build_bc1_palette(uint16_t p_c0, uint16_t p_c1, uint8_t r_pal[4][4]) {
	unpack_rgb565(p_c0, r_pal[0][0], r_pal[0][1], r_pal[0][2]);
	unpack_rgb565(p_c1, r_pal[1][0], r_pal[1][1], r_pal[1][2]);
	r_pal[0][3] = 255;
	r_pal[1][3] = 255;
	if (p_c0 > p_c1) {
		for (int ch = 0; ch < 3; ch++) {
			r_pal[2][ch] = static_cast<uint8_t>((2 * r_pal[0][ch] + r_pal[1][ch] + 1) / 3);
			r_pal[3][ch] = static_cast<uint8_t>((r_pal[0][ch] + 2 * r_pal[1][ch] + 1) / 3);
		}
		r_pal[2][3] = 255;
		r_pal[3][3] = 255;
		return;
	}
	for (int ch = 0; ch < 3; ch++) {
		r_pal[2][ch] = static_cast<uint8_t>((r_pal[0][ch] + r_pal[1][ch]) / 2);
		r_pal[3][ch] = 0;
	}
	r_pal[2][3] = 255;
	r_pal[3][3] = 0;
}

void fit_rgb_pca_axis(const uint8_t p_rgba[64], float r_mean[3], float r_axis[3]) {
	r_mean[0] = r_mean[1] = r_mean[2] = 0.0f;
	for (int i = 0; i < 16; i++) {
		r_mean[0] += p_rgba[i * 4 + 0];
		r_mean[1] += p_rgba[i * 4 + 1];
		r_mean[2] += p_rgba[i * 4 + 2];
	}
	r_mean[0] *= (1.0f / 16.0f);
	r_mean[1] *= (1.0f / 16.0f);
	r_mean[2] *= (1.0f / 16.0f);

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

	r_axis[0] = r_axis[1] = r_axis[2] = 0.57735f;
	for (int it = 0; it < 8; it++) {
		const float nx = cov[0] * r_axis[0] + cov[1] * r_axis[1] + cov[2] * r_axis[2];
		const float ny = cov[1] * r_axis[0] + cov[3] * r_axis[1] + cov[4] * r_axis[2];
		const float nz = cov[2] * r_axis[0] + cov[4] * r_axis[1] + cov[5] * r_axis[2];
		const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
		if (len <= 1e-6f) {
			// Recover when seed is orthogonal to variance (e.g. chroma-only gradient).
			const float diag[3] = { cov[0], cov[3], cov[5] };
			const int best = (diag[1] > diag[0]) ? ((diag[2] > diag[1]) ? 2 : 1) : ((diag[2] > diag[0]) ? 2 : 0);
			r_axis[0] = (best == 0) ? 1.0f : 0.0f;
			r_axis[1] = (best == 1) ? 1.0f : 0.0f;
			r_axis[2] = (best == 2) ? 1.0f : 0.0f;
			if (diag[best] <= 1e-6f) {
				break;
			}
			continue;
		}
		r_axis[0] = nx / len;
		r_axis[1] = ny / len;
		r_axis[2] = nz / len;
	}
}

uint32_t assign_bc1_indices(const uint8_t p_rgba[64], const uint8_t p_pal[4][4], int p_pal_n) {
	uint32_t indices = 0;
	for (int i = 0; i < 16; i++) {
		int best_k = 0;
		int best_err = 1 << 30;
		for (int k = 0; k < p_pal_n; k++) {
			const int dr = static_cast<int>(p_rgba[i * 4 + 0]) - p_pal[k][0];
			const int dg = static_cast<int>(p_rgba[i * 4 + 1]) - p_pal[k][1];
			const int db = static_cast<int>(p_rgba[i * 4 + 2]) - p_pal[k][2];
			const int err = dr * dr + dg * dg + db * db;
			if (err < best_err) {
				best_err = err;
				best_k = k;
			}
		}
		indices |= (static_cast<uint32_t>(best_k) << (i * 2));
	}
	return indices;
}

bool refit_bc1_endpoints(const uint8_t p_rgba[64], uint32_t p_indices, uint16_t &r_c0, uint16_t &r_c1) {
	const float w0_tbl[4] = { 1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f };
	float a00 = 0.0f, a01 = 0.0f, a11 = 0.0f;
	float b0[3] = {}, b1[3] = {};
	for (int i = 0; i < 16; i++) {
		const float w0 = w0_tbl[(p_indices >> (i * 2)) & 3u];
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
		return false;
	}
	uint8_t nc0[3], nc1[3];
	for (int ch = 0; ch < 3; ch++) {
		nc0[ch] = bc_clamp_round_u8((a11 * b0[ch] - a01 * b1[ch]) / det);
		nc1[ch] = bc_clamp_round_u8((-a01 * b0[ch] + a00 * b1[ch]) / det);
	}
	uint16_t q0 = pack_rgb565(nc0[0], nc0[1], nc0[2]);
	uint16_t q1 = pack_rgb565(nc1[0], nc1[1], nc1[2]);
	if (q0 < q1) {
		std::swap(q0, q1);
	}
	if (q0 == r_c0 && q1 == r_c1) {
		return false;
	}
	r_c0 = q0;
	r_c1 = q1;
	return true;
}

} // namespace

void encode_bc1_color_block(const uint8_t p_rgba[64], uint8_t r_out[8]) {
	float mean[3], axis[3];
	fit_rgb_pca_axis(p_rgba, mean, axis);

	float min_t = 1e30f, max_t = -1e30f;
	int min_i = 0, max_i = 0;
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

	uint8_t pal[4][4];
	uint32_t indices = 0;
	if (c0 != c1) {
		bool dirty = true;
		for (int pass = 0; pass < 3; pass++) {
			build_bc1_palette(c0, c1, pal);
			indices = assign_bc1_indices(p_rgba, pal, (c0 > c1) ? 4 : 3);
			if (!refit_bc1_endpoints(p_rgba, indices, c0, c1)) {
				dirty = false;
				break;
			}
		}
		if (dirty) {
			build_bc1_palette(c0, c1, pal);
			indices = assign_bc1_indices(p_rgba, pal, (c0 > c1) ? 4 : 3);
		}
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

void decode_bc1_block(const uint8_t p_block[8], uint8_t r_rgba[64]) {
	const uint16_t c0 = static_cast<uint16_t>(p_block[0] | (p_block[1] << 8));
	const uint16_t c1 = static_cast<uint16_t>(p_block[2] | (p_block[3] << 8));
	uint8_t pal[4][4];
	build_bc1_palette(c0, c1, pal);

	const uint32_t idx = static_cast<uint32_t>(p_block[4]) |
			(static_cast<uint32_t>(p_block[5]) << 8) |
			(static_cast<uint32_t>(p_block[6]) << 16) |
			(static_cast<uint32_t>(p_block[7]) << 24);
	for (int i = 0; i < 16; i++) {
		std::memcpy(r_rgba + i * 4, pal[(idx >> (i * 2)) & 3u], 4);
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

} // namespace GardenBaker
