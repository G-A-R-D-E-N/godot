/**************************************************************************/
/*  test_visbuf_step_chooser.cpp                                          */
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

TEST_FORCE_LINK(test_visbuf_step_chooser)

#ifdef RD_ENABLED

#include "servers/rendering/renderer_rd/vgeo/visbuf_step_chooser.h"

namespace TestVisbufStepChooser {

using Chooser = RendererRD::VisbufStepChooser;

static constexpr uint64_t SECOND = 1000000u;

static Chooser::Steps _make_steps() {
	Chooser::Steps steps;
	steps.count = 4u;
	const float errors[4] = { 1.7f, 0.43f, 0.11f, 0.0f };
	const uint32_t bytes[4] = { 100u, 400u, 1000u, 3000u };
	for (uint32_t i = 0; i < 4u; i++) {
		steps.errors[i] = errors[i];
		steps.total_bytes[i] = bytes[i];
	}
	return steps;
}

static Chooser::Placement _place(float p_x, float p_scale) {
	Chooser::Placement placement = {};
	placement.values[0] = p_scale;
	placement.values[5] = p_scale;
	placement.values[10] = p_scale;
	placement.values[3] = p_x;
	placement.values[15] = -p_scale;
	return placement;
}

static Chooser::Copies _copies(uint32_t p_tree, uint32_t p_from, uint32_t p_count) {
	Chooser::Copies copies;
	copies.tree = p_tree;
	copies.from = p_from;
	copies.count = p_count;
	copies.sphere[3] = 10.0f;
	return copies;
}

static Chooser::View _look_from(float p_x, uint64_t p_now_usec) {
	Chooser::View view;
	view.camera[0] = p_x;
	view.error_per_meter = 0.001f;
	view.now_usec = p_now_usec;
	return view;
}

TEST_CASE("[VisbufStepChooser] Distance and scale give the step") {
	const Chooser::Steps steps = _make_steps();
	const Chooser::View view = _look_from(0.0f, 0u);
	const float sphere[4] = { 0.0f, 0.0f, 0.0f, 10.0f };

	CHECK(Chooser::get_allowed_error(_place(1010.0f, 1.0f), sphere, view) == doctest::Approx(0.7f));
	CHECK(Chooser::get_allowed_error(_place(1020.0f, 2.0f), sphere, view) == doctest::Approx(0.35f));
	CHECK(Chooser::get_allowed_error(_place(5.0f, 1.0f), sphere, view) == 0.0f);

	CHECK(Chooser::pick_step(steps, 0.0f) == 3u);
	CHECK(Chooser::pick_step(steps, 0.1f) == 3u);
	CHECK(Chooser::pick_step(steps, 0.11f) == 2u);
	CHECK(Chooser::pick_step(steps, 0.7f) == 1u);
	CHECK(Chooser::pick_step(steps, 1.7f) == 0u);
	CHECK(Chooser::pick_step(steps, 100.0f) == 0u);
}

TEST_CASE("[VisbufStepChooser] Finer at once, coarser after two seconds and 30 percent more distance") {
	const Chooser::Steps steps = _make_steps();
	uint64_t since = 0;
	CHECK(Chooser::pick_next_step(steps, 1u, 0.05f, 5u * SECOND, since) == 3u);
	CHECK(since == 0u);

	CHECK(Chooser::pick_next_step(steps, 2u, 0.43f * 1.2f, 5u * SECOND, since) == 2u);
	CHECK(since == 0u);
	CHECK(Chooser::pick_next_step(steps, 2u, 0.43f * 1.4f, 6u * SECOND, since) == 2u);
	CHECK(since == 6u * SECOND);
	CHECK(Chooser::pick_next_step(steps, 2u, 0.43f * 1.4f, 7u * SECOND, since) == 2u);
	CHECK(Chooser::pick_next_step(steps, 2u, 0.43f * 1.4f, 8u * SECOND, since) == 1u);

	CHECK(Chooser::pick_next_step(steps, 2u, 0.43f * 1.2f, 9u * SECOND, since) == 2u);
	CHECK(since == 0u);
}

TEST_CASE("[VisbufStepChooser] The nearest copy decides, and unknown trees stay") {
	Chooser chooser;
	chooser.add_tree(0u, 640u, _make_steps(), 0u);
	chooser.add_tree(1u, 1280u, _make_steps(), 2u);
	const Chooser::Placement placements[3] = { _place(9000.0f, 1.0f), _place(1010.0f, 1.0f), _place(-4000.0f, 1.0f) };
	chooser.note_placements(0u, placements, 3u);
	chooser.keep(5u, _copies(0u, 0u, 3u));

	LocalVector<Chooser::Change> changes;
	chooser.choose(_look_from(0.0f, SECOND), changes);
	REQUIRE(changes.size() == 1u);
	CHECK(changes[0].tree == 0u);
	CHECK(changes[0].front == 640u);
	CHECK(changes[0].step == 1u);
	CHECK_FALSE(changes[0].lacks_room);

	chooser.set_step(0u, 1u);
	chooser.choose(_look_from(0.0f, SECOND), changes);
	CHECK(changes.is_empty());

	chooser.see_once(_copies(1u, 2u, 1u));
	chooser.see_once(_copies(0u, 2u, 1u));
	chooser.choose(_look_from(-3989.0f, SECOND), changes);
	REQUIRE(changes.size() == 2u);
	CHECK(changes[0].step == 3u);
	CHECK(changes[1].step == 3u);

	chooser.remove_tree(1u);
	chooser.release(5u);
	chooser.choose(_look_from(0.0f, 9u * SECOND), changes);
	CHECK(changes.is_empty());
}

TEST_CASE("[VisbufStepChooser] A tree with surfaces at different steps is always reported") {
	Chooser chooser;
	const Chooser::Placement placement = _place(9000.0f, 1.0f);
	chooser.note_placements(0u, &placement, 1u);
	chooser.add_tree(0u, 640u, _make_steps(), 3u);
	chooser.keep(0u, _copies(0u, 0u, 1u));
	chooser.set_step(0u, 0u, true);

	LocalVector<Chooser::Change> changes;
	chooser.choose(_look_from(0.0f, SECOND), changes);
	REQUIRE(changes.size() == 1u);
	CHECK(changes[0].step == 0u);
	chooser.choose(_look_from(8989.0f, SECOND), changes);
	REQUIRE(changes.size() == 1u);
	CHECK(changes[0].step == 3u);

	chooser.set_step(0u, 0u);
	chooser.choose(_look_from(0.0f, SECOND), changes);
	CHECK(changes.is_empty());
}

TEST_CASE("[VisbufStepChooser] Without room the farthest trees go coarser first") {
	Chooser chooser;
	const Chooser::Placement placements[2] = { _place(20.0f, 1.0f), _place(110.0f, 1.0f) };
	chooser.note_placements(0u, placements, 2u);
	for (uint32_t i = 0; i < 2u; i++) {
		chooser.add_tree(i, i * 64u, _make_steps(), 3u - i);
		chooser.keep(i, _copies(i, i, 1u));
	}
	Chooser::View view = _look_from(0.0f, SECOND);
	view.used_bytes = 4500u;
	view.most_bytes = 4000u;
	LocalVector<Chooser::Change> changes;
	chooser.choose(view, changes);
	REQUIRE(changes.size() == 1u);
	CHECK(changes[0].tree == 1u);
	CHECK(changes[0].step == 1u);
	CHECK(changes[0].lacks_room);

	chooser.set_step(1u, 1u);
	view.used_bytes = 3900u;
	view.most_bytes = 100000u;
	view.now_usec += SECOND;
	chooser.choose(view, changes);
	REQUIRE(changes.size() == 1u);
	CHECK(changes[0].step == 1u);
	CHECK(changes[0].lacks_room);

	view.now_usec += SECOND;
	chooser.choose(view, changes);
	REQUIRE(changes.size() == 1u);
	CHECK(changes[0].tree == 1u);
	CHECK(changes[0].step == 3u);
	CHECK_FALSE(changes[0].lacks_room);
}

} // namespace TestVisbufStepChooser

#endif
