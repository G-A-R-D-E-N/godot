/**************************************************************************/
/*  test_garden_terrain_cell.h                                            */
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

#include "GardenCore/baker/baker_terrain_cell.h"

#include "core/variant/array.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace TestGardenTerrainCell {

constexpr float k_scale = 0.5f;

inline bool near_v(const Vector3 &p_v, float p_x, float p_y, float p_z, float p_eps = 1e-5f) {
	return std::fabs(p_v.x - p_x) <= p_eps && std::fabs(p_v.y - p_y) <= p_eps && std::fabs(p_v.z - p_z) <= p_eps;
}

// h(x, y) = 64 x + 32 y, stored row y then column x.
inline std::vector<float> slope_elevation() {
	std::vector<float> h(33 * 33);
	for (int y = 0; y < 33; y++) {
		for (int x = 0; x < 33; x++) {
			h[y * 33 + x] = 64.0f * x + 32.0f * y;
		}
	}
	return h;
}

TEST_CASE("[GardenTextureBaker] Terrain cell vertices, uvs, indices and faces on a sloped grid") {
	const std::vector<float> h = slope_elevation();
	GardenBaker::TerrainCellMesh mesh;
	GardenBaker::build_terrain_cell_mesh(h.data(), nullptr, nullptr, k_scale, mesh);

	// BuildCell: Vector3(x * 128, h, -(y * 128)) * scale
	CHECK(near_v(mesh.vertices[0][0], 0.0f, 0.0f, 0.0f));
	// quadrant 3 starts at vertex x = 16, y = 16; local (2, 3) is vertex x = 18, y = 19: h = 64 * 18 + 32 * 19 = 1760
	CHECK(near_v(mesh.vertices[3][2 * 17 + 3], 1152.0f, 880.0f, -1216.0f));
	// quadrant 1 adds 16 to x only: local (5, 7) is vertex x = 21, y = 7: h = 64 * 21 + 32 * 7 = 1568
	CHECK(near_v(mesh.vertices[1][5 * 17 + 7], 1344.0f, 784.0f, -448.0f));
	// heights are h * scale, indexed x * 33 + y: (x = 2, y = 1) -> (128 + 32) * 0.5
	CHECK(mesh.heights[2 * 33 + 1] == 80.0f);

	// interior dh/dx = 128 * 0.5 / 128 = 0.5 and the edge ratio (64 * 0.5 / 64) is the same; dh/dy = 0.25.
	const float inv = 1.0f / std::sqrt(0.25f + 1.0f + 0.0625f);
	CHECK(near_v(mesh.normals[1][5 * 17 + 7], -0.5f * inv, inv, 0.25f * inv, 1e-6f));
	CHECK(near_v(mesh.normals[0][0], -0.5f * inv, inv, 0.25f * inv, 1e-6f));
	CHECK(near_v(mesh.normals[3][16 * 17 + 16], -0.5f * inv, inv, 0.25f * inv, 1e-6f));

	CHECK(mesh.uvs[2][4 * 17 + 8].x == 0.25f);
	CHECK(mesh.uvs[2][4 * 17 + 8].y == 0.5f);
	CHECK(mesh.colors[0].empty());

	REQUIRE(mesh.indices.size() == 1536);
	const int32_t first[6] = { 0, 1, 17, 17, 1, 18 };
	const int32_t last[6] = { 270, 271, 287, 287, 271, 288 };
	for (int i = 0; i < 6; i++) {
		CHECK(mesh.indices[i] == first[i]);
		CHECK(mesh.indices[1530 + i] == last[i]);
	}

	REQUIRE(mesh.faces.size() == 6144);
	// first quad: vertices (0,0) (0,1) (1,0) (1,0) (0,1) (1,1)
	CHECK(near_v(mesh.faces[0], 0.0f, 0.0f, 0.0f));
	CHECK(near_v(mesh.faces[1], 0.0f, 16.0f, -64.0f));
	CHECK(near_v(mesh.faces[2], 64.0f, 32.0f, 0.0f));
	CHECK(near_v(mesh.faces[3], 64.0f, 32.0f, 0.0f));
	CHECK(near_v(mesh.faces[4], 0.0f, 16.0f, -64.0f));
	CHECK(near_v(mesh.faces[5], 64.0f, 48.0f, -64.0f));
	// last face corner is vertex (32, 32): h = 64 * 32 + 32 * 32 = 3072
	CHECK(near_v(mesh.faces[6143], 2048.0f, 1536.0f, -2048.0f));
}

