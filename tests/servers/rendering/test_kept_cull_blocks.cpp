/**************************************************************************/
/*  test_kept_cull_blocks.cpp                                             */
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

TEST_FORCE_LINK(test_kept_cull_blocks)

#include "servers/rendering/renderer_scene_cull_kept.h"

namespace TestKeptCullBlocks {

static LocalVector<uint64_t> visited(const KeptCullBlocks &p_kept, uint64_t p_from, uint64_t p_to, KeptCullBlocks::Skip p_skip) {
	LocalVector<uint64_t> result;
	for (uint64_t i = p_kept.next_to_visit(p_from, p_to, p_skip); i < p_to; i = p_kept.next_to_visit(i + 1, p_to, p_skip)) {
		result.push_back(i);
	}
	return result;
}

TEST_CASE("[SceneCull] Kept objects are passed over, all others are visited once and in order") {
	KeptCullBlocks kept;
	kept.make_room(200);
	CHECK(visited(kept, 0, 200, KeptCullBlocks::SKIP_SETTLED).size() == 200);
	for (uint64_t i = 0; i < 200; i++) {
		if (i != 0 && i != 63 && i != 130 && i != 199) {
			kept.learn(i, true, false);
		}
	}
	const LocalVector<uint64_t> left = visited(kept, 0, 200, KeptCullBlocks::SKIP_SETTLED);
	REQUIRE(left.size() == 4);
	CHECK(left[0] == 0);
	CHECK(left[1] == 63);
	CHECK(left[2] == 130);
	CHECK(left[3] == 199);
	CHECK(visited(kept, 0, 200, KeptCullBlocks::SKIP_NONE).size() == 200);
	CHECK(visited(kept, 64, 128, KeptCullBlocks::SKIP_SETTLED).is_empty());
	CHECK(visited(kept, 128, 192, KeptCullBlocks::SKIP_SETTLED).size() == 1);
}

TEST_CASE("[SceneCull] A drawn sun shadow still visits every kept object that casts") {
	KeptCullBlocks kept;
	kept.make_room(4);
	kept.learn(0, true, false);
	kept.learn(1, true, true);
	kept.learn(2, false, false);
	kept.learn(3, false, true);
	const LocalVector<uint64_t> cached = visited(kept, 0, 4, KeptCullBlocks::SKIP_SETTLED);
	REQUIRE(cached.size() == 1);
	CHECK(cached[0] == 1);
	const LocalVector<uint64_t> drawn = visited(kept, 0, 4, KeptCullBlocks::SKIP_NEVER_CASTS);
	REQUIRE(drawn.size() == 2);
	CHECK(drawn[0] == 0);
	CHECK(drawn[1] == 1);
}

TEST_CASE("[SceneCull] A changed kept object is visited again and room for more objects keeps the marks") {
	KeptCullBlocks kept;
	kept.make_room(64);
	for (uint64_t i = 0; i < 64; i++) {
		kept.learn(i, false, false);
	}
	kept.make_room(65);
	kept.forget(17);
	for (KeptCullBlocks::Skip skip : { KeptCullBlocks::SKIP_SETTLED, KeptCullBlocks::SKIP_NEVER_CASTS }) {
		const LocalVector<uint64_t> left = visited(kept, 0, 65, skip);
		REQUIRE(left.size() == 2);
		CHECK(left[0] == 17);
		CHECK(left[1] == 64);
	}
}

} // namespace TestKeptCullBlocks
