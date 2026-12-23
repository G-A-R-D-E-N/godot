/**************************************************************************/
/*  test_garden_dds_hex.h                                                 */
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

#include "tests/test_macros.h"

#include "GardenCore/gpak/gpak_archive.h"
#include "GardenCore/gpak/gpak_writer.h"
#include "core/io/image.h"
#include "core/io/marshalls.h"
#include "GardenCore/baker/baker_cpu_bc.h"
#include "GardenCore/baker/baker_dds_codec.h"
#include "GardenCore/baker/garden_texture_baker.h"
#include "tests/test_utils.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace TestGardenDdsHex {

static PackedByteArray build_legacy_dds(int p_w, int p_h, int p_mips, const char p_fourcc[4], const std::vector<uint8_t> &p_payload) {
	PackedByteArray out;
	out.resize(128 + static_cast<int64_t>(p_payload.size()));
	uint8_t *b = out.ptrw();
	std::memset(b, 0, 128);
	std::memcpy(b, "DDS ", 4);
	encode_uint32(124u, b + 4);
	encode_uint32(0x21007u, b + 8);
	encode_uint32(static_cast<uint32_t>(p_h), b + 12);
	encode_uint32(static_cast<uint32_t>(p_w), b + 16);
	encode_uint32(static_cast<uint32_t>(p_mips), b + 28);
	encode_uint32(32u, b + 76);
	encode_uint32(0x4u, b + 80);
	std::memcpy(b + 84, p_fourcc, 4);
	if (!p_payload.empty()) {
		std::memcpy(b + 128, p_payload.data(), p_payload.size());
	}
	return out;
}

static PackedByteArray make_dxt1_checker_dds(int p_size, bool p_full_chain, bool p_punchthrough_alpha) {
	const int mips = p_full_chain ? GardenBaker::compute_mip_count(p_size, p_size) : 1;
	std::vector<uint8_t> payload;
	for (int k = 0; k < mips; k++) {
		const int w = std::max(1, p_size >> k);
		const int h = std::max(1, p_size >> k);
		Vector<uint8_t> rgba;
		rgba.resize(w * h * 4);
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				const int i = (y * w + x) * 4;
				const uint8_t v = ((x + y) & 1) ? 255 : 0;
				rgba.write[i + 0] = v;
				rgba.write[i + 1] = v;
				rgba.write[i + 2] = v;
				rgba.write[i + 3] = 255;
			}
		}
		Vector<uint8_t> enc;
		GardenBaker::encode_mip_rgba8(rgba.ptr(), w, h, GardenBaker::FORMAT_BC1, 0.0f, enc);
		if (p_punchthrough_alpha && k == 0 && enc.size() >= 8) {
			// Force color0 <= color1 (3-color + transparent mode) and set pixel 0 selector to 3 (transparent).
			enc.write[0] = 0x00;
			enc.write[1] = 0x00;
			enc.write[2] = 0xFF;
			enc.write[3] = 0xFF;
			enc.write[4] = 0x03;
		}
		payload.insert(payload.end(), enc.ptr(), enc.ptr() + enc.size());
	}
	return build_legacy_dds(p_size, p_size, mips, "DXT1", payload);
}

static PackedByteArray make_bc5_normal_dds(int p_size) {
	const int mips = GardenBaker::compute_mip_count(p_size, p_size);
	const uint64_t total = GardenBaker::dds_block_chain_bytes(p_size, p_size, 0, mips, 16);
	std::vector<uint8_t> payload(static_cast<size_t>(total), 0);
	for (size_t off = 0; off + 16 <= payload.size(); off += 16) {
		payload[off + 0] = 128;
		payload[off + 1] = 128;
		payload[off + 8] = 128;
		payload[off + 9] = 128;
	}
	return build_legacy_dds(p_size, p_size, mips, "ATI2", payload);
}

