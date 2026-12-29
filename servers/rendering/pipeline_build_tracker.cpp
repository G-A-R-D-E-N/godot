/**************************************************************************/
/*  pipeline_build_tracker.cpp                                            */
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

#include "pipeline_build_tracker.h"

#include "core/error/error_macros.h"
#include "core/os/os.h"

SafeNumeric<uint32_t> PipelineBuildTracker::building;
SafeFlag PipelineBuildTracker::closed;
Mutex PipelineBuildTracker::late_builds_mutex;
PackedStringArray PipelineBuildTracker::late_builds;

static thread_local const String *build_label = nullptr;

PipelineBuildTracker::LabelScope::LabelScope(const String &p_label) {
	previous = build_label;
	build_label = &p_label;
}

PipelineBuildTracker::LabelScope::~LabelScope() {
	build_label = previous;
}

PipelineBuildTracker::BuildScope::BuildScope(const char *p_kind, const String &p_name) :
		kind(p_kind), name(p_name) {
	if (is_closed()) {
		begin_usec = OS::get_singleton()->get_ticks_usec();
	}
}

PipelineBuildTracker::BuildScope::~BuildScope() {
	if (begin_usec != 0) {
		note_late_build(kind, name, OS::get_singleton()->get_ticks_usec() - begin_usec);
	}
}

void PipelineBuildTracker::set_closed(bool p_closed) {
	if (p_closed && !closed.is_set()) {
		MutexLock lock(late_builds_mutex);
		late_builds.clear();
	}
	closed.set_to(p_closed);
}

void PipelineBuildTracker::note_late_build(const char *p_kind, const String &p_name, uint64_t p_usec) {
	String entry = vformat("%s of shader %s", p_kind, p_name.is_empty() ? String("(unnamed)") : p_name);
	if (build_label != nullptr && !build_label->is_empty()) {
		entry += vformat(", material shader %s", *build_label);
	}
	entry += vformat(", took %.2f ms", double(p_usec) / 1000.0);
	{
		MutexLock lock(late_builds_mutex);
		late_builds.push_back(entry);
	}
	ERR_PRINT("Built after the loading screen closed all builds: " + entry);
}

PackedStringArray PipelineBuildTracker::get_late_builds() {
	MutexLock lock(late_builds_mutex);
	return late_builds;
}
