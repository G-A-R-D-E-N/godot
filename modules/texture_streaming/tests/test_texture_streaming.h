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

} // namespace TestTextureStreaming