TEST_CASE("[GardenTextureBaker] Terrain cell canonical border drives the normals and the centre drives the heights") {
	std::vector<float> ring(35 * 35, 0.0f);
	for (int y = 0; y < 35; y++) {
		ring[y * 35 + 0] = 128.0f;
	}
	ring[2 * 35 + 2] = 40.0f;
	GardenBaker::TerrainCellMesh mesh;
	GardenBaker::build_terrain_cell_mesh(nullptr, ring.data(), nullptr, k_scale, mesh);

	// vertex (x = 1, y = 1) reads ring (x + 1, y + 1)
	CHECK(mesh.heights[1 * 33 + 1] == 20.0f);
	// vertex (0, 5): hx0 = 128 (border), hx1 = 0, dx = 2 * 64 -> dh/dx = -128 * 0.5 / 128 = -0.5
	const float inv = 1.0f / std::sqrt(1.25f);
	CHECK(near_v(mesh.normals[0][0 * 17 + 5], 0.5f * inv, inv, 0.0f, 1e-6f));
	// vertex (3, 5) sees no border
	CHECK(near_v(mesh.normals[0][3 * 17 + 5], 0.0f, 1.0f, 0.0f, 1e-6f));
}

TEST_CASE("[GardenTextureBaker] Terrain cell vertex colours are bytes over 255 in quadrant order") {
	const std::vector<float> h = slope_elevation();
	std::vector<uint8_t> rgb(33 * 33 * 3, 0);
	// (x = 2, y = 1) lives at (y * 33 + x) * 3
	const int at = (1 * 33 + 2) * 3;
	rgb[at] = 255;
	rgb[at + 1] = 51;
	GardenBaker::TerrainCellMesh mesh;
	GardenBaker::build_terrain_cell_mesh(h.data(), nullptr, rgb.data(), k_scale, mesh);
	REQUIRE(mesh.colors[0].size() == 289);
	const Color c = mesh.colors[0][2 * 17 + 1];
	CHECK(c.r == 1.0f);
	CHECK(c.g == 51.0f / 255.0f);
	CHECK(c.b == 0.0f);
	CHECK(c.a == 1.0f);
}

TEST_CASE("[GardenTextureBaker] Terrain cell splat bytes follow the bilinear 17x17 to 64x64 resample") {
	constexpr int grid = 17 * 17;
	std::vector<float> w(2 * grid);
	for (int y = 0; y < 17; y++) {
		for (int x = 0; x < 17; x++) {
			w[y * 17 + x] = 0.5f;
			w[grid + y * 17 + x] = static_cast<float>(x) / 16.0f;
		}
	}
	std::vector<uint8_t> a(64 * 64 * 4, 0), b(64 * 64 * 4, 0);
	GardenBaker::build_terrain_cell_splat(w.data(), 2, a.data(), b.data());
	// 0.5 * 255 = 127.5 truncates to 127
	CHECK(a[0] == 127);
	CHECK(a[1] == 0);
	// px = 63 maps to the last grid column: weight 1
	CHECK(a[(0 * 64 + 63) * 4 + 1] == 255);
	// px = 32: fx = 32 / 63 * 16, weight fx / 16 = 0.50794, * 255 = 129.52
	CHECK(a[(5 * 64 + 32) * 4 + 1] == 129);
	CHECK(a[2] == 0);
	CHECK(a[3] == 0);
	CHECK(b[0] == 0);

	std::vector<float> rows(grid);
	for (int y = 0; y < 17; y++) {
		for (int x = 0; x < 17; x++) {
			rows[y * 17 + x] = static_cast<float>(y) / 16.0f;
		}
	}
	std::fill(a.begin(), a.end(), 0);
	GardenBaker::build_terrain_cell_splat(rows.data(), 1, a.data(), b.data());
	CHECK(a[(32 * 64 + 7) * 4] == 129);
	CHECK(a[(63 * 64 + 7) * 4] == 255);
	CHECK(a[(0 * 64 + 7) * 4] == 0);
}

