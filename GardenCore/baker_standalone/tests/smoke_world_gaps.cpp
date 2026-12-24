/**************************************************************************/
/*  smoke_world_gaps.cpp                                                  */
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

#include "garden_baker_world_extras_api.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

namespace {

bool has(const char *p_haystack, const char *p_needle) {
	return p_haystack != nullptr && p_needle != nullptr && std::strstr(p_haystack, p_needle) != nullptr;
}

bool expect_err(int32_t p_rc, char **p_json, const char *p_label) {
	char *json = (p_json != nullptr) ? *p_json : nullptr;
	if (p_json != nullptr) {
		*p_json = nullptr;
	}
	const bool ok = (p_rc != 0) && has(json, "\"ok\":false");
	if (!ok) {
		std::fprintf(stderr, "FAIL %s: expected error (rc=%d, json=%s)\n", p_label, int(p_rc), json ? json : "<null>");
	}
	garden_baker_free_string(json);
	return ok;
}

bool expect_ok(int32_t p_rc, char **p_json, const char *p_needle, const char *p_label) {
	char *json = (p_json != nullptr) ? *p_json : nullptr;
	if (p_json != nullptr) {
		*p_json = nullptr;
	}
	const bool ok = (p_rc == 0) && has(json, "\"ok\":true") && has(json, p_needle);
	if (!ok) {
		std::fprintf(stderr, "FAIL %s: rc=%d missing '%s' in json=%s\n", p_label, int(p_rc), p_needle, json ? json : "<null>");
	}
	garden_baker_free_string(json);
	return ok;
}

bool expect_near_field(int32_t p_rc, char **p_json, const char *p_key, const char *p_label) {
	char *json = (p_json != nullptr) ? *p_json : nullptr;
	if (p_json != nullptr) {
		*p_json = nullptr;
	}
	const char *pos = (json != nullptr) ? std::strstr(json, p_key) : nullptr;
	double val = -1.0;
	char *end = nullptr;
	if (pos != nullptr) {
		val = std::strtod(pos + std::strlen(p_key), &end);
	}
	const bool parsed = (pos != nullptr) && (end != pos + std::strlen(p_key)) && std::isfinite(val);
	const bool ok = (p_rc == 0) && has(json, "\"ok\":true") && has(json, "\"is_infinite\":false") && parsed && std::fabs(val) < 1e-12;
	if (!ok) {
		std::fprintf(stderr, "FAIL %s: rc=%d bad '%s' in json=%s\n", p_label, int(p_rc), p_key, json ? json : "<null>");
	}
	garden_baker_free_string(json);
	return ok;
}

bool test_validation() {
	char *out = nullptr;
	if (!expect_err(garden_baker_far_shadow_raster_v1(nullptr, &out), &out, "far_shadow null")) {
		return false;
	}
	if (!expect_err(garden_baker_impostor_bake_v1("{}", &out), &out, "impostor empty")) {
		return false;
	}
	if (!expect_err(garden_baker_proxy_bake_v1("{}", &out), &out, "proxy empty")) {
		return false;
	}
	if (!expect_err(garden_baker_ambient_occlusion_v1("{}", &out), &out, "ao empty")) {
		return false;
	}
	if (!expect_err(garden_baker_water_fft_cpu_v1("{\"op\":\"water_wave\"}", &out), &out, "water_wave gpu required")) {
		return false;
	}
	if (!expect_err(garden_baker_exterior_cell_refs_v1("{}", &out), &out, "cell_refs empty")) {
		return false;
	}
	if (!expect_err(garden_baker_cubemap_sun_bake_v1("{\"op\":\"bad\"}", &out), &out, "cubemap bad op")) {
		return false;
	}
	return expect_err(garden_baker_scenery_geometry_v1("{\"op\":\"bad\"}", &out), &out, "scenery bad op");
}

bool test_far_shadow_and_ao() {
	const char *fs_req =
			"{\"positions\":[0.2,0.2,5.0,0.8,0.2,5.0,0.2,0.8,5.0],"
			"\"mesh_triangle_counts\":[1],\"placement_meshes\":[0],"
			"\"matrices\":[1,0,0,0,0,1,0,0,0,0,1,0],"
			"\"min_cell_x\":0,\"min_cell_y\":0,\"max_cell_x\":0,\"max_cell_y\":0,"
			"\"cell_metres\":1.0,\"texel_metres\":0.5,\"texels_per_cell\":2,\"sub_samples\":2,\"spacing\":0.1}";
	char *out = nullptr;
	if (!expect_ok(garden_baker_far_shadow_raster_v1(fs_req, &out), &out, "\"samples\":", "far_shadow raster")) {
		return false;
	}
	const char *ao_req =
			"{\"scene\":{\"occluders\":{\"nodes\":[],\"triangles\":[],\"ids\":[]},\"object_count\":0},"
			"\"params\":{\"radius\":1.0,\"bias\":0.01,\"enclosed_distance\":0.5,\"rays\":4,\"ignore_own\":false,"
			"\"golden\":2.399963229728653,\"pi\":3.141592653589793,\"ground_lift\":0.01,"
			"\"alpha_opacity\":0.5,\"alpha_skip\":0.05,\"back_face_tolerance\":0.0,"
			"\"escape_tolerance\":0.0,\"enclosed_fraction\":0.5,\"coplanar_slack\":0.001,"
			"\"max_alpha_layers\":4,\"terrain_steps\":0},"
			"\"points\":{\"positions\":[0,0,0],\"normals\":[0,1,0],"
			"\"receiver_objects\":[-1],\"receiver_alpha\":[0],\"skyward\":[1]}}";
	return expect_ok(garden_baker_ambient_occlusion_v1(ao_req, &out), &out, "\"values\":[", "ao empty scene sample");
}

bool test_fft_and_media() {
	const char *hex_req =
			"{\"op\":\"hex_fft2\",\"width\":2,\"height\":2,\"inverse\":false,"
			"\"re\":[1,2,3,4],\"im\":[0,0,0,0]}";
	char *out = nullptr;
	if (!expect_ok(garden_baker_water_fft_cpu_v1(hex_req, &out), &out, "\"re\":[10,", "hex_fft2 forward")) {
		return false;
	}
	std::string normals;
	for (int i = 0; i < 4 * 4; i++) {
		if (i > 0) {
			normals.push_back(',');
		}
		normals.append("128,128,255,255");
	}
	const std::string n2h_req =
			"{\"op\":\"normal_to_height\",\"width\":4,\"height\":4,\"bytes_per_pixel\":4,"
			"\"normal_pixels\":[" +
			normals + "]}";
	if (!expect_ok(garden_baker_water_fft_cpu_v1(n2h_req.c_str(), &out), &out, "\"slope_residual\":", "normal_to_height flat")) {
		return false;
	}
	const char *dm_req =
			"{\"grid_x\":0,\"grid_y\":0,\"size\":2,\"bin_samples\":1,\"heights\":[0,0,0,0],"
			"\"world_to_local\":[],\"bounds_min\":[],\"bounds_max\":[],\"scales\":[],\"kinds\":[]}";
	if (!expect_ok(garden_baker_detail_mask_bake_v1(dm_req, &out), &out, "\"all_unmasked\":true", "detail_mask empty")) {
		return false;
	}
	const char *cube_req =
			"{\"op\":\"cubemap_layer\",\"width\":1,\"height\":1,\"layer_width\":1,\"layer_height\":1,"
			"\"chain\":false,\"rgba\":[100,100,100,255],\"layer\":[0.0,0.0,0.0]}";
	if (!expect_ok(garden_baker_cubemap_sun_bake_v1(cube_req, &out), &out, "\"rgba\":", "cubemap_layer 1x1")) {
		return false;
	}
	const char *sun_req =
			"{\"op\":\"sun_cookie\",\"to_light\":[0,1,0],\"top\":2.0,\"step_rad\":0.01,\"reach\":0.1,"
			"\"patches\":[{\"alpha\":0.5,\"vertices\":[0,0,0,1,0,0,0,0,1],\"indices\":[0,1,2]}]}";
	return expect_ok(garden_baker_cubemap_sun_bake_v1(sun_req, &out), &out, "\"size\":", "sun_cookie tri");
}

bool test_scenery_and_impostor_proxy() {
	const char *dec_req =
			"{\"op\":\"decimate\",\"surfaces\":[{\"positions\":[0,0,0,1,0,0,0,1,0,1,1,0],"
			"\"indices\":[0,1,2,1,3,2]}],\"targets\":[1],"
			"\"settings\":{\"weld_fraction\":0.00001,\"weld_metres\":0.00001}}";
	char *out = nullptr;
	if (!expect_ok(garden_baker_scenery_geometry_v1(dec_req, &out), &out, "\"levels\":", "scenery decimate")) {
		return false;
	}
	const char *err_req =
			"{\"op\":\"surface_error\",\"triangles_a\":[0,0,0,1,0,0,0,1,0],"
			"\"triangles_b\":[0,0,0,1,0,0,0,1,0],\"samples\":16,\"percentile\":0.9,\"seed\":1}";
	if (!expect_near_field(garden_baker_scenery_geometry_v1(err_req, &out), &out, "\"error_value\":", "scenery surface_error")) {
		return false;
	}
	const char *mask_req =
			"{\"op\":\"raster_mask\",\"triangles\":[0,0,0,2,0,0,0,2,0],"
			"\"first_x\":0,\"first_y\":1,\"columns\":2,\"rows\":2,\"step\":1.0,\"epsilon\":0.0}";
	if (!expect_ok(garden_baker_scenery_geometry_v1(mask_req, &out), &out, "\"mask\":", "scenery raster_mask")) {
		return false;
	}
	std::string srgb = "[";
	for (int i = 0; i < 256; i++) {
		if (i > 0) {
			srgb.push_back(',');
		}
		srgb.push_back('0');
	}
	srgb.push_back(']');
	const std::string src =
			"{\"triangles\":[],\"uvs\":[],\"normals\":[],\"tangents\":[],\"colours\":[],"
			"\"materials\":[],\"material_table\":[],\"srgb_to_linear\":" +
			srgb + ",\"surface\":{\"nodes\":[],\"triangles\":[],\"ids\":[]}}";
	const std::string imp_req =
			"{\"source\":" + src +
			",\"views\":[{\"x\":0,\"y\":0,\"width\":1,\"height\":1,\"basis\":[0,0,0,1,0,0,0,1,0,0,0,1],"
			"\"jitter\":[0,0],\"half_u\":1,\"half_v\":1,\"radius\":1,\"reach\":1,\"owner\":-1}],"
			"\"settings\":{\"size\":1,\"rays_per_axis\":1,\"framed\":false}}";
	if (!expect_ok(garden_baker_impostor_bake_v1(imp_req.c_str(), &out), &out, "\"rays\":1", "impostor empty source")) {
		return false;
	}
	const std::string prx_req =
			"{\"source\":" + src +
			",\"mesh\":{\"positions\":[],\"normals\":[],\"tangents\":[],\"uvs\":[],\"indices\":[]},"
			"\"settings\":{\"size\":1,\"samples_per_axis\":1,\"ao_rays\":0,\"flags\":0,\"reach\":1,\"span\":0}}";
	return expect_ok(garden_baker_proxy_bake_v1(prx_req.c_str(), &out), &out, "\"texels\":", "proxy empty mesh");
}

bool test_batch_and_tscn_emitters() {
	const std::filesystem::path dir = std::filesystem::temp_directory_path() / "garden_baker_world_gaps_smoke";
	std::error_code ec;
	std::filesystem::remove_all(dir, ec);
	const std::string dir_str = dir.generic_string();
	const std::string batch_req =
			"{\"out_dir\":\"" + dir_str + "\",\"overwrite\":false,\"threads\":2,"
			"\"cells\":[{\"stem\":\"cell_a\",\"root_name\":\"CellA\",\"root_type\":\"Node3D\"}]}";
	char *out = nullptr;
	if (!expect_ok(garden_baker_worldspace_batch_v1(batch_req.c_str(), &out), &out, "\"compiled\":1", "batch write")) {
		return false;
	}
	if (!expect_ok(garden_baker_worldspace_batch_v1(batch_req.c_str(), &out), &out, "\"skipped\":1", "batch skip")) {
		return false;
	}
	std::filesystem::remove_all(dir, ec);
	const char *nav_req =
			"{\"root_name\":\"NavRoot\",\"cover_root_name\":\"Covers\",\"version_meta\":\"v\","
			"\"plugins_meta\":\"p\",\"navmesh_meta\":\"nm\",\"door_meta\":\"d\",\"link_target_meta\":\"lt\","
			"\"cover_meta\":\"cm\",\"version\":1,\"layers_all\":3,\"layers_both\":1,\"flag_preferred\":1,"
			"\"flag_water\":2,\"cost_standard\":1.0,\"cost_preferred\":0.5,\"cost_water\":2.0,"
			"\"max_climb\":0.5,\"max_drop\":1.5,\"origin_x\":0,\"origin_y\":0,\"scale\":1.0,"
			"\"large_forbidden_class\":4,\"meshes\":[{\"form_key\":\"000001:FO4\",\"node_key\":\"n1\","
			"\"vertices\":[0,0,0,1,0,0,0,0,1],\"triangles\":[0,1,2],"
			"\"link_tris\":[0,0],\"link_coords\":[0,0,0,1,0,0,0,0,1,1,0,1],"
			"\"link_targets\":[\"t1\",\"t2\"],\"link_target_tris\":[0,1],\"link_target_edges\":[0,1],"
			"\"cover_tris\":[0,0],\"cover_coords\":[0,0,0,1,0,0,0,0,1,1,0,1],\"cover_meta\":[\"c1\",\"c2\"]}]}";
	if (!expect_ok(garden_baker_navmesh_tscn_v1(nav_req, &out), &out, "Link2", "navmesh unique link names")) {
		return false;
	}
	if (!expect_ok(garden_baker_navmesh_tscn_v1(nav_req, &out), &out, "Cover2", "navmesh unique cover names")) {
		return false;
	}
	const char *stat_req =
			"{\"meshes_dir\":\"res://baked\",\"refs\":["
			"{\"record_type\":\"PlacedObject\",\"has_base\":true,\"signature\":\"STAT\","
			"\"model_path\":\"Architecture/Wall.nif\",\"editor_id\":\"WallRef\",\"position\":[10,20,30],"
			"\"rotation\":[0,0,0],\"scale\":1.0,\"form_key\":\"000002:FO4\"},"
			"{\"record_type\":\"PlacedObject\",\"has_base\":true,\"signature\":\"STAT\","
			"\"model_path\":\"Effects/Smoke.nif\",\"initially_disabled\":false}]}";
	return expect_ok(garden_baker_exterior_static_tscn_v1(stat_req, &out), &out, "\"placed_count\":1", "static tscn");
}

} // namespace

int main() {
	if (!test_validation()) {
		return 1;
	}
	if (!test_far_shadow_and_ao()) {
		return 2;
	}
	if (!test_fft_and_media()) {
		return 3;
	}
	if (!test_scenery_and_impostor_proxy()) {
		return 4;
	}
	if (!test_batch_and_tscn_emitters()) {
		return 5;
	}
	std::printf("garden_baker_smoke_world_gaps: OK\n");
	return 0;
}
