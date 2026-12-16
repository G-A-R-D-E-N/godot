/**************************************************************************/
/*  test_garden_scenery_geometry.h                                        */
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

#include "modules/garden_texture_baker/baker_scenery_decimator.h"
#include "modules/garden_texture_baker/baker_scenery_mesh.h"

#include <cmath>
#include <limits>
#include <vector>

namespace TestGardenSceneryGeometry {

using namespace GardenSceneryKernels;

static std::vector<double> unit_square(double p_height) {
	return { 0, 0, p_height, 10, 0, p_height, 10, 10, p_height, 0, 0, p_height, 10, 10, p_height, 0, 10, p_height };
}

static DecimatorSettings decimator_settings() {
	DecimatorSettings settings;
	settings.border_weight = 64;
	settings.fold_weight = 32;
	settings.fold_dot = 0.65;
	settings.min_facing = 0.2;
	settings.weld_fraction = 1e-6;
	settings.weld_metres = 0.005;
	settings.max_refills = 8;
	return settings;
}

TEST_CASE("[GardenScenery] The seeded random sequence is the .NET one") {
	DotNetRandom one(1);
	CHECK(one.next() == 534011718);
	CHECK(one.next() == 237820880);
	DotNetRandom zero(0);
	CHECK(zero.next() == 1559595546);
}

TEST_CASE("[GardenScenery] Closest distance and the errors between two parallel sheets") {
	const std::vector<double> low = unit_square(0), high = unit_square(3);
	ErrorMesh a, b;
	REQUIRE(a.build(low.data(), low.size(), 16, 35));
	REQUIRE(b.build(high.data(), high.size(), 16, 35));
	CHECK(a.distance(5, 5, 2) == 2);
	CHECK(a.distance(13, 5, 4) == 5);
	CHECK(a.surface_error(b, 200, 0.9, 1) == doctest::Approx(3));
	CHECK(a.lost_error(b, 200, 0.99, 1) == doctest::Approx(3));
	CHECK(a.roofline_error(a, 0.99) == 0);
	CHECK(a.roofline_error(b, 0.99) == doctest::Approx(3));
}

TEST_CASE("[GardenScenery] The tree returns the nearest of many triangles") {
	std::vector<double> soup;
	for (int i = 0; i < 100; i++) {
		const double x = i * 4;
		soup.insert(soup.end(), { x, 0, 0, x + 1, 0, 0, x, 1, 0 });
	}
	ErrorMesh mesh;
	REQUIRE(mesh.build(soup.data(), soup.size(), 0, 0));
	CHECK(mesh.distance(0, 0, 7) == 7);
	CHECK(mesh.distance(396, 0, 2) == 2);
	CHECK(mesh.distance(202, 0, 0) == 1);
}

TEST_CASE("[GardenScenery] Empty and unusable input") {
	const std::vector<double> square = unit_square(0);
	ErrorMesh mesh, empty, bad;
	REQUIRE(mesh.build(square.data(), square.size(), 16, 35));
	REQUIRE(empty.build(nullptr, 0, 16, 35));
	CHECK(std::isinf(empty.distance(0, 0, 0)));
	CHECK(std::isinf(mesh.surface_error(empty, 10, 0.9, 1)));
	CHECK(std::isinf(mesh.lost_error(empty, 10, 0.99, 1)));
	CHECK(mesh.roofline_error(empty, 0.99) == 0);
	std::vector<double> broken = square;
	broken[0] = std::numeric_limits<double>::quiet_NaN();
	CHECK_FALSE(bad.build(broken.data(), broken.size(), 0, 0));
	CHECK_FALSE(bad.build(square.data(), 10, 0, 0));
}

TEST_CASE("[GardenScenery] Decimating a flat grid reaches its targets and keeps valid indices") {
	const int side = 9;
	std::vector<float> positions;
	std::vector<int32_t> indices;
	for (int y = 0; y < side; y++) {
		for (int x = 0; x < side; x++) {
			positions.insert(positions.end(), { static_cast<float>(x), static_cast<float>(y), 0.0f });
		}
	}
	for (int y = 0; y < side - 1; y++) {
		for (int x = 0; x < side - 1; x++) {
			const int a = y * side + x;
			indices.insert(indices.end(), { a, a + 1, a + side, a + 1, a + side + 1, a + side });
		}
	}
	DecimatorInput input;
	input.positions = positions.data();
	input.position_count = positions.size();
	input.indices = indices.data();
	input.index_count = indices.size();

	DecimatorLevels first, second;
	REQUIRE(decimate({ input }, { 64, 32 }, decimator_settings(), first));
	REQUIRE(decimate({ input }, { 64, 32 }, decimator_settings(), second));
	CHECK(first == second);
	REQUIRE(first.size() == 2u);
	CHECK(first[0][0].size() / 3 <= 64u);
	CHECK(first[1][0].size() / 3 <= 32u);
	for (const int32_t index : first[1][0]) {
		CHECK((index >= 0 && index < side * side));
	}

	positions[0] = std::numeric_limits<float>::quiet_NaN();
	DecimatorLevels none;
	REQUIRE(decimate({ input }, { 64 }, decimator_settings(), none));
	CHECK(none.empty());
}

TEST_CASE("[GardenScenery] Raster mask marks the grid points inside a triangle") {
	const float triangle[9] = { 0, 0, 0, 2, 0, 0, 0, 2, 0 };
	uint8_t mask[9] = {};
	const RasterGrid grid = { 0, 2, 3, 3, 1.0, 1e-3 };
	raster_mask(triangle, 9, grid, mask);
	const uint8_t expected[9] = { 1, 0, 0, 1, 1, 0, 1, 1, 1 };
	for (int i = 0; i < 9; i++) {
		CHECK(mask[i] == expected[i]);
	}
}

} // namespace TestGardenSceneryGeometry