TEST_CASE("[GardenTextureBaker] Terrain cell splat fifth slot goes to the second map and out of range weights clamp") {
	constexpr int grid = 17 * 17;
	std::vector<float> w(5 * grid, 1.0f);
	w[4 * grid] = 2.0f;
	w[3 * grid] = -1.0f;
	std::vector<uint8_t> a(64 * 64 * 4, 0), b(64 * 64 * 4, 0);
	GardenBaker::build_terrain_cell_splat(w.data(), 5, a.data(), b.data());
	CHECK(a[0] == 255);
	CHECK(a[1] == 255);
	CHECK(a[2] == 255);
	CHECK(a[3] == 0);
	CHECK(b[0] == 255);
	CHECK(b[1] == 0);
	CHECK(b[3] == 0);
}

inline Dictionary make_spec(const std::vector<float> &p_elevation, int p_slots) {
	PackedFloat32Array elevation;
	elevation.resize(static_cast<int64_t>(p_elevation.size()));
	for (size_t i = 0; i < p_elevation.size(); i++) {
		elevation.write[i] = p_elevation[i];
	}
	Array splat;
	for (int q = 0; q < 4; q++) {
		PackedFloat32Array weights;
		weights.resize(static_cast<int64_t>(q == 0 ? p_slots : 0) * 17 * 17);
		weights.fill(1.0f);
		splat.push_back(weights);
	}
	Dictionary spec;
	spec["scale"] = k_scale;
	spec["elevation"] = elevation;
	spec["splat_weights"] = splat;
	return spec;
}

TEST_CASE("[GardenTextureBaker] Terrain cell dictionary result carries one entry per quadrant") {
	Dictionary out = GardenBaker::bake_terrain_cell_v1(make_spec(slope_elevation(), 2));
	REQUIRE(bool(out["ok"]));
	Array verts = out["vertices"];
	REQUIRE(verts.size() == 4);
	PackedVector3Array v3 = verts[3];
	CHECK(v3.size() == 289);
	CHECK(near_v(v3[2 * 17 + 3], 1152.0f, 880.0f, -1216.0f));
	PackedInt32Array indices = out["indices"];
	CHECK(indices.size() == 1536);
	PackedVector3Array faces = out["faces"];
	CHECK(faces.size() == 6144);
	PackedFloat32Array heights = out["heights"];
	CHECK(heights.size() == 33 * 33);
	CHECK(!out.has("colors"));
	Array splat_a = out["splat_a"];
	PackedByteArray q0 = splat_a[0];
	REQUIRE(q0.size() == 64 * 64 * 4);
	CHECK(q0[0] == 255);
	CHECK(q0[1] == 255);
	CHECK(q0[2] == 0);
	PackedByteArray q1 = splat_a[1];
	CHECK(q1[0] == 0);
}

TEST_CASE("[GardenTextureBaker] Terrain cell rejects malformed specs") {
	Dictionary spec = make_spec(slope_elevation(), 1);
	spec.erase("scale");
	CHECK(!bool(GardenBaker::bake_terrain_cell_v1(spec)["ok"]));

	Dictionary short_heights = make_spec(std::vector<float>(100, 0.0f), 1);
	CHECK(!bool(GardenBaker::bake_terrain_cell_v1(short_heights)["ok"]));

	Dictionary too_many = make_spec(slope_elevation(), 9);
	CHECK(!bool(GardenBaker::bake_terrain_cell_v1(too_many)["ok"]));
}

} // namespace TestGardenTerrainCell
