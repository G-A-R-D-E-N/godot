/**************************************************************************/
/*  thread.h                                                              */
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

#include "core/error/error_list.h"

#include <cstdint>
#include <thread>

class Thread {
public:
	using Callback = void (*)(void *p_userdata);
	using ID = uint64_t;

	enum Priority {
		PRIORITY_LOW,
		PRIORITY_NORMAL,
		PRIORITY_HIGH,
	};

	struct Settings {
		Priority priority = PRIORITY_NORMAL;
	};

private:
	std::thread thread;

public:
	Thread() = default;
	~Thread() {
		if (thread.joinable()) {
			thread.join();
		}
	}

	Thread(const Thread &) = delete;
	Thread &operator=(const Thread &) = delete;

	ID start(Callback p_callback, void *p_user) {
		return start(p_callback, p_user, Settings{});
	}

	ID start(Callback p_callback, void *p_user, const Settings &p_settings) {
		(void)p_settings;
		if (thread.joinable()) {
			thread.join();
		}
		thread = std::thread(p_callback, p_user);
		return 1;
	}

	bool is_started() const { return thread.joinable(); }

	void wait_to_finish() {
		if (thread.joinable()) {
			thread.join();
		}
	}
};
