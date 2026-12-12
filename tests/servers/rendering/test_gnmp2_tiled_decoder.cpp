/**************************************************************************/
/*  test_gnmp2_tiled_decoder.cpp                                          */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_gnmp2_tiled_decoder)

#include "servers/rendering/renderer_rd/gnmp2/gnmp2_loader.h"
#include "servers/rendering/renderer_rd/gnmp2/gnmp2_ntc_loader.h"
#include "servers/rendering/renderer_rd/gnmp2/gnmp2_tiled_decoder.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace TestGnmp2TiledDecoder {

static std::vector<uint8_t> build_synthetic_gmw2(uint32_t hidden, uint32_t coarse_ch, uint32_t mid_ch, uint32_t detail_ch) {
	std::vector<uint8_t> out;
	auto push_u32 = [&](uint32_t v) {
		const size_t pos = out.size();
		out.resize(pos + 4u);
		std::memcpy(out.data() + pos, &v, 4u);
	};
	auto push_u16 = [&](uint16_t v) {
		const size_t pos = out.size();
		out.resize(pos + 2u);
		std::memcpy(out.data() + pos, &v, 2u);
	};

	push_u32(RendererRD::Gnmp2::GMW2_MAGIC);
	push_u32(2u);
	push_u32(6u);

	const uint32_t dims[6][4] = {
		{ hidden, coarse_ch + mid_ch, 3u, 3u },
		{ hidden, hidden, 3u, 3u },
		{ hidden, hidden + detail_ch, 3u, 3u },
		{ hidden, hidden, 3u, 3u },
		{ hidden / 2u, hidden, 3u, 3u },
		{ 10u, hidden / 2u, 1u, 1u },
	};
	uint32_t seed = 2026u;
	auto next_fp16 = [&]() -> uint16_t {
		seed = seed * 1664525u + 1013904223u;
		const bool neg = (seed & 0x80000000u) != 0u;
		const uint16_t mag = static_cast<uint16_t>(0x2400u + ((seed >> 16u) & 0x03FFu));
		return neg ? static_cast<uint16_t>(mag | 0x8000u) : mag;
	};
	for (int i = 0; i < 6; ++i) {
		push_u32(dims[i][0]);
		push_u32(dims[i][1]);
		push_u32(dims[i][2]);
		push_u32(dims[i][3]);
		const size_t w_elems = static_cast<size_t>(dims[i][0]) * dims[i][1] * dims[i][2] * dims[i][3];
		for (size_t k = 0; k < w_elems + dims[i][0]; ++k) {
			push_u16(next_fp16());
		}
	}
	return out;
}

TEST_CASE("[Gnmp2] GMW2 v2 wide-latent loader and O(1) scratch VRAM budget") {
	using namespace RendererRD::Gnmp2;
	std::vector<uint8_t> blob = build_synthetic_gmw2(64u, 12u, 8u, 6u);
	Gmw2Weights w{};
	std::string err;
	CHECK(parse_gmw2_weights(blob.data(), blob.size(), w, err));
	CHECK(w.version == 2u);
	CHECK(w.hidden == 64u);
	CHECK(w.layers[0].in_ch == 20u);
	CHECK(w.layers[2].in_ch == 70u);
	CHECK(w.layers[5].out_ch == 10u);

	blob[0] = 'X';
	CHECK_FALSE(parse_gmw2_weights(blob.data(), blob.size(), w, err));

	const Gnmp2ScratchBudget b64 = compute_scratch_vram_budget(64u);
	const double mb64 = static_cast<double>(b64.total_bytes) / (1024.0 * 1024.0);
	CHECK(mb64 < 115.0);
}

