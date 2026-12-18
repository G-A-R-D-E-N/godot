/**************************************************************************/
/*  test_worldspace_batch.h                                               */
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

#include "GardenCore/baker/baker_worldspace_batch.h"
#include "GardenCore/baker/baker_worldspace_tscn.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

#include <string>

namespace TestWorldspaceBatch {

static Dictionary make_cell_spec(const String &p_stem, int p_idx) {
	Dictionary layer_root;
	layer_root["key"] = "000100:Fallout4.esm";
	layer_root["editor_id"] = "Sanctuary";

	Dictionary layer_child;
	layer_child["key"] = "000101:Fallout4.esm";
	layer_child["editor_id"] = "Props";
	layer_child["parent"] = "000100:Fallout4.esm";

	Array layers;
	layers.push_back(layer_root);
	layers.push_back(layer_child);

	Dictionary ref1;
	ref1["name"] = vformat("House_%d", p_idx);
	ref1["layer"] = "000101:Fallout4.esm";
	ref1["instance_path"] = "res://baked/meshes/house.scn";
	ref1["transform"] = Transform3D(Basis(), Vector3(float(p_idx) * 10.0f, 1.5f, -2.25f));
	PackedStringArray groups;
	groups.push_back("placed_statics");
	ref1["groups"] = groups;
	Dictionary meta;
	meta["fo4_form_key"] = vformat("000%03d:Fallout4.esm", p_idx);
	meta["z_order"] = p_idx;
	ref1["metadata"] = meta;
	ref1["visibility_range_end"] = 120.0;
	ref1["visibility_range_end_margin"] = 12.0;

	Dictionary ref2;
	ref2["name"] = vformat("House_%d", p_idx);
	ref2["layer"] = "000101:Fallout4.esm";
	ref2["instance_path"] = "RES://BAKED/MESHES/HOUSE.SCN";
	ref2["disabled"] = true;
	ref2["scale"] = Vector3(2.0f, 2.0f, 2.0f);

	Dictionary ref3;
	ref3["name"] = vformat("House_%d", p_idx);
	ref3["layer"] = "000100:Fallout4.esm";
	ref3["instance_path"] = "res://baked/meshes/house.scn";

	Array refs;
	refs.push_back(ref1);
	refs.push_back(ref2);
	refs.push_back(ref3);

	Dictionary terrain;
	terrain["name"] = "Terrain";
	terrain["mesh_path"] = vformat("res://baked/terrain/%s.res", p_stem);
	terrain["mesh_type"] = "ArrayMesh";

	Dictionary probe;
	probe["name"] = "PocketProbe_0";
	probe["transform"] = Transform3D(Basis(), Vector3(0.0f, 3.0f, 0.0f));
	Array probes;
	probes.push_back(probe);

	Dictionary sub_occ;
	sub_occ["type"] = "ArrayOccluder3D";
	sub_occ["id"] = "occ_1";
	sub_occ["raw_body"] = "vertices = PackedVector3Array(0, 0, 0, 1, 0, 0, 0, 1, 0)\n";
	Array subs;
	subs.push_back(sub_occ);

	Dictionary occ;
	occ["name"] = "ExteriorOccluder";
	occ["occluder_sub_id"] = "occ_1";

	Dictionary cell;
	cell["stem"] = p_stem;
	cell["root_name"] = "Cell";
	cell["layers"] = layers;
	cell["refs"] = refs;
	cell["sub_resources"] = subs;
	cell["terrain"] = terrain;
	cell["pocket_probes"] = probes;
	cell["occluder"] = occ;
	return cell;
}

TEST_CASE("[GardenTextureBaker] bake_worldspace_cells_batch handles empty batch") {
	Dictionary spec;
	spec["out_dir"] = TestUtils::get_temp_path("ws_batch_empty");
	spec["cells"] = Array();

	const Dictionary res = GardenBaker::execute_worldspace_cells_batch(spec);
	CHECK(int(res["compiled"]) == 0);
	CHECK(int(res["skipped"]) == 0);
	CHECK(int(res["failed"]) == 0);
	CHECK(int(res["threads_used"]) == 0);
	CHECK(PackedStringArray(res["compiled_stems"]).is_empty());
	CHECK(Array(res["errors"]).is_empty());
}

TEST_CASE("[GardenTextureBaker] bake_worldspace_cells_batch deterministic tscn formatting") {
	const String out_dir = TestUtils::get_temp_path("ws_batch_fmt");
	DirAccess::make_dir_recursive_absolute(out_dir);
	const String path_a = out_dir.path_join("cell_0_0.tscn");
	const String path_b = out_dir.path_join("cell_0_0_copy.tscn");
	DirAccess::remove_absolute(path_a);
	DirAccess::remove_absolute(path_b);

	Array cells;
	cells.push_back(make_cell_spec("cell_0_0", 1));
	cells.push_back(make_cell_spec("cell_0_0_copy", 1));

	Dictionary spec;
	spec["out_dir"] = out_dir;
	spec["threads"] = 2;
	spec["overwrite"] = true;
	spec["cells"] = cells;

	const Dictionary res = GardenBaker::execute_worldspace_cells_batch(spec);
	CHECK(int(res["compiled"]) == 2);
	CHECK(int(res["skipped"]) == 0);
	CHECK(int(res["failed"]) == 0);
	REQUIRE(FileAccess::exists(path_a));
	REQUIRE(FileAccess::exists(path_b));

	const String text_a = FileAccess::get_file_as_string(path_a);
	const String text_b = FileAccess::get_file_as_string(path_b);
	// ext_resources: house.scn (deduped case-insensitively) + terrain .res = 2, sub_resources: occ_1 = 1 -> load_steps = 4.
	CHECK(text_a.contains("[gd_scene load_steps=4 format=3]"));
	CHECK(text_a.contains("[ext_resource type=\"PackedScene\" path=\"res://baked/meshes/house.scn\" id=\"1\"]"));
	CHECK(text_a.contains("[sub_resource type=\"ArrayOccluder3D\" id=\"occ_1\"]"));
	CHECK(text_a.contains("[node name=\"Cell\" type=\"Node3D\"]"));
	CHECK(text_a.contains("[node name=\"Layer_Sanctuary\" type=\"Node3D\" parent=\".\"]"));
	CHECK(text_a.contains("[node name=\"Layer_Props\" type=\"Node3D\" parent=\"Layer_Sanctuary\"]"));
	CHECK(text_a.contains("[node name=\"House_1\" parent=\"Layer_Sanctuary/Layer_Props\" instance=ExtResource(\"1\") groups=[\"placed_statics\"]]"));
	CHECK(text_a.contains("[node name=\"House_1_2\" parent=\"Layer_Sanctuary/Layer_Props\" instance=ExtResource(\"1\")]"));
	CHECK(text_a.contains("[node name=\"House_1\" parent=\"Layer_Sanctuary\" instance=ExtResource(\"1\")]"));
	CHECK(text_a.contains("metadata/fo4_form_key = \"000001:Fallout4.esm\""));
	CHECK(text_a.contains("visible = false\nprocess_mode = 4\n"));
	CHECK(text_a.contains("visibility_range_end = 120"));
	CHECK(text_a.contains("[node name=\"Terrain\" type=\"MeshInstance3D\" parent=\".\"]"));
	CHECK(text_a.contains("[node name=\"PocketProbe_0\" type=\"ReflectionProbe\" parent=\".\"]"));
	CHECK(text_a.contains("[node name=\"ExteriorOccluder\" type=\"OccluderInstance3D\" parent=\".\"]"));
	CHECK(text_a.contains("occluder = SubResource(\"occ_1\")"));
	// Both cells differ only by terrain path stem.
	CHECK(text_b.contains("[gd_scene load_steps=4 format=3]"));

	DirAccess::remove_absolute(path_a);
	DirAccess::remove_absolute(path_b);
}

TEST_CASE("[GardenTextureBaker] bake_worldspace_cells_batch multi-threaded and overwrite=false skip") {
	const String out_dir = TestUtils::get_temp_path("ws_batch_mt");
	DirAccess::make_dir_recursive_absolute(out_dir);

	constexpr int CELL_COUNT = 16;
	Array cells;
	Vector<String> paths;
	for (int i = 0; i < CELL_COUNT; i++) {
		const String stem = vformat("cell_%d_0", i);
		const String p = out_dir.path_join(stem + ".tscn");
		paths.push_back(p);
		DirAccess::remove_absolute(p);
		cells.push_back(make_cell_spec(stem, i));
	}

	Dictionary spec;
	spec["out_dir"] = out_dir;
	spec["threads"] = 4;
	spec["overwrite"] = true;
	spec["cells"] = cells;

	const Dictionary res = GardenBaker::execute_worldspace_cells_batch(spec);
	CHECK(int(res["compiled"]) == CELL_COUNT);
	CHECK(int(res["skipped"]) == 0);
	CHECK(int(res["failed"]) == 0);
	CHECK(int(res["threads_used"]) == 4);
	CHECK(PackedStringArray(res["compiled_stems"]).size() == CELL_COUNT);
	CHECK(Array(res["errors"]).is_empty());

	// Re-run with overwrite=false: all existing non-empty files must be skipped.
	spec["overwrite"] = false;
	const Dictionary skip_res = GardenBaker::execute_worldspace_cells_batch(spec);
	CHECK(int(skip_res["compiled"]) == 0);
	CHECK(int(skip_res["skipped"]) == CELL_COUNT);
	CHECK(int(skip_res["failed"]) == 0);

	// Truncate one file to 0 bytes; overwrite=false must rebuild empty files.
	{
		Ref<FileAccess> fa = FileAccess::open(paths[0], FileAccess::WRITE);
		REQUIRE(fa.is_valid());
	}
	const Dictionary rebuild_res = GardenBaker::execute_worldspace_cells_batch(spec);
	CHECK(int(rebuild_res["compiled"]) == 1);
	CHECK(int(rebuild_res["skipped"]) == CELL_COUNT - 1);
	CHECK(int(rebuild_res["failed"]) == 0);

	for (int i = 0; i < paths.size(); i++) {
		DirAccess::remove_absolute(paths[i]);
	}
}

TEST_CASE("[GardenTextureBaker] bake_worldspace_cells_batch isolates errors and cleans markers") {
	const String out_dir = TestUtils::get_temp_path("ws_batch_err");
	DirAccess::make_dir_recursive_absolute(out_dir);

	const String ok_path = out_dir.path_join("cell_ok.tscn");
	const String stale_marker = out_dir.path_join("cell_ok.failed");
	DirAccess::remove_absolute(ok_path);
	{
		Ref<FileAccess> fa = FileAccess::open(stale_marker, FileAccess::WRITE);
		REQUIRE(fa.is_valid());
		fa->store_string("old failure");
	}

	Dictionary ok_cell = make_cell_spec("cell_ok", 7);
	ok_cell["failure_marker_path"] = stale_marker;

	Dictionary empty_stem;
	empty_stem["stem"] = "";

	Dictionary bad_stem;
	bad_stem["stem"] = "../escape";

	Array cells;
	cells.push_back(ok_cell);
	cells.push_back(empty_stem);
	cells.push_back(bad_stem);

	Dictionary spec;
	spec["out_dir"] = out_dir;
	spec["threads"] = 2;
	spec["overwrite"] = true;
	spec["cells"] = cells;

	const Dictionary res = GardenBaker::execute_worldspace_cells_batch(spec);
	CHECK(int(res["compiled"]) == 1);
	CHECK(int(res["skipped"]) == 0);
	CHECK(int(res["failed"]) == 2);
	CHECK(Array(res["errors"]).size() == 2);
	CHECK(FileAccess::exists(ok_path));
	CHECK(!FileAccess::exists(stale_marker));

	DirAccess::remove_absolute(ok_path);
	DirAccess::remove_absolute(stale_marker);
}

} // namespace TestWorldspaceBatch
