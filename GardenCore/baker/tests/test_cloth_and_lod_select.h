/**************************************************************************/
/*  test_cloth_and_lod_select.h                                           */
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

#include "GardenCore/baker/baker_cloth_batch.h"
#include "GardenCore/baker/baker_lod_select.h"

#include "tests/test_macros.h"

#include <limits>

namespace TestClothAndLodSelect {

TEST_CASE("[GardenBaker] Cloth chain batch pins root, integrates gravity, and preserves rest length") {
	PackedVector3Array pos;
	pos.push_back(Vector3(0, 2, 0));
	pos.push_back(Vector3(0.5f, 2, 0));
	PackedVector3Array vel;
	vel.push_back(Vector3());
	vel.push_back(Vector3());
	PackedFloat32Array rest;
	rest.push_back(0.5f);
	PackedFloat32Array swing;
	swing.push_back(3.15f);
	PackedFloat32Array blend;
	blend.push_back(1.0f);

	Dictionary chain;
	chain["positions"] = pos;
	chain["velocities"] = vel;
	chain["animated_positions"] = pos;
	chain["rest_lengths"] = rest;
	chain["max_swings"] = swing;
	chain["blend_weights"] = blend;
	chain["gravity"] = Vector3(0, -9.81f, 0);
	chain["dt"] = 0.016f;
	chain["damping"] = 1.0f;

	Array chains;
	chains.push_back(chain);
	const Array res = GardenBaker::step_cloth_chains_batch(chains, 999);
	REQUIRE(res.size() == 1);
	const PackedVector3Array out_pos = Dictionary(res[0]).get("positions", PackedVector3Array());
	REQUIRE(out_pos.size() == 2);
	CHECK(out_pos[0].is_equal_approx(Vector3(0, 2, 0)));
	CHECK(out_pos[1].y < 2.0f);
	CHECK((out_pos[1] - out_pos[0]).length() == doctest::Approx(0.5f).epsilon(1e-3f));
}

TEST_CASE("[GardenBaker] Cloth batch handles non-finite blend and wind settings") {
	Dictionary chain;
	chain["positions"] = PackedVector3Array{ Vector3(), Vector3(2, 0, 0) };
	chain["velocities"] = PackedVector3Array{ Vector3(), Vector3() };
	chain["animated_positions"] = PackedVector3Array{ Vector3(), Vector3(1, 0, 0) };
	chain["rest_lengths"] = PackedFloat32Array{ 1.0f };
	chain["max_swings"] = PackedFloat32Array{ 3.15f };
	chain["capsules_a"] = PackedVector3Array{ Vector3(1, 0, 0) };
	chain["capsules_b"] = PackedVector3Array{ Vector3(1, 1, 0) };
	chain["capsules_radius"] = PackedFloat32Array{ 0.3f };
	chain["gravity"] = Vector3();
	chain["wind_velocity"] = Vector3(2, 0, 0);
	chain["wind_time"] = 0.0f;
	chain["dt"] = 0.016f;
	auto step = [](const Dictionary &p_chain) {
		Array chains;
		chains.push_back(p_chain);
		return Dictionary(GardenBaker::step_cloth_chains_batch(chains, 1)[0]);
	};
	chain["blend_weights"] = PackedFloat32Array{ 0.0f };
	const PackedVector3Array expected = step(chain)["positions"];
	for (float invalid : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
		chain["blend_weights"] = PackedFloat32Array{ invalid };
		const PackedVector3Array actual = step(chain)["positions"];
		REQUIRE(actual.size() == expected.size());
		CHECK(actual[1] == expected[1]);
	}
	chain["blend_weights"] = PackedFloat32Array{ 1.0f };
	chain["wind_gust"] = 0.0f;
	chain["wind_frequency"] = 0.8f;
	for (float invalid : { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
		for (const char *field : { "wind_gust", "wind_frequency", "wind_time" }) {
			chain["wind_time"] = 1.0f;
			const float fallback = String(field) == "wind_frequency" ? 0.8f : 0.0f;
			chain[field] = fallback;
			const PackedVector3Array wind_expected = step(chain)["positions"];
			chain[field] = invalid;
			const PackedVector3Array wind_actual = step(chain)["positions"];
			REQUIRE(wind_actual.size() == wind_expected.size());
			CHECK(wind_actual[1] == wind_expected[1]);
			chain[field] = fallback;
		}
	}
}

TEST_CASE("[GardenBaker] Cloth batch matches managed wind, links and capsule friction over repeated steps") {
	Dictionary chain;
	chain["positions"] = PackedVector3Array{ Vector3(0, 0.6f, 0), Vector3(0.35f, 0.65f, 0.22f), Vector3(0.68f, 0.65f, 0.1f) };
	chain["velocities"] = PackedVector3Array{ Vector3(), Vector3(0.4f, 0.2f, -0.3f), Vector3(0.2f, -0.4f, 0.3f) };
	chain["animated_positions"] = PackedVector3Array{ Vector3(0.01f, 0.62f, -0.01f), Vector3(0.42f, 0.62f, 0.05f), Vector3(0.81f, 0.63f, 0.1f) };
	chain["parent_velocities"] = PackedVector3Array{ Vector3(0.1f, 0.2f, -0.1f), Vector3(0.8f, 0.1f, -0.4f) };
	chain["rest_lengths"] = PackedFloat32Array{ 0.42f, 0.4f };
	chain["max_swings"] = PackedFloat32Array{ 0.3f, 0.5f };
	chain["blend_weights"] = PackedFloat32Array{ 0.7f, 1.0f };
	chain["capsules_a"] = PackedVector3Array{ Vector3(0.65f, 0.2f, 0.1f) };
	chain["capsules_b"] = PackedVector3Array{ Vector3(0.65f, 0.95f, 0.1f) };
	chain["capsules_radius"] = PackedFloat32Array{ 0.14f };
	chain["capsules_friction"] = PackedFloat32Array{ 0.6f };
	chain["wind_velocity"] = Vector3(3.4f, 0.1f, -0.7f);
	chain["wind_gust"] = 0.8f;
	chain["wind_frequency"] = 0.85f;
	chain["wind_time"] = 3.4f;
	chain["dt"] = 0.021f;
	chain["damping"] = 3.0f;
	chain["steps"] = 2;

	Array chains;
	chains.push_back(chain);
	chains.push_back(chain);
	const Array serial = GardenBaker::step_cloth_chains_batch(chains, 1);
	const Array parallel = GardenBaker::step_cloth_chains_batch(chains, 2);
	REQUIRE(serial.size() == 2);
	REQUIRE(parallel.size() == 2);
	const Vector3 expected_pos[] = { Vector3(0.01f, 0.62f, -0.01f), Vector3(0.4249863f, 0.61707854f, 0.0375068f), Vector3(0.82371116f, 0.6165037f, 0.0055977516f) };
	const Vector3 expected_vel[] = { Vector3(), Vector3(-0.10670367f, 0.3022353f, 1.8935076f), Vector3(-0.17170112f, -1.152243f, -2.674546f) };
	for (int j = 0; j < 2; j++) {
		const Dictionary actual = serial[j];
		const Dictionary actual_parallel = parallel[j];
		const PackedVector3Array pos = actual["positions"];
		const PackedVector3Array vel = actual["velocities"];
		REQUIRE(pos.size() == 3);
		REQUIRE(vel.size() == 3);
		CHECK(pos == PackedVector3Array(actual_parallel["positions"]));
		CHECK(vel == PackedVector3Array(actual_parallel["velocities"]));
		for (int i = 0; i < 3; i++) {
			CHECK(pos[i].distance_to(expected_pos[i]) < 1e-6f);
			CHECK(vel[i].distance_to(expected_vel[i]) < 1e-4f);
		}
	}
}

TEST_CASE("[GardenBaker] Cloth centered on a degenerate capsule uses the managed fallback axis") {
	const PackedVector3Array positions = { Vector3(1, 0, 0), Vector3() };
	Dictionary chain;
	chain["positions"] = positions;
	chain["velocities"] = PackedVector3Array{ Vector3(), Vector3() };
	chain["animated_positions"] = positions;
	chain["rest_lengths"] = PackedFloat32Array{ 0.0f };
	chain["max_swings"] = PackedFloat32Array{ 3.15f };
	chain["blend_weights"] = PackedFloat32Array{ 1.0f };
	chain["capsules_a"] = PackedVector3Array{ Vector3() };
	chain["capsules_b"] = PackedVector3Array{ Vector3() };
	chain["capsules_radius"] = PackedFloat32Array{ 0.1f };
	chain["capsules_friction"] = PackedFloat32Array{ 0.5f };
	chain["gravity"] = Vector3();
	chain["dt"] = 0.01f;

	Array chains;
	chains.push_back(chain);
	const Array result = GardenBaker::step_cloth_chains_batch(chains, 1);
	REQUIRE(result.size() == 1);
	const PackedVector3Array pos = Dictionary(result[0])["positions"];
	REQUIRE(pos.size() == 2);
	CHECK(pos[1].is_equal_approx(Vector3(0, 0, 0.112f)));
}

TEST_CASE("[GardenBaker] Quadtree LOD batch splits near root and sets coarser-neighbor edge flags") {
	// Node 0: level 1 (0,0), children 1..4 at level 0. Node 5: level 1 (1,0) leaf (coarser neighbor to +X).
	PackedInt32Array roots;
	roots.push_back(0);
	roots.push_back(5);
	PackedInt32Array levels;
	levels.push_back(1);
	levels.push_back(0);
	levels.push_back(0);
	levels.push_back(0);
	levels.push_back(0);
	levels.push_back(1);
	PackedInt32Array xs;
	xs.push_back(0);
	xs.push_back(0);
	xs.push_back(1);
	xs.push_back(0);
	xs.push_back(1);
	xs.push_back(1);
	PackedInt32Array ys;
	ys.push_back(0);
	ys.push_back(0);
	ys.push_back(0);
	ys.push_back(1);
	ys.push_back(1);
	ys.push_back(0);

	PackedVector3Array bmin;
	PackedVector3Array bmax;
	bmin.push_back(Vector3(0, 0, 0));
	bmax.push_back(Vector3(10, 1, 10));
	bmin.push_back(Vector3(0, 0, 0));
	bmax.push_back(Vector3(5, 1, 5));
	bmin.push_back(Vector3(5, 0, 0));
	bmax.push_back(Vector3(10, 1, 5));
	bmin.push_back(Vector3(0, 0, 5));
	bmax.push_back(Vector3(5, 1, 10));
	bmin.push_back(Vector3(5, 0, 5));
	bmax.push_back(Vector3(10, 1, 10));
	bmin.push_back(Vector3(100, 0, 0));
	bmax.push_back(Vector3(110, 1, 10));

	PackedInt32Array ch_off;
	ch_off.push_back(0);
	ch_off.push_back(4);
	ch_off.push_back(4);
	ch_off.push_back(4);
	ch_off.push_back(4);
	ch_off.push_back(4);
	ch_off.push_back(4);
	PackedInt32Array ch_idx;
	ch_idx.push_back(1);
	ch_idx.push_back(2);
	ch_idx.push_back(3);
	ch_idx.push_back(4);
	PackedFloat64Array split_ranges;
	split_ranges.push_back(0.0);
	split_ranges.push_back(25.0);

	Dictionary spec;
	spec["roots"] = roots;
	spec["levels"] = levels;
	spec["xs"] = xs;
	spec["ys"] = ys;
	spec["bounds_min"] = bmin;
	spec["bounds_max"] = bmax;
	spec["children_offsets"] = ch_off;
	spec["children_indices"] = ch_idx;
	spec["split_ranges"] = split_ranges;
	spec["camera"] = Vector3(2, 0, 2);

	const Dictionary res = GardenBaker::select_quadtree_lod_batch(spec);
	const PackedInt32Array nodes = res.get("node_indices", PackedInt32Array());
	const PackedInt32Array flags = res.get("edge_flags", PackedInt32Array());
	REQUIRE(nodes.size() == 5);
	// Node 2 is (level=0, x=1, y=0) bordering coarser node 5 (level=1, x=1, y=0) on +X (bit 0).
	int flag_for_node2 = -1;
	for (int i = 0; i < nodes.size(); i++) {
		if (nodes[i] == 2) {
			flag_for_node2 = flags[i];
		}
	}
	CHECK((flag_for_node2 & 1) == 1);
}

TEST_CASE("[GardenBaker] HLOD selector returns wanted child and ancestor closure") {
	PackedInt32Array roots;
	roots.push_back(0);
	PackedInt32Array parents;
	parents.push_back(-1);
	parents.push_back(0);
	PackedInt32Array levels;
	levels.push_back(1);
	levels.push_back(0);
	PackedVector3Array bmin;
	bmin.push_back(Vector3(0, 0, 0));
	bmin.push_back(Vector3(0, 0, 0));
	PackedVector3Array bmax;
	bmax.push_back(Vector3(10, 10, 10));
	bmax.push_back(Vector3(5, 5, 5));
	PackedByteArray has_rec;
	has_rec.push_back(0);
	has_rec.push_back(1);
	PackedInt32Array ch_off;
	ch_off.push_back(0);
	ch_off.push_back(1);
	ch_off.push_back(1);
	PackedInt32Array ch_idx;
	ch_idx.push_back(1);
	PackedFloat64Array ranges;
	ranges.push_back(20.0);
	ranges.push_back(50.0);

	Dictionary spec;
	spec["roots"] = roots;
	spec["parents"] = parents;
	spec["levels"] = levels;
	spec["subtree_min"] = bmin;
	spec["subtree_max"] = bmax;
	spec["node_min"] = bmin;
	spec["node_max"] = bmax;
	spec["has_record"] = has_rec;
	spec["children_offsets"] = ch_off;
	spec["children_indices"] = ch_idx;
	spec["level_ranges"] = ranges;
	spec["camera"] = Vector3(1, 1, 1);

	const PackedInt32Array wanted = GardenBaker::select_hlod_nodes_batch(spec);
	REQUIRE(wanted.size() == 2);
	CHECK(wanted[0] == 0);
	CHECK(wanted[1] == 1);
}

static bool hlod_cone_keeps_tile(double p_half_degrees, const Vector3 &p_center) {
	PackedInt32Array roots;
	roots.push_back(0);
	PackedInt32Array parents;
	parents.push_back(-1);
	PackedInt32Array levels;
	levels.push_back(0);
	PackedVector3Array bmin;
	bmin.push_back(p_center - Vector3(100, 100, 100));
	PackedVector3Array bmax;
	bmax.push_back(p_center + Vector3(100, 100, 100));
	PackedByteArray has_rec;
	has_rec.push_back(1);
	PackedInt32Array ch_off;
	ch_off.push_back(0);
	ch_off.push_back(0);
	PackedFloat64Array ranges;
	ranges.push_back(1000.0);

	Dictionary spec;
	spec["roots"] = roots;
	spec["parents"] = parents;
	spec["levels"] = levels;
	spec["subtree_min"] = bmin;
	spec["subtree_max"] = bmax;
	spec["node_min"] = bmin;
	spec["node_max"] = bmax;
	spec["has_record"] = has_rec;
	spec["children_offsets"] = ch_off;
	spec["level_ranges"] = ranges;
	spec["camera"] = Vector3();
	spec["range_scale"] = 1.0;
	spec["outside_scale"] = 0.1;
	spec["use_view_cone"] = true;
	spec["view_forward"] = Vector3(0, 0, -1);
	spec["view_cos_half_angle"] = Math::cos(Math::deg_to_rad(p_half_degrees));
	return !GardenBaker::select_hlod_nodes_batch(spec).is_empty();
}

TEST_CASE("[GardenBaker] HLOD view cone keeps tiles that touch the edge of a zoomed view") {
	const double distance = 200.0 * Math::sqrt(3.0);
	const auto center_at = [distance](double p_degrees) {
		const double angle = Math::deg_to_rad(p_degrees);
		return Vector3(distance * Math::sin(angle), 0, -distance * Math::cos(angle));
	};

	CHECK(hlod_cone_keeps_tile(10.0, center_at(35.0)));
	CHECK(hlod_cone_keeps_tile(30.0, center_at(55.0)));
	CHECK_FALSE(hlod_cone_keeps_tile(10.0, center_at(90.0)));
	CHECK_FALSE(hlod_cone_keeps_tile(30.0, center_at(90.0)));
	CHECK(hlod_cone_keeps_tile(10.0, Vector3(0, 0, 50)));
}

TEST_CASE("[GardenBaker] LOD selectors terminate on a node that lists itself as a child") {
	PackedInt32Array roots;
	roots.push_back(0);
	PackedInt32Array levels;
	levels.push_back(1);
	PackedVector3Array bmin;
	bmin.push_back(Vector3(0, 0, 0));
	PackedVector3Array bmax;
	bmax.push_back(Vector3(10, 10, 10));
	PackedInt32Array ch_off;
	ch_off.push_back(0);
	ch_off.push_back(1);
	PackedInt32Array ch_idx;
	ch_idx.push_back(0);
	PackedFloat64Array ranges;
	ranges.push_back(50.0);
	ranges.push_back(50.0);

	Dictionary quad;
	quad["roots"] = roots;
	quad["levels"] = levels;
	PackedInt32Array zeros;
	zeros.push_back(0);
	quad["xs"] = zeros;
	quad["ys"] = zeros;
	quad["bounds_min"] = bmin;
	quad["bounds_max"] = bmax;
	quad["children_offsets"] = ch_off;
	quad["children_indices"] = ch_idx;
	quad["split_ranges"] = ranges;
	quad["camera"] = Vector3(1, 1, 1);
	const Dictionary quad_res = GardenBaker::select_quadtree_lod_batch(quad);
	CHECK(PackedInt32Array(quad_res.get("node_indices", PackedInt32Array())).size() == 0);

	PackedInt32Array parents;
	parents.push_back(-1);
	PackedByteArray has_rec;
	has_rec.push_back(1);
	Dictionary hlod;
	hlod["roots"] = roots;
	hlod["parents"] = parents;
	hlod["levels"] = levels;
	hlod["subtree_min"] = bmin;
	hlod["subtree_max"] = bmax;
	hlod["node_min"] = bmin;
	hlod["node_max"] = bmax;
	hlod["has_record"] = has_rec;
	hlod["children_offsets"] = ch_off;
	hlod["children_indices"] = ch_idx;
	hlod["level_ranges"] = ranges;
	hlod["camera"] = Vector3(1, 1, 1);
	const PackedInt32Array wanted = GardenBaker::select_hlod_nodes_batch(hlod);
	REQUIRE(wanted.size() == 1);
	CHECK(wanted[0] == 0);
}

} // namespace TestClothAndLodSelect
