/**************************************************************************/
/*  resource_loader.cpp                                                   */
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

#include "resource_loader.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/io/resource_importer.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/object/script_language.h"
#include "core/os/condition_variable.h"
#include "core/os/os.h"
#include "core/os/safe_binary_mutex.h"
#include "core/string/print_string.h"
#include "core/string/translation_server.h"
#include "core/templates/rb_set.h"
#include "core/variant/variant_parser.h"
#include "servers/rendering/rendering_server.h"

#ifdef DEBUG_LOAD_THREADED
#define print_lt(m_text) print_line(m_text)
#else
#define print_lt(m_text)
#endif

Ref<ResourceFormatLoader> ResourceLoader::loader[ResourceLoader::MAX_LOADERS];

int ResourceLoader::loader_count = 0;

bool ResourceFormatLoader::recognize_path(const String &p_path, const String &p_for_type) const {
	bool ret = false;
	if (GDVIRTUAL_CALL(_recognize_path, p_path, p_for_type, ret)) {
		return ret;
	}

	List<String> extensions;
	if (p_for_type.is_empty()) {
		get_recognized_extensions(&extensions);
	} else {
		get_recognized_extensions_for_type(p_for_type, &extensions);
	}

	for (const String &E : extensions) {
		const String ext = !E.begins_with(".") ? "." + E : E;
		if (p_path.right(ext.length()).nocasecmp_to(ext) == 0) {
			return true;
		}
	}

	return false;
}

bool ResourceFormatLoader::handles_type(const String &p_type) const {
	bool success = false;
	GDVIRTUAL_CALL(_handles_type, p_type, success);
	return success;
}

void ResourceFormatLoader::get_classes_used(const String &p_path, HashSet<StringName> *r_classes) {
	Vector<String> ret;
	if (GDVIRTUAL_CALL(_get_classes_used, p_path, ret)) {
		for (int i = 0; i < ret.size(); i++) {
			r_classes->insert(ret[i]);
		}
		return;
	}

	String res = get_resource_type(p_path);
	if (!res.is_empty()) {
		r_classes->insert(res);
	}
}

String ResourceFormatLoader::get_resource_type(const String &p_path) const {
	String ret;
	GDVIRTUAL_CALL(_get_resource_type, p_path, ret);
	return ret;
}

String ResourceFormatLoader::get_resource_script_class(const String &p_path) const {
	String ret;
	GDVIRTUAL_CALL(_get_resource_script_class, p_path, ret);
	return ret;
}

ResourceUID::ID ResourceFormatLoader::get_resource_uid(const String &p_path) const {
	int64_t uid = ResourceUID::INVALID_ID;
	if (has_custom_uid_support()) {
		GDVIRTUAL_CALL(_get_resource_uid, p_path, uid);
	} else {
		Ref<FileAccess> file = FileAccess::open(p_path + ".uid", FileAccess::READ);
		if (file.is_valid()) {
			uid = ResourceUID::get_singleton()->text_to_id(file->get_line());
		}
	}
	return uid;
}

bool ResourceFormatLoader::has_custom_uid_support() const {
	return GDVIRTUAL_IS_OVERRIDDEN(_get_resource_uid);
}

void ResourceFormatLoader::get_recognized_extensions_for_type(const String &p_type, List<String> *p_extensions) const {
	if (p_type.is_empty() || handles_type(p_type)) {
		get_recognized_extensions(p_extensions);
	}
}

void ResourceLoader::get_recognized_extensions_for_type(const String &p_type, List<String> *p_extensions) {
	for (int i = 0; i < loader_count; i++) {
		loader[i]->get_recognized_extensions_for_type(p_type, p_extensions);
	}
}

bool ResourceFormatLoader::exists(const String &p_path) const {
	bool success = false;
	if (GDVIRTUAL_CALL(_exists, p_path, success)) {
		return success;
	}
	return FileAccess::exists(p_path); // By default just check file.
}

void ResourceFormatLoader::get_recognized_extensions(List<String> *p_extensions) const {
	PackedStringArray exts;
	if (GDVIRTUAL_CALL(_get_recognized_extensions, exts)) {
		const String *r = exts.ptr();
		for (int i = 0; i < exts.size(); ++i) {
			p_extensions->push_back(r[i]);
		}
	}
}

Ref<Resource> ResourceFormatLoader::load(const String &p_path, const String &p_original_path, Error *r_error, bool p_use_sub_threads, float *r_progress, CacheMode p_cache_mode) {
	Variant res;
	if (GDVIRTUAL_CALL(_load, p_path, p_original_path, p_use_sub_threads, p_cache_mode, res)) {
		if (res.get_type() == Variant::INT) { // Error code, abort.
			if (r_error) {
				*r_error = (Error)res.operator int64_t();
			}
			return Ref<Resource>();
		} else { // Success, pass on result.
			if (r_error) {
				*r_error = OK;
			}
			return res;
		}
	}

	return Ref<Resource>();
}

void ResourceFormatLoader::get_dependencies(const String &p_path, List<String> *p_dependencies, bool p_add_types) {
	PackedStringArray deps;
	if (GDVIRTUAL_CALL(_get_dependencies, p_path, p_add_types, deps)) {
		const String *r = deps.ptr();
		for (int i = 0; i < deps.size(); ++i) {
			p_dependencies->push_back(r[i]);
		}
	}
}

Error ResourceFormatLoader::rename_dependencies(const String &p_path, const HashMap<String, String> &p_map) {
	Dictionary deps_dict;
	for (KeyValue<String, String> E : p_map) {
		deps_dict[E.key] = E.value;
	}

	Error err = OK;
	GDVIRTUAL_CALL(_rename_dependencies, p_path, deps_dict, err);
	return err;
}

void ResourceFormatLoader::_bind_methods() {
	BIND_ENUM_CONSTANT(CACHE_MODE_IGNORE);
	BIND_ENUM_CONSTANT(CACHE_MODE_REUSE);
	BIND_ENUM_CONSTANT(CACHE_MODE_REPLACE);
	BIND_ENUM_CONSTANT(CACHE_MODE_IGNORE_DEEP);
	BIND_ENUM_CONSTANT(CACHE_MODE_REPLACE_DEEP);

	GDVIRTUAL_BIND(_get_recognized_extensions);
	GDVIRTUAL_BIND(_recognize_path, "path", "type");
	GDVIRTUAL_BIND(_handles_type, "type");
	GDVIRTUAL_BIND(_get_resource_type, "path");
	GDVIRTUAL_BIND(_get_resource_script_class, "path");
	GDVIRTUAL_BIND(_get_resource_uid, "path");
	GDVIRTUAL_BIND(_get_dependencies, "path", "add_types");
	GDVIRTUAL_BIND(_rename_dependencies, "path", "renames");
	GDVIRTUAL_BIND(_exists, "path");
	GDVIRTUAL_BIND(_get_classes_used, "path");
	GDVIRTUAL_BIND(_load, "path", "original_path", "use_sub_threads", "cache_mode");
}

// This should be robust enough to be called redundantly without issues.
void ResourceLoader::LoadToken::clear() {
	MutexLock thread_load_lock(thread_load_mutex);
	DEV_ASSERT(user_rc == 0 && user_path.is_empty());

	if (local_path.is_empty()) {
		return;
	}
	ThreadLoadTask *load_task = task_if_unregistered ? task_if_unregistered : thread_load_tasks.getptr(local_path);
	DEV_ASSERT(load_task);
	DEV_ASSERT(load_task->status == THREAD_LOAD_FAILED || load_task->status == THREAD_LOAD_LOADED);
	ThreadLoadTask *parent_task = load_task->parent_task;
	if (parent_task) {
		parent_task->child_tasks.erase(load_task);
	}
	for (ThreadLoadTask *child : load_task->child_tasks) {
		child->parent_task = nullptr;
	}
	for (const ThreadLoadTask::ResourceChangedConnection &rcc : load_task->resource_changed_connections) {
		if (parent_task) {
			parent_task->resource_changed_connections.push_back(rcc);
		} else if (!rcc.callable.is_valid()) {
			continue;
		} else if (Thread::is_main_thread()) {
			rcc.source->connect_changed(rcc.callable, rcc.flags);
		} else if (MessageQueue::get_main_singleton()) {
			MessageQueue::get_main_singleton()->push_callable(callable_mp_static(&ResourceLoader::_connect_changed).bind(Ref<Resource>(rcc.source), rcc.callable, rcc.flags));
		}
	}
	if (parent_task) {
		for (const Ref<Resource> &dependency : load_task->resource_dependencies) {
			parent_task->resource_dependencies.push_back(dependency);
		}
	}
	if (task_if_unregistered) {
		memdelete(task_if_unregistered);
		task_if_unregistered = nullptr;
	} else {
		thread_load_tasks.erase(local_path);
	}
	local_path.clear();
}

ResourceLoader::LoadToken::~LoadToken() {
	clear();
}

Ref<Resource> ResourceLoader::_load(const String &p_path, const String &p_original_path, const String &p_type_hint, CacheMode p_cache_mode, Error *r_error, bool p_use_sub_threads, float *r_progress) {
	const String &original_path = p_original_path.is_empty() ? p_path : p_original_path;
	load_nesting++;

	print_verbose(vformat("Loading resource: %s remapped: %s", p_path, _path_remap(p_path)));

	// Try all loaders and pick the first match for the type hint
	bool found = false;
	Ref<Resource> res;
	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(p_path, p_type_hint)) {
			continue;
		}
		found = true;
		res = loader[i]->load(p_path, original_path, r_error, p_use_sub_threads, r_progress, p_cache_mode);
		if (res.is_valid()) {
			break;
		}
	}

	res_ref_overrides.erase(load_nesting);
	load_nesting--;

	if (res.is_valid()) {
		return res;
	} else {
		print_verbose(vformat("Failed loading resource: %s", p_path));
	}

