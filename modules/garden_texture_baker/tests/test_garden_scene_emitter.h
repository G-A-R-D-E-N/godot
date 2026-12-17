/**************************************************************************/
/*  test_garden_scene_emitter.h                                           */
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

#include "tests/test_macros.h"
#include "tests/test_utils.h"

#include "core/io/file_access.h"
#include "core/io/gpak_archive.h"
#include "core/io/gpak_writer.h"
#include "core/io/image.h"
#include "core/io/resource_loader.h"
#include "modules/garden_texture_baker/baker_scene_emitter.h"
#include "modules/garden_texture_baker/garden_texture_baker.h"
#ifndef _3D_DISABLED
#include "scene/3d/marker_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/3d/node_3d.h"
#endif
#include "scene/resources/material.h"
#include "scene/resources/mesh.h"
#include "scene/resources/packed_scene.h"
#include "scene/resources/shader.h"
#include "scene/resources/streamed_texture.h"

#ifndef PHYSICS_3D_DISABLED
#include "scene/3d/physics/collision_shape_3d.h"
#include "scene/3d/physics/static_body_3d.h"
#include "scene/resources/3d/box_shape_3d.h"
#include "scene/resources/3d/capsule_shape_3d.h"
#include "scene/resources/3d/concave_polygon_shape_3d.h"
#include "scene/resources/3d/convex_polygon_shape_3d.h"
#include "scene/resources/3d/sphere_shape_3d.h"
#endif

#include <cstring>

namespace TestGardenSceneEmitter {

#ifndef _3D_DISABLED
static bool write_bytes_file(const String &p_path, const PackedByteArray &p_bytes) {
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::WRITE);
	if (f.is_null()) {
		return false;
	}
	f->store_buffer(p_bytes.ptr(), static_cast<uint64_t>(p_bytes.size()));
	f->close();
	return true;
}

static bool write_text_file(const String &p_path, const String &p_text) {
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::WRITE);
	if (f.is_null()) {
		return false;
	}
	f->store_string(p_text);
	f->close();
	return true;
}
#endif

static Dictionary make_triangle_surface(int p_mat_idx, const String &p_name, bool p_with_extras) {
	PackedVector3Array verts = { Vector3(0.0f, 0.0f, 0.0f), Vector3(2.0f, 0.0f, 0.0f), Vector3(0.0f, 3.0f, 1.0f) };
	const Vector3 n = Vector3(0.0f, -0.31622776f, 0.9486833f).normalized();
	PackedVector3Array norms = { n, n, n };
	PackedInt32Array indices = { 0, 1, 2 };

	Dictionary surf;
	surf["primitive"] = static_cast<int>(Mesh::PRIMITIVE_TRIANGLES);
	surf["vertices"] = verts;
	surf["normals"] = norms;
	surf["indices"] = indices;
	surf["material"] = p_mat_idx;
	surf["name"] = p_name;

	if (p_with_extras) {
		surf["tangents"] = PackedFloat32Array({ 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1 });
		surf["uvs"] = PackedVector2Array({ Vector2(0, 0), Vector2(1, 0), Vector2(0, 1) });
		surf["uv2s"] = PackedVector2Array({ Vector2(0.25f, 0.25f), Vector2(0.75f, 0.25f), Vector2(0.25f, 0.75f) });
		surf["colors"] = PackedColorArray({ Color(1, 0, 0, 1), Color(0, 1, 0, 1), Color(0, 0, 1, 0.5f) });
		surf["custom0"] = PackedFloat32Array({ 0.125f, 0.25f, 0.375f, 0.5f, 0.625f, 0.75f });
		surf["custom0_format"] = static_cast<int>(Mesh::ARRAY_CUSTOM_RG_FLOAT);
		surf["custom1"] = PackedByteArray({ 200, 196, 192, 188, 184, 180, 176, 172, 168, 164, 160, 156 });
		surf["custom1_format"] = static_cast<int>(Mesh::ARRAY_CUSTOM_RGBA8_UNORM);
	}
	return surf;
}

