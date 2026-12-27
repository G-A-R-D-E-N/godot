/**************************************************************************/
/*  test_texture_streaming.h                                              */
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

#include "../texture_streaming.h"

#include "tests/test_macros.h"

namespace TestTextureStreaming {

TEST_CASE("[TextureStreaming] Textures in view keep one rank, longer unseen ones give up sharpness first") {
	CHECK(TextureStreaming::rank_unseen(0) == TextureStreaming::rank_unseen(TextureStreaming::IN_VIEW_MSEC - 1));
	CHECK(TextureStreaming::rank_unseen(0) < TextureStreaming::rank_unseen(TextureStreaming::IN_VIEW_MSEC));
	CHECK(TextureStreaming::rank_unseen(1000) < TextureStreaming::rank_unseen(8000));
	CHECK(TextureStreaming::rank_unseen(8000) == TextureStreaming::rank_unseen(9000));
}

TEST_CASE("[TextureStreaming] Only textures in view get finer when unseen ones are held") {
	const uint64_t unseen = TextureStreaming::IN_VIEW_MSEC;
	CHECK(TextureStreaming::start_level(0, 3, unseen, false) == 0);
	CHECK(TextureStreaming::start_level(0, 3, unseen, true) == 3);
	CHECK(TextureStreaming::start_level(0, 3, unseen - 1, true) == 0);
	CHECK(TextureStreaming::start_level(3, 1, unseen, true) == 1);
	CHECK(TextureStreaming::start_level(3, 1, 0, true) == 1);
}

TEST_CASE("[TextureStreaming] A texture changes its level only when it is past the border by the hysteresis") {
	const int not_loaded = 255;
	for (const float level : { -1.5f, 0.0f, 0.9f, 1.0f, 2.99f }) {
		CHECK(TextureStreaming::wanted_level(level, 0, 0.0f) == int(Math::floor(level)));
		CHECK(TextureStreaming::wanted_level(level, not_loaded, 0.0f) == int(Math::floor(level)));
	}

	CHECK(TextureStreaming::wanted_level(1.9f, 2, 0.25f) == 2);
	CHECK(TextureStreaming::wanted_level(1.9f, not_loaded, 0.25f) == 2);
	CHECK(TextureStreaming::wanted_level(1.7f, 2, 0.25f) == 1);
	CHECK(TextureStreaming::wanted_level(1.9f, 1, 0.25f) == 1);
	CHECK(TextureStreaming::wanted_level(2.1f, 1, 0.25f) == 1);
	CHECK(TextureStreaming::wanted_level(2.3f, 1, 0.25f) == 2);
	CHECK(TextureStreaming::wanted_level(0.2f, 3, 0.25f) == 0);
}

TEST_CASE("[TextureStreaming] The longest unseen texture gives up its sharpness first, then the one that frees most") {
	TextureStreaming::UnseenTexture old_small;
	old_small.rank = TextureStreaming::rank_unseen(16000);
	old_small.saved_bytes = 1000;
	TextureStreaming::UnseenTexture recent_small;
	recent_small.rank = TextureStreaming::rank_unseen(1000);
	recent_small.saved_bytes = 1000;
	TextureStreaming::UnseenTexture recent_large = recent_small;
	recent_large.saved_bytes = 5000;
	TextureStreaming::UnseenTexture recent_large_later = recent_large;
	recent_large_later.index = 1;

	CHECK(old_small < recent_large);
	CHECK_FALSE(recent_large < old_small);
	CHECK(recent_large < recent_small);
	CHECK(recent_large < recent_large_later);
	CHECK_FALSE(recent_large < recent_large);
}

TEST_CASE("[TextureStreaming] The swap history knows repeated swaps and textures that come back finer") {
	TextureStreaming::SwapHistory history;
	CHECK(history.record(3, 1000) == 0);
	CHECK(history.record(3, 1030) == 0);
	CHECK_FALSE(history.was_coarsened(1030));

	CHECK(history.record(1, 2000) == -2);
	CHECK_FALSE(history.was_coarsened(2000));
	CHECK_FALSE(history.swapped_again(2000));

	CHECK(history.record(2, 5000) == 1);
	CHECK(history.swapped_again(5000));
	CHECK(history.record(1, 6000) == -1);
	CHECK(history.was_coarsened(6000));

	const uint64_t window = TextureStreaming::SwapHistory::WINDOW_MSEC;
	CHECK(history.was_coarsened(5000 + window - 1));
	CHECK_FALSE(history.was_coarsened(5000 + window));
	CHECK_FALSE(history.swapped_again(5000 + window));
}

TEST_CASE("[TextureStreaming] A texture that just got finer keeps its level for the set time") {
	TextureStreaming::SwapHistory history;
	history.record(4, 1000);
	CHECK_FALSE(history.got_finer_within(4000, 1000));

	history.record(1, 2000);
	CHECK(history.got_finer_within(4000, 2000));
	CHECK(history.got_finer_within(4000, 5999));
	CHECK_FALSE(history.got_finer_within(4000, 6000));
	CHECK_FALSE(history.got_finer_within(0, 2000));

	history.record(4, 7000);
	CHECK_FALSE(history.got_finer_within(4000, 7000));
}

TEST_CASE("[TextureStreaming] Cut outs in view keep the level they ask for and are sharpened first") {
	CHECK_FALSE(TextureStreaming::coarsens_later(0, 2, 2, 0));
	CHECK(TextureStreaming::coarsens_later(1, 2, 2, 0));
	CHECK(TextureStreaming::coarsens_later(1, 3, 2, 0));
	CHECK_FALSE(TextureStreaming::coarsens_later(1, 1, 2, 0));
	CHECK_FALSE(TextureStreaming::coarsens_later(1, 2, 2, TextureStreaming::IN_VIEW_MSEC));

	const uint64_t unseen = 5000;
	for (bool frees_first : { false, true }) {
		const uint32_t cut_out = TextureStreaming::rank_reload(3, 2, 0, frees_first, 0, true);
		CHECK(cut_out > TextureStreaming::rank_reload(4, 0, 0, frees_first));
		CHECK(cut_out > TextureStreaming::rank_reload(0, 4, unseen, frees_first));
		CHECK(TextureStreaming::rank_reload(3, 2, unseen, frees_first, 0, true) == TextureStreaming::rank_reload(3, 2, unseen, frees_first));
		CHECK(TextureStreaming::rank_reload(2, 3, 0, frees_first, 0, true) == TextureStreaming::rank_reload(2, 3, 0, frees_first));
	}
}

TEST_CASE("[TextureStreaming] Only textures of enough materials keep their level, and none do without a limit") {
	CHECK_FALSE(TextureStreaming::keeps_level(100000, 0));
	CHECK_FALSE(TextureStreaming::keeps_level(499, 500));
	CHECK(TextureStreaming::keeps_level(500, 500));
}

TEST_CASE("[TextureStreaming] Textures that free the most memory are reduced first when their size is given") {
	const uint64_t kib = 1024;
	const uint64_t unseen = 5000;
	CHECK(TextureStreaming::rank_reload(0, 4, unseen, true) > TextureStreaming::rank_reload(0, 1, unseen, true));
	CHECK(TextureStreaming::rank_reload(0, 1, unseen, true, 4096 * kib) > TextureStreaming::rank_reload(0, 4, unseen, true, 40 * kib));
	CHECK(TextureStreaming::rank_reload(0, 4, unseen, true, 40 * kib) > TextureStreaming::rank_reload(0, 4, 0, true, 4096 * kib));

	CHECK(TextureStreaming::rank_reload(4, 3, unseen, false) > TextureStreaming::rank_reload(0, 4, unseen, false, UINT64_MAX));
	CHECK(TextureStreaming::rank_reload(0, 4, 0, true, 1) > TextureStreaming::rank_reload(4, 0, 0, true));
	CHECK(TextureStreaming::rank_reload(4, 0, 0, false, 4096 * kib) == TextureStreaming::rank_reload(4, 0, 0, false));
}

TEST_CASE("[TextureStreaming] The budget follows the free memory of the card") {
	TextureStreaming::BudgetRoom room;
	room.least_mb = 256;
	room.usual_mb = 512;
	room.most_mb = 4096;
	room.keep_free_mb = 1024;

	SUBCASE("A card with just enough memory stays at the usual budget") {
		room.card_mb = 5600;
		room.used_mb = 4900;
		room.textures_mb = 500;
		CHECK(TextureStreaming::budget_for_room(room, 0) == 512);
		CHECK(TextureStreaming::budget_for_room(room, 512) == 512);
	}
	SUBCASE("A driver that reports nothing changes nothing") {
		CHECK(TextureStreaming::budget_for_room(room, 0) == 512);
		CHECK(TextureStreaming::budget_for_room(room, 2000) == 512);
	}
	SUBCASE("A card with too little memory gets what fits, never less than the least") {
		room.card_mb = 3700;
		room.used_mb = 3800;
		room.textures_mb = 500;
		CHECK(TextureStreaming::budget_for_room(room, 0) == 400);
		room.used_mb = 3700;
		room.textures_mb = 400;
		CHECK(TextureStreaming::budget_for_room(room, 400) == 400);
		room.used_mb = 5000;
		CHECK(TextureStreaming::budget_for_room(room, 400) == 256);
		room.used_mb = 3000;
		room.textures_mb = 256;
		CHECK(TextureStreaming::budget_for_room(room, 256) == 512);
	}
	SUBCASE("A large card rises step by step up to the limit and stays there") {
		room.card_mb = 31000;
		uint64_t budget = 512;
		int steps = 0;
		while (budget < 4096 && steps < 100) {
			const uint64_t before = budget;
			room.used_mb = 4500 + budget;
			room.textures_mb = budget;
			budget = TextureStreaming::budget_for_room(room, budget);
			CHECK(budget > before);
			CHECK(budget <= before + TextureStreaming::BUDGET_RISE_MB);
			steps++;
		}
		CHECK(steps == 14);
		CHECK(TextureStreaming::budget_for_room(room, 4096) == 4096);
	}
	SUBCASE("The textures count as room, whatever they hold now") {
		room.card_mb = 8000;
		room.used_mb = 6000;
		room.textures_mb = 1000;
		CHECK(TextureStreaming::budget_for_room(room, 1976) == 1976);
		room.used_mb = 7000;
		room.textures_mb = 2000;
		CHECK(TextureStreaming::budget_for_room(room, 1976) == 1976);
	}
	SUBCASE("When something else needs memory the budget falls at once, small changes are ignored") {
		room.card_mb = 8000;
		room.used_mb = 7050;
		room.textures_mb = 2000;
		CHECK(TextureStreaming::budget_for_room(room, 1976) == 1976);
		room.used_mb = 7500;
		CHECK(TextureStreaming::budget_for_room(room, 1976) == 1476);
		room.used_mb = 9500;
		CHECK(TextureStreaming::budget_for_room(room, 1976) == 500);
	}
}

TEST_CASE("[TextureStreaming] A texture that the budget made coarser waits before it gets finer by one level") {
	const uint64_t in_view = TextureStreaming::IN_VIEW_MSEC - 1;
	CHECK(TextureStreaming::starts_hold(1, 2, 1, in_view));
	CHECK_FALSE_MESSAGE(TextureStreaming::starts_hold(2, 2, 1, in_view), "A level that stays the same does not start a new wait.");
	CHECK_FALSE_MESSAGE(TextureStreaming::starts_hold(1, 2, 2, in_view), "A level that is only as coarse as wanted does not wait.");
	CHECK_FALSE_MESSAGE(TextureStreaming::starts_hold(1, 2, 1, TextureStreaming::IN_VIEW_MSEC), "A texture out of view does not wait.");
	CHECK_FALSE_MESSAGE(TextureStreaming::starts_hold(255, 2, 1, in_view), "The first level of a texture does not start a wait.");

	CHECK(TextureStreaming::held_level(1, 2, true) == 2);
	CHECK(TextureStreaming::held_level(1, 2, false) == 1);
	CHECK_MESSAGE(TextureStreaming::held_level(0, 2, true) == 0, "A texture that is wanted two levels finer does not wait.");
	CHECK(TextureStreaming::held_level(2, 2, true) == 2);
	CHECK(TextureStreaming::held_level(3, 2, true) == 3);
}

TEST_CASE("[TextureStreaming] The texture that loses the least visible detail is made coarser first") {
	CHECK_MESSAGE(TextureStreaming::visible_loss(1.9f, 1) == 0.0f, "A level that is finer than needed loses nothing.");
	CHECK(TextureStreaming::visible_loss(1.75f, 2) == doctest::Approx(0.25f));
	CHECK_MESSAGE(TextureStreaming::visible_loss(-1.0f, 1) == doctest::Approx(2.0f), "A surface so close that its finest level is stretched loses more.");

	const uint32_t hardly = TextureStreaming::rank_loss(1.9f, 2, false);
	const uint32_t half = TextureStreaming::rank_loss(1.5f, 2, false);
	const uint32_t whole = TextureStreaming::rank_loss(1.0f, 2, false);
	const uint32_t close = TextureStreaming::rank_loss(-2.0f, 1, false);
	CHECK(hardly == 0);
	CHECK(hardly < half);
	CHECK(half < whole);
	CHECK(whole < close);
	CHECK_MESSAGE(TextureStreaming::rank_loss(1.5f, 2, true) < half, "A texture that is that coarse already is taken again before another one changes.");
	CHECK_MESSAGE(TextureStreaming::rank_loss(1.0f, 3, false) > whole, "No texture loses a second level while others lose none.");
	CHECK(TextureStreaming::rank_loss(5.0f, 2, true) == 0);
}

TEST_CASE("[TextureStreaming] Textures get finer only as far as others gave their memory back") {
	const auto order = [](std::initializer_list<int64_t> p_bytes, uint64_t p_memory, uint64_t p_most) {
		LocalVector<TextureStreaming::ReloadRequest> requests;
		for (int64_t bytes : p_bytes) {
			TextureStreaming::ReloadRequest request;
			request.state = RID::from_uint64(requests.size() + 1);
			request.bytes = bytes;
			requests.push_back(request);
		}
		TextureStreaming::keep_within_budget(requests, p_memory, p_most);
		Vector<int64_t> result;
		for (const TextureStreaming::ReloadRequest &request : requests) {
			result.push_back(request.bytes);
		}
		return result;
	};
	CHECK_MESSAGE(order({ 40, 30, -10, -50 }, 0, 100) == Vector<int64_t>({ 40, 30, -50, -10 }), "With room for all of them the order of the finer ones stays, and the largest one is reduced first.");
	CHECK(order({ 40, 30, -10, -50 }, 100, 100) == Vector<int64_t>({ -50, 40, -10, 30 }));
	CHECK(order({ 40, 30, -10, -50 }, 50, 100) == Vector<int64_t>({ 40, -50, 30, -10 }));
	CHECK_MESSAGE(order({ 40, 30, -10 }, 200, 100) == Vector<int64_t>({ -10, 40, 30 }), "Nothing is left out when there is nothing more to reduce.");
	CHECK(order({}, 200, 100).is_empty());
}

} // namespace TestTextureStreaming
