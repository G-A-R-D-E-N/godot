/**************************************************************************/
/*  test_skin_mesh.h                                                      */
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

#include "GardenCore/baker/baker_skin_mesh.h"

#include "tests/test_macros.h"

namespace TestSkinMesh {

static Dictionary one_triangle_part() {
	PackedFloat32Array positions;
	for (float f : { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f }) {
		positions.push_back(f);
	}
	PackedInt32Array indices;
	for (int i : { 0, 1, 2, 2 }) {
		indices.push_back(i);
	}
	PackedFloat32Array normals;
	PackedFloat32Array tangents;
	for (int v = 0; v < 3; v++) {
		for (float f : { 0.0f, 0.0f, 1.0f }) {
			normals.push_back(f);
		}
		for (float f : { 1.0f, 0.0f, 0.0f, 1.0f }) {
			tangents.push_back(f);
		}
	}
	Dictionary part;
	part["positions"] = positions;
	part["indices"] = indices;
	part["normals"] = normals;
	part["tangents"] = tangents;
	return part;
}

static Dictionary build_one(const Dictionary &p_part) {
	Array parts;
	parts.push_back(p_part);
	Dictionary spec;
	spec["parts"] = parts;
	return GardenBaker::build_skinned_parts_v1(spec);
}

TEST_CASE("[GardenTextureBaker] build_skinned_parts_v1 flips winding and builds the FO4 tangent frame") {
	const Dictionary res = build_one(one_triangle_part());
	REQUIRE(bool(res["ok"]));
	const Dictionary out = Array(res["parts"])[0];
	const PackedInt32Array tris = out["tris"];
	REQUIRE(tris.size() == 3);
	CHECK(tris[0] == 0);
	CHECK(tris[1] == 2);
	CHECK(tris[2] == 1);
	const PackedVector3Array verts = out["vertices"];
	REQUIRE(verts.size() == 3);
	CHECK(verts[1] == Vector3(1.0f, 0.0f, 0.0f));
	const PackedFloat32Array tangents = out["tangents"];
	REQUIRE(tangents.size() == 12);
	CHECK(tangents[0] == doctest::Approx(0.0f));
	CHECK(tangents[1] == doctest::Approx(1.0f));
	CHECK(tangents[2] == doctest::Approx(0.0f));
	CHECK(tangents[3] == doctest::Approx(-1.0f));
	CHECK_FALSE(out.has("uvs"));
	CHECK_FALSE(out.has("colors"));
}

TEST_CASE("[GardenTextureBaker] build_skinned_parts_v1 passes raw tangents through without normals and rejects short arrays") {
	Dictionary no_normals = one_triangle_part();
	no_normals.erase("normals");
	const Dictionary out = Array(build_one(no_normals)["parts"])[0];
	const PackedFloat32Array tangents = out["tangents"];
	REQUIRE(tangents.size() == 12);
	CHECK(tangents[0] == doctest::Approx(1.0f));
	CHECK(tangents[3] == doctest::Approx(1.0f));

	Dictionary short_uv = one_triangle_part();
	PackedFloat32Array uv;
	uv.push_back(0.0f);
	short_uv["uv0"] = uv;
	CHECK_FALSE(bool(build_one(short_uv)["ok"]));
	CHECK_FALSE(bool(GardenBaker::build_skinned_parts_v1(Dictionary())["ok"]));

	Dictionary bad_index = one_triangle_part();
	PackedInt32Array indices;
	for (int i : { 0, 1, 3 }) {
		indices.push_back(i);
	}
	bad_index["indices"] = indices;
	CHECK_FALSE(bool(build_one(bad_index)["ok"]));

	Dictionary bad_tangents = one_triangle_part();
	PackedFloat32Array four;
	for (float f : { 1.0f, 0.0f, 0.0f, 1.0f }) {
		four.push_back(f);
	}
	bad_tangents["tangents"] = four;
	CHECK_FALSE(bool(build_one(bad_tangents)["ok"]));

	Array parts;
	parts.push_back(Dictionary());
	Dictionary spec;
	spec["parts"] = parts;
	const Dictionary skipped = GardenBaker::build_skinned_parts_v1(spec);
	CHECK(bool(skipped["ok"]));
	CHECK(Dictionary(Array(skipped["parts"])[0]).is_empty());
}

TEST_CASE("[GardenTextureBaker] build_skinned_parts_v1 swaps a -Y NIF tangent into the +X Godot tangent") {
	Dictionary part = one_triangle_part();
	PackedFloat32Array tangents;
	for (int v = 0; v < 3; v++) {
		for (float f : { 0.0f, -1.0f, 0.0f, 1.0f }) {
			tangents.push_back(f);
		}
	}
	part["tangents"] = tangents;
	const Dictionary out = Array(build_one(part)["parts"])[0];
	const PackedFloat32Array got = out["tangents"];
	REQUIRE(got.size() == 12);
	CHECK(got[0] == doctest::Approx(1.0f));
	CHECK(got[1] == doctest::Approx(0.0f));
	CHECK(got[2] == doctest::Approx(0.0f));
	CHECK(got[3] == doctest::Approx(-1.0f));
}

} // namespace TestSkinMesh
