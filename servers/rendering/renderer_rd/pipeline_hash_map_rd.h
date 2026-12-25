/**************************************************************************/
/*  pipeline_hash_map_rd.h                                                */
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

#include "core/config/project_settings.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "core/templates/vector.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_enums.h"

#define PRINT_PIPELINE_COMPILATION_KEYS 0

struct PipelineQueueTimes {
	static uint64_t now() {
		static const bool enabled = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
		return unlikely(enabled) ? OS::get_singleton()->get_ticks_usec() : 0;
	}

	static bool needed_first() {
		static const bool enabled = GLOBAL_GET("rendering/limits/forward_renderer/needed_pipelines_first");
		return enabled;
	}

	struct Kind {
		uint64_t count = 0, waited = 0, worst_waited = 0, built = 0, worst_built = 0;
	};

	static void add(bool p_high_priority, uint64_t p_waited_usec, uint64_t p_built_usec) {
		static BinaryMutex mutex;
		static Kind kinds[2];
		static uint64_t printed_usec = 0;
		MutexLock lock(mutex);
		Kind &kind = kinds[p_high_priority ? 0 : 1];
		kind.count++;
		kind.waited += p_waited_usec;
		kind.worst_waited = MAX(kind.worst_waited, p_waited_usec);
		kind.built += p_built_usec;
		kind.worst_built = MAX(kind.worst_built, p_built_usec);
		const uint64_t now_usec = OS::get_singleton()->get_ticks_usec();
		if (now_usec - printed_usec >= 1000000) {
			String text;
			for (int i = 0; i < 2; i++) {
				const Kind &k = kinds[i];
				if (k.count > 0) {
					text += vformat(" | %s n=%d waited_ms avg=%.1f worst=%.1f built_ms avg=%.1f worst=%.1f", i == 0 ? "needed" : "later", (int64_t)k.count, k.waited / 1000.0 / k.count, k.worst_waited / 1000.0, k.built / 1000.0 / k.count, k.worst_built / 1000.0);
				}
				kinds[i] = Kind();
			}
			print_line("[GARDEN_PIPE_QUEUE]" + text);
			printed_usec = now_usec;
		}
	}
};

template <typename Key, typename CreationClass, typename CreationFunction>
class PipelineHashMapRD {
private:
	CreationClass *creation_object = nullptr;
	CreationFunction creation_function = nullptr;
	Mutex *compilations_mutex = nullptr;
	uint32_t *compilations = nullptr;
	HashMap<uint32_t, RID> hash_map;
	uint32_t last_key_hash = 0;
	RID last_pipeline;
	LocalVector<Pair<uint32_t, RID>> compiled_queue;
	Mutex compiled_queue_mutex;
	HashSet<uint32_t> compilation_set;
	HashMap<uint32_t, WorkerThreadPool::TaskID> compilation_tasks;
	Mutex local_mutex;
	String debug_name;
	std::atomic<bool> shutting_down = { false };

	struct BackgroundCompilation {
		Key key;
		uint32_t key_hash = 0;
		uint64_t queued_usec = 0;
		bool high_priority = false;
	};

	template <typename K>
	static auto _hash_code_only(const K &p_key, uint32_t p_key_hash, int) -> decltype(p_key.hash_code_only()) { return p_key.hash_code_only(); }
	template <typename K>
	static uint32_t _hash_code_only(const K &p_key, uint32_t p_key_hash, long) { return p_key_hash; }

	bool _add_new_pipelines_to_map() {
		thread_local Vector<uint32_t> hashes_added;
		hashes_added.clear();

		{
			MutexLock lock(compiled_queue_mutex);
			for (const Pair<uint32_t, RID> &pair : compiled_queue) {
				RID *existing = hash_map.getptr(pair.first);
				if (existing == nullptr || existing->is_null()) {
					hash_map[pair.first] = pair.second;
				} else if (pair.second.is_valid() && *existing != pair.second) {
					RD::get_singleton()->free_rid(pair.second);
				}
				hashes_added.push_back(pair.first);
			}

			compiled_queue.clear();
		}

		{
			MutexLock local_lock(local_mutex);
			for (uint32_t hash : hashes_added) {
				HashMap<uint32_t, WorkerThreadPool::TaskID>::Iterator task_it = compilation_tasks.find(hash);
				if (task_it != compilation_tasks.end()) {
					compilation_tasks.remove(task_it);
				}
			}
		}

		return !hashes_added.is_empty();
	}

