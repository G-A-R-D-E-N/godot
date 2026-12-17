/**************************************************************************/
/*  test_garden_nif_converter.h                                           */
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

#include "core/io/gpak_writer.h"

#include "modules/garden_texture_baker/baker_nif_collision.h"
#include "modules/garden_texture_baker/baker_nif_converter.h"
#include "modules/garden_texture_baker/baker_nif_gi.h"
#include "modules/garden_texture_baker/baker_nif_math.h"
#include "modules/garden_texture_baker/baker_nif_scene_build.h"
#include "modules/garden_texture_baker/baker_nif_skin.h"
#include "modules/garden_texture_baker/baker_nif_skycover.h"
#include "modules/garden_texture_baker/baker_nif_spec_parse.h"
#include "modules/garden_texture_baker/garden_texture_baker.h"

#include <cmath>
#include <vector>

namespace TestGardenNifConverter {

TEST_CASE("[GardenTextureBaker] NIF frame round-trip, winding flip, and normals match C# Fetch") {
	const float eng[6] = { 1.0f, 2.0f, 3.0f, -0.5f, 0.25f, 4.0f };
	std::vector<float> nif, back;
	GardenBaker::nif_frame_from_engine(eng, 6, GardenBaker::NIF_DEFAULT_UNITS_PER_METRE, nif);
	REQUIRE(nif.size() == 6);
	CHECK(nif[0] == doctest::Approx(1.0f * GardenBaker::NIF_DEFAULT_UNITS_PER_METRE));
	CHECK(nif[1] == doctest::Approx(-3.0f * GardenBaker::NIF_DEFAULT_UNITS_PER_METRE));
	CHECK(nif[2] == doctest::Approx(2.0f * GardenBaker::NIF_DEFAULT_UNITS_PER_METRE));

	GardenBaker::engine_frame_from_nif(nif.data(), nif.size(), 1.0f / GardenBaker::NIF_DEFAULT_UNITS_PER_METRE, back);
	REQUIRE(back.size() == 6);
	for (size_t i = 0; i < 6; i++) {
		CHECK(back[i] == doctest::Approx(eng[i]).epsilon(1e-5));
	}

	CHECK(GardenBaker::is_editor_marker_name("EditorMarker:0"));
	CHECK(GardenBaker::is_editor_marker_name("foo_editormarker_bar"));
	CHECK_FALSE(GardenBaker::is_editor_marker_name("WallConcrete01"));
	CHECK_FALSE(GardenBaker::is_editor_marker_name(nullptr));

	const uint32_t raw_idx[3] = { 0, 1, 2 };
	PackedInt32Array tris;
	GardenBaker::flip_winding_nif_to_godot(raw_idx, 3, tris);
	REQUIRE(tris.size() == 3);
	CHECK(tris[0] == 0);
	CHECK(tris[1] == 2);
	CHECK(tris[2] == 1);

	PackedVector3Array verts;
	verts.push_back(Vector3(0, 0, 0));
	verts.push_back(Vector3(1, 0, 0));
	verts.push_back(Vector3(0, 0, -1));
	PackedVector3Array norms;
	GardenBaker::compute_vertex_normals(verts, tris, norms);
	REQUIRE(norms.size() == 3);
	for (int i = 0; i < 3; i++) {
		CHECK(norms[i].x == doctest::Approx(0.0));
		CHECK(norms[i].y == doctest::Approx(1.0));
		CHECK(norms[i].z == doctest::Approx(0.0));
	}
}

TEST_CASE("[GardenTextureBaker] NIF Fo4TangentFrame handedness and degenerate fallback") {
	PackedVector3Array norm_normals;
	norm_normals.push_back(Vector3(0, 1, 0));
	norm_normals.push_back(Vector3(0, 1, 0));
	const float raw_n[6] = { 0, 1, 0, 0, 1, 0 };
	const float raw_t[8] = { 1, 0, 0, 1.0f, 1, 0, 0, -1.0f };
	PackedFloat32Array out_t;
	REQUIRE(GardenBaker::build_plain_tangents(raw_n, raw_t, norm_normals, out_t));
	REQUIRE(out_t.size() == 8);
	CHECK(out_t[2] == doctest::Approx(-1.0f));
	CHECK(out_t[3] == doctest::Approx(-1.0f));
	CHECK(out_t[6] == doctest::Approx(1.0f));
	CHECK(out_t[7] == doctest::Approx(1.0f));

	Vector3 tg;
	float sign = 0.0f;
	GardenBaker::fo4_tangent_from_nif(Vector3(0, 1, 0), Vector3(1, 0, 0), Vector3(0, 0, 0), false, tg, sign);
	CHECK(tg.z == doctest::Approx(-1.0));
	CHECK(sign == doctest::Approx(-1.0f));
}

TEST_CASE("[GardenTextureBaker] NIF NifXf and SkinRestPose deform off-bind bone and verify at-bind") {
	using GardenBaker::NifXf;
	const float rot90z[9] = { 0, -1, 0, 1, 0, 0, 0, 0, 1 };
	const float tr[3] = { 10.0f, 20.0f, 30.0f };
	const NifXf xf = NifXf::from_floats(rot90z, tr, 2.0f);
	const NifXf id_check = xf.compose(xf.inverse());
	double dr = 0.0, dt = 0.0, ds = 0.0;
	id_check.deviation_from_identity(dr, dt, ds);
	CHECK(dr < 1e-12);
	CHECK(dt < 1e-12);
	CHECK(ds < 1e-12);

	GardenBaker::SkinRestShapeData skin;
	skin.name = "Mesh";
	const float id_rot[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
	const float z0[3] = { 0, 0, 0 };
	const float shift[3] = { 5.0f, 0.0f, 0.0f };
	skin.bone_to_global = { NifXf::from_floats(id_rot, z0, 1.0f), NifXf::from_floats(id_rot, shift, 1.0f) };
	skin.skin_to_bone = { NifXf::identity(), NifXf::identity() };
	skin.indices = { 0, 0, 0, 0, 1, 0, 0, 0 };
	skin.weights = { 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f };

	std::vector<float> verts = { 1.0f, 2.0f, 3.0f, 1.0f, 2.0f, 3.0f };
	const GardenBaker::SkinRestResult res = GardenBaker::pose_skin_rest_shape(skin, verts, nullptr, nullptr, nullptr);
	CHECK(res.verified);
	CHECK(res.bones_off_bind == 1);
	CHECK(res.vertices_moved == 1);
	CHECK(verts[0] == doctest::Approx(1.0f));
	CHECK(verts[3] == doctest::Approx(6.0f));
	CHECK(verts[4] == doctest::Approx(2.0f));
	CHECK(verts[5] == doctest::Approx(3.0f));
}

TEST_CASE("[GardenTextureBaker] NIF SkyCover detects opaque ceiling plate over glass and roof lid") {
	auto make_quad = [](float p_y, bool p_down) {
		PackedVector3Array v;
		v.push_back(Vector3(0, p_y, 0));
		v.push_back(Vector3(2, p_y, 0));
		v.push_back(Vector3(2, p_y, 2));
		v.push_back(Vector3(0, p_y, 2));
		PackedInt32Array t;
		t.push_back(0);
		t.push_back(1);
		t.push_back(2);
		t.push_back(0);
		t.push_back(2);
		t.push_back(3);
		PackedVector3Array n;
		const Vector3 nv(0, p_down ? -1.0f : 1.0f, 0);
		for (int i = 0; i < 4; i++) {
			n.push_back(nv);
		}
		return std::make_tuple(v, t, n);
	};
	auto [gv, gt, gn] = make_quad(0.0f, false);
	auto [pv, pt, pn] = make_quad(0.1f, true);
	auto [lv, lt, ln] = make_quad(0.7f, false);

	std::vector<GardenBaker::SkyCoverSurfaceInput> surfs = {
		{ &gv, &gt, &gn, false, true, false, true },
		{ &pv, &pt, &pn, true, false, false, false },
		{ &lv, &lt, &ln, true, false, false, false },
	};
	const std::vector<uint8_t> flags = GardenBaker::find_sky_cover_flags(surfs);
	REQUIRE(flags.size() == 3);
	CHECK(flags[0] == 0);
	CHECK(flags[1] == 1);
	CHECK(flags[2] == 1);

	pt.push_back(0);
	pt.push_back(1);
	pt.push_back(99);
	pt.push_back(-1);
	pt.push_back(1);
	pt.push_back(2);
	lt.push_back(7);
	lt.push_back(8);
	lt.push_back(9);
	const std::vector<uint8_t> bad = GardenBaker::find_sky_cover_flags(surfs);
	REQUIRE(bad.size() == 3);
	CHECK(bad[0] == 0);
	CHECK(bad[1] == 1);
	CHECK(bad[2] == 1);
}

TEST_CASE("[GardenTextureBaker] NIF Havok layer filter, collision basis, and GI albedo parity") {
	const GardenBaker::HavokLayerFilter empty;
	CHECK_FALSE(empty.is_nothing(0));
	CHECK_FALSE(empty.is_nothing(12));
	CHECK_FALSE(empty.is_pick_only(0));
	CHECK_FALSE(empty.is_pick_only(15));

	PackedInt32Array nothing_layers;
	nothing_layers.push_back(12);
	nothing_layers.push_back(54);
	nothing_layers.push_back(-3);
	Dictionary layer_dict;
	layer_dict["collides_with_nothing_layers"] = nothing_layers;
	layer_dict["non_collidable_layer"] = 15;
	GardenBaker::HavokLayerFilter f;
	GardenBaker::nif_conv_detail::parse_layer_filter(layer_dict, f);
	CHECK(f.is_nothing(12));
	CHECK(f.is_nothing(54));
	CHECK_FALSE(f.is_nothing(1));
	CHECK(f.is_pick_only(15));
	CHECK_FALSE(f.is_pick_only(1));

	GardenBaker::HavokLayerFilter unset;
	GardenBaker::nif_conv_detail::parse_layer_filter(Dictionary(), unset);
	CHECK(unset.collides_with_nothing.empty());
	CHECK_FALSE(unset.is_pick_only(15));

	const Basis cap_x = GardenBaker::collision_capsule_basis(Vector3(2, 0, 0));
	const Vector3 aligned = cap_x.xform(Vector3(0, 1, 0));
	CHECK(aligned.x == doctest::Approx(1.0).epsilon(1e-5));
	CHECK(aligned.y == doctest::Approx(0.0).epsilon(1e-5));

	GardenBaker::GiAlbedoHint hint;
	hint.present = true;
	hint.width = 2;
	hint.height = 2;
	hint.rgba8.resize(16);
	for (int i = 0; i < 16; i += 4) {
		hint.rgba8.write[i + 0] = 255;
		hint.rgba8.write[i + 1] = 0;
		hint.rgba8.write[i + 2] = 0;
		hint.rgba8.write[i + 3] = 255;
	}
	PackedVector3Array v;
	v.push_back(Vector3(0, 0, 0));
	v.push_back(Vector3(1, 0, 0));
	v.push_back(Vector3(0, 1, 0));
	PackedInt32Array t;
	t.push_back(0);
	t.push_back(1);
	t.push_back(2);
	PackedVector2Array uv;
	uv.push_back(Vector2(0, 0));
	uv.push_back(Vector2(1, 0));
	uv.push_back(Vector2(0, 1));
	const GardenBaker::GiAlbedoResult gi = GardenBaker::compute_surface_gi_albedo(hint, v, t, uv, PackedColorArray());
	REQUIRE(gi.valid);
	CHECK(gi.gi_albedo.x == doctest::Approx(1.0).epsilon(1e-3));
	CHECK(gi.gi_albedo.y == doctest::Approx(0.0).epsilon(1e-3));

#if GARDEN_NIF_HAS_SCENE_EMITTER
	GardenBaker::SceneSpec scene;
	scene.materials.push_back(GardenBaker::MaterialSpec());
	GardenBaker::nif_conv_detail::PreparedPart part;
	part.spec.material_index = 0;
	part.spec.gi_hint = hint;
	part.verts = v;
	part.tris = t;
	part.uvs = uv;
	const GardenBaker::MeshSurfaceSpec surf = GardenBaker::nif_conv_detail::make_part_surface(scene, part);
	REQUIRE(scene.materials.size() == 2);
	CHECK(surf.material_index == 1);
	CHECK(surf.vertices.size() == 3);
	bool has_gi_albedo = false;
	for (const std::pair<String, GardenBaker::SpecValue> &param : scene.materials[1].params) {
		has_gi_albedo = has_gi_albedo || param.first == "gi_albedo";
	}
	CHECK(has_gi_albedo);
#endif
}

TEST_CASE("[GardenTextureBaker] NIF batch gracefully falls back when radicle library is absent") {
	CHECK(GardenBaker::execute_nif_batch_to_gpak(String(), Array()).is_empty());

	Dictionary s0;
	s0["nif_path"] = "meshes/nonexistent.nif";
	s0["virtual_path"] = "meshes/nonexistent.scn";
	Array specs;
	specs.push_back(s0);
	specs.push_back(42);

	GardenTextureBaker baker;
	const Array res = baker.bake_nif_batch_to_gpak("C:/nonexistent/missing_radicle_lib.dll", specs);
	REQUIRE(res.size() == 2);
	const Dictionary r0 = res[0];
	CHECK_FALSE(bool(r0["ok"]));
	CHECK(bool(r0["fallback"]));
	CHECK(String(r0["virtual_path"]) == "meshes/nonexistent.scn");
	CHECK_FALSE(String(r0["error"]).is_empty());

	const Dictionary r1 = res[1];
	CHECK_FALSE(bool(r1["ok"]));
	CHECK_FALSE(bool(r1["fallback"]));
}

TEST_CASE("[GardenTextureBaker] NIF batch rejects later duplicate virtual_path with a GpakWriter") {
	Array specs;
	for (int i = 0; i < 2; i++) {
		Dictionary s;
		s["nif_path"] = vformat("meshes/dup_%d.nif", i);
		s["virtual_path"] = "meshes/dup/same.scn";
		specs.push_back(s);
	}

	const String gpak_path = TestUtils::get_temp_path("garden_nif_converter_dup.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	REQUIRE(writer->open(gpak_path, 0, "user://nifdup/", false, 1) == OK);

	GardenTextureBaker baker;
	const Array res = baker.bake_nif_batch_to_gpak("C:/nonexistent/missing_radicle_lib.dll", specs, writer);
	CHECK(writer->get_entry_count() == 0);
	writer->abort();
	REQUIRE(res.size() == 2);

	const Dictionary first = res[0];
	CHECK_FALSE(bool(first["ok"]));
	CHECK(String(first["error"]) != "duplicate virtual_path: meshes/dup/same.scn");
	const Dictionary second = res[1];
	CHECK_FALSE(bool(second["ok"]));
	CHECK_FALSE(bool(second["fallback"]));
	CHECK(String(second["error"]) == "duplicate virtual_path: meshes/dup/same.scn");
}

#if GARDEN_NIF_HAS_SCENE_EMITTER
TEST_CASE("[GardenTextureBaker] NIF collision-only scene preserves pick-only shapes") {
	GardenBaker::nif_conv_detail::NifBatchJob job;
	job.root_name = "PickOnly";
	job.pick_only_layer = 9U;
	GardenBaker::CollisionBuildOutput col;
	col.pick_shapes.push_back(GardenBaker::PlacedCollisionShape());
	std::vector<GardenBaker::nif_conv_detail::PreparedPart> parts;
	GardenBaker::SceneSpec scene;
	GardenBaker::NifConvertStats stats;
	GardenBaker::nif_conv_detail::build_scene_spec_from_parts(job, parts, std::vector<uint8_t>(), col, scene, stats);
	CHECK(stats.is_collision_only);
	CHECK_FALSE(stats.is_marker);
	REQUIRE(scene.nodes.size() == 2);
	CHECK(scene.nodes[0].type == "StaticBody3D");
	CHECK(scene.nodes[0].name == "PickOnly");
	CHECK(scene.nodes[0].parent == -1);
	CHECK(scene.nodes[0].collision_layer == 9U);
	CHECK(scene.nodes[0].collision_mask == 0U);
	CHECK(scene.nodes[1].type == "CollisionShape3D");
	CHECK(scene.nodes[1].parent == 0);
	CHECK(scene.shapes.size() == 1);

	GardenBaker::CollisionBuildOutput mixed;
	mixed.solid_shapes.push_back(GardenBaker::PlacedCollisionShape());
	mixed.pick_shapes.push_back(GardenBaker::PlacedCollisionShape());
	GardenBaker::SceneSpec mixed_scene;
	GardenBaker::NifConvertStats mixed_stats;
	GardenBaker::nif_conv_detail::build_scene_spec_from_parts(job, parts, std::vector<uint8_t>(), mixed, mixed_scene, mixed_stats);
	CHECK(mixed_stats.is_collision_only);
	REQUIRE(mixed_scene.nodes.size() == 4);
	CHECK(mixed_scene.nodes[0].name == "PickOnly");
	CHECK(mixed_scene.nodes[1].parent == 0);
	CHECK(mixed_scene.nodes[2].name == "PickCollision");
	CHECK(mixed_scene.nodes[2].parent == 0);
	CHECK(mixed_scene.nodes[2].collision_layer == 9U);
	CHECK(mixed_scene.nodes[2].collision_mask == 0U);
	CHECK(mixed_scene.nodes[3].parent == 2);
	CHECK(mixed_scene.shapes.size() == 2);
}

TEST_CASE("[GardenTextureBaker] NIF pick-only collision beside meshes still emits the PickCollision body") {
	GardenBaker::nif_conv_detail::NifBatchJob job;
	job.root_name = "PickMesh";
	GardenBaker::CollisionBuildOutput col;
	col.pick_shapes.push_back(GardenBaker::PlacedCollisionShape());
	GardenBaker::SceneSpec scene;
	GardenBaker::nif_conv_detail::attach_collision_nodes(scene, col, 7U);
	REQUIRE(scene.nodes.size() == 2);
	CHECK(scene.nodes[0].name == "PickCollision");
	CHECK(scene.nodes[0].collision_layer == 7U);
	CHECK(scene.nodes[1].type == "CollisionShape3D");
}
#endif

} // namespace TestGardenNifConverter
