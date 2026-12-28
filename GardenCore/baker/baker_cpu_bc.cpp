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
#include "baker_cpu_bc_internal.h"

#include <array>
#include <cstring>

namespace GardenBaker {

namespace {

struct RgtcPlaneParams {
	const float *vals_grid = nullptr;
	const uint8_t *rgba8_src = nullptr;
	int src_chan = 0;
	int width = 0;
	int height = 0;
	int stride_bytes = 8;
	int chan_offset = 0;
	float lambda = 0.0f;
	float max_chan_mul = 120.0f;
};

struct Bc7RdoHistory {
	std::array<std::array<uint8_t, 16>, 16> blocks{};
	std::array<std::array<uint8_t, 64>, 16> decoded{};
	int count = 0;
	int cursor = 0;

	void push(const uint8_t p_blk[16]) {
		std::memcpy(blocks[cursor].data(), p_blk, 16);
		decode_bc7_block(p_blk, decoded[cursor].data());
		cursor = (cursor + 1) & 15;
		count = std::min(16, count + 1);
	}
};

struct RgtcRdoHistory {
	std::array<std::array<uint8_t, 8>, 16> blocks{};
	std::array<std::array<uint8_t, 16>, 16> decoded{};
	int count = 0;
	int cursor = 0;

	void push(const uint8_t p_blk[8]) {
		std::memcpy(blocks[cursor].data(), p_blk, 8);
		decode_bc4_block(p_blk, decoded[cursor].data());
		cursor = (cursor + 1) & 15;
		count = std::min(16, count + 1);
	}
};

float block_sse_rgba(const uint8_t p_a[64], const uint8_t p_b[64], float p_cutoff) {
	float sse = 0.0f;
	for (int i = 0; i < 64; i++) {
		const float d = static_cast<float>(p_a[i]) - static_cast<float>(p_b[i]);
		sse += d * d;
		if (sse > p_cutoff) {
			return sse;
		}
	}
	return sse;
}

float block_sse_rgtc(const float p_src[16], const uint8_t p_dec[16], float p_cutoff) {
	float sse = 0.0f;
	for (int i = 0; i < 16; i++) {
		const float d = p_src[i] - static_cast<float>(p_dec[i]);
		sse += d * d;
		if (sse > p_cutoff) {
			return sse;
		}
	}
	return sse;
}

void extract_rgtc_block(const RgtcPlaneParams &p_cfg, int p_bx, int p_by, float r_vals[16]) {
	if (p_cfg.rgba8_src != nullptr) {
		for (int py = 0; py < 4; py++) {
			const int sy = std::min(p_cfg.height - 1, p_by * 4 + py);
			const int row = sy * p_cfg.width;
			for (int px = 0; px < 4; px++) {
				const int sx = std::min(p_cfg.width - 1, p_bx * 4 + px);
				r_vals[py * 4 + px] = static_cast<float>(p_cfg.rgba8_src[(row + sx) * 4 + p_cfg.src_chan]);
			}
		}
		return;
	}
	for (int py = 0; py < 4; py++) {
		const int sy = std::min(p_cfg.height - 1, p_by * 4 + py);
		const int row = sy * p_cfg.width;
		for (int px = 0; px < 4; px++) {
			const int sx = std::min(p_cfg.width - 1, p_bx * 4 + px);
			r_vals[py * 4 + px] = p_cfg.vals_grid[row + sx];
		}
	}
}

void pick_best_rdo_bc7(const uint8_t p_src[64], float p_base_sse, float p_lambda, const Bc7RdoHistory &p_hist, uint8_t r_blk[16]) {
	if (p_lambda <= 0.0f) {
		return;
	}
	const float max_sse = p_base_sse + p_lambda * 640.0f;
	const float bonus = p_lambda * 480.0f;
	float best_score = p_base_sse;
	for (int h = 0; h < p_hist.count; h++) {
		const float cutoff = std::min(max_sse, best_score + bonus);
		const float sse = block_sse_rgba(p_src, p_hist.decoded[h].data(), cutoff);
		if (sse <= max_sse && (sse - bonus) < best_score) {
			best_score = sse - bonus;
			std::memcpy(r_blk, p_hist.blocks[h].data(), 16);
		}
	}
}

void pick_best_rdo_rgtc(const float p_vals[16], float p_base_sse, const RgtcPlaneParams &p_cfg, const RgtcRdoHistory &p_hist, uint8_t r_blk[8]) {
	if (p_cfg.lambda <= 0.0f) {
		return;
	}
	const float max_sse = p_base_sse + p_cfg.lambda * p_cfg.max_chan_mul;
	const float bonus = p_cfg.lambda * 85.0f;
	float best_score = p_base_sse;
	for (int h = 0; h < p_hist.count; h++) {
		const float cutoff = std::min(max_sse, best_score + bonus);
		const float sse = block_sse_rgtc(p_vals, p_hist.decoded[h].data(), cutoff);
		if (sse <= max_sse && (sse - bonus) < best_score) {
			best_score = sse - bonus;
			std::memcpy(r_blk, p_hist.blocks[h].data(), 8);
		}
	}
}

void encode_bc7_plane(const uint8_t *p_rgba8, int p_w, int p_h, float p_lambda, Vector<uint8_t> &r_out) {
	const int bx_count = (p_w + 3) / 4;
	const int by_count = (p_h + 3) / 4;
	r_out.resize(bx_count * by_count * 16);
	uint8_t *dst = r_out.ptrw();
	Bc7RdoHistory hist;

	for (int by = 0; by < by_count; by++) {
		for (int bx = 0; bx < bx_count; bx++) {
			uint8_t src[64];
			bc_extract_block_rgba8(p_rgba8, p_w, p_h, bx, by, src);
			uint8_t best_blk[16];
			const float base_sse = encode_bc7_block(src, best_blk);
			pick_best_rdo_bc7(src, base_sse, p_lambda, hist, best_blk);
			std::memcpy(dst + (by * bx_count + bx) * 16, best_blk, 16);
			if (p_lambda > 0.0f) {
				hist.push(best_blk);
			}
		}
	}
}

void encode_rgtc_plane(const RgtcPlaneParams &p_cfg, uint8_t *r_dst) {
	const int bx_count = (p_cfg.width + 3) / 4;
	const int by_count = (p_cfg.height + 3) / 4;
	RgtcRdoHistory hist;

	for (int by = 0; by < by_count; by++) {
		for (int bx = 0; bx < bx_count; bx++) {
			float vals[16];
			extract_rgtc_block(p_cfg, bx, by, vals);
			uint8_t best_blk[8];
			const float base_sse = encode_bc4_block(vals, best_blk);
			pick_best_rdo_rgtc(vals, base_sse, p_cfg, hist, best_blk);
			std::memcpy(r_dst + (by * bx_count + bx) * p_cfg.stride_bytes + p_cfg.chan_offset, best_blk, 8);
			if (p_cfg.lambda > 0.0f) {
				hist.push(best_blk);
			}
		}
	}
}

void encode_dxt_plane(const uint8_t *p_rgba8, int p_w, int p_h, BakeFormat p_format, Vector<uint8_t> &r_out) {
	const int bx_count = (p_w + 3) / 4;
	const int by_count = (p_h + 3) / 4;
	const int blk_bytes = (p_format == FORMAT_BC1) ? 8 : 16;
	r_out.resize(bx_count * by_count * blk_bytes);
	uint8_t *dst = r_out.ptrw();

	for (int by = 0; by < by_count; by++) {
		for (int bx = 0; bx < bx_count; bx++) {
			uint8_t blk[64];
			bc_extract_block_rgba8(p_rgba8, p_w, p_h, bx, by, blk);
			uint8_t *out = dst + (by * bx_count + bx) * blk_bytes;
			if (p_format == FORMAT_BC1) {
				encode_bc1_color_block(blk, out);
			} else if (p_format == FORMAT_BC2) {
				encode_bc2_block(blk, out);
			} else {
				encode_bc3_block(blk, out);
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
		case FORMAT_BC1:
		case FORMAT_BC2:
		case FORMAT_BC3:
			encode_dxt_plane(p_rgba8, w, h, p_format, r_out);
			break;
		case FORMAT_BC4: {
			r_out.resize(bx_count * by_count * 8);
			encode_rgtc_plane({ nullptr, p_rgba8, 0, w, h, 8, 0, p_rdo_lambda, 120.0f }, r_out.ptrw());
		} break;
		case FORMAT_BC5: {
			r_out.resize(bx_count * by_count * 16);
			encode_rgtc_plane({ nullptr, p_rgba8, 0, w, h, 16, 0, p_rdo_lambda, 28.0f }, r_out.ptrw());
			encode_rgtc_plane({ nullptr, p_rgba8, 1, w, h, 16, 8, p_rdo_lambda, 28.0f }, r_out.ptrw());
		} break;
		case FORMAT_BC7:
			encode_bc7_plane(p_rgba8, w, h, p_rdo_lambda, r_out);
			break;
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
	encode_rgtc_plane({ sp, nullptr, 0, w, h, 8, 0, p_rdo_lambda, 120.0f }, r_out.ptrw());
}

} // namespace GardenBaker
