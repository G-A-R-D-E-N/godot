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
#include "tests/test_macros.h"
#include "tests/test_utils.h"

namespace TestLooseCacheAndHlod {

TEST_CASE("[GardenBaker] Loose cache resolves case-insensitively, strips Data/, and caches missing dirs") {
	const String root = TestUtils::get_temp_path("garden_loose_cache_test");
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
	const int64_t sid = GardenBaker::open_loose_cache_session(roots);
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

	const Array results = GardenBaker::bake_hlod_layers_batch(specs, 999999);
	REQUIRE(results.size() == 2);
	const PackedByteArray bc3_out = results[0];
	const PackedByteArray bc5_out = results[1];
	CHECK(bc3_out.size() == 80);
	CHECK(bc5_out.size() == 80);
}

} // namespace TestLooseCacheAndHlod
