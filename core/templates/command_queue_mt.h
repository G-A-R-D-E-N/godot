/**************************************************************************/
/*  command_queue_mt.h                                                    */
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

#include "core/object/worker_thread_pool.h"
#include "core/os/condition_variable.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/templates/command_queue_sync_log.h"
#include "core/templates/local_vector.h"
#include "core/templates/tuple.h"
#include "core/typedefs.h"

#include <typeinfo>

class CommandQueueMT {
	static const size_t MAX_COMMAND_SIZE = 1024;

	struct CommandBase {
		bool sync = false;
		virtual void call() = 0;
		virtual ~CommandBase() = default;

		CommandBase(bool p_sync) :
				sync(p_sync) {}
	};

	template <typename T, typename M, bool NeedsSync, typename... Args>
	struct Command : public CommandBase {
		T *instance;
		M method;
		Tuple<std::decay_t<Args>...> args;

		template <typename... FwdArgs>
		_FORCE_INLINE_ Command(T *p_instance, M p_method, FwdArgs &&...p_args) :
				CommandBase(NeedsSync), instance(p_instance), method(p_method), args(std::forward<FwdArgs>(p_args)...) {}

		void call() override {
			call_impl(BuildIndexSequence<sizeof...(Args)>{});
		}

	private:
		template <size_t... I>
		_FORCE_INLINE_ void call_impl(IndexSequence<I...>) {
			// Move out of the Tuple, this will be destroyed as soon as the call is complete.
			(instance->*method)(std::move(get<I>())...);
		}

		// This method exists so we can call it in the parameter pack expansion in call_impl.
		template <size_t I>
		_FORCE_INLINE_ auto &get() { return ::tuple_get<I>(args); }
	};

	// Separate class from Command so we can save the space of the ret pointer for commands that don't return.
	template <typename T, typename M, typename R, typename... Args>
	struct CommandRet : public CommandBase {
		T *instance;
		M method;
		R *ret;
		Tuple<std::decay_t<Args>...> args;

		_FORCE_INLINE_ CommandRet(T *p_instance, M p_method, R *p_ret, std::decay_t<Args>... p_args) :
				CommandBase(true), instance(p_instance), method(p_method), ret(p_ret), args{ p_args... } {}

		void call() override {
			*ret = call_impl(BuildIndexSequence<sizeof...(Args)>{});
		}

	private:
		template <size_t... I>
		_FORCE_INLINE_ R call_impl(IndexSequence<I...>) {
			// Move out of the Tuple, this will be destroyed as soon as the call is complete.
			return (instance->*method)(std::move(get<I>())...);
		}

		// This method exists so we can call it in the parameter pack expansion in call_impl.
		template <size_t I>
		_FORCE_INLINE_ auto &get() { return ::tuple_get<I>(args); }
	};

	/***** BASE *******/

	static const uint32_t DEFAULT_COMMAND_MEM_SIZE_KB = 64;

	inline static thread_local bool flushing = false;

	BinaryMutex mutex;
	LocalVector<uint8_t> command_mem;
	ConditionVariable sync_cond_var;
	uint32_t sync_head = 0;
	uint32_t sync_tail = 0;
	uint32_t sync_awaiters = 0;
	WorkerThreadPool::TaskID pump_task_id = WorkerThreadPool::INVALID_TASK_ID;
	uint64_t flush_read_ptr = 0;
	uint32_t wake_batch_bytes = 0;
	std::atomic<bool> pending{ false };

	template <typename T, typename... Args>
	_FORCE_INLINE_ void create_command(Args &&...p_args) {
		// alloc size is size+T+safeguard
		constexpr uint64_t alloc_size = ((sizeof(T) + 8U - 1U) & ~(8U - 1U));
		static_assert(alloc_size < UINT32_MAX, "Type too large to fit in the command queue.");

		uint64_t size = command_mem.size();
		command_mem.resize(size + alloc_size + sizeof(uint64_t));
		*(uint64_t *)&command_mem[size] = alloc_size;
		void *cmd = &command_mem[size + sizeof(uint64_t)];
		memnew_placement(cmd, T(std::forward<Args>(p_args)...));
		pending.store(true);
	}

	template <typename T, bool NeedsSync, typename... Args>
	_FORCE_INLINE_ void _push_internal(MutexLock<BinaryMutex> &p_lock, Args &&...p_args) {
		const uint64_t size_before = command_mem.size();
		create_command<T>(std::forward<Args>(p_args)...);

		if (pump_task_id != WorkerThreadPool::INVALID_TASK_ID) {
			if (NeedsSync || wake_batch_bytes == 0 || size_before / wake_batch_bytes != command_mem.size() / wake_batch_bytes) {
				WorkerThreadPool::get_singleton()->notify_yield_over(pump_task_id);
			}
		}

		if constexpr (NeedsSync) {
			sync_tail++;
			_wait_for_sync(p_lock);
		}
	}

