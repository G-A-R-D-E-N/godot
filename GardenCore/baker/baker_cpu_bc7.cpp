/**************************************************************************/
/*  baker_cpu_bc7.cpp                                                     */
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

constexpr uint8_t kBc7Weights4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };
constexpr uint8_t kBc7Weights3[8] = { 0, 9, 18, 27, 37, 46, 55, 64 };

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
		uint64_t v = (pos < 64) ? (lo >> pos) : (hi >> (pos - 64));
		if (pos < 64 && pos + p_bits > 64) {
			v |= (hi << (64 - pos));
		}
		pos += p_bits;
		return static_cast<uint32_t>(v & ((1ull << p_bits) - 1ull));
	}
};

inline uint8_t bc7_interp(uint8_t p_e0, uint8_t p_e1, uint8_t p_w) {
	return static_cast<uint8_t>(((64 - p_w) * p_e0 + p_w * p_e1 + 32) >> 6);
}

void fit_rgba_pca_endpoints(const uint8_t p_rgba[64], uint8_t r_ep0[4], uint8_t r_ep1[4]) {
	float mean[4] = {};
	for (int i = 0; i < 16; i++) {
		for (int c = 0; c < 4; c++) {
			mean[c] += p_rgba[i * 4 + c];
		}
	}
	for (int c = 0; c < 4; c++) {
		mean[c] *= (1.0f / 16.0f);
	}

	float cov[4][4] = {};
	for (int i = 0; i < 16; i++) {
		const float d0 = p_rgba[i * 4 + 0] - mean[0];
		const float d1 = p_rgba[i * 4 + 1] - mean[1];
		const float d2 = p_rgba[i * 4 + 2] - mean[2];
		const float d3 = p_rgba[i * 4 + 3] - mean[3];
		cov[0][0] += d0 * d0;
		cov[0][1] += d0 * d1;
		cov[0][2] += d0 * d2;
		cov[0][3] += d0 * d3;
		cov[1][1] += d1 * d1;
		cov[1][2] += d1 * d2;
		cov[1][3] += d1 * d3;
		cov[2][2] += d2 * d2;
		cov[2][3] += d2 * d3;
		cov[3][3] += d3 * d3;
	}
	cov[1][0] = cov[0][1];
	cov[2][0] = cov[0][2];
	cov[2][1] = cov[1][2];
	cov[3][0] = cov[0][3];
	cov[3][1] = cov[1][3];
	cov[3][2] = cov[2][3];

	float axis[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
	for (int it = 0; it < 4; it++) {
		float next[4] = {};
		for (int r = 0; r < 4; r++) {
			next[r] = cov[r][0] * axis[0] + cov[r][1] * axis[1] + cov[r][2] * axis[2] + cov[r][3] * axis[3];
		}
		const float len = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2] + next[3] * next[3]);
		if (len <= 1e-6f) {
			int best = 0;
			for (int c = 1; c < 4; c++) {
				if (cov[c][c] > cov[best][best]) {
					best = c;
				}
			}
			for (int c = 0; c < 4; c++) {
				axis[c] = (c == best) ? 1.0f : 0.0f;
			}
			if (cov[best][best] <= 1e-6f) {
				break;
			}
			continue;
		}
		for (int c = 0; c < 4; c++) {
			axis[c] = next[c] / len;
		}
	}

	float min_t = 1e30f, max_t = -1e30f;
	int min_i = 0, max_i = 0;
	for (int i = 0; i < 16; i++) {
		const float t = (p_rgba[i * 4 + 0] - mean[0]) * axis[0] + (p_rgba[i * 4 + 1] - mean[1]) * axis[1] +
				(p_rgba[i * 4 + 2] - mean[2]) * axis[2] + (p_rgba[i * 4 + 3] - mean[3]) * axis[3];
		if (t < min_t) {
			min_t = t;
			min_i = i;
		}
		if (t > max_t) {
			max_t = t;
			max_i = i;
		}
	}
	for (int c = 0; c < 4; c++) {
		r_ep0[c] = p_rgba[min_i * 4 + c];
		r_ep1[c] = p_rgba[max_i * 4 + c];
	}
}

