/**************************************************************************/
/*  command_queue_sync_log.cpp                                            */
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

#include "command_queue_sync_log.h"

#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/string/print_string.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/variant/variant.h"

#include <atomic>
#include <chrono>

struct CommandQueueWaitStat {
	String name;
	uint64_t calls = 0;
	uint64_t ns = 0;
	uint64_t max_ns = 0;

	bool operator<(const CommandQueueWaitStat &p_other) const {
		return ns > p_other.ns;
	}
};

struct CommandQueueKindStat {
	const char *name = nullptr;
	uint64_t count = 0;
	uint64_t usec = 0;

	bool operator<(const CommandQueueKindStat &p_other) const {
		return usec > p_other.usec;
	}
};

static BinaryMutex sync_log_mutex;
static HashMap<const void *, CommandQueueKindStat> sync_log_kinds;
static HashMap<String, CommandQueueWaitStat> sync_log_waits;
static std::atomic<uint64_t> sync_log_main_pushes{ 0 };
static std::atomic<uint64_t> sync_log_main_push_ns{ 0 };
static std::atomic<uint64_t> sync_log_other_pushes{ 0 };
static std::atomic<uint64_t> sync_log_pump_idle_ns{ 0 };
static std::atomic<uint64_t> sync_log_pump_wakes{ 0 };
static std::atomic<uint64_t> sync_log_flush_ns{ 0 };
static std::atomic<uint64_t> sync_log_flush_commands{ 0 };
static uint64_t sync_log_window_start_ns = 0;
static uint64_t sync_log_frames = 0;

bool CommandQueueSyncLog::_read_enabled() {
	if (OS::get_singleton() == nullptr) {
		return false;
	}
	const String value = OS::get_singleton()->get_environment("OPENCW_RS_SYNC_LOG").strip_edges().to_lower();
	return value == "1" || value == "true" || value == "on";
}

uint64_t CommandQueueSyncLog::now_ns() {
	return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void CommandQueueSyncLog::record_wait(const char *p_queue, const char *p_call, uint64_t p_ns) {
	const String key = String(Thread::is_main_thread() ? "main " : "other ") + p_queue + "." + (p_call ? p_call : "unnamed");
	MutexLock lock(sync_log_mutex);
	CommandQueueWaitStat &stat = sync_log_waits[key];
	stat.name = key;
	stat.calls++;
	stat.ns += p_ns;
	stat.max_ns = MAX(stat.max_ns, p_ns);
}

void CommandQueueSyncLog::record_push(uint64_t p_ns) {
	if (Thread::is_main_thread()) {
		sync_log_main_pushes.fetch_add(1, std::memory_order_relaxed);
		sync_log_main_push_ns.fetch_add(p_ns, std::memory_order_relaxed);
	} else {
		sync_log_other_pushes.fetch_add(1, std::memory_order_relaxed);
	}
}

void CommandQueueSyncLog::record_pump_idle(uint64_t p_ns) {
	sync_log_pump_idle_ns.fetch_add(p_ns, std::memory_order_relaxed);
	sync_log_pump_wakes.fetch_add(1, std::memory_order_relaxed);
}

void CommandQueueSyncLog::record_flush(uint64_t p_ns, uint64_t p_commands) {
	sync_log_flush_ns.fetch_add(p_ns, std::memory_order_relaxed);
	sync_log_flush_commands.fetch_add(p_commands, std::memory_order_relaxed);
}

void CommandQueueSyncLog::record_kind(const std::type_info *p_type, uint64_t p_count, uint64_t p_usec) {
	MutexLock lock(sync_log_mutex);
	CommandQueueKindStat &stat = sync_log_kinds[p_type];
	stat.name = p_type->name();
	stat.count += p_count;
	stat.usec += p_usec;
}

void CommandQueueSyncLog::frame_mark() {
	const uint64_t now = now_ns();
	if (sync_log_window_start_ns == 0) {
		sync_log_window_start_ns = now;
	}
	sync_log_frames++;
	const uint64_t window_ns = now - sync_log_window_start_ns;
	if (window_ns < 1000000000ull) {
		return;
	}

	LocalVector<CommandQueueWaitStat> stats;
	LocalVector<CommandQueueKindStat> kinds;
	{
		MutexLock lock(sync_log_mutex);
		for (const KeyValue<String, CommandQueueWaitStat> &entry : sync_log_waits) {
			stats.push_back(entry.value);
		}
		sync_log_waits.clear();
		for (const KeyValue<const void *, CommandQueueKindStat> &entry : sync_log_kinds) {
			kinds.push_back(entry.value);
		}
		sync_log_kinds.clear();
	}
	stats.sort();
	kinds.sort();

	const double window_ms = (double)window_ns * 1e-6;
	print_line(vformat("[RS_SYNC] win_ms=%.0f frames=%d main_push=%d main_push_ms=%.2f other_push=%d pump_idle_ms=%.2f pump_wakes=%d flush_ms=%.2f flush_cmds=%d",
			window_ms, (int64_t)sync_log_frames,
			(int64_t)sync_log_main_pushes.exchange(0), (double)sync_log_main_push_ns.exchange(0) * 1e-6, (int64_t)sync_log_other_pushes.exchange(0),
			(double)sync_log_pump_idle_ns.exchange(0) * 1e-6, (int64_t)sync_log_pump_wakes.exchange(0),
			(double)sync_log_flush_ns.exchange(0) * 1e-6, (int64_t)sync_log_flush_commands.exchange(0)));
	for (uint32_t i = 0; i < MIN(stats.size(), 12u); i++) {
		print_line(vformat("[RS_SYNC_CALL] %s calls=%d wait_ms=%.2f max_ms=%.2f", stats[i].name, (int64_t)stats[i].calls, (double)stats[i].ns * 1e-6, (double)stats[i].max_ns * 1e-6));
	}
	for (uint32_t i = 0; i < MIN(kinds.size(), 12u); i++) {
		print_line(vformat("[RS_SYNC_KIND] per_frame=%.2f us_per_frame=%.2f %s", (double)kinds[i].count / (double)sync_log_frames, (double)kinds[i].usec / (double)sync_log_frames, String(kinds[i].name).replace("struct CommandQueueMT::", "").replace(" __ptr64", "").replace("__cdecl ", "")));
	}
	sync_log_window_start_ns = now;
	sync_log_frames = 0;
}