#ifdef TOOLS_ENABLED
	if (Engine::get_singleton()->is_editor_hint()) {
		if (ResourceFormatImporter::get_singleton()->get_importer_by_file(p_path).is_valid()) {
			// The format is known to the editor, but the file hasn't been imported
			// (otherwise, ResourceFormatImporter would have been found as a suitable loader).
			found = true;
			if (r_error) {
				*r_error = ERR_FILE_NOT_FOUND;
			}
		}
	}
#endif

	ERR_FAIL_COND_V_MSG(found, Ref<Resource>(), vformat("Failed loading resource: %s.", p_path));

#ifdef TOOLS_ENABLED
	Ref<FileAccess> file_check = FileAccess::create(FileAccess::ACCESS_RESOURCES);
	if (!file_check->file_exists(p_path)) {
		if (r_error) {
			*r_error = ERR_FILE_NOT_FOUND;
		}
		ERR_FAIL_V_MSG(Ref<Resource>(), vformat("Resource file not found: %s (expected type: %s)", p_path, !p_type_hint.is_empty() ? p_type_hint : "unknown"));
	}
#endif

	if (r_error) {
		*r_error = ERR_FILE_UNRECOGNIZED;
	}
	ERR_FAIL_V_MSG(Ref<Resource>(), vformat("No loader found for resource: %s (expected type: %s)", p_path, !p_type_hint.is_empty() ? p_type_hint : "unknown"));
}

// This implementation must allow re-entrancy for a task that started awaiting in a deeper stack frame.
int ResourceLoader::_get_loading_thread_key() {
	const int pool_index = WorkerThreadPool::get_singleton()->get_thread_index();
	return pool_index >= 0 ? pool_index : -1 - (int)(Thread::get_caller_id() & 0x3fffffff);
}

int ResourceLoader::_pick_cycle_breaker(int p_a, int p_b) {
	if ((p_a >= 0) != (p_b >= 0)) {
		return MAX(p_a, p_b);
	}
	return MIN(p_a, p_b);
}

bool ResourceLoader::_is_running_on_this_stack(const ThreadLoadTask &p_task) {
	const WorkerThreadPool::TaskID pool_task = WorkerThreadPool::get_singleton()->get_caller_task_id();
	for (const RunningLoad *running = running_loads; running && running->pool_task == pool_task; running = running->outer) {
		if (running->task == &p_task) {
			return true;
		}
	}
	return false;
}

ResourceLoader::ThreadWait ResourceLoader::_make_thread_wait(ThreadLoadTask &p_task, bool p_passive) {
	const bool unregistered = p_task.load_token && p_task.load_token->task_if_unregistered == &p_task;
	return { p_task.local_path, p_passive, unregistered ? &p_task : nullptr };
}

ResourceLoader::ThreadLoadTask *ResourceLoader::_get_awaited_task(const ThreadWait &p_wait) {
	if (p_wait.unregistered_task) {
		return p_wait.unregistered_task;
	}
	ThreadLoadTask *task = thread_load_tasks.getptr(p_wait.path);
	return task ? task : thread_load_tasks.getptr(_path_remap(p_wait.path));
}

bool ResourceLoader::_wait_would_lead_back(const ThreadLoadTask &p_task, int p_thread_index, bool &r_only_passive) {
	r_only_passive = true;
	const ThreadLoadTask *task = &p_task;
	for (uint32_t i = 0; i <= thread_waiting_on.size(); i++) {
		if (!task || task->status != THREAD_LOAD_IN_PROGRESS || !task->started_load) {
			return false;
		}
		if (task->thread_index == p_thread_index) {
			return true;
		}
		const ThreadWait *thread_wait = thread_waiting_on.getptr(task->thread_index);
		if (!thread_wait) {
			return false;
		}
		r_only_passive = r_only_passive && thread_wait->passive;
		task = _get_awaited_task(*thread_wait);
	}
	return false;
}

void ResourceLoader::_restore_thread_wait(int p_thread_index, const ThreadWait &p_wait) {
	if (p_wait.path.is_empty()) {
		thread_waiting_on.erase(p_thread_index);
	} else {
		thread_waiting_on[p_thread_index] = p_wait;
	}
}

