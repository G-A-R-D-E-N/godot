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

static LocalVector<uint64_t> chosen(const KeptCullBlocks &p_kept, uint64_t p_from, uint64_t p_to) {
	LocalVector<uint64_t> result;
	for (uint64_t i = p_kept.next_chosen(p_from, p_to); i < p_to; i = p_kept.next_chosen(i + 1, p_to)) {
		result.push_back(i);
	}
	return result;
}

static bool never(const real_t p_bounds[6]) {
	return false;
}

static LocalVector<uint64_t> visited(KeptCullBlocks &p_kept, uint64_t p_objects, uint64_t p_from, uint64_t p_to, KeptCullBlocks::Skip p_skip) {
	const uint64_t count = p_kept.choose(p_objects, p_skip, true, never, never);
	CHECK(count == chosen(p_kept, 0, p_objects).size());
	return chosen(p_kept, p_from, p_to);
}

TEST_CASE("[SceneCull] Kept objects are passed over, all others are visited once and in order") {
	KeptCullBlocks kept;
	kept.make_room(200);
	CHECK(visited(kept, 200, 0, 200, KeptCullBlocks::SKIP_SETTLED).size() == 200);
	for (uint64_t i = 0; i < 200; i++) {
		if (i != 0 && i != 63 && i != 130 && i != 199) {
			kept.learn(i, true, true, true);
		}
	}
	const LocalVector<uint64_t> left = visited(kept, 200, 0, 200, KeptCullBlocks::SKIP_SETTLED);
	REQUIRE(left.size() == 4);
	CHECK(left[0] == 0);
	CHECK(left[1] == 63);
	CHECK(left[2] == 130);
	CHECK(left[3] == 199);
	CHECK(visited(kept, 200, 0, 200, KeptCullBlocks::SKIP_NONE).size() == 200);
	CHECK(visited(kept, 200, 64, 128, KeptCullBlocks::SKIP_SETTLED).is_empty());
	CHECK(visited(kept, 200, 128, 192, KeptCullBlocks::SKIP_SETTLED).size() == 1);
}

TEST_CASE("[SceneCull] A drawn sun shadow still visits every kept object that casts") {
	KeptCullBlocks kept;
	kept.make_room(4);
	kept.learn(0, true, true, true);
	kept.learn(1, true, true, false);
	kept.learn(2, true, false, true);
	kept.learn(3, true, false, false);
	const LocalVector<uint64_t> cached = visited(kept, 4, 0, 4, KeptCullBlocks::SKIP_SETTLED);
	REQUIRE(cached.size() == 1);
	CHECK(cached[0] == 1);
	const LocalVector<uint64_t> drawn = visited(kept, 4, 0, 4, KeptCullBlocks::SKIP_NEVER_CASTS);
	REQUIRE(drawn.size() == 2);
	CHECK(drawn[0] == 0);
	CHECK(drawn[1] == 1);
}

TEST_CASE("[SceneCull] A changed kept object is visited again and room for more objects keeps the marks") {
	KeptCullBlocks kept;
	kept.make_room(64);
	for (uint64_t i = 0; i < 64; i++) {
		kept.learn(i, true, false, true);
	}
	kept.make_room(65);
	kept.forget(17);
	for (KeptCullBlocks::Skip skip : { KeptCullBlocks::SKIP_SETTLED, KeptCullBlocks::SKIP_NEVER_CASTS }) {
		const LocalVector<uint64_t> left = visited(kept, 65, 0, 65, skip);
		REQUIRE(left.size() == 2);
		CHECK(left[0] == 17);
		CHECK(left[1] == 64);
	}
}

