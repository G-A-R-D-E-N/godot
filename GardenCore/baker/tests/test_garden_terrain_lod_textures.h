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

} // namespace TestGardenTerrainLodTextures