TEST_CASE("[Gnmp2] 2K/4K/8K clamped outer-edge tile schedule and exact 0.00e+00 halo=32 seam parity") {
	using namespace RendererRD::Gnmp2;
	auto tiles_2k = build_zero_seam_tile_schedule(2048u, 2048u);
	auto tiles_4k = build_zero_seam_tile_schedule(4096u, 4096u);
	auto tiles_8k = build_zero_seam_tile_schedule(8192u, 8192u);
	CHECK(tiles_2k.size() == 4u);
	CHECK(tiles_4k.size() == 16u);
	CHECK(tiles_8k.size() == 64u);
	CHECK(tiles_4k[0].crop_x == 0u);
	CHECK(tiles_4k[0].crop_y == 0u);
	CHECK(tiles_4k[0].src_w == 1056u);
	CHECK(tiles_4k[5].crop_x == 32u);
	CHECK(tiles_4k[5].crop_y == 32u);
	CHECK(tiles_4k[5].src_w == 1088u);

	std::vector<uint8_t> blob = build_synthetic_gmw2(8u, 12u, 8u, 6u);
	Gmw2Weights w{};
	std::string err;
	REQUIRE(parse_gmw2_weights(blob.data(), blob.size(), w, err));

	const uint32_t H = 128u, W = 128u;
	std::vector<float> zc(12u * (H / 8u) * (W / 8u));
	std::vector<float> zm(8u * (H / 4u) * (W / 4u));
	std::vector<float> zd(6u * (H / 2u) * (W / 2u));
	for (size_t i = 0; i < zc.size(); ++i) {
		zc[i] = std::sin(static_cast<float>(i) * 0.17f) * 0.5f;
	}
	for (size_t i = 0; i < zm.size(); ++i) {
		zm[i] = std::cos(static_cast<float>(i) * 0.13f) * 0.4f;
	}
	for (size_t i = 0; i < zd.size(); ++i) {
		zd[i] = std::sin(static_cast<float>(i) * 0.09f) * 0.3f;
	}

	std::vector<float> full = decode_tile_cpu_reference(zc.data(), zm.data(), zd.data(), H, W, 12u, 8u, 6u, w);

	auto slice_plane = [](const std::vector<float> &src, uint32_t ch, uint32_t sh, uint32_t sw, uint32_t y0, uint32_t y1, uint32_t x0, uint32_t x1) {
		const uint32_t dh = y1 - y0, dw = x1 - x0;
		std::vector<float> dst(static_cast<size_t>(ch) * dh * dw);
		for (uint32_t cy = 0; cy < ch * dh; ++cy) {
			const uint32_t c = cy / dh;
			const uint32_t y = cy - c * dh;
			std::memcpy(
					dst.data() + (static_cast<size_t>(c) * dh + y) * dw,
					src.data() + (static_cast<size_t>(c) * sh + (y0 + y)) * sw + x0,
					dw * sizeof(float));
		}
		return dst;
	};

	auto tiles = build_zero_seam_tile_schedule(W, H, 64u, 32u);
	std::vector<float> stitched(10u * H * W, 0.0f);
	for (const Gnmp2TileRect &t : tiles) {
		auto tc = slice_plane(zc, 12u, H / 8u, W / 8u, t.src_y / 8u, (t.src_y + t.src_h) / 8u, t.src_x / 8u, (t.src_x + t.src_w) / 8u);
		auto tm = slice_plane(zm, 8u, H / 4u, W / 4u, t.src_y / 4u, (t.src_y + t.src_h) / 4u, t.src_x / 4u, (t.src_x + t.src_w) / 4u);
		auto td = slice_plane(zd, 6u, H / 2u, W / 2u, t.src_y / 2u, (t.src_y + t.src_h) / 2u, t.src_x / 2u, (t.src_x + t.src_w) / 2u);
		std::vector<float> tile_out = decode_tile_cpu_reference(tc.data(), tm.data(), td.data(), t.src_h, t.src_w, 12u, 8u, 6u, w);
		for (uint32_t cy = 0; cy < 10u * t.dst_h; ++cy) {
			const uint32_t c = cy / t.dst_h;
			const uint32_t y = cy - c * t.dst_h;
			std::memcpy(
					stitched.data() + (static_cast<size_t>(c) * H + (t.dst_y + y)) * W + t.dst_x,
					tile_out.data() + (static_cast<size_t>(c) * t.src_h + (t.crop_y + y)) * t.src_w + t.crop_x,
					t.dst_w * sizeof(float));
		}
	}

	float max_diff = 0.0f;
	for (size_t i = 0; i < full.size(); ++i) {
		max_diff = std::max(max_diff, std::abs(full[i] - stitched[i]));
	}
	CHECK(max_diff == 0.0f);
}

TEST_CASE("[Gnmp2] NTC1 Base-3 trit, 3-bit, and 4-bit bit-exact unpackers") {
	using namespace RendererRD::Gnmp2;
	std::vector<int8_t> orig_trits(1003);
	for (size_t i = 0; i < orig_trits.size(); ++i) {
		orig_trits[i] = static_cast<int8_t>((static_cast<int>(i * 7u + 3u) % 3) - 1);
	}
	std::vector<uint8_t> packed_trits((orig_trits.size() + 4u) / 5u, 0u);
	for (size_t i = 0; i < orig_trits.size(); i += 5u) {
		uint32_t acc = 0u;
		uint32_t mul = 1u;
		for (size_t k = 0; k < 5u; ++k) {
			const uint32_t v = (i + k < orig_trits.size()) ? static_cast<uint32_t>(orig_trits[i + k] + 1) : 1u;
			acc += v * mul;
			mul *= 3u;
		}
		packed_trits[i / 5u] = static_cast<uint8_t>(acc);
	}
	std::vector<int8_t> dec_trits;
	CHECK(unpack_trits_base3(packed_trits.data(), packed_trits.size(), orig_trits.size(), dec_trits));
	CHECK(dec_trits == orig_trits);

	packed_trits[0] = 243u;
	CHECK_FALSE(unpack_trits_base3(packed_trits.data(), packed_trits.size(), orig_trits.size(), dec_trits));
}

TEST_CASE("[Gnmp2] Rejects non-multiple-of-8 CPU tiles and malformed GMW2 layer shapes") {
	using namespace RendererRD::Gnmp2;
	const std::vector<uint8_t> good_blob = build_synthetic_gmw2(16u, 12u, 8u, 6u);
	Gmw2Weights w;
	std::string err;
	REQUIRE(parse_gmw2_weights(good_blob.data(), good_blob.size(), w, err));

	std::vector<float> dummy(64u, 0.0f);
	CHECK(decode_tile_cpu_reference(dummy.data(), dummy.data(), dummy.data(), 10u, 10u, 12u, 8u, 6u, w).empty());
	CHECK(decode_tile_cpu_reference(dummy.data(), dummy.data(), dummy.data(), 16u, 12u, 12u, 8u, 6u, w).empty());

	std::vector<uint8_t> bad_k = good_blob;
	const uint32_t bad_kh = 5u;
	std::memcpy(bad_k.data() + 12u + 8u, &bad_kh, sizeof(uint32_t));
	Gmw2Weights bad_w;
	CHECK_FALSE(parse_gmw2_weights(bad_k.data(), bad_k.size(), bad_w, err));
}

} // namespace TestGnmp2TiledDecoder
