/**************************************************************************/
/*  pipeline_build_tracker.h                                              */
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

#include "core/os/mutex.h"
#include "core/string/ustring.h"
#include "core/templates/safe_refcount.h"
#include "core/variant/variant.h"

// Counts the shader and pipeline builds that are still running, and names each one that happens after a loading screen closed them.
class PipelineBuildTracker {
	static SafeNumeric<uint32_t> building;
	static SafeFlag closed;
	static Mutex late_builds_mutex;
	static PackedStringArray late_builds;

public:
	// Names the material shader whose pipelines this thread creates while the scope lives.
	class LabelScope {
		const String *previous = nullptr;

	public:
		explicit LabelScope(const String &p_label);
		~LabelScope();

		LabelScope(const LabelScope &) = delete;
		void operator=(const LabelScope &) = delete;
	};

	// Measures one build on the calling thread and lists it if builds are closed.
	class BuildScope {
		const char *kind = nullptr;
		const String &name;
		uint64_t begin_usec = 0;

	public:
		BuildScope(const char *p_kind, const String &p_name);
		~BuildScope();

		BuildScope(const BuildScope &) = delete;
		void operator=(const BuildScope &) = delete;
	};

	// Ends one queued build when the task that runs it returns.
	class QueuedScope {
	public:
		QueuedScope() {}
		~QueuedScope() { build_ended(); }

		QueuedScope(const QueuedScope &) = delete;
		void operator=(const QueuedScope &) = delete;
	};

	static void build_queued(uint32_t p_count = 1) { building.add(p_count); }
	static void build_ended() { building.decrement(); }
	static uint32_t count_building() { return building.get(); }

	// Closing starts a new list of late builds.
	static void set_closed(bool p_closed);
	static _FORCE_INLINE_ bool is_closed() { return closed.is_set(); }

	static void note_late_build(const char *p_kind, const String &p_name, uint64_t p_usec);
	static PackedStringArray get_late_builds();
};
