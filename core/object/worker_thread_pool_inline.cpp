/**************************************************************************/
/*  worker_thread_pool_inline.cpp                                         */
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

void WorkerThreadPool::_complete_single_task_locked(Task *p_task, uint32_t p_exclude_waiting_users) {
	p_task->completed = true;
	p_task->pool_thread_index = -1;
	if (p_task->waiting_user > p_exclude_waiting_users) {
		p_task->done_semaphore.post(p_task->waiting_user - p_exclude_waiting_users);
	}
	for (uint32_t i = 0; i < threads.size(); i++) {
		if (threads[i].awaited_task == p_task) {
			threads[i].cond_var.notify_one();
			threads[i].signaled = true;
		}
	}
}

Error WorkerThreadPool::wait_for_task_completion_or_run_inline(TaskID p_task_id) {
	task_mutex.lock();
	Task **taskp = tasks.getptr(p_task_id);
	if (!taskp) {
		task_mutex.unlock();
		ERR_FAIL_V_MSG(ERR_INVALID_PARAMETER, "Invalid Task ID");
	}
	Task *task = *taskp;
	if (!task->completed && task->native_func != nullptr && task->group == nullptr && !task->low_priority && task->task_elem.in_list()) {
		task->task_elem.remove_from_list();
		task->waiting_user++;
		void (*fn)(void *) = task->native_func;
		void *ud = task->native_func_userdata;
		task_mutex.unlock();

		fn(ud);

		task_mutex.lock();
		_complete_single_task_locked(task, 1);
		task->waiting_user--;
		if (task->waiting_pool == 0 && task->waiting_user == 0) {
			tasks.erase(p_task_id);
			task_allocator.free(task);
		}
		task_mutex.unlock();
		return OK;
	}
	task_mutex.unlock();
	return wait_for_task_completion(p_task_id);
}

uint32_t WorkerThreadPool::run_finished_queued_tasks(void (*p_func)(void *), bool (*p_is_finished)(void *)) {
	LocalVector<void *> finished;
	MutexLock<BinaryMutex> lock(task_mutex);
	for (SelfList<Task> *E = task_queue.first(); E;) {
		SelfList<Task> *next = E->next();
		Task *task = E->self();
		if (task->native_func == p_func && task->group == nullptr && !task->low_priority && !task->awaited && p_is_finished(task->native_func_userdata)) {
			task_queue.remove(E);
			finished.push_back(task->native_func_userdata);
			_complete_single_task_locked(task, 0);
		}
		E = next;
	}
	if (finished.is_empty()) {
		return 0;
	}

	_wake_unregistered_threads_if_drained();

	lock.temp_unlock();
	for (void *userdata : finished) {
		p_func(userdata);
	}
	lock.temp_relock();
	return finished.size();
}
