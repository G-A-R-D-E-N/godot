/**************************************************************************/
/*  test_visbuf_bin_order.cpp                                             */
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

TEST_FORCE_LINK(test_visbuf_bin_order)

#ifdef RD_ENABLED

#include "servers/rendering/renderer_rd/vgeo/visbuf_bin_order.h"

namespace TestVisbufBinOrder {

using RendererRD::VisbufBinBoxes;
using RendererRD::VisbufBinOrder;

static AABB _box(real_t p_x, real_t p_z) {
	return AABB(Vector3(p_x, 0, p_z), Vector3(1, 2, 1));
}

static bool _has_point(VisbufBinBoxes &r_boxes, const Vector3 &p_point) {
	return r_boxes.has_any([&](const AABB &p_box) { return p_box.has_point(p_point); });
}

TEST_CASE("[VisbufBinOrder] The order is sorted again only when a bin comes, goes or changes its key") {
	VisbufBinOrder order;
	const auto use = [&](std::initializer_list<uint32_t> p_keys) {
		order.clear();
		uint32_t bin = 0;
		for (const uint32_t key : p_keys) {
			order.add(key, bin++);
		}
		return order.update();
	};
	CHECK(use({ 7, 3, 7 }));
	const uint64_t expected[] = { (uint64_t(3) << 32) | 1, uint64_t(7) << 32, (uint64_t(7) << 32) | 2 };
	CHECK(order.get_sorted().span() == Span<uint64_t>(expected, 3));
	CHECK_FALSE(use({ 7, 3, 7 }));
	CHECK(order.get_sorted().span() == Span<uint64_t>(expected, 3));
	CHECK(use({ 7, 3, 7, 1 }));
	CHECK(uint32_t(order.get_sorted()[0]) == 3);
	CHECK(use({ 7, 3, 7 }));
	CHECK(use({ 2, 3, 7 }));
	CHECK(uint32_t(order.get_sorted()[0]) == 0);
}

TEST_CASE("[VisbufBinBoxes] Many users stay in a bounded number of boxes that hold all of them") {
	VisbufBinBoxes boxes;
	for (int x = -20; x < 20; x++) {
		for (int z = -20; z < 20; z++) {
			boxes.add(_box(x * 25, z * 25));
			CHECK(boxes.size() <= VisbufBinBoxes::MAX_SQUARES);
		}
	}
	for (int x = -20; x < 20; x++) {
		for (int z = -20; z < 20; z++) {
			CHECK(_has_point(boxes, Vector3(x * 25 + 0.5, 1, z * 25 + 0.5)));
		}
	}
	CHECK_FALSE(_has_point(boxes, Vector3(600, 1, 0)));
	for (int x = -20; x < 20; x++) {
		for (int z = -20; z < 20; z++) {
			boxes.remove(_box(x * 25, z * 25));
		}
	}
	CHECK(boxes.size() == 0);
}

TEST_CASE("[VisbufBinBoxes] More than sixteen users in two places leave the space between them free") {
	VisbufBinBoxes boxes;
	for (int i = 0; i < 20; i++) {
		boxes.add(_box(i * 0.1, 0));
		boxes.add(_box(200 + i * 0.1, 0));
	}
	CHECK(_has_point(boxes, Vector3(1, 1, 0.5)));
	CHECK(_has_point(boxes, Vector3(201, 1, 0.5)));
	CHECK_FALSE(_has_point(boxes, Vector3(100, 1, 0.5)));
	for (int i = 0; i < 20; i++) {
		boxes.remove(_box(200 + i * 0.1, 0));
	}
	CHECK(_has_point(boxes, Vector3(1, 1, 0.5)));
	CHECK_FALSE(_has_point(boxes, Vector3(201, 1, 0.5)));
}

} // namespace TestVisbufBinOrder

#endif