void ResourceLoader::_run_load_task(void *p_userdata) {
	ThreadLoadTask &load_task = *(ThreadLoadTask *)p_userdata;
	Ref<LoadToken> load_token(load_task.load_token);
	const int thread_index = _get_loading_thread_key();
	ThreadWait thread_waiting_on_backup;

	bool wait = false;
	{
		MutexLock thread_load_lock(thread_load_mutex);
		if (cleaning_tasks) {
			load_task.status = THREAD_LOAD_FAILED;
			return;
		}

		if (load_task.started_load && load_task.thread_index != thread_index) {
			// If we were already waiting for task completion in a previous
			// step make sure we don't clobber the old wait.
			if (const ThreadWait *prev_wait = thread_waiting_on.getptr(thread_index)) {
				thread_waiting_on_backup = *prev_wait;
			}

			thread_waiting_on[thread_index] = _make_thread_wait(load_task, false);
			wait = true;
		} else {
			load_task.started_load = true;
			load_task.thread_index = thread_index;
			const ThreadWait *outer_wait = thread_waiting_on.getptr(thread_index);
			if (outer_wait) {
				thread_waiting_on_backup = *outer_wait;
				thread_waiting_on.erase(thread_index);
			}
		}
	}

	ThreadLoadTask *curr_load_task_backup = curr_load_task;
	curr_load_task = &load_task;

	if (wait) {
		// There are a couple of reasons why we got here:
		// 1) We re-started the task in _load_complete_inner but we also
		//    got started via the original task in the WorkerThreadPool
		// 2) There's a race between multiple threads in _load_complete_inner
		//    and more than one thread thought they had to restart

		ThreadLoadStatus status;
		bool cleaning = false;
		LocalVector<int> chain;

		do {
			chain.clear();

			thread_load_mutex.lock();
			cleaning = cleaning_tasks;

			int waiting_on_thread = load_task.thread_index;
			int current_thread = waiting_on_thread;
			bool progress_blocked = thread_waiting_on.has(waiting_on_thread);

			ThreadLoadTask *waiting_on_task = nullptr;
			bool cycle_detected = false;
			int cycle_breaker = thread_index;

			// Try to figure out if we're in a dependency cycle, and what asset
			// we are ultimately waiting for.
			if (progress_blocked) {
				while (true) {
					const ThreadWait *thread_wait = thread_waiting_on.getptr(current_thread);
					if (!thread_wait) {
						break;
					}

					// Path might be remapped, and someone might be waiting on the
					// remapped path.
					waiting_on_task = _get_awaited_task(*thread_wait);
					if (!waiting_on_task) {
						break;
					}
					if (waiting_on_task->status != THREAD_LOAD_IN_PROGRESS) {
						break;
					}

					// Record the cycle so we can determine whether we should be the one
					// to break it or not.
					int next_thread = waiting_on_task->thread_index;
					chain.push_back(current_thread);

					// We made it back to us, we're in a cycle.
					if (next_thread == thread_index || chain.has(next_thread)) {
						cycle_detected = true;
						cycle_breaker = NO_CYCLE_BREAKER;
						const int64_t cycle_start = chain.find(next_thread);
						if (cycle_start < 0) {
							chain.push_back(next_thread);
						}
						for (uint32_t i = cycle_start < 0 ? 0 : (uint32_t)cycle_start; i < chain.size(); i++) {
							const ThreadWait *member = thread_waiting_on.getptr(chain[i]);
							if (member && member->passive) {
								continue;
							}
							cycle_breaker = cycle_breaker == NO_CYCLE_BREAKER ? chain[i] : _pick_cycle_breaker(cycle_breaker, chain[i]);
						}
						break;
					}

					if (chain.size() > thread_waiting_on.size()) {
						ERR_PRINT(vformat("chain.size() > thread_waiting_on.size() for '%s' on thread %d",
								load_task.local_path, thread_index));
						cycle_detected = true;
						break;
					}

					current_thread = next_thread;
				}
			}

			status = load_task.status;

			if (status == THREAD_LOAD_IN_PROGRESS) {
				if (cycle_detected) {
					// Only do something if we're the lowest thread ID waiting,
					// if we didn't we'd run the risk of concurrently running
					// the resource load again.
					if (cycle_breaker == thread_index) {
						print_verbose(
								vformat("CYCLE: Stealing on thread %d for resource '%s' originally on thread %d",
										thread_index, load_task.local_path, waiting_on_task->thread_index));
						// Take over the task. The original thread was definitely
						// not going to make progress.
						load_task.thread_index = thread_index;
						thread_waiting_on.erase(thread_index);
						wait = false;
					} else if (cycle_breaker >= 0) {
						WorkerThreadPool::get_singleton()->notify_thread_yield_over(cycle_breaker);
					}
				}
			} else {
				wait = false;
			}

			if (cleaning) {
				wait = false;
			}

			// Only yield if we ultimately found a task that we are waiting on.
			bool should_yield = progress_blocked && wait && waiting_on_task && thread_index >= 0;

			if (should_yield) {
				yielders.push_back(thread_index);
			}

			thread_load_mutex.unlock();

			if (should_yield) {
				// We are blocked on some upstream task in our dependency chain. We
				// don't know how long it will take or what is needed to unblock it.
				// If we yield we give the WTP a free thread to solve the problem.
				{
					UnrelatedWorkScope unrelated_work;
					WorkerThreadPool::get_singleton()->yield();
				}

				thread_load_mutex.lock();
				yielders.erase(thread_index);
				status = load_task.status;
				cleaning = cleaning_tasks;
				thread_load_mutex.unlock();
			} else if (wait) {
				_progress_main_thread_wait();
				// Forward progress is being made, just wait for task completion.
				// If we are not currently blocked more dependencies might block later,
				// so we cannot yield or wait on a task.
				// This is not the most optimal thing to do, but it is safe. Either the
				// dependency will complete soon, or will block soon when we can safely
				// yield.
				OS::get_singleton()->delay_usec(1000);
			}
		} while (wait && status == THREAD_LOAD_IN_PROGRESS && !cleaning);

		if (cleaning || status != THREAD_LOAD_IN_PROGRESS) {
			curr_load_task = curr_load_task_backup;
			MutexLock thread_load_lock(thread_load_mutex);
			if (cleaning || cleaning_tasks) {
				load_task.status = THREAD_LOAD_FAILED;
			}
			_restore_thread_wait(thread_index, thread_waiting_on_backup);
			return;
		}

		// do it ourselves anyway
	}

	const RunningLoad running_load = { &load_task, running_loads, WorkerThreadPool::get_singleton()->get_caller_task_id() };
	running_loads = &running_load;
	loads_on_stack++;

	// Thread-safe either if it's the current thread or a brand new one.
	CallQueue *own_mq_override = nullptr;
	if (load_nesting == 0) {
		if (!Thread::is_main_thread()) {
			// Let the caller thread use its own, for added flexibility. Provide one otherwise.
			if (MessageQueue::get_singleton() == MessageQueue::get_main_singleton()) {
				own_mq_override = memnew(CallQueue);
				MessageQueue::set_thread_singleton_override(own_mq_override);
			}
			set_current_thread_safe_for_nodes(true);
		}
	}
	// --

	bool xl_remapped = false;
	const String &remapped_path = _path_remap(load_task.local_path, &xl_remapped);

	Error load_err = OK;
	// Pass a thread-local buffer so format loaders writing through r_progress
	// cannot race with _task_get_progress() reading load_task.progress.
	// Built-in loaders publish intermediate updates via report_load_progress().
	float local_progress = 0.0f;
	float *curr_load_task_progress_backup = curr_load_task_progress;
	curr_load_task_progress = &local_progress;
	Ref<Resource> res = _load(remapped_path, remapped_path != load_task.local_path ? load_task.local_path : String(), load_task.type_hint, load_task.cache_mode, &load_err, load_task.use_sub_threads, &local_progress);
	curr_load_task_progress = curr_load_task_progress_backup;
	if (MessageQueue::get_singleton() != MessageQueue::get_main_singleton()) {
		MessageQueue::get_singleton()->flush();
	}

	thread_load_mutex.lock();
	bool thread_load_mutex_held = true;

	bool was_finished = load_task.finished_load;
	if (res.is_valid()) {
		load_task.finished_load = true;
	}

	Ref<Resource> final_res = res;

	bool ignoring = load_task.cache_mode == CACHE_MODE_IGNORE || load_task.cache_mode == CACHE_MODE_IGNORE_DEEP;
	bool replacing = load_task.cache_mode == CACHE_MODE_REPLACE || load_task.cache_mode == CACHE_MODE_REPLACE_DEEP;
	if (final_res.is_valid()) {
		thread_load_mutex.unlock();
		thread_load_mutex_held = false;

		if (!ignoring) {
			ResourceCache::lock.lock(); // Check and operations must happen atomically.
			bool pending_unlock = true;
			Ref<Resource> old_res = ResourceCache::get_ref(load_task.local_path);
			if (was_finished) {
				// If another thread already finished the entire load wait for it to complete
				// cache registration, then use their instance.
				// Must not wait forever: their instance can leave the cache again, and nothing would register it a second time.
				for (int i = 0; i < 100 && old_res.is_null(); i++) {
					ResourceCache::lock.unlock();
					OS::get_singleton()->delay_usec(1000);
					ResourceCache::lock.lock();
					old_res = ResourceCache::get_ref(load_task.local_path);
				}
			}
			if (old_res.is_valid()) {
				if (old_res != final_res) {
					// Resource can already exists at this point for two reasons:
					// a) The load uses replace mode.
					// b) There were more than one load in flight for the same path because of deadlock prevention.
					// Either case, we want to keep the resource that was already there.
					ResourceCache::lock.unlock();
					pending_unlock = false;
					if (replacing) {
						old_res->copy_from(final_res);
					}
					final_res = old_res;
				}
			} else {
				final_res->set_path(load_task.local_path);
			}
			if (pending_unlock) {
				ResourceCache::lock.unlock();
			}
		} else {
			final_res->set_path_cache(load_task.local_path);
		}

		if (xl_remapped) {
			final_res->set_as_translation_remapped(true);
		}

#ifdef TOOLS_ENABLED
		final_res->set_edited(false);
		if (timestamp_on_load) {
			uint64_t mt = FileAccess::get_modified_time(remapped_path);
			//printf("mt %s: %lli\n",remapped_path.utf8().get_data(),mt);
			final_res->set_last_modified_time(mt);
		}
#endif

		if (_loaded_callback) {
			_loaded_callback(final_res, load_task.local_path);
		}
	} else if (!ignoring) {
		Ref<Resource> existing = ResourceCache::get_ref(load_task.local_path);
		if (existing.is_valid()) {
			final_res = existing;
			if (!replacing) {
				load_err = OK;
			}

			thread_load_mutex.unlock();
			thread_load_mutex_held = false;

			if (_loaded_callback) {
				_loaded_callback(final_res, load_task.local_path);
			}
		}
	}

	if (!thread_load_mutex_held) {
		thread_load_mutex.lock();
	}

	if (load_task.resource.is_null()) {
		load_task.resource = final_res;
		load_task.error = load_err;
	}
	load_task.progress = 1.0;

	if (cleaning_tasks || load_task.error != OK) {
		load_task.status = THREAD_LOAD_FAILED;
	} else {
		load_task.status = THREAD_LOAD_LOADED;
	}

	if (load_task.cond_var && load_task.need_wait) {
		load_task.cond_var->notify_all();
	}
	load_task.need_wait = false;

	if (!thread_waiting_on_backup.path.is_empty()) {
		thread_waiting_on[thread_index] = thread_waiting_on_backup;
	}

	if (!cleaning_tasks) {
		for (int yielding_thread : yielders) {
			WorkerThreadPool::get_singleton()->notify_thread_yield_over(yielding_thread);
		}
	}

	thread_load_mutex.unlock();

	if (load_nesting == 0) {
		if (own_mq_override) {
			MessageQueue::set_thread_singleton_override(nullptr);
			memdelete(own_mq_override);
		}
	}

	curr_load_task = curr_load_task_backup;
	running_loads = running_load.outer;
	loads_on_stack--;

	print_verbose(vformat("Completed load for: '%s' remapped '%s' at thread %d", load_task.local_path, remapped_path, thread_index));
}

void ResourceLoader::_connect_on_main_thread(const LocalVector<ThreadLoadTask::ResourceChangedConnection> &p_connections) {
	for (const ThreadLoadTask::ResourceChangedConnection &rcc : p_connections) {
		if (rcc.callable.is_valid()) {
			rcc.source->connect_changed(rcc.callable, rcc.flags);
		}
	}
}

void ResourceLoader::_flush_main_thread_connections() {
	LocalVector<MainThreadConnections> pending;
	{
		MutexLock lock(main_thread_connections_mutex);
		if (main_thread_connections.is_empty()) {
			return;
		}
		SWAP(pending, main_thread_connections);
	}
	for (const MainThreadConnections &entry : pending) {
		_connect_on_main_thread(*entry.connections);
		entry.done->post();
	}
}

bool ResourceLoader::_progress_main_thread_wait() {
	if (!Thread::is_main_thread()) {
		return false;
	}
	_flush_main_thread_connections();
	if (!RenderingServer::get_singleton()) {
		return true;
	}
	UnrelatedWorkScope unrelated_work;
	return _ensure_load_progress();
}

void ResourceLoader::_progress_main_thread_pool_wait() {
	_progress_main_thread_wait();
}

void ResourceLoader::_connect_changed(Ref<Resource> p_source, const Callable &p_callable, uint32_t p_flags) {
	p_source->connect_changed(p_callable, p_flags);
}

void ResourceLoader::_run_load_task_native(void *p_userdata) {
	ThreadLoadTask *load_task = (ThreadLoadTask *)p_userdata;
	Ref<LoadToken> load_token(load_task->load_token);
	WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
	bool started_by_other = false;
	{
		MutexLock thread_load_lock(thread_load_mutex);
		task_id = load_task->task_id;
		started_by_other = load_task->started_load;
	}
	if (!started_by_other) {
		_run_load_task(p_userdata);
	}
	Ref<LoadToken> owned_token;
	{
		MutexLock thread_load_lock(thread_load_mutex);
		load_task->native_task_finished = true;
		NativeLoadTask *native_task = native_load_tasks.getptr(task_id);
		if (native_task) {
			native_task->finished = true;
			owned_token = std::move(native_task->load_token);
		}
	}
	// Release worker references to the load token outside thread_load_mutex so
	// completed tasks are not retained until deferred main-thread reclamation.
	owned_token.unref();
	load_token.unref();
	if (MessageQueue::get_main_singleton()) {
		Error err = MessageQueue::get_main_singleton()->push_callable(callable_mp_static(&ResourceLoader::_clear_finished_load_tasks));
		ERR_FAIL_COND(err != OK);
	}
}

