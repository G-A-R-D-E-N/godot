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

namespace TestSunCookie {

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
	// Center pixel should be attenuated by (1 - 0.5)^1.0 = 0.5.
	const float center = texels[(size / 2) * size + (size / 2)];
	CHECK(center == doctest::Approx(0.5f).epsilon(0.01f));
	// Corner pixel outside the patch + grown band should remain 1.0.
	CHECK(texels[0] == doctest::Approx(1.0f));
}

} // namespace TestSunCookie
