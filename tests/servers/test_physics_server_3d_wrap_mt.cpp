/**************************************************************************/
/*  test_physics_server_3d_wrap_mt.cpp                                    */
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

TEST_FORCE_LINK(test_physics_server_3d_wrap_mt)

#ifndef PHYSICS_3D_DISABLED

#include "core/os/mutex.h"
#include "core/os/os.h"
#include "core/os/thread.h"
#include "core/templates/local_vector.h"
#include "servers/physics_3d/physics_server_3d_dummy.h"
#include "servers/physics_3d/physics_server_3d_wrap_mt.h"

#include <atomic>

namespace TestPhysicsServer3DWrapMT {

class RecordingPhysicsServer3DDummy : public PhysicsServer3DDummy {
	GDCLASS(RecordingPhysicsServer3DDummy, PhysicsServer3DDummy);

public:
	struct Event {
		enum Kind {
			SHAPE_SET_DATA,
			FREE_RID,
			FINISH,
		};
		Kind kind;
		RID rid;
	};

	std::atomic<uint64_t> next_id{ 1 };
	uint64_t free_delay_usec = 0;
	Mutex events_mutex;
	LocalVector<Event> events;

	RID _alloc_rid() {
		return RID::from_uint64(next_id.fetch_add(1, std::memory_order_relaxed));
	}

	virtual RID box_shape_create() override { return _alloc_rid(); }
	virtual RID concave_polygon_shape_create() override { return _alloc_rid(); }
	virtual RID body_create() override { return _alloc_rid(); }

	virtual void shape_set_data(RID p_shape, const Variant &p_data) override {
		MutexLock lock(events_mutex);
		events.push_back({ Event::SHAPE_SET_DATA, p_shape });
	}

	virtual void free_rid(RID p_rid) override {
		if (free_delay_usec > 0) {
			OS::get_singleton()->delay_usec(free_delay_usec);
		}
		MutexLock lock(events_mutex);
		events.push_back({ Event::FREE_RID, p_rid });
	}

	virtual void finish() override {
		{
			MutexLock lock(events_mutex);
			events.push_back({ Event::FINISH, RID() });
		}
		PhysicsServer3DDummy::finish();
	}

	int count_freed() {
		MutexLock lock(events_mutex);
		int n = 0;
		for (const Event &ev : events) {
			if (ev.kind == Event::FREE_RID) {
				n++;
			}
		}
		return n;
	}

