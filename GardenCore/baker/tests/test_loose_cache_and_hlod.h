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

#include "GardenCore/baker/baker_cpu_backend.h"
#include "GardenCore/baker/baker_hlod_layer.h"
#include "GardenCore/baker/baker_hlod_layers_pack.h"
#include "GardenCore/baker/baker_loose_cache.h"
#include "GardenCore/baker/baker_types.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/worker_thread_pool.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

#include <cstring>

namespace TestLooseCacheAndHlod {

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

TEST_CASE("[GardenBaker] Loose cache path normalisation strips slashes and a leading Data/") {
	CHECK(GardenBaker::normalize_loose_rel("Data\\Textures/") == "Textures");
	CHECK(GardenBaker::normalize_loose_rel("/data/Sound/x.xwm") == "Sound/x.xwm");
	CHECK(GardenBaker::normalize_loose_rel("Database/a") == "Database/a");
	CHECK(GardenBaker::normalize_loose_rel("   ").is_empty());
}

TEST_CASE("[GardenBaker] Loose cache resolves case-insensitively, strips Data/, and caches missing dirs") {
	int calls = 0;
	const auto locate = [&calls](const String &p_key) -> String {
		calls++;
		return p_key == "textures/foo.dds" ? String("C:/game/Data/Textures/Foo.dds") : String();
	};
	HashMap<String, String> cache;
	CHECK(GardenBaker::locate_loose_with_cache(cache, "Data/Textures/FOO.dds", locate) == "C:/game/Data/Textures/Foo.dds");
	CHECK(GardenBaker::locate_loose_with_cache(cache, "textures/foo.dds", locate) == "C:/game/Data/Textures/Foo.dds");
	CHECK(calls == 1);
	CHECK(GardenBaker::locate_loose_with_cache(cache, "Missing/Dir/x.dds", locate).is_empty());
	CHECK(GardenBaker::locate_loose_with_cache(cache, "missing/dir/X.dds", locate).is_empty());
	CHECK(calls == 2);
	CHECK(GardenBaker::locate_loose_with_cache(cache, "C:/abs.dds", locate).is_empty());
	CHECK(calls == 2);
}

TEST_CASE("[GardenBaker] Loose cache resolves case collisions independently of request order") {
	// Same key asked for first in another case: same answer, one locate call.
	int calls_b = 0;
	const auto locate_b = [&calls_b](const String &p_key) -> String {
		calls_b++;
		return p_key == "textures/foo.dds" ? String("C:/game/Data/Textures/Foo.dds") : String();
	};
	HashMap<String, String> cache_b;
	CHECK(GardenBaker::locate_loose_with_cache(cache_b, "TEXTURES/FOO.DDS", locate_b) == "C:/game/Data/Textures/Foo.dds");
	CHECK(calls_b == 1);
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

namespace {

class MockGpuHlodBackend : public GardenBaker::IBakerBackend {
public:
	GardenBaker::BakerCpuBackend delegate_cpu;
	int batch_calls = 0;
	int jobs_seen = 0;
	bool fail_all = false;

	GardenBaker::BackendType get_backend_type() const override { return GardenBaker::BACKEND_VULKAN_COMPUTE; }
	String get_backend_name() const override { return "Mock Vulkan Compute"; }
	bool is_gpu_backend() const override { return true; }
	void set_vram_budget_mb(int p_budget_mb) override { delegate_cpu.set_vram_budget_mb(p_budget_mb); }
	int get_vram_budget_mb() const override { return delegate_cpu.get_vram_budget_mb(); }

	Error execute_batch(const Vector<GardenBaker::BakeJob> &p_jobs, Vector<GardenBaker::BakeJobResult> &r_results) override {
		batch_calls++;
		jobs_seen += p_jobs.size();
		if (fail_all) {
			return ERR_UNAVAILABLE;
		}
		return delegate_cpu.execute_batch(p_jobs, r_results);
	}
};

} // namespace

TEST_CASE("[GardenBaker] bake_hlod_layers_v1 routes block formats through GPU backend with CPU fallback") {
	PackedByteArray mip0;
	mip0.resize(8 * 8 * 4);
	for (int i = 0; i < mip0.size(); i++) {
		mip0.write[i] = uint8_t((i * 19 + 7) & 0xff);
	}
	PackedByteArray mip1;
	mip1.resize(4 * 4 * 4);
	for (int i = 0; i < mip1.size(); i++) {
		mip1.write[i] = uint8_t((i * 23 + 11) & 0xff);
	}
	Array levels;
	levels.push_back(mip0);
	levels.push_back(mip1);

	Dictionary bc3_layer;
	bc3_layer["width"] = 8;
	bc3_layer["height"] = 8;
	bc3_layer["format"] = int(GardenBaker::FORMAT_BC3);
	bc3_layer["rgba_levels"] = levels;

	Dictionary bc5_layer;
	bc5_layer["width"] = 8;
	bc5_layer["height"] = 8;
	bc5_layer["format"] = int(GardenBaker::FORMAT_BC5);
	bc5_layer["rgba_levels"] = levels;

	Dictionary rgba_layer;
	rgba_layer["width"] = 8;
	rgba_layer["height"] = 8;
	rgba_layer["format"] = int(GardenBaker::FORMAT_RGBA8);
	rgba_layer["rgba_levels"] = levels;

	Array layers;
	layers.push_back(bc3_layer);
	layers.push_back(bc5_layer);
	layers.push_back(rgba_layer);

	Dictionary spec;
	spec["layers"] = layers;
	spec["max_threads"] = 1;

	const Dictionary cpu_res = GardenBaker::bake_hlod_layers_v1(spec, nullptr);
	REQUIRE(bool(cpu_res["ok"]));
	CHECK(String(cpu_res["backend"]) == "cpu");

	MockGpuHlodBackend mock_gpu;
	const Dictionary gpu_res = GardenBaker::bake_hlod_layers_v1(spec, &mock_gpu);
	REQUIRE(bool(gpu_res["ok"]));
	CHECK(String(gpu_res["backend"]) == "vulkan_compute");
	CHECK(mock_gpu.batch_calls == 1);
	CHECK(mock_gpu.jobs_seen == 2);

	const Array cpu_layers = cpu_res["layers"];
	const Array gpu_layers = gpu_res["layers"];
	REQUIRE(cpu_layers.size() == 3);
	REQUIRE(gpu_layers.size() == 3);
	for (int i = 0; i < 3; i++) {
		const Dictionary cl = cpu_layers[i];
		const Dictionary gl = gpu_layers[i];
		CHECK(PackedByteArray(gl["data"]) == PackedByteArray(cl["data"]));
	}

	Dictionary no_gpu_spec = spec.duplicate();
	no_gpu_spec["use_gpu"] = false;
	const Dictionary forced_cpu = GardenBaker::bake_hlod_layers_v1(no_gpu_spec, &mock_gpu);
	REQUIRE(bool(forced_cpu["ok"]));
	CHECK(String(forced_cpu["backend"]) == "cpu");
	CHECK(mock_gpu.batch_calls == 1);

	mock_gpu.fail_all = true;
	const Dictionary fallback_res = GardenBaker::bake_hlod_layers_v1(spec, &mock_gpu);
	REQUIRE(bool(fallback_res["ok"]));
	CHECK(String(fallback_res["backend"]) == "cpu");
	const Array fb_layers = fallback_res["layers"];
	CHECK(PackedByteArray(Dictionary(fb_layers[0])["data"]) == PackedByteArray(Dictionary(cpu_layers[0])["data"]));
}

} // namespace TestLooseCacheAndHlod
