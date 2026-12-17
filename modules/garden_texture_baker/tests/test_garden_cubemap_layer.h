/**************************************************************************/
/*  test_garden_cubemap_layer.h                                           */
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
	GardenBaker::CubemapAtlasLayerArgs args;
	args.layer_width = 2;
	args.layer_height = 2;
	args.diffuse_width = 2;
	args.atlas_width = 2;
	args.atlas_height = 2;
	args.source_levels = levels;
	args.source_uvs = uvs;
	args.clamp = true;
	const PackedByteArray out = GardenBaker::bake_cubemap_atlas_layer(five_texels(), constant_layer(4, 0.2), args);
	check_shifted_texels(out, 5);
}

} // namespace TestGardenCubemapLayer