#ifndef _3D_DISABLED
#ifndef PHYSICS_3D_DISABLED
static Array make_all_collision_shapes() {
	Dictionary box; box["type"] = "BoxShape3D"; box["size"] = Vector3(2.0f, 3.0f, 4.0f);
	Dictionary sph; sph["type"] = "SphereShape3D"; sph["radius"] = 1.25f;
	Dictionary cap; cap["type"] = "CapsuleShape3D"; cap["radius"] = 0.4f; cap["height"] = 2.2f;
	Dictionary cvx; cvx["type"] = "ConvexPolygonShape3D";
	cvx["points"] = PackedVector3Array({
			Vector3(-1, -1, -1), Vector3(1, -1, -1), Vector3(1, 1, -1), Vector3(-1, 1, -1),
			Vector3(-1, -1, 1), Vector3(1, -1, 1), Vector3(1, 1, 1), Vector3(-1, 1, 1) });
	Dictionary ccv; ccv["type"] = "ConcavePolygonShape3D";
	ccv["faces"] = PackedVector3Array({ Vector3(0, 0, 0), Vector3(1, 0, 0), Vector3(0, 1, 0) });
	ccv["backface_collision"] = true;
	return Array({ box, sph, cap, cvx, ccv });
}
#endif

static Array make_test_materials(const String &p_shader_path, const String &p_stex_path) {
	Dictionary params;
	params["is_cutout"] = true;
	params["layer_idx"] = 7;
	params["roughness_scale"] = 0.35f;
	params["base_color"] = Color(0.25f, 0.5f, 0.75f, 1.0f);
	params["uv_scale"] = Vector2(2.0f, 3.0f);
	params["tint_vec3"] = Vector3(0.9f, 0.8f, 0.7f);
	params["grid_params"] = Vector4(4.0f, 4.0f, 0.5f, 0.25f);
	Dictionary texs; texs["albedo_tex"] = p_stex_path;
	Dictionary src_info; src_info["material"] = "materials/vault.bgsm";
	Dictionary meta; meta["oc_haze_retro_source"] = src_info;
	Dictionary m0;
	m0["type"] = "ShaderMaterial"; m0["shader_path"] = p_shader_path; m0["render_priority"] = 2;
	m0["params"] = params; m0["textures"] = texs; m0["meta"] = meta;

	Dictionary props; props["albedo_color"] = Color(0.8f, 0.2f, 0.1f, 1.0f); props["roughness"] = 0.6f;
	Dictionary m1; m1["type"] = "StandardMaterial3D"; m1["properties"] = props;
	return Array({ m0, m1 });
}

static Dictionary make_full_scene_spec(const String &p_shader_path, const String &p_stex_path) {
	Dictionary spec;
	spec["virtual_path"] = "meshes/vault_door.scn";
	spec["materials"] = make_test_materials(p_shader_path, p_stex_path);

	Array meshes;
	Dictionary mesh0;
	mesh0["surfaces"] = Array({ make_triangle_surface(0, "DoorBody#0", true), make_triangle_surface(1, "DoorTrim", false) });
	Dictionary m0_meta;
	m0_meta["oc_casts_shadow"] = true;
	mesh0["meta"] = m0_meta;
	meshes.push_back(mesh0);

	Dictionary mesh1;
	mesh1["surfaces"] = Array({ make_triangle_surface(1, "TwinSurface", false) });
	meshes.push_back(mesh1);
	spec["meshes"] = meshes;
#ifndef PHYSICS_3D_DISABLED
	spec["shapes"] = make_all_collision_shapes();
#endif

	Array nodes;
	Dictionary root;
	root["type"] = "MeshInstance3D";
	root["name"] = "VaultDoor01";
	root["parent"] = -1;
	root["mesh"] = 0;
	root["cast_shadow"] = static_cast<int>(GeometryInstance3D::SHADOW_CASTING_SETTING_DOUBLE_SIDED);
	root["layers"] = 3;
	root["visibility_range_begin"] = 1.0f;
	root["visibility_range_end"] = 50.0f;
	root["extra_cull_margin"] = 0.5f;
	Dictionary rmeta;
	rmeta["oc_collision"] = "havok";
	rmeta["oc_lamp_glass"] = PackedInt32Array({ 0 });
	Dictionary twin_ref;
	twin_ref["$mesh"] = 1;
	rmeta["oc_glass_shadow_twin"] = twin_ref;
	root["meta"] = rmeta;
	nodes.push_back(root);

	Dictionary overflow;
	overflow["type"] = "MeshInstance3D";
	overflow["name"] = "Overflow1";
	overflow["parent"] = 0;
	overflow["mesh"] = 1;
	overflow["transform"] = Transform3D(Basis(), Vector3(1.5f, 2.5f, -3.5f));
	overflow["groups"] = PackedStringArray({ "fo4_overflow" });
	nodes.push_back(overflow);

#ifndef PHYSICS_3D_DISABLED
	Dictionary body;
	body["type"] = "StaticBody3D";
	body["name"] = "Collision";
	body["parent"] = 0;
	body["collision_layer"] = 5;
	body["collision_mask"] = 3;
	Dictionary bmeta;
	bmeta["havok_dynamic"] = true;
	bmeta["havok_mass"] = 12.5f;
	body["meta"] = bmeta;
	nodes.push_back(body);

	const char *shape_names[5] = { "Box", "Sphere", "Capsule", "Convex", "Concave" };
	for (int i = 0; i < 5; i++) {
		Dictionary cs;
		cs["type"] = "CollisionShape3D";
		cs["name"] = shape_names[i];
		cs["parent"] = 2;
		cs["shape"] = i;
		cs["transform"] = Transform3D(Basis(), Vector3(static_cast<float>(i), 0.5f, 0.0f));
		nodes.push_back(cs);
	}
#endif
	spec["nodes"] = nodes;
	return spec;
}