	void _wait_for_all_pipelines() {
		LocalVector<Pair<uint32_t, WorkerThreadPool::TaskID>> tasks_to_wait;
		{
			MutexLock local_lock(local_mutex);
			for (KeyValue<uint32_t, WorkerThreadPool::TaskID> key_value : compilation_tasks) {
				tasks_to_wait.push_back({ key_value.key, key_value.value });
			}
		}

		for (Pair<uint32_t, WorkerThreadPool::TaskID> &task : tasks_to_wait) {
			if (WorkerThreadPool::get_singleton()->wait_for_task_completion(task.second) == ERR_BUSY) {
				task.second = WorkerThreadPool::INVALID_TASK_ID;
			}
		}

		MutexLock local_lock(local_mutex);
		for (const Pair<uint32_t, WorkerThreadPool::TaskID> &task : tasks_to_wait) {
			HashMap<uint32_t, WorkerThreadPool::TaskID>::Iterator task_it = compilation_tasks.find(task.first);
			if (task_it != compilation_tasks.end() && task_it->value == task.second) {
				compilation_tasks.remove(task_it);
			}
		}
	}

	void _compile_background_pipeline(BackgroundCompilation p_compilation) {
		if (RD::is_background_pipeline_compilation_abandoned()) {
			MutexLock local_lock(local_mutex);
			compilation_set.erase(p_compilation.key_hash);
			return;
		}

		_compile_queued_pipeline(p_compilation);
	}

	void _compile_queued_pipeline(BackgroundCompilation p_compilation) {
		const uint64_t start_usec = p_compilation.queued_usec == 0 ? 0 : OS::get_singleton()->get_ticks_usec();
		(creation_object->*creation_function)(p_compilation.key);
		if (unlikely(start_usec != 0)) {
			PipelineQueueTimes::add(p_compilation.high_priority, start_usec - p_compilation.queued_usec, OS::get_singleton()->get_ticks_usec() - start_usec);
		}
	}

public:
	void add_compiled_pipeline(uint32_t p_hash, RID p_pipeline) {
		compiled_queue_mutex.lock();
		compiled_queue.push_back({ p_hash, p_pipeline });
		compiled_queue_mutex.unlock();
	}

