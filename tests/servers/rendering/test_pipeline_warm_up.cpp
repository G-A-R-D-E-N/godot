/**************************************************************************/
/*  test_pipeline_warm_up.cpp                                             */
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

TEST_FORCE_LINK(test_pipeline_warm_up)

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/os/semaphore.h"
#include "core/os/thread.h"
#include "core/templates/safe_refcount.h"
#include "servers/rendering/pipeline_cache_check_gate.h"
#include "servers/rendering/renderer_rd/pipeline_warm_up_rd.h"

namespace TestPipelineWarmUp {

struct Job {
	Semaphore may_end;
	int runs = 0; // Not atomic on purpose: is_done() has to publish it.
	Thread::ID thread = Thread::UNASSIGNED_ID;

	void run() {
		may_end.wait();
		thread = Thread::get_caller_id();
		runs++;
	}
};

static bool wait_until_done(PipelineWarmUpRD &r_warm_up) {
	for (int i = 0; i < 5000; i++) {
		if (r_warm_up.is_done()) {
			return true;
		}
		OS::get_singleton()->delay_usec(1000);
	}
	return false;
}

TEST_CASE("[PipelineWarmUp] Polling never waits and the job runs once on another thread") {
	if (WorkerThreadPool::get_singleton()->get_thread_count() == 0) {
		return; // The pool can't run any task then.
	}
	Job job;
	PipelineWarmUpRD warm_up;
	CHECK_FALSE(warm_up.is_done());
	CHECK_FALSE(warm_up.is_running());

	warm_up.start(&job, &Job::run);
	// The job can't end yet, so a poll that waits would hang here.
	CHECK_FALSE(warm_up.is_done());
	CHECK(warm_up.is_running());

	job.may_end.post();
	REQUIRE(wait_until_done(warm_up));
	CHECK_FALSE(warm_up.is_running());
	CHECK(warm_up.is_done());
	CHECK(job.runs == 1);
	CHECK(job.thread != Thread::get_caller_id());
}

TEST_CASE("[PipelineWarmUp] Reset, restart and destruction wait for the running job") {
	if (WorkerThreadPool::get_singleton()->get_thread_count() == 0) {
		return; // The pool can't run any task then.
	}
	Job job;
	{
		PipelineWarmUpRD warm_up;
		warm_up.start(&job, &Job::run);
		job.may_end.post();
		warm_up.reset();
		CHECK(job.runs == 1);
		CHECK_FALSE(warm_up.is_done());

		warm_up.start(&job, &Job::run);
		job.may_end.post();
		warm_up.start(&job, &Job::run);
		CHECK(job.runs == 2);
		CHECK_FALSE(warm_up.is_done());
		job.may_end.post();
	}
	CHECK(job.runs == 3);
}

TEST_CASE("[PipelineCache] The size check passes once per interval") {
	PipelineCacheCheckGate gate;
	CHECK(gate.try_pass(5000, 1000));
	CHECK_FALSE(gate.try_pass(5000, 1000));
	CHECK_FALSE(gate.try_pass(5999, 1000));
	CHECK(gate.try_pass(6000, 1000));
	// A caller that was turned away stays noted until the next one passes.
	CHECK_FALSE(gate.is_pending());
	CHECK_FALSE(gate.try_pass(6500, 1000));
	CHECK(gate.is_pending());
	CHECK(gate.try_pass(7000, 1000));
	CHECK_FALSE(gate.is_pending());
	// An interval of 0 turns the limit off.
	CHECK(gate.try_pass(6000, 0));
	CHECK(gate.try_pass(6000, 0));
}

struct GateUsers {
	PipelineCacheCheckGate gate;
	SafeNumeric<uint32_t> passed;

	void check(uint32_t p_index, void *p_unused) {
		if (gate.try_pass(5000, 1000)) {
			passed.increment();
		}
	}
};

TEST_CASE("[PipelineCache] Only one of many threads passes the size check") {
	GateUsers users;
	WorkerThreadPool::GroupID group = WorkerThreadPool::get_singleton()->add_template_group_task(&users, &GateUsers::check, (void *)nullptr, 1000, -1, true);
	WorkerThreadPool::get_singleton()->wait_for_group_task_completion(group);
	CHECK(users.passed.get() == 1);
}

TEST_CASE("[ProjectSettings] Pipeline and timestamp defaults") {
	ProjectSettings *settings = ProjectSettings::get_singleton();
	CHECK(int(settings->property_get_revert("debug/settings/profiler/max_timestamp_query_elements")) == 1024);
	CHECK(int(settings->property_get_revert("rendering/rendering_device/pipeline_cache/save_check_interval_msec")) == 1000);
	const String background = "rendering/global_illumination/path_tracing/compile_in_background";
	if (settings->has_setting(background)) {
		CHECK_FALSE(bool(settings->property_get_revert(background)));
	}
}

} // namespace TestPipelineWarmUp
