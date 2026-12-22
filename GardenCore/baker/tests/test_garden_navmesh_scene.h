/**************************************************************************/
/*  test_garden_navmesh_scene.h                                           */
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

#include "tests/test_macros.h"

#include "GardenCore/baker/baker_navmesh_scene.h"

#include "scene/3d/marker_3d.h"
#include "scene/3d/navigation/navigation_link_3d.h"
#include "scene/3d/navigation/navigation_region_3d.h"
#include "scene/resources/navigation_mesh.h"
#include "scene/resources/packed_scene.h"

namespace TestGardenNavmeshScene {

inline Dictionary base_settings() {
	Dictionary s;
	s["root_name"] = "Navmesh";
	s["cover_root_name"] = "CoverNodes";
	s["version_meta"] = "fo4_nav_version";
	s["plugins_meta"] = "fo4_nav_plugins";
	s["navmesh_meta"] = "fo4_navmesh_form_key";
	s["door_meta"] = "fo4_door_form_key";
	s["link_target_meta"] = "fo4_link_target";
	s["cover_meta"] = "fo4_cover";
	s["version"] = 6;
	s["layers_all"] = 1;
	s["layers_both"] = 3;
	s["flag_preferred"] = 2;
	s["flag_water"] = 4;
	s["cost_standard"] = 1.0;
	s["cost_preferred"] = 0.5;
	s["cost_water"] = 2.0;
	s["max_climb"] = 0.75;
	s["max_drop"] = 4.0;
	s["origin_x"] = 2.0;
	s["origin_y"] = 3.0;
	s["scale"] = 0.5;
	s["large_forbidden_class"] = 8;
	return s;
}

inline PackedInt32Array ints(std::initializer_list<int> p_values) {
	PackedInt32Array out;
	for (int v : p_values) {
		out.push_back(v);
	}
	return out;
}

inline bool same_ints(const PackedInt32Array &p_a, const PackedInt32Array &p_b) {
	if (p_a.size() != p_b.size()) {
		return false;
	}
	for (int i = 0; i < p_a.size(); i++) {
		if (p_a[i] != p_b[i]) {
			return false;
		}
	}
	return true;
}

inline PackedFloat32Array floats(std::initializer_list<float> p_values) {
	PackedFloat32Array out;
	for (float v : p_values) {
		out.push_back(v);
	}
	return out;
}

inline Dictionary five_triangle_mesh() {
	Dictionary m;
	m["form_key"] = "000A:Test.esm";
	m["node_key"] = "000A_Test_esm";
	m["vertices"] = floats({ 0, 0, 0, 1, 0, 0, 0, 0, 1, 1, 0, 1, 2, 0, 0 });
	m["triangles"] = ints({ 0, 1, 2, 1, 3, 2, 0, 0, 1, 1, 2, 9, 1, 4, 3 });
	m["triangle_class"] = ints({ 0, 8, 0, 0, 0 });
	m["triangle_flags"] = ints({ 0, 4, 0, 0, 0 });
	m["door_tris"] = ints({ 4, 3 });
	m["door_ids"] = ints({ 0, 0 });
	PackedStringArray door_names;
	door_names.push_back("D1:Test.esm");
	m["door_names"] = door_names;
	PackedStringArray door_node_names;
	door_node_names.push_back("D1_Test_esm");
	m["door_node_names"] = door_node_names;
	m["link_tris"] = ints({ 0, 1, 0, 2, 1 });
	m["link_coords"] = floats({
			1, 1, -1.5f, 1.5f, 0, -1.5f,
			1, 0, -1.5f, 1.5f, 2, -1.5f,
			1, 10, -1.5f, 1.5f, 0, -1.5f,
			1, 0, -1.5f, 1.5f, 0, -1.5f,
			1, 0, -1.5f, 1.5f, 0.5f, -1.5f });
	PackedStringArray targets;
	for (int i = 0; i < 5; i++) {
		targets.push_back("T:Test.esm");
	}
	m["link_targets"] = targets;
	m["link_target_tris"] = ints({ 7, 8, 9, 10, 11 });
	m["link_target_edges"] = ints({ 0, 1, 2, -1, 1 });
	m["cover_tris"] = ints({ 0, 2 });
	m["cover_coords"] = floats({ 2, 1, -1.5f, 3, 1, -0.5f, 2, 1, -1.5f, 3, 1, -0.5f });
	PackedStringArray cover_meta;
	cover_meta.push_back("cover-a");
	cover_meta.push_back("cover-b");
	m["cover_meta"] = cover_meta;
	return m;
}

inline Dictionary bake(Dictionary p_settings, const Dictionary &p_mesh) {
	Array meshes;
	meshes.push_back(p_mesh);
	p_settings["meshes"] = meshes;
	return GardenBaker::build_navmesh_scene(p_settings);
}

TEST_CASE("[SceneTree][GardenTextureBaker] Navmesh scene splits ground, restricted and door regions with the C# counts") {
	Dictionary settings = base_settings();
	settings["plugins"] = "Test.esm:1";
	const Dictionary res = bake(settings, five_triangle_mesh());
	REQUIRE(bool(res["ok"]));
	CHECK(int(res["regions"]) == 2);
	CHECK(int(res["door_regions"]) == 1);
	CHECK(int(res["links"]) == 3);
	CHECK(int(res["skipped_triangles"]) == 2);
	CHECK(int(res["skipped_links"]) == 1);
	CHECK(PackedInt32Array(res["skipped_links_by_mesh"]).size() == 1);

	Ref<PackedScene> scene = res["scene"];
	REQUIRE(scene.is_valid());
	Node *root = scene->instantiate();
	REQUIRE(root != nullptr);
	CHECK(root->get_name() == StringName("Navmesh"));
	CHECK(int(root->get_meta("fo4_nav_version")) == 6);
	CHECK(String(root->get_meta("fo4_nav_plugins")) == "Test.esm:1");
	REQUIRE(root->get_child_count() == 7);

	NavigationRegion3D *ground = Object::cast_to<NavigationRegion3D>(root->get_child(0));
	REQUIRE(ground != nullptr);
	CHECK(ground->get_name() == StringName("Nav_000A_Test_esm"));
	CHECK(ground->get_navigation_layers() == 3u);
	CHECK(ground->get_travel_cost() == doctest::Approx(1.0));
	CHECK(String(ground->get_meta("fo4_navmesh_form_key")) == "000A:Test.esm");
	CHECK(!ground->has_meta("fo4_door_form_key"));
	Ref<NavigationMesh> ground_mesh = ground->get_navigation_mesh();
	REQUIRE(ground_mesh.is_valid());
	REQUIRE(ground_mesh->get_vertices().size() == 3);
	CHECK(ground_mesh->get_vertices()[0] == Vector3(-1, 0, 1.5f));
	CHECK(ground_mesh->get_vertices()[1] == Vector3(0, 0, 1.5f));
	CHECK(ground_mesh->get_vertices()[2] == Vector3(-1, 0, 2.5f));
	REQUIRE(ground_mesh->get_polygon_count() == 1);
	CHECK(same_ints(ground_mesh->get_polygon(0), ints({ 0, 1, 2 })));

	NavigationRegion3D *restricted = Object::cast_to<NavigationRegion3D>(root->get_child(1));
	REQUIRE(restricted != nullptr);
	CHECK(restricted->get_name() == StringName("NavRestricted_000A_Test_esm_Water"));
	CHECK(restricted->get_navigation_layers() == 1u);
	CHECK(restricted->get_travel_cost() == doctest::Approx(2.0));
	CHECK(restricted->get_navigation_mesh()->get_vertices().size() == 3);

	NavigationRegion3D *door = Object::cast_to<NavigationRegion3D>(root->get_child(2));
	REQUIRE(door != nullptr);
	CHECK(door->get_name() == StringName("Door_D1_Test_esm"));
	CHECK(door->get_navigation_layers() == 3u);
	CHECK(String(door->get_meta("fo4_door_form_key")) == "D1:Test.esm");
	REQUIRE(door->get_navigation_mesh()->get_polygon_count() == 1);

	memdelete(root);
}

TEST_CASE("[SceneTree][GardenTextureBaker] Navmesh scene links follow drop direction and the triangle layers") {
	const Dictionary res = bake(base_settings(), five_triangle_mesh());
	REQUIRE(bool(res["ok"]));
	Ref<PackedScene> scene = res["scene"];
	Node *root = scene->instantiate();
	REQUIRE(root->get_child_count() == 7);
	CHECK(!root->has_meta("fo4_nav_plugins"));

	NavigationLink3D *drop = Object::cast_to<NavigationLink3D>(root->get_child(3));
	REQUIRE(drop != nullptr);
	CHECK(!drop->is_bidirectional());
	CHECK(drop->get_start_position() == Vector3(0, 1, 0));
	CHECK(drop->get_end_position() == Vector3(0.5f, 0, 0));
	CHECK(drop->get_navigation_layers() == 3u);
	CHECK(String(drop->get_meta("fo4_link_target")) == "T:Test.esm:7:0");

	NavigationLink3D *reverse = Object::cast_to<NavigationLink3D>(root->get_child(4));
	REQUIRE(reverse != nullptr);
	CHECK(!reverse->is_bidirectional());
	CHECK(reverse->get_start_position() == Vector3(0.5f, 2, 0));
	CHECK(reverse->get_end_position() == Vector3(0, 0, 0));
	CHECK(reverse->get_navigation_layers() == 1u);
	CHECK(String(reverse->get_meta("fo4_link_target")) == "T:Test.esm:8:1");

	NavigationLink3D *flat = Object::cast_to<NavigationLink3D>(root->get_child(5));
	REQUIRE(flat != nullptr);
	CHECK(flat->is_bidirectional());
	CHECK(flat->get_navigation_layers() == 1u);
	CHECK(String(flat->get_meta("fo4_link_target")) == "T:Test.esm:11:1");

	Node3D *covers = Object::cast_to<Node3D>(root->get_child(6));
	REQUIRE(covers != nullptr);
	CHECK(covers->get_name() == StringName("CoverNodes"));
	REQUIRE(covers->get_child_count() == 1);
	Marker3D *marker = Object::cast_to<Marker3D>(covers->get_child(0));
	REQUIRE(marker != nullptr);
	CHECK(marker->get_position() == Vector3(1.5f, 1, 0.5f));
	CHECK(String(marker->get_meta("fo4_cover")) == "cover-a");

	memdelete(root);
}

TEST_CASE("[SceneTree][GardenTextureBaker] Navmesh scene shares one cover root across meshes and keeps all ground when nothing is restricted") {
	Dictionary second = five_triangle_mesh();
	second["form_key"] = "000B:Test.esm";
	second["node_key"] = "000B_Test_esm";
	second.erase("triangle_class");
	second.erase("triangle_flags");
	Array meshes;
	meshes.push_back(five_triangle_mesh());
	meshes.push_back(second);
	Dictionary settings = base_settings();
	settings["meshes"] = meshes;
	const Dictionary res = GardenBaker::build_navmesh_scene(settings);
	REQUIRE(bool(res["ok"]));
	CHECK(int(res["regions"]) == 3);
	CHECK(int(res["door_regions"]) == 2);
	CHECK(int(res["links"]) == 6);
	CHECK(same_ints(res["skipped_links_by_mesh"], ints({ 1, 1 })));

	Ref<PackedScene> scene = res["scene"];
	Node *root = scene->instantiate();
	int cover_roots = 0;
	for (int i = 0; i < root->get_child_count(); i++) {
		if (root->get_child(i)->get_name() == StringName("CoverNodes")) {
			cover_roots++;
			CHECK(root->get_child(i)->get_child_count() == 2);
		}
	}
	CHECK(cover_roots == 1);
	NavigationRegion3D *merged = Object::cast_to<NavigationRegion3D>(root->get_node_or_null(NodePath("Nav_000B_Test_esm")));
	REQUIRE(merged != nullptr);
	CHECK(merged->get_navigation_mesh()->get_polygon_count() == 2);
	CHECK(merged->get_navigation_layers() == 3u);
	memdelete(root);
}

TEST_CASE("[SceneTree][GardenTextureBaker] Navmesh scene rejects a spec with mismatched arrays") {
	Dictionary mesh = five_triangle_mesh();
	mesh["link_targets"] = PackedStringArray();
	const Dictionary res = bake(base_settings(), mesh);
	CHECK(!bool(res["ok"]));
	CHECK(String(res["error"]).contains("inconsistent"));
}

} // namespace TestGardenNavmeshScene
