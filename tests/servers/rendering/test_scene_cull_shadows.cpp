/**************************************************************************/
/*  test_scene_cull_shadows.cpp                                           */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_scene_cull_shadows)

#include "servers/rendering/renderer_scene_cull_shadows.h"

namespace TestSceneCullShadows {

static Basis sun_at(double p_turn) {
	return Basis(Vector3(0.0, 1.0, 0.0), p_turn) * Basis(Vector3(1.0, 0.0, 0.0), -0.8);
}

static double grid_drift(const Vector3 &p_before_origin, const Vector3 &p_after_origin, const Vector3 &p_receiver, double p_turn, double p_unit) {
	double drift = 0.0;
	for (int axis = 0; axis < 2; axis++) {
		const Vector3 before = sun_at(0.0).get_column(axis);
		const Vector3 after = sun_at(p_turn).get_column(axis);
		const double residual_before = before.dot(p_receiver) - DirectionalShadowGrid::snap(before.dot(p_receiver), before.dot(p_before_origin), p_unit);
		const double residual_after = after.dot(p_receiver) - DirectionalShadowGrid::snap(after.dot(p_receiver), after.dot(p_after_origin), p_unit);
		const double moved = residual_after - residual_before;
		drift = MAX(drift, Math::abs(moved - Math::snapped(moved, p_unit)));
	}
	return drift;
}

TEST_CASE("[SceneCull] A turning sun barely moves the shadow grid near a camera far from the origin") {
	const Vector3 camera(1700.0, 30.0, -1200.0);
	const Vector3 receiver = camera + Vector3(3.0, -1.5, -8.0);
	const double unit = 0.2;
	const double texel = unit * 0.5;
	const double turn = 1e-4;

	DirectionalShadowGrid::Pivot pivot;
	const Vector3 before = pivot.follow(sun_at(0.0), camera);
	const Vector3 after = pivot.follow(sun_at(turn), camera);

	CHECK(grid_drift(before, after, receiver, turn, unit) < texel * 0.05);
	CHECK(grid_drift(Vector3(), Vector3(), receiver, turn, unit) > texel * 0.5);
}

TEST_CASE("[SceneCull] The shadow grid stays put while the sun holds still, however the camera moves") {
	DirectionalShadowGrid::Pivot pivot;
	const Vector3 first = pivot.follow(sun_at(0.3), Vector3(1700.0, 30.0, -1200.0));

	CHECK(pivot.follow(sun_at(0.3), Vector3(-900.0, 5.0, 400.0)) == first);

	const real_t value = 1234.567;
	const real_t step = 0.02;
	CHECK(DirectionalShadowGrid::snap(value, 0.0, step) == Math::snapped(value, step));
}

TEST_CASE("[SceneCull] A waiting shadow light is served before newer ones, however the cull list is ordered") {
	constexpr uint32_t LIGHTS = 5;
	constexpr uint32_t FRAMES = 40;
	PositionalShadowQueue queue;
	LocalVector<RID> listed;
	uint32_t served_at[LIGHTS] = {};

	for (uint32_t i = 0; i < LIGHTS; i++) {
		listed.push_back(RID::from_uint64(i + 1));
	}

	for (uint32_t frame = 1; frame <= FRAMES; frame++) {
		SWAP(listed[frame % LIGHTS], listed[(frame * 3) % LIGHTS]);
		const LocalVector<uint32_t> &order = queue.start(listed.size(), [&](uint32_t p_index) { return listed[p_index]; });
		REQUIRE(order.size() == LIGHTS);
		served_at[listed[order[0]].get_id() - 1] = frame;
		for (uint32_t i = 1; i < order.size(); i++) {
			queue.defer(listed[order[i]]);
		}
		queue.finish();
		for (uint32_t i = 0; i < LIGHTS; i++) {
			CHECK(frame - served_at[i] <= LIGHTS);
		}
	}
}

TEST_CASE("[SceneCull] A shadow light that is no longer listed stops waiting") {
	PositionalShadowQueue queue;
	const RID gone = RID::from_uint64(1);
	const RID kept = RID::from_uint64(2);

	queue.start(0, [&](uint32_t p_index) { return gone; });
	queue.defer(gone);
	queue.defer(kept);
	queue.finish();

	const LocalVector<uint32_t> &order = queue.start(1, [&](uint32_t p_index) { return kept; });
	REQUIRE(order.size() == 1u);
	CHECK(order[0] == 0u);
	queue.finish();
	CHECK(queue.waiting.is_empty());
}

} // namespace TestSceneCullShadows
