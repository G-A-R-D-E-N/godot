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

	double _next_slot(double p_time, double p_slot) const {
		return refresh_start + Math::ceil((p_time - refresh_start) / p_slot) * p_slot;
	}

public:
	void set_refresh(double p_start_usec, double p_period_usec) {
		refresh_start = p_start_usec;
		refresh_period = p_period_usec;
	}

	bool has_refresh() const { return refresh_period > 0.0; }
	double get_refresh_period() const { return refresh_period; }
	double get_next_refresh(double p_time) const { return _next_slot(p_time, refresh_period); }
	double get_latency() const { return latency; }

	bool takes_frame(double p_now, uint32_t p_per_refresh) {
		const double step = last_asked > 0.0 ? MIN(p_now - last_asked, LONGEST_USEC) : 0.0;
		last_asked = p_now;
		frame_period = frame_period > 0.0 ? Math::lerp(frame_period, MIN(step, frame_period * 2.0 + 100.0), 0.1) : step;
		if (p_per_refresh == 0 || !has_refresh() || frame_period <= 0.0) {
			return true;
		}
		const double slot = refresh_period / p_per_refresh;
		const double ready = p_now + latency + latency_spread * 2.0 + EARLY_USEC;
		const double reaches = _next_slot(ready, slot);
		if (_next_slot(ready + frame_period, slot) < reaches + slot * 0.5) {
			return reaches > served + slot * 1.5;
		}
		if (reaches < served + slot * 0.5) {
			return false;
		}
		served = reaches;
		return true;
	}

	void frame_was_ready(double p_asked, double p_seen, bool p_waited) {
		const double took = p_seen - p_asked;
		if (took < 0.0 || (!p_waited && latency > 0.0 && took >= latency)) {
			return;
		}
		if (latency <= 0.0) {
			latency = MIN(took, LONGEST_USEC);
			return;
		}
		const double part = MIN(took, latency + 2000.0) - latency;
		latency_spread += 0.05 * (Math::abs(part) - latency_spread);
		latency += 0.05 * part;
	}
};
