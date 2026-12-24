/**************************************************************************/
/*  smoke_meshes_gaps.cpp                                                 */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

#include "garden_baker_meshes_gaps.h"

#include "GardenCore/baker/baker_cluster_trees.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_tree_file.h"

#include "core/os/memory.h"
#include "scene/resources/3d/importer_mesh.h"
#include "scene/resources/surface_tool.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

extern bool (*array_mesh_lightmap_unwrap_callback)(
		float p_texel_size,
		const float *p_vertices,
		const float *p_normals,
		int p_vertex_count,
		const int *p_indices,
		int p_index_count,
		const uint8_t *p_cache_data,
		bool *r_use_cache,
		uint8_t **r_mesh_cache,
		int *r_mesh_cache_size,
		float **r_uv,
		int **r_vertex,
		int *r_vertex_count,
		int **r_index,
		int *r_index_count,
		int *r_size_hint_x,
		int *r_size_hint_y);

namespace {

std::string b64_encode(const uint8_t *p_data, size_t p_len) {
	static constexpr char kAlpha[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	out.reserve(((p_len + 2) / 3) * 4);
	for (size_t i = 0; i < p_len; i += 3) {
		const uint32_t a = p_data[i];
		const uint32_t b = (i + 1 < p_len) ? p_data[i + 1] : 0;
		const uint32_t c = (i + 2 < p_len) ? p_data[i + 2] : 0;
		const uint32_t t = (a << 16) | (b << 8) | c;
		out.push_back(kAlpha[(t >> 18) & 0x3F]);
		out.push_back(kAlpha[(t >> 12) & 0x3F]);
		out.push_back((i + 1 < p_len) ? kAlpha[(t >> 6) & 0x3F] : '=');
		out.push_back((i + 2 < p_len) ? kAlpha[t & 0x3F] : '=');
	}
	return out;
}

bool expect_contains(const char *p_label, const char *p_json, const char *p_needle) {
	if (p_json == nullptr || std::strstr(p_json, p_needle) == nullptr) {
		std::printf("FAIL [%s]: expected '%s' in '%s'\n", p_label, p_needle, p_json ? p_json : "(null)");
		std::fflush(stdout);
		return false;
	}
	return true;
}

bool check_rc(const char *p_label, int32_t p_rc, bool p_expect_zero, const char *p_json) {
	const bool ok = p_expect_zero ? (p_rc == 0) : (p_rc != 0);
	if (!ok) {
		std::printf("FAIL [%s]: rc=%d json='%s'\n", p_label, p_rc, p_json ? p_json : "(null)");
		std::fflush(stdout);
	}
	return ok;
}

int test_capabilities() {
	char *out = nullptr;
	const int32_t rc = garden_baker_nif_batch_capabilities_v1(nullptr, &out);
	const bool ok = check_rc("caps_rc", rc, true, out) &&
			expect_contains("caps_ok", out, "\"ok\":true") &&
			expect_contains("caps_geom", out, "\"nif_batch_geometry_passes_supported\":true") &&
			expect_contains("caps_lods", out, "\"mesh_lods_supported\":true") &&
			expect_contains("caps_unwrap", out, "\"lightmap_unwrap_supported\":true") &&
			expect_contains("caps_scenery", out, "\"scenery_geometry_linked\":true") &&
			expect_contains("caps_trees", out, "\"cluster_trees_supported\":true");
	garden_baker_free_string(out);
	return ok ? 0 : 1;
}

int test_hex_lattice() {
	char *out = nullptr;
	int32_t rc = garden_baker_detect_hex_lattice_batch_v1(nullptr, &out);
	if (!check_rc("hex_null_rc", rc, false, out) || !expect_contains("hex_null", out, "\"ok\":false")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	std::vector<uint8_t> flat_nrm(16 * 16 * 4, 255);
	for (size_t i = 0; i < 16u * 16u; i++) {
		flat_nrm[i * 4 + 0] = 128;
		flat_nrm[i * 4 + 1] = 128;
		flat_nrm[i * 4 + 2] = 255;
		flat_nrm[i * 4 + 3] = 255;
	}
	const std::string req = "{\"specs\":[{\"normal_rgba8_base64\":\"" + b64_encode(flat_nrm.data(), flat_nrm.size()) +
			"\",\"normal_width\":16,\"normal_height\":16}]}";
	rc = garden_baker_detect_hex_lattice_batch_v1(req.c_str(), &out);
	const bool ok = check_rc("hex_ok_rc", rc, true, out) &&
			expect_contains("hex_ok", out, "\"ok\":true") &&
			expect_contains("hex_flat", out, "\"flat\":true");
	garden_baker_free_string(out);
	return ok ? 0 : 1;
}

int test_mesh_scenes() {
	char *out = nullptr;
	int32_t rc = garden_baker_bake_mesh_scenes_batch_v1(nullptr, &out);
	if (!check_rc("scene_null_rc", rc, false, out) || !expect_contains("scene_null", out, "\"ok\":false")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const char *req =
			"{\"specs\":[{\"virtual_path\":\"meshes/tri.scn\","
			"\"meshes\":[{\"surfaces\":[{\"primitive\":3,"
			"\"aabb\":[0,0,0,1,1,0],"
			"\"custom0\":[1,0,0,1,0,1,0,1,0,0,1,1],\"custom0_format\":7,"
			"\"vertices\":[0,0,0,1,0,0,0,1,0],"
			"\"normals\":[0,0,1,0,0,1,0,0,1],"
			"\"indices\":[0,1,2]}]}],"
			"\"nodes\":[{\"type\":\"MeshInstance3D\",\"name\":\"Root\",\"mesh\":0}]}]}";
	rc = garden_baker_bake_mesh_scenes_batch_v1(req, &out);
	const bool ok = check_rc("scene_ok_rc", rc, true, out) &&
			expect_contains("scene_ok", out, "\"ok\":true") &&
			expect_contains("scene_bytes", out, "\"scn_bytes_base64\":\"UlNSQw");
	garden_baker_free_string(out);
	return ok ? 0 : 1;
}

int test_vertex_occlusion() {
	char *out = nullptr;
	int32_t rc = garden_baker_bake_vertex_occlusion_batch_v1(nullptr, &out);
	if (!check_rc("occ_null_rc", rc, false, out) || !expect_contains("occ_null", out, "\"ok\":false")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	rc = garden_baker_bake_vertex_occlusion_batch_v1("{\"specs\":[{}]}", &out);
	if (!check_rc("occ_empty_rc", rc, false, out) || !expect_contains("occ_empty", out, "positions")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const char *req =
			"{\"specs\":[{\"positions\":[0,0,0,1,0,0,0,0,1],"
			"\"normals\":[0,1,0,0,1,0,0,1,0],"
			"\"indices\":[0,1,2],\"triangle_flags\":[2],\"triangle_opacity\":[255],"
			"\"bbox_min\":[0,0,0],\"bbox_max\":[1,0,1],\"rays\":8}]}";
	rc = garden_baker_bake_vertex_occlusion_batch_v1(req, &out);
	const bool ok = check_rc("occ_ok_rc", rc, true, out) &&
			expect_contains("occ_ok", out, "\"ok\":true") &&
			expect_contains("occ_results", out, "\"results\":[[");
	garden_baker_free_string(out);
	return ok ? 0 : 1;
}

int test_real_lods() {
	constexpr int N = 8;
	PackedVector3Array verts;
	PackedVector3Array nrms;
	PackedInt32Array idx;
	for (int y = 0; y <= N; y++) {
		for (int x = 0; x <= N; x++) {
			verts.push_back(Vector3(static_cast<real_t>(x), static_cast<real_t>(0), static_cast<real_t>(y)));
			nrms.push_back(Vector3(static_cast<real_t>(0), static_cast<real_t>(1), static_cast<real_t>(0)));
		}
	}
	for (int y = 0; y < N; y++) {
		for (int x = 0; x < N; x++) {
			const int32_t a = y * (N + 1) + x;
			const int32_t b = a + 1;
			const int32_t c = a + (N + 1);
			const int32_t d = c + 1;
			idx.push_back(a);
			idx.push_back(c);
			idx.push_back(b);
			idx.push_back(b);
			idx.push_back(c);
			idx.push_back(d);
		}
	}
	Array arrays;
	arrays.resize(Mesh::ARRAY_MAX);
	arrays[Mesh::ARRAY_VERTEX] = verts;
	arrays[Mesh::ARRAY_NORMAL] = nrms;
	arrays[Mesh::ARRAY_INDEX] = idx;
	ImporterMesh mesh;
	mesh.add_surface(Mesh::PRIMITIVE_TRIANGLES, arrays);
	mesh.generate_lods(60.0f, Array());
	const int lod_count = mesh.get_surface_lod_count(0);
	if (lod_count <= 0) {
		std::printf("FAIL [real_lods]: expected >= 1 LOD, got %d\n", lod_count);
		std::fflush(stdout);
		return 1;
	}
	const PackedInt32Array lod0 = mesh.get_surface_lod_indices(0, 0);
	if (lod0.is_empty() || lod0.size() >= idx.size()) {
		std::printf("FAIL [real_lods]: bad LOD0 size %lld vs %lld\n", static_cast<long long>(lod0.size()), static_cast<long long>(idx.size()));
		std::fflush(stdout);
		return 1;
	}
	return 0;
}

int test_real_xatlas_unwrap() {
	garden_baker_install_real_nif_geom();
	if (array_mesh_lightmap_unwrap_callback == nullptr) {
		std::printf("FAIL [real_xatlas]: callback is null\n");
		std::fflush(stdout);
		return 1;
	}
	const float verts[] = { 0, 0, 0, 2, 0, 0, 2, 2, 0, 0, 2, 0 };
	const float norms[] = { 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1 };
	const int indices[] = { 0, 1, 2, 0, 2, 3 };
	bool use_cache = false;
	uint8_t *cache = nullptr;
	int cache_sz = 0;
	float *uv = nullptr;
	int *out_v = nullptr;
	int out_vc = 0;
	int *out_i = nullptr;
	int out_ic = 0;
	int sx = 0;
	int sy = 0;
	const bool ok = array_mesh_lightmap_unwrap_callback(0.25f, verts, norms, 4, indices, 6, nullptr, &use_cache, &cache, &cache_sz, &uv, &out_v, &out_vc, &out_i, &out_ic, &sx, &sy);
	memfree(cache);
	memfree(uv);
	memfree(out_v);
	memfree(out_i);
	if (!ok || sx <= 0 || sy <= 0 || out_vc <= 0 || out_ic != 6) {
		std::printf("FAIL [real_xatlas]: ok=%d sx=%d sy=%d vc=%d ic=%d\n", ok ? 1 : 0, sx, sy, out_vc, out_ic);
		std::fflush(stdout);
		return 1;
	}
	return 0;
}

GardenBaker::MeshSurfaceSpec make_bumpy_sheet(int p_side, int p_material) {
	GardenBaker::MeshSurfaceSpec sheet;
	sheet.primitive = 3;
	sheet.material_index = p_material;
	for (int y = 0; y <= p_side; y++) {
		for (int x = 0; x <= p_side; x++) {
			sheet.vertices.push_back(Vector3(x * 0.1, 0.05 * ((x * 7 + y * 3) % 5), y * 0.1));
			sheet.normals.push_back(Vector3(0, 1, 0));
		}
	}
	for (int y = 0; y < p_side; y++) {
		for (int x = 0; x < p_side; x++) {
			const int at = y * (p_side + 1) + x;
			for (const int corner : { at, at + 1, at + p_side + 1, at + 1, at + p_side + 2, at + p_side + 1 }) {
				sheet.indices.push_back(corner);
			}
		}
	}
	return sheet;
}

int test_cluster_trees() {
	using namespace RendererRD;
	constexpr int SIDE = 40;
	GardenBaker::SceneSpec scene;
	scene.virtual_path = "meshes/sheet.scn";
	scene.materials.resize(2);
	scene.materials[0].shader_path = "res://shaders/wall.gdshader";
	scene.materials[1].shader_path = "res://shaders/wall_blend.gdshader";
	scene.meshes.resize(3);
	scene.meshes[0].surfaces = { make_bumpy_sheet(4, 1), make_bumpy_sheet(SIDE, 0) };
	scene.meshes[1].surfaces = { make_bumpy_sheet(4, 1) };
	scene.meshes[2].surfaces = { make_bumpy_sheet(4, 0) };
	scene.nodes.resize(3);
	for (int i = 0; i < 3; i++) {
		scene.nodes[i].mesh_index = i;
		scene.nodes[i].visible = i != 2;
	}
	std::vector<GardenBaker::ClusterTree> trees;
	String error;
	if (!GardenBaker::build_cluster_trees(scene, "res://Converted/", trees, error)) {
		std::fprintf(stderr, "FAIL trees_build: %s\n", error.utf8().get_data());
		return 1;
	}
	if (trees.size() != 1 || trees[0].mesh_path != String("res://Converted/meshes/sheet.scn::ArrayMesh_0") || trees[0].source_triangles != SIDE * SIDE * 2) {
		std::fprintf(stderr, "FAIL trees_choice: %d trees\n", static_cast<int>(trees.size()));
		return 1;
	}
	LocalVector<VisbufTreeFile::View> blocks;
	if (!VisbufTreeFile::open_set(trees[0].bytes.data(), trees[0].bytes.size(), blocks) || VisbufTreeFile::check_set(blocks) != nullptr) {
		std::fprintf(stderr, "FAIL trees_read_back\n");
		return 1;
	}
	const String path = "smoke_cluster_trees.gvp";
	if (GardenBaker::write_cluster_tree_pack(path, trees) != OK) {
		std::fprintf(stderr, "FAIL trees_write\n");
		return 1;
	}
	std::ifstream file("smoke_cluster_trees.gvp", std::ios::binary);
	const std::string pack((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	file.close();
	const size_t start = sizeof(VisbufTreePackHead) + sizeof(VisbufTreePackEntry);
	const bool kept = pack.size() == start + trees[0].bytes.size() && std::memcmp(pack.data() + start, trees[0].bytes.data(), trees[0].bytes.size()) == 0;
	std::remove("smoke_cluster_trees.gvp");
	std::remove("smoke_cluster_trees_names.txt");
	if (!kept) {
		std::fprintf(stderr, "FAIL trees_pack: %d bytes\n", static_cast<int>(pack.size()));
		return 1;
	}
	return 0;
}

} // namespace

int main() {
	if (test_capabilities() != 0 || test_hex_lattice() != 0 || test_mesh_scenes() != 0 || test_vertex_occlusion() != 0) {
		return 1;
	}
	if (test_real_lods() != 0 || test_real_xatlas_unwrap() != 0) {
		return 1;
	}
	if (test_cluster_trees() != 0) {
		return 1;
	}
	std::printf("garden_baker_smoke_meshes_gaps: ALL PASSED\n");
	return 0;
}