TEST_CASE("[SceneCull] A group outside the camera and the drawn sun parts is passed over as a whole") {
	KeptCullBlocks kept;
	kept.make_room(192);
	const auto place = [&kept](uint64_t p_index, real_t p_x) {
		const real_t bounds[6] = { p_x, 0.0, 0.0, p_x + 1.0, 1.0, 1.0 };
		kept.take_bounds(p_index, bounds);
	};
	for (uint64_t i = 0; i < 192; i++) {
		place(i, real_t(i / 64) * 100.0);
		kept.learn(i, false, i % 2 == 0, i != 70);
	}
	const auto beyond = [](real_t p_from, real_t p_to) {
		return [p_from, p_to](const real_t p_bounds[6]) { return p_bounds[3] < p_from || p_bounds[0] > p_to; };
	};
	const auto always = [](const real_t p_bounds[6]) { return true; };

	CHECK(kept.choose(192, KeptCullBlocks::SKIP_SETTLED, false, beyond(0.0, 10.0), always) == 65);
	CHECK(kept.next_chosen(64, 192) == 70);
	CHECK(kept.next_chosen(71, 192) == 192);
	CHECK(kept.choose(192, KeptCullBlocks::SKIP_NEVER_CASTS, false, always, beyond(200.0, 201.0)) == 33);
	CHECK(kept.next_chosen(0, 192) == 70);
	CHECK(kept.next_chosen(71, 192) == 128);
	CHECK(kept.choose(192, KeptCullBlocks::SKIP_NEVER_CASTS, false, always, never) == 96);
	CHECK(kept.choose(192, KeptCullBlocks::SKIP_NONE, false, always, always) == 192);

	place(130, 5.0);
	CHECK(kept.choose(192, KeptCullBlocks::SKIP_SETTLED, false, beyond(0.0, 10.0), always) == 64 + 1 + 64);
	place(130, 200.0);
	const auto bounds_of = [](uint64_t p_index) {
		static real_t bounds[6] = {};
		bounds[0] = real_t(p_index / 64) * 100.0;
		bounds[3] = bounds[0] + 1.0;
		return (const real_t *)bounds;
	};
	kept.tighten(192, 64, bounds_of);
	CHECK(kept.choose(192, KeptCullBlocks::SKIP_SETTLED, false, beyond(0.0, 10.0), always) == 64 + 1 + 1);
	CHECK(kept.next_chosen(71, 192) == 130);
}

TEST_CASE("[SceneCull] Groups that grow in every frame do not keep others from getting a tight box") {
	KeptCullBlocks kept;
	kept.make_room(256);
	const auto place = [&kept](uint64_t p_index, real_t p_x) {
		const real_t bounds[6] = { p_x, 0.0, 0.0, p_x + 1.0, 1.0, 1.0 };
		kept.take_bounds(p_index, bounds);
	};
	const auto bounds_of = [](uint64_t p_index) {
		static real_t bounds[6] = { 0.0, 0.0, 0.0, 1.0, 1.0, 1.0 };
		return (const real_t *)bounds;
	};
	for (uint64_t i = 0; i < 256; i++) {
		place(i, 500.0);
	}
	for (int frame = 1; frame <= 4; frame++) {
		for (uint64_t i = 128; i < 256; i += 64) {
			place(i, 500.0 + frame);
		}
		kept.tighten(256, 1, bounds_of);
	}
	for (uint32_t i = 0; i < 4; i++) {
		CHECK(kept.boxes[i].bounds[3] <= (i < 2 ? 1.0 : 505.0));
	}
}

TEST_CASE("[SceneCull] A group with bounds that have no end is never outside") {
	KeptCullBlocks kept;
	kept.make_room(64);
	const real_t good[6] = { 5.0, 5.0, 5.0, 6.0, 6.0, 6.0 };
	const real_t bad[6] = { 5.0, real_t(NAN), 5.0, 6.0, 6.0, 6.0 };
	kept.take_bounds(0, good);
	CHECK(kept.boxes[0].bounds[0] == 5.0);
	CHECK(kept.boxes[0].bounds[3] == 6.0);
	kept.take_bounds(1, bad);
	for (int i = 0; i < 3; i++) {
		CHECK(kept.boxes[0].bounds[i] == -KeptCullBlocks::NO_END);
		CHECK(kept.boxes[0].bounds[i + 3] == KeptCullBlocks::NO_END);
	}
}

TEST_CASE("[SceneCull] The parts for several threads cover every group once and share the work") {
	KeptCullBlocks kept;
	kept.make_room(1000);
	for (uint64_t i = 0; i < 640; i++) {
		kept.learn(i, true, true, true);
	}
	LocalVector<uint32_t> starts;
	for (uint32_t parts : { 1u, 2u, 3u, 8u, 40u }) {
		const uint64_t count = kept.choose(1000, KeptCullBlocks::SKIP_SETTLED, true, never, never);
		CHECK(count == 360);
		kept.split_chosen(1000, count, parts, starts);
		REQUIRE(starts.size() == parts + 1);
		CHECK(starts[0] == 0);
		CHECK(starts[parts] == 1000);
		uint64_t sum = 0;
		uint64_t most = 0;
		for (uint32_t i = 0; i < parts; i++) {
			CHECK(starts[i] <= starts[i + 1]);
			CHECK((starts[i] % KeptCullBlocks::BLOCK_SIZE == 0 || starts[i] == 1000));
			const uint64_t in_part = chosen(kept, starts[i], starts[i + 1]).size();
			sum += in_part;
			most = MAX(most, in_part);
		}
		CHECK(sum == 360);
		CHECK(most <= 360 / parts + KeptCullBlocks::BLOCK_SIZE);
	}
}

} // namespace TestKeptCullBlocks
