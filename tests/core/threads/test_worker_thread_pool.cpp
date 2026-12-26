/**************************************************************************/
/*  test_worker_thread_pool.cpp                                           */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_worker_thread_pool)

#include "core/object/callable_mp.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"
#include "core/os/thread.h"

namespace TestWorkerThreadPool {

static LocalVector<SafeNumeric<int>> counter;
static SafeFlag exit;

static void static_test(void *p_arg) {
	counter[(uint64_t)p_arg].increment();
	counter[0].add(2);
}
static void static_callable_test() {
	counter[0].sub(2);
}
TEST_CASE("[WorkerThreadPool] Process threads using individual tasks") {
	for (int iterations = 0; iterations < 500; iterations++) {
		const int count = Math::pow(2.0f, Math::random(0.0f, 5.0f));
		const bool low_priority = Math::rand() % 2;

		LocalVector<WorkerThreadPool::TaskID> tasks1;
		LocalVector<WorkerThreadPool::TaskID> tasks2;
		tasks1.resize(count);
		tasks2.resize(count);

		counter.clear();
		counter.resize(count);
		for (int i = 0; i < count; i++) {
			tasks1[i] = WorkerThreadPool::get_singleton()->add_native_task(static_test, (void *)(uintptr_t)i, low_priority);
			tasks2[i] = WorkerThreadPool::get_singleton()->add_task(callable_mp_static(static_callable_test), !low_priority);
		}
		for (int i = 0; i < count; i++) {
			WorkerThreadPool::get_singleton()->wait_for_task_completion(tasks1[i]);
			WorkerThreadPool::get_singleton()->wait_for_task_completion(tasks2[i]);
		}

		bool all_run_once = true;
		for (int i = 0; i < count; i++) {
			//Reduce number of check messages
			all_run_once &= counter[i].get() == 1;
		}
		CHECK(all_run_once);
	}
}

static void static_group_test(void *p_arg, uint32_t p_index) {
	counter[p_index].increment();
	counter[0].add((uintptr_t)p_arg);
}
static void static_callable_group_test(uint32_t p_index) {
	counter[p_index].increment();
	counter[0].sub(2);
}
TEST_CASE("[WorkerThreadPool] Process elements using group tasks") {
	for (int iterations = 0; iterations < 500; iterations++) {
		const int count = Math::pow(2.0f, Math::random(0.0f, 5.0f));
		const int tasks = Math::pow(2.0f, Math::random(0.0f, 5.0f));
		const bool low_priority = Math::rand() % 2;

		counter.clear();
		counter.resize(count);
		WorkerThreadPool::GroupID group1 = WorkerThreadPool::get_singleton()->add_native_group_task(static_group_test, (void *)2, count, tasks, !low_priority);
		WorkerThreadPool::GroupID group2 = WorkerThreadPool::get_singleton()->add_group_task(callable_mp_static(static_callable_group_test), count, tasks, low_priority);
		WorkerThreadPool::get_singleton()->wait_for_group_task_completion(group1);
		WorkerThreadPool::get_singleton()->wait_for_group_task_completion(group2);

		bool all_run_once = true;
		for (int i = 0; i < count; i++) {
			//Reduce number of check messages
			all_run_once &= counter[i].get() == 2;
		}
		CHECK(all_run_once);
	}
}

static void static_test_daemon(void *p_arg) {
	while (!exit.is_set()) {
		counter[0].add(1);
		WorkerThreadPool::get_singleton()->yield();
	}
}

static void static_busy_task(void *p_arg) {
	while (!exit.is_set()) {
		OS::get_singleton()->delay_usec(1);
	}
}

static void static_legit_task(void *p_arg) {
	*((bool *)p_arg) = counter[0].get() > 0;
	counter[1].add(1);
}

static void static_count_and_be_busy(void *p_arg) {
	counter[(uint64_t)p_arg].increment();
	static_busy_task(nullptr);
}

TEST_CASE("[WorkerThreadPool] A low priority task that is awaited does not stand in line") {
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	exit.clear();
	counter.clear();
	counter.resize(3);
	LocalVector<WorkerThreadPool::TaskID> task_ids;
	for (int i = 0; i < pool->get_thread_count(); i++) {
		task_ids.push_back(pool->add_native_task(static_busy_task, nullptr, false));
	}
	const WorkerThreadPool::TaskID first = pool->add_native_task(static_count_and_be_busy, (void *)1, false);
	const WorkerThreadPool::TaskID second = pool->add_native_task(static_count_and_be_busy, (void *)2, false);
	task_ids.push_back(first);
	task_ids.push_back(second);

	CHECK_FALSE(pool->start_awaited_task(first));
	OS::get_singleton()->delay_usec(20000);
	CHECK(counter[1].get() == 0);

	WorkerThreadPool::set_max_awaited_threads(1);
	CHECK(pool->start_awaited_task(first));
	for (int i = 0; i < 5000 && counter[1].get() == 0; i++) {
		OS::get_singleton()->delay_usec(1000);
	}
	CHECK(counter[1].get() == 1);
	CHECK(pool->start_awaited_task(first));
	CHECK_FALSE(pool->start_awaited_task(second));
	CHECK(counter[2].get() == 0);

	exit.set();
	for (WorkerThreadPool::TaskID task_id : task_ids) {
		pool->wait_for_task_completion(task_id);
	}
	WorkerThreadPool::set_max_awaited_threads(0);
	CHECK(counter[1].get() == 1);
	CHECK(counter[2].get() == 1);
	CHECK(pool->start_awaited_task(second));
}

TEST_CASE("[WorkerThreadPool] Run a yielding daemon as the only hope for other tasks to run") {
	exit.clear();
	counter.clear();
	counter.resize(2);

	WorkerThreadPool::TaskID daemon_task_id = WorkerThreadPool::get_singleton()->add_native_task(static_test_daemon, nullptr, true);

	int num_threads = WorkerThreadPool::get_singleton()->get_thread_count();

	// Keep all the other threads busy.
	LocalVector<WorkerThreadPool::TaskID> task_ids;
	for (int i = 0; i < num_threads - 1; i++) {
		task_ids.push_back(WorkerThreadPool::get_singleton()->add_native_task(static_busy_task, nullptr, true));
	}

	LocalVector<bool> legit_task_needed_yield;
	int legit_tasks_count = num_threads * 4;
	legit_task_needed_yield.resize(legit_tasks_count);
	for (int i = 0; i < legit_tasks_count; i++) {
		legit_task_needed_yield[i] = false;
		task_ids.push_back(WorkerThreadPool::get_singleton()->add_native_task(static_legit_task, &legit_task_needed_yield[i], i >= legit_tasks_count / 2));
	}

	while (counter[1].get() != legit_tasks_count) {
		OS::get_singleton()->delay_usec(1);
	}

	exit.set();
	for (uint32_t i = 0; i < task_ids.size(); i++) {
		WorkerThreadPool::get_singleton()->wait_for_task_completion(task_ids[i]);
	}
	WorkerThreadPool::get_singleton()->notify_yield_over(daemon_task_id);
	WorkerThreadPool::get_singleton()->wait_for_task_completion(daemon_task_id);

	CHECK_MESSAGE(counter[0].get() > 0, "Daemon task should have looped at least once.");
	CHECK_MESSAGE(counter[1].get() == legit_tasks_count, "All legit tasks should have been able to run.");

	bool all_needed_yield = true;
	for (int i = 0; i < legit_tasks_count; i++) {
		if (!legit_task_needed_yield[i]) {
			all_needed_yield = false;
			break;
		}
	}
	CHECK_MESSAGE(all_needed_yield, "All legit tasks should have needed the daemon yielding to run.");
}

static SafeFlag low_priority_started;
static SafeFlag low_priority_release;
static SafeFlag exit_languages_started;
static SafeFlag exit_languages_done;

static void static_low_priority_blocker(void *p_arg) {
	low_priority_started.set();
	while (!low_priority_release.is_set()) {
		OS::get_singleton()->delay_usec(100);
	}
}

static void static_noop_task(void *p_arg) {
}

static void static_noop_group_task(void *p_arg, uint32_t p_index) {
}

static void static_exit_languages(void *p_pool) {
	exit_languages_started.set();
	((WorkerThreadPool *)p_pool)->exit_languages_threads();
	exit_languages_done.set();
}

static bool wait_for_flag(const SafeFlag &p_flag, uint64_t p_usec) {
	const uint64_t end = OS::get_singleton()->get_ticks_usec() + p_usec;
	while (!p_flag.is_set() && OS::get_singleton()->get_ticks_usec() < end) {
		OS::get_singleton()->delay_usec(1000);
	}
	return p_flag.is_set();
}

TEST_CASE("[WorkerThreadPool] Exiting languages ends once queued low priority tasks have run") {
	low_priority_started.clear();
	low_priority_release.clear();
	exit_languages_started.clear();
	exit_languages_done.clear();

	WorkerThreadPool pool(false);
	pool.init(4, 0.25);

	pool.add_native_task(static_low_priority_blocker, nullptr, false);
	for (int i = 0; i < 3; i++) {
		pool.add_native_task(static_noop_task, nullptr, false);
	}
	const bool started = wait_for_flag(low_priority_started, 5000000);

	Thread exiter;
	exiter.start(static_exit_languages, &pool);
	wait_for_flag(exit_languages_started, 5000000);
	OS::get_singleton()->delay_usec(500000);
	low_priority_release.set();

	const bool exited = wait_for_flag(exit_languages_done, 10000000);
	WorkerThreadPool::GroupID wake = WorkerThreadPool::INVALID_TASK_ID;
	if (!exited) {
		wake = pool.add_native_group_task(static_noop_group_task, nullptr, 4, 4, true);
	}
	exiter.wait_to_finish();
	if (wake != WorkerThreadPool::INVALID_TASK_ID) {
		pool.wait_for_group_task_completion(wake);
	}
	pool.finish();

	CHECK(started);
	CHECK_MESSAGE(exited, "Every worker should count itself idle once the low priority queue has drained.");
}

struct PumpTestData {
	WorkerThreadPool *pool = nullptr;
	SafeFlag stop;
	SafeFlag steal;
	SafeFlag steal_done;
	SafeNumeric<uint32_t> stolen;
	SafeNumeric<uint32_t> other_low;
};

static void static_count_stolen(void *p_arg) {
	((PumpTestData *)p_arg)->stolen.increment();
}

static void static_count_other_low(void *p_arg) {
	((PumpTestData *)p_arg)->other_low.increment();
}

static PumpTestData *pump_data = nullptr;

static void static_pump() {
	PumpTestData *p_data = pump_data;
	while (!p_data->stop.is_set()) {
		p_data->pool->yield();
		if (p_data->steal.is_set() && !p_data->steal_done.is_set()) {
			for (int i = 0; i < 6; i++) {
				p_data->pool->wait_for_task_completion(p_data->pool->add_native_task(static_count_stolen, p_data, false));
			}
			p_data->steal_done.set();
		}
	}
}

TEST_CASE("[WorkerThreadPool] A pump task runs an awaited queued task itself without raising the low priority limit") {
	low_priority_started.clear();
	low_priority_release.clear();
	PumpTestData data;
	WorkerThreadPool pool(false);
	pool.init(4, 0.25);
	data.pool = &pool;
	pump_data = &data;

	WorkerThreadPool::TaskID pump = pool.add_task(callable_mp_static(static_pump), true, String(), true);
	WorkerThreadPool::TaskID blocker = pool.add_native_task(static_low_priority_blocker, nullptr, false);
	const bool started = wait_for_flag(low_priority_started, 5000000);
	WorkerThreadPool::TaskID others[4];
	for (int i = 0; i < 4; i++) {
		others[i] = pool.add_native_task(static_count_other_low, &data, false);
	}
	data.steal.set();
	pool.notify_yield_over(pump);
	const bool stolen = wait_for_flag(data.steal_done, 5000000);
	OS::get_singleton()->delay_usec(50000);
	const uint32_t others_while_blocked = data.other_low.get();

	low_priority_release.set();
	pool.wait_for_task_completion(blocker);
	for (int i = 0; i < 4; i++) {
		pool.wait_for_task_completion(others[i]);
	}
	data.stop.set();
	pool.notify_yield_over(pump);
	pool.wait_for_task_completion(pump);
	pool.finish();

	CHECK(started);
	CHECK_MESSAGE(stolen, "The pump should run the tasks it waits for while the low priority slot is taken.");
	CHECK(data.stolen.get() == 6);
	CHECK_MESSAGE(others_while_blocked == 0, "Other low priority tasks should stay queued while the only slot is taken.");
	CHECK(data.other_low.get() == 4);
}

TEST_CASE("[WorkerThreadPool] Exiting languages ends with a yielding pump task and queued work") {
	low_priority_started.clear();
	low_priority_release.clear();
	exit_languages_started.clear();
	exit_languages_done.clear();
	PumpTestData data;
	WorkerThreadPool pool(false);
	pool.init(4, 0.25);
	data.pool = &pool;
	pump_data = &data;

	WorkerThreadPool::TaskID pump = pool.add_task(callable_mp_static(static_pump), true, String(), true);
	pool.add_native_task(static_low_priority_blocker, nullptr, false);
	for (int i = 0; i < 3; i++) {
		pool.add_native_task(static_noop_task, nullptr, false);
	}
	const bool started = wait_for_flag(low_priority_started, 5000000);

	Thread exiter;
	exiter.start(static_exit_languages, &pool);
	wait_for_flag(exit_languages_started, 5000000);
	OS::get_singleton()->delay_usec(500000);
	low_priority_release.set();

	const bool exited = wait_for_flag(exit_languages_done, 10000000);
	data.stop.set();
	pool.notify_yield_over(pump);
	exiter.wait_to_finish();
	pool.finish();

	CHECK(started);
	CHECK_MESSAGE(exited, "A yielding pump should count as idle although work was queued when it woke up.");
}

static void static_set_flag_task(void *p_arg) {
	static_cast<SafeFlag *>(p_arg)->set();
}

TEST_CASE("[WorkerThreadPool] wait_for_task_completion_or_run_inline runs queued native task when pool is saturated") {
	low_priority_started.clear();
	low_priority_release.clear();
	SafeFlag ran_inline;

	WorkerThreadPool pool(false);
	pool.init(1, 0.5);

	WorkerThreadPool::TaskID blocker = pool.add_native_task(static_low_priority_blocker, nullptr, true);
	const bool started = wait_for_flag(low_priority_started, 5000000);
	CHECK(started);

	WorkerThreadPool::TaskID queued = pool.add_native_task(static_set_flag_task, &ran_inline, true);
	Error err = pool.wait_for_task_completion_or_run_inline(queued);

	CHECK(err == OK);
	CHECK_MESSAGE(ran_inline.is_set(), "Queued high-priority native task should run inline while all workers are busy.");

	low_priority_release.set();
	pool.wait_for_task_completion(blocker);
	pool.finish();
}

struct ShaderJobTest {
	SafeFlag release;
	SafeNumeric<int> running;
	SafeNumeric<int> most_running;
	SafeNumeric<int> started;
	SafeNumeric<int> finished;
	int job_by_start[24] = {};