TEST_CASE("[GardenTextureBaker] bake_dds_batch_to_gpak handles sRGB linear mips, BC1 alpha, partial mips, and BC5 passthrough") {
	GardenTextureBaker baker;

	const PackedByteArray dds_srgb = make_dxt1_checker_dds(16, true, false);
	const PackedByteArray dds_alpha = make_dxt1_checker_dds(16, true, true);
	const PackedByteArray dds_partial = make_dxt1_checker_dds(16, false, false);
	const PackedByteArray dds_normal = make_bc5_normal_dds(16);

	Array specs;
	{
		Dictionary s;
		s["dds_bytes"] = dds_srgb;
		s["virtual_path"] = "textures/albedo_d.stex";
		s["srgb"] = true;
		specs.push_back(s);
	}
	{
		Dictionary s;
		s["dds_bytes"] = dds_alpha;
		s["virtual_path"] = "textures/cutout_d.stex";
		s["srgb"] = true;
		specs.push_back(s);
	}
	{
		Dictionary s;
		s["dds_bytes"] = dds_partial;
		s["virtual_path"] = "textures/partial_d.stex";
		s["srgb"] = true;
		specs.push_back(s);
	}
	{
		Dictionary s;
		s["dds_bytes"] = dds_normal;
		s["virtual_path"] = "textures/normal_n.stex";
		s["srgb"] = false;
		specs.push_back(s);
	}

	const String gpak_path = TestUtils::get_temp_path("garden_dds_batch.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(gpak_path, 0, "user://ddsbatch/", false, 3) == OK);

	const Array res = baker.bake_dds_batch_to_gpak(specs, writer);
	CHECK(writer->finish() == OK);

	REQUIRE(res.size() == 4);
	CHECK(writer->get_entry_count() == 4);
	CHECK(GpakArchive::verify(gpak_path, true));

	const Dictionary r0 = res[0];
	CHECK(bool(r0["ok"]) == true);
	CHECK(int(r0["width"]) == 16);
	CHECK(int(r0["height"]) == 16);
	CHECK(int(r0["godot_format"]) == Image::FORMAT_DXT1);
	CHECK(bool(r0["rebuilt_linear_mips"]) == true);
	CHECK(int(r0["thumb_width"]) == 16);
	CHECK(int(r0["thumb_height"]) == 16);
	CHECK(PackedByteArray(r0["thumb_rgba8"]).size() == 16 * 16 * 4);

	const Dictionary r1 = res[1];
	CHECK(bool(r1["ok"]) == true);
	CHECK(bool(r1["rebuilt_linear_mips"]) == false);

	const Dictionary r2 = res[2];
	CHECK(bool(r2["ok"]) == true);
	CHECK(bool(r2["rebuilt_linear_mips"]) == true);

	const Dictionary r3 = res[3];
	CHECK(bool(r3["ok"]) == true);
	CHECK(int(r3["godot_format"]) == Image::FORMAT_RGTC_RG);
	CHECK(bool(r3["rebuilt_linear_mips"]) == false);

	// Null writer mode returns packed GSTF v2 stex_bytes directly.
	Array inline_specs;
	Dictionary ispec;
	ispec["dds_bytes"] = dds_normal;
	ispec["srgb"] = false;
	inline_specs.push_back(ispec);
	const Array inline_res = baker.bake_dds_batch_to_gpak(inline_specs, Ref<GpakWriter>());
	REQUIRE(inline_res.size() == 1);
	const Dictionary ir0 = inline_res[0];
	CHECK(bool(ir0["ok"]) == true);
	const PackedByteArray stex = ir0["stex_bytes"];
	REQUIRE(stex.size() > 36);
	CHECK(std::memcmp(stex.ptr(), "GSTF", 4) == 0);
}

static PackedByteArray build_bitmask_dds(int p_w, int p_h, int p_mips, uint32_t p_flags, uint32_t p_bits, const uint32_t p_masks[4], const std::vector<uint8_t> &p_payload) {
	PackedByteArray out = build_legacy_dds(p_w, p_h, p_mips, "\0\0\0\0", p_payload);
	uint8_t *b = out.ptrw();
	encode_uint32(p_flags, b + 80);
	encode_uint32(p_bits, b + 88);
	for (int i = 0; i < 4; i++) {
		encode_uint32(p_masks[i], b + 92 + i * 4);
	}
	return out;
}

static PackedByteArray make_bgra8_dds(int p_w, int p_h, int p_mips) {
	std::vector<uint8_t> payload;
	for (int k = 0; k < p_mips; k++) {
		const int texels = std::max(1, p_w >> k) * std::max(1, p_h >> k);
		for (int i = 0; i < texels; i++) {
			payload.insert(payload.end(), { 10, 20, 30, static_cast<uint8_t>(40 + k) });
		}
	}
	const uint32_t masks[4] = { 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0xFF000000u };
	return build_bitmask_dds(p_w, p_h, p_mips, 0x41u, 32u, masks, payload);
}

static PackedByteArray make_r8_dds(int p_size, int p_mips) {
	std::vector<uint8_t> payload;
	for (int k = 0; k < p_mips; k++) {
		const int side = std::max(1, p_size >> k);
		payload.insert(payload.end(), static_cast<size_t>(side * side), static_cast<uint8_t>(200 + k));
	}
	const uint32_t masks[4] = { 0xFFu, 0u, 0u, 0u };
	return build_bitmask_dds(p_size, p_size, p_mips, 0x20000u, 8u, masks, payload);
}

TEST_CASE("[GardenTextureBaker] parse_dds_header accepts uncompressed BGRA8, RGBA8 and R8") {
	const PackedByteArray bgra = make_bgra8_dds(32, 32, 6);
	GardenBaker::ParsedDdsHeader hdr;
	REQUIRE(GardenBaker::parse_dds_header(bgra.ptr(), bgra.size(), hdr));
	CHECK(hdr.godot_format == Image::FORMAT_RGBA8);
	CHECK(hdr.swap_rb);
	CHECK(hdr.full_chain);
	CHECK(GardenBaker::dds_block_chain_bytes(32, 32, 0, 6, hdr.block_bytes) == 5460u);
	CHECK(GardenBaker::dds_block_chain_bytes(4, 32, 0, 6, hdr.block_bytes) == 700u);

	int w = 0;
	int h = 0;
	std::vector<uint8_t> px;
	REQUIRE(GardenBaker::load_dds_mip_rgba8_from_bytes(bgra.ptr(), bgra.size(), 16, w, h, px));
	CHECK(w == 16);
	CHECK(h == 16);
	REQUIRE(px.size() == 1024u);
	CHECK(px[0] == 30);
	CHECK(px[1] == 20);
	CHECK(px[2] == 10);
	CHECK(px[3] == 41);

	const PackedByteArray r8 = make_r8_dds(32, 1);
	REQUIRE(GardenBaker::parse_dds_header(r8.ptr(), r8.size(), hdr));
	CHECK(hdr.godot_format == Image::FORMAT_R8);
	CHECK(hdr.block_bytes == 1);
	CHECK_FALSE(hdr.swap_rb);
	CHECK(hdr.grey);
	REQUIRE(GardenBaker::load_dds_mip_rgba8_from_bytes(r8.ptr(), r8.size(), 32, w, h, px));
	CHECK(px[1] == 200);

	const uint32_t dxgi_cases[5][3] = {
		{ 28u, Image::FORMAT_RGBA8, 0u },
		{ 29u, Image::FORMAT_RGBA8, 0u },
		{ 61u, Image::FORMAT_R8, 0u },
		{ 87u, Image::FORMAT_RGBA8, 1u },
		{ 91u, Image::FORMAT_RGBA8, 1u },
	};
	for (const uint32_t *c : dxgi_cases) {
		PackedByteArray dx10 = build_legacy_dds(4, 4, 1, "DX10", std::vector<uint8_t>(20 + 64, 0));
		uint8_t *b = dx10.ptrw();
		encode_uint32(c[0], b + 128);
		encode_uint32(3u, b + 132);
		encode_uint32(1u, b + 140);
		REQUIRE(GardenBaker::parse_dds_header(dx10.ptr(), dx10.size(), hdr));
		CHECK(hdr.godot_format == static_cast<int>(c[1]));
		CHECK(hdr.swap_rb == (c[2] != 0u));
		CHECK(hdr.data_offset == 148);
		CHECK_FALSE(hdr.grey);
	}

	const uint32_t no_alpha_masks[4] = { 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0u };
	const PackedByteArray bgrx = build_bitmask_dds(4, 4, 1, 0x40u, 32u, no_alpha_masks, std::vector<uint8_t>(64, 0));
	CHECK_FALSE(GardenBaker::parse_dds_header(bgrx.ptr(), bgrx.size(), hdr));
}

TEST_CASE("[GardenTextureBaker] bake_dds_batch_to_gpak bakes uncompressed BGRA8 and R8") {
	GardenTextureBaker baker;

	const PackedByteArray inputs[5] = {
		make_bgra8_dds(32, 32, 6),
		make_bgra8_dds(32, 32, 6),
		make_bgra8_dds(32, 32, 1),
		make_r8_dds(32, 1),
		make_r8_dds(32, 6),
	};
	const bool srgb[5] = { false, true, true, false, true };
	Array specs;
	for (int i = 0; i < 5; i++) {
		Dictionary s;
		s["dds_bytes"] = inputs[i];
		s["srgb"] = srgb[i];
		specs.push_back(s);
	}

	const Array res = baker.bake_dds_batch_to_gpak(specs, Ref<GpakWriter>());
	REQUIRE(res.size() == 5);
	for (int i = 0; i < 5; i++) {
		const Dictionary r = res[i];
		REQUIRE(bool(r["ok"]) == true);
		const PackedByteArray stex = r["stex_bytes"];
		REQUIRE(stex.size() > 36);
		CHECK(std::memcmp(stex.ptr(), "GSTF", 4) == 0);
	}

	for (int i = 0; i < 3; i++) {
		const Dictionary r = res[i];
		CHECK(int(r["godot_format"]) == Image::FORMAT_RGBA8);
		CHECK(bool(r["rebuilt_linear_mips"]) == (i > 0));
		const PackedByteArray thumb = r["thumb_rgba8"];
		REQUIRE(thumb.size() == 16 * 16 * 4);
		CHECK(Math::abs(int(thumb[0]) - 30) <= 1);
		CHECK(Math::abs(int(thumb[1]) - 20) <= 1);
		CHECK(Math::abs(int(thumb[2]) - 10) <= 1);
	}
	CHECK(int(PackedByteArray(Dictionary(res[0])["thumb_rgba8"])[3]) == 41);

	const Dictionary r8_partial = res[3];
	CHECK(int(r8_partial["godot_format"]) == Image::FORMAT_RGBA8);
	const PackedByteArray partial_thumb = r8_partial["thumb_rgba8"];
	REQUIRE(partial_thumb.size() == 16 * 16 * 4);
	CHECK(int(partial_thumb[0]) == 200);
	CHECK(int(partial_thumb[1]) == 200);
	CHECK(int(partial_thumb[2]) == 200);

	const Dictionary r8_full = res[4];
	CHECK(int(r8_full["godot_format"]) == Image::FORMAT_RGBA8);
	CHECK(bool(r8_full["rebuilt_linear_mips"]) == true);
	const PackedByteArray full_thumb = r8_full["thumb_rgba8"];
	REQUIRE(full_thumb.size() == 16 * 16 * 4);
	CHECK(Math::abs(int(full_thumb[0]) - 200) <= 1);
	CHECK(full_thumb[1] == full_thumb[0]);
}

TEST_CASE("[GardenTextureBaker] detect_hex_lattice_batch classifies flat, periodic, stochastic, and slab-joint normals") {
	GardenTextureBaker baker;

	const int w = 128;
	const int h = 128;
	const double two_pi = 6.28318530717958647692;

	PackedByteArray flat_px;
	flat_px.resize(w * h * 4);
	PackedByteArray periodic_px;
	periodic_px.resize(w * h * 4);
	PackedByteArray noise_px;
	noise_px.resize(w * h * 4);
	PackedByteArray slab_px;
	slab_px.resize(w * h * 4);

	uint64_t rng = 0x123456789ABCDEF0ULL;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const int i = (y * w + x) * 4;
			flat_px.write[i + 0] = 128;
			flat_px.write[i + 1] = 128;
			flat_px.write[i + 2] = 255;
			flat_px.write[i + 3] = 255;

			// Exact 4x4 periodic sinusoidal bump field.
			const double sx = std::sin(two_pi * 4.0 * x / w) * 0.45;
			const double sy = std::sin(two_pi * 4.0 * y / h) * 0.45;
			periodic_px.write[i + 0] = static_cast<uint8_t>(std::floor((sx * 0.5 + 0.5) * 255.0 + 0.5));
			periodic_px.write[i + 1] = static_cast<uint8_t>(std::floor((sy * 0.5 + 0.5) * 255.0 + 0.5));
			periodic_px.write[i + 2] = 255;
			periodic_px.write[i + 3] = 255;

			// Stochastic pseudo-random noise field.
			rng ^= rng >> 12;
			rng ^= rng << 25;
			rng ^= rng >> 27;
			const uint64_t v = rng * 0x2545F4914F6CDD1DULL;
			noise_px.write[i + 0] = static_cast<uint8_t>(64 + ((v >> 56) & 0x7F));
			noise_px.write[i + 1] = static_cast<uint8_t>(64 + ((v >> 48) & 0x7F));
			noise_px.write[i + 2] = 255;
			noise_px.write[i + 3] = 255;

			// Sharp 4x4 slab mortar joints every 32 pixels.
			const bool u_joint = ((x % 32) <= 1);
			const bool v_joint = ((y % 32) <= 1);
			slab_px.write[i + 0] = u_joint ? 240 : 128;
			slab_px.write[i + 1] = v_joint ? 240 : 128;
			slab_px.write[i + 2] = 255;
			slab_px.write[i + 3] = 255;
		}
	}

	Array specs;
	auto push_spec = [&](const PackedByteArray &p_px) {
		Dictionary s;
		s["normal_rgba8"] = p_px;
		s["normal_width"] = w;
		s["normal_height"] = h;
		specs.push_back(s);
	};
	push_spec(flat_px);
	push_spec(periodic_px);
	push_spec(noise_px);
	push_spec(slab_px);

	const Array res = baker.detect_hex_lattice_batch(specs);
	REQUIRE(res.size() == 4);

	const Dictionary r_flat = res[0];
	CHECK(bool(r_flat["ok"]) == true);
	CHECK(bool(r_flat["flat"]) == true);

	const Dictionary r_per = res[1];
	CHECK(bool(r_per["ok"]) == true);
	CHECK(bool(r_per["flat"]) == false);
	CHECK(int(r_per["a"]) * int(r_per["d"]) >= 16);
	CHECK(double(r_per["min_correlation"]) > 0.9);

	const Dictionary r_noise = res[2];
	CHECK(bool(r_noise["ok"]) == true);
	CHECK(bool(r_noise["flat"]) == false);
	CHECK(int(r_noise["a"]) == 0);

	const Dictionary r_slab = res[3];
	CHECK(bool(r_slab["ok"]) == true);
	CHECK(int(r_slab["grid_kind"]) == 1);
	CHECK(int(r_slab["grid_u"]) == 4);
	CHECK(int(r_slab["grid_v"]) == 4);
}

} // namespace TestGardenDdsHex
