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
	LocalVector<Task *> finished;
	MutexLock<BinaryMutex> lock(task_mutex);
	for (SelfList<Task> *E = task_queue.first(); E;) {
		SelfList<Task> *next = E->next();
		Task *task = E->self();
		if (task->native_func == p_func && task->group == nullptr && !task->low_priority && !task->awaited && p_is_finished(task->native_func_userdata)) {
			task_queue.remove(E);
			finished.push_back(task);
		}
		E = next;
	}
	if (finished.is_empty()) {
		return 0;
	}

	lock.temp_unlock();
	for (Task *task : finished) {
		p_func(task->native_func_userdata);
	}
	lock.temp_relock();

	for (Task *task : finished) {
		_complete_single_task_locked(task, 0);
	}
	_wake_unregistered_threads_if_drained();
	return finished.size();
}
