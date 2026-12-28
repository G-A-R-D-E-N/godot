/**************************************************************************/
/*  physics_server_3d_wrap_mt.cpp                                         */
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

#include "physics_server_3d_wrap_mt.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/os/os.h"

RID PhysicsServer3DWrapMT::_track_shape_rid(RID p_rid) {
	if (likely(p_rid.is_valid())) {
		MutexLock lock(background_free_mutex);
		if (!background_free_stopped) {
			shape_rids.insert(p_rid.get_id());
		}
	}
	return p_rid;
}

bool PhysicsServer3DWrapMT::_try_queue_background_shape_free(RID p_rid) {
	if (unlikely(!p_rid.is_valid())) {
		return false;
	}
	MutexLock lock(background_free_mutex);
	if (!shape_rids.erase(p_rid.get_id())) {
		return false;
	}
	if (!background_free_enabled.load(std::memory_order_relaxed) || background_free_stopped) {
		return false;
	}
	const uint64_t now = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_usec() : 0;
	background_free_queue.push_back({ p_rid, now });
	return true;
}

void PhysicsServer3DWrapMT::_untrack_shape_rid(RID p_rid) {
	if (unlikely(!p_rid.is_valid())) {
		return;
	}
	MutexLock lock(background_free_mutex);
	shape_rids.erase(p_rid.get_id());
}

uint64_t PhysicsServer3DWrapMT::_mark_background_frees() {
	MutexLock lock(background_free_mutex);
	const uint32_t waiting = background_free_queue.size() - background_free_head;
	return waiting > 0 ? background_free_popped + waiting : 0;
}

uint64_t PhysicsServer3DWrapMT::_resolve_background_free_budget_usec() const {
	if (background_free_stopped) {
		return 0;
	}
	if (background_free_budget_override_usec != UINT64_MAX) {
		return background_free_budget_override_usec;
	}
	if (Engine::get_singleton() != nullptr && Engine::get_singleton()->is_editor_hint()) {
		return 0;
	}
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (ps == nullptr || !ps->has_setting("physics/3d/background_free_budget_usec")) {
		return DEFAULT_BACKGROUND_FREE_BUDGET_USEC;
	}
	return (uint64_t)MAX(0, (int)ps->get_setting_with_override("physics/3d/background_free_budget_usec"));
}

void PhysicsServer3DWrapMT::_run_background_frees(uint64_t p_until, uint64_t p_budget_usec) {
	const uint64_t start = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_usec() : 0;
	uint64_t budget = p_budget_usec;
	uint32_t waiting = 0;
	uint64_t oldest = 0;
	{
		MutexLock lock(background_free_mutex);
		waiting = background_free_queue.size() - background_free_head;
		if (waiting > 0) {
			oldest = start - MIN(start, background_free_queue[background_free_head].queued_usec);
		}
	}
	if (waiting > BACKGROUND_FREE_MAX_COUNT || oldest > BACKGROUND_FREE_MAX_AGE_USEC) {
		if (background_free_steps < BACKGROUND_FREE_MAX_STEPS) {
			background_free_steps++;
		}
	} else if (background_free_steps > 0) {
		background_free_steps--;
	}
	budget += budget * background_free_steps;

	uint64_t now = start;
	while (p_budget_usec == 0 || now - start < budget) {
		RID rid;
		{
			MutexLock lock(background_free_mutex);
			if (background_free_head >= background_free_queue.size() || background_free_popped >= p_until) {
				break;
			}
			rid = background_free_queue[background_free_head++].rid;
			background_free_popped++;
			if (background_free_head == background_free_queue.size()) {
				background_free_queue.clear();
				background_free_head = 0;
				background_free_steps = 0;
			} else if (background_free_head >= 4096 && background_free_head * 2 >= background_free_queue.size()) {
				const uint32_t left = background_free_queue.size() - background_free_head;
				for (uint32_t i = 0; i < left; i++) {
					background_free_queue[i] = background_free_queue[background_free_head + i];
				}
				background_free_queue.resize(left);
				background_free_head = 0;
			}
		}
		physics_server_3d->free_rid(rid);
		now = OS::get_singleton() != nullptr ? OS::get_singleton()->get_ticks_usec() : start;
	}
}

void PhysicsServer3DWrapMT::set_background_free_budget_usec_override(uint64_t p_budget_usec) {
	background_free_budget_override_usec = p_budget_usec;
	const uint64_t budget = _resolve_background_free_budget_usec();
	background_free_enabled.store(budget > 0, std::memory_order_relaxed);
}

uint32_t PhysicsServer3DWrapMT::get_pending_background_free_count() const {
	MutexLock lock(background_free_mutex);
	return background_free_queue.size() - background_free_head;
}

void PhysicsServer3DWrapMT::_assign_mt_ids(WorkerThreadPool::TaskID p_pump_task_id) {
	server_thread = Thread::get_caller_id();
	server_task_id = p_pump_task_id;
}

void PhysicsServer3DWrapMT::_thread_exit() {
	exit = true;
}

void PhysicsServer3DWrapMT::_thread_loop() {
	while (!exit) {
		WorkerThreadPool::get_singleton()->yield();

		if (!doing_sync.is_set()) {
			command_queue.flush_all();
		}
	}
}

void PhysicsServer3DWrapMT::_thread_sync() {
	doing_sync.set();
}

void PhysicsServer3DWrapMT::_thread_pause() {
	pump_paused.post();
	pump_resume.wait();
}

