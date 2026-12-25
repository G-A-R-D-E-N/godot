/**************************************************************************/
/*  test_seen_depth.cpp                                                   */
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

TEST_FORCE_LINK(test_seen_depth)

#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_scene_seen_depth.h"

namespace TestSeenDepth {

static constexpr float SKY = 1e30f;
static const ObjectID BUFFERS = ObjectID(uint64_t(77));

static bool _hides(const RendererSceneSeenDepth &p_seen, const Vector3 &p_center, real_t p_half) {
	const real_t bounds[6] = { p_center.x - p_half, p_center.y - p_half, p_center.z - p_half, p_center.x + p_half, p_center.y + p_half, p_center.z + p_half };
	return p_seen.hides(bounds);
}

static RendererSceneSeenDepth::View _make_view() {
	RendererSceneSeenDepth::View view;
	view.projection.set_perspective(90.0, 1920.0 / 1080.0, 0.05, 4000.0);
	view.size = Size2i(1920, 1080);
	view.cell_pixels = 16;
	view.render_buffers = BUFFERS;
	view.picture = 100;
	view.usec = 1000000;
	return view;
}

static void _fill_walls(RendererSceneSeenDepth &r_seen, const RendererSceneSeenDepth::View &p_view, float p_left, float p_top_right) {
	const Size2i cells = RendererSceneSeenDepth::get_cells(p_view.size, p_view.cell_pixels);
	LocalVector<RendererSceneSeenDepth::Range> ranges;
	ranges.resize(cells.x * cells.y);
	for (int y = 0; y < cells.y; y++) {
		for (int x = 0; x < cells.x; x++) {
			RendererSceneSeenDepth::Range &range = ranges[y * cells.x + x];
			range.farthest = range.nearest = x < cells.x / 2 ? p_left : (y < cells.y / 2 ? p_top_right : SKY);
		}
	}
	r_seen.fill(p_view, ranges.ptr());
}

TEST_CASE("[SeenDepth] Only things that are completely behind the older picture are hidden") {
	RendererSceneSeenDepth *seen = memnew(RendererSceneSeenDepth);
	const RendererSceneSeenDepth::View view = _make_view();
	_fill_walls(*seen, view, 20.0f, 60.0f);
	REQUIRE(seen->prepare(BUFFERS, Transform3D(), view.projection, 102, 1004000));

	CHECK(_hides(*seen, Vector3(-20, 0, -40), 1.0));
	CHECK(_hides(*seen, Vector3(-20, -10, -40), 1.0));
	CHECK_FALSE_MESSAGE(_hides(*seen, Vector3(-5, 0, -10), 1.0), "In front of the wall.");
	CHECK_FALSE_MESSAGE(_hides(*seen, Vector3(0, 0, -40), 1.0), "Reaches past the edge of the wall.");
	CHECK_FALSE_MESSAGE(_hides(*seen, Vector3(20, -10, -40), 1.0), "Only sky in front of it.");
	CHECK_FALSE_MESSAGE(_hides(*seen, Vector3(20, 10, -40), 1.0), "In front of the wall at the top right.");
	CHECK_MESSAGE(_hides(*seen, Vector3(40, 25, -80), 1.0), "The first row of cells is the top of the picture.");
	CHECK_FALSE_MESSAGE(_hides(*seen, Vector3(-20, 0, 40), 1.0), "Behind the camera.");
	CHECK_FALSE_MESSAGE(_hides(*seen, Vector3(0, 0, 0), 1.0), "Around the camera.");
	CHECK_FALSE_MESSAGE(_hides(*seen, Vector3(-200, 0, -40), 1.0), "The older picture did not show this place.");
	memdelete(seen);
}

TEST_CASE("[SeenDepth] A camera that moved or turned opens what the older picture cannot tell") {
	RendererSceneSeenDepth *seen = memnew(RendererSceneSeenDepth);
	const RendererSceneSeenDepth::View view = _make_view();
	_fill_walls(*seen, view, 1.0f, SKY);
	const Vector3 behind(-20, 0, -40);
	REQUIRE(seen->prepare(BUFFERS, Transform3D(), view.projection, 102, 1000000));
	CHECK(_hides(*seen, behind, 1.0));
	REQUIRE(seen->prepare(BUFFERS, Transform3D(Basis(), Vector3(0.001, 0, 0)), view.projection, 102, 1000000));
	CHECK(_hides(*seen, behind, 1.0));
	REQUIRE(seen->prepare(BUFFERS, Transform3D(Basis(), Vector3(0.2, 0, 0)), view.projection, 102, 1000000));
	CHECK_FALSE_MESSAGE(_hides(*seen, behind, 1.0), "A near wall shifts too far when the camera steps aside.");
	REQUIRE(seen->prepare(BUFFERS, Transform3D(Basis(Vector3(0, 1, 0), 0.01), Vector3()), view.projection, 102, 1000000));
	CHECK_FALSE_MESSAGE(_hides(*seen, behind, 1.0), "What is held in the hand turns with the camera.");
	REQUIRE(seen->prepare(BUFFERS, Transform3D(), view.projection, 102, 1008000));
	CHECK_FALSE_MESSAGE(_hides(*seen, behind, 1.0), "Something near may have stepped aside.");

	_fill_walls(*seen, view, 20.0f, SKY);
	const Vector3 at_the_edge(-75, 0, -40);
	REQUIRE(seen->prepare(BUFFERS, Transform3D(), view.projection, 102, 1000000));
	CHECK(_hides(*seen, at_the_edge, 3.0));
	REQUIRE(seen->prepare(BUFFERS, Transform3D(Basis(Vector3(0, 1, 0), 0.05), Vector3()), view.projection, 102, 1000000));
	CHECK_FALSE_MESSAGE(_hides(*seen, at_the_edge, 3.0), "The camera turned towards the edge.");
	CHECK(_hides(*seen, behind, 1.0));
	memdelete(seen);
}

TEST_CASE("[SeenDepth] Things at the edge stay hidden while the view does not open there") {
	RendererSceneSeenDepth *seen = memnew(RendererSceneSeenDepth);
	const RendererSceneSeenDepth::View view = _make_view();
	_fill_walls(*seen, view, 20.0f, SKY);
	const Vector3 at_the_left(-75, 0, -40);
	const Vector3 at_the_top(-50, 41, -40);
	const Vector3 at_the_bottom(-50, -41, -40);
	const Transform3D forward(Basis(), Vector3(0.002, -0.002, -0.02));
	const Transform3D to_the_left(Basis(), Vector3(-0.02, 0, 0));
	const Transform3D turned_left(Basis(Vector3(0, 1, 0), 0.05), Vector3());
	const Transform3D turned_right(Basis(Vector3(0, 1, 0), -0.05), Vector3());

	REQUIRE(seen->prepare(BUFFERS, forward, view.projection, 102, 1000000));
	CHECK_FALSE(_hides(*seen, at_the_left, 3.0));
	REQUIRE(seen->prepare(BUFFERS, forward, view.projection, 102, 1000000, true));
	CHECK_MESSAGE(_hides(*seen, at_the_left, 3.0), "Walking ahead shows nothing new at the edges.");
	CHECK(_hides(*seen, at_the_top, 3.0));
	CHECK(_hides(*seen, at_the_bottom, 3.0));
	CHECK_FALSE_MESSAGE(_hides(*seen, Vector3(75, 0, -40), 3.0), "Only sky in front of it.");
	REQUIRE(seen->prepare(BUFFERS, Transform3D(Basis(), Vector3(0, 0, 0.02)), view.projection, 102, 1000000, true));
	CHECK_FALSE_MESSAGE(_hides(*seen, at_the_left, 3.0), "Walking backwards opens every edge.");
	CHECK_FALSE(_hides(*seen, at_the_top, 3.0));
	CHECK_FALSE(_hides(*seen, at_the_bottom, 3.0));
	CHECK(_hides(*seen, Vector3(-20, 0, -40), 1.0));
	REQUIRE(seen->prepare(BUFFERS, Transform3D(Basis(), Vector3(0, -0.02, 0)), view.projection, 102, 1000000, true));
	CHECK_FALSE_MESSAGE(_hides(*seen, at_the_bottom, 3.0), "The camera stepped down.");
	CHECK(_hides(*seen, at_the_top, 3.0));
	REQUIRE(seen->prepare(BUFFERS, to_the_left, view.projection, 102, 1000000, true));
	CHECK_FALSE_MESSAGE(_hides(*seen, at_the_left, 3.0), "The camera stepped towards the edge.");
	CHECK(_hides(*seen, at_the_top, 3.0));
	REQUIRE(seen->prepare(BUFFERS, turned_left, view.projection, 102, 1000000, true));
	CHECK_FALSE_MESSAGE(_hides(*seen, at_the_left, 3.0), "The camera turned towards the edge.");
	CHECK_FALSE_MESSAGE(_hides(*seen, at_the_top, 3.0), "The upper edge rises on the side the camera turns to.");
	REQUIRE(seen->prepare(BUFFERS, turned_right, view.projection, 102, 1000000, true));
	CHECK(_hides(*seen, at_the_left, 3.0));
	CHECK(_hides(*seen, at_the_top, 3.0));
	memdelete(seen);
}

TEST_CASE("[SeenDepth] Old, foreign and jumped pictures are not used") {
	RendererSceneSeenDepth *seen = memnew(RendererSceneSeenDepth);
	const RendererSceneSeenDepth::View view = _make_view();
	CHECK_FALSE(seen->prepare(BUFFERS, Transform3D(), view.projection, 102, 1000000));
	_fill_walls(*seen, view, 20.0f, SKY);
	CHECK_FALSE(seen->prepare(ObjectID(uint64_t(78)), Transform3D(), view.projection, 102, 1000000));
	CHECK_FALSE(seen->prepare(BUFFERS, Transform3D(), view.projection, 100 + RendererSceneSeenDepth::MAX_PICTURES_OLD + 1, 1000000));
	CHECK_FALSE(seen->prepare(BUFFERS, Transform3D(Basis(), Vector3(0, 0, 5)), view.projection, 102, 1000000));
	CHECK_FALSE(seen->prepare(BUFFERS, Transform3D(Basis(Vector3(0, 1, 0), Math::PI), Vector3()), view.projection, 102, 1000000));
	CHECK_FALSE_MESSAGE(seen->prepare(BUFFERS, Transform3D(), view.projection, 102, 1020000), "Older than a hundredth of a second.");
	memdelete(seen);
}

}