bool ResourceLoader::_clear_finished_load_tasks() {
	ERR_FAIL_COND_V(!Thread::is_main_thread(), false);
	while (true) {
		WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
		{
			MutexLock thread_load_lock(thread_load_mutex);
			for (const KeyValue<WorkerThreadPool::TaskID, NativeLoadTask> &E : native_load_tasks) {
				if (E.value.finished) {
					task_id = E.key;
					break;
				}
			}
			if (task_id == WorkerThreadPool::INVALID_TASK_ID) {
				return true;
			}
			native_load_tasks.erase(task_id);
		}
		Error err = WorkerThreadPool::get_singleton()->wait_for_task_completion(task_id);
		if (err != OK) {
			{
				MutexLock thread_load_lock(thread_load_mutex);
				native_load_tasks.insert(task_id, { Ref<LoadToken>(), true });
			}
			ERR_FAIL_V_MSG(false, "Could not reclaim a resource loading task.");
		}
	}
}

String ResourceLoader::_validate_local_path(const String &p_path) {
	ResourceUID::ID uid = ResourceUID::get_singleton()->text_to_id(p_path);
	if (uid != ResourceUID::INVALID_ID) {
		return ResourceUID::get_singleton()->get_id_path(uid);
	} else if (p_path.is_relative_path()) {
		return ("res://" + p_path).simplify_path();
	} else {
		return ProjectSettings::get_singleton()->localize_path(p_path);
	}
}

Error ResourceLoader::load_threaded_request(const String &p_path, const String &p_type_hint, bool p_use_sub_threads, CacheMode p_cache_mode) {
	Ref<ResourceLoader::LoadToken> token = _load_start(p_path, p_type_hint, p_use_sub_threads ? LOAD_THREAD_DISTRIBUTE : LOAD_THREAD_SPAWN_SINGLE, p_cache_mode, true);
	return token.is_valid() ? OK : FAILED;
}

ResourceLoader::LoadToken *ResourceLoader::_load_threaded_request_reuse_user_token(const String &p_path) {
	HashMap<String, LoadToken *>::Iterator E = user_load_tokens.find(p_path);
	if (E) {
		print_verbose("load_threaded_request(): Another threaded load for resource path '" + p_path + "' has been initiated. Not an error.");
		LoadToken *token = E->value;
		token->user_rc++;
		return token;
	} else {
		return nullptr;
	}
}

void ResourceLoader::_load_threaded_request_setup_user_token(LoadToken *p_token, const String &p_path) {
	p_token->user_path = p_path;
	p_token->reference(); // Extra RC until all user requests have been gotten.
	p_token->user_rc = 1;
	user_load_tokens[p_path] = p_token;
	print_lt("REQUEST: user load tokens: " + itos(user_load_tokens.size()));
}

Ref<Resource> ResourceLoader::load(const String &p_path, const String &p_type_hint, CacheMode p_cache_mode, Error *r_error) {
	if (r_error) {
		*r_error = OK;
	}

	LoadThreadMode thread_mode = LOAD_THREAD_FROM_CURRENT;
	if (WorkerThreadPool::get_singleton()->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID) {
		// If user is initiating a single-threaded load from a WorkerThreadPool task,
		// we instead spawn a new task so there's a precondition that a load in a pool task
		// is always initiated by the engine. That makes certain aspects simpler, such as
		// cyclic load detection and awaiting.
		thread_mode = LOAD_THREAD_SPAWN_SINGLE;
	}
	Ref<LoadToken> load_token = _load_start(p_path, p_type_hint, thread_mode, p_cache_mode);
	if (load_token.is_null()) {
		if (r_error) {
			*r_error = FAILED;
		}
		return Ref<Resource>();
	}

	Ref<Resource> res = _load_complete(*load_token.ptr(), r_error);
	return res;
}

Ref<ResourceLoader::LoadToken> ResourceLoader::_load_start(const String &p_path, const String &p_type_hint, LoadThreadMode p_thread_mode, CacheMode p_cache_mode, bool p_for_user) {
	String local_path = _validate_local_path(p_path);
	ERR_FAIL_COND_V(local_path.is_empty(), Ref<ResourceLoader::LoadToken>());

	bool ignoring_cache = p_cache_mode == CACHE_MODE_IGNORE || p_cache_mode == CACHE_MODE_IGNORE_DEEP;

	Ref<LoadToken> load_token;
	bool must_not_register = false;
	ThreadLoadTask *load_task_ptr = nullptr;
	{
		MutexLock thread_load_lock(thread_load_mutex);
		if (cleaning_tasks) {
			return Ref<LoadToken>();
		}

		bool replacing_cache = p_cache_mode == CACHE_MODE_REPLACE || p_cache_mode == CACHE_MODE_REPLACE_DEEP;
		if (p_for_user) {
			HashMap<String, LoadToken *>::Iterator E = user_load_tokens.find(p_path);
			if (E) {
				LoadToken *existing_user_token = E->value;
				ThreadLoadTask *existing_user_task = existing_user_token->task_if_unregistered ? existing_user_token->task_if_unregistered : thread_load_tasks.getptr(existing_user_token->local_path);
				const bool user_task_failed = existing_user_task && existing_user_task->status == THREAD_LOAD_FAILED;
				const bool user_task_loaded = existing_user_task && existing_user_task->status == THREAD_LOAD_LOADED;
				if (!user_task_failed && !(replacing_cache && user_task_loaded)) {
					return Ref<LoadToken>(_load_threaded_request_reuse_user_token(p_path));
				}
				// Existing user token has a failed or completed replacement target.
				// Do not reuse it or overwrite the existing caller's entry in user_load_tokens.
				print_verbose("load_threaded_request(): Cannot reuse stale user token for '" + p_path + "' while an uncollected request exists.");
				return Ref<LoadToken>();
			}
		}
		ThreadLoadTask *existing_task = !ignoring_cache ? thread_load_tasks.getptr(local_path) : nullptr;
		if (existing_task) {
			load_token = Ref<LoadToken>(existing_task->load_token);
			if (load_token.is_valid()) {
				bool task_failed = existing_task->status == THREAD_LOAD_FAILED;
				bool task_loaded = existing_task->status == THREAD_LOAD_LOADED;
				if (task_failed || (replacing_cache && task_loaded)) {
					// Do not reuse completed replacement targets or failed tasks.
					must_not_register = true;
				} else {
					if (p_for_user) {
						// Load task exists, with no user tokens at the moment.
						// Let's "attach" to it.
						_load_threaded_request_setup_user_token(load_token.ptr(), p_path);
					}
					return load_token;
				}
			} else {
				// The token is dying (reached 0 on another thread).
				// Ensure it's killed now so the path can be safely reused right away.
				existing_task->load_token->clear();
			}
		}

		load_token.instantiate();
		load_token->local_path = local_path;
		if (p_for_user) {
			_load_threaded_request_setup_user_token(load_token.ptr(), p_path);
		}

		//create load task
		{
			ThreadLoadTask load_task;

			load_task.load_token = load_token.ptr();
			load_task.local_path = local_path;
			load_task.type_hint = p_type_hint;
			load_task.cache_mode = p_cache_mode;
			load_task.use_sub_threads = p_thread_mode == LOAD_THREAD_DISTRIBUTE;
			if (p_cache_mode == CACHE_MODE_REUSE) {
				Ref<Resource> existing = ResourceCache::get_ref(local_path);
				if (existing.is_valid()) {
					//referencing is fine
					load_task.resource = existing;
					load_task.status = THREAD_LOAD_LOADED;
					load_task.progress = 1.0;
					if (must_not_register) {
						load_token->task_if_unregistered = memnew(ThreadLoadTask(load_task));
					} else {
						DEV_ASSERT(!thread_load_tasks.has(local_path));
						thread_load_tasks[local_path] = load_task;
					}
					return load_token;
				}
			}

			// If we want to ignore cache (or cannot reuse an existing completed/failed task), we can't add this one to the map.
			must_not_register = must_not_register || (ignoring_cache && thread_load_tasks.has(local_path));
			if (must_not_register) {
				load_token->task_if_unregistered = memnew(ThreadLoadTask(load_task));
				load_task_ptr = load_token->task_if_unregistered;
			} else {
				DEV_ASSERT(!thread_load_tasks.has(local_path));
				HashMap<String, ResourceLoader::ThreadLoadTask>::Iterator E = thread_load_tasks.insert(local_path, load_task);
				load_task_ptr = &E->value;
			}
		}

		if (curr_load_task) {
			load_task_ptr->parent_task = curr_load_task;
			curr_load_task->child_tasks.insert(load_task_ptr);
			curr_load_task->sub_tasks.insert(load_task_ptr->local_path);
		}

		if (p_thread_mode == LOAD_THREAD_FROM_CURRENT) {
			// The current thread may happen to be a thread from the pool.
			WorkerThreadPool::TaskID tid = WorkerThreadPool::get_singleton()->get_caller_task_id();
			if (tid != WorkerThreadPool::INVALID_TASK_ID) {
				load_task_ptr->task_id = tid;
			} else {
				load_task_ptr->thread_id = Thread::get_caller_id();
			}
		} else {
			load_task_ptr->task_id = WorkerThreadPool::get_singleton()->add_native_task(&ResourceLoader::_run_load_task_native, load_task_ptr);
			if (load_task_ptr->native_task_finished) {
				// Executed synchronously (e.g. when WorkerThreadPool has no worker threads).
				native_load_tasks.insert(load_task_ptr->task_id, { Ref<LoadToken>(), true });
			} else {
				native_load_tasks.insert(load_task_ptr->task_id, { load_token, false });
			}
		}
	} // MutexLock(thread_load_mutex).

	if (p_thread_mode == LOAD_THREAD_FROM_CURRENT) {
		_run_load_task(load_task_ptr);
	}

	return load_token;
}

