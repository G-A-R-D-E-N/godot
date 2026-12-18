/**************************************************************************/
/*  test_sun_cookie.h                                                     */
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

#include "GardenCore/baker/baker_sun_cookie.h"

#include "tests/test_macros.h"

#include <cmath>

namespace TestSunCookie {

static Dictionary grid_patch(float p_x0, float p_z0, float p_size, int p_cells, float p_alpha) {
	PackedVector3Array verts;
	for (int j = 0; j <= p_cells; j++) {
		for (int i = 0; i <= p_cells; i++) {
			verts.push_back(Vector3(p_x0 + p_size * float(i) / float(p_cells), 3.0f, p_z0 + p_size * float(j) / float(p_cells)));
		}
	}
	PackedInt32Array idx;
	const int stride = p_cells + 1;
	for (int j = 0; j < p_cells; j++) {
		for (int i = 0; i < p_cells; i++) {
			const int a = j * stride + i;
			idx.push_back(a);
			idx.push_back(a + 1);
			idx.push_back(a + stride + 1);
			idx.push_back(a);
			idx.push_back(a + stride + 1);
			idx.push_back(a + stride);
		}
	}
	Dictionary patch;
	patch["alpha"] = p_alpha;
	patch["vertices"] = verts;
	patch["indices"] = idx;
	return patch;
}

static float texel_at(const Dictionary &p_res, double p_x, double p_z) {
	const int size = int(p_res.get("size", 0));
	const double scale = double(p_res.get("scale", 1.0));
	const int px = int(std::floor((p_x - double(p_res.get("min_x", 0.0))) / scale * size));
	const int pz = int(std::floor((p_z - double(p_res.get("min_z", 0.0))) / scale * size));
	const PackedFloat32Array texels = p_res.get("texels", PackedFloat32Array());
	return texels[pz * size + px];
}

TEST_CASE("[GardenBaker] SunCookie rejects empty patches and low sun") {
	Dictionary empty_spec;
	empty_spec["to_light"] = Vector3(0.0f, 1.0f, 0.0f);
	empty_spec["reach"] = 0.2;
	CHECK_FALSE(bool(GardenBaker::bake_sun_cookie(empty_spec).get("ok", false)));

	PackedVector3Array verts;
	verts.push_back(Vector3(0, 2, 0));
	verts.push_back(Vector3(1, 2, 0));
	verts.push_back(Vector3(0, 2, 1));
	PackedInt32Array idx;
	idx.push_back(0);
	idx.push_back(1);
	idx.push_back(2);
	Dictionary patch;
	patch["alpha"] = 0.5f;
	patch["vertices"] = verts;
	patch["indices"] = idx;
	Array patches;
	patches.push_back(patch);

	Dictionary low_sun;
	low_sun["patches"] = patches;
	low_sun["to_light"] = Vector3(1.0f, 0.01f, 0.0f);
	low_sun["top"] = 3.0;
	low_sun["step_rad"] = 0.01;
	low_sun["reach"] = 0.2;
	CHECK_FALSE(bool(GardenBaker::bake_sun_cookie(low_sun).get("ok", false)));
}

TEST_CASE("[GardenBaker] SunCookie bakes tinted patch and hole override") {
	PackedVector3Array verts;
	verts.push_back(Vector3(-1, 3, -1));
	verts.push_back(Vector3(1, 3, -1));
	verts.push_back(Vector3(1, 3, 1));
	verts.push_back(Vector3(-1, 3, 1));
	PackedInt32Array idx;
	idx.push_back(0);
	idx.push_back(1);
	idx.push_back(2);
	idx.push_back(0);
	idx.push_back(2);
	idx.push_back(3);

	Dictionary patch;
	patch["alpha"] = 0.5f;
	patch["vertices"] = verts;
	patch["indices"] = idx;
	Array patches;
	patches.push_back(patch);

	Dictionary spec;
	spec["patches"] = patches;
	spec["to_light"] = Vector3(0.0f, 1.0f, 0.0f);
	spec["top"] = 4.0;
	spec["step_rad"] = 0.01;
	spec["reach"] = 0.1;
	spec["max_threads"] = 2;

	const Dictionary res = GardenBaker::bake_sun_cookie(spec);
	REQUIRE(bool(res.get("ok", false)));
	const int size = int(res.get("size", 0));
	CHECK(size >= 256);
	const PackedFloat32Array texels = res.get("texels", PackedFloat32Array());
	REQUIRE(texels.size() == size * size);
	const float center = texels[(size / 2) * size + (size / 2)];
	CHECK(center == doctest::Approx(0.5f).epsilon(0.01f));
	CHECK(texels[0] == doctest::Approx(1.0f));
}

TEST_CASE("[GardenBaker] SunCookie hole restores full light inside a patch") {
	PackedVector3Array hole;
	hole.push_back(Vector3(-0.25f, 3.0f, -0.25f));
	hole.push_back(Vector3(0.25f, 3.0f, -0.25f));
	hole.push_back(Vector3(0.25f, 3.0f, 0.25f));
	hole.push_back(Vector3(-0.25f, 3.0f, 0.25f));
	Array patches;
	patches.push_back(grid_patch(-1.0f, -1.0f, 2.0f, 1, 0.5f));
	Array holes;
	holes.push_back(hole);

	Dictionary spec;
	spec["patches"] = patches;
	spec["holes"] = holes;
	spec["to_light"] = Vector3(0.0f, 1.0f, 0.0f);
	spec["top"] = 4.0;
	spec["step_rad"] = 0.01;
	spec["reach"] = 0.1;
	spec["max_threads"] = 1;

	const Dictionary res = GardenBaker::bake_sun_cookie(spec);
	REQUIRE(bool(res.get("ok", false)));
	CHECK(int(res.get("size", 0)) == 256);
	CHECK(double(res.get("scale", 0.0)) == doctest::Approx(3.2));
	CHECK(texel_at(res, 0.0, 0.0) == doctest::Approx(1.0f));
	CHECK(texel_at(res, 0.6, 0.6) == doctest::Approx(0.5f));
	CHECK(texel_at(res, 0.0, 0.6) == doctest::Approx(0.5f));
	CHECK(texel_at(res, 0.6, 0.0) == doctest::Approx(0.5f));
	CHECK(texel_at(res, 1.05, 0.0) == doctest::Approx(0.5f));
	CHECK(texel_at(res, 1.3, 0.0) == doctest::Approx(1.0f));
}

TEST_CASE("[GardenBaker] SunCookie edge grid assigns grown overlap to the nearest patch") {
	Array patches;
	patches.push_back(grid_patch(0.0f, 0.0f, 1.0f, 5, 0.75f));
	patches.push_back(grid_patch(1.6f, 0.0f, 1.0f, 5, 0.5f));

	Dictionary spec;
	spec["patches"] = patches;
	spec["to_light"] = Vector3(0.0f, 1.0f, 0.0f);
	spec["top"] = 4.0;
	spec["step_rad"] = 0.01;
	spec["reach"] = 0.5;
	spec["max_threads"] = 2;

	const Dictionary res = GardenBaker::bake_sun_cookie(spec);
	REQUIRE(bool(res.get("ok", false)));
	CHECK(int(res.get("size", 0)) == 512);
	CHECK(double(res.get("scale", 0.0)) == doctest::Approx(4.6));
	CHECK(texel_at(res, 0.5, 0.5) == doctest::Approx(0.25f));
	CHECK(texel_at(res, 2.1, 0.5) == doctest::Approx(0.5f));
	CHECK(texel_at(res, 1.05, 0.5) == doctest::Approx(0.25f));
	CHECK(texel_at(res, 1.2, 0.5) == doctest::Approx(0.25f));
	CHECK(texel_at(res, 1.4, 0.5) == doctest::Approx(0.5f));
	CHECK(texel_at(res, 1.55, 0.5) == doctest::Approx(0.5f));
	CHECK(texel_at(res, 1.2, 1.4) == doctest::Approx(0.25f));
	CHECK(texel_at(res, 1.4, 1.4) == doctest::Approx(0.5f));
	CHECK(texel_at(res, 0.5, 1.7) == doctest::Approx(1.0f));
}

TEST_CASE("[GardenBaker] SunCookie rejects patches without triangles") {
	PackedVector3Array verts;
	verts.push_back(Vector3(0, 2, 0));
	Dictionary patch;
	patch["alpha"] = 0.5f;
	patch["vertices"] = verts;
	patch["indices"] = PackedInt32Array();
	Array patches;
	patches.push_back(patch);

	Dictionary spec;
	spec["patches"] = patches;
	spec["to_light"] = Vector3(0.0f, 1.0f, 0.0f);
	spec["reach"] = 0.2;
	CHECK_FALSE(bool(GardenBaker::bake_sun_cookie(spec).get("ok", false)));
}

} // namespace TestSunCookie
