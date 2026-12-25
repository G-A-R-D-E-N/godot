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

} // namespace TestWindowPace
