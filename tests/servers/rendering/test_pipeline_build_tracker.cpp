/**************************************************************************/
/*  test_pipeline_build_tracker.cpp                                       */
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

TEST_FORCE_LINK(test_pipeline_build_tracker)

#include "servers/rendering/pipeline_build_tracker.h"

namespace TestPipelineBuildTracker {

TEST_CASE("[PipelineBuildTracker] Queued builds are counted until they end") {
	const uint32_t before = PipelineBuildTracker::count_building();
	PipelineBuildTracker::build_queued(2);
	CHECK(PipelineBuildTracker::count_building() == before + 2);
	{
		PipelineBuildTracker::QueuedScope scope;
		CHECK(PipelineBuildTracker::count_building() == before + 2);
	}
	CHECK(PipelineBuildTracker::count_building() == before + 1);
	PipelineBuildTracker::build_ended();
	CHECK(PipelineBuildTracker::count_building() == before);
}

TEST_CASE("[PipelineBuildTracker] Only builds after closing are listed") {
	const String name = "tracker_test_shader";
	PipelineBuildTracker::set_closed(true);
	PipelineBuildTracker::set_closed(false);
	{
		PipelineBuildTracker::BuildScope scope("Shader", name);
	}
	CHECK(PipelineBuildTracker::get_late_builds().is_empty());

	PipelineBuildTracker::set_closed(true);
	CHECK(PipelineBuildTracker::is_closed());
	ERR_PRINT_OFF;
	{
		PipelineBuildTracker::BuildScope scope("Shader", name);
	}
	ERR_PRINT_ON;
	const PackedStringArray late_builds = PipelineBuildTracker::get_late_builds();
	REQUIRE(late_builds.size() == 1);
	CHECK(late_builds[0].contains(name));

	PipelineBuildTracker::set_closed(false);
	CHECK_FALSE(PipelineBuildTracker::is_closed());
	PipelineBuildTracker::set_closed(true);
	CHECK_MESSAGE(PipelineBuildTracker::get_late_builds().is_empty(), "Closing again starts a new list.");
	PipelineBuildTracker::set_closed(false);
}

} // namespace TestPipelineBuildTracker
