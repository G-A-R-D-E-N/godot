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
