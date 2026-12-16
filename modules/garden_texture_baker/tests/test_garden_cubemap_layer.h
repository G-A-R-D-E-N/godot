#pragma once

#include "tests/test_macros.h"

#include "modules/garden_texture_baker/baker_cubemap_layer.h"

namespace TestGardenCubemapLayer {

static PackedByteArray five_texels() {
	PackedByteArray rgba;
	rgba.resize(20);
	uint8_t *w = rgba.ptrw();
	for (int t = 0; t < 5; t++) {
		w[t * 4 + 0] = 100;
		w[t * 4 + 1] = 50;
		w[t * 4 + 2] = 25;
		w[t * 4 + 3] = 7;
	}
	return rgba;
}

static PackedFloat64Array constant_layer(int p_texels, double p_value) {
	PackedFloat64Array layer;
	layer.resize(p_texels * 3);
	double *w = layer.ptrw();
	for (int i = 0; i < p_texels * 3; i++) {
		w[i] = p_value;
	}
	return layer;
}

static void check_shifted_texels(const PackedByteArray &p_out, int p_texels) {
	CHECK(p_out.size() == p_texels * 4);
	for (int t = 0; t < p_texels; t++) {
		CHECK(p_out[t * 4 + 0] == 151);
		CHECK(p_out[t * 4 + 1] == 101);
		CHECK(p_out[t * 4 + 2] == 76);
		CHECK(p_out[t * 4 + 3] == 7);
	}
}

TEST_CASE("[GardenTextureBaker] Cubemap layer chain adds the bilinear delta to every mip") {
	const PackedByteArray out = GardenBaker::bake_cubemap_layer(five_texels(), 2, 2, constant_layer(4, 0.2), 2, 2, true);
	check_shifted_texels(out, 5);
}

TEST_CASE("[GardenTextureBaker] Cubemap layer without downsample writes the base level only") {
	const PackedByteArray out = GardenBaker::bake_cubemap_layer(five_texels(), 2, 2, constant_layer(4, 0.2), 2, 2, false);
	check_shifted_texels(out, 4);
}

TEST_CASE("[GardenTextureBaker] Cubemap layer clamps to byte range") {
	PackedByteArray rgba = five_texels();
	rgba.ptrw()[0] = 250;
	const PackedByteArray out = GardenBaker::bake_cubemap_layer(rgba, 2, 2, constant_layer(4, 0.2), 2, 2, false);
	CHECK(out[0] == 255);
}

TEST_CASE("[GardenTextureBaker] Cubemap atlas layer samples each mip through the source UVs") {
	PackedFloat32Array uvs;
	uvs.resize(10);
	for (int i = 0; i < 10; i++) {
		uvs.ptrw()[i] = 0.5f;
	}
	PackedInt32Array levels;
	levels.resize(2);
	levels.ptrw()[0] = 0;
	levels.ptrw()[1] = 1;
	const PackedByteArray out = GardenBaker::bake_cubemap_atlas_layer(five_texels(), constant_layer(4, 0.2), 2, 2, 2, 2, 2, levels, uvs, true);
	check_shifted_texels(out, 5);
}

} // namespace TestGardenCubemapLayer
