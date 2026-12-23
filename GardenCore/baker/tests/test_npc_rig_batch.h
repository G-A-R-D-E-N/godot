/**************************************************************************/
/*  test_npc_rig_batch.h                                                  */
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

#include "GardenCore/baker/baker_npc_rig_batch.h"
#include "GardenCore/baker/baker_npc_rig_scene.h"
#include "GardenCore/baker/garden_texture_baker.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "tests/test_macros.h"
#include "tests/test_utils.h"

namespace TestNpcRigBatch {

static Dictionary make_synthetic_rig_spec(const String &p_key, const String &p_out_path, bool p_overwrite = true) {
	Dictionary root_bone;
	root_bone["name"] = "Root";
	root_bone["parent"] = -1;
	root_bone["rest_pos"] = Vector3(0.0f, 0.0f, 0.0f);

	Dictionary head_bone;
	head_bone["name"] = "Head";
	head_bone["parent"] = "Root";
	head_bone["rest_pos"] = Vector3(0.0f, 1.6f, 0.0f);

	Array bones;
	bones.push_back(root_bone);
	bones.push_back(head_bone);

	PackedVector3Array positions;
	positions.push_back(Vector3(0.0f, 0.0f, 0.0f));
	positions.push_back(Vector3(1.0f, 0.0f, 0.0f));
	positions.push_back(Vector3(0.0f, 1.0f, 0.0f));

	PackedVector3Array normals;
	normals.push_back(Vector3(0.0f, 0.0f, 1.0f));
	normals.push_back(Vector3(0.0f, 0.0f, 1.0f));
	normals.push_back(Vector3(0.0f, 0.0f, 1.0f));

	PackedInt32Array indices;
	indices.push_back(0);
	indices.push_back(1);
	indices.push_back(2);

	PackedInt32Array bone_indices;
	PackedFloat32Array bone_weights;
	for (int i = 0; i < 3; i++) {
		bone_indices.push_back(0);
		bone_indices.push_back(1);
		bone_indices.push_back(0);
		bone_indices.push_back(0);
		bone_weights.push_back(0.75f);
		bone_weights.push_back(0.25f);
		bone_weights.push_back(0.0f);
		bone_weights.push_back(0.0f);
	}

	PackedStringArray skin_names;
	skin_names.push_back("Root");
	skin_names.push_back("Head");

	Array skin_binds;
	skin_binds.push_back(Transform3D());
	skin_binds.push_back(Transform3D(Basis(), Vector3(0.0f, -1.6f, 0.0f)));

	Dictionary part;
	part["name"] = "BodyMesh";
	part["material_path"] = "res://materials/skin.tres";
	part["is_head_part"] = false;
	part["body_weight"] = 0.5f;
	part["positions"] = positions;
	part["normals"] = normals;
	part["indices"] = indices;
	part["bone_indices"] = bone_indices;
	part["bone_weights"] = bone_weights;
	part["skin_bone_names"] = skin_names;
	part["skin_inverse_binds"] = skin_binds;

	Array parts;
	parts.push_back(part);

	Dictionary spec;
	spec["npc_key"] = p_key;
	spec["output_path"] = p_out_path;
	spec["skeleton_bones"] = bones;
	spec["parts"] = parts;
	spec["race"] = "HumanRace";
	spec["female"] = true;
	spec["scale"] = 1.0f;
	Dictionary meta;
	meta["garden_rig_commit"] = "abc123";
	spec["node_metadata"] = meta;
	spec["overwrite"] = p_overwrite;
	return spec;
}

TEST_CASE("[GardenTextureBaker] bake_npc_rigs_batch handles empty batch") {
	TypedArray<Dictionary> empty_specs;
	const Dictionary res = GardenBaker::execute_npc_rigs_batch("", empty_specs, 0);
	CHECK(int(res["baked"]) == 0);
	CHECK(int(res["skipped"]) == 0);
	CHECK(int(res["unbakeable"]) == 0);
	CHECK(int(res["shape_split_warnings"]) == 0);
	CHECK(PackedStringArray(res["baked_keys"]).is_empty());
	CHECK(PackedStringArray(res["errors"]).is_empty());
}

TEST_CASE("[GardenTextureBaker] bake_npc_rigs_batch handles invalid and unbakeable specs") {
	Dictionary missing_out;
	missing_out["npc_key"] = "bad_missing_out";

	Dictionary empty_parts;
	empty_parts["npc_key"] = "bad_empty_parts";
	empty_parts["output_path"] = TestUtils::get_temp_path("npc_bad_empty.tscn");
	empty_parts["parts"] = Array();

	Dictionary missing_nif;
	missing_nif["npc_key"] = "bad_missing_nif";
	missing_nif["output_path"] = TestUtils::get_temp_path("npc_bad_nif.tscn");
	Dictionary nif_part;
	nif_part["name"] = "BrokenPart";
	Array nif_parts;
	nif_parts.push_back(nif_part);
	missing_nif["parts"] = nif_parts;

	TypedArray<Dictionary> specs;
	specs.push_back(missing_out);
	specs.push_back(empty_parts);
	specs.push_back(missing_nif);

	const Dictionary res = GardenBaker::execute_npc_rigs_batch("", specs, 2);
	CHECK(int(res["baked"]) == 0);
	CHECK(int(res["skipped"]) == 0);
	CHECK(int(res["unbakeable"]) == 3);
	CHECK(PackedStringArray(res["errors"]).size() >= 3);
}

TEST_CASE("[GardenTextureBaker] bake_npc_rigs_batch multi-threaded atomic tscn emission and skip") {
	const String base_dir = TestUtils::get_temp_path("npc_rig_batch_mt");
	DirAccess::make_dir_recursive_absolute(base_dir);

	TypedArray<Dictionary> specs;
	Vector<String> paths;
	for (int i = 0; i < 4; i++) {
		const String p = base_dir.path_join(vformat("npc_%d.tscn", i));
		paths.push_back(p);
		if (FileAccess::exists(p)) {
			DirAccess::remove_absolute(p);
		}
		specs.push_back(make_synthetic_rig_spec(vformat("Npc_%d", i), p, true));
	}

	const Dictionary res = GardenBaker::execute_npc_rigs_batch("", specs, 2);
	CHECK(int(res["baked"]) == 4);
	CHECK(int(res["skipped"]) == 0);
	CHECK(int(res["unbakeable"]) == 0);
	CHECK(int(res["threads_used"]) == 2);
	CHECK(PackedStringArray(res["baked_keys"]).size() == 4);
	CHECK(PackedStringArray(res["errors"]).is_empty());

	for (int i = 0; i < paths.size(); i++) {
		REQUIRE(FileAccess::exists(paths[i]));
		const String content = FileAccess::get_file_as_string(paths[i]);
		CHECK(content.contains("[gd_scene format=3]"));
		CHECK(content.contains("\"format\":"));
		CHECK(content.contains("\"vertex_data\":"));
		CHECK(content.contains("\"aabb\":"));
		CHECK(content.contains("\"skin_data\":"));
		CHECK(content.contains("\"index_data\":"));
		CHECK(content.contains("metadata/garden_rig_commit = \"abc123\""));
		CHECK(content.contains("type=\"Skeleton3D\""));
		CHECK(content.contains("type=\"Skin\""));
		CHECK(content.contains("type=\"MeshInstance3D\""));
		CHECK(content.contains("bones/1/parent = 0"));
	}

	// Re-run with overwrite=false to verify skipped counter.
	TypedArray<Dictionary> skip_specs;
	for (int i = 0; i < paths.size(); i++) {
		skip_specs.push_back(make_synthetic_rig_spec(vformat("Npc_%d", i), paths[i], false));
	}
	const Dictionary skip_res = GardenBaker::execute_npc_rigs_batch("", skip_specs, 2);
	CHECK(int(skip_res["baked"]) == 0);
	CHECK(int(skip_res["skipped"]) == 4);
	CHECK(int(skip_res["unbakeable"]) == 0);

	for (int i = 0; i < paths.size(); i++) {
		DirAccess::remove_absolute(paths[i]);
	}
}

TEST_CASE("[GardenTextureBaker] bake_npc_rigs_batch writes shape materials inline, drops hidden shapes and hides dismember caps") {
	const String path = TestUtils::get_temp_path("npc_rig_batch_shapes.tscn");
	Dictionary spec = make_synthetic_rig_spec("Npc_Shapes", path, true);
	Array parts = spec["parts"];
	const Dictionary body = parts[0];

	Dictionary textures;
	textures["base_color_texture"] = "res://textures/skin.stex";
	Dictionary material;
	material["shader_path"] = "res://shaders/skin.gdshader";
	material["textures"] = textures;

	Dictionary cap = body.duplicate();
	cap["name"] = "CapMesh";
	cap["material"] = material;
	cap["dismember_cap"] = true;
	parts.push_back(cap);

	Dictionary hidden = body.duplicate();
	hidden["name"] = "HiddenMesh";
	hidden["hidden"] = true;
	parts.push_back(hidden);

	TypedArray<Dictionary> specs;
	specs.push_back(spec);
	const Dictionary res = GardenBaker::execute_npc_rigs_batch("", specs, 1);
	REQUIRE(int(res["baked"]) == 1);

	const String content = FileAccess::get_file_as_string(path);
	CHECK(content.contains("[ext_resource type=\"Shader\" path=\"res://shaders/skin.gdshader\""));
	CHECK(content.contains("[ext_resource type=\"StreamedTexture2D\" path=\"res://textures/skin.stex\""));
	CHECK(content.contains("[sub_resource type=\"ShaderMaterial\" id=\"ShaderMaterial_0\"]"));
	CHECK(content.contains("surface_material_override/0 = SubResource(\"ShaderMaterial_0\")"));
	CHECK(content.contains("[ext_resource type=\"Material\" path=\"res://materials/skin.tres\""));
	CHECK(content.contains("metadata/dismember_cap = true"));
	CHECK(content.count("visible = false") == 1);
	CHECK_FALSE(content.contains("HiddenMesh"));

	DirAccess::remove_absolute(path);
}

TEST_CASE("[GardenTextureBaker] bake_npc_rigs_batch rejects an object in shape metadata") {
	const String path = TestUtils::get_temp_path("npc_rig_batch_object_meta.tscn");
	Dictionary spec = make_synthetic_rig_spec("Npc_ObjectMeta", path, true);
	Array parts = spec["parts"];
	Dictionary body = parts[0];
	Ref<RefCounted> live;
	live.instantiate();
	Dictionary meta;
	meta["live"] = live;
	body["node_metadata"] = meta;

	TypedArray<Dictionary> specs;
	specs.push_back(spec);
	const Dictionary res = GardenBaker::execute_npc_rigs_batch("", specs, 1);
	CHECK(int(res["baked"]) == 0);
	CHECK(int(res["unbakeable"]) == 1);
}

} // namespace TestNpcRigBatch
