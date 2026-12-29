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
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "core/templates/vector.h"
#include "servers/rendering/pipeline_build_tracker.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_enums.h"

#define PRINT_PIPELINE_COMPILATION_KEYS 0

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
	std::atomic<bool> shutting_down = { false };

	struct BackgroundCompilation {
		Key key;
		uint32_t key_hash = 0;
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

		LocalVector<Pair<uint32_t, WorkerThreadPool::TaskID>> tasks_to_reclaim;
		{
			MutexLock local_lock(local_mutex);
			for (const KeyValue<uint32_t, WorkerThreadPool::TaskID> &E : compilation_tasks) {
				if (WorkerThreadPool::get_singleton()->is_task_completed(E.value)) {
					tasks_to_reclaim.push_back({ E.key, E.value });
				}
			}
			for (const Pair<uint32_t, WorkerThreadPool::TaskID> &task : tasks_to_reclaim) {
				compilation_tasks.erase(task.first);
			}
		}

		for (const Pair<uint32_t, WorkerThreadPool::TaskID> &task : tasks_to_reclaim) {
			if (WorkerThreadPool::get_singleton()->wait_for_task_completion(task.second) == ERR_BUSY) {
				MutexLock local_lock(local_mutex);
				if (!compilation_tasks.has(task.first)) {
					compilation_tasks.insert(task.first, task.second);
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
			compilation_tasks.clear();
		}

		LocalVector<Pair<uint32_t, WorkerThreadPool::TaskID>> busy_tasks;
		for (const Pair<uint32_t, WorkerThreadPool::TaskID> &task : tasks_to_wait) {
			if (WorkerThreadPool::get_singleton()->wait_for_task_completion(task.second) == ERR_BUSY) {
				busy_tasks.push_back(task);
			}
		}

		if (!busy_tasks.is_empty()) {
			MutexLock local_lock(local_mutex);
			for (const Pair<uint32_t, WorkerThreadPool::TaskID> &task : busy_tasks) {
				if (!compilation_tasks.has(task.first)) {
					compilation_tasks.insert(task.first, task.second);
				}
			}
		}
	}

	void _compile_queued_pipeline(BackgroundCompilation p_compilation) {
		PipelineBuildTracker::QueuedScope queued_scope;
		if (RD::is_background_pipeline_compilation_abandoned()) {
			MutexLock local_lock(local_mutex);
			compilation_set.erase(p_compilation.key_hash);
			return;
		}

		(creation_object->*creation_function)(p_compilation.key);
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
		if (RD::is_background_pipeline_compilation_abandoned()) {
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
		PipelineBuildTracker::build_queued();
		WorkerThreadPool::TaskID task_id;
		if (WorkerThreadPool::get_singleton()->limits_shader_threads()) {
			task_id = WorkerThreadPool::get_singleton()->add_shader_task(this, &PipelineHashMapRD::_compile_queued_pipeline, BackgroundCompilation{ p_key, p_key_hash }, p_high_priority, hash_murmur3_one_64(uint64_t(this), _hash_code_only(p_key, p_key_hash, 0)), "PipelineCompilation");
		} else {
			task_id = WorkerThreadPool::get_singleton()->add_template_task(this, &PipelineHashMapRD::_compile_queued_pipeline, BackgroundCompilation{ p_key, p_key_hash }, p_high_priority, "PipelineCompilation");
			static const bool needed_first = GLOBAL_GET("rendering/limits/forward_renderer/needed_pipelines_first");
			if (p_high_priority && needed_first) {
				WorkerThreadPool::get_singleton()->move_task_to_front(task_id);
			}
		}
		compilation_tasks.insert(p_key_hash, task_id);
	}

	// Never waits and never starts a build.
	RID get_pipeline_if_ready(uint32_t p_key_hash) {
		const RID *made = hash_map.getptr(p_key_hash);
		if (made == nullptr && _add_new_pipelines_to_map()) {
			made = hash_map.getptr(p_key_hash);
		}
		return made != nullptr ? *made : RID();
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

	bool can_never_be_ready(uint32_t p_key_hash) {
		if (!was_requested(p_key_hash) || !is_finished(p_key_hash)) {
			return false;
		}
		_add_new_pipelines_to_map();
		const RID *made = hash_map.getptr(p_key_hash);
		return made == nullptr || made->is_null();
	}

	void move_pipeline_to_front(uint32_t p_key_hash) {
		MutexLock local_lock(local_mutex);
		HashMap<uint32_t, WorkerThreadPool::TaskID>::Iterator task_it = compilation_tasks.find(p_key_hash);
		if (task_it != compilation_tasks.end()) {
			WorkerThreadPool::get_singleton()->move_task_to_front(task_it->value);
		}
	}

	bool wait_for_pipeline(uint32_t p_key_hash) {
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
			WorkerThreadPool::get_singleton()->move_task_to_front(task_id_to_wait);
			Error wait_err = WorkerThreadPool::get_singleton()->wait_for_task_completion(task_id_to_wait);
			if (wait_err == ERR_BUSY) {
				MutexLock local_lock(local_mutex);
				compilation_tasks.insert(p_key_hash, task_id_to_wait);
				return false;
			}
		}
		return true;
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
				if (!wait_for_pipeline(p_key_hash)) {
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
	bool has_unfinished_tasks() const {
		MutexLock local_lock(local_mutex);
		for (const KeyValue<uint32_t, WorkerThreadPool::TaskID> &task : compilation_tasks) {
			if (!WorkerThreadPool::get_singleton()->is_task_completed(task.value)) {
				return true;
			}
		}
		return false;
	}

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
