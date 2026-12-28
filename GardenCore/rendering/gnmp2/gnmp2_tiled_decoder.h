/**************************************************************************/
/*  gnmp2_tiled_decoder.h                                                 */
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

#include "GardenCore/rendering/gnmp2/gnmp2_loader.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace RendererRD::Gnmp2 {

static constexpr uint32_t GNMP2_TILE_INTERIOR = 1024u;
static constexpr uint32_t GNMP2_TILE_HALO = 32u;
static constexpr uint32_t GNMP2_TILE_MAX_PADDED = GNMP2_TILE_INTERIOR + 2u * GNMP2_TILE_HALO;

struct Gnmp2TileRect {
	uint32_t dst_x = 0;
	uint32_t dst_y = 0;
	uint32_t dst_w = 0;
	uint32_t dst_h = 0;
	uint32_t src_x = 0;
	uint32_t src_y = 0;
	uint32_t src_w = 0;
	uint32_t src_h = 0;
	uint32_t crop_x = 0;
	uint32_t crop_y = 0;
};

struct Gnmp2ScratchBudget {
	uint64_t f4_pingpong_bytes = 0;
	uint64_t f2_pingpong_bytes = 0;
	uint64_t f1_temp_bytes = 0;
	uint64_t pbr_tile_bytes = 0;
	uint64_t total_bytes = 0;
};

inline std::vector<Gnmp2TileRect> build_zero_seam_tile_schedule(
		uint32_t full_w,
		uint32_t full_h,
		uint32_t tile_interior = GNMP2_TILE_INTERIOR,
		uint32_t halo = GNMP2_TILE_HALO) {
	std::vector<Gnmp2TileRect> tiles;
	if (full_w == 0u || full_h == 0u || tile_interior == 0u) {
		return tiles;
	}
	const size_t nx = (static_cast<size_t>(full_w) + tile_interior - 1u) / tile_interior;
	const size_t ny = (static_cast<size_t>(full_h) + tile_interior - 1u) / tile_interior;
	tiles.reserve(nx * ny);
	for (uint32_t y0 = 0; y0 < full_h; y0 += tile_interior) {
		const uint32_t y1 = std::min(full_h, y0 + tile_interior);
		const uint32_t sy0 = (y0 >= halo) ? (y0 - halo) : 0u;
		const uint32_t sy1 = std::min(full_h, y1 + halo);
		for (uint32_t x0 = 0; x0 < full_w; x0 += tile_interior) {
			const uint32_t x1 = std::min(full_w, x0 + tile_interior);
			const uint32_t sx0 = (x0 >= halo) ? (x0 - halo) : 0u;
			const uint32_t sx1 = std::min(full_w, x1 + halo);

			Gnmp2TileRect r;
			r.dst_x = x0;
			r.dst_y = y0;
			r.dst_w = x1 - x0;
			r.dst_h = y1 - y0;
			r.src_x = sx0;
			r.src_y = sy0;
			r.src_w = sx1 - sx0;
			r.src_h = sy1 - sy0;
			r.crop_x = x0 - sx0;
			r.crop_y = y0 - sy0;
			tiles.push_back(r);
		}
	}
	return tiles;
}

inline Gnmp2ScratchBudget compute_scratch_vram_budget(uint32_t hidden = 64u) {
	constexpr uint64_t max_pad = GNMP2_TILE_MAX_PADDED;
	constexpr uint64_t max_f2 = max_pad / 2u;
	constexpr uint64_t max_f4 = max_pad / 4u;
	constexpr uint64_t max_out = GNMP2_TILE_INTERIOR;
	constexpr uint64_t fp16_sz = 2u;

	Gnmp2ScratchBudget b{};
	b.f4_pingpong_bytes = 2u * max_f4 * max_f4 * hidden * fp16_sz;
	b.f2_pingpong_bytes = 2u * max_f2 * max_f2 * hidden * fp16_sz;
	b.f1_temp_bytes = 0u;
	b.pbr_tile_bytes = max_out * max_out * 10u * fp16_sz;
	b.total_bytes = b.f4_pingpong_bytes + b.f2_pingpong_bytes + b.f1_temp_bytes + b.pbr_tile_bytes;
	return b;
}

inline float fp16_to_f32(uint16_t h) {
	const uint32_t sign = (static_cast<uint32_t>(h & 0x8000u)) << 16u;
	const uint32_t exp = (h >> 10u) & 0x1Fu;
	const uint32_t mant = h & 0x03FFu;
	uint32_t bits = 0;
	if (exp == 0u) {
		if (mant == 0u) {
			bits = sign;
		} else {
			float v = static_cast<float>(mant) / 1024.0f * (1.0f / 16384.0f);
			return (h & 0x8000u) ? -v : v;
		}
	} else if (exp == 31u) {
		bits = sign | 0x7F800000u | (mant << 13u);
	} else {
		bits = sign | ((exp + 112u) << 23u) | (mant << 13u);
	}
	float out = 0.0f;
	std::memcpy(&out, &bits, sizeof(out));
	return out;
}

