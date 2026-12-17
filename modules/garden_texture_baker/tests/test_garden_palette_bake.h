/**************************************************************************/
/*  test_garden_palette_bake.h                                            */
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

#include "modules/garden_texture_baker/baker_palette_bake.h"

TEST_CASE("[GardenTextureBaker] Palette bake uv 1x1 copies palette colour and keeps alpha") {
	PackedByteArray pixels;
	pixels.push_back(0);
	pixels.push_back(0);
	pixels.push_back(0);
	pixels.push_back(77);
	PackedByteArray palette;
	palette.push_back(10);
	palette.push_back(20);
	palette.push_back(30);
	palette.push_back(255);
	PackedFloat32Array rows;
	rows.push_back(0.5f);
	PackedFloat32Array cover;
	cover.push_back(1.0f);
	Dictionary spec;
	spec["kind"] = "uv";
	spec["pixels"] = pixels;
	spec["width"] = 1;
	spec["height"] = 1;
	spec["rows"] = rows;
	spec["cover"] = cover;
	spec["palette"] = palette;
	spec["palette_width"] = 1;
	spec["palette_height"] = 1;
	Array specs;
	specs.push_back(spec);
	Array out = GardenBaker::palette_bake_batch(specs);
	REQUIRE(out.size() == 1);
	PackedByteArray baked = out[0];
	REQUIRE(baked.size() == 4);
	CHECK(baked[0] == 10);
	CHECK(baked[1] == 20);
	CHECK(baked[2] == 30);
	CHECK(baked[3] == 77);
}

static Dictionary one_texel_atlas_spec(const PackedInt32Array &p_source) {
	PackedByteArray diffuse;
	diffuse.push_back(0);
	diffuse.push_back(0);
	diffuse.push_back(0);
	diffuse.push_back(2);
	diffuse.push_back(0);
	diffuse.push_back(0);
	diffuse.push_back(0);
	diffuse.push_back(3);
	PackedByteArray palette;
	palette.push_back(10);
	palette.push_back(20);
	palette.push_back(30);
	palette.push_back(255);
	PackedFloat64Array affine;
	affine.push_back(1.0);
	affine.push_back(0.0);
	affine.push_back(1.0);
	affine.push_back(0.0);
	PackedFloat32Array rows;
	rows.push_back(0.0f);
	Dictionary level;
	level["offset"] = 0;
	level["mip_width"] = 2;
	level["mip_height"] = 1;
	level["width"] = 1;
	level["height"] = 1;
	level["source"] = p_source;
	level["rows"] = rows;
	Array levels;
	levels.push_back(level);
	Dictionary spec;
	spec["kind"] = "atlas";
	spec["pixels"] = diffuse;
	spec["affine"] = affine;
	spec["palette"] = palette;
	spec["palette_width"] = 1;
	spec["palette_height"] = 1;
	spec["levels"] = levels;
	return spec;
}

TEST_CASE("[GardenTextureBaker] Palette bake atlas alpha rounds exact halves to even") {
	PackedInt32Array source;
	source.push_back(0);
	Array specs;
	specs.push_back(one_texel_atlas_spec(source));
	Array out = GardenBaker::palette_bake_batch(specs);
	REQUIRE(out.size() == 1);
	PackedByteArray baked = out[0];
	REQUIRE(baked.size() == 4);
	CHECK(baked[0] == 10);
	CHECK(baked[1] == 20);
	CHECK(baked[2] == 30);
	CHECK(baked[3] == 2);
}

TEST_CASE("[GardenTextureBaker] Palette bake atlas rejects source entries that point outside the level or the affine table") {
	const int32_t bad[] = { -3, 1, -2147483647 - 1 };
	for (const int32_t value : bad) {
		PackedInt32Array source;
		source.push_back(value);
		Array specs;
		specs.push_back(one_texel_atlas_spec(source));
		Array out = GardenBaker::palette_bake_batch(specs);
		REQUIRE(out.size() == 1);
		PackedByteArray baked = out[0];
		CHECK(baked.size() == 0);
	}
}

TEST_CASE("[GardenTextureBaker] Palette bake atlas rejects a mip footprint whose byte size overflows") {
	PackedInt32Array source;
	source.push_back(0);
	Dictionary spec = one_texel_atlas_spec(source);
	Array levels = spec["levels"];
	Dictionary level = levels[0];
	level["mip_width"] = 2147483647;
	level["mip_height"] = 2147483647;
	Array specs;
	specs.push_back(spec);
	Array out = GardenBaker::palette_bake_batch(specs);
	REQUIRE(out.size() == 1);
	PackedByteArray baked = out[0];
	CHECK(baked.size() == 0);
}

TEST_CASE("[GardenTextureBaker] Palette bake rejects a spec with mismatched sizes") {
	Dictionary spec;
	spec["kind"] = "uv";
	spec["pixels"] = PackedByteArray();
	spec["width"] = 1;
	spec["height"] = 1;
	Array specs;
	specs.push_back(spec);
	Array out = GardenBaker::palette_bake_batch(specs);
	REQUIRE(out.size() == 1);
	PackedByteArray baked = out[0];
	CHECK(baked.size() == 0);
}
