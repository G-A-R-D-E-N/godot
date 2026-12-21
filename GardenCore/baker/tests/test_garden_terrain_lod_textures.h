/**************************************************************************/
/*  test_garden_terrain_lod_textures.h                                    */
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

#include "GardenCore/baker/garden_texture_baker.h"
#include "core/io/marshalls.h"

#include <array>
#include <cstring>
#include <vector>

namespace TestGardenTerrainLodTextures {

static PackedByteArray make_bc1_dds(int p_side, int p_mips, uint8_t p_mip0_fill) {
	std::vector<uint8_t> payload;
	for (int m = 0; m < p_mips; m++) {
		const int side = std::max(1, p_side >> m);
		const int blocks = std::max(1, (side + 3) / 4) * std::max(1, (side + 3) / 4);
		for (int b = 0; b < blocks; b++) {
			const uint8_t red[8] = { 0x00, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
			for (int i = 0; i < 8; i++) {
				payload.push_back(m == 0 ? p_mip0_fill : red[i]);
			}
		}
	}
	PackedByteArray out;
	out.resize(128 + int64_t(payload.size()));
	uint8_t *b = out.ptrw();
	std::memset(b, 0, 128);
	std::memcpy(b, "DDS ", 4);
	encode_uint32(124u, b + 4);
	encode_uint32(uint32_t(p_side), b + 12);
	encode_uint32(uint32_t(p_side), b + 16);
	encode_uint32(uint32_t(p_mips), b + 28);
	encode_uint32(32u, b + 76);
	encode_uint32(0x4u, b + 80);
	std::memcpy(b + 84, "DXT1", 4);
	std::memcpy(b + 128, payload.data(), payload.size());
	return out;
}

static Dictionary run_layer(const PackedByteArray &p_dds, int p_size, int p_format, int p_fit_mip) {
	GardenTextureBaker baker;
	Dictionary spec;
	spec["lod_layer_dds_bytes"] = p_dds;
	spec["lod_layer_size"] = p_size;
	spec["lod_layer_format"] = p_format;
	spec["lod_layer_fit_mip"] = p_fit_mip;
	return baker.bake_terrain_lod_pages_v1(spec);
}

TEST_CASE("[GardenTextureBaker] LOD texture layer slicing skips larger replacer mips and means the fit mip") {
	const PackedByteArray dds = make_bc1_dds(16, 5, 0x00);
	const Dictionary out = run_layer(dds, 8, 0, 2);
	REQUIRE(bool(out["ok"]));
	CHECK(int(out["lod_layer_format"]) == 1);
	CHECK(int(out["lod_layer_width"]) == 16);
	const PackedByteArray layer = out["lod_layer_data"];
	REQUIRE(layer.size() == 32 + 8 + 8 + 8);
	CHECK(std::memcmp(layer.ptr(), dds.ptr() + 128 + 128, size_t(layer.size())) == 0);
	const PackedFloat32Array mean = out["lod_layer_mean"];
	REQUIRE(mean.size() == 3);
	CHECK(mean[0] == doctest::Approx(1.0f));
	CHECK(mean[1] == doctest::Approx(0.0f));
	CHECK(mean[2] == doctest::Approx(0.0f));
}

TEST_CASE("[GardenTextureBaker] LOD texture layer slicing rejects other formats and missing mips") {
	const PackedByteArray dds = make_bc1_dds(16, 5, 0x00);
	CHECK_FALSE(bool(run_layer(dds, 8, 3, -1)["ok"]));
	CHECK_FALSE(bool(run_layer(dds, 32, 0, -1)["ok"]));
	CHECK_FALSE(bool(run_layer(make_bc1_dds(16, 4, 0x00), 8, 0, -1)["ok"]));
	CHECK_FALSE(bool(run_layer(dds.slice(0, dds.size() - 1), 8, 0, -1)["ok"]));
}

TEST_CASE("[GardenTextureBaker] LOD texture blocks decode to rgb with a linear mean") {
	const PackedByteArray dds = make_bc1_dds(4, 1, 0x00);
	GardenTextureBaker baker;
	Dictionary spec;
	spec["lod_blocks_data"] = dds.slice(128);
	spec["lod_blocks_size"] = 4;
	spec["lod_blocks_format"] = 1;
	const Dictionary out = baker.bake_terrain_lod_pages_v1(spec);
	REQUIRE(bool(out["ok"]));
	const PackedByteArray rgb = out["lod_blocks_rgb"];
	REQUIRE(rgb.size() == 48);
	CHECK(rgb[0] == 0);
	spec["lod_blocks_data"] = make_bc1_dds(8, 2, 0x00).slice(128 + 32);
	spec["lod_blocks_size"] = 4;
	const Dictionary red = baker.bake_terrain_lod_pages_v1(spec);
	REQUIRE(bool(red["ok"]));
	const PackedByteArray red_rgb = red["lod_blocks_rgb"];
	CHECK(red_rgb[0] == 255);
	CHECK(red_rgb[1] == 0);
	CHECK(red_rgb[2] == 0);
	const PackedFloat32Array mean = red["lod_blocks_mean"];
	CHECK(mean[0] == doctest::Approx(1.0f));
	spec["lod_blocks_format"] = 2;
	CHECK_FALSE(bool(baker.bake_terrain_lod_pages_v1(spec)["ok"]));
}

static PackedByteArray make_flat_dds(int p_side, const char *p_fourcc, const std::vector<std::vector<uint8_t>> &p_mip_blocks) {
	std::vector<uint8_t> payload;
	int mips = 0;
	for (int side = p_side; side > 0; side >>= 1) {
		const std::vector<uint8_t> &block = p_mip_blocks[std::min(size_t(mips), p_mip_blocks.size() - 1)];
		mips++;
		const int blocks = std::max(1, side / 4) * std::max(1, side / 4);
		for (int b = 0; b < blocks; b++) {
			payload.insert(payload.end(), block.begin(), block.end());
		}
	}
	PackedByteArray out;
	out.resize(128 + int64_t(payload.size()));
	uint8_t *b = out.ptrw();
	std::memset(b, 0, 128);
	std::memcpy(b, "DDS ", 4);
	encode_uint32(124u, b + 4);
	encode_uint32(uint32_t(p_side), b + 12);
	encode_uint32(uint32_t(p_side), b + 16);
	encode_uint32(uint32_t(mips), b + 28);
	encode_uint32(32u, b + 76);
	encode_uint32(0x4u, b + 80);
	std::memcpy(b + 84, p_fourcc, 4);
	std::memcpy(b + 128, payload.data(), payload.size());
	return out;
}

static const std::vector<uint8_t> k_bc1_red = { 0x00, 0xF8, 0x00, 0xF8, 0x00, 0x00, 0x00, 0x00 };
static const std::vector<uint8_t> k_bc1_green = { 0xE0, 0x07, 0xE0, 0x07, 0x00, 0x00, 0x00, 0x00 };
static const std::vector<uint8_t> k_bc1_blue = { 0x1F, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x00 };
static const std::vector<uint8_t> k_bc1_white = { 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00 };
static const std::vector<uint8_t> k_bc3_white = { 0xFF, 0xFF, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0 };
static std::vector<uint8_t> bc3_of(const std::vector<uint8_t> &p_bc1) {
	std::vector<uint8_t> out = { 0xFF, 0xFF, 0, 0, 0, 0, 0, 0 };
	out.insert(out.end(), p_bc1.begin(), p_bc1.end());
	return out;
}

static constexpr float k_noise_full = 3.778f - 2.006f;

static Dictionary run_noise(const PackedByteArray &p_noise, const PackedByteArray &p_normals) {
	GardenTextureBaker baker;
	Dictionary spec;
	spec["noise_dds_bytes"] = p_noise;
	spec["detail_normals_dds_bytes"] = p_normals;
	return baker.bake_terrain_lod_pages_v1(spec);
}

static void check_noise_means(const Dictionary &p_out, const std::vector<std::array<float, 3>> &p_mip_means) {
	const PackedFloat32Array means = p_out["noise_means"];
	REQUIRE(means.size() == int64_t(p_mip_means.size()) * 3);
	for (size_t m = 0; m < p_mip_means.size(); m++) {
		CHECK(means[int64_t(m) * 3 + 0] == doctest::Approx(p_mip_means[m][0]));
		CHECK(means[int64_t(m) * 3 + 1] == doctest::Approx(p_mip_means[m][1]));
		CHECK(means[int64_t(m) * 3 + 2] == doctest::Approx(p_mip_means[m][2]));
	}
}

TEST_CASE("[GardenTextureBaker] LOD noise BC1 bakes per-mip linear means and slices the mip chain") {
	const PackedByteArray noise = make_flat_dds(8, "DXT1", { k_bc1_red, k_bc1_green, k_bc1_blue, k_bc1_white });
	const PackedByteArray normals = make_flat_dds(8, "DXT1", { k_bc1_blue, k_bc1_white, k_bc1_red, k_bc1_green });
	const Dictionary out = run_noise(noise, normals);
	REQUIRE(bool(out["ok"]));
	CHECK(bool(out["noise_ok"]));
	CHECK(int(out["noise_size"]) == 8);
	CHECK(int(out["noise_mips"]) == 4);
	CHECK(int(out["noise_format"]) == 1);
	const float f = k_noise_full;
	check_noise_means(out, { { f, 0.0f, 0.0f }, { 0.0f, f, 0.0f }, { 0.0f, 0.0f, f }, { f, f, f } });
	const PackedByteArray data = out["noise_data"];
	REQUIRE(data.size() == 32 + 8 + 8 + 8);
	CHECK(std::memcmp(data.ptr(), noise.ptr() + 128, size_t(data.size())) == 0);
	const PackedByteArray normals_data = out["detail_normals_data"];
	REQUIRE(normals_data.size() == data.size());
	CHECK(std::memcmp(normals_data.ptr(), normals.ptr() + 128, size_t(normals_data.size())) == 0);
	CHECK(std::memcmp(normals_data.ptr(), data.ptr(), size_t(data.size())) != 0);
}

TEST_CASE("[GardenTextureBaker] LOD noise BC3 reports format 3, per-mip linear means and sliced chains") {
	const PackedByteArray noise = make_flat_dds(4, "DXT5", { bc3_of(k_bc1_red), bc3_of(k_bc1_green), bc3_of(k_bc1_blue) });
	const PackedByteArray normals = make_flat_dds(4, "DXT5", { bc3_of(k_bc1_blue), bc3_of(k_bc1_red), bc3_of(k_bc1_green) });
	const Dictionary out = run_noise(noise, normals);
	REQUIRE(bool(out["ok"]));
	CHECK(bool(out["noise_ok"]));
	CHECK(int(out["noise_size"]) == 4);
	CHECK(int(out["noise_mips"]) == 3);
	CHECK(int(out["noise_format"]) == 3);
	const float f = k_noise_full;
	check_noise_means(out, { { f, 0.0f, 0.0f }, { 0.0f, f, 0.0f }, { 0.0f, 0.0f, f } });
	const PackedByteArray data = out["noise_data"];
	REQUIRE(data.size() == 16 * 3);
	CHECK(std::memcmp(data.ptr(), noise.ptr() + 128, size_t(data.size())) == 0);
	const PackedByteArray normals_data = out["detail_normals_data"];
	REQUIRE(normals_data.size() == data.size());
	CHECK(std::memcmp(normals_data.ptr(), normals.ptr() + 128, size_t(normals_data.size())) == 0);
	CHECK(std::memcmp(normals_data.ptr(), data.ptr(), size_t(data.size())) != 0);
}

TEST_CASE("[GardenTextureBaker] LOD noise rejects empty, truncated and mismatched DDS") {
	const PackedByteArray good = make_flat_dds(8, "DXT1", { k_bc1_red });
	const Dictionary empty = run_noise(PackedByteArray(), good);
	CHECK_FALSE(bool(empty["ok"]));
	CHECK_FALSE(bool(empty.get("noise_ok", false)));
	CHECK_FALSE(bool(run_noise(good.slice(0, good.size() - 1), good)["ok"]));
	CHECK_FALSE(bool(run_noise(good, make_flat_dds(8, "DXT5", { k_bc3_white }))["ok"]));
}

} // namespace TestGardenTerrainLodTextures