float assign_mode6_indices(const uint8_t p_rgba[64], const uint8_t p_q0[4], const uint8_t p_q1[4], uint8_t r_idx[16]) {
	uint8_t pal[16][4];
	for (int k = 0; k < 16; k++) {
		const uint8_t w = kBc7Weights4[k];
		pal[k][0] = bc7_interp(p_q0[0], p_q1[0], w);
		pal[k][1] = bc7_interp(p_q0[1], p_q1[1], w);
		pal[k][2] = bc7_interp(p_q0[2], p_q1[2], w);
		pal[k][3] = bc7_interp(p_q0[3], p_q1[3], w);
	}
	float sse = 0.0f;
	for (int i = 0; i < 16; i++) {
		const int r = static_cast<int>(p_rgba[i * 4 + 0]);
		const int g = static_cast<int>(p_rgba[i * 4 + 1]);
		const int b = static_cast<int>(p_rgba[i * 4 + 2]);
		const int a = static_cast<int>(p_rgba[i * 4 + 3]);
		int best_k = 0;
		int best_err = 1 << 30;
		for (int k = 0; k < 16; k++) {
			const int d0 = r - pal[k][0];
			const int d1 = g - pal[k][1];
			const int d2 = b - pal[k][2];
			const int d3 = a - pal[k][3];
			const int err = d0 * d0 + d1 * d1 + d2 * d2 + d3 * d3;
			if (err < best_err) {
				best_err = err;
				best_k = k;
			}
		}
		r_idx[i] = static_cast<uint8_t>(best_k);
		sse += static_cast<float>(best_err);
	}
	return sse;
}