static void check_collision_tree(MeshInstance3D *p_mi) {
#ifndef PHYSICS_3D_DISABLED
	StaticBody3D *body = Object::cast_to<StaticBody3D>(p_mi->get_node_or_null(NodePath("Collision")));
	REQUIRE(body != nullptr);
	CHECK(body->get_collision_layer() == 5U);
	CHECK(body->get_collision_mask() == 3U);
	CHECK(bool(body->get_meta("havok_dynamic")) == true);
	CHECK(float(body->get_meta("havok_mass")) == doctest::Approx(12.5f));
	REQUIRE(body->get_child_count() == 5);

	Ref<BoxShape3D> box = Object::cast_to<CollisionShape3D>(body->get_child(0))->get_shape();
	REQUIRE(box.is_valid());
	CHECK(box->get_size().is_equal_approx(Vector3(2.0f, 3.0f, 4.0f)));

	Ref<SphereShape3D> sph = Object::cast_to<CollisionShape3D>(body->get_child(1))->get_shape();
	REQUIRE(sph.is_valid());
	CHECK(sph->get_radius() == doctest::Approx(1.25f));

	Ref<CapsuleShape3D> cap = Object::cast_to<CollisionShape3D>(body->get_child(2))->get_shape();
	REQUIRE(cap.is_valid());
	CHECK(cap->get_radius() == doctest::Approx(0.4f));
	CHECK(cap->get_height() == doctest::Approx(2.2f));

	Ref<ConvexPolygonShape3D> cvx = Object::cast_to<CollisionShape3D>(body->get_child(3))->get_shape();
	REQUIRE(cvx.is_valid());
	CHECK(cvx->get_points().size() == 8);

	Ref<ConcavePolygonShape3D> ccv = Object::cast_to<CollisionShape3D>(body->get_child(4))->get_shape();
	REQUIRE(ccv.is_valid());
	CHECK(ccv->get_faces().size() == 3);
	CHECK(ccv->is_backface_collision_enabled() == true);
#else
	(void)p_mi;
#endif
}
#endif

