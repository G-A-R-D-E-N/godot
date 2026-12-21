/**************************************************************************/
/*  test_garden_nif_geom.h                                                */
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

#include "GardenCore/baker/baker_nif_geom.h"
#include "GardenCore/baker/baker_nif_scene_build.h"
#include "GardenCore/baker/baker_nif_spec_parse.h"

namespace TestGardenNifGeom {

#if GARDEN_NIF_HAS_SCENE_EMITTER

static GardenBaker::nif_conv_detail::PreparedPart make_grid_part(int p_cells, float p_offset_x, const String &p_name) {
	GardenBaker::nif_conv_detail::PreparedPart part;
	part.name = p_name;
	const int n = p_cells + 1;
	part.verts.resize(n * n);
	part.normals.resize(n * n);
	part.uvs.resize(n * n);
	for (int y = 0; y < n; y++) {
		for (int x = 0; x < n; x++) {
			part.verts.write[y * n + x] = Vector3(p_offset_x + x * 0.1f, y * 0.1f, 0.0f);
			part.normals.write[y * n + x] = Vector3(0, 0, 1);
			part.uvs.write[y * n + x] = Vector2(float(x) / p_cells, float(y) / p_cells);
		}
	}
	for (int y = 0; y < p_cells; y++) {
		for (int x = 0; x < p_cells; x++) {
			const int a = y * n + x, b = a + 1, c = a + n, d = c + 1;
			for (int i : { a, b, c, b, d, c }) {
				part.tris.push_back(i);
			}
		}
	}
	return part;
}

static void build_two_part_scene(const GardenBaker::nif_conv_detail::NifBatchJob &p_job, GardenBaker::SceneSpec &r_scene) {
	std::vector<GardenBaker::nif_conv_detail::PreparedPart> parts;
	parts.push_back(make_grid_part(24, 0.0f, "A"));
	parts.push_back(make_grid_part(24, 5.0f, "B"));
	parts[1].spec.material_index = -1;
	GardenBaker::NifConvertStats stats;
	GardenBaker::nif_conv_detail::build_scene_spec_from_parts(p_job, parts, std::vector<uint8_t>(), GardenBaker::CollisionBuildOutput(), r_scene, stats);
}

TEST_CASE("[GardenTextureBaker] NIF geometry pass spec keys parse and default off") {
	GardenBaker::nif_conv_detail::NifBatchJob plain;
	GardenBaker::nif_conv_detail::parse_nif_job(Dictionary(), plain);
	CHECK(plain.unwrap_texel_size == 0.0f);
	CHECK_FALSE(plain.mesh_lods);

	Dictionary d;
	d["unwrap_texel_size"] = 0.25f;
	d["mesh_lods"] = true;
	GardenBaker::nif_conv_detail::NifBatchJob job;
	GardenBaker::nif_conv_detail::parse_nif_job(d, job);
	CHECK(job.unwrap_texel_size == doctest::Approx(0.25f));
	CHECK(job.mesh_lods);
}

TEST_CASE("[GardenTextureBaker] NIF unwrap gate matches the C# PrepareMeshData conditions") {
	using GardenBaker::nif_conv_detail::nif_unwrap_applies;
	const Vector3 lo(0, 0, 0), hi(1, 1, 1);
	CHECK(nif_unwrap_applies(true, true, true, lo, hi, 20000));
	CHECK_FALSE(nif_unwrap_applies(false, true, true, lo, hi, 10));
	CHECK_FALSE(nif_unwrap_applies(true, false, true, lo, hi, 10));
	CHECK_FALSE(nif_unwrap_applies(true, true, false, lo, hi, 10));
	CHECK_FALSE(nif_unwrap_applies(true, true, true, lo, hi, 20001));
	CHECK_FALSE(nif_unwrap_applies(true, true, true, lo, lo, 10));
}

TEST_CASE("[GardenTextureBaker] NIF unwrap adds uv2 and a lightmap size hint per chunk and keeps names") {
	if (!GardenBaker::nif_conv_detail::nif_geometry_passes_supported()) {
		return;
	}
	GardenBaker::SceneSpec base;
	build_two_part_scene(GardenBaker::nif_conv_detail::NifBatchJob(), base);
	REQUIRE(base.meshes.size() == 1);
	CHECK_FALSE(base.meshes[0].has_lightmap_size_hint);
	CHECK(base.meshes[0].surfaces[0].uv2s.is_empty());

	GardenBaker::nif_conv_detail::NifBatchJob job;
	job.unwrap_texel_size = 0.05f;
	job.unwrap_active = true;
	GardenBaker::SceneSpec scene;
	build_two_part_scene(job, scene);
	REQUIRE(scene.meshes.size() == 1);
	const GardenBaker::MeshSpec &mesh = scene.meshes[0];
	CHECK(mesh.has_lightmap_size_hint);
	CHECK(mesh.lightmap_size_hint.x > 0);
	CHECK(mesh.lightmap_size_hint.y > 0);
	REQUIRE(mesh.surfaces.size() == 2);
	CHECK(mesh.surfaces[0].name == "A");
	CHECK(mesh.surfaces[1].name == "B");
	for (const GardenBaker::MeshSurfaceSpec &s : mesh.surfaces) {
		CHECK(s.uv2s.size() == s.vertices.size());
		CHECK(s.uvs.size() == s.vertices.size());
		CHECK(s.indices.size() == 24 * 24 * 6);
	}
}

TEST_CASE("[GardenTextureBaker] NIF mesh LODs add shorter index lists per surface") {
	if (!GardenBaker::nif_conv_detail::nif_geometry_passes_supported()) {
		return;
	}
	GardenBaker::SceneSpec base;
	build_two_part_scene(GardenBaker::nif_conv_detail::NifBatchJob(), base);
	CHECK(base.meshes[0].surfaces[0].lods.empty());

	GardenBaker::nif_conv_detail::NifBatchJob job;
	job.mesh_lods = true;
	GardenBaker::SceneSpec scene;
	build_two_part_scene(job, scene);
	REQUIRE(scene.meshes.size() == 1);
	for (const GardenBaker::MeshSurfaceSpec &s : scene.meshes[0].surfaces) {
		REQUIRE_FALSE(s.lods.empty());
		for (const GardenBaker::MeshLodSpec &lod : s.lods) {
			CHECK(lod.edge_length > 0.0f);
			CHECK(lod.indices.size() < s.indices.size());
		}
	}
}

#endif

} // namespace TestGardenNifGeom
