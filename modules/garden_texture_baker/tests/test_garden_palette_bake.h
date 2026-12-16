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

TEST_CASE("[GardenTextureBaker] Palette bake atlas alpha rounds exact halves to even") {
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
	PackedInt32Array source;
	source.push_back(0);
	PackedFloat32Array rows;
	rows.push_back(0.0f);
	Dictionary level;
	level["offset"] = 0;
	level["mip_width"] = 2;
	level["mip_height"] = 1;
	level["width"] = 1;
	level["height"] = 1;
	level["source"] = source;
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
	Array specs;
	specs.push_back(spec);
	Array out = GardenBaker::palette_bake_batch(specs);
	REQUIRE(out.size() == 1);
	PackedByteArray baked = out[0];
	REQUIRE(baked.size() == 4);
	CHECK(baked[0] == 10);
	CHECK(baked[1] == 20);
	CHECK(baked[2] == 30);
	CHECK(baked[3] == 2);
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
