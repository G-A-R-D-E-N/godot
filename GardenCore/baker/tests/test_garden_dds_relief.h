/**************************************************************************/
/*  test_garden_dds_relief.h                                              */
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

#include "GardenCore/baker/baker_cpu_bc.h"
#include "GardenCore/baker/baker_dds_codec.h"
#include "GardenCore/baker/garden_texture_baker.h"
#include "GardenCore/baker/tests/test_garden_dds_hex.h"
#include "core/io/image.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace TestGardenDdsRelief {

static PackedByteArray make_bc5_gradient_dds(int p_w, int p_h, int p_mips) {
	std::vector<uint8_t> payload;
	for (int k = 0; k < p_mips; k++) {
		const int w = std::max(1, p_w >> k);
		const int h = std::max(1, p_h >> k);
		Vector<uint8_t> rgba;
		rgba.resize(w * h * 4);
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				const int i = (y * w + x) * 4;
				rgba.write[i + 0] = static_cast<uint8_t>(64 + (x * 128) / std::max(1, w));
				rgba.write[i + 1] = static_cast<uint8_t>(64 + (y * 128) / std::max(1, h));
				rgba.write[i + 2] = 255;
				rgba.write[i + 3] = 255;
			}
		}
		Vector<uint8_t> enc;
		GardenBaker::encode_mip_rgba8(rgba.ptr(), w, h, GardenBaker::FORMAT_BC5, 0.0f, enc);
		payload.insert(payload.end(), enc.ptr(), enc.ptr() + enc.size());
	}
	return TestGardenDdsHex::build_legacy_dds(p_w, p_h, p_mips, "ATI2", payload);
}

static std::vector<uint8_t> decode_level(const PackedByteArray &p_dds, int p_level, int &r_w, int &r_h) {
	GardenBaker::ParsedDdsHeader hdr;
	REQUIRE(GardenBaker::parse_dds_header(p_dds.ptr(), static_cast<size_t>(p_dds.size()), hdr));
	r_w = std::max(1, hdr.orig_width >> p_level);
	r_h = std::max(1, hdr.orig_height >> p_level);
	const uint64_t off = hdr.data_offset + GardenBaker::dds_block_chain_bytes(hdr.orig_width, hdr.orig_height, 0, p_level, hdr.block_bytes);
	const uint64_t bytes = GardenBaker::dds_block_level_bytes(r_w, r_h, hdr.block_bytes);
	const GardenBaker::BcDecodeRequest req{ hdr.godot_format, p_dds.ptr() + off, static_cast<size_t>(bytes), r_w, r_h, hdr.signed_rgtc };
	std::vector<uint8_t> rgba;
	REQUIRE(GardenBaker::decode_bc_level_to_rgba8(req, rgba));
	return rgba;
}

static Vector<uint8_t> to_vector(const std::vector<uint8_t> &p_in) {
	Vector<uint8_t> v;
	v.resize(static_cast<int64_t>(p_in.size()));
	memcpy(v.ptrw(), p_in.data(), p_in.size());
	return v;
}

TEST_CASE("[GardenTextureBaker] decode_dds_capped_rgba8 picks the stored mip under the cap and shrinks when the chain is short") {
	const PackedByteArray full = make_bc5_gradient_dds(32, 32, GardenBaker::compute_mip_count(32, 32));
	int w = 0, h = 0;
	std::vector<uint8_t> rgba;
	REQUIRE(GardenBaker::decode_dds_capped_rgba8(full.ptr(), full.size(), 0, w, h, rgba));
	CHECK(w == 32);
	CHECK(h == 32);

	int lw = 0, lh = 0;
	const std::vector<uint8_t> level1 = decode_level(full, 1, lw, lh);
	REQUIRE(GardenBaker::decode_dds_capped_rgba8(full.ptr(), full.size(), 16, w, h, rgba));
	CHECK(w == 16);
	CHECK(h == 16);
	CHECK(rgba == level1);

	const PackedByteArray short_chain = make_bc5_gradient_dds(32, 32, 1);
	const std::vector<uint8_t> level0 = decode_level(short_chain, 0, lw, lh);
	Ref<Image> ref = Image::create_from_data(32, 32, false, Image::FORMAT_RGBA8, to_vector(level0));
	ref->shrink_x2();
	REQUIRE(GardenBaker::decode_dds_capped_rgba8(short_chain.ptr(), short_chain.size(), 16, w, h, rgba));
	CHECK(w == 16);
	CHECK(h == 16);
	const Vector<uint8_t> expected = ref->get_data();
	REQUIRE(rgba.size() == static_cast<size_t>(expected.size()));
	CHECK(memcmp(rgba.data(), expected.ptr(), rgba.size()) == 0);
}

