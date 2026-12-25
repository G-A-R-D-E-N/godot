/**************************************************************************/
/*  test_window_pace.cpp                                                  */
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

TEST_FORCE_LINK(test_window_pace)

#include "servers/rendering/window_pace.h"

namespace TestWindowPace {

struct Shown {
	int drawn = 0;
	int handed_over = 0;
	int refreshes = 0;
	int repeated = 0;
	double age = 0.0;
};

static Shown play(double p_frame_usec, double p_card_usec, double p_refresh_usec, WindowPace::Mode p_mode) {
	WindowPace pace;
	pace.set_refresh(1234.0, p_refresh_usec);
	Shown shown;
	double refresh = pace.get_next_refresh(200000.0);
	double newest = -1.0;
	double last = -1.0;
	for (double now = 1.0; now < 2000000.0; now += p_frame_usec) {
		const bool taken = pace.takes_frame(now, p_mode);
		const double ready = now + p_card_usec;
		pace.frame_was_ready(now, ready, true);
		while (ready > refresh) {
			shown.refreshes++;
			shown.repeated += newest == last;
			shown.age += refresh - newest;
			last = newest;
			refresh += p_refresh_usec;
		}
		if (now > 200000.0) {
			shown.drawn++;
			shown.handed_over += taken;
		}
		if (taken) {
			newest = now;
		}
	}
	shown.age /= shown.refreshes;
	return shown;
}

TEST_CASE("[WindowPace] Every frame is taken when it is off or the refresh is not known") {
	WindowPace pace;
	for (int i = 1; i < 50; i++) {
		CHECK(pace.takes_frame(i * 1500.0, WindowPace::MODE_ONE_PER_REFRESH));
	}
	const Shown all = play(1500.0, 2500.0, 6100.0, WindowPace::MODE_ALL);
	CHECK(all.handed_over == all.drawn);
}

TEST_CASE("[WindowPace] One new frame for each refresh, the newest that can be ready") {
	const double refresh = 6100.0;
	const Shown all = play(1500.0, 2500.0, refresh, WindowPace::MODE_ALL);
	const Shown one = play(1500.0, 2500.0, refresh, WindowPace::MODE_ONE_PER_REFRESH);
	CHECK(one.drawn == all.drawn);
	CHECK(one.repeated == 0);
	CHECK(Math::abs(one.handed_over - one.refreshes) <= 2);
	CHECK(one.age < all.age + 600.0);
}

TEST_CASE("[WindowPace] Frames that may be shown are never older than with all of them") {
	const Shown all = play(1500.0, 2500.0, 6100.0, WindowPace::MODE_ALL);
	const Shown some = play(1500.0, 2500.0, 6100.0, WindowPace::MODE_MAY_BE_SHOWN);
	CHECK(some.drawn == all.drawn);
	CHECK(some.handed_over < all.handed_over / 2);
	CHECK(some.repeated == 0);
	CHECK(Math::abs(some.age - all.age) < 0.5);
}

TEST_CASE("[WindowPace] Slow frames are all taken") {
	for (const WindowPace::Mode mode : { WindowPace::MODE_MAY_BE_SHOWN, WindowPace::MODE_ONE_PER_REFRESH }) {
		const Shown slow = play(9000.0, 7000.0, 6100.0, mode);
		CHECK(slow.handed_over == slow.drawn);
	}
}

TEST_CASE("[WindowPace] A frame that comes late does not leave out the ones after it") {
	WindowPace pace;
	pace.set_refresh(0.0, 6100.0);
	double now = 1.0;
	for (int i = 0; i < 200; i++) {
		now += 1500.0;
		pace.takes_frame(now, WindowPace::MODE_ONE_PER_REFRESH);
		pace.frame_was_ready(now, now + 2500.0, true);
	}
	now += 20000.0;
	CHECK(pace.takes_frame(now, WindowPace::MODE_ONE_PER_REFRESH));
}

TEST_CASE("[WindowPace] Slow first frames do not stop the hand-overs") {
	WindowPace pace;
	pace.set_refresh(700.0, 6100.0);
	double now = 1.0;
	double last_taken = 0.0;
	double longest = 0.0;
	for (int i = 0; i < 600; i++) {
		now += 1500.0;
		const double took = i < 4 ? 45000.0 : (i == 200 ? 90000.0 : 2500.0);
		if (pace.takes_frame(now, WindowPace::MODE_ONE_PER_REFRESH)) {
			longest = MAX(longest, now - last_taken);
			last_taken = now;
		}
		pace.frame_was_ready(now, now + took, i % 3 != 0);
	}
	CHECK(longest < 6100.0 * 2.0);
	CHECK(pace.get_latency() < 3000.0);
}

TEST_CASE("[WindowPace] The refresh may change while it runs") {
	WindowPace pace;
	double now = 1.0;
	for (const double period : { 6100.0, 16667.0, 4167.0 }) {
		pace.set_refresh(now - 300.0, period);
		int taken = 0;
		for (double end = now + period * 100.0; now < end; now += 1400.0) {
			taken += pace.takes_frame(now, WindowPace::MODE_ONE_PER_REFRESH);
			pace.frame_was_ready(now, now + 2600.0, true);
		}
		CHECK(taken >= 97);
		CHECK(taken <= 103);
	}
}

static uint32_t run_queue(FrameQueueLength &r_queue, double &r_now, int p_frames, double p_record_usec, double p_replay_usec, double p_card_usec, uint32_t p_frame_count, double p_most_usec, int p_slow_every = 0) {
	uint32_t length = p_frame_count;
	for (int i = 0; i < p_frames; i++) {
		length = r_queue.choose(r_now, p_frame_count, p_most_usec);
		const double together = p_record_usec + p_replay_usec + p_card_usec;
		r_now += MAX(MAX(p_record_usec, p_replay_usec), MAX(p_card_usec, together / length));
		if (p_slow_every > 0 && i % p_slow_every == p_slow_every - 1) {
			r_now += 20000.0;
		}
	}
	return length;
}

TEST_CASE("[FrameQueueLength] The queue gets shorter when frames take long") {
	struct Run {
		double card_usec;
		double most_usec;
		uint32_t frame_count;
		uint32_t length;
	};
	const Run runs[] = { { 16000.0, 0.0, 4, 4 }, { 2000.0, 8000.0, 4, 4 }, { 3300.0, 8000.0, 4, 3 }, { 5000.0, 8000.0, 4, 2 }, { 100000.0, 8000.0, 4, 2 }, { 100000.0, 8000.0, 2, 2 } };
	for (const Run &run : runs) {
		FrameQueueLength queue;
		double now = 1000.0;
		CHECK(run_queue(queue, now, 900, 500.0, 500.0, run.card_usec, run.frame_count, run.most_usec) == run.length);
	}
}

TEST_CASE("[FrameQueueLength] Single slow frames and pauses do not shorten the queue") {
	FrameQueueLength queue;
	double now = 1000.0;
	for (int i = 0; i < 40; i++) {
		CHECK(run_queue(queue, now, 50, 500.0, 500.0, 2000.0, 4, 8000.0, 50) == 4);
	}
	now += 5000000.0;
	CHECK(run_queue(queue, now, 10, 500.0, 500.0, 2000.0, 4, 8000.0) == 4);
}

TEST_CASE("[FrameQueueLength] A queue that got short during a slow time gets longer again") {
	FrameQueueLength queue;
	double now = 1000.0;
	CHECK(run_queue(queue, now, 900, 3000.0, 2500.0, 12000.0, 4, 8000.0) == 2);
	CHECK(run_queue(queue, now, 1400, 3000.0, 2500.0, 3200.0, 4, 8000.0) == 3);
}

} // namespace TestWindowPace