	_FORCE_INLINE_ void _sync_internal(MutexLock<BinaryMutex> &p_lock) {
		using MethodType = decltype(&CommandQueueMT::_no_op);
		using CommandType = Command<CommandQueueMT, MethodType, true>;
		static_assert(sizeof(CommandType) <= MAX_COMMAND_SIZE);
		_push_internal<CommandType, true>(p_lock, this, &CommandQueueMT::_no_op);
	}

	_FORCE_INLINE_ void _prevent_sync_wraparound() {
		bool safe_to_reset = !sync_awaiters;
		bool already_sync_to_latest = sync_head == sync_tail;
		if (safe_to_reset && already_sync_to_latest) {
			sync_head = 0;
			sync_tail = 0;
		}
	}

	void _flush() {
		// Safeguard against trying to re-lock the binary mutex.
		if (flushing) {
			return;
		}

		flushing = true;

		MutexLock lock(mutex);

		if (unlikely(flush_read_ptr)) {
			// Another thread is flushing.
			_sync_internal(lock);
			flushing = false;
			return;
		}

		alignas(uint64_t) char cmd_local_mem[MAX_COMMAND_SIZE];

		static const bool diag_flush = []() -> bool {
			String env = OS::get_singleton() ? OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS") : String();
			return env.to_float() > 0.0 && env.to_float() <= 20.0;
		}();
		const uint64_t fl_t0 = unlikely(diag_flush) ? OS::get_singleton()->get_ticks_usec() : 0;
		const bool time_commands = unlikely(diag_flush || CommandQueueSyncLog::is_enabled());
		const uint64_t sync_log_t0 = unlikely(CommandQueueSyncLog::is_enabled()) ? CommandQueueSyncLog::now_ns() : 0;
		uint64_t sync_log_commands = 0;
		uint64_t fl_cmds = 0;
		uint64_t fl_bytes = 0;
		uint64_t fl_max_us = 0;
		const uint64_t fl_bytes_at_start = command_mem.size();
		struct FlushKind {
			const std::type_info *type = nullptr;
			uint32_t count = 0;
			uint64_t usec = 0;
		};
		static constexpr uint32_t FLUSH_KINDS = 64;
		FlushKind fl_kinds[FLUSH_KINDS];

		while (flush_read_ptr < command_mem.size()) {
			uint64_t size = *(uint64_t *)&command_mem[flush_read_ptr];
			flush_read_ptr += sizeof(uint64_t);

			CommandBase *cmd_original = reinterpret_cast<CommandBase *>(&command_mem[flush_read_ptr]);
			CommandBase *cmd_local = reinterpret_cast<CommandBase *>(cmd_local_mem);
			memcpy(cmd_local_mem, (char *)cmd_original, size);

			lock.temp_unlock();
			const uint64_t c0 = unlikely(time_commands) ? OS::get_singleton()->get_ticks_usec() : 0;
			cmd_local->call();
			const bool needs_sync = cmd_local->sync;
			const std::type_info *fl_type = unlikely(time_commands) ? &typeid(*cmd_local) : nullptr;
			cmd_local->~CommandBase();
			if (unlikely(time_commands)) {
				const uint64_t cdt = OS::get_singleton()->get_ticks_usec() - c0;
				if (cdt > fl_max_us) {
					fl_max_us = cdt;
				}
				fl_cmds++;
				fl_bytes += size;
				uint32_t kind = 0;
				while (kind + 1 < FLUSH_KINDS && fl_kinds[kind].type != nullptr && fl_kinds[kind].type != fl_type) {
					kind++;
				}
				fl_kinds[kind].type = fl_type;
				fl_kinds[kind].count++;
				fl_kinds[kind].usec += cdt;
			}
			lock.temp_relock();

			if (unlikely(needs_sync)) {
				sync_head++;
				lock.temp_unlock();
				sync_cond_var.notify_all();
				lock.temp_relock();
			}

			flush_read_ptr += size;
			sync_log_commands++;
		}
		if (unlikely(sync_log_t0 != 0)) {
			CommandQueueSyncLog::record_flush(CommandQueueSyncLog::now_ns() - sync_log_t0, sync_log_commands);
			for (const FlushKind &kind : fl_kinds) {
				if (kind.count == 0) {
					break;
				}
				CommandQueueSyncLog::record_kind(kind.type, kind.count, kind.usec);
			}
		}
		uint64_t fl_dt = 0;
		if (unlikely(diag_flush) && fl_cmds > 0u) {
			fl_dt = OS::get_singleton()->get_ticks_usec() - fl_t0;
		}

		command_mem.clear();
		pending.store(false);
		flush_read_ptr = 0;

		_prevent_sync_wraparound();

		flushing = false;
		if (unlikely(fl_dt >= 5000u)) {
			lock.temp_unlock();
			print_line(vformat("[GARDEN_CMDQ_FLUSH] q=%s ms=%.2f cmds=%d bytes=%d max_cmd=%.2fms bytes_at_start=%d",
					debug_name, (double)fl_dt * 0.001, (int)fl_cmds, (int)fl_bytes, (double)fl_max_us * 0.001, (int64_t)fl_bytes_at_start));
			for (int shown = 0; shown < 6; shown++) {
				FlushKind *best = nullptr;
				for (FlushKind &kind : fl_kinds) {
					if (kind.count > 0 && (best == nullptr || kind.usec > best->usec)) {
						best = &kind;
					}
				}
				if (best == nullptr) {
					break;
				}
				print_line(vformat("[GARDEN_CMDQ_KIND] n=%d ms=%.2f %s", (int)best->count, (double)best->usec * 0.001, best->type->name()));
				best->count = 0;
			}
			lock.temp_relock();
		}
	}