// Constraint: soft-body mesh and space changes read the mesh from the RenderingServer, so the main thread must not queue them.
void PhysicsServer3DWrapMT::_run_mesh_read_call(void (PhysicsServer3D::*p_method)(RID, RID), RID p_body, RID p_value) {
	if (!ASYNC_COND_PUSH) {
		command_queue.flush_if_pending();
		(physics_server_3d->*p_method)(p_body, p_value);
	} else if (Thread::is_main_thread()) {
		command_queue.push(this, &PhysicsServer3DWrapMT::_thread_pause);
		pump_paused.wait();
		(physics_server_3d->*p_method)(p_body, p_value);
		pump_resume.post();
	} else {
		command_queue.push(physics_server_3d, p_method, p_body, p_value);
	}
}

void PhysicsServer3DWrapMT::soft_body_set_space(RID p_body, RID p_space) {
	_run_mesh_read_call(&PhysicsServer3D::soft_body_set_space, p_body, p_space);
}

void PhysicsServer3DWrapMT::soft_body_set_mesh(RID p_body, RID p_mesh) {
	_run_mesh_read_call(&PhysicsServer3D::soft_body_set_mesh, p_body, p_mesh);
}

/* EVENT QUEUING */

void PhysicsServer3DWrapMT::step(real_t p_step) {
	if (create_thread) {
		command_queue.push(physics_server_3d, &PhysicsServer3D::step, p_step);
	} else {
		physics_server_3d->step(p_step);
	}
}

void PhysicsServer3DWrapMT::sync() {
	const uint64_t budget = _resolve_background_free_budget_usec();
	background_free_enabled.store(budget > 0, std::memory_order_relaxed);
	const uint64_t pending_frees = _mark_background_frees();
	if (create_thread) {
		if (pending_frees > 0) {
			command_queue.push(this, &PhysicsServer3DWrapMT::_run_background_frees, pending_frees, budget);
		}
		command_queue.push_and_sync(this, &PhysicsServer3DWrapMT::_thread_sync);
	} else {
		command_queue.flush_all(); // Flush all pending from other threads.
	}
	physics_server_3d->sync();
	if (!create_thread && pending_frees > 0) {
		_run_background_frees(pending_frees, budget);
	}
}

void PhysicsServer3DWrapMT::flush_queries() {
	physics_server_3d->flush_queries();
}

void PhysicsServer3DWrapMT::end_sync() {
	physics_server_3d->end_sync();

	if (create_thread) {
		doing_sync.clear();
	}
}

void PhysicsServer3DWrapMT::init() {
	if (ProjectSettings::get_singleton() != nullptr) {
		GLOBAL_DEF_BASIC(PropertyInfo(Variant::INT, "physics/3d/background_free_budget_usec", PROPERTY_HINT_RANGE, "0,10000,100,or_greater"), (int)DEFAULT_BACKGROUND_FREE_BUDGET_USEC);
	}
	{
		MutexLock lock(background_free_mutex);
		background_free_stopped = false;
	}
	const uint64_t budget = _resolve_background_free_budget_usec();
	background_free_enabled.store(budget > 0, std::memory_order_relaxed);

	if (create_thread) {
		WorkerThreadPool::TaskID tid = WorkerThreadPool::get_singleton()->add_task(callable_mp(this, &PhysicsServer3DWrapMT::_thread_loop), true, "Physics server 3D pump task", true);
		command_queue.set_pump_task_id(tid);
		command_queue.push(this, &PhysicsServer3DWrapMT::_assign_mt_ids, tid);
		command_queue.push_and_sync(physics_server_3d, &PhysicsServer3D::init);
		DEV_ASSERT(server_task_id == tid);
	} else {
		server_thread = Thread::MAIN_ID;
		physics_server_3d->init();
	}
}

void PhysicsServer3DWrapMT::finish() {
	uint64_t pending_frees = 0;
	{
		MutexLock lock(background_free_mutex);
		background_free_stopped = true;
		background_free_enabled.store(false, std::memory_order_relaxed);
		const uint32_t waiting = background_free_queue.size() - background_free_head;
		pending_frees = waiting > 0 ? background_free_popped + waiting : 0;
	}
	if (create_thread) {
		if (pending_frees > 0) {
			command_queue.push(this, &PhysicsServer3DWrapMT::_run_background_frees, pending_frees, (uint64_t)0);
		}
		command_queue.push(physics_server_3d, &PhysicsServer3D::finish);
		command_queue.push(this, &PhysicsServer3DWrapMT::_thread_exit);
		if (server_task_id != WorkerThreadPool::INVALID_TASK_ID) {
			WorkerThreadPool::get_singleton()->wait_for_task_completion(server_task_id);
			server_task_id = WorkerThreadPool::INVALID_TASK_ID;
		}
		server_thread = Thread::MAIN_ID;
	} else {
		command_queue.flush_all();
		if (pending_frees > 0) {
			_run_background_frees(pending_frees, 0);
		}
		physics_server_3d->finish();
	}
	MutexLock lock(background_free_mutex);
	shape_rids.clear();
}

PhysicsServer3DWrapMT::PhysicsServer3DWrapMT(PhysicsServer3D *p_contained, bool p_create_thread) {
	physics_server_3d = p_contained;
	create_thread = p_create_thread;
}

PhysicsServer3DWrapMT::~PhysicsServer3DWrapMT() {
	const uint64_t pending_frees = _mark_background_frees();
	if (pending_frees > 0 && physics_server_3d != nullptr) {
		_run_background_frees(pending_frees, 0);
	}
	memdelete(physics_server_3d);
}