	// Start compilation of a pipeline ahead of time in the background. Returns true if the compilation was started, false if it wasn't required. Source is only used for collecting statistics.
	void compile_pipeline(const Key &p_key, uint32_t p_key_hash, RSE::PipelineSource p_source, bool p_high_priority) {
		DEV_ASSERT((creation_object != nullptr) && (creation_function != nullptr) && "Creation object and function was not set before attempting to compile a pipeline.");

		if (shutting_down.load(std::memory_order_acquire)) {
			return;
		}
		if (!p_high_priority && RD::is_background_pipeline_compilation_abandoned()) {
			return;
		}

		MutexLock local_lock(local_mutex);
		if (shutting_down.load(std::memory_order_acquire)) {
			return;
		}
		if (compilation_set.has(p_key_hash)) {
			// Check if the pipeline was already submitted.
			return;
		}

		// Record the pipeline as submitted, a task can't be started for it again.
		compilation_set.insert(p_key_hash);

		if (compilations_mutex != nullptr) {
			MutexLock compilations_lock(*compilations_mutex);
			compilations[p_source]++;
		}

#if PRINT_PIPELINE_COMPILATION_KEYS
		String source_name = "UNKNOWN";
		switch (p_source) {
			case RSE::PIPELINE_SOURCE_CANVAS:
				source_name = "CANVAS";
				break;
			case RSE::PIPELINE_SOURCE_MESH:
				source_name = "MESH";
				break;
			case RSE::PIPELINE_SOURCE_SURFACE:
				source_name = "SURFACE";
				break;
			case RSE::PIPELINE_SOURCE_DRAW:
				source_name = "DRAW";
				break;
			case RSE::PIPELINE_SOURCE_SPECIALIZATION:
				source_name = "SPECIALIZATION";
				break;
		}

		print_line("HASH:", p_key_hash, "SOURCE:", source_name);
#endif

		// Queue a background compilation task.
		WorkerThreadPool::TaskID task_id;
		if (WorkerThreadPool::get_singleton()->limits_shader_threads()) {
			task_id = WorkerThreadPool::get_singleton()->add_shader_task(this, p_high_priority ? &PipelineHashMapRD::_compile_queued_pipeline : &PipelineHashMapRD::_compile_background_pipeline, BackgroundCompilation{ p_key, p_key_hash, PipelineQueueTimes::now(), p_high_priority }, p_high_priority, hash_murmur3_one_64(uint64_t(this), _hash_code_only(p_key, p_key_hash, 0)), "PipelineCompilation");
		} else if (p_high_priority) {
			task_id = WorkerThreadPool::get_singleton()->add_template_task(this, &PipelineHashMapRD::_compile_queued_pipeline, BackgroundCompilation{ p_key, p_key_hash, PipelineQueueTimes::now(), true }, true, "PipelineCompilation");
			if (PipelineQueueTimes::needed_first()) {
				WorkerThreadPool::get_singleton()->move_task_to_front(task_id);
			}
		} else {
			task_id = WorkerThreadPool::get_singleton()->add_template_task(this, &PipelineHashMapRD::_compile_background_pipeline, BackgroundCompilation{ p_key, p_key_hash, PipelineQueueTimes::now(), false }, false, "PipelineCompilation");
		}
		compilation_tasks.insert(p_key_hash, task_id);
	}

	bool was_requested(uint32_t p_key_hash) {
		MutexLock local_lock(local_mutex);
		return compilation_set.has(p_key_hash);
	}

	bool is_finished(uint32_t p_key_hash) {
		MutexLock local_lock(local_mutex);
		HashMap<uint32_t, WorkerThreadPool::TaskID>::Iterator task_it = compilation_tasks.find(p_key_hash);
		return task_it == compilation_tasks.end() || WorkerThreadPool::get_singleton()->is_task_completed(task_it->value);
	}

	void move_pipeline_to_front(uint32_t p_key_hash) {
		MutexLock local_lock(local_mutex);
		HashMap<uint32_t, WorkerThreadPool::TaskID>::Iterator task_it = compilation_tasks.find(p_key_hash);
		if (task_it != compilation_tasks.end()) {
			WorkerThreadPool::get_singleton()->move_task_to_front(task_it->value);
		}
	}

