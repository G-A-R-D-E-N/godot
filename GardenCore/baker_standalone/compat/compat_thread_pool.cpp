/**************************************************************************/
/*  compat_thread_pool.cpp                                                */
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

#include "core/object/worker_thread_pool.h"

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace {

thread_local int64_t tls_caller_group_id = WorkerThreadPool::INVALID_TASK_ID;

} // namespace

WorkerThreadPool *WorkerThreadPool::get_singleton() {
	static WorkerThreadPool instance;
	return &instance;
}

int WorkerThreadPool::get_thread_count() const {
	const unsigned int hw = std::thread::hardware_concurrency();
	return hw > 0 ? static_cast<int>(hw) : 1;
}

WorkerThreadPool::TaskID WorkerThreadPool::get_caller_task_id() const {
	return INVALID_TASK_ID;
}

WorkerThreadPool::GroupID WorkerThreadPool::get_caller_group_id() const {
	return tls_caller_group_id;
}

WorkerThreadPool::GroupID WorkerThreadPool::add_native_group_task(
		void (*p_func)(void *, uint32_t),
		void *p_userdata,
		int p_elements,
		int p_tasks,
		bool p_high_priority,
		const String &p_description) {
	(void)p_high_priority;
	(void)p_description;
	static std::atomic<GroupID> next_gid{ 1 };
	const GroupID gid = next_gid.fetch_add(1, std::memory_order_relaxed);
	if (p_elements <= 0 || p_func == nullptr) {
		return gid;
	}
	const int hw = get_thread_count();
	const int worker_count = std::max(1, std::min(p_elements, (p_tasks > 0) ? p_tasks : hw));
	if (worker_count == 1) {
		const GroupID prev = tls_caller_group_id;
		tls_caller_group_id = gid;
		for (int i = 0; i < p_elements; i++) {
			p_func(p_userdata, static_cast<uint32_t>(i));
		}
		tls_caller_group_id = prev;
		return gid;
	}
	std::atomic<int> cursor{ 0 };
	std::vector<std::thread> threads;
	threads.reserve(static_cast<size_t>(worker_count - 1));
	auto run = [&]() {
		const GroupID prev = tls_caller_group_id;
		tls_caller_group_id = gid;
		while (true) {
			const int idx = cursor.fetch_add(1, std::memory_order_relaxed);
			if (idx >= p_elements) {
				break;
			}
			p_func(p_userdata, static_cast<uint32_t>(idx));
		}
		tls_caller_group_id = prev;
	};
	for (int t = 1; t < worker_count; t++) {
		threads.emplace_back(run);
	}
	run();
	for (std::thread &th : threads) {
		th.join();
	}
	return gid;
}

void WorkerThreadPool::wait_for_group_task_completion(GroupID p_group_id) {
	(void)p_group_id;
	// add_native_group_task completes synchronously before returning.
}
