/**************************************************************************/
/*  test_pipeline_cache_temps.cpp                                         */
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

TEST_FORCE_LINK(test_pipeline_cache_temps)

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "servers/rendering/pipeline_cache_temps.h"
#include "tests/test_utils.h"

namespace TestPipelineCacheTemps {

static bool make_file(const String &p_path) {
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::WRITE);
	if (f.is_null()) {
		return false;
	}
	f->store_32(1);
	f->close();
	return true;
}

static void remove_test_files(const String &p_base, const Span<String> p_files) {
	for (const String &path : p_files) {
		if (FileAccess::exists(path)) {
			DirAccess::remove_absolute(path);
		}
	}
	DirAccess::remove_absolute(p_base);
}

static bool check_stale_temps(const String &p_base) {
	if (DirAccess::make_dir_recursive_absolute(p_base) != OK) {
		return false;
	}
	const String cache = p_base.path_join("pipelines.test.cache");
	const String old_temp = cache + ".tmp";
	const String process_temp = cache + ".1234.tmp";
	const String other_cache_temp = p_base.path_join("pipelines.other.cache.1234.tmp");
	const String other_file = cache + ".1234.bak";
	const String files[] = { cache, old_temp, process_temp, other_cache_temp, other_file };
	for (const String &path : files) {
		if (!make_file(path)) {
			remove_test_files(p_base, files);
			return false;
		}
	}
	const uint64_t modified = FileAccess::get_modified_time(process_temp);
	if (modified == 0) {
		remove_test_files(p_base, files);
		return false;
	}

	remove_stale_pipeline_cache_temps(cache, modified + 1800);
	for (const String &path : files) {
		CHECK(FileAccess::exists(path));
	}

	remove_stale_pipeline_cache_temps(cache, modified + 7200);
	CHECK_FALSE(FileAccess::exists(old_temp));
	CHECK_FALSE(FileAccess::exists(process_temp));
	CHECK(FileAccess::exists(cache));
	CHECK(FileAccess::exists(other_cache_temp));
	CHECK(FileAccess::exists(other_file));

	remove_test_files(p_base, files);
	return true;
}

TEST_CASE("[PipelineCache] Stale temp files go and fresh ones stay") {
	SUBCASE("Absolute path") {
		CHECK(check_stale_temps(TestUtils::get_temp_path("pipeline_cache_temps")));
	}
	SUBCASE("User path, where the cache lives") {
		if (!check_stale_temps("user://pipeline_cache_temps_test")) {
			MESSAGE("No writable user folder here, so the user path did not run.");
		}
	}
}

TEST_CASE("[PipelineCache] A refused or failed save keeps the last good file") {
	const String base = TestUtils::get_temp_path("pipeline_cache_replace");
	REQUIRE(DirAccess::make_dir_recursive_absolute(base) == OK);
	const String cache = base.path_join("pipelines.test.cache");
	const String blocked = base.path_join("pipelines.blocked.cache");
	const String inside = blocked.path_join("kept");
	REQUIRE(DirAccess::make_dir_recursive_absolute(blocked) == OK);
	REQUIRE(make_file(inside));

	Vector<uint8_t> good;
	good.resize_initialized(8);
	Vector<uint8_t> big;
	big.resize_initialized(64);

	CHECK(replace_pipeline_cache_file(cache, good, 64));
	CHECK(FileAccess::get_size(cache) == 8);
	CHECK_FALSE(replace_pipeline_cache_file(cache, big, 64));
	CHECK(FileAccess::get_size(cache) == 8);
	CHECK(replace_pipeline_cache_file(cache, big, 65));
	CHECK(FileAccess::get_size(cache) == 64);

	ERR_PRINT_OFF;
	CHECK_FALSE(replace_pipeline_cache_file(blocked, good, 64));
	ERR_PRINT_ON;
	CHECK(FileAccess::exists(inside));
	CHECK_FALSE(FileAccess::exists(blocked + "." + itos(OS::get_singleton()->get_process_id()) + ".tmp"));

	const String files[] = { cache, inside };
	remove_test_files(blocked, files);
	DirAccess::remove_absolute(base);
}

TEST_CASE("[PipelineCache] A failed save is still unsaved when closing") {
	CHECK(pipeline_cache_unsaved_growth(100, 40, 100, false) == 0);
	CHECK(pipeline_cache_unsaved_growth(100, 40, 100, true) == 60);
	CHECK(pipeline_cache_unsaved_growth(130, 40, 100, false) == 30);
	CHECK(pipeline_cache_unsaved_growth(100, 100, 40, false) == 0);
	CHECK(pipeline_cache_unsaved_growth(30, 40, 0, true) == 0);
}

TEST_CASE("[PipelineCache] Saves come closer together only near the size limit") {
	const uint64_t mib = 1024 * 1024;
	const uint64_t limit = pipeline_cache_size_limit(3072);
	CHECK(limit == 3072 * mib);
	CHECK(pipeline_cache_size_limit(0) == (uint64_t)UINT32_MAX - 16 * mib);
	CHECK(pipeline_cache_size_limit(4095) == pipeline_cache_size_limit(0));

	CHECK_FALSE(pipeline_cache_headroom_save_due(48 * mib, 1000 * mib, limit));
	CHECK(pipeline_cache_headroom_save_due(48 * mib, 3000 * mib, limit));
	CHECK_FALSE(pipeline_cache_headroom_save_due(47 * mib, 3000 * mib, limit));
	CHECK_FALSE(pipeline_cache_headroom_save_due(0, 3000 * mib, limit));
	CHECK_FALSE(pipeline_cache_headroom_save_due(48 * mib, limit, limit));
}

} // namespace TestPipelineCacheTemps