	bool wait_for_pipeline(uint32_t p_key_hash, RSE::PipelineSource p_source = RSE::PIPELINE_SOURCE_MAX) {
		WorkerThreadPool::TaskID task_id_to_wait = WorkerThreadPool::INVALID_TASK_ID;

		{
			MutexLock local_lock(local_mutex);
			if (!compilation_set.has(p_key_hash)) {
				// The pipeline was never submitted, we can't wait for it.
				return true;
			}

			HashMap<uint32_t, WorkerThreadPool::TaskID>::Iterator task_it = compilation_tasks.find(p_key_hash);
			if (task_it != compilation_tasks.end()) {
				// Wait for and remove the compilation task if it exists.
				task_id_to_wait = task_it->value;
				compilation_tasks.remove(task_it);
			}
		}

		if (task_id_to_wait != WorkerThreadPool::INVALID_TASK_ID) {
			if (WorkerThreadPool::get_singleton()->limits_shader_threads()) {
				WorkerThreadPool::get_singleton()->move_task_to_front(task_id_to_wait);
			}
			static int pipe_stall_ms = -1;
			if (unlikely(pipe_stall_ms < 0)) {
				String v = OS::get_singleton() ? OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS") : String();
				pipe_stall_ms = v.is_empty() ? 0 : MAX(1, v.to_int());
			}
			uint64_t wait_t0 = unlikely(pipe_stall_ms > 0) ? OS::get_singleton()->get_ticks_usec() : 0;
			Error wait_err = WorkerThreadPool::get_singleton()->wait_for_task_completion(task_id_to_wait);
			if (wait_err == ERR_BUSY) {
				MutexLock local_lock(local_mutex);
				compilation_tasks.insert(p_key_hash, task_id_to_wait);
				return false;
			}
			if (unlikely(pipe_stall_ms > 0)) {
				double wait_ms = (OS::get_singleton()->get_ticks_usec() - wait_t0) * 0.001;
				if (wait_ms >= 2.0) {
					print_line(vformat("[GARDEN_PIPE_WAIT] ms=%.2f hash=%d src=%d shader=%s", wait_ms, (int64_t)p_key_hash, (int)p_source, debug_name));
				}
			}
		}
		return true;
	}

	void set_debug_name(const String &p_name) {
		debug_name = p_name;
	}

	void shutdown_pipelines() {
		{
			MutexLock local_lock(local_mutex);
			shutting_down.store(true, std::memory_order_release);
		}
		clear_pipelines();
	}

	// Retrieve a pipeline. It'll return an empty pipeline if it's not available yet, but it'll be guaranteed to succeed if 'wait for compilation' is true and stall as necessary. Source is just an optional number to aid debugging.
	RID get_pipeline(const Key &p_key, uint32_t p_key_hash, bool p_wait_for_compilation, RSE::PipelineSource p_source, bool p_high_priority = false) {
		if (likely(last_pipeline.is_valid() && last_key_hash == p_key_hash)) {
			return last_pipeline;
		}

		RID *e = hash_map.getptr(p_key_hash);

		if (e == nullptr) {
			if (_add_new_pipelines_to_map()) {
				e = hash_map.getptr(p_key_hash);
			}
		}

		if (e == nullptr) {
			compile_pipeline(p_key, p_key_hash, p_source, p_wait_for_compilation || p_high_priority);

			if (p_wait_for_compilation) {
				if (!wait_for_pipeline(p_key_hash, p_source)) {
					(creation_object->*creation_function)(p_key);
				}
				_add_new_pipelines_to_map();

				e = hash_map.getptr(p_key_hash);
				if (e != nullptr) {
					last_key_hash = p_key_hash;
					last_pipeline = *e;
					return *e;
				} else {
					if (!RD::is_background_pipeline_compilation_abandoned()) {
						hash_map[p_key_hash] = RID();
					}
					return RID();
				}
			} else {
				return RID();
			}
		} else {
			last_key_hash = p_key_hash;
			last_pipeline = *e;
			return *e;
		}
	}

	// Delete all cached pipelines. Can stall if background compilation is in progress.
	void clear_pipelines() {
		_wait_for_all_pipelines();
		_add_new_pipelines_to_map();

		for (const KeyValue<uint32_t, RID> &entry : hash_map) {
			RD::get_singleton()->free_rid(entry.value);
		}

		hash_map.clear();
		last_key_hash = 0;
		last_pipeline = RID();
		compilation_set.clear();
	}

	// Set the external pipeline compilations array to increase the counters on every time a pipeline is compiled.
	void set_compilations(uint32_t *p_compilations, Mutex *p_compilations_mutex) {
		compilations = p_compilations;
		compilations_mutex = p_compilations_mutex;
	}

	void set_creation_object_and_function(CreationClass *p_creation_object, CreationFunction p_creation_function) {
		creation_object = p_creation_object;
		creation_function = p_creation_function;
	}

	PipelineHashMapRD() {}

	~PipelineHashMapRD() {
		clear_pipelines();
	}
};