void ResourceLoader::report_load_progress(float *r_progress, float p_progress) {
	if (r_progress) {
		*r_progress = p_progress;
	}
	if (curr_load_task && r_progress == curr_load_task_progress) {
		MutexLock lock(thread_load_mutex);
		curr_load_task->progress = p_progress;
	}
}

float ResourceLoader::_task_get_progress(ThreadLoadTask &p_load_task) {
	if (p_load_task.in_progress_check) {
		// Given the fact that any resource loaded when an outer stack frame is
		// loading another one is considered a dependency of it, for progress
		// tracking purposes, a cycle can happen if even if the original resource
		// graphs involved have none. For instance, preload() can cause this.
		return p_load_task.max_reported_progress;
	}
	p_load_task.in_progress_check = true;
	float current_progress = 0.0;
	int dep_count = p_load_task.sub_tasks.size();
	if (dep_count > 0) {
		for (const String &E : p_load_task.sub_tasks) {
			current_progress += _dependency_get_progress(E);
		}
		current_progress /= float(dep_count);
		current_progress *= 0.5;
		current_progress += p_load_task.progress * 0.5;
	} else {
		current_progress = p_load_task.progress;
	}
	p_load_task.max_reported_progress = MAX(p_load_task.max_reported_progress, current_progress);
	p_load_task.in_progress_check = false;
	return p_load_task.max_reported_progress;
}

float ResourceLoader::_dependency_get_progress(const String &p_path) {
	if (ThreadLoadTask *load_task_ptr = thread_load_tasks.getptr(p_path)) {
		return _task_get_progress(*load_task_ptr);
	} else {
		return 1.0; //assume finished loading it so it no longer exists
	}
}

ResourceLoader::ThreadLoadStatus ResourceLoader::load_threaded_get_status(const String &p_path, float *r_progress) {
	bool ensure_progress = false;
	ThreadLoadStatus status = THREAD_LOAD_IN_PROGRESS;
	{
		MutexLock thread_load_lock(thread_load_mutex);

		LoadToken *const *token_ptr = user_load_tokens.getptr(p_path);
		if (!token_ptr) {
			print_verbose("load_threaded_get_status(): No threaded load for resource path '" + p_path + "' has been initiated or its result has already been collected.");
			return THREAD_LOAD_INVALID_RESOURCE;
		}

		String local_path = _validate_local_path(p_path);
		LoadToken *load_token = *token_ptr;
		ThreadLoadTask *load_task_ptr;

		if (load_token->task_if_unregistered) {
			load_task_ptr = load_token->task_if_unregistered;
		} else {
			load_task_ptr = thread_load_tasks.getptr(local_path);
			ERR_FAIL_NULL_V_MSG(load_task_ptr, THREAD_LOAD_INVALID_RESOURCE, "Bug in ResourceLoader logic, please report.");
		}

		status = load_task_ptr->status;
		if (r_progress) {
			*r_progress = _task_get_progress(*load_task_ptr);
		}

		// Support userland polling in a loop on the main thread.
		if (Thread::is_main_thread() && status == THREAD_LOAD_IN_PROGRESS) {
			uint64_t frame = Engine::get_singleton()->get_process_frames();
			if (frame == load_task_ptr->last_progress_check_main_thread_frame) {
				ensure_progress = true;
			} else {
				load_task_ptr->last_progress_check_main_thread_frame = frame;
			}
		}
	}

	if (ensure_progress) {
		_progress_main_thread_wait();
	}

	return status;
}

Ref<Resource> ResourceLoader::load_threaded_get(const String &p_path, Error *r_error) {
	if (r_error) {
		*r_error = OK;
	}

	Ref<Resource> res;
	{
		MutexLock thread_load_lock(thread_load_mutex);

		LoadToken *const *token_ptr = user_load_tokens.getptr(p_path);
		if (!token_ptr) {
			print_verbose("load_threaded_get(): No threaded load for resource path '" + p_path + "' has been initiated or its result has already been collected.");
			if (r_error) {
				*r_error = ERR_INVALID_PARAMETER;
			}
			return Ref<Resource>();
		}

		LoadToken *load_token = *token_ptr;
		DEV_ASSERT(load_token->user_rc >= 1);
		const Ref<LoadToken> keep_token(load_token);

		// Support userland requesting on the main thread before the load is reported to be complete.
		if (Thread::is_main_thread() && !load_token->local_path.is_empty()) {
			ThreadLoadTask *load_task_ptr;

			if (load_token->task_if_unregistered) {
				load_task_ptr = load_token->task_if_unregistered;
			} else {
				load_task_ptr = thread_load_tasks.getptr(load_token->local_path);
				if (!load_task_ptr) {
					print_error("Bug in ResourceLoader logic, please report.");
					if (r_error) {
						*r_error = ERR_BUG;
					}
					return Ref<Resource>();
				}
			}

			const uint64_t wait_start = OS::get_singleton()->get_ticks_usec();
			const int thread_index = _get_loading_thread_key();
			bool wait_reported = false;
			bool only_passive = false;
			while (load_task_ptr->status == THREAD_LOAD_IN_PROGRESS && !_wait_would_lead_back(*load_task_ptr, thread_index, only_passive)) {
				if (!load_task_ptr->started_load && (loads_on_stack > 0 || load_task_ptr->task_id != 0)) {
					break;
				}
				String report;
				if (unlikely(!wait_reported && OS::get_singleton()->get_ticks_usec() - wait_start > 10000000)) {
					wait_reported = true;
					report = vformat("The main thread waits for more than 10 seconds for '%s', which thread %d loads.", load_task_ptr->local_path, load_task_ptr->thread_index);
					for (const KeyValue<int, ThreadWait> &E : thread_waiting_on) {
						report += vformat(" Thread %d waits for '%s'.", E.key, E.value.path);
					}
				}
				thread_load_lock.temp_unlock();
				if (unlikely(!report.is_empty())) {
					WARN_PRINT(report);
				}
				bool exit = !_progress_main_thread_wait();
				OS::get_singleton()->delay_usec(1000);
				if (MessageQueue::get_singleton()) {
					UnrelatedWorkScope unrelated_work;
					MessageQueue::get_singleton()->flush();
				}

				thread_load_lock.temp_relock();
				if (exit) {
					break;
				}
			}
		}

		res = _load_complete_inner(*load_token, r_error, thread_load_lock);

		if (load_token->user_rc > 0 && --load_token->user_rc == 0) {
			load_token->user_path.clear();
			user_load_tokens.erase(p_path);
			load_token->unreference();
		}
	}

	print_lt("GET: user load tokens: " + itos(user_load_tokens.size()));

	return res;
}

Ref<Resource> ResourceLoader::_load_complete(LoadToken &p_load_token, Error *r_error) {
	MutexLock thread_load_lock(thread_load_mutex);
	return _load_complete_inner(p_load_token, r_error, thread_load_lock);
}

void ResourceLoader::set_is_import_thread(bool p_import_thread) {
	import_thread = p_import_thread;
}

void ResourceLoader::notify_load_error(const String &p_err) {
	if (err_notify) {
		MessageQueue::get_main_singleton()->push_callable(callable_mp_static(err_notify).bind(p_err));
	}
}

void ResourceLoader::notify_dependency_error(const String &p_path, const String &p_dependency, const String &p_type) {
	if (dep_err_notify) {
		if (Thread::get_caller_id() == Thread::get_main_id()) {
			dep_err_notify(p_path, p_dependency, p_type);
		} else {
			MessageQueue::get_main_singleton()->push_callable(callable_mp_static(dep_err_notify).bind(p_path, p_dependency, p_type));
		}
	}
}