float encode_bc7_mode6_block(const uint8_t p_rgba[64], uint8_t r_out[16]) {
	uint8_t ep0[4], ep1[4];
	fit_rgba_pca_endpoints(p_rgba, ep0, ep1);

	uint8_t p0 = (ep0[0] + ep0[1] + ep0[2] + ep0[3]) & 1u;
	uint8_t p1 = (ep1[0] + ep1[1] + ep1[2] + ep1[3]) & 1u;
	uint8_t q0[4], q1[4];
	for (int c = 0; c < 4; c++) {
		q0[c] = static_cast<uint8_t>((ep0[c] & 0xFEu) | p0);
		q1[c] = static_cast<uint8_t>((ep1[c] & 0xFEu) | p1);
	}

	uint8_t idx[16];
	const float sse = assign_mode6_indices(p_rgba, q0, q1, idx);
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
	bw.write(1u << 6, 7);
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

struct Bc7Mode1Candidate {
	int part = -1;
	uint8_t q0[2][3] = {};
	uint8_t q1[2][3] = {};
	uint8_t pbit[2] = {};
	uint8_t idx[16] = {};
};

void compute_mode1_both_subset_bounds(const uint8_t p_rgba[64], uint16_t p_mask, uint8_t r_q0[2][3], uint8_t r_q1[2][3], uint8_t r_pbit[2]) {
	uint8_t lo[2][3] = { { 255, 255, 255 }, { 255, 255, 255 } };
	uint8_t hi[2][3] = { { 0, 0, 0 }, { 0, 0, 0 } };
	for (int i = 0; i < 16; i++) {
		const int s = (p_mask >> i) & 1;
		for (int c = 0; c < 3; c++) {
			const uint8_t v = p_rgba[i * 4 + c];
			lo[s][c] = std::min(lo[s][c], v);
			hi[s][c] = std::max(hi[s][c], v);
		}
	}
	for (int s = 0; s < 2; s++) {
		r_pbit[s] = static_cast<uint8_t>(((lo[s][0] + hi[s][0] + lo[s][1] + hi[s][1]) >> 2) & 1u);
		for (int c = 0; c < 3; c++) {
			const uint8_t v0 = static_cast<uint8_t>((lo[s][c] >> 2) & 0x3Fu);
			const uint8_t v1 = static_cast<uint8_t>((hi[s][c] >> 2) & 0x3Fu);
			r_q0[s][c] = static_cast<uint8_t>((v0 << 2) | (r_pbit[s] << 1) | (v0 >> 5));
			r_q1[s][c] = static_cast<uint8_t>((v1 << 2) | (r_pbit[s] << 1) | (v1 >> 5));
		}
	}
}

bool try_bc7_mode1_partition(const uint8_t p_rgba[64], int p_part, float &r_best_sse, Bc7Mode1Candidate &r_best) {
	const uint16_t mask = kBc7Part2Masks[p_part];
	uint8_t q0[2][3], q1[2][3], pbit[2];
	compute_mode1_both_subset_bounds(p_rgba, mask, q0, q1, pbit);

	uint8_t pal[2][8][3];
	for (int s = 0; s < 2; s++) {
		for (int k = 0; k < 8; k++) {
			const uint8_t w = kBc7Weights3[k];
			pal[s][k][0] = bc7_interp(q0[s][0], q1[s][0], w);
			pal[s][k][1] = bc7_interp(q0[s][1], q1[s][1], w);
			pal[s][k][2] = bc7_interp(q0[s][2], q1[s][2], w);
		}
	}

	uint8_t idx[16];
	float sse = 0.0f;
	for (int i = 0; i < 16; i++) {
		const int s = (mask >> i) & 1;
		const int r = static_cast<int>(p_rgba[i * 4 + 0]);
		const int g = static_cast<int>(p_rgba[i * 4 + 1]);
		const int b = static_cast<int>(p_rgba[i * 4 + 2]);
		int best_k = 0;
		int best_err = 1 << 30;
		for (int k = 0; k < 8; k++) {
			const int d0 = r - pal[s][k][0];
			const int d1 = g - pal[s][k][1];
			const int d2 = b - pal[s][k][2];
			const int err = d0 * d0 + d1 * d1 + d2 * d2;
			if (err < best_err) {
				best_err = err;
				best_k = k;
			}
		}
		idx[i] = static_cast<uint8_t>(best_k);
		sse += static_cast<float>(best_err);
		if (sse >= r_best_sse) {
			return false;
		}
	}

	r_best_sse = sse;
	r_best.part = p_part;
	std::memcpy(r_best.q0, q0, sizeof(q0));
	std::memcpy(r_best.q1, q1, sizeof(q1));
	r_best.pbit[0] = pbit[0];
	r_best.pbit[1] = pbit[1];
	std::memcpy(r_best.idx, idx, 16);
	return true;
}

void pack_bc7_mode1_candidate(Bc7Mode1Candidate &r_cand, uint8_t r_out[16]) {
	const uint16_t mask = kBc7Part2Masks[r_cand.part];
	const int anchors[2] = { 0, kBc7Part2Anchors[r_cand.part] };
	for (int s = 0; s < 2; s++) {
		if (r_cand.idx[anchors[s]] < 4) {
			continue;
		}
		for (int c = 0; c < 3; c++) {
			std::swap(r_cand.q0[s][c], r_cand.q1[s][c]);
		}
		for (int i = 0; i < 16; i++) {
			if (((mask >> i) & 1) == s) {
				r_cand.idx[i] = static_cast<uint8_t>(7 - r_cand.idx[i]);
			}
		}
	}

	BitWriter128 bw;
	bw.write(1u << 1, 2);
	bw.write(static_cast<uint32_t>(r_cand.part), 6);
	for (int c = 0; c < 3; c++) {
		for (int s = 0; s < 2; s++) {
			bw.write(r_cand.q0[s][c] >> 2, 6);
			bw.write(r_cand.q1[s][c] >> 2, 6);
		}
	}
	bw.write(r_cand.pbit[0], 1);
	bw.write(r_cand.pbit[1], 1);
	for (int i = 0; i < 16; i++) {
		bw.write(r_cand.idx[i], (i == 0 || i == anchors[1]) ? 2 : 3);
	}
	bw.store(r_out);
}

} // namespace

float encode_bc7_block(const uint8_t p_rgba[64], uint8_t r_out[16]) {
	float best_sse = encode_bc7_mode6_block(p_rgba, r_out);
	bool is_opaque = true;
	for (int i = 0; i < 16; i++) {
		if (p_rgba[i * 4 + 3] != 255) {
			is_opaque = false;
			break;
		}
	}
	if (!is_opaque || best_sse <= 480.0f) {
		return best_sse;
	}
	Bc7Mode1Candidate best_cand;
	for (int p = 0; p < 64; p++) {
		try_bc7_mode1_partition(p_rgba, p, best_sse, best_cand);
	}
	if (best_cand.part >= 0) {
		pack_bc7_mode1_candidate(best_cand, r_out);
	}
	return best_sse;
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