TEST_CASE("[GardenTextureBaker] bake_mesh_scenes_batch_to_gpak runs headless without SceneTree, handles parallel GpakWriter, fallback, and errors") {
	GardenTextureBaker baker;
	Array specs;
	for (int i = 0; i < 10; i++) {
		Dictionary s;
		s["virtual_path"] = vformat("meshes/batch/prop_%02d.scn", i);
		s["compress_resource"] = (i == 9);
		Dictionary m;
		m["surfaces"] = Array({ make_triangle_surface(-1, "Main", i % 2 == 0) });
		s["meshes"] = Array({ m });
		Dictionary root;
		root["type"] = "MeshInstance3D";
		root["name"] = vformat("Prop%02d", i);
		root["mesh"] = 0;
		s["nodes"] = Array({ root });
		specs.push_back(s);
	}
	Dictionary marker; marker["virtual_path"] = "meshes/batch/empty_marker.scn";
	Dictionary mroot; mroot["type"] = "Marker3D"; mroot["name"] = "EmptyMarker";
	marker["nodes"] = Array({ mroot }); specs.push_back(marker);

	Dictionary exotic_node; exotic_node["virtual_path"] = "meshes/batch/exotic.scn";
	Dictionary eroot; eroot["type"] = "AnimationPlayer"; eroot["name"] = "Anim";
	exotic_node["nodes"] = Array({ eroot }); specs.push_back(exotic_node);

	Dictionary exotic_shape; exotic_shape["virtual_path"] = "meshes/batch/exotic_shape.scn";
	Dictionary sh; sh["type"] = "CylinderShape3D"; exotic_shape["shapes"] = Array({ sh });
	Dictionary sroot; sroot["type"] = "Node3D"; sroot["name"] = "Root";
	exotic_shape["nodes"] = Array({ sroot }); specs.push_back(exotic_shape);

	Dictionary bad_empty; bad_empty["virtual_path"] = "meshes/batch/bad_empty.scn";
	specs.push_back(bad_empty);

	const String gpak_path = TestUtils::get_temp_path("garden_scene_emitter_batch.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	REQUIRE(writer->open(gpak_path, 0, "user://scnbatch/", false, 1) == OK);

	const Array results = baker.bake_mesh_scenes_batch_to_gpak(specs, writer);
	CHECK(writer->finish() == OK);
	REQUIRE(results.size() == 14);
	CHECK(writer->get_entry_count() == 11);
	CHECK(GpakArchive::verify(gpak_path, true));

	for (int i = 0; i < 11; i++) {
		const Dictionary r = results[i];
		CHECK(bool(r["ok"]) == true);
		CHECK(bool(r["fallback"]) == false);
		CHECK(int64_t(r["bytes_written"]) > 64);
		CHECK(!r.has("scn_bytes"));
	}
	CHECK(bool(Dictionary(results[11])["fallback"]) == true);
	CHECK(bool(Dictionary(results[12])["fallback"]) == true);
	CHECK(bool(Dictionary(results[13])["ok"]) == false);
	CHECK(bool(Dictionary(results[13])["fallback"]) == false);

	GardenBaker::SceneSpec cpp_spec;
	GardenBaker::NodeSpec cpp_root;
	cpp_root.type = "Marker3D";
	cpp_root.name = "CppDirect";
	cpp_spec.nodes.push_back(cpp_root);
	PackedByteArray direct_bytes;
	String direct_err;
	CHECK(GardenBaker::emit_scene_rsrc_bytes(cpp_spec, direct_bytes, direct_err));
	CHECK(direct_err.is_empty());
	REQUIRE(direct_bytes.size() > 32);
	CHECK(std::memcmp(direct_bytes.ptr(), "RSRC", 4) == 0);
}

static Dictionary make_ref_dict(const char *p_key, int p_idx) {
	Dictionary ref;
	ref[p_key] = p_idx;
	Dictionary meta;
	meta["link"] = ref;
	return meta;
}

static Dictionary make_ref_scene(int p_mat0_mesh_ref, int p_mat0_mat_ref, int p_mesh0_surface_mat, int p_mesh0_mesh_ref) {
	Dictionary spec;
	Dictionary m0;
	m0["type"] = "StandardMaterial3D";
	if (p_mat0_mesh_ref >= 0) {
		m0["meta"] = make_ref_dict("$mesh", p_mat0_mesh_ref);
	} else if (p_mat0_mat_ref >= 0) {
		m0["meta"] = make_ref_dict("$material", p_mat0_mat_ref);
	}
	Dictionary m1;
	m1["type"] = "StandardMaterial3D";
	spec["materials"] = Array({ m0, m1 });
	Dictionary mesh0;
	mesh0["surfaces"] = Array({ make_triangle_surface(p_mesh0_surface_mat, "S0", false) });
	if (p_mesh0_mesh_ref >= 0) {
		mesh0["meta"] = make_ref_dict("$mesh", p_mesh0_mesh_ref);
	}
	Dictionary mesh1;
	mesh1["surfaces"] = Array({ make_triangle_surface(-1, "S1", false) });
	spec["meshes"] = Array({ mesh0, mesh1 });
	Dictionary root;
	root["type"] = "MeshInstance3D";
	root["name"] = "Root";
	root["mesh"] = 0;
	spec["nodes"] = Array({ root });
	return spec;
}

TEST_CASE("[SceneTree][GardenTextureBaker] bake_mesh_scenes_batch_to_gpak orders resources so forward $mesh and $material refs resolve") {
	GardenTextureBaker baker;
	const Array specs = Array({
			make_ref_scene(1, -1, 0, -1),
			make_ref_scene(-1, 1, 0, -1),
			make_ref_scene(-1, -1, -1, 1),
			make_ref_scene(0, -1, 0, -1) });
	const Array results = baker.bake_mesh_scenes_batch_to_gpak(specs, Ref<GpakWriter>());
	REQUIRE(results.size() == 4);
	for (int i = 0; i < 3; i++) {
		const Dictionary r = results[i];
		CHECK(String(r["error"]).is_empty());
		CHECK(bool(r["ok"]) == true);
#ifndef _3D_DISABLED
		const PackedByteArray scn_bytes = r["scn_bytes"];
		REQUIRE(scn_bytes.size() > 32);
		const String scn_path = TestUtils::get_temp_path(vformat("garden_scene_emitter_refs_%d.scn", i));
		REQUIRE(write_bytes_file(scn_path, scn_bytes));
		Error load_err = OK;
		Ref<PackedScene> packed = ResourceLoader::load(scn_path, "PackedScene", ResourceFormatLoader::CACHE_MODE_IGNORE, &load_err);
		REQUIRE(load_err == OK);
		REQUIRE(packed.is_valid());
		Node *root_node = packed->instantiate();
		MeshInstance3D *mi = Object::cast_to<MeshInstance3D>(root_node);
		REQUIRE(mi != nullptr);
		const Ref<Mesh> mesh = mi->get_mesh();
		REQUIRE(mesh.is_valid());
		CHECK(mesh->get_surface_count() == 1);
		if (i < 2) {
			const Ref<Material> mat = mesh->surface_get_material(0);
			REQUIRE(mat.is_valid());
			if (i == 0) {
				CHECK(Ref<Mesh>(mat->get_meta("link")).is_valid());
			} else {
				CHECK(Ref<Material>(mat->get_meta("link")).is_valid());
			}
		}
		if (i == 2) {
			CHECK(Ref<Mesh>(mesh->get_meta("link")).is_valid());
		}
		memdelete(root_node);
#endif
	}
	const Dictionary cyc = results[3];
	CHECK(bool(cyc["ok"]) == false);
	CHECK(String(cyc["error"]).contains("cyclic"));
}

static Dictionary make_mesh_chain_scene(int p_len) {
	Array meshes;
	for (int i = 0; i < p_len; i++) {
		Dictionary mesh;
		mesh["surfaces"] = Array({ make_triangle_surface(-1, "S", false) });
		if (i + 1 < p_len) {
			mesh["meta"] = make_ref_dict("$mesh", i + 1);
		}
		meshes.push_back(mesh);
	}
	Dictionary spec;
	spec["meshes"] = meshes;
	Dictionary root;
	root["type"] = "MeshInstance3D";
	root["name"] = "Root";
	root["mesh"] = 0;
	spec["nodes"] = Array({ root });
	return spec;
}

TEST_CASE("[GardenTextureBaker] bake_mesh_scenes_batch_to_gpak rejects over-deep $mesh chains instead of overflowing the stack") {
	GardenTextureBaker baker;
	const Array results = baker.bake_mesh_scenes_batch_to_gpak(Array({ make_mesh_chain_scene(200), make_mesh_chain_scene(300) }), Ref<GpakWriter>());
	REQUIRE(results.size() == 2);
	const Dictionary ok = results[0];
	CHECK(String(ok["error"]).is_empty());
	CHECK(bool(ok["ok"]) == true);
	const Dictionary deep = results[1];
	CHECK(bool(deep["ok"]) == false);
	CHECK(String(deep["error"]).contains("too deep"));
}

TEST_CASE("[GardenTextureBaker] bake_mesh_scenes_batch_to_gpak rejects later duplicate virtual_path and keeps the first") {
	GardenTextureBaker baker;
	Array specs;
	for (int i = 0; i < 2; i++) {
		Dictionary s;
		s["virtual_path"] = "meshes/dup/same.scn";
		Dictionary root;
		root["type"] = "Marker3D";
		root["name"] = vformat("Dup%d", i);
		s["nodes"] = Array({ root });
		specs.push_back(s);
	}

	const String gpak_path = TestUtils::get_temp_path("garden_scene_emitter_dup.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	REQUIRE(writer->open(gpak_path, 0, "user://scndup/", false, 1) == OK);

	const Array results = baker.bake_mesh_scenes_batch_to_gpak(specs, writer);
	CHECK(writer->finish() == OK);
	REQUIRE(results.size() == 2);
	CHECK(writer->get_entry_count() == 1);

	const Dictionary first = results[0];
	CHECK(bool(first["ok"]) == true);
	CHECK(String(first["error"]).is_empty());
	const Dictionary second = results[1];
	CHECK(bool(second["ok"]) == false);
	CHECK(bool(second["fallback"]) == false);
	CHECK(int64_t(second["bytes_written"]) == 0);
	CHECK(String(second["error"]) == "duplicate virtual_path: meshes/dup/same.scn");
}

#ifndef _3D_DISABLED
TEST_CASE("[SceneTree][GardenTextureBaker] bake_mesh_scenes_batch_to_gpak round-trips through ResourceLoader and PackedScene::instantiate with full parity") {
	const String shader_path = TestUtils::get_temp_path("garden_scene_emitter_test.gdshader");
	const String stex_path = TestUtils::get_temp_path("garden_scene_emitter_test.stex");
	const String scn_path = TestUtils::get_temp_path("garden_scene_emitter_roundtrip.scn");
	const String rscc_path = TestUtils::get_temp_path("garden_scene_emitter_roundtrip_rscc.scn");

	const String shader_code =
			"shader_type spatial;\n"
			"uniform bool is_cutout = false;\n"
			"uniform int layer_idx = 0;\n"
			"uniform float roughness_scale = 1.0;\n"
			"uniform vec4 base_color : source_color = vec4(1.0);\n"
			"uniform vec2 uv_scale = vec2(1.0);\n"
			"uniform vec3 tint_vec3 = vec3(1.0);\n"
			"uniform vec4 grid_params = vec4(0.0);\n"
			"uniform sampler2D albedo_tex : source_color;\n"
			"void fragment() { ALBEDO = texture(albedo_tex, UV * uv_scale).rgb * base_color.rgb * tint_vec3; ROUGHNESS = roughness_scale; }\n";
	REQUIRE(write_text_file(shader_path, shader_code));

	PackedByteArray dxt1_mips;
	dxt1_mips.resize(3 * 8);
	for (int i = 0; i < dxt1_mips.size(); i++) {
		dxt1_mips.write[i] = 200;
	}
	const PackedByteArray stex_bytes = GpakWriter::pack_stex_v2(Image::FORMAT_DXT1, 4, 4, dxt1_mips, Vector2i(), 1);
	REQUIRE(stex_bytes.size() > 0);
	REQUIRE(write_bytes_file(stex_path, stex_bytes));

	Dictionary spec = make_full_scene_spec(shader_path, stex_path);
	Dictionary rscc_spec = make_full_scene_spec(shader_path, stex_path);
	rscc_spec["compress_resource"] = true;

	GardenTextureBaker baker;
	const Array res = baker.bake_mesh_scenes_batch_to_gpak(Array({ spec, rscc_spec }), Ref<GpakWriter>());
	REQUIRE(res.size() == 2);
	const PackedByteArray raw_scn = Dictionary(res[0])["scn_bytes"];
	const PackedByteArray rscc_scn = Dictionary(res[1])["scn_bytes"];
	REQUIRE(raw_scn.size() > 64);
	REQUIRE(rscc_scn.size() > 32);
	CHECK(std::memcmp(raw_scn.ptr(), "RSRC", 4) == 0);
	CHECK(std::memcmp(rscc_scn.ptr(), "RSCC", 4) == 0);
	REQUIRE(write_bytes_file(scn_path, raw_scn));
	REQUIRE(write_bytes_file(rscc_path, rscc_scn));

	Error load_err = OK;
	Ref<PackedScene> packed = ResourceLoader::load(scn_path, "PackedScene", ResourceFormatLoader::CACHE_MODE_IGNORE, &load_err);
	REQUIRE(load_err == OK);
	REQUIRE(packed.is_valid());

	Node *root_node = packed->instantiate();
	MeshInstance3D *mi = Object::cast_to<MeshInstance3D>(root_node);
	REQUIRE(mi != nullptr);
	CHECK(mi->get_name() == StringName("VaultDoor01"));
	CHECK(mi->get_cast_shadows_setting() == GeometryInstance3D::SHADOW_CASTING_SETTING_DOUBLE_SIDED);
	CHECK(mi->get_layer_mask() == 3U);
	CHECK(mi->get_visibility_range_begin() == doctest::Approx(1.0f));
	CHECK(mi->get_visibility_range_end() == doctest::Approx(50.0f));
	CHECK(mi->get_extra_cull_margin() == doctest::Approx(0.5f));
	CHECK(String(mi->get_meta("oc_collision")) == "havok");
	CHECK(Ref<ArrayMesh>(mi->get_meta("oc_glass_shadow_twin")).is_valid());

	Ref<ArrayMesh> mesh = mi->get_mesh();
	REQUIRE(mesh.is_valid());
	REQUIRE(mesh->get_surface_count() == 2);
	CHECK(mesh->surface_get_name(0) == "DoorBody#0");
	CHECK(mesh->surface_get_array_len(0) == 3);
	CHECK(mesh->get_aabb().size.is_equal_approx(Vector3(2.0f, 3.0f, 1.0f)));
	const Array s0 = mesh->surface_get_arrays(0);
	CHECK(PackedVector3Array(s0[Mesh::ARRAY_VERTEX])[2].is_equal_approx(Vector3(0.0f, 3.0f, 1.0f)));
	CHECK(PackedVector2Array(s0[Mesh::ARRAY_TEX_UV])[1].is_equal_approx(Vector2(1.0f, 0.0f)));
	CHECK(PackedInt32Array(s0[Mesh::ARRAY_INDEX])[2] == 2);

	Ref<ShaderMaterial> smat = mesh->surface_get_material(0);
	REQUIRE(smat.is_valid());
	REQUIRE(smat->get_shader().is_valid());
	CHECK(smat->get_render_priority() == 2);
	CHECK(bool(smat->get_shader_parameter("is_cutout")) == true);
	CHECK(int(smat->get_shader_parameter("layer_idx")) == 7);
	CHECK(float(smat->get_shader_parameter("roughness_scale")) == doctest::Approx(0.35f));
	CHECK(Color(smat->get_shader_parameter("base_color")).is_equal_approx(Color(0.25f, 0.5f, 0.75f, 1.0f)));
	CHECK(Vector2(smat->get_shader_parameter("uv_scale")).is_equal_approx(Vector2(2.0f, 3.0f)));
	CHECK(Vector3(smat->get_shader_parameter("tint_vec3")).is_equal_approx(Vector3(0.9f, 0.8f, 0.7f)));
	CHECK(Vector4(smat->get_shader_parameter("grid_params")).is_equal_approx(Vector4(4.0f, 4.0f, 0.5f, 0.25f)));
	CHECK(Ref<Texture2D>(smat->get_shader_parameter("albedo_tex")).is_valid());
	CHECK(String(Dictionary(smat->get_meta("oc_haze_retro_source"))["material"]) == "materials/vault.bgsm");

	Ref<StandardMaterial3D> stdmat = mesh->surface_get_material(1);
	REQUIRE(stdmat.is_valid());
	CHECK(stdmat->get_albedo().is_equal_approx(Color(0.8f, 0.2f, 0.1f, 1.0f)));
	CHECK(stdmat->get_roughness() == doctest::Approx(0.6f));

	MeshInstance3D *overflow = Object::cast_to<MeshInstance3D>(mi->get_node_or_null(NodePath("Overflow1")));
	REQUIRE(overflow != nullptr);
	CHECK(overflow->get_transform().origin.is_equal_approx(Vector3(1.5f, 2.5f, -3.5f)));
	CHECK(overflow->is_in_group("fo4_overflow"));
	check_collision_tree(mi);
	memdelete(root_node);

	Error rscc_err = OK;
	Ref<PackedScene> rscc_packed = ResourceLoader::load(rscc_path, "PackedScene", ResourceFormatLoader::CACHE_MODE_IGNORE, &rscc_err);
	REQUIRE(rscc_err == OK);
	REQUIRE(rscc_packed.is_valid());
	Node *rscc_root = rscc_packed->instantiate();
	REQUIRE(rscc_root != nullptr);
	CHECK(rscc_root->get_name() == StringName("VaultDoor01"));
	memdelete(rscc_root);
}
#endif

} // namespace TestGardenSceneEmitter
