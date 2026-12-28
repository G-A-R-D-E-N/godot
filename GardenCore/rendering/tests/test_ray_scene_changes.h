/**************************************************************************/
/*  test_ray_scene_changes.h                                              */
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

#ifdef RD_ENABLED

#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/math/random_pcg.h"

namespace TestRaySceneChanges {

using RendererRD::RayScene;

using Placed = LocalVector<RayScene::PlacedInstance>;

RayScene::PlacedInstance make_placed(uint64_t p_owner, float p_x, float p_z, real_t p_size) {
	RayScene::PlacedInstance placed;
	placed.owner = reinterpret_cast<const void *>(uintptr_t(p_owner));
	placed.world_to_object[0] = 1.0f;
	placed.world_to_object[5] = 1.0f;
	placed.world_to_object[10] = 1.0f;
	placed.world_to_object[3] = -p_x;
	placed.world_to_object[11] = -p_z;
	placed.box = AABB(Vector3(-p_size, 0, -p_size), Vector3(p_size * 2, p_size, p_size * 2));
	return placed;
}

struct BoxOrder {
	bool operator()(const AABB &p_a, const AABB &p_b) const { return p_a.position == p_b.position ? p_a.size < p_b.size : p_a.position < p_b.position; }
};

void check_same(const Placed &p_before, const Placed &p_now) {
	const Vector3 anchor(100, 0, -50);
	HashMap<uint64_t, AABB> known;
	LocalVector<AABB> ignored;
	RayScene::diff_all_instances(p_before, anchor, false, known, ignored);
	LocalVector<AABB> full;
	RayScene::diff_all_instances(p_now, anchor, true, known, full);
	LocalVector<AABB> changes;
	RayScene::diff_placed_instances(p_before, p_now, anchor, changes);
	REQUIRE(changes.size() == full.size());
	changes.sort_custom<BoxOrder>();
	full.sort_custom<BoxOrder>();
	for (uint32_t i = 0; i < full.size(); i++) {
		CHECK(changes[i] == full[i]);
	}
}

TEST_CASE("[RayScene] Moved objects found by comparing placements match the full pass") {
	SUBCASE("Nothing moved") {
		Placed before;
		before.push_back(make_placed(8, 1, 1, 1));
		LocalVector<AABB> moved;
		RayScene::diff_placed_instances(before, before, Vector3(), moved);
		CHECK(moved.is_empty());
	}
	SUBCASE("One object moved: where it was and where it is") {
		Placed before;
		before.push_back(make_placed(8, 1, 1, 1));
		before.push_back(make_placed(16, 5, 5, 1));
		Placed now(before);
		now[1] = make_placed(16, 6, 5, 1);
		LocalVector<AABB> moved;
		RayScene::diff_placed_instances(before, now, Vector3(), moved);
		CHECK(moved.size() == 2);
		check_same(before, now);
	}
	SUBCASE("An object that is handed to a new owner at the same place did not move") {
		Placed before;
		before.push_back(make_placed(8, 1, 1, 1));
		Placed now;
		now.push_back(make_placed(24, 1, 1, 1));
		LocalVector<AABB> moved;
		RayScene::diff_placed_instances(before, now, Vector3(), moved);
		CHECK(moved.is_empty());
		check_same(before, now);
	}
	SUBCASE("One of two equal twins removed") {
		Placed before;
		before.push_back(make_placed(8, 1, 1, 1));
		before.push_back(make_placed(16, 1, 1, 1));
		Placed now;
		now.push_back(before[1]);
		check_same(before, now);
	}
	SUBCASE("Random scenes") {
		RandomPCG random(4);
		for (int round = 0; round < 200; round++) {
			Placed before;
			Placed now;
			for (uint64_t owner = 1; owner < 120; owner++) {
				const RayScene::PlacedInstance placed = make_placed(owner * 8, random.rand() % 12, random.rand() % 12, 1 + random.rand() % 2);
				const uint32_t what = random.rand() % 20;
				if (what != 0) {
					before.push_back(placed);
				}
				if (what == 1) {
					continue;
				}
				now.push_back(what == 2 ? make_placed(owner * 8, random.rand() % 12, random.rand() % 12, 1) : placed);
			}
			check_same(before, now);
		}
	}
}

} // namespace TestRaySceneChanges

#endif