	void job(int p_index) {
		job_by_start[started.postincrement()] = p_index;
		most_running.exchange_if_greater(running.increment());
		while (!release.is_set()) {
			OS::get_singleton()->delay_usec(100);
		}
		finished.increment();
		running.decrement();
	}
};

static void static_short_task(void *p_flag) {
	((SafeFlag *)p_flag)->set();
}

TEST_CASE("[WorkerThreadPool] Shader jobs leave threads free for other tasks") {
	WorkerThreadPool pool(false);
	WorkerThreadPool::set_threads_free_of_shader_jobs(2);
	pool.init(4, 0.3);
	WorkerThreadPool::set_threads_free_of_shader_jobs(0);
	CHECK(pool.limits_shader_threads());

	ShaderJobTest test;
	LocalVector<WorkerThreadPool::TaskID> jobs;
	for (int i = 0; i < 24; i++) {
		jobs.push_back(pool.add_shader_task(&test, &ShaderJobTest::job, i, i % 2 == 1, i + 1, "shader job"));
	}
	SafeFlag short_task_ran;
	WorkerThreadPool::TaskID short_task = pool.add_native_task(static_short_task, &short_task_ran, true);
	const bool ran_beside_them = wait_for_flag(short_task_ran, 5000000);
	CHECK_MESSAGE(ran_beside_them, "A short task must run while shader jobs are waiting.");
	for (int i = 0; i < 50000 && test.started.get() < 2; i++) {
		OS::get_singleton()->delay_usec(100);
	}
	CHECK(test.started.get() == 2);
	test.release.set();
	pool.wait_for_task_completion(short_task);
	for (WorkerThreadPool::TaskID job : jobs) {
		CHECK(pool.wait_for_task_completion(job) == OK);
	}
	CHECK(test.finished.get() == 24);
	CHECK(test.most_running.get() <= 2);
	CHECK(test.running.get() == 0);
	pool.finish();
}

TEST_CASE("[WorkerThreadPool] Needed shader jobs start before those that can wait") {
	WorkerThreadPool pool(false);
	WorkerThreadPool::set_threads_free_of_shader_jobs(3);
	pool.init(4, 0.3);
	WorkerThreadPool::set_threads_free_of_shader_jobs(0);

	ShaderJobTest test;
	LocalVector<WorkerThreadPool::TaskID> jobs;
	for (int i = 0; i < 24; i++) {
		jobs.push_back(pool.add_shader_task(&test, &ShaderJobTest::job, i, i % 2 == 1, i + 1, "shader job"));
	}
	for (int i = 0; i < 50000 && test.started.get() < 1; i++) {
		OS::get_singleton()->delay_usec(100);
	}
	CHECK(test.started.get() == 1);
	pool.move_task_to_front(jobs[22]);
	test.release.set();
	for (WorkerThreadPool::TaskID job : jobs) {
		CHECK(pool.wait_for_task_completion(job) == OK);
	}
	CHECK(test.finished.get() == 24);
	CHECK(test.most_running.get() == 1);
	int later_before_last_needed = 0;
	for (int i = 0, later = 0; i < 24; i++) {
		const bool needed = test.job_by_start[i] % 2 == 1;
		later += needed ? 0 : 1;
		later_before_last_needed = needed ? later : later_before_last_needed;
	}
	CHECK_MESSAGE(test.job_by_start[1] == 22, "A shader job that is suddenly needed must be the next one to start.");
	CHECK_MESSAGE(later_before_last_needed == 2, "Needed shader jobs must start before those that can wait.");
	pool.finish();
}

TEST_CASE("[WorkerThreadPool] Shader jobs with the same code do not run at the same time") {
	WorkerThreadPool pool(false);
	WorkerThreadPool::set_threads_free_of_shader_jobs(1);
	pool.init(4, 0.3);
	WorkerThreadPool::set_threads_free_of_shader_jobs(0);

	ShaderJobTest test;
	LocalVector<WorkerThreadPool::TaskID> jobs;
	for (int i = 0; i < 6; i++) {
		jobs.push_back(pool.add_shader_task(&test, &ShaderJobTest::job, i, true, i < 5 ? 7 : 8, "shader job"));
	}
	for (int i = 0; i < 50000 && test.started.get() < 2; i++) {
		OS::get_singleton()->delay_usec(100);
	}
	OS::get_singleton()->delay_usec(20000);
	CHECK_MESSAGE(test.started.get() == 2, "One job of each code must run, the third thread stays free.");
	CHECK(test.job_by_start[0] + test.job_by_start[1] == 5);
	test.release.set();
	for (WorkerThreadPool::TaskID job : jobs) {
		CHECK(pool.wait_for_task_completion(job) == OK);
	}
	CHECK(test.finished.get() == 6);
	CHECK(test.most_running.get() == 2);
	pool.finish();
}

static bool static_is_flag_set(void *p_arg) {
	return static_cast<SafeFlag *>(p_arg)->is_set();
}

static void static_clear_flag_task(void *p_arg) {
	static_cast<SafeFlag *>(p_arg)->clear();
}

TEST_CASE("[WorkerThreadPool] run_finished_queued_tasks only takes queued tasks of one function whose work is done") {
	low_priority_started.clear();
	low_priority_release.clear();
	SafeFlag done;
	SafeFlag not_done;
	SafeFlag other;
	done.set();
	other.set();

	WorkerThreadPool pool(false);
	pool.init(1, 0.5);

	WorkerThreadPool::TaskID blocker = pool.add_native_task(static_low_priority_blocker, nullptr, true);
	CHECK(wait_for_flag(low_priority_started, 5000000));

	WorkerThreadPool::TaskID done_task = pool.add_native_task(static_clear_flag_task, &done, true);
	WorkerThreadPool::TaskID not_done_task = pool.add_native_task(static_clear_flag_task, &not_done, true);
	WorkerThreadPool::TaskID other_task = pool.add_native_task(static_set_flag_task, &other, true);

	CHECK(pool.run_finished_queued_tasks(static_clear_flag_task, static_is_flag_set) == 1);
	CHECK_FALSE(done.is_set());
	CHECK(pool.is_task_completed(done_task));
	CHECK_FALSE(pool.is_task_completed(not_done_task));
	CHECK_FALSE(pool.is_task_completed(other_task));
	CHECK(pool.run_finished_queued_tasks(static_clear_flag_task, static_is_flag_set) == 0);

	low_priority_release.set();
	pool.wait_for_task_completion(blocker);
	pool.wait_for_task_completion(done_task);
	pool.wait_for_task_completion(not_done_task);
	pool.wait_for_task_completion(other_task);
	pool.finish();
}

static WorkerThreadPool *nested_yield_pool = nullptr;
static SafeFlag outer_yielding;
static SafeFlag outer_finished;
static SafeFlag inner_yielding;
static SafeFlag inner_released;

static void static_outer_yielding_task(void *) {
	outer_yielding.set();
	nested_yield_pool->yield();
	outer_finished.set();
}

static void static_inner_yielding_task(void *) {
	inner_yielding.set();
	while (!inner_released.is_set()) {
		nested_yield_pool->yield();
	}
}

TEST_CASE("[WorkerThreadPool] A yield notified while another task yields on top of it ends") {
	outer_yielding.clear();
	outer_finished.clear();
	inner_yielding.clear();
	inner_released.clear();

	WorkerThreadPool pool(false);
	nested_yield_pool = &pool;
	pool.init(1, 0.5);

	WorkerThreadPool::TaskID outer = pool.add_native_task(static_outer_yielding_task, nullptr, true);
	CHECK(wait_for_flag(outer_yielding, 5000000));
	WorkerThreadPool::TaskID inner = pool.add_native_task(static_inner_yielding_task, nullptr, true);
	CHECK(wait_for_flag(inner_yielding, 5000000));

	OS::get_singleton()->delay_usec(20000);
	pool.notify_yield_over(outer);
	OS::get_singleton()->delay_usec(20000);
	inner_released.set();
	pool.notify_yield_over(inner);
	pool.wait_for_task_completion(inner);

	const bool finished = wait_for_flag(outer_finished, 2000000);
	CHECK_MESSAGE(finished, "The outer yield must end although the inner one took the notification.");
	if (!finished) {
		pool.notify_yield_over(outer);
	}
	pool.wait_for_task_completion(outer);
	pool.finish();
	nested_yield_pool = nullptr;
}

} // namespace TestWorkerThreadPool
