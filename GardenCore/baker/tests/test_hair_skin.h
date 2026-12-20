/**************************************************************************/
/*  test_hair_skin.h                                                      */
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

#include "GardenCore/baker/baker_hair_skin.h"

#include "tests/test_macros.h"

#include <cmath>
#include <cstdint>
#include <limits>

namespace TestHairSkin {

static PackedFloat32Array single_tri_positions() {
	PackedFloat32Array pos;
	pos.push_back(0.0f);
	pos.push_back(0.0f);
	pos.push_back(0.0f);
	pos.push_back(1.0f);
	pos.push_back(0.0f);
	pos.push_back(0.0f);
	pos.push_back(0.0f);
	pos.push_back(1.0f);
	pos.push_back(0.0f);
	return pos;
}

static PackedInt32Array single_tri_indices() {
	PackedInt32Array idx;
	idx.push_back(0);
	idx.push_back(1);
	idx.push_back(2);
	return idx;
}

static void push_vec3(PackedFloat32Array &r_arr, float p_x, float p_y, float p_z) {
	r_arr.push_back(p_x);
	r_arr.push_back(p_y);
	r_arr.push_back(p_z);
}

static void build_grid_mesh(int p_cells, float p_step, PackedFloat32Array &r_pos, PackedInt32Array &r_idx) {
	for (int j = 0; j <= p_cells; j++) {
		for (int i = 0; i <= p_cells; i++) {
			const float x = float(i) * p_step;
			const float z = float(j) * p_step;
			const float y = 0.015f * std::sin(x * 40.0f) * std::cos(z * 40.0f);
			push_vec3(r_pos, x, y, z);
		}
	}
	const int stride = p_cells + 1;
	for (int j = 0; j < p_cells; j++) {
		for (int i = 0; i < p_cells; i++) {
			const int a = j * stride + i;
			r_idx.push_back(a);
			r_idx.push_back(a + 1);
			r_idx.push_back(a + stride + 1);
			r_idx.push_back(a);
			r_idx.push_back(a + stride + 1);
			r_idx.push_back(a + stride);
		}
	}
}

TEST_CASE("[GardenBaker] HairSkin rejects malformed specs and handles empty queries") {
	CHECK_FALSE(bool(GardenBaker::project_hair_skin_v1(Dictionary()).get("ok", false)));

	Dictionary bad_pos;
	bad_pos["positions"] = PackedFloat32Array{ 0.0f, 0.0f };
	bad_pos["indices"] = single_tri_indices();
	bad_pos["queries"] = PackedFloat32Array();
	CHECK_FALSE(bool(GardenBaker::project_hair_skin_v1(bad_pos).get("ok", false)));

	Dictionary bad_idx;
	bad_idx["positions"] = single_tri_positions();
	bad_idx["indices"] = PackedInt32Array{ 0, 1, 9 };
	bad_idx["queries"] = PackedFloat32Array();
	CHECK_FALSE(bool(GardenBaker::project_hair_skin_v1(bad_idx).get("ok", false)));

	Dictionary bad_reach;
	bad_reach["positions"] = single_tri_positions();
	bad_reach["indices"] = single_tri_indices();
	bad_reach["queries"] = PackedFloat32Array();
	bad_reach["reach"] = -0.1;
	CHECK_FALSE(bool(GardenBaker::project_hair_skin_v1(bad_reach).get("ok", false)));

	Dictionary bad_cell;
	bad_cell["positions"] = single_tri_positions();
	bad_cell["indices"] = single_tri_indices();
	bad_cell["queries"] = PackedFloat32Array();
	bad_cell["cell_size"] = 0.0;
	CHECK_FALSE(bool(GardenBaker::project_hair_skin_v1(bad_cell).get("ok", false)));

	Dictionary empty_queries;
	empty_queries["positions"] = single_tri_positions();
	empty_queries["indices"] = single_tri_indices();
	empty_queries["queries"] = PackedFloat32Array();
	empty_queries["reach"] = 0.5;
	const Dictionary ok_empty = GardenBaker::project_hair_skin_v1(empty_queries);
	REQUIRE(bool(ok_empty.get("ok", false)));
	CHECK(int64_t(ok_empty.get("hit_count", -1)) == 0);
	CHECK(PackedInt32Array(ok_empty.get("tri_indices", PackedInt32Array())).is_empty());
}

TEST_CASE("[GardenBaker] HairSkin resolves Voronoi regions, misses, and non-finite queries") {
	PackedFloat32Array queries;
	// 0: interior above (0.25, 0.25, 0) at z=0.1
	push_vec3(queries, 0.25f, 0.25f, 0.1f);
	// 1: vertex A region (-0.1, -0.1, 0)
	push_vec3(queries, -0.1f, -0.1f, 0.0f);
	// 2: edge AB region (0.5, -0.1, 0)
	push_vec3(queries, 0.5f, -0.1f, 0.0f);
	// 3: beyond reach (0.25, 0.25, 0.5)
	push_vec3(queries, 0.25f, 0.25f, 0.5f);
	// 4: non-finite query
	push_vec3(queries, std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);

	Dictionary spec;
	spec["positions"] = single_tri_positions();
	spec["indices"] = single_tri_indices();
	spec["queries"] = queries;
	spec["reach"] = 0.25;
	spec["cell_size"] = 0.1;
	spec["max_threads"] = 1;

	const Dictionary res = GardenBaker::project_hair_skin_v1(spec);
	REQUIRE(bool(res.get("ok", false)));
	CHECK(int64_t(res.get("hit_count", -1)) == 3);

	const PackedInt32Array tris = res.get("tri_indices", PackedInt32Array());
	const PackedFloat32Array nearest = res.get("nearest_positions", PackedFloat32Array());
	const PackedFloat32Array dists = res.get("distances", PackedFloat32Array());
	const PackedFloat32Array bary = res.get("barycentrics", PackedFloat32Array());
	REQUIRE(tris.size() == 5);
	REQUIRE(nearest.size() == 15);
	REQUIRE(dists.size() == 5);
	REQUIRE(bary.size() == 15);

	// 0: interior
	CHECK(tris[0] == 0);
	CHECK(dists[0] == doctest::Approx(0.1f).epsilon(1e-5f));
	CHECK(nearest[0] == doctest::Approx(0.25f).epsilon(1e-5f));
	CHECK(nearest[1] == doctest::Approx(0.25f).epsilon(1e-5f));
	CHECK(nearest[2] == doctest::Approx(0.0f).epsilon(1e-5f));
	CHECK(bary[0] == doctest::Approx(0.5f).epsilon(1e-5f));
	CHECK(bary[1] == doctest::Approx(0.25f).epsilon(1e-5f));
	CHECK(bary[2] == doctest::Approx(0.25f).epsilon(1e-5f));

	// 1: vertex A
	CHECK(tris[1] == 0);
	CHECK(nearest[3] == doctest::Approx(0.0f).epsilon(1e-5f));
	CHECK(nearest[4] == doctest::Approx(0.0f).epsilon(1e-5f));
	CHECK(nearest[5] == doctest::Approx(0.0f).epsilon(1e-5f));
	CHECK(bary[3] == doctest::Approx(1.0f).epsilon(1e-5f));
	CHECK(bary[4] == doctest::Approx(0.0f).epsilon(1e-5f));
	CHECK(bary[5] == doctest::Approx(0.0f).epsilon(1e-5f));

	// 2: edge AB
	CHECK(tris[2] == 0);
	CHECK(dists[2] == doctest::Approx(0.1f).epsilon(1e-5f));
	CHECK(nearest[6] == doctest::Approx(0.5f).epsilon(1e-5f));
	CHECK(nearest[7] == doctest::Approx(0.0f).epsilon(1e-5f));
	CHECK(bary[6] == doctest::Approx(0.5f).epsilon(1e-5f));
	CHECK(bary[7] == doctest::Approx(0.5f).epsilon(1e-5f));
	CHECK(bary[8] == doctest::Approx(0.0f).epsilon(1e-5f));

	// 3 & 4: misses
	CHECK(tris[3] == -1);
	CHECK(dists[3] == doctest::Approx(0.25f).epsilon(1e-5f));
	CHECK(tris[4] == -1);
}

TEST_CASE("[GardenBaker] HairSkin skips degenerate triangles while preserving original indices") {
	PackedFloat32Array pos;
	push_vec3(pos, 0.0f, 0.0f, 0.0f);
	push_vec3(pos, 0.0f, 0.0f, 0.0f);
	push_vec3(pos, 0.0f, 0.0f, 0.0f);
	push_vec3(pos, 0.0f, 0.0f, 0.0f);
	push_vec3(pos, 0.1f, 0.0f, 0.0f);
	push_vec3(pos, 0.0f, 0.0f, 0.1f);

	PackedInt32Array idx;
	idx.push_back(0);
	idx.push_back(1);
	idx.push_back(2);
	idx.push_back(3);
	idx.push_back(4);
	idx.push_back(5);

	PackedFloat32Array queries;
	push_vec3(queries, 0.02f, 0.01f, 0.02f);

	Dictionary spec;
	spec["positions"] = pos;
	spec["indices"] = idx;
	spec["queries"] = queries;
	spec["reach"] = 0.05;

	const Dictionary res = GardenBaker::project_hair_skin_v1(spec);
	REQUIRE(bool(res.get("ok", false)));
	CHECK(int64_t(res.get("hit_count", -1)) == 1);
	const PackedInt32Array tris = res.get("tri_indices", PackedInt32Array());
	REQUIRE(tris.size() == 1);
	CHECK(tris[0] == 1);
}

TEST_CASE("[GardenBaker] HairSkin parallel batch matches serial and reconstructs positions from barycentrics") {
	PackedFloat32Array pos;
	PackedInt32Array idx;
	build_grid_mesh(12, 0.015f, pos, idx);

	PackedFloat32Array queries;
	for (int j = 0; j < 20; j++) {
		for (int i = 0; i < 20; i++) {
			const float x = -0.02f + float(i) * 0.011f;
			const float z = -0.02f + float(j) * 0.011f;
			const float y = ((i + j) % 5 == 0) ? 0.08f : 0.01f;
			push_vec3(queries, x, y, z);
		}
	}

	Dictionary serial_spec;
	serial_spec["positions"] = pos;
	serial_spec["indices"] = idx;
	serial_spec["queries"] = queries;
	serial_spec["reach"] = 0.035;
	serial_spec["cell_size"] = 0.02;
	serial_spec["max_threads"] = 1;

	Dictionary parallel_spec = serial_spec.duplicate();
	parallel_spec["max_threads"] = 4;

	const Dictionary serial = GardenBaker::project_hair_skin_v1(serial_spec);
	const Dictionary parallel = GardenBaker::project_hair_skin_v1(parallel_spec);
	REQUIRE(bool(serial.get("ok", false)));
	REQUIRE(bool(parallel.get("ok", false)));

	const int64_t hit_count = int64_t(serial.get("hit_count", -1));
	CHECK(hit_count > 100);
	CHECK(hit_count < 400);
	CHECK(int64_t(parallel.get("hit_count", -1)) == hit_count);

	const PackedInt32Array s_tri = serial.get("tri_indices", PackedInt32Array());
	const PackedInt32Array p_tri = parallel.get("tri_indices", PackedInt32Array());
	const PackedFloat32Array s_near = serial.get("nearest_positions", PackedFloat32Array());
	const PackedFloat32Array p_near = parallel.get("nearest_positions", PackedFloat32Array());
	const PackedFloat32Array s_dist = serial.get("distances", PackedFloat32Array());
	const PackedFloat32Array p_dist = parallel.get("distances", PackedFloat32Array());
	const PackedFloat32Array s_bary = serial.get("barycentrics", PackedFloat32Array());
	const PackedFloat32Array p_bary = parallel.get("barycentrics", PackedFloat32Array());

	REQUIRE(s_tri.size() == 400);
	REQUIRE(p_tri.size() == 400);
	for (int i = 0; i < 400; i++) {
		CHECK(s_tri[i] == p_tri[i]);
		CHECK(s_dist[i] == p_dist[i]);
		for (int c = 0; c < 3; c++) {
			CHECK(s_near[i * 3 + c] == p_near[i * 3 + c]);
			CHECK(s_bary[i * 3 + c] == p_bary[i * 3 + c]);
		}
		if (s_tri[i] >= 0) {
			const int t = s_tri[i] * 3;
			const int ia = idx[t + 0] * 3;
			const int ib = idx[t + 1] * 3;
			const int ic = idx[t + 2] * 3;
			const float u = s_bary[i * 3 + 0];
			const float v = s_bary[i * 3 + 1];
			const float w = s_bary[i * 3 + 2];
			CHECK((u + v + w) == doctest::Approx(1.0f).epsilon(1e-5f));
			for (int c = 0; c < 3; c++) {
				const float recon = u * pos[ia + c] + v * pos[ib + c] + w * pos[ic + c];
				CHECK(recon == doctest::Approx(s_near[i * 3 + c]).epsilon(1e-5f));
			}
		}
	}

	// Verify spatial-hash query matches exhaustive brute-force (cell_size larger than mesh AABB).
	Dictionary brute_spec = serial_spec.duplicate();
	brute_spec["cell_size"] = 10.0;
	const Dictionary brute = GardenBaker::project_hair_skin_v1(brute_spec);
	REQUIRE(bool(brute.get("ok", false)));
	CHECK(int64_t(brute.get("hit_count", -1)) == hit_count);
	const PackedInt32Array b_tri = brute.get("tri_indices", PackedInt32Array());
	const PackedFloat32Array b_dist = brute.get("distances", PackedFloat32Array());
	REQUIRE(b_tri.size() == 400);
	for (int i = 0; i < 400; i++) {
		CHECK(s_dist[i] == doctest::Approx(b_dist[i]).epsilon(1e-5f));
		if (s_tri[i] != b_tri[i]) {
			// Ties on shared edges/vertices may pick either adjacent triangle at equal distance.
			CHECK(s_tri[i] >= 0);
			CHECK(b_tri[i] >= 0);
		}
	}
}

TEST_CASE("[GardenBaker] HairSkin handles large reach and overflow triangles") {
	PackedFloat32Array pos;
	push_vec3(pos, -5.0f, 0.0f, -5.0f);
	push_vec3(pos, 5.0f, 0.0f, -5.0f);
	push_vec3(pos, 0.0f, 0.0f, 5.0f);
	PackedInt32Array idx = single_tri_indices();

	PackedFloat32Array queries;
	push_vec3(queries, 0.0f, 0.25f, 0.0f);
	push_vec3(queries, 0.0f, 2.0f, 0.0f);

	Dictionary spec;
	spec["positions"] = pos;
	spec["indices"] = idx;
	spec["queries"] = queries;
	spec["reach"] = 1.0;
	spec["cell_size"] = 0.02;

	const Dictionary res = GardenBaker::project_hair_skin_v1(spec);
	REQUIRE(bool(res.get("ok", false)));
	CHECK(int64_t(res.get("hit_count", -1)) == 1);
	const PackedInt32Array tris = res.get("tri_indices", PackedInt32Array());
	const PackedFloat32Array dists = res.get("distances", PackedFloat32Array());
	REQUIRE(tris.size() == 2);
	CHECK(tris[0] == 0);
	CHECK(dists[0] == doctest::Approx(0.25f).epsilon(1e-5f));
	CHECK(tris[1] == -1);
}

} // namespace TestHairSkin