Ref<Resource> ResourceLoader::_load_complete_inner(LoadToken &p_load_token, Error *r_error, MutexLock<SafeBinaryMutex<BINARY_MUTEX_TAG>> &p_thread_load_lock) {
	if (r_error) {
		*r_error = OK;
	}

	ThreadLoadTask *load_task_ptr = nullptr;
	if (p_load_token.task_if_unregistered) {
		load_task_ptr = p_load_token.task_if_unregistered;
	} else {
		load_task_ptr = thread_load_tasks.getptr(p_load_token.local_path);
		if (!load_task_ptr) {
			if (r_error) {
				*r_error = ERR_BUG;
			}
			ERR_FAIL_V_MSG(Ref<Resource>(), "Bug in ResourceLoader logic, please report.");
		}
	}

	{
		ThreadLoadTask &load_task = *load_task_ptr;

		if (load_task.status == THREAD_LOAD_IN_PROGRESS) {
			DEV_ASSERT((load_task.task_id == 0) != (load_task.thread_id == 0));

			if ((load_task.task_id != 0 && load_task.task_id == WorkerThreadPool::get_singleton()->get_caller_task_id()) ||
					(load_task.thread_id != 0 && load_task.thread_id == Thread::get_caller_id()) ||
					_is_running_on_this_stack(load_task)) {
				// Load is in progress, but it's precisely this thread the one in charge.
				// That means this is a cyclic load.
				if (r_error) {
					*r_error = ERR_BUSY;
				}
				return Ref<Resource>();
			}

			bool loader_is_wtp = load_task.task_id != 0;
			if (loader_is_wtp) {
				// Loading thread is in the worker pool.
				p_thread_load_lock.temp_unlock();

				// The wtp won't let us wait on tasks that are older than us. But ResourceLoader has its own
				// deadlock detection and prevention in _run_load_task(), rely on that instead.
				_run_load_task(&load_task);

				p_thread_load_lock.temp_relock();

				DEV_ASSERT(load_task.status == THREAD_LOAD_FAILED || load_task.status == THREAD_LOAD_LOADED);
			} else if (load_task.need_wait) {
				// Loading thread is main or user thread.
				if (!load_task.cond_var) {
					load_task.cond_var = memnew(ConditionVariable);
				}
				load_task.awaiters_count++;
				const int thread_index = _get_loading_thread_key();
				const ThreadWait *outer_wait = thread_waiting_on.getptr(thread_index);
				const ThreadWait outer_wait_backup = outer_wait ? *outer_wait : ThreadWait();
				thread_waiting_on[thread_index] = _make_thread_wait(load_task, true);
				const uint64_t wait_start = OS::get_singleton()->get_ticks_usec();
				bool wait_reported = false;
				bool cyclic = false;
				do {
					bool only_passive = false;
					if (_wait_would_lead_back(load_task, thread_index, only_passive)) {
						if (only_passive) {
							cyclic = true;
							break;
						}
						for (int yielding_thread : yielders) {
							WorkerThreadPool::get_singleton()->notify_thread_yield_over(yielding_thread);
						}
					}
					if (Thread::is_main_thread()) {
						p_thread_load_lock.temp_unlock();
						_progress_main_thread_wait();
						OS::get_singleton()->delay_usec(1000);
						p_thread_load_lock.temp_relock();
					} else {
						load_task.cond_var->wait_for_usec(p_thread_load_lock, 500000);
					}
					if (unlikely(!wait_reported && load_task.need_wait && OS::get_singleton()->get_ticks_usec() - wait_start > 2000000)) {
						wait_reported = true;
						const String report = vformat("Waiting for more than 2 seconds for '%s', which thread %d loads. Loaded by the waiting thread %d: '%s'.", load_task.local_path, (int64_t)load_task.thread_id, (int64_t)Thread::get_caller_id(), curr_load_task ? curr_load_task->local_path : String());
						p_thread_load_lock.temp_unlock();
						WARN_PRINT(report);
						p_thread_load_lock.temp_relock();
					}
					DEV_ASSERT((p_load_token.task_if_unregistered || thread_load_tasks.has(p_load_token.local_path)) && p_load_token.get_reference_count());
				} while (load_task.need_wait);
				_restore_thread_wait(thread_index, outer_wait_backup);
				load_task.awaiters_count--;
				if (load_task.awaiters_count == 0) {
					memdelete(load_task.cond_var);
					load_task.cond_var = nullptr;
				}
				if (cyclic) {
					if (r_error) {
						*r_error = ERR_BUSY;
					}
					return Ref<Resource>();
				}

				DEV_ASSERT(load_task.status == THREAD_LOAD_FAILED || load_task.status == THREAD_LOAD_LOADED);
			}
		}

		if (cleaning_tasks) {
			load_task.resource = Ref<Resource>();
			load_task.error = FAILED;
		}
	}

	Ref<Resource> resource = load_task_ptr->resource;
	if (r_error) {
		*r_error = load_task_ptr->error;
	}

	if (resource.is_valid()) {
		if (load_task_ptr->parent_task) {
			if (!load_task_ptr->connections_propagated) {
				// A task awaiting another => Let the awaiter accumulate the resource changed connections.
				DEV_ASSERT(load_task_ptr->parent_task != load_task_ptr);
				for (const ThreadLoadTask::ResourceChangedConnection &rcc : load_task_ptr->resource_changed_connections) {
					load_task_ptr->parent_task->resource_changed_connections.push_back(rcc);
				}
				for (const Ref<Resource> &dependency : load_task_ptr->resource_dependencies) {
					load_task_ptr->parent_task->resource_dependencies.push_back(dependency);
				}
				load_task_ptr->resource_changed_connections.clear();
				load_task_ptr->resource_dependencies.clear();
				load_task_ptr->connections_propagated = true;
			}
		} else {
			LocalVector<ThreadLoadTask::ResourceChangedConnection> connections = std::move(load_task_ptr->resource_changed_connections);
			p_thread_load_lock.temp_unlock();

			// A leaf task being awaited => Propagate the resource changed connections.
			if (Thread::is_main_thread()) {
				// On the main thread it's safe to migrate the connections to the standard signal mechanism.
				_connect_on_main_thread(connections);
			} else {
				// On non-main threads, we have to queue and call it done when processed.
				if (!connections.is_empty()) {
					if (import_thread) {
						for (const ThreadLoadTask::ResourceChangedConnection &rcc : connections) {
							if (rcc.callable.is_valid()) {
								MessageQueue::get_main_singleton()->push_callable(callable_mp(rcc.source, &Resource::connect_changed).bind(rcc.callable, rcc.flags));
							}
						}
					} else {
						Semaphore done;
						{
							MutexLock lock(main_thread_connections_mutex);
							main_thread_connections.push_back({ &connections, &done });
						}
						Error queue_err = MessageQueue::get_main_singleton()->push_callable(callable_mp_static(&ResourceLoader::_flush_main_thread_connections));
						if (queue_err != OK) {
							bool removed = false;
							{
								MutexLock lock(main_thread_connections_mutex);
								for (uint32_t i = main_thread_connections.size(); i > 0; i--) {
									if (main_thread_connections[i - 1].done == &done) {
										main_thread_connections.remove_at(i - 1);
										removed = true;
										break;
									}
								}
							}
							if (removed) {
								if (r_error && *r_error == OK) {
									*r_error = queue_err;
								}
								ERR_PRINT(vformat("Failed to queue main-thread resource changed connections (error %d).", (int)queue_err));
							} else {
								// Main thread already claimed this entry and will post `done`.
								done.wait();
							}
						} else {
							done.wait();
						}
					}
				}
			}

			p_thread_load_lock.temp_relock();
		}
	}

	return resource;
}

bool ResourceLoader::_ensure_load_progress() {
	// Some servers may need a new engine iteration to allow the load to progress.
	// Since the only known one is the rendering server (in single thread mode), let's keep it simple and just sync it.
	// This may be refactored in the future to support other servers and have less coupling.
	if (OS::get_singleton()->is_separate_thread_rendering_enabled()) {
		return false; // Not needed.
	}
	RenderingServer::get_singleton()->sync();
	return true;
}

void ResourceLoader::resource_changed_connect(Resource *p_source, const Callable &p_callable, uint32_t p_flags) {
	print_lt(vformat("%d\t%ud:%s\t" FUNCTION_STR "\t%d", Thread::get_caller_id(), p_source->get_instance_id(), p_source->get_class(), p_callable.get_object_id()));

	MutexLock lock(thread_load_mutex);

	for (const ThreadLoadTask::ResourceChangedConnection &rcc : curr_load_task->resource_changed_connections) {
		if (unlikely(rcc.source == p_source && rcc.callable == p_callable)) {
			return;
		}
	}

	ThreadLoadTask::ResourceChangedConnection rcc;
	rcc.source = p_source;
	rcc.callable = p_callable;
	rcc.flags = p_flags;
	curr_load_task->resource_changed_connections.push_back(rcc);
	curr_load_task->resource_dependencies.push_back(p_source);
}

void ResourceLoader::resource_changed_disconnect(Resource *p_source, const Callable &p_callable) {
	print_lt(vformat("%d\t%ud:%s\t" FUNCTION_STR "t%d", Thread::get_caller_id(), p_source->get_instance_id(), p_source->get_class(), p_callable.get_object_id()));

	MutexLock lock(thread_load_mutex);

	for (uint32_t i = 0; i < curr_load_task->resource_changed_connections.size(); ++i) {
		const ThreadLoadTask::ResourceChangedConnection &rcc = curr_load_task->resource_changed_connections[i];
		if (unlikely(rcc.source == p_source && rcc.callable == p_callable)) {
			curr_load_task->resource_dependencies.erase(p_source);
			curr_load_task->resource_changed_connections.remove_at_unordered(i);
			return;
		}
	}
}

void ResourceLoader::resource_changed_emit(Resource *p_source) {
	print_lt(vformat("%d\t%ud:%s\t" FUNCTION_STR, Thread::get_caller_id(), p_source->get_instance_id(), p_source->get_class()));

	LocalVector<Callable> callables;
	Ref<Resource> source_ref;
	{
		MutexLock lock(thread_load_mutex);

		for (const ThreadLoadTask::ResourceChangedConnection &rcc : curr_load_task->resource_changed_connections) {
			if (unlikely(rcc.source == p_source)) {
				callables.push_back(rcc.callable);
			}
		}
		if (!callables.is_empty()) {
			source_ref = p_source;
		}
	}

	for (const Callable &callable : callables) {
		callable.call();
	}
}

