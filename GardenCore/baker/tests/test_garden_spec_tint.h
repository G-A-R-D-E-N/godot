/**************************************************************************/
/*  test_garden_spec_tint.h                                                */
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

#include "GardenCore/baker/baker_spec_tint.h"

namespace TestGardenSpecTint {

static std::vector<uint8_t> uniform_rgba(int p_texels, uint8_t p_red) {
	std::vector<uint8_t> rgba(size_t(p_texels) * 4, 0);
	for (int t = 0; t < p_texels; t++) {
		rgba[size_t(t) * 4] = p_red;
	}
	return rgba;
}

static GardenBaker::SpecTintPart whole_tile_part() {
	GardenBaker::SpecTintPart part;
	part.uvs = { 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f };
	part.tris = { 0, 1, 2, 0, 2, 3 };
	return part;
}

TEST_CASE("[GardenTextureBaker] Spec tint smoothness is the red channel over 255") {
	GardenBaker::SpecTintGroup group;
	const std::vector<uint8_t> rgba = uniform_rgba(4, 128);
	CHECK(GardenBaker::bake_spec_tint_group(rgba.data(), 2, 2, { whole_tile_part() }, 0, 1.0, group));
	CHECK(group.smoothness.size() == 4);
	for (float s : group.smoothness) {
		CHECK(s == doctest::Approx(128.0 / 255.0).epsilon(1e-6));
	}
}

TEST_CASE("[GardenTextureBaker] Spec tint over a uniform tile writes one colour to every texel") {
	GardenBaker::SpecTintGroup group;
	const std::vector<uint8_t> rgba = uniform_rgba(4, 128);
	CHECK(GardenBaker::bake_spec_tint_group(rgba.data(), 2, 2, { whole_tile_part() }, 0, 1.0, group));
	CHECK(group.spec.size() == 12);
	for (size_t i = 0; i < group.spec.size(); i++) {
		CHECK(group.spec[i] == group.spec[i % 3]);
	}
	CHECK(group.guard.non_finite_triangles == 0);
	CHECK(group.guard.whole_tile_parts == 0);
	CHECK(group.guard.spread_triangles == 0);
}

TEST_CASE("[GardenTextureBaker] Spec full layer scales smoothness by each diffuse weight") {
	const double weight[3] = { 0.5, 0.25, 1.0 };
	const std::vector<double> layer = GardenBaker::spec_full_layer({ 0.5f }, weight);
	REQUIRE(layer.size() == 3);
	CHECK(layer[0] == doctest::Approx(0.25));
	CHECK(layer[1] == doctest::Approx(0.125));
	CHECK(layer[2] == doctest::Approx(0.5));
}

} // namespace TestGardenSpecTint