TEST_CASE("[GardenTextureBaker] decode_dds_relief_rgba8 resizes like the managed relief path") {
	const PackedByteArray dds = make_bc5_gradient_dds(16, 16, GardenBaker::compute_mip_count(16, 16));
	int w = 0, h = 0;
	std::vector<uint8_t> rgba;

	int lw = 0, lh = 0;
	const std::vector<uint8_t> level0 = decode_level(dds, 0, lw, lh);
	REQUIRE(GardenBaker::decode_dds_relief_rgba8(dds.ptr(), dds.size(), 0, 32, w, h, rgba));
	CHECK(w == 32);
	CHECK(h == 32);
	Ref<Image> nearest = Image::create_from_data(16, 16, false, Image::FORMAT_RGBA8, to_vector(level0));
	nearest->resize(32, 32, Image::INTERPOLATE_NEAREST);
	const Vector<uint8_t> nearest_data = nearest->get_data();
	REQUIRE(rgba.size() == static_cast<size_t>(nearest_data.size()));
	CHECK(memcmp(rgba.data(), nearest_data.ptr(), rgba.size()) == 0);

	REQUIRE(GardenBaker::decode_dds_relief_rgba8(dds.ptr(), dds.size(), 0, 8, w, h, rgba));
	CHECK(w == 16);
	CHECK(h == 16);
	CHECK(rgba == level0);

	const PackedByteArray odd = make_bc5_gradient_dds(24, 24, 1);
	const std::vector<uint8_t> odd0 = decode_level(odd, 0, lw, lh);
	REQUIRE(GardenBaker::decode_dds_relief_rgba8(odd.ptr(), odd.size(), 0, 32, w, h, rgba));
	CHECK(w == 32);
	Ref<Image> lanczos = Image::create_from_data(24, 24, false, Image::FORMAT_RGBA8, to_vector(odd0));
	lanczos->resize(32, 32, Image::INTERPOLATE_LANCZOS);
	const Vector<uint8_t> lanczos_data = lanczos->get_data();
	REQUIRE(rgba.size() == static_cast<size_t>(lanczos_data.size()));
	CHECK(memcmp(rgba.data(), lanczos_data.ptr(), rgba.size()) == 0);
}

TEST_CASE("[GardenTextureBaker] enqueue_normal_to_height from dds_bytes matches the same pixels passed as normal_pixels") {
	GardenTextureBaker baker;
	const PackedByteArray dds = make_bc5_gradient_dds(16, 16, GardenBaker::compute_mip_count(16, 16));
	int w = 0, h = 0;
	std::vector<uint8_t> rgba;
	REQUIRE(GardenBaker::decode_dds_relief_rgba8(dds.ptr(), dds.size(), 0, 32, w, h, rgba));

	const int64_t batch = baker.begin_batch();
	Dictionary from_dds;
	from_dds["dds_bytes"] = dds;
	from_dds["resize_to"] = 32;
	from_dds["max_side"] = 32;
	from_dds["output_format"] = GardenTextureBaker::FORMAT_R32F;
	CHECK(baker.enqueue_normal_to_height(batch, from_dds) == 0);

	PackedByteArray px;
	px.resize(static_cast<int64_t>(rgba.size()));
	memcpy(px.ptrw(), rgba.data(), rgba.size());
	Dictionary from_pixels;
	from_pixels["normal_pixels"] = px;
	from_pixels["width"] = w;
	from_pixels["height"] = h;
	from_pixels["max_side"] = 32;
	from_pixels["output_format"] = GardenTextureBaker::FORMAT_R32F;
	CHECK(baker.enqueue_normal_to_height(batch, from_pixels) == 1);

	Dictionary bad;
	PackedByteArray junk;
	junk.resize(256);
	bad["dds_bytes"] = junk;
	bad["output_format"] = GardenTextureBaker::FORMAT_R32F;
	CHECK(baker.enqueue_normal_to_height(batch, bad) == -1);

	CHECK(baker.submit_batch(batch) == OK);
	const Array out = baker.wait_batch(batch);
	REQUIRE(out.size() == 2);
	const PackedByteArray a = Dictionary(out[0])["data"];
	const PackedByteArray b = Dictionary(out[1])["data"];
	CHECK(!a.is_empty());
	CHECK(a == b);
}

TEST_CASE("[GardenTextureBaker] dds_mean_rgb averages the decoded top level") {
	GardenTextureBaker baker;
	const PackedByteArray dds = TestGardenDdsHex::make_dxt1_checker_dds(16, true, false);
	const PackedFloat64Array mean = baker.dds_mean_rgb(dds, 0);
	REQUIRE(mean.size() == 3);
	for (int c = 0; c < 3; c++) {
		CHECK(std::abs(mean[c] - 127.5) < 1.0);
	}
	CHECK(baker.dds_mean_rgb(PackedByteArray(), 0).is_empty());
}

} // namespace TestGardenDdsRelief
