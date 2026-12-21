/**************************************************************************/
/*  test_garden_exterior_occluder.h                                       */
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

#pragma once

#include "GardenCore/baker/baker_exterior_occluder.h"

#include "tests/test_macros.h"

#include <string>
#include <vector>

namespace TestGardenExteriorOccluder {

using GardenBaker::ExteriorOccluderMesh;
using GardenBaker::OccluderVec3;

inline void add_tri(std::vector<OccluderVec3> &r_corners, const OccluderVec3 &p_a, const OccluderVec3 &p_b, const OccluderVec3 &p_c) {
	r_corners.push_back(p_a);
	r_corners.push_back(p_b);
	r_corners.push_back(p_c);
}

// Mirrors AddQuad in tests/Visibility.Tests/ExteriorOccluderBakerTests.cs: triangles a,b,c and a,c,d.
inline void add_quad(std::vector<OccluderVec3> &r_corners, float p_x0, float p_y0, float p_size) {
	const OccluderVec3 a{ p_x0, p_y0, 0.0f };
	const OccluderVec3 b{ p_x0 + p_size, p_y0, 0.0f };
	const OccluderVec3 c{ p_x0 + p_size, p_y0 + p_size, 0.0f };
	const OccluderVec3 d{ p_x0, p_y0 + p_size, 0.0f };
	add_tri(r_corners, a, b, c);
	add_tri(r_corners, a, c, d);
}

TEST_CASE("[GardenTextureBaker] Exterior occluder float text matches C# ToString(\"0.###\")") {
	CHECK(GardenBaker::occluder_format_float(0.0f) == "0");
	CHECK(GardenBaker::occluder_format_float(-0.0f) == "-0");
	CHECK(GardenBaker::occluder_format_float(1.5f) == "1.5");
	CHECK(GardenBaker::occluder_format_float(-1.5f) == "-1.5");
	CHECK(GardenBaker::occluder_format_float(100.0f) == "100");
	CHECK(GardenBaker::occluder_format_float(0.1f) == "0.1");
	CHECK(GardenBaker::occluder_format_float(0.001f) == "0.001");
	CHECK(GardenBaker::occluder_format_float(0.0004f) == "0");
	CHECK(GardenBaker::occluder_format_float(-0.0004f) == "-0");
	CHECK(GardenBaker::occluder_format_float(0.0006f) == "0.001");
	CHECK(GardenBaker::occluder_format_float(-0.0006f) == "-0.001");
	CHECK(GardenBaker::occluder_format_float(0.9996f) == "1");
	CHECK(GardenBaker::occluder_format_float(12.3456f) == "12.346");
	CHECK(GardenBaker::occluder_format_float(123456.7f) == "123456.7");
	CHECK(GardenBaker::occluder_format_float(5.85f) == "5.85");
}

TEST_CASE("[GardenTextureBaker] Exterior occluder build welds, drops slivers and keeps the largest triangles") {
	std::vector<OccluderVec3> corners;
	add_quad(corners, 0.0f, 0.0f, 0.1f);
	add_quad(corners, 10.0f, 0.0f, 1.0f);
	add_quad(corners, 20.0f, 0.0f, 1.0f);
	add_quad(corners, 30.0f, 0.0f, 4.0f);
	add_quad(corners, 40.0f, 0.0f, 4.0f);

	const ExteriorOccluderMesh mesh = GardenBaker::occluder_build(corners, 4, 100);
	REQUIRE(mesh.triangle_count() == 4);
	REQUIRE(mesh.vertices.size() == 8);
	const int32_t expected[12] = { 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 };
	for (int i = 0; i < 12; i++) {
		CHECK(mesh.indices[size_t(i)] == expected[i]);
	}
	CHECK(mesh.vertices[0].x == 30.0f);
	CHECK(mesh.vertices[2].y == 4.0f);
	CHECK(mesh.vertices[4].x == 40.0f);

	CHECK(GardenBaker::occluder_format_sub_resource(mesh, "ExteriorOccluder_0") ==
			"[sub_resource type=\"ArrayOccluder3D\" id=\"ExteriorOccluder_0\"]\n"
			"vertices = PackedVector3Array(30, 0, 0, 34, 0, 0, 34, 4, 0, 30, 4, 0, 40, 0, 0, 44, 0, 0, 44, 4, 0, 40, 4, 0)\n"
			"indices = PackedInt32Array(0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7)\n\n");

	CHECK(GardenBaker::occluder_build(corners, 4, 4).triangle_count() == 0);
}

TEST_CASE("[GardenTextureBaker] Exterior occluder build skips a candidate whose corners weld together") {
	std::vector<OccluderVec3> corners;
	add_tri(corners, { 0.0f, 0.0f, 0.0f }, { 0.001f, 0.0f, 0.0f }, { 0.0f, 100.0f, 0.0f });
	add_quad(corners, 30.0f, 0.0f, 4.0f);
	add_quad(corners, 40.0f, 0.0f, 4.0f);

	const ExteriorOccluderMesh mesh = GardenBaker::occluder_build(corners);
	CHECK(mesh.triangle_count() == 4);
	CHECK(mesh.vertices.size() == 8);
}

TEST_CASE("[GardenTextureBaker] Exterior occluder cap keeps the C# List.Sort order for equal areas") {
	// 17 equal-area triangles: .NET introsort partitions once and leaves the order 0,14,13,12,11,10,9,15,8,...
	std::vector<OccluderVec3> corners;
	for (int i = 0; i < 17; i++) {
		const float x = float(i) * 10.0f;
		add_tri(corners, { x, 0.0f, 0.0f }, { x + 2.0f, 0.0f, 0.0f }, { x, 2.0f, 0.0f });
	}
	const ExteriorOccluderMesh mesh = GardenBaker::occluder_build(corners, 4, 100);
	REQUIRE(mesh.triangle_count() == 4);
	CHECK(mesh.vertices[0].x == 0.0f);
	CHECK(mesh.vertices[3].x == 140.0f);
	CHECK(mesh.vertices[6].x == 130.0f);
	CHECK(mesh.vertices[9].x == 120.0f);
}

TEST_CASE("[GardenTextureBaker] Exterior occluder cap orders distinct areas largest first") {
	std::vector<OccluderVec3> corners;
	for (int i = 0; i < 40; i++) {
		const float x = float(i) * 10.0f;
		const float s = 1.0f + float(i) * 0.1f;
		add_tri(corners, { x, 0.0f, 0.0f }, { x + s, 0.0f, 0.0f }, { x, s, 0.0f });
	}
	const ExteriorOccluderMesh mesh = GardenBaker::occluder_build(corners, 5, 100);
	REQUIRE(mesh.triangle_count() == 5);
	for (int k = 0; k < 5; k++) {
		CHECK(mesh.vertices[size_t(k) * 3].x == float(39 - k) * 10.0f);
	}
}

TEST_CASE("[GardenTextureBaker] Exterior occluder terrain shell is skipped for flat cells and biased for hilly ones") {
	std::vector<float> flat(25, 0.0f);
	std::vector<OccluderVec3> flat_corners;
	GardenBaker::occluder_add_terrain_shell(flat.data(), 5, 5, 58.5f, 2, flat_corners);
	CHECK(flat_corners.empty());

	std::vector<float> hilly(25, 0.0f);
	hilly[2 * 5 + 2] = 6.0f;
	std::vector<OccluderVec3> corners;
	GardenBaker::occluder_add_terrain_shell(hilly.data(), 5, 5, 58.5f, 2, corners);
	REQUIRE(corners.size() == 24);
	const float bias = GardenBaker::OCCLUDER_TERRAIN_VERTICAL_BIAS;
	CHECK(corners[0].x == 0.0f);
	CHECK(corners[0].y == 0.0f + bias);
	CHECK(corners[0].z == 0.0f);
	CHECK(corners[1].x == 29.25f);
	CHECK(corners[1].z == 0.0f);
	CHECK(corners[2].x == 29.25f);
	CHECK(corners[2].y == 6.0f + bias);
	CHECK(corners[2].z == -29.25f);
	CHECK(corners[3].x == 0.0f);
	CHECK(corners[4].y == 6.0f + bias);
	CHECK(corners[5].x == 0.0f);
	CHECK(corners[5].z == -29.25f);
}

TEST_CASE("[GardenTextureBaker] Exterior occluder spec entry point returns the sub-resource text") {
	PackedFloat32Array flat_corners;
	std::vector<OccluderVec3> corners;
	add_quad(corners, 30.0f, 0.0f, 4.0f);
	add_quad(corners, 40.0f, 0.0f, 4.0f);
	for (const OccluderVec3 &c : corners) {
		flat_corners.push_back(c.x);
		flat_corners.push_back(c.y);
		flat_corners.push_back(c.z);
	}
	Dictionary spec;
	spec["corners"] = flat_corners;
	spec["sub_resource_id"] = "ExteriorOccluder_0";
	const Dictionary result = GardenBaker::build_exterior_occluder_v1(spec);
	CHECK(bool(result["ok"]));
	CHECK(int(result["triangles"]) == 4);
	CHECK(String(result["text"]).begins_with("[sub_resource type=\"ArrayOccluder3D\" id=\"ExteriorOccluder_0\"]\nvertices = PackedVector3Array(30, 0, 0, 34, 0, 0,"));

	Dictionary bad;
	bad["corners"] = PackedFloat32Array();
	CHECK(bool(GardenBaker::build_exterior_occluder_v1(bad)["ok"]));
	CHECK(int(GardenBaker::build_exterior_occluder_v1(bad)["triangles"]) == 0);
	CHECK_FALSE(bool(GardenBaker::build_exterior_occluder_v1(Dictionary())["ok"]));
}

} // namespace TestGardenExteriorOccluder
