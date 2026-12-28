/**************************************************************************/
/*  pipeline_warm_up_rd.h                                                 */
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
#include "core/templates/pair.h"

// Runs one setup job on a worker thread while the render thread polls for its end.
// Until is_done() returns true, only the job may touch what it creates. The job must
// not free any RID, because RenderingDevice only allows that on the render thread.
class PipelineWarmUpRD {
	WorkerThreadPool::TaskID task = WorkerThreadPool::INVALID_TASK_ID;
	bool done = false;

	template <typename C>
	void _run(Pair<C *, void (C::*)()> p_job) {
		(p_job.first->*p_job.second)();
	}

public:
	template <typename C>
	void start(C *p_instance, void (C::*p_method)()) {
		reset();
		task = WorkerThreadPool::get_singleton()->add_template_task(this, &PipelineWarmUpRD::_run<C>, Pair<C *, void (C::*)()>(p_instance, p_method), false, "PipelineWarmUp");
	}

	bool is_running() const { return task != WorkerThreadPool::INVALID_TASK_ID; }

	// Never waits.
	bool is_done() {
		if (is_running() && WorkerThreadPool::get_singleton()->is_task_completed(task)) {
			finish();
		}
		return done;
	}

	// Waits for a running job.
	void finish() {
		if (is_running()) {
			WorkerThreadPool::get_singleton()->wait_for_task_completion(task);
			task = WorkerThreadPool::INVALID_TASK_ID;
			done = true;
		}
	}

	void reset() {
		finish();
		done = false;
	}

	PipelineWarmUpRD() = default;
	PipelineWarmUpRD(const PipelineWarmUpRD &) = delete;
	PipelineWarmUpRD &operator=(const PipelineWarmUpRD &) = delete;
	~PipelineWarmUpRD() { finish(); }
};
