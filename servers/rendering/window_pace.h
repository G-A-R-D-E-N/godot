/**************************************************************************/
/*  window_pace.h                                                         */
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

#include "core/math/math_funcs.h"
#include "core/typedefs.h"

class FrameQueueLength {
	static constexpr uint32_t SETTLE_FRAMES = 64;
	static constexpr uint32_t TRY_AGAIN_FRAMES = 1024;
	static constexpr double MOST_SLOWDOWN = 1.5;

	double last = 0.0;
	double period = 0.0;
	uint32_t length = 0;
	uint32_t unchanged = 0;

public:
	uint32_t choose(double p_now, uint32_t p_frame_count, double p_most_usec) {
		const double step = last > 0.0 ? p_now - last : 0.0;
		last = p_now;
		period = period > 0.0 ? Math::lerp(period, MIN(step, period * 2.0 + 100.0), 0.05) : step;
		if (p_most_usec <= 0.0 || length == 0) {
			length = p_frame_count;
			unchanged = 0;
			return length;
		}
		if (++unchanged < SETTLE_FRAMES) {
			return length;
		}
		const double longer = period * length;
		if (length > 2 && period * (length - 1) > p_most_usec) {
			length--;
			unchanged = 0;
		} else if (length < p_frame_count && (longer <= p_most_usec * 0.95 || (unchanged >= TRY_AGAIN_FRAMES && longer <= p_most_usec * MOST_SLOWDOWN))) {
			length++;
			unchanged = 0;
		}
		return length;
	}
};

class WindowPace {
	static constexpr double EARLY_USEC = 200.0;
	static constexpr double LONGEST_USEC = 50000.0;

	double refresh_start = 0.0;
	double refresh_period = 0.0;
	double last_asked = 0.0;
	double frame_period = 0.0;
	double latency = 0.0;
	double latency_spread = 0.0;
	double served = 0.0;
	double last_taken = 0.0;

	bool _may_be_shown(double p_ready) const {
		const double margin = latency_spread * 2.0 + EARLY_USEC * 0.5;
		return get_next_refresh(p_ready + frame_period + margin) > get_next_refresh(p_ready - margin) + refresh_period * 0.5;
	}

	bool _is_the_one(double p_ready) {
		const double ready = p_ready + latency_spread * 2.0 + EARLY_USEC;
		const double reaches = get_next_refresh(ready);
		if (served > reaches + refresh_period * 1.5) {
			served = reaches - refresh_period;
		}
		if (get_next_refresh(ready + frame_period) < reaches + refresh_period * 0.5) {
			return reaches > served + refresh_period * 1.5;
		}
		if (reaches < served + refresh_period * 0.5) {
			return false;
		}
		served = reaches;
		return true;
	}

public:
	enum Mode {
		MODE_ALL,
		MODE_MAY_BE_SHOWN,
		MODE_ONE_PER_REFRESH,
	};

	void set_refresh(double p_start_usec, double p_period_usec) {
		refresh_start = p_start_usec;
		refresh_period = p_period_usec;
	}

	bool has_refresh() const { return refresh_period > 0.0; }
	double get_refresh_period() const { return refresh_period; }
	double get_next_refresh(double p_time) const { return refresh_start + Math::ceil((p_time - refresh_start) / refresh_period) * refresh_period; }
	double get_latency() const { return latency; }

	bool takes_frame(double p_now, Mode p_mode) {
		const double step = last_asked > 0.0 ? MIN(p_now - last_asked, LONGEST_USEC) : 0.0;
		last_asked = p_now;
		frame_period = frame_period > 0.0 ? Math::lerp(frame_period, MIN(step, frame_period * 2.0 + 100.0), 0.1) : step;
		const bool takes = p_mode == MODE_ALL || !has_refresh() || frame_period <= 0.0 || p_now - last_taken > refresh_period * 1.5 || (p_mode == MODE_ONE_PER_REFRESH ? _is_the_one(p_now + latency) : _may_be_shown(p_now + latency));
		if (takes) {
			last_taken = p_now;
		}
		return takes;
	}

	void frame_was_ready(double p_asked, double p_seen, bool p_waited) {
		const double took = p_seen - p_asked;
		if (took < 0.0 || took >= LONGEST_USEC || (!p_waited && latency > 0.0 && took >= latency)) {
			return;
		}
		if (latency <= 0.0) {
			latency = took;
			return;
		}
		const double part = MIN(took, latency + 2000.0) - latency;
		latency_spread += 0.05 * (Math::abs(part) - latency_spread);
		latency += 0.05 * part;
	}
};
