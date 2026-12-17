/**************************************************************************/
/*  test_garden_animation_batch.h                                         */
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

#include "core/io/dir_access.h"
#include "GardenCore/gpak/gpak_archive.h"
#include "GardenCore/gpak/gpak_writer.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

#include "GardenCore/baker/baker_animation_batch.h"

namespace TestGardenAnimationBatch {

inline Dictionary make_clip_spec(float p_length, int p_key_count, const PackedStringArray &p_paths) {
	PackedVector3Array translations;
	PackedVector4Array rotations;
	PackedVector3Array scales;
	for (int i = 0; i < p_paths.size() * p_key_count; i++) {
		translations.push_back(Vector3(i, 0, 0));
		rotations.push_back(Vector4(0, 0, 0, 1));
		scales.push_back(Vector3(1, 1, i + 1));
	}
	Dictionary meta;
	meta["second_name"] = 2.0;
	meta["first_name"] = 1.0;
	Dictionary spec;
	spec["length"] = p_length;
	spec["key_count"] = p_key_count;
	spec["track_paths"] = p_paths;
	spec["translations"] = translations;
	spec["rotations"] = rotations;
	spec["scales"] = scales;
	spec["meta"] = meta;
	return spec;
}

TEST_CASE("[GardenTextureBaker] animation clip tracks, keys, float step and meta order") {
	const float length = 1.0f / 3.0f;
	String error;
	const Ref<Animation> anim = GardenBaker::build_animation_clip(make_clip_spec(length, 7, { "Skeleton3D:a", "Skeleton3D:b" }), error);
	REQUIRE(anim.is_valid());
	CHECK(error.is_empty());
	const float spacing = length / 6.0f;
	CHECK(anim->get_length() == static_cast<double>(length));
	CHECK(anim->get_step() == static_cast<real_t>(spacing));
	CHECK(anim->get_loop_mode() == Animation::LOOP_NONE);
	REQUIRE(anim->get_track_count() == 6);
	CHECK(anim->track_get_type(3) == Animation::TYPE_POSITION_3D);
	CHECK(anim->track_get_type(4) == Animation::TYPE_ROTATION_3D);
	CHECK(anim->track_get_type(5) == Animation::TYPE_SCALE_3D);
	CHECK(anim->track_get_path(5) == NodePath("Skeleton3D:b"));
	REQUIRE(anim->track_get_key_count(3) == 7);
	CHECK(anim->track_get_key_time(3, 6) == 6 * static_cast<double>(spacing));
	CHECK(Vector3(anim->track_get_key_value(3, 0)) == Vector3(7, 0, 0));
	CHECK(Vector3(anim->track_get_key_value(5, 6)) == Vector3(1, 1, 14));

	List<StringName> names;
	anim->get_meta_list(&names);
	REQUIRE(names.size() == 2);
	CHECK(names.front()->get() == StringName("second_name"));
}

TEST_CASE("[GardenTextureBaker] animation clip with one key, zero length and bad arrays") {
	String error;
	const Ref<Animation> single = GardenBaker::build_animation_clip(make_clip_spec(0.0f, 1, { "Skeleton3D:a" }), error);
	REQUIRE(single.is_valid());
	Ref<Animation> untouched;
	untouched.instantiate();
	CHECK(single->get_length() == 1.0);
	CHECK(single->get_step() == untouched->get_step());
	REQUIRE(single->track_get_key_count(0) == 1);
	CHECK(single->track_get_key_time(0, 0) == 0.0);

	Dictionary bad = make_clip_spec(1.0f, 2, { "Skeleton3D:a" });
	bad["key_count"] = 3;
	CHECK(GardenBaker::build_animation_clip(bad, error).is_null());
	CHECK_FALSE(error.is_empty());
}

TEST_CASE("[GardenTextureBaker] animation batch packs good items and counts bad clips") {
	const String gpak_path = TestUtils::get_temp_path("test_animation_clip_batch.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	REQUIRE(writer->open(gpak_path, 0, "user://animclips/", false) == OK);

	Ref<Animation> ready;
	ready.instantiate();
	Dictionary bad = make_clip_spec(1.0f, 2, { "Skeleton3D:a" });
	bad["key_count"] = 0;

	Array items;
	items.push_back(make_clip_spec(1.0f, 2, { "Skeleton3D:a" }));
	items.push_back(bad);
	items.push_back(ready);
	const Dictionary result = GardenBaker::execute_animation_batch({ "a.res", "b.res", "c.res" }, items, writer);
	CHECK_FALSE(bool(result["ok"]));
	CHECK(int64_t(result["total"]) == 3);
	CHECK(int64_t(result["done"]) == 2);
	CHECK(int64_t(result["failed"]) == 1);
	CHECK(String(result["first_error"]).begins_with("b.res: "));
	REQUIRE(writer->finish() == OK);
	CHECK(GpakArchive::verify(gpak_path, true));
	DirAccess::remove_absolute(gpak_path);
}

} // namespace TestGardenAnimationBatch