Ref<Resource> ResourceLoader::ensure_resource_ref_override_for_outer_load(const String &p_path, const String &p_res_type) {
	ERR_FAIL_COND_V(load_nesting == 0, Ref<Resource>()); // It makes no sense to use this from nesting level 0.
	const String &local_path = _validate_local_path(p_path);
	HashMap<String, Ref<Resource>> &overrides = res_ref_overrides[load_nesting - 1];
	HashMap<String, Ref<Resource>>::Iterator E = overrides.find(local_path);
	if (E) {
		return E->value;
	} else {
		Object *obj = ClassDB::instantiate(p_res_type);
		ERR_FAIL_NULL_V(obj, Ref<Resource>());
		Ref<Resource> res(obj);
		if (res.is_null()) {
			memdelete(obj);
			ERR_FAIL_V(Ref<Resource>());
		}
		overrides[local_path] = res;
		return res;
	}
}

Ref<Resource> ResourceLoader::get_resource_ref_override(const String &p_path) {
	DEV_ASSERT(p_path == _validate_local_path(p_path));
	HashMap<int, HashMap<String, Ref<Resource>>>::Iterator E = res_ref_overrides.find(load_nesting);
	if (!E) {
		return nullptr;
	}
	HashMap<String, Ref<Resource>>::Iterator F = E->value.find(p_path);
	if (!F) {
		return nullptr;
	}

	return F->value;
}

bool ResourceLoader::exists(const String &p_path, const String &p_type_hint) {
	String local_path = _validate_local_path(p_path);

	if (ResourceCache::has(local_path)) {
		return true; // If cached, it probably exists
	}

	String path = _path_remap(local_path);

	// Try all loaders and pick the first match for the type hint
	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(path, p_type_hint)) {
			continue;
		}

		if (loader[i]->exists(path)) {
			return true;
		}
	}

	return false;
}

void ResourceLoader::add_resource_format_loader(Ref<ResourceFormatLoader> p_format_loader, bool p_at_front) {
	ERR_FAIL_COND(p_format_loader.is_null());
	ERR_FAIL_COND(loader_count >= MAX_LOADERS);

	if (p_at_front) {
		for (int i = loader_count; i > 0; i--) {
			loader[i] = loader[i - 1];
		}
		loader[0] = p_format_loader;
		loader_count++;
	} else {
		loader[loader_count++] = p_format_loader;
	}
}

void ResourceLoader::remove_resource_format_loader(Ref<ResourceFormatLoader> p_format_loader) {
	ERR_FAIL_COND(p_format_loader.is_null());

	// Find loader
	int i = 0;
	for (; i < loader_count; ++i) {
		if (loader[i] == p_format_loader) {
			break;
		}
	}

	ERR_FAIL_COND(i >= loader_count); // Not found

	// Shift next loaders up
	for (; i < loader_count - 1; ++i) {
		loader[i] = loader[i + 1];
	}
	loader[loader_count - 1].unref();
	--loader_count;
}

String ResourceLoader::get_import_group_file(const String &p_path) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->get_import_group_file(p_path);
	}

	return String(); //not found
}

bool ResourceLoader::is_import_valid(const String &p_path) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->is_import_valid(p_path);
	}

	return false; //not found
}

bool ResourceLoader::is_imported(const String &p_path) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->is_imported(p_path);
	}

	return false; //not found
}

void ResourceLoader::get_dependencies(const String &p_path, List<String> *p_dependencies, bool p_add_types) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		loader[i]->get_dependencies(local_path, p_dependencies, p_add_types);
	}
}

Error ResourceLoader::rename_dependencies(const String &p_path, const HashMap<String, String> &p_map) {
	String local_path = _path_remap(_validate_local_path(p_path));

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->rename_dependencies(local_path, p_map);
	}

	return OK; // ??
}

void ResourceLoader::get_classes_used(const String &p_path, HashSet<StringName> *r_classes) {
	String local_path = _validate_local_path(p_path);

	for (int i = 0; i < loader_count; i++) {
		if (!loader[i]->recognize_path(local_path)) {
			continue;
		}

		return loader[i]->get_classes_used(p_path, r_classes);
	}
}

String ResourceLoader::get_resource_type(const String &p_path) {
	String local_path = _validate_local_path(p_path);

	for (int i = 0; i < loader_count; i++) {
		String result = loader[i]->get_resource_type(local_path);
		if (!result.is_empty()) {
			return result;
		}
	}

	return "";
}

String ResourceLoader::get_resource_script_class(const String &p_path) {
	String local_path = _validate_local_path(p_path);

	for (int i = 0; i < loader_count; i++) {
		String result = loader[i]->get_resource_script_class(local_path);
		if (!result.is_empty()) {
			return result;
		}
	}

	return "";
}

ResourceUID::ID ResourceLoader::get_resource_uid(const String &p_path) {
	const String local_path = _validate_local_path(p_path);
	if (!Engine::get_singleton()->is_editor_hint()) {
		return ResourceUID::get_singleton()->get_path_id(local_path);
	}

	for (int i = 0; i < loader_count; i++) {
		ResourceUID::ID id = loader[i]->get_resource_uid(local_path);
		if (id != ResourceUID::INVALID_ID) {
			return id;
		}
	}

	return ResourceUID::INVALID_ID;
}

bool ResourceLoader::should_create_uid_file(const String &p_path) {
	const String local_path = _validate_local_path(p_path);
	if (FileAccess::exists(local_path + ".uid")) {
		return false;
	}

	for (int i = 0; i < loader_count; i++) {
		if (loader[i]->recognize_path(local_path)) {
			return !loader[i]->has_custom_uid_support();
		}
	}
	return false;
}

String ResourceLoader::_path_remap(const String &p_path, bool *r_translation_remapped) {
	String new_path = p_path;

	if (translation_remaps.has(p_path)) {
		// translation_remaps has the following format:
		//   { "res://path.png": PackedStringArray( "res://path-ru.png:ru", "res://path-de.png:de" ) }

		// To find the path of the remapped resource, we extract the locale name after
		// the last ':' to match the project locale.

		// An extra remap may still be necessary afterwards due to the text -> binary converter on export.

		String locale = TranslationServer::get_singleton()->get_locale();
		ERR_FAIL_COND_V_MSG(locale.length() < 2, p_path, vformat("Could not remap path '%s' for translation as configured locale '%s' is invalid.", p_path, locale));

		Vector<String> &res_remaps = *translation_remaps.getptr(new_path);

		int best_score = 0;
		for (int i = 0; i < res_remaps.size(); i++) {
			int split = res_remaps[i].rfind_char(':');
			if (split == -1) {
				continue;
			}
			String l = res_remaps[i].substr(split + 1).strip_edges();
			int score = TranslationServer::get_singleton()->compare_locales(locale, l);
			if (score > 0 && score >= best_score) {
				new_path = res_remaps[i].left(split);
				best_score = score;
				if (score == 10) {
					break; // Exact match, skip the rest.
				}
			}
		}

		if (r_translation_remapped) {
			*r_translation_remapped = true;
		}

		// Fallback to p_path if new_path does not exist.
		if (!FileAccess::exists(new_path + ".import") &&
				!FileAccess::exists(new_path + ".remap") &&
				!FileAccess::exists(new_path)) {
			WARN_PRINT(vformat("Translation remap '%s' does not exist. Falling back to '%s'.", new_path, p_path));
			new_path = p_path;
		}
	}

	// Usually, there's no remap file and FileAccess::exists() is faster than FileAccess::open().
	new_path = ResourceUID::ensure_path(new_path);
	if (FileAccess::exists(new_path + ".remap")) {
		Error err;
		Ref<FileAccess> f = FileAccess::open(new_path + ".remap", FileAccess::READ, &err);
		if (f.is_valid()) {
			VariantParser::StreamFile stream;
			stream.f = f;

			String assign;
			Variant value;
			VariantParser::Tag next_tag;

			int lines = 0;
			String error_text;
			while (true) {
				assign = Variant();
				next_tag.fields.clear();
				next_tag.name = String();

				err = VariantParser::parse_tag_assign_eof(&stream, lines, error_text, next_tag, assign, value, nullptr, true);
				if (err == ERR_FILE_EOF) {
					break;
				} else if (err != OK) {
					ERR_PRINT(vformat("Parse error: %s.remap:%d error: %s.", p_path, lines, error_text));
					break;
				}

				if (assign == "path") {
					new_path = value;
					break;
				} else if (next_tag.name != "remap") {
					break;
				}
			}
		}
	}

	return new_path;
}

String ResourceLoader::import_remap(const String &p_path) {
	if (ResourceFormatImporter::get_singleton()->recognize_path(p_path)) {
		return ResourceFormatImporter::get_singleton()->get_internal_resource_path(p_path);
	}

	return p_path;
}

String ResourceLoader::path_remap(const String &p_path) {
	return _path_remap(p_path);
}

void ResourceLoader::reload_translation_remaps() {
	List<Resource *> to_reload;

	{
		MutexLock lock(ResourceCache::lock);
		for (Resource &remapped : remapped_list) {
			to_reload.push_back(&remapped);
		}
	}

	//now just make sure to not delete any of these resources while changing locale..
	while (to_reload.front()) {
		to_reload.front()->get()->reload_from_file();
		to_reload.pop_front();
	}
}

