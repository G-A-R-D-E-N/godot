/**************************************************************************/
/*  pipeline_cache_check_gate.h                                           */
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

#include <atomic>
#include <cstdint>

// Lets at most one caller through per interval. Pipeline creation uses it so the
// driver is not asked for the full pipeline cache size (under the device lock)
// after every single pipeline while many compile at once.
class PipelineCacheCheckGate {
	std::atomic<uint64_t> next_check_msec = { 0 };
	std::atomic<bool> pending = { false };

public:
	// An interval of 0 lets every call through.
	bool try_pass(uint64_t p_now_msec, uint64_t p_interval_msec) {
		if (p_interval_msec == 0) {
			return true;
		}
		uint64_t next = next_check_msec.load();
		if (p_now_msec < next || !next_check_msec.compare_exchange_strong(next, p_now_msec + p_interval_msec)) {
			pending = true;
			return false;
		}
		pending = false;
		return true;
	}

	// True if a caller was turned away since the last one that passed.
	bool is_pending() const { return pending; }
};
