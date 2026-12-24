/**************************************************************************/
/*  test_fitted_uma_sizes.cpp                                             */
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

TEST_FORCE_LINK(test_fitted_uma_sizes)

#include "servers/rendering/multi_uma_buffer.h"

namespace TestFittedUmaSizes {

static uint32_t take(FittedUmaSizes &p_fitted, uint32_t p_size, uint64_t p_frame) {
	bool create = false;
	return p_fitted.take(p_size, p_frame, create);
}

static uint64_t total(const FittedUmaSizes &p_fitted) {
	uint64_t sum = 0;
	for (uint32_t size : p_fitted.sizes) {
		sum += size;
	}
	return sum;
}

TEST_CASE("[FittedUmaSizes] Sizes are rounded up in small steps") {
	CHECK(FittedUmaSizes::round_up(1, 4096) == 4096);
	CHECK(FittedUmaSizes::round_up(4096, 4096) == 4096);
	CHECK(FittedUmaSizes::round_up(4097, 4096) == 4608);
	CHECK(FittedUmaSizes::round_up(152116, 4096) == 163840);
	for (uint32_t elements = 1; elements < 300000; elements += 37) {
		const uint32_t places = FittedUmaSizes::round_up(elements, 4096);
		CHECK_MESSAGE(places >= elements, "A list always has room for all of its elements.");
		CHECK_MESSAGE(places <= MAX(4096u, elements + elements / 8 + 1), "At most an eighth is unused.");
		CHECK_MESSAGE(FittedUmaSizes::round_up(places, 4096) == places, "A rounded size stays the same.");
	}
}

TEST_CASE("[FittedUmaSizes] A buffer is used once per frame and always large enough") {
	FittedUmaSizes fitted;
	uint32_t seed = 12345;
	for (uint64_t frame = 0; frame < 2000; frame++) {
		LocalVector<uint32_t> taken;
		seed = seed * 1664525 + 1013904223;
		const uint32_t lists = 1 + (seed >> 16) % 6;
		for (uint32_t i = 0; i < lists; i++) {
			seed = seed * 1664525 + 1013904223;
			const uint32_t size = FittedUmaSizes::round_up((seed >> 8) % ((seed & 64) ? 160000 : 6000), 4096);
			const uint32_t slot = take(fitted, size, frame);
			CHECK(fitted.sizes[slot] >= size);
			CHECK(!taken.has(slot));
			taken.push_back(slot);
		}
	}
}

TEST_CASE("[FittedUmaSizes] Short lists do not take the room of the longest one") {
	FittedUmaSizes fitted;
	const uint32_t longest = FittedUmaSizes::round_up(152116, 4096);
	for (uint64_t frame = 0; frame < 100; frame++) {
		const uint32_t lamps = frame % 5;
		for (uint32_t i = 0; i < lamps; i++) {
			take(fitted, FittedUmaSizes::round_up(900 + i * 700, 4096), frame);
		}
		take(fitted, frame % 7 == 0 ? longest : 4096, frame);
	}
	CHECK(total(fitted) <= longest + 5 * 4096);
}

TEST_CASE("[FittedUmaSizes] A list that grows step by step keeps one buffer") {
	FittedUmaSizes fitted;
	uint64_t frame = 0;
	for (uint32_t elements = 1000; elements <= 160000; elements += 100) {
		take(fitted, FittedUmaSizes::round_up(elements, 4096), frame);
		frame++;
	}
	CHECK(fitted.sizes.size() == 1);
	CHECK(fitted.sizes[0] == FittedUmaSizes::round_up(160000, 4096));
}

TEST_CASE("[FittedUmaSizes] A buffer is only created when none of the free ones fits") {
	FittedUmaSizes fitted;
	bool create = false;
	CHECK(fitted.take(16384, 1, create) == 0);
	CHECK(create);
	CHECK(fitted.take(8192, 2, create) == 0);
	CHECK_FALSE(create);
	CHECK(fitted.take(8192, 2, create) == 1);
	CHECK(create);
	CHECK(fitted.take(20480, 3, create) == 0);
	CHECK(create);
	CHECK(fitted.sizes[0] == 20480);
	CHECK(fitted.take(4096, 3, create) == 1);
	CHECK_FALSE(create);
	CHECK(fitted.sizes.size() == 2);
}

TEST_CASE("[FittedUmaSizes] The list of sizes follows the number of buffers") {
	FittedUmaSizes fitted;
	fitted.match(2, 4096);
	CHECK(fitted.sizes.size() == 2);
	CHECK(fitted.find_fitting(4096, 0) == 0);
	fitted.used_frames[0] = 0;
	CHECK(fitted.find_fitting(4096, 0) == 1);
	CHECK(fitted.find_fitting(4097, 0) == FittedUmaSizes::NONE);
	CHECK(fitted.find_largest_too_small(4097, 0) == 1);
	fitted.match(0, 0);
	CHECK(fitted.sizes.is_empty());
	CHECK(fitted.find_largest_too_small(4097, 1) == FittedUmaSizes::NONE);
}

TEST_CASE("[FittedUmaSizes] A buffer with one copy rests until the GPU is done with it") {
	FittedUmaSizes fitted;
	fitted.frames_in_use = 3;
	HashMap<uint32_t, uint64_t> last_used;
	uint32_t seed = 54321;
	for (uint64_t frame = 3; frame < 2000; frame++) {
		seed = seed * 1664525 + 1013904223;
		const uint32_t lists = 1 + (seed >> 16) % 5;
		for (uint32_t i = 0; i < lists; i++) {
			seed = seed * 1664525 + 1013904223;
			const uint32_t size = FittedUmaSizes::round_up((seed >> 8) % ((seed & 64) ? 160000 : 6000), 4096);
			const uint32_t slot = take(fitted, size, frame);
			CHECK(fitted.sizes[slot] >= size);
			if (last_used.has(slot)) {
				CHECK(last_used[slot] + 3 <= frame);
			}
			last_used[slot] = frame;
		}
	}
}

TEST_CASE("[FittedUmaSizes] A long list that is rarely drawn costs one copy of it") {
	FittedUmaSizes fitted;
	fitted.frames_in_use = 3;
	const uint32_t longest = FittedUmaSizes::round_up(152116, 4096);
	for (uint64_t frame = 0; frame < 300; frame++) {
		take(fitted, 4096, frame);
		if (frame % 50 == 0) {
			take(fitted, longest, frame);
		}
	}
	CHECK(total(fitted) == longest + 3 * 4096);
}

} // namespace TestFittedUmaSizes