void ResourceLoader::load_translation_remaps() {
	if (!ProjectSettings::get_singleton()->has_setting("internationalization/locale/translation_remaps")) {
		return;
	}

	Dictionary remaps = GLOBAL_GET("internationalization/locale/translation_remaps");
	for (const KeyValue<Variant, Variant> &kv : remaps) {
		Array langs = kv.value;
		Vector<String> lang_remaps;
		lang_remaps.resize(langs.size());
		String *lang_remaps_ptrw = lang_remaps.ptrw();
		for (const Variant &lang : langs) {
			*lang_remaps_ptrw++ = lang;
		}

		translation_remaps[String(kv.key)] = lang_remaps;
	}
}

void ResourceLoader::clear_translation_remaps() {
	translation_remaps.clear();
	while (remapped_list.first() != nullptr) {
		remapped_list.remove(remapped_list.first());
	}
}

void ResourceLoader::clear_thread_load_tasks() {
	ERR_FAIL_COND(!Thread::is_main_thread());

	MutexLock thread_load_lock(thread_load_mutex);
	cleaning_tasks = true;

	while (true) {
		bool none_running = true;
		for (int yielding_thread : yielders) {
			WorkerThreadPool::get_singleton()->notify_thread_yield_over(yielding_thread);
		}
		if (thread_load_tasks.size()) {
			for (KeyValue<String, ResourceLoader::ThreadLoadTask> &E : thread_load_tasks) {
				if (E.value.status == THREAD_LOAD_IN_PROGRESS) {
					if (E.value.cond_var && E.value.need_wait) {
						E.value.cond_var->notify_all();
					}
					E.value.need_wait = false;
					none_running = false;
				}
			}
		}
		if (none_running && native_load_tasks.is_empty()) {
			break;
		}

		thread_load_lock.temp_unlock();

		_progress_main_thread_wait();
		if (MessageQueue::get_singleton()) {
			MessageQueue::get_singleton()->flush();
		}
		CRASH_COND_MSG(!_clear_finished_load_tasks(), "Resource loader shutdown cannot reclaim an exclusively owned native task.");

		OS::get_singleton()->delay_usec(1000);

		thread_load_lock.temp_relock();
	}

	while (user_load_tokens.begin()) {
		LoadToken *user_token = user_load_tokens.begin()->value;
		user_load_tokens.remove(user_load_tokens.begin());
		DEV_ASSERT(user_token->user_rc > 0 && !user_token->user_path.is_empty());
		user_token->user_path.clear();
		user_token->user_rc = 0;
		thread_load_lock.temp_unlock();
		if (user_token->unreference()) {
			memdelete(user_token);
		}
		thread_load_lock.temp_relock();
	}

	thread_waiting_on.clear();
	// yielders is already guaranteed to be empty now

	cleaning_tasks = false;
}

void ResourceLoader::set_load_callback(ResourceLoadedCallback p_callback) {
	_loaded_callback = p_callback;
}

ResourceLoadedCallback ResourceLoader::_loaded_callback = nullptr;

Ref<ResourceFormatLoader> ResourceLoader::_find_custom_resource_format_loader(const String &p_path) {
	for (int i = 0; i < loader_count; ++i) {
		if (loader[i]->get_script_instance() && loader[i]->get_script_instance()->get_script()->get_path() == p_path) {
			return loader[i];
		}
	}
	return Ref<ResourceFormatLoader>();
}

bool ResourceLoader::add_custom_resource_format_loader(const String &p_script_path) {
	if (_find_custom_resource_format_loader(p_script_path).is_valid()) {
		return false;
	}

	Ref<Resource> res = ResourceLoader::load(p_script_path);
	ERR_FAIL_COND_V(res.is_null(), false);
	ERR_FAIL_COND_V(!res->is_class("Script"), false);

	Ref<Script> s = res;
	StringName ibt = s->get_instance_base_type();
	bool valid_type = ClassDB::is_parent_class(ibt, "ResourceFormatLoader");
	ERR_FAIL_COND_V_MSG(!valid_type, false, vformat("Failed to add a custom resource loader, script '%s' does not inherit 'ResourceFormatLoader'.", p_script_path));

	Object *obj = ClassDB::instantiate(ibt);
	ERR_FAIL_NULL_V_MSG(obj, false, vformat("Failed to add a custom resource loader, cannot instantiate '%s'.", ibt));

	Ref<ResourceFormatLoader> crl = Object::cast_to<ResourceFormatLoader>(obj);
	crl->set_script(s);
	ResourceLoader::add_resource_format_loader(crl);

	return true;
}

void ResourceLoader::set_create_missing_resources_if_class_unavailable(bool p_enable) {
	create_missing_resources_if_class_unavailable = p_enable;
}

void ResourceLoader::add_custom_loaders() {
	// Custom loaders registration exploits global class names

	String custom_loader_base_class = ResourceFormatLoader::get_class_static();

	LocalVector<StringName> global_classes;
	ScriptServer::get_global_class_list(global_classes);

	for (const StringName &class_name : global_classes) {
		StringName base_class = ScriptServer::get_global_class_native_base(class_name);

		if (base_class == custom_loader_base_class) {
			String path = ScriptServer::get_global_class_path(class_name);
			add_custom_resource_format_loader(path);
		}
	}
}

void ResourceLoader::remove_custom_loaders() {
	Vector<Ref<ResourceFormatLoader>> custom_loaders;
	for (int i = 0; i < loader_count; ++i) {
		if (loader[i]->get_script_instance()) {
			custom_loaders.push_back(loader[i]);
		}
	}

	for (int i = 0; i < custom_loaders.size(); ++i) {
		remove_resource_format_loader(custom_loaders[i]);
	}
}

bool ResourceLoader::is_cleaning_tasks() {
	MutexLock lock(thread_load_mutex);
	return cleaning_tasks;
}

Vector<String> ResourceLoader::list_directory(const String &p_directory) {
	RBSet<String> files_found;
	Ref<DirAccess> dir = DirAccess::open(p_directory);
	if (dir.is_null()) {
		return Vector<String>();
	}

	Error err = dir->list_dir_begin();
	if (err != OK) {
		return Vector<String>();
	}

	String d = dir->get_next();
	while (!d.is_empty()) {
		bool recognized = false;
		if (dir->current_is_dir()) {
			if (d != "." && d != "..") {
				d += "/";
				recognized = true;
			}
		} else {
			if (d.ends_with(".import") || d.ends_with(".remap") || d.ends_with(".uid")) {
				d = d.substr(0, d.rfind_char('.'));
			}

			if (d.ends_with(".gdc")) {
				d = d.substr(0, d.rfind_char('.'));
				d += ".gd";
			}

			const String full_path = p_directory.path_join(d);
			// Try all loaders and pick the first match for the type hint.
			for (int i = 0; i < loader_count; i++) {
				if (loader[i]->recognize_path(full_path)) {
					recognized = true;
					break;
				}
			}
		}

		if (recognized) {
			files_found.insert(d);
		}
		d = dir->get_next();
	}

	Vector<String> ret;
	for (const String &f : files_found) {
		ret.push_back(f);
	}

	return ret;
}

void ResourceLoader::initialize() {
	WorkerThreadPool::set_main_thread_wait_callback(&ResourceLoader::_progress_main_thread_pool_wait);
}

void ResourceLoader::finalize() {
	WorkerThreadPool::set_main_thread_wait_callback(nullptr);
}

ResourceLoadErrorNotify ResourceLoader::err_notify = nullptr;
DependencyErrorNotify ResourceLoader::dep_err_notify = nullptr;

bool ResourceLoader::create_missing_resources_if_class_unavailable = false;
bool ResourceLoader::abort_on_missing_resource = true;
bool ResourceLoader::timestamp_on_load = false;

thread_local bool ResourceLoader::import_thread = false;
thread_local int ResourceLoader::load_nesting = 0;
thread_local HashMap<int, HashMap<String, Ref<Resource>>> ResourceLoader::res_ref_overrides;
thread_local ResourceLoader::ThreadLoadTask *ResourceLoader::curr_load_task = nullptr;
thread_local float *ResourceLoader::curr_load_task_progress = nullptr;
thread_local const ResourceLoader::RunningLoad *ResourceLoader::running_loads = nullptr;
thread_local int ResourceLoader::loads_on_stack = 0;

SafeBinaryMutex<ResourceLoader::BINARY_MUTEX_TAG> &_get_res_loader_mutex() {
	return ResourceLoader::thread_load_mutex;
}

template <>
thread_local SafeBinaryMutex<ResourceLoader::BINARY_MUTEX_TAG>::TLSData SafeBinaryMutex<ResourceLoader::BINARY_MUTEX_TAG>::tls_data(_get_res_loader_mutex());
SafeBinaryMutex<ResourceLoader::BINARY_MUTEX_TAG> ResourceLoader::thread_load_mutex;
HashMap<String, ResourceLoader::ThreadLoadTask> ResourceLoader::thread_load_tasks;
HashMap<WorkerThreadPool::TaskID, ResourceLoader::NativeLoadTask> ResourceLoader::native_load_tasks;
HashMap<int, ResourceLoader::ThreadWait> ResourceLoader::thread_waiting_on;
LocalVector<int> ResourceLoader::yielders;
BinaryMutex ResourceLoader::main_thread_connections_mutex;
LocalVector<ResourceLoader::MainThreadConnections> ResourceLoader::main_thread_connections;

bool ResourceLoader::cleaning_tasks = false;

HashMap<String, ResourceLoader::LoadToken *> ResourceLoader::user_load_tokens;

SelfList<Resource>::List ResourceLoader::remapped_list;
HashMap<String, Vector<String>> ResourceLoader::translation_remaps;

ResourceLoaderImport ResourceLoader::import = nullptr;