	bool was_freed(RID p_rid) {
		MutexLock lock(events_mutex);
		for (const Event &ev : events) {
			if (ev.kind == Event::FREE_RID && ev.rid == p_rid) {
				return true;
			}
		}
		return false;
	}
};

struct BgFreeJob {
	PhysicsServer3DWrapMT *server = nullptr;
	LocalVector<RID> rids;
	bool set_data_before_free = false;
};

static void run_bg_free_job(void *p_arg) {
	BgFreeJob *job = static_cast<BgFreeJob *>(p_arg);
	for (const RID &rid : job->rids) {
		if (job->set_data_before_free) {
			job->server->shape_set_data(rid, Vector3(1, 2, 3));
		}
		job->server->free_rid(rid);
	}
}

TEST_CASE("[PhysicsServer3DWrapMT] Background shape frees respect per-tick budget while body frees stay immediate") {
	RecordingPhysicsServer3DDummy *dummy = memnew(RecordingPhysicsServer3DDummy);
	dummy->free_delay_usec = 2000;

	PhysicsServer3DWrapMT *wrap = memnew(PhysicsServer3DWrapMT(dummy, false));
	wrap->init();
	wrap->set_background_free_budget_usec_override(3000);

	const RID body_rid = wrap->body_create();
	BgFreeJob job;
	job.server = wrap;
	for (int i = 0; i < 10; i++) {
		job.rids.push_back(wrap->concave_polygon_shape_create());
	}
	job.rids.push_back(body_rid);

	Thread bg;
	bg.start(run_bg_free_job, &job);
	bg.wait_to_finish();

	CHECK(wrap->get_pending_background_free_count() == 10);

	wrap->sync();
	wrap->end_sync();

	CHECK(dummy->was_freed(body_rid));
	const int freed_after_first = dummy->count_freed();
	CHECK(freed_after_first >= 2);
	CHECK(freed_after_first < 11);
	CHECK(wrap->get_pending_background_free_count() > 0);

	for (int tick = 0; tick < 30 && wrap->get_pending_background_free_count() > 0; tick++) {
		wrap->sync();
		wrap->end_sync();
	}
	CHECK(wrap->get_pending_background_free_count() == 0);
	CHECK(dummy->count_freed() == 11);

	wrap->finish();
	memdelete(wrap);
}

TEST_CASE("[PhysicsServer3DWrapMT] Background shape_set_data executes before deferred shape free") {
	RecordingPhysicsServer3DDummy *dummy = memnew(RecordingPhysicsServer3DDummy);
	PhysicsServer3DWrapMT *wrap = memnew(PhysicsServer3DWrapMT(dummy, false));
	wrap->init();
	wrap->set_background_free_budget_usec_override(1000);

	BgFreeJob job;
	job.server = wrap;
	job.set_data_before_free = true;
	for (int i = 0; i < 5; i++) {
		job.rids.push_back(wrap->box_shape_create());
	}

	Thread bg;
	bg.start(run_bg_free_job, &job);
	bg.wait_to_finish();

	wrap->sync();
	wrap->end_sync();

	int first_free_idx = -1;
	int last_set_data_idx = -1;
	for (uint32_t i = 0; i < dummy->events.size(); i++) {
		if (dummy->events[i].kind == RecordingPhysicsServer3DDummy::Event::SHAPE_SET_DATA) {
			last_set_data_idx = (int)i;
		} else if (dummy->events[i].kind == RecordingPhysicsServer3DDummy::Event::FREE_RID && first_free_idx == -1) {
			first_free_idx = (int)i;
		}
	}
	CHECK(last_set_data_idx >= 0);
	CHECK(first_free_idx > last_set_data_idx);

	wrap->finish();
	memdelete(wrap);
}

TEST_CASE("[PhysicsServer3DWrapMT] Main-thread shape free is immediate and finish drains all pending background frees") {
	RecordingPhysicsServer3DDummy *dummy = memnew(RecordingPhysicsServer3DDummy);
	PhysicsServer3DWrapMT *wrap = memnew(PhysicsServer3DWrapMT(dummy, false));
	wrap->init();
	wrap->set_background_free_budget_usec_override(1000);

	const RID main_shape = wrap->box_shape_create();
	wrap->free_rid(main_shape);
	CHECK(dummy->was_freed(main_shape));
	CHECK(wrap->get_pending_background_free_count() == 0);

	BgFreeJob job;
	job.server = wrap;
	for (int i = 0; i < 8; i++) {
		job.rids.push_back(wrap->box_shape_create());
	}
	Thread bg;
	bg.start(run_bg_free_job, &job);
	bg.wait_to_finish();
	CHECK(wrap->get_pending_background_free_count() == 8);

	wrap->finish();
	CHECK(wrap->get_pending_background_free_count() == 0);
	CHECK(dummy->count_freed() == 9);
	REQUIRE(!dummy->events.is_empty());
	CHECK(dummy->events[dummy->events.size() - 1].kind == RecordingPhysicsServer3DDummy::Event::FINISH);

	memdelete(wrap);
}

TEST_CASE("[PhysicsServer3DWrapMT] Threaded mode drains background shape frees safely on sync and finish") {
	RecordingPhysicsServer3DDummy *dummy = memnew(RecordingPhysicsServer3DDummy);
	PhysicsServer3DWrapMT *wrap = memnew(PhysicsServer3DWrapMT(dummy, true));
	wrap->init();
	wrap->set_background_free_budget_usec_override(10000);

	BgFreeJob job;
	job.server = wrap;
	job.set_data_before_free = true;
	for (int i = 0; i < 6; i++) {
		job.rids.push_back(wrap->box_shape_create());
	}

	Thread bg;
	bg.start(run_bg_free_job, &job);
	bg.wait_to_finish();

	wrap->sync();
	wrap->end_sync();
	wrap->finish();

	CHECK(wrap->get_pending_background_free_count() == 0);
	CHECK(dummy->count_freed() == 6);
	REQUIRE(!dummy->events.is_empty());
	CHECK(dummy->events[dummy->events.size() - 1].kind == RecordingPhysicsServer3DDummy::Event::FINISH);

	memdelete(wrap);
}

}

#endif
