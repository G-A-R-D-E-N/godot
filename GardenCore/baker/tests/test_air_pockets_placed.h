/**************************************************************************/
/*  test_air_pockets_placed.h                                             */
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

#include "GardenCore/baker/baker_air_pockets.h"
#include "GardenCore/baker/baker_air_pockets_placed.h"
#include "GardenCore/baker/tests/test_air_pockets.h"

#include <cmath>
#include <initializer_list>

namespace TestGardenAirPocketsPlaced {

using TestGardenAirPockets::Scene;

struct MeshBatch {
	PackedInt32Array ids;
	PackedInt32Array tris;
	PackedFloat32Array corners;
	PackedByteArray flags;
	PackedByteArray opacity;
};

static void add_mesh(MeshBatch &r_batch, int p_id, const Scene &p_mesh) {
	r_batch.ids.push_back(p_id);
	r_batch.tris.push_back(int(p_mesh.flags.size()));
	for (const GardenBaker::gocc_detail::Vec3f &c : p_mesh.corners) {
		r_batch.corners.push_back(c.x);
		r_batch.corners.push_back(c.y);
		r_batch.corners.push_back(c.z);
	}
	for (size_t i = 0; i < p_mesh.flags.size(); i++) {
		r_batch.flags.push_back(p_mesh.flags[i]);
		r_batch.opacity.push_back(p_mesh.opacity[i]);
	}
}

static void add_matrix(PackedFloat64Array &r_matrices, std::initializer_list<double> p_values) {
	REQUIRE(p_values.size() == 12);
	for (const double v : p_values) {
		r_matrices.push_back(v);
	}
}

static Dictionary spec_for(const MeshBatch &p_batch, const PackedInt32Array &p_placed, const PackedFloat64Array &p_matrices) {
	Dictionary spec;
	spec["new_mesh_ids"] = p_batch.ids;
	spec["new_mesh_tris"] = p_batch.tris;
	spec["new_corners"] = p_batch.corners;
	spec["new_flags"] = p_batch.flags;
	spec["new_opacity"] = p_batch.opacity;
	spec["placement_meshes"] = p_placed;
	spec["placement_matrices"] = p_matrices;
	spec["region_size"] = 10.0;
	spec["margin"] = 1.0;
	spec["floor"] = 0.5;
	spec["headroom"] = 4.0;
	spec["max_threads"] = 1;
	spec["return_scene"] = true;
	return spec;
}

static Scene triangle_mesh() {
	Scene mesh;
	mesh.corners = { { 1, 2, 3 }, { 0, 0, 0 }, { 1, 0, 0 } };
	mesh.flags = { 2 };
	mesh.opacity = { 255 };
	return mesh;
}

static void check_corner(const PackedFloat32Array &p_corners, int p_index, float p_x, float p_y, float p_z) {
	CHECK(p_corners[p_index * 3] == p_x);
	CHECK(p_corners[p_index * 3 + 1] == p_y);
	CHECK(p_corners[p_index * 3 + 2] == p_z);
}

TEST_CASE("[GardenTextureBaker] Placed air pockets transform corners like Transform3D and derive the search box") {
	GardenBaker::clear_pocket_mesh_registry();
	MeshBatch batch;
	add_mesh(batch, 7001, triangle_mesh());
	PackedInt32Array placed;
	placed.push_back(7001);
	placed.push_back(7001);
	PackedFloat64Array matrices;
	// Rows (0,0,1) (0,1,0) (-1,0,0), origin (10,2,-3): a quarter turn about Y.
	add_matrix(matrices, { 0, 0, 1, 0, 1, 0, -1, 0, 0, 10, 2, -3 });
	add_matrix(matrices, { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 10, 0 });
	Dictionary spec = spec_for(batch, placed, matrices);
	Dictionary out = GardenBaker::find_air_pockets_placed_v1(spec);
	REQUIRE(bool(out["ok"]));
	CHECK(int(out["tri_count"]) == 2);
	const PackedFloat32Array corners = out["scene_corners"];
	REQUIRE(corners.size() == 18);
	check_corner(corners, 0, 13, 4, -4);
	check_corner(corners, 1, 10, 2, -3);
	check_corner(corners, 2, 10, 2, -4);
	check_corner(corners, 3, 1, 12, 3);
	check_corner(corners, 4, 0, 10, 0);
	check_corner(corners, 5, 1, 10, 0);
	const PackedByteArray flags = out["scene_flags"];
	const PackedByteArray opacity = out["scene_opacity"];
	REQUIRE(flags.size() == 2);
	CHECK(flags[0] == 2);
	CHECK(opacity[1] == 255);
	const PackedFloat32Array bounds = out["scene_bounds"];
	const float flat[6] = { -1, 1.5f, -11, 11, 12.5f, 1 };
	for (int i = 0; i < 6; i++) {
		CHECK(bounds[i] == flat[i]);
	}

	PackedFloat32Array heights;
	heights.push_back(0);
	heights.push_back(1);
	heights.push_back(2);
	heights.push_back(3);
	spec["ground_heights"] = heights;
	spec["ground_quads"] = 1;
	spec["ground_step"] = 10.0;
	out = GardenBaker::find_air_pockets_placed_v1(spec);
	REQUIRE(bool(out["ok"]));
	const PackedFloat32Array clamped = out["scene_bounds"];
	const float clamped_flat[6] = { -1, 1.0f, -11, 11, 7.5f, 1 };
	for (int i = 0; i < 6; i++) {
		CHECK(clamped[i] == clamped_flat[i]);
	}
	GardenBaker::clear_pocket_mesh_registry();
}

TEST_CASE("[GardenTextureBaker] Placed air pockets equal the plain search on the gathered triangles") {
	GardenBaker::clear_pocket_mesh_registry();
	Scene room_a, room_b;
	TestGardenAirPockets::add_room(room_a, { 0, 0, 0 }, 5, 3.5f, 5, 5);
	TestGardenAirPockets::add_room(room_b, { 0, 0, 0 }, 7, 4.5f, 6, 5);
	MeshBatch batch;
	add_mesh(batch, 7101, room_a);
	add_mesh(batch, 7102, room_b);
	PackedInt32Array placed;
	placed.push_back(7101);
	placed.push_back(7102);
	PackedFloat64Array matrices;
	add_matrix(matrices, { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 });
	add_matrix(matrices, { 1, 0, 0, 0, 1, 0, 0, 0, 1, 12, 0, 0 });
	Dictionary spec = spec_for(batch, placed, matrices);
	spec["region_size"] = 20.0;
	spec["margin"] = 8.0;
	spec["floor"] = 1.0;
	spec["keep_cells"] = true;
	Dictionary placed_out = GardenBaker::find_air_pockets_placed_v1(spec);
	REQUIRE(bool(placed_out["ok"]));
	CHECK(int(placed_out["tri_count"]) == int(room_a.flags.size() + room_b.flags.size()));

	const PackedFloat32Array flat = placed_out["scene_corners"];
	PackedVector3Array corners;
	for (int64_t i = 0; i + 2 < flat.size(); i += 3) {
		corners.push_back(Vector3(flat[i], flat[i + 1], flat[i + 2]));
	}
	const PackedFloat32Array bounds = placed_out["scene_bounds"];
	Dictionary direct_spec;
	direct_spec["corners"] = corners;
	direct_spec["flags"] = placed_out["scene_flags"];
	direct_spec["opacity"] = placed_out["scene_opacity"];
	direct_spec["min"] = Vector3(bounds[0], bounds[1], bounds[2]);
	direct_spec["max"] = Vector3(bounds[3], bounds[4], bounds[5]);
	direct_spec["keep_cells"] = true;
	direct_spec["max_threads"] = 1;
	Dictionary direct = GardenBaker::find_air_pockets_v1(direct_spec);
	REQUIRE(bool(direct["ok"]));
	CHECK(int(placed_out["pocket_count"]) >= 1);
	CHECK(int(placed_out["pocket_count"]) == int(direct["pocket_count"]));
	CHECK(int(placed_out["nx"]) == int(direct["nx"]));
	CHECK(int(placed_out["ny"]) == int(direct["ny"]));
	CHECK(int(placed_out["nz"]) == int(direct["nz"]));
	CHECK(TestGardenAirPockets::cells_hash(placed_out["cells"]) == TestGardenAirPockets::cells_hash(direct["cells"]));
	const PackedFloat64Array a = placed_out["pockets"];
	const PackedFloat64Array b = direct["pockets"];
	REQUIRE(a.size() == b.size());
	for (int64_t i = 0; i < a.size(); i++) {
		CHECK(a[i] == b[i]);
	}
	GardenBaker::clear_pocket_mesh_registry();
}

TEST_CASE("[GardenTextureBaker] Placed air pockets report unregistered and evicted meshes") {
	GardenBaker::clear_pocket_mesh_registry();
	PackedInt32Array placed;
	placed.push_back(9001);
	PackedFloat64Array matrices;
	add_matrix(matrices, { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 });
	MeshBatch none;
	Dictionary out = GardenBaker::find_air_pockets_placed_v1(spec_for(none, placed, matrices));
	CHECK_FALSE(bool(out["ok"]));
	const PackedInt32Array missing = out["missing"];
	REQUIRE(missing.size() == 1);
	CHECK(missing[0] == 9001);

	MeshBatch first;
	add_mesh(first, 9001, triangle_mesh());
	CHECK(bool(GardenBaker::find_air_pockets_placed_v1(spec_for(first, placed, matrices))["ok"]));
	CHECK(GardenBaker::pocket_mesh_registry_count() == 1);
	CHECK(bool(GardenBaker::find_air_pockets_placed_v1(spec_for(none, placed, matrices))["ok"]));

	GardenBaker::set_pocket_mesh_registry_cap(0);
	MeshBatch second;
	add_mesh(second, 9002, triangle_mesh());
	PackedInt32Array other;
	other.push_back(9002);
	CHECK(bool(GardenBaker::find_air_pockets_placed_v1(spec_for(second, other, matrices))["ok"]));
	CHECK(GardenBaker::pocket_mesh_registry_count() == 1);
	out = GardenBaker::find_air_pockets_placed_v1(spec_for(none, placed, matrices));
	CHECK_FALSE(bool(out["ok"]));
	GardenBaker::clear_pocket_mesh_registry();
}

TEST_CASE("[GardenTextureBaker] Placed air pockets accept an empty gather and reject malformed input") {
	GardenBaker::clear_pocket_mesh_registry();
	MeshBatch none;
	PackedInt32Array no_placements;
	PackedFloat64Array no_matrices;
	Dictionary out = GardenBaker::find_air_pockets_placed_v1(spec_for(none, no_placements, no_matrices));
	REQUIRE(bool(out["ok"]));
	CHECK(int(out["tri_count"]) == 0);

	MeshBatch batch;
	add_mesh(batch, 9101, triangle_mesh());
	PackedInt32Array placed;
	placed.push_back(9101);
	PackedFloat64Array short_matrices;
	short_matrices.push_back(1.0);
	CHECK_FALSE(bool(GardenBaker::find_air_pockets_placed_v1(spec_for(batch, placed, short_matrices))["ok"]));

	PackedFloat64Array bad;
	add_matrix(bad, { 1, 0, 0, 0, 1, 0, 0, 0, 1, NAN, 0, 0 });
	CHECK_FALSE(bool(GardenBaker::find_air_pockets_placed_v1(spec_for(batch, placed, bad))["ok"]));

	MeshBatch skewed;
	add_mesh(skewed, 9102, triangle_mesh());
	skewed.opacity.clear();
	PackedFloat64Array good;
	add_matrix(good, { 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 });
	CHECK_FALSE(bool(GardenBaker::find_air_pockets_placed_v1(spec_for(skewed, placed, good))["ok"]));
	GardenBaker::clear_pocket_mesh_registry();
}

} // namespace TestGardenAirPocketsPlaced
