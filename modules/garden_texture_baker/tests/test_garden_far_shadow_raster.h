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

static PackedInt32Array one_triangle() {
	PackedInt32Array counts;
	counts.resize(1);
	counts.ptrw()[0] = 1;
	return counts;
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

static Dictionary raster(const PackedFloat32Array &p_positions) {
	return GardenBaker::far_shadow_raster_region(p_positions, one_triangle(), identity_matrix(), 0, 0, 0, 0, 8.0, 0.125, 64, 4, 0.6);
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

} // namespace TestGardenFarShadowRaster
