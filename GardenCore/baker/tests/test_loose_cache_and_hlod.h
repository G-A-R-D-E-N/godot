/**************************************************************************/
/*  test_loose_cache_and_hlod.h                                           */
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

#include "GardenCore/baker/baker_hlod_layer.h"
#include "GardenCore/baker/baker_loose_cache.h"
#include "GardenCore/baker/baker_types.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

#include <cstring>

namespace TestLooseCacheAndHlod {

// Radicle is loaded from this path. Unset = the Radicle-backed cases are skipped.
static String radicle_lib_from_env() {
	return OS::get_singleton()->get_environment("GARDEN_RADICLE_LIB").strip_edges();
}

struct TempDirGuard {
	String root;

	static void clear(const String &p_root) {
		Ref<DirAccess> da = DirAccess::open(p_root);
		if (da.is_valid()) {
			da->erase_contents_recursive();
		}
		DirAccess::remove_absolute(p_root);
	}

	explicit TempDirGuard(const String &p_root) :
			root(p_root) {
		clear(root);
	}

	~TempDirGuard() {
		clear(root);
	}
};

TEST_CASE("[GardenBaker] Loose cache rejects a missing Radicle library") {
	PackedStringArray roots;
	roots.push_back(TestUtils::get_temp_path("garden_loose_cache_missing_lib"));
	CHECK(GardenBaker::open_loose_cache_session("C:/nonexistent/missing_radicle_lib.dll", roots) == 0);
}

TEST_CASE("[GardenBaker] Loose cache resolves case-insensitively, strips Data/, and caches missing dirs") {
	const String radicle_lib = radicle_lib_from_env();
	if (radicle_lib.is_empty()) {
		MESSAGE("Skipped: set GARDEN_RADICLE_LIB to the pinned Radicle library path to run this test.");
		return;
	}
	const String root = TestUtils::get_temp_path("garden_loose_cache_test");
	TempDirGuard guard(root);
	Ref<DirAccess> da = DirAccess::create_for_path(root);
	REQUIRE(da.is_valid());
	da->make_dir_recursive(root.path_join("Textures/SubDir"));
	{
		Ref<FileAccess> fa = FileAccess::open(root.path_join("Textures/SubDir/Sample_D.DDS"), FileAccess::WRITE);
		REQUIRE(fa.is_valid());
		fa->store_string("dds");
	}

	PackedStringArray roots;
	roots.push_back(root);
	const int64_t sid = GardenBaker::open_loose_cache_session(radicle_lib, roots);
	CHECK(sid > 0);

	PackedStringArray found_keys;
	found_keys.push_back("textures\\subdir\\sample_d.dds");
	CHECK(GardenBaker::locate_loose_cached(sid, found_keys).ends_with("Sample_D.DDS"));

	PackedStringArray data_prefix_keys;
	data_prefix_keys.push_back("Data/Textures/SubDir/Sample_D.DDS");
	CHECK(GardenBaker::locate_loose_cached(sid, data_prefix_keys).ends_with("Sample_D.DDS"));

	PackedStringArray miss_keys;
	miss_keys.push_back("meshes/nonexistent/foo.nif");
	CHECK(GardenBaker::locate_loose_cached(sid, miss_keys).is_empty());
	CHECK(GardenBaker::locate_loose_cached(sid, miss_keys).is_empty());

	PackedStringArray escape_keys;
	escape_keys.push_back("../escape.dds");
	CHECK(GardenBaker::locate_loose_cached(sid, escape_keys).is_empty());

	GardenBaker::close_loose_cache_session(sid);
	CHECK(GardenBaker::locate_loose_cached(sid, found_keys).is_empty());
}

TEST_CASE("[GardenBaker] Loose cache resolves case collisions independently of request order") {
	const String radicle_lib = radicle_lib_from_env();
	if (radicle_lib.is_empty()) {
		MESSAGE("Skipped: set GARDEN_RADICLE_LIB to the pinned Radicle library path to run this test.");
		return;
	}
	const String root = TestUtils::get_temp_path("garden_loose_cache_collision_test");
	TempDirGuard guard(root);
	Ref<DirAccess> da = DirAccess::create_for_path(root);
	REQUIRE(da.is_valid());
	REQUIRE(da->make_dir_recursive(root.path_join("textures")) == OK);
	const String upper = root.path_join("textures/SAMPLE.dds");
	const String lower = root.path_join("textures/sample.dds");
	if (FileAccess::exists(upper)) {
		REQUIRE(da->remove(upper) == OK);
	}
	if (FileAccess::exists(lower)) {
		REQUIRE(da->remove(lower) == OK);
	}
	{
		Ref<FileAccess> file = FileAccess::open(upper, FileAccess::WRITE);
		REQUIRE(file.is_valid());
		file->store_string("upper");
	}
	if (FileAccess::exists(lower)) {
		return;
	}
	{
		Ref<FileAccess> file = FileAccess::open(lower, FileAccess::WRITE);
		REQUIRE(file.is_valid());
		file->store_string("lower");
	}
	PackedStringArray roots;
	roots.push_back(root);
	PackedStringArray upper_request;
	upper_request.push_back("Textures/SAMPLE.dds");
	PackedStringArray lower_request;
	lower_request.push_back("textures/sample.dds");
	for (int order = 0; order < 2; order++) {
		const int64_t sid = GardenBaker::open_loose_cache_session(radicle_lib, roots);
		CHECK(GardenBaker::locate_loose_cached(sid, order == 0 ? upper_request : lower_request) == lower);
		CHECK(GardenBaker::locate_loose_cached(sid, order == 0 ? lower_request : upper_request) == lower);
		GardenBaker::close_loose_cache_session(sid);
	}
}

TEST_CASE("[GardenBaker] HLOD layers batch encodes BC3 and BC5 mip chains with clamped threads") {
	PackedByteArray mip0;
	mip0.resize(8 * 8 * 4);
	mip0.fill(180);
	PackedByteArray mip1;
	mip1.resize(4 * 4 * 4);
	mip1.fill(180);

	Array levels;
	levels.push_back(mip0);
	levels.push_back(mip1);

	Dictionary bc3_spec;
	bc3_spec["width"] = 8;
	bc3_spec["height"] = 8;
	bc3_spec["format"] = int(GardenBaker::FORMAT_BC3);
	bc3_spec["rgba_levels"] = levels;

	Dictionary bc5_spec;
	bc5_spec["width"] = 8;
	bc5_spec["height"] = 8;
	bc5_spec["format"] = int(GardenBaker::FORMAT_BC5);
	bc5_spec["rgba_levels"] = levels;

	Array specs;
	specs.push_back(bc3_spec);
	specs.push_back(bc5_spec);

	const Array serial = GardenBaker::bake_hlod_layers_batch(specs, 1);
	const Array results = GardenBaker::bake_hlod_layers_batch(specs, 999999);
	REQUIRE(results.size() == 2);
	const PackedByteArray bc3_out = results[0];
	const PackedByteArray bc5_out = results[1];
	CHECK(bc3_out.size() == 80);
	CHECK(bc5_out.size() == 80);
	REQUIRE(serial.size() == 2);
	CHECK(bc3_out == PackedByteArray(serial[0]));
	CHECK(bc5_out == PackedByteArray(serial[1]));

	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (pool && pool->get_thread_count() > 1) {
		struct NestedBake {
			Array specs;
			Array result;
		} nested{ specs, Array() };
		auto bake = [](void *p_data, uint32_t) {
			auto &job = *static_cast<NestedBake *>(p_data);
			job.result = GardenBaker::bake_hlod_layers_batch(job.specs, 2);
		};
		const auto group = pool->add_native_group_task(bake, &nested, 1, 1, true);
		pool->wait_for_group_task_completion(group);
		CHECK(nested.result == serial);
	}
}

TEST_CASE("[GardenBaker] HLOD layers batch emits exact RGBA8 and R16 mip chains") {
	PackedByteArray rgba0;
	rgba0.resize(2 * 2 * 4);
	for (int i = 0; i < rgba0.size(); i++) {
		rgba0.write[i] = uint8_t(i * 7 + 3);
	}
	PackedByteArray rgba1;
	rgba1.resize(1 * 1 * 4);
	for (int i = 0; i < rgba1.size(); i++) {
		rgba1.write[i] = uint8_t(200 + i);
	}
	Array rgba_levels;
	rgba_levels.push_back(rgba0);
	rgba_levels.push_back(rgba1);

	Dictionary rgba_spec;
	rgba_spec["width"] = 2;
	rgba_spec["height"] = 2;
	rgba_spec["format"] = int(GardenBaker::FORMAT_RGBA8);
	rgba_spec["rgba_levels"] = rgba_levels;

	Dictionary r16_spec;
	r16_spec["width"] = 2;
	r16_spec["height"] = 2;
	r16_spec["format"] = int(GardenBaker::FORMAT_R16);
	r16_spec["rgba_levels"] = rgba_levels;

	Array specs;
	specs.push_back(rgba_spec);
	specs.push_back(r16_spec);

	const uint8_t expected_rgba[] = { 3, 10, 17, 24, 31, 38, 45, 52, 59, 66, 73, 80, 87, 94, 101, 108, 200, 201, 202, 203 };
	const uint8_t expected_r16[] = { 3, 3, 31, 31, 59, 59, 87, 87, 200, 200 };

	for (int threads = 1; threads <= 2; threads++) {
		const Array results = GardenBaker::bake_hlod_layers_batch(specs, threads);
		REQUIRE(results.size() == 2);
		const PackedByteArray rgba_out = results[0];
		const PackedByteArray r16_out = results[1];
		REQUIRE(rgba_out.size() == int(sizeof(expected_rgba)));
		REQUIRE(r16_out.size() == int(sizeof(expected_r16)));
		CHECK(memcmp(rgba_out.ptr(), expected_rgba, sizeof(expected_rgba)) == 0);
		CHECK(memcmp(r16_out.ptr(), expected_r16, sizeof(expected_r16)) == 0);
	}
}

TEST_CASE("[GardenBaker] HLOD layers batch returns empty output for invalid specs") {
	PackedByteArray px;
	px.resize(4);
	Array levels;
	levels.push_back(px);

	Dictionary zero_width;
	zero_width["width"] = 0;
	zero_width["height"] = 1;
	zero_width["rgba_levels"] = levels;

	Dictionary oversized;
	oversized["width"] = 65536;
	oversized["height"] = 65536;
	oversized["rgba_levels"] = levels;

	Dictionary bad_size;
	bad_size["width"] = 2;
	bad_size["height"] = 2;
	bad_size["rgba_levels"] = levels;

	Dictionary good;
	good["width"] = 1;
	good["height"] = 1;
	good["format"] = int(GardenBaker::FORMAT_RGBA8);
	good["rgba_levels"] = levels;

	Array specs;
	specs.push_back(zero_width);
	specs.push_back(oversized);
	specs.push_back(bad_size);
	specs.push_back(good);

	ERR_PRINT_OFF;
	const Array results = GardenBaker::bake_hlod_layers_batch(specs, 1);
	ERR_PRINT_ON;
	REQUIRE(results.size() == 4);
	CHECK(PackedByteArray(results[0]).is_empty());
	CHECK(PackedByteArray(results[1]).is_empty());
	CHECK(PackedByteArray(results[2]).is_empty());
	CHECK(PackedByteArray(results[3]).size() == 4);
}

} // namespace TestLooseCacheAndHlod