inline void resize_2x_half_pixel_cpu(const float *src, uint32_t ch, uint32_t h, uint32_t w, std::vector<float> &dst) {
	if (src == nullptr || ch == 0u || h == 0u || w == 0u) {
		dst.clear();
		return;
	}
	const uint32_t oh = h * 2u;
	const uint32_t ow = w * 2u;
	const size_t in_spatial = static_cast<size_t>(h) * w;
	const size_t out_spatial = static_cast<size_t>(oh) * ow;
	dst.resize(static_cast<size_t>(ch) * out_spatial);
	std::vector<uint32_t> x0_lut(ow);
	std::vector<uint32_t> x1_lut(ow);
	std::vector<float> wx_lut(ow);
	const float max_x = static_cast<float>(w - 1u);
	for (uint32_t x = 0u; x < ow; ++x) {
		const float fx = std::clamp((static_cast<float>(x) + 0.5f) * 0.5f - 0.5f, 0.0f, max_x);
		const uint32_t x0 = static_cast<uint32_t>(std::floor(fx));
		x0_lut[x] = x0;
		x1_lut[x] = std::min(x0 + 1u, w - 1u);
		wx_lut[x] = fx - static_cast<float>(x0);
	}
	const float max_y = static_cast<float>(h - 1u);
	for (uint32_t c = 0; c < ch; ++c) {
		const float *sp = src + static_cast<size_t>(c) * in_spatial;
		float *dp = dst.data() + static_cast<size_t>(c) * out_spatial;
		for (uint32_t y = 0u; y < oh; ++y) {
			const float fy = std::clamp((static_cast<float>(y) + 0.5f) * 0.5f - 0.5f, 0.0f, max_y);
			const uint32_t y0 = static_cast<uint32_t>(std::floor(fy));
			const uint32_t y1 = std::min(y0 + 1u, h - 1u);
			const float wy = fy - static_cast<float>(y0);
			const float *row0 = sp + static_cast<size_t>(y0) * w;
			const float *row1 = sp + static_cast<size_t>(y1) * w;
			float *drow = dp + static_cast<size_t>(y) * ow;
			for (uint32_t x = 0u; x < ow; ++x) {
				const uint32_t x0 = x0_lut[x];
				const uint32_t x1 = x1_lut[x];
				const float wx = wx_lut[x];
				const float v00 = row0[x0];
				const float v01 = row0[x1];
				const float v10 = row1[x0];
				const float v11 = row1[x1];
				const float v0 = v00 + (v01 - v00) * wx;
				const float v1 = v10 + (v11 - v10) * wx;
				drow[x] = v0 + (v1 - v0) * wy;
			}
		}
	}
}

struct Conv2dCpuCtx {
	const float *src;
	const float *weights_f32;
	const Gmw2LayerDesc *desc;
	uint32_t h;
	uint32_t w;
	int pad;
};

inline float conv2d_cpu_channel_tap(const Conv2dCpuCtx &ctx, const float *sp, const float *wp, uint32_t y, uint32_t x) {
	const Gmw2LayerDesc &d = *ctx.desc;
	float acc = 0.0f;
	for (uint32_t ky = 0; ky < d.kh; ++ky) {
		const int iy = static_cast<int>(y) + static_cast<int>(ky) - ctx.pad;
		if (iy < 0 || iy >= static_cast<int>(ctx.h)) {
			continue;
		}
		const float *srow = sp + static_cast<size_t>(iy) * ctx.w;
		const float *wrow = wp + static_cast<size_t>(ky) * d.kw;
		for (uint32_t kx = 0; kx < d.kw; ++kx) {
			const int ix = static_cast<int>(x) + static_cast<int>(kx) - ctx.pad;
			if (ix >= 0 && ix < static_cast<int>(ctx.w)) {
				acc += srow[static_cast<size_t>(ix)] * wrow[kx];
			}
		}
	}
	return acc;
}

inline float conv2d_cpu_pixel(const Conv2dCpuCtx &ctx, uint32_t oc, uint32_t y, uint32_t x, float bias) {
	const Gmw2LayerDesc &d = *ctx.desc;
	const size_t spatial = static_cast<size_t>(ctx.h) * ctx.w;
	const size_t k_size = static_cast<size_t>(d.kh) * d.kw;
	const float *w_oc = ctx.weights_f32 + static_cast<size_t>(oc) * d.in_ch * k_size;
	float acc = bias;
	for (uint32_t ic = 0; ic < d.in_ch; ++ic) {
		const float *sp = ctx.src + static_cast<size_t>(ic) * spatial;
		acc += conv2d_cpu_channel_tap(ctx, sp, w_oc + static_cast<size_t>(ic) * k_size, y, x);
	}
	return acc;
}

