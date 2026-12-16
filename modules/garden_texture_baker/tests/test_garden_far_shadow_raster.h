/**************************************************************************/
/*  test_garden_far_shadow_raster.h                                       */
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

#include "modules/garden_texture_baker/baker_far_shadow_raster.h"

#include <cmath>

namespace TestGardenFarShadowRaster {

static PackedFloat64Array identity_matrix() {
	PackedFloat64Array m;
	m.resize(12);
	double *w = m.ptrw();
	for (int i = 0; i < 12; i++) {
		w[i] = 0;
	}
	w[0] = 1;
	w[5] = 1;
	w[10] = 1;
	return m;
}

static PackedInt32Array ints(int p_value, int p_count = 1) {
	PackedInt32Array out;
	out.resize(p_count);
	out.fill(p_value);
	return out;
}

static PackedFloat32Array floats(float p_a, float p_b, float p_c) {
	PackedFloat32Array out;
	out.push_back(p_a);
	out.push_back(p_b);
	out.push_back(p_c);
	return out;
}

static PackedFloat32Array triangle_at(float p_east, float p_north, float p_z) {
	PackedFloat32Array positions;
	positions.resize(9);
	float *w = positions.ptrw();
	for (int v = 0; v < 3; v++) {
		w[v * 3] = p_east;
		w[v * 3 + 1] = p_north;
		w[v * 3 + 2] = p_z;
	}
	return positions;
}

static GardenBaker::FarShadowRasterRequest unit_request(const PackedFloat32Array &p_positions, const PackedInt32Array &p_placement_meshes, const PackedFloat64Array &p_matrices) {
	GardenBaker::FarShadowRasterRequest request;
	request.positions = p_positions;
	request.mesh_triangle_counts = ints(1);
	request.placement_meshes = p_placement_meshes;
	request.matrices = p_matrices;
	request.min_cell_x = 0;
	request.min_cell_y = 0;
	request.max_cell_x = 0;
	request.max_cell_y = 0;
	request.cell_metres = 8.0;
	request.texel_metres = 0.125;
	request.texels_per_cell = 64;
	request.sub_samples = 4;
	request.spacing = 0.6;
	return request;
}

static Dictionary raster(const PackedFloat32Array &p_positions, const Dictionary &p_tests = Dictionary()) {
	GardenBaker::FarShadowRasterRequest request = unit_request(p_positions, ints(0), identity_matrix());
	request.tests = p_tests;
	return GardenBaker::far_shadow_raster_region(request);
}

static Dictionary one_test(int p_mask_byte, const PackedFloat32Array &p_alphas, float p_threshold, bool p_dither) {
	PackedFloat32Array uvs;
	uvs.resize(6);
	uvs.fill(0.5f);
	PackedByteArray texel;
	texel.push_back((uint8_t)MAX(p_mask_byte, 0));
	Array masks;
	masks.push_back(texel);
	PackedFloat32Array threshold;
	threshold.push_back(p_threshold);
	PackedByteArray dither;
	dither.push_back(p_dither ? 1 : 0);
	Dictionary d;
	d["uvs"] = uvs;
	d["alphas"] = p_alphas;
	d["tri_test"] = ints(0);
	d["test_mask"] = ints(p_mask_byte < 0 ? -1 : 0);
	d["test_channel"] = ints(0);
	d["test_threshold"] = threshold;
	d["test_dither"] = dither;
	d["masks"] = masks;
	d["mask_size"] = ints(1);
	d["mask_channels"] = ints(1);
	return d;
}

static int64_t samples_with(const Dictionary &p_tests) {
	return raster(triangle_at(0.0625f, 0.0625f, 3.0f), p_tests)["samples"];
}

TEST_CASE("[GardenTextureBaker] Far shadow raster degenerate triangle marks one texel") {
	Dictionary out = raster(triangle_at(0.0625f, 0.0625f, 3.0f));
	REQUIRE(out.has("mask"));
	const int64_t samples = out["samples"];
	const PackedInt32Array mask = out["mask"];
	const PackedFloat32Array top = out["top"];
	const PackedFloat32Array bottom = out["bottom"];
	REQUIRE(mask.size() == 4096);
	CHECK(samples == 3);
	CHECK(mask[0] == 1 << 10);
	CHECK(mask[1] == 0);
	CHECK(top[0] == 3.0f);
	CHECK(bottom[0] == 3.0f);
}

TEST_CASE("[GardenTextureBaker] Far shadow raster triangle outside the cell bounds marks nothing") {
	Dictionary out = raster(triangle_at(100.0f, 100.0f, 0.0f));
	const int64_t samples = out["samples"];
	const PackedInt32Array mask = out["mask"];
	CHECK(samples == 0);
	CHECK(mask[0] == 0);
}

TEST_CASE("[GardenTextureBaker] Far shadow raster non-finite triangle marks nothing") {
	Dictionary out = raster(triangle_at(0.0625f, 0.0625f, INFINITY));
	const int64_t samples = out["samples"];
	const PackedInt32Array mask = out["mask"];
	CHECK(samples == 0);
	CHECK(mask[0] == 0);
}

TEST_CASE("[GardenTextureBaker] Far shadow raster dithers against the mask texel") {
	const PackedFloat32Array opaque = floats(1.0f, 1.0f, 1.0f);
	CHECK(samples_with(one_test(255, opaque, 0.0f, true)) == 3);
	CHECK(samples_with(one_test(0, opaque, 0.0f, true)) == 0);
	CHECK(samples_with(one_test(-1, opaque, 0.0f, true)) == 3);
}

TEST_CASE("[GardenTextureBaker] Far shadow raster thresholds mask times vertex alpha") {
	CHECK(samples_with(one_test(255, floats(1.0f, 1.0f, 1.0f), 1.0f, false)) == 3);
	CHECK(samples_with(one_test(255, floats(0.5f, 0.5f, 0.5f), 0.6f, false)) == 0);
	CHECK(samples_with(one_test(255, floats(1.0f, 0.0f, 0.0f), 0.5f, false)) == 1);
}

TEST_CASE("[GardenTextureBaker] Far shadow raster places one mesh twice") {
	PackedFloat64Array matrices = identity_matrix();
	matrices.append_array(identity_matrix());
	Dictionary out = GardenBaker::far_shadow_raster_region(unit_request(triangle_at(0.0625f, 0.0625f, 3.0f), ints(0, 2), matrices));
	const int64_t samples = out["samples"];
	CHECK(samples == 6);
}

TEST_CASE("[GardenTextureBaker] Far shadow raster rejects a test index out of range") {
	Dictionary tests = one_test(255, floats(1.0f, 1.0f, 1.0f), 0.0f, true);
	tests["tri_test"] = ints(1);
	CHECK(raster(triangle_at(0.0625f, 0.0625f, 3.0f), tests).is_empty());
}

} // namespace TestGardenFarShadowRaster
