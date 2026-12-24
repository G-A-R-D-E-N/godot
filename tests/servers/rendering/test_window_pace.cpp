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

static Shown play(double p_frame_usec, double p_card_usec, double p_refresh_usec, uint32_t p_per_refresh) {
	WindowPace pace;
	pace.set_refresh(1234.0, p_refresh_usec);
	Shown shown;
	double refresh = pace.get_next_refresh(200000.0);
	double newest = -1.0;
	double last = -1.0;
	for (double now = 1.0; now < 2000000.0; now += p_frame_usec) {
		const bool taken = pace.takes_frame(now, p_per_refresh);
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
		CHECK(pace.takes_frame(i * 1500.0, 1));
	}
	const Shown all = play(1500.0, 2500.0, 6100.0, 0);
	CHECK(all.handed_over == all.drawn);
}

TEST_CASE("[WindowPace] One new frame for each refresh, the newest that can be ready") {
	const double refresh = 6100.0;
	const Shown all = play(1500.0, 2500.0, refresh, 0);
	const Shown one = play(1500.0, 2500.0, refresh, 1);
	CHECK(one.drawn == all.drawn);
	CHECK(one.repeated == 0);
	CHECK(Math::abs(one.handed_over - one.refreshes) <= 2);
	CHECK(one.age < all.age + 600.0);
}

TEST_CASE("[WindowPace] Two frames for each refresh") {
	const Shown two = play(1500.0, 2500.0, 6100.0, 2);
	CHECK(two.repeated == 0);
	CHECK(Math::abs(two.handed_over - two.refreshes * 2) <= 4);
}

TEST_CASE("[WindowPace] Slow frames are all taken") {
	const Shown slow = play(9000.0, 7000.0, 6100.0, 1);
	CHECK(slow.handed_over == slow.drawn);
}

TEST_CASE("[WindowPace] A frame that comes late does not leave out the ones after it") {
	WindowPace pace;
	pace.set_refresh(0.0, 6100.0);
	double now = 1.0;
	for (int i = 0; i < 200; i++) {
		now += 1500.0;
		pace.takes_frame(now, 1);
		pace.frame_was_ready(now, now + 2500.0, true);
	}
	now += 20000.0;
	bool taken = false;
	for (int i = 0; i < 3 && !taken; i++) {
		taken = pace.takes_frame(now, 1);
		now += 1500.0;
	}
	CHECK(taken);
}

} // namespace TestWindowPace