inline void conv2d_cpu(
		const float *src,
		uint32_t h,
		uint32_t w,
		const Gmw2Weights &weights,
		uint32_t layer_idx,
		bool leaky_relu,
		std::vector<float> &dst) {
	if (src == nullptr || h == 0u || w == 0u || layer_idx >= 6u) {
		dst.clear();
		return;
	}
	const Gmw2LayerDesc &d = weights.layers[layer_idx];
	const size_t total_weights = static_cast<size_t>(d.out_ch) * d.in_ch * d.kh * d.kw;
	if (static_cast<size_t>(d.weight_offset_f16) + total_weights > weights.packed_fp16.size() ||
			static_cast<size_t>(d.bias_offset_f16) + d.out_ch > weights.packed_fp16.size()) {
		dst.clear();
		return;
	}
	std::vector<float> weights_f32(total_weights);
	for (size_t i = 0; i < total_weights; ++i) {
		weights_f32[i] = fp16_to_f32(weights.packed_fp16[d.weight_offset_f16 + i]);
	}
	const Conv2dCpuCtx ctx{ src, weights_f32.data(), &d, h, w, (d.kh == 3u) ? 1 : 0 };
	dst.resize(static_cast<size_t>(d.out_ch) * h * w);
	const size_t spatial = static_cast<size_t>(h) * w;
	for (uint32_t oc = 0; oc < d.out_ch; ++oc) {
		const float bias = fp16_to_f32(weights.packed_fp16[d.bias_offset_f16 + oc]);
		float *dp = dst.data() + static_cast<size_t>(oc) * spatial;
		for (uint32_t y = 0; y < h; ++y) {
			float *drow = dp + static_cast<size_t>(y) * w;
			for (uint32_t x = 0; x < w; ++x) {
				const float raw = conv2d_cpu_pixel(ctx, oc, y, x, bias);
				drow[x] = (leaky_relu && raw < 0.0f) ? (raw * 0.05f) : raw;
			}
		}
	}
}

inline std::vector<float> decode_tile_cpu_reference(
		const float *zc,
		const float *zm,
		const float *zd,
		uint32_t full_h,
		uint32_t full_w,
		uint32_t coarse_ch,
		uint32_t mid_ch,
		uint32_t detail_ch,
		const Gmw2Weights &weights) {
	if (zc == nullptr || zm == nullptr || zd == nullptr || full_h < 8u || full_w < 8u || (full_h & 7u) != 0u || (full_w & 7u) != 0u) {
		return {};
	}
	const uint32_t hc = full_h / 8u, wc = full_w / 8u;
	const uint32_t hm = full_h / 4u, wm = full_w / 4u;
	const uint32_t hd = full_h / 2u, wd = full_w / 2u;

	std::vector<float> up_c, f4_in, f4_1, f4_2;
	resize_2x_half_pixel_cpu(zc, coarse_ch, hc, wc, up_c);
	f4_in.reserve(up_c.size() + static_cast<size_t>(mid_ch) * hm * wm);
	f4_in.insert(f4_in.end(), up_c.begin(), up_c.end());
	f4_in.insert(f4_in.end(), zm, zm + static_cast<size_t>(mid_ch) * hm * wm);
	conv2d_cpu(f4_in.data(), hm, wm, weights, 0u, true, f4_1);
	conv2d_cpu(f4_1.data(), hm, wm, weights, 1u, true, f4_2);

	std::vector<float> up_4, f2_in, f2_1, f2_2;
	resize_2x_half_pixel_cpu(f4_2.data(), weights.hidden, hm, wm, up_4);
	f2_in.reserve(up_4.size() + static_cast<size_t>(detail_ch) * hd * wd);
	f2_in.insert(f2_in.end(), up_4.begin(), up_4.end());
	f2_in.insert(f2_in.end(), zd, zd + static_cast<size_t>(detail_ch) * hd * wd);
	conv2d_cpu(f2_in.data(), hd, wd, weights, 2u, true, f2_1);
	conv2d_cpu(f2_1.data(), hd, wd, weights, 3u, true, f2_2);

	std::vector<float> up_1, f1, raw;
	resize_2x_half_pixel_cpu(f2_2.data(), weights.hidden, hd, wd, up_1);
	conv2d_cpu(up_1.data(), full_h, full_w, weights, 4u, true, f1);
	conv2d_cpu(f1.data(), full_h, full_w, weights, 5u, false, raw);
	for (float &v : raw) {
		v = 1.0f / (1.0f + std::exp(-v));
	}
	return raw;
}

} // namespace RendererRD::Gnmp2
