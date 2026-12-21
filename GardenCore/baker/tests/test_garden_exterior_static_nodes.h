/**************************************************************************/
/*  test_garden_exterior_static_nodes.h                                   */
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


#pragma once

#include "GardenCore/baker/baker_exterior_static_nodes.h"

#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/node_3d.h"
#include "tests/test_macros.h"

#include <cstring>

namespace TestGardenExteriorStaticNodes {

using namespace GardenBaker;

namespace {

radicle_base_object_info make_base_info(const char (&p_signature)[5], const char *p_editor_id, const char *p_type_name, const char *p_model_path) {
	radicle_base_object_info base{};
	base.key = { "Fallout4.esm", 0x10u };
	std::memcpy(base.signature, p_signature, 5);
	base.editor_id = p_editor_id;
	base.type_name = p_type_name;
	base.model_path = p_model_path;
	return base;
}

radicle_cell_reference plain_ref(const radicle_base_object_info &p_base) {
	radicle_cell_reference ref{};
	ref.key = { "Fallout4.esm", 0x20u };
	ref.record_type = "PlacedObject";
	ref.editor_id = "WallRef";
	ref.has_base = 1;
	ref.base = { "Fallout4.esm", 0x10u };
	ref.base_info = &p_base;
	ref.scale = 1.0f;
	return ref;
}

StaticBuildSettings fade_settings() {
	StaticBuildSettings settings;
	settings.meshes_dir = "res://meshes_root";
	settings.fo4_to_godot = 0.01f;
	settings.fade_enabled = true;
	settings.fade_projection_scale = 1000.0;
	settings.fade_pixels = 1.5;
	settings.fade_min_end = 12.0;
	settings.fade_max_end = 110.0;
	settings.fade_margin_fraction = 0.12;
	return settings;
}

} // namespace

TEST_CASE("[GardenTextureBaker] Static references classify as plain or skipped with a reason") {
	radicle_base_object_info base = make_base_info("STAT", "WallBase", "Static", "Architecture\\Wall.nif");
	radicle_cell_reference ref = plain_ref(base);
	CHECK(classify_static_reference(ref) == STATIC_PLAIN);

	std::memcpy(base.signature, "MSTT", 5);
	CHECK(classify_static_reference(ref) == STATIC_PLAIN);
	std::memcpy(base.signature, "DOOR", 5);
	CHECK(classify_static_reference(ref) == STATIC_SKIP_NOT_STATIC);
	std::memcpy(base.signature, "STAT", 5);

	ref.initially_disabled = 1;
	CHECK(classify_static_reference(ref) == STATIC_SKIP_DISABLED);
	ref.initially_disabled = 0;

	base.editor_marker = 1;
	CHECK(classify_static_reference(ref) == STATIC_SKIP_EDITOR_MARKER);
	base.editor_marker = 0;
	base.has_decal = 1;
	CHECK(classify_static_reference(ref) == STATIC_SKIP_DECAL);
	base.has_decal = 0;
	base.scol_part_count = 2;
	CHECK(classify_static_reference(ref) == STATIC_SKIP_COLLECTION);
	base.scol_part_count = 0;

	base.model_path = "Effects\\Smoke.nif";
	CHECK(classify_static_reference(ref) == STATIC_SKIP_EFFECT_MODEL);
	base.model_path = "Meshes\\LOD\\Wall_lod.nif";
	CHECK(classify_static_reference(ref) == STATIC_SKIP_LOD_MODEL);
	base.model_path = "  ";
	CHECK(classify_static_reference(ref) == STATIC_SKIP_NO_MODEL);
	base.model_path = "Architecture\\Wall.nif";

	ref.record_type = "PlacedNpc";
	CHECK(classify_static_reference(ref) == STATIC_SKIP_NOT_OBJECT);
	ref.record_type = "PlacedObject";
	ref.has_base = 0;
	CHECK(classify_static_reference(ref) == STATIC_SKIP_NO_BASE);
}

TEST_CASE("[GardenTextureBaker] Static node names follow the cell compiler rules") {
	CHECK(sanitize_node_name("a.b/c:d\"e%f@g\\h") == "a_b_c_d_e_f_g_h");

	radicle_base_object_info base = make_base_info("STAT", "WallBase", "Static", "Architecture\\Wall.nif");
	radicle_cell_reference ref = plain_ref(base);
	CHECK(static_base_name(ref) == "WallRef");
	ref.editor_id = "copy12";
	CHECK(static_base_name(ref) == "WallBase");
	ref.editor_id = "COPY12x";
	CHECK(static_base_name(ref) == "COPY12x");
	ref.editor_id = "";
	base.editor_id = "";
	CHECK(static_base_name(ref) == "Ref");

	HashSet<String> used;
	CHECK(unique_node_name(used, "Wall") == "Wall");
	CHECK(unique_node_name(used, "wall") == "wall_2");
	CHECK(unique_node_name(used, "WALL") == "WALL_3");
}

TEST_CASE("[GardenTextureBaker] Baked scene paths lower case the model path under the meshes folder") {
	CHECK(baked_scene_path("Architecture\\Wall.nif", "res://converted") == "res://converted/meshes/architecture/wall.scn");
	CHECK(baked_scene_path("\\Props/Crate.v2.NIF", "res://converted") == "res://converted/meshes/props/crate.v2.scn");
	CHECK(baked_scene_path("Props\\NoExt", "res://converted") == "res://converted/meshes/props/noext.scn");
}

TEST_CASE("[GardenTextureBaker] Placed basis and origin convert game axes to engine axes") {
	const Basis identity = placed_basis(0.0f, 0.0f, 0.0f, 1.0f);
	CHECK(identity.get_column(0).is_equal_approx(Vector3(1, 0, 0)));
	CHECK(identity.get_column(1).is_equal_approx(Vector3(0, 1, 0)));
	CHECK(identity.get_column(2).is_equal_approx(Vector3(0, 0, 1)));

	const Basis scaled = placed_basis(0.0f, 0.0f, 0.0f, 2.0f);
	CHECK(scaled.get_column(0).is_equal_approx(Vector3(2, 0, 0)));
	const Basis bad_scale = placed_basis(0.0f, 0.0f, 0.0f, -3.0f);
	CHECK(bad_scale.get_column(0).is_equal_approx(Vector3(1, 0, 0)));

	const Basis yaw = placed_basis(0.0f, 0.0f, float(Math::PI / 2.0), 1.0f);
	CHECK(yaw.get_column(0).is_equal_approx(Vector3(0, 0, 1)));
	CHECK(yaw.get_column(1).is_equal_approx(Vector3(0, 1, 0)));
	CHECK(yaw.get_column(2).is_equal_approx(Vector3(-1, 0, 0)));

	const float position[3] = { 5000.0f, 300.0f, 70.0f };
	const Vector3 origin = placed_origin(position, 4096.0f, 0.0f, 0.5f);
	CHECK(origin.is_equal_approx(Vector3(452.0f, 35.0f, -150.0f)));
}

TEST_CASE("[GardenTextureBaker] Static fade follows the clutter fade ranges") {
	StaticBuildSettings settings = fade_settings();
	StaticFade fade;
	CHECK(static_fade(1000.0f, 1.0f, settings, fade));
	CHECK(fade.range_end == doctest::Approx(96.8));
	CHECK(fade.margin == doctest::Approx(13.2));

	CHECK(static_fade(1.0f, 1.0f, settings, fade));
	CHECK(fade.range_end == doctest::Approx(10.56));
	CHECK(fade.margin == doctest::Approx(1.44));

	CHECK(static_fade(1000.0f, -1.0f, settings, fade));
	CHECK(fade.range_end == doctest::Approx(96.8));

	StaticFade unit_fade;
	CHECK(static_fade(10.0f, 1.0f, settings, unit_fade));
	CHECK(static_fade(10.0f, -3.0f, settings, fade));
	CHECK(fade.range_end == doctest::Approx(unit_fade.range_end));
	CHECK(fade.margin == doctest::Approx(unit_fade.margin));
	CHECK(static_fade(10.0f, 0.0f, settings, fade));
	CHECK(fade.range_end == doctest::Approx(unit_fade.range_end));
	CHECK(fade.margin == doctest::Approx(unit_fade.margin));

	CHECK_FALSE(static_fade(0.0f, 1.0f, settings, fade));
	settings.fade_enabled = false;
	CHECK_FALSE(static_fade(1000.0f, 1.0f, settings, fade));
}

TEST_CASE("[GardenTextureBaker] Static node instances the baked scene with name, transform, groups, metadata and fade") {
	MeshInstance3D *model = memnew(MeshInstance3D);
	model->set_name("Model");
	Ref<PackedScene> scene;
	scene.instantiate();
	REQUIRE(scene->pack(model) == OK);
	memdelete(model);

	radicle_base_object_info base = make_base_info("MSTT", "CrateBase", "MovableStatic", "Props\\Crate.nif");
	radicle_cell_reference ref = plain_ref(base);
	ref.position[0] = 4196.0f;
	ref.position[2] = 200.0f;
	ref.scale = 2.0f;

	StaticBuildSettings settings = fade_settings();
	settings.origin_x = 4096.0f;
	Node3D *node = build_static_node(ref, scene, "Crate_000020_Fallout4_esm", 1000.0f, settings);
	REQUIRE(node != nullptr);
	CHECK(String(node->get_name()) == "Crate_000020_Fallout4_esm");
	CHECK(node->get_position().is_equal_approx(Vector3(1.0f, 2.0f, 0.0f)));
	CHECK(node->get_basis().get_column(0).is_equal_approx(Vector3(2, 0, 0)));
	CHECK(node->is_in_group("movable"));
	CHECK(String(node->get_meta("fo4_form_key")) == "000020:Fallout4.esm");
	CHECK(String(node->get_meta("fo4_base_form_key")) == "000010:Fallout4.esm");
	CHECK(String(node->get_meta("fo4_base_editor_id")) == "CrateBase");
	CHECK(String(node->get_meta("fo4_base_type")) == "MovableStatic");
	const MeshInstance3D *mesh = Object::cast_to<MeshInstance3D>(node);
	REQUIRE(mesh != nullptr);
	CHECK(mesh->get_visibility_range_end() == doctest::Approx(96.8));
	CHECK(mesh->get_visibility_range_end_margin() == doctest::Approx(13.2));
	CHECK(mesh->get_visibility_range_fade_mode() == GeometryInstance3D::VISIBILITY_RANGE_FADE_SELF);
	memdelete(node);

	base.type_name = "Static";
	Node3D *plain = build_static_node(ref, scene, "Plain", 0.0f, settings);
	REQUIRE(plain != nullptr);
	CHECK_FALSE(plain->is_in_group("movable"));
	CHECK(Object::cast_to<MeshInstance3D>(plain)->get_visibility_range_end() == doctest::Approx(0.0));
	memdelete(plain);
}

TEST_CASE("[GardenTextureBaker] Static node refuses a baked scene whose root is not a Node3D") {
	Node *model = memnew(Node);
	Ref<PackedScene> scene;
	scene.instantiate();
	REQUIRE(scene->pack(model) == OK);
	memdelete(model);

	radicle_base_object_info base = make_base_info("STAT", "WallBase", "Static", "Architecture\\Wall.nif");
	const radicle_cell_reference ref = plain_ref(base);
	CHECK(build_static_node(ref, scene, "Plain", 0.0f, fade_settings()) == nullptr);
}

TEST_CASE("[GardenTextureBaker] Exterior static build rejects bad specs before touching Radicle") {
	CHECK_FALSE(bool(build_exterior_static_nodes_v1(Dictionary())["ok"]));

	Dictionary spec;
	spec["env_handle"] = int64_t(8);
	spec["worldspace_plugin"] = "Fallout4.esm";
	spec["worldspace_local_id"] = 0x3C;
	spec["grid_x"] = 0;
	spec["grid_y"] = 0;
	const Dictionary no_meshes = build_exterior_static_nodes_v1(spec);
	CHECK_FALSE(bool(no_meshes["ok"]));
	CHECK(String(no_meshes["error"]).contains("meshes_dir_res"));

	spec["meshes_dir_res"] = "res://converted";
	spec["fo4_to_godot"] = 0.0;
	CHECK_FALSE(bool(build_exterior_static_nodes_v1(spec)["ok"]));

	spec["fo4_to_godot"] = 0.01;
	Dictionary fade;
	fade["projection_scale"] = 0.0;
	spec["fade"] = fade;
	const Dictionary bad_fade = build_exterior_static_nodes_v1(spec);
	CHECK_FALSE(bool(bad_fade["ok"]));
	CHECK(String(bad_fade["error"]).contains("fade"));

	spec.erase("fade");
	const Dictionary no_library = build_exterior_static_nodes_v1(spec);
	CHECK_FALSE(bool(no_library["ok"]));
	CHECK(String(no_library["error"]).contains("radicle_lib_path"));
}

} // namespace TestGardenExteriorStaticNodes