	_FORCE_INLINE_ void _wait_for_sync(MutexLock<BinaryMutex> &p_lock) {
		const char *sync_log_call = CommandQueueSyncLog::call_name;
		CommandQueueSyncLog::call_name = nullptr;
		const uint64_t sync_log_t0 = unlikely(CommandQueueSyncLog::is_enabled()) ? CommandQueueSyncLog::now_ns() : 0;
		sync_awaiters++;
		uint32_t sync_head_goal = sync_tail;
		do {
			sync_cond_var.wait(p_lock);
		} while (sync_head < sync_head_goal);
		sync_awaiters--;
		if (unlikely(sync_log_t0 != 0)) {
			CommandQueueSyncLog::record_wait(debug_name, sync_log_call, CommandQueueSyncLog::now_ns() - sync_log_t0);
		}
		_prevent_sync_wraparound();
	}

	void _no_op() {}

public:
	template <typename T, typename M, typename... Args>
	void push(T *p_instance, M p_method, Args &&...p_args) {
		const uint64_t sync_log_t0 = unlikely(CommandQueueSyncLog::is_enabled()) ? CommandQueueSyncLog::now_ns() : 0;
		{
			MutexLock lock(mutex);
			// Standard command, no sync.
			using CommandType = Command<T, M, false, Args...>;
			static_assert(sizeof(CommandType) <= MAX_COMMAND_SIZE);
			_push_internal<CommandType, false>(lock, p_instance, p_method, std::forward<Args>(p_args)...);
		}
		if (unlikely(sync_log_t0 != 0)) {
			CommandQueueSyncLog::record_push(CommandQueueSyncLog::now_ns() - sync_log_t0);
		}
	}

	template <typename T, typename M, typename... Args>
	void push_and_sync(T *p_instance, M p_method, Args... p_args) {
		MutexLock lock(mutex);
		// Standard command, sync.
		using CommandType = Command<T, M, true, Args...>;
		static_assert(sizeof(CommandType) <= MAX_COMMAND_SIZE);
		_push_internal<CommandType, true>(lock, p_instance, p_method, std::forward<Args>(p_args)...);
	}

	template <typename T, typename M, typename R, typename... Args>
	void push_and_ret(T *p_instance, M p_method, R *r_ret, Args... p_args) {
		MutexLock lock(mutex);
		// Command with return value, sync.
		using CommandType = CommandRet<T, M, R, Args...>;
		static_assert(sizeof(CommandType) <= MAX_COMMAND_SIZE);
		_push_internal<CommandType, true>(lock, p_instance, p_method, r_ret, std::forward<Args>(p_args)...);
	}

	_FORCE_INLINE_ void flush_if_pending() {
		if (unlikely(pending.load())) {
			_flush();
		}
	}

	void flush_all() {
		_flush();
	}

	static bool is_flushing_on_this_thread() {
		return flushing;
	}

	void sync() {
		MutexLock lock(mutex);
		_sync_internal(lock);
	}

	void wait_and_flush() {
		ERR_FAIL_COND(pump_task_id == WorkerThreadPool::INVALID_TASK_ID);
		WorkerThreadPool::get_singleton()->wait_for_task_completion(pump_task_id);
		_flush();
	}

	void set_wake_batch_bytes(uint32_t p_bytes) {
		MutexLock lock(mutex);
		wake_batch_bytes = p_bytes;
	}

	void wake_pump() {
		MutexLock lock(mutex);
		if (wake_batch_bytes != 0 && pump_task_id != WorkerThreadPool::INVALID_TASK_ID && !command_mem.is_empty()) {
			WorkerThreadPool::get_singleton()->notify_yield_over(pump_task_id);
		}
	}

	void set_pump_task_id(WorkerThreadPool::TaskID p_task_id) {
		MutexLock lock(mutex);
		pump_task_id = p_task_id;
	}

	const char *debug_name = "cmdq";
	void set_debug_name(const char *p_name) {
		debug_name = p_name ? p_name : "cmdq";
	}

	CommandQueueMT() {
		command_mem.reserve(DEFAULT_COMMAND_MEM_SIZE_KB * 1024);
	}
};
