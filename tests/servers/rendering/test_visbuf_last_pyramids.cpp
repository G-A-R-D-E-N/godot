/**************************************************************************/
/*  test_visbuf_last_pyramids.cpp                                         */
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

TEST_FORCE_LINK(test_visbuf_last_pyramids)

#ifdef RD_ENABLED

#include "servers/rendering/renderer_rd/vgeo/visbuf_pass.h"

namespace TestVisbufLastPyramids {

using Pyramids = RendererRD::VisbufLastPyramids;

static Projection _view(real_t p_z) {
	return Projection(Transform3D(Basis(), Vector3(0, 0, p_z)));
}

TEST_CASE("[VisbufLastPyramids] A second view leaves the pyramid of the first view alone") {
	Pyramids pyramids;
	const ObjectID main_view(uint64_t(1));
	const ObjectID other_view(uint64_t(2));
	Projection found;
	CHECK_FALSE(pyramids.take(main_view, found));
	pyramids.keep(main_view, _view(1));
	CHECK_FALSE(pyramids.take(other_view, found));
	pyramids.keep(other_view, _view(2));
	CHECK(pyramids.take(main_view, found));
	CHECK(found == _view(1));
	CHECK(pyramids.take(other_view, found));
	CHECK(found == _view(2));
}

TEST_CASE("[VisbufLastPyramids] A pyramid is used once, and the newest one of a view counts") {
	Pyramids pyramids;
	const ObjectID view(uint64_t(1));
	Projection found;
	pyramids.keep(view, _view(1));
	pyramids.keep(view, _view(2));
	CHECK(pyramids.take(view, found));
	CHECK(found == _view(2));
	CHECK_FALSE(pyramids.take(view, found));
}

TEST_CASE("[VisbufLastPyramids] The view that waited longest leaves when there are too many") {
	Pyramids pyramids;
	Projection found;
	for (uint64_t i = 1; i <= Pyramids::MOST_VIEWS; i++) {
		pyramids.keep(ObjectID(i), _view(i));
	}
	pyramids.keep(ObjectID(uint64_t(1)), _view(10));
	pyramids.keep(ObjectID(uint64_t(100)), _view(100));
	CHECK_FALSE(pyramids.take(ObjectID(uint64_t(2)), found));
	CHECK(pyramids.take(ObjectID(uint64_t(1)), found));
	CHECK(found == _view(10));
	CHECK(pyramids.take(ObjectID(uint64_t(100)), found));
}

TEST_CASE("[VisbufCrowdScales] A small view does not change how fine the main view is drawn") {
	RendererRD::VisbufCrowdScales scales;
	const ObjectID main_view(uint64_t(1));
	const ObjectID small_view(uint64_t(2));
	scales.multiply(main_view, 1.2f);
	for (int i = 0; i < 100; i++) {
		scales.multiply(small_view, 0.95f);
	}
	CHECK(scales.get(main_view) == doctest::Approx(1.2f));
	CHECK(scales.get(small_view) == 1.0f);
}

TEST_CASE("[VisbufCrowdScales] A view returns to full detail and never passes the limit") {
	RendererRD::VisbufCrowdScales scales;
	const ObjectID view(uint64_t(1));
	for (int i = 0; i < 100; i++) {
		scales.multiply(view, 1.5f);
	}
	CHECK(scales.get(view) == RendererRD::VisbufCrowdScales::LARGEST_SCALE);
	for (int i = 0; i < 100; i++) {
		scales.multiply(view, 0.95f);
	}
	CHECK(scales.get(view) == 1.0f);
}

} // namespace TestVisbufLastPyramids

#endif
