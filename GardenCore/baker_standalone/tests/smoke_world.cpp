/**************************************************************************/
/*  smoke_world.cpp                                                       */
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

#include "garden_baker_world_api.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace {

bool contains(const char *p_haystack, const char *p_needle) {
	return p_haystack != nullptr && p_needle != nullptr && std::strstr(p_haystack, p_needle) != nullptr;
}

bool expect_err(int32_t p_rc, char *p_json, const char *p_label) {
	const bool ok = (p_rc != 0) && contains(p_json, "\"ok\":false");
	if (!ok) {
		std::fprintf(stderr, "FAIL %s: expected error (rc=%d, json=%s)\n", p_label, int(p_rc), p_json ? p_json : "<null>");
	}
	garden_baker_free_string(p_json);
	return ok;
}

bool expect_err_msg(int32_t p_rc, char *p_json, const char *p_needle, const char *p_label) {
	const bool ok = (p_rc != 0) && contains(p_json, "\"ok\":false") && contains(p_json, p_needle);
	if (!ok) {
		std::fprintf(stderr, "FAIL %s: expected '%s' (rc=%d, json=%s)\n", p_label, p_needle, int(p_rc), p_json ? p_json : "<null>");
	}
	garden_baker_free_string(p_json);
	return ok;
}

bool expect_ok(int32_t p_rc, char *p_json, const char *p_needle, const char *p_label) {
	const bool ok = (p_rc == 0) && contains(p_json, "\"ok\":true") && contains(p_json, p_needle);
	if (!ok) {
		std::fprintf(stderr, "FAIL %s: rc=%d missing '%s' in json=%s\n", p_label, int(p_rc), p_needle, p_json ? p_json : "<null>");
	}
	garden_baker_free_string(p_json);
	return ok;
}

bool test_validation_errors() {
	char *out = nullptr;
	int32_t rc = garden_baker_terrain_lod_bake_v1(nullptr, &out);
	if (!expect_err(rc, out, "terrain null")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_terrain_lod_bake_v1("{\"op\":\"bogus\"}", &out);
	if (!expect_err(rc, out, "terrain bogus op")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_cell_compile_batch_v1("{}", &out);
	if (!expect_err(rc, out, "cells missing")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_cell_compile_batch_v1("{\"cells\":[{\"stem\":\"\"}]}", &out);
	if (!expect_err(rc, out, "cell empty stem")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1("{\"op\":\"unknown\"}", &out);
	if (!expect_err(rc, out, "worldspace unknown op")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1("{\"op\":\"unknown\"}", &out);
	if (!expect_err(rc, out, "hlod unknown op")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1("{\"op\":\"select_nodes\"}", &out);
	if (!expect_err(rc, out, "hlod select_nodes invalid")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1("{\"op\":\"layers_batch\",\"specs\":[{}]}", &out);
	if (!expect_err(rc, out, "hlod layers_batch invalid")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1("{\"op\":\"lod_select\"}", &out);
	if (!expect_err(rc, out, "lod_select invalid")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_cell_compile_batch_v1("{\"cells\":[{\"stem\":\"c\",\"nodes\":[{\"name\":\"N\",\"scale\":[1e60,1,1]}]}]}", &out);
	if (!expect_err(rc, out, "cell huge scale")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_cell_compile_batch_v1("{\"cells\":[{\"stem\":\"c\",\"nodes\":[{\"name\":\"N\",\"visibility_range_end\":1e60}]}]}", &out);
	if (!expect_err(rc, out, "cell huge vis range")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1(
			"{\"op\":\"lod_select\",\"roots\":{\"_type\":\"i64\",\"values\":[1e20]},\"levels\":[0],\"xs\":[0],\"ys\":[0],"
			"\"bounds_min\":[0,0,0],\"bounds_max\":[10,10,10],\"children_offsets\":[0,0],"
			"\"children_indices\":[],\"split_ranges\":[100.0],\"camera\":[5,5,5]}",
			&out);
	if (!expect_err(rc, out, "i64 float overflow")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1(
			"{\"op\":\"lod_select\",\"roots\":{\"_type\":\"i32\",\"values\":[0]},\"levels\":[0],\"xs\":[0],\"ys\":[0],"
			"\"bounds_min\":[0,0,0],\"bounds_max\":[10,10,10],\"children_offsets\":[0,0],"
			"\"children_indices\":[],\"split_ranges\":[100.0],\"camera\":[5,5,5]}",
			&out);
	if (!expect_ok(rc, out, "\"node_indices\":[0]", "i32 envelope valid")) {
		return false;
	}
	return true;
}

bool test_typed_validation_errors() {
	char *out = nullptr;
	int32_t rc = garden_baker_worldspace_bake_v1(
			"{\"op\":\"lod_select\",\"roots\":{\"_type\":\"i64\",\"values\":[0]},\"levels\":[0],\"xs\":[0],\"ys\":[0],"
			"\"bounds_min\":[0,0,0],\"bounds_max\":[10,10,10],\"children_offsets\":[0,0],"
			"\"children_indices\":[],\"split_ranges\":[100.0],\"camera\":[5,5,5]}",
			&out);
	if (!expect_err(rc, out, "lod_select mismatched i64 envelope")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1(
			"{\"op\":\"lod_select\",\"roots\":[0],\"min_level\":1e100,\"levels\":[0],\"xs\":[0],\"ys\":[0],"
			"\"bounds_min\":[0,0,0],\"bounds_max\":[10,10,10],\"children_offsets\":[0,0],"
			"\"children_indices\":[],\"split_ranges\":[100.0],\"camera\":[5,5,5]}",
			&out);
	if (!expect_err(rc, out, "lod_select huge min_level")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_cell_compile_batch_v1("{\"cells\":[{\"stem\":\"c\",\"nodes\":[{\"name\":\"N\",\"visibility_range_fade_mode\":1e100}]}]}", &out);
	if (!expect_err(rc, out, "cell huge fade_mode")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_cell_compile_batch_v1("{\"cells\":[{\"stem\":\"c\",\"nodes\":[\"Rock01\"]}]}", &out);
	if (!expect_err(rc, out, "cell non-object node")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_cell_compile_batch_v1("{\"cells\":[{\"stem\":\"c\",\"terrain\":\"bad\"}]}", &out);
	if (!expect_err(rc, out, "cell non-object terrain")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1("{\"op\":\"land_repair\",\"coords\":[0,0],\"heights\":[3e38]}", &out);
	if (!expect_err_msg(rc, out, "magnitude must be at most", "land_repair huge height")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1("{\"op\":\"mega_chunks\",\"surfaces\":[],\"dag\":{\"positions\":[0,0],\"leaf_indices\":[],\"leaves\":[]}}", &out);
	if (!expect_err_msg(rc, out, "divisible by 3", "mega_chunks bad dag")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1("{\"op\":\"land_repair\",\"coords\":[],\"heights\":[],\"max_iterations\":1e100}", &out);
	if (!expect_err(rc, out, "land_repair huge max_iterations")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1("{\"op\":\"ao_self\",\"spec\":{\"positions\":[0,0,0,1,0,0,0,1,0],\"indices\":{\"_type\":\"f32\",\"values\":[0,1,2]}}}", &out);
	if (!expect_err(rc, out, "ao_self mismatched indices envelope")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1("{\"op\":\"ao_self\",\"spec\":{\"positions\":[0,0,0,1,0,0,0,1,0],\"indices\":{}}}", &out);
	if (!expect_err(rc, out, "ao_self object indices")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1(
			"{\"op\":\"lod_select\",\"roots\":[0],\"levels\":[0],\"xs\":[0],\"ys\":[0],"
			"\"bounds_min\":[0,0,0],\"bounds_max\":[10,10,10],\"children_offsets\":[0,0],"
			"\"children_indices\":[],\"split_ranges\":[100.0],\"camera\":{}}",
			&out);
	if (!expect_err(rc, out, "lod_select camera object")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1(
			"{\"op\":\"lod_select\",\"roots\":[0],\"levels\":[-1000000000],\"xs\":[0],\"ys\":[0],"
			"\"bounds_min\":[0,0,0],\"bounds_max\":[10,10,10],\"children_offsets\":[0,0],"
			"\"children_indices\":[],\"split_ranges\":[100.0],\"camera\":[5,5,5]}",
			&out);
	if (!expect_err(rc, out, "lod_select negative level")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1("{\"op\":\"ao_self\",\"spec\":{\"positions\":[0,0,0,1,0,0,0,1,0],\"indices\":3}}", &out);
	if (!expect_err(rc, out, "ao_self scalar indices")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1(
			"{\"op\":\"placement_dedupe\",\"items\":[{\"form_id\":\"bad\",\"matrix\":[1,0,0,0,1,0,0,0,1,0,0,0]}]}",
			&out);
	if (!expect_err(rc, out, "placement_dedupe bad form_id")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1("{\"op\":\"vertex_occlusion\",\"specs\":[{}]}", &out);
	if (!expect_err(rc, out, "vertex_occlusion empty spec")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1("{\"op\":\"vertex_occlusion\",\"specs\":[{\"shapes\":[{}]}]}", &out);
	if (!expect_err(rc, out, "vertex_occlusion empty shape")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1("{\"op\":\"vertex_occlusion\",\"specs\":[]}", &out);
	if (!expect_err(rc, out, "vertex_occlusion empty specs")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1(
			"{\"op\":\"mega_chunks\",\"surfaces\":[],\"dag\":{\"positions\":[0,0,0],\"leaf_indices\":[],\"leaves\":[],\"simplified_groups\":[{\"bad\":1}]}}",
			&out);
	if (!expect_err(rc, out, "mega_chunks simplified_groups bad object")) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1(
			"{\"op\":\"mega_chunks\",\"surfaces\":[],\"dag\":{\"positions\":[0,0,0],\"leaf_indices\":[],\"leaves\":[],\"simplified_groups\":{}}}",
			&out);
	if (!expect_err(rc, out, "mega_chunks simplified_groups dict")) {
		return false;
	}
	return true;
}

bool test_lod_select_and_precision() {
	const char *req =
			"{\"op\":\"lod_select\",\"roots\":[0],\"levels\":[0],\"xs\":[0],\"ys\":[0],"
			"\"bounds_min\":[0,0,0],\"bounds_max\":[10,10,10],\"children_offsets\":[0,0],"
			"\"children_indices\":[],\"split_ranges\":[100.0],\"camera\":[5,5,5]}";
	char *out = nullptr;
	int32_t rc = garden_baker_worldspace_bake_v1(req, &out);
	if (!expect_ok(rc, out, "\"node_indices\":[0]", "worldspace lod_select")) {
		return false;
	}
	const char *repair_req =
			"{\"op\":\"land_repair\",\"coords\":[],\"heights\":[],\"default_height\":123.4567890123}";
	out = nullptr;
	rc = garden_baker_worldspace_bake_v1(repair_req, &out);
	if (!expect_ok(rc, out, "\"converged\":", "worldspace land_repair empty")) {
		return false;
	}
	return true;
}

bool test_terrain_cell_bake() {
	std::string req = "{\"op\":\"terrain_cell\",\"scale\":1.0,\"elevation\":[";
	for (int i = 0; i < 1089; i++) {
		if (i > 0) {
			req.push_back(',');
		}
		req.append(i == 0 ? "1.2345678" : "0");
	}
	req.append("],\"splat_weights\":[[],[],[],[]]}");
	char *out = nullptr;
	const int32_t rc = garden_baker_terrain_lod_bake_v1(req.c_str(), &out);
	return expect_ok(rc, out, "1.2345677", "terrain_cell bake precision");
}

bool test_cell_compile_batch() {
	const char *req =
			"{\"cells\":[{\"stem\":\"cell_0_0\",\"root_name\":\"Cell00\",\"root_type\":\"Node3D\","
			"\"ext_resources\":[{\"type\":\"PackedScene\",\"path\":\"res://prop.tscn\",\"id\":\"1\"}],"
			"\"nodes\":[{\"name\":\"Rock01\",\"type\":\"Node3D\",\"instance_ext_id\":\"1\","
			"\"metadata\":{\"note\":\"hello\"}}]}]}";
	char *out = nullptr;
	const int32_t rc = garden_baker_cell_compile_batch_v1(req, &out);
	return expect_ok(rc, out, "metadata/note = \\\"hello\\\"", "cell_compile_batch tscn quoted meta");
}

bool test_placement_dedupe() {
	const char *req =
			"{\"op\":\"placement_dedupe\",\"items\":["
			"{\"plugin_order\":0,\"form_id\":42,\"matrix\":[1,0,0,0,1,0,0,0,1,10,20,30]},"
			"{\"plugin_order\":1,\"form_id\":42,\"matrix\":[1,0,0,0,1,0,0,0,1,10,20,30]}"
			"]}";
	char *out = nullptr;
	const int32_t rc = garden_baker_worldspace_bake_v1(req, &out);
	return expect_ok(rc, out, "\"kept\":", "worldspace placement_dedupe");
}

bool test_hlod_cpu_layer_bake() {
	// 4x4 RGBA8 solid white block (64 bytes) encoded as base64 (88 chars, no padding).
	std::string b64;
	b64.reserve(88);
	for (int i = 0; i < 84; i++) {
		b64.push_back('/');
	}
	b64.append("/w==");
	const std::string req =
			"{\"op\":\"layers\",\"use_gpu\":false,\"layers\":[{"
			"\"width\":4,\"height\":4,\"format\":0,\"rgba_levels\":[\"" +
			b64 + "\"]}]}";
	char *out = nullptr;
	const int32_t rc = garden_baker_hlod_bake_v1(req.c_str(), &out);
	return expect_ok(rc, out, "\"backend\":\"cpu\"", "hlod layers cpu bc1");
}

bool test_hlod_dag_simplified_groups() {
	std::string leaf_idx;
	for (int i = 0; i < 64; i++) {
		leaf_idx.append(i == 0 ? "0,1,2" : ",0,1,2");
	}
	const std::string req =
			"{\"op\":\"mega_chunks\",\"surfaces\":[],\"dag\":{"
			"\"positions\":[0,0,0,1,0,0,0,1,0],"
			"\"leaf_indices\":[" + leaf_idx + "],"
			"\"group_size\":2,"
			"\"leaves\":["
			"{\"center_x\":0,\"center_y\":0,\"center_z\":0,\"radius\":1.0,\"first_index\":0,\"triangle_count\":32},"
			"{\"center_x\":0,\"center_y\":0,\"center_z\":0,\"radius\":1.0,\"first_index\":96,\"triangle_count\":32}"
			"],"
			"\"simplified_groups\":[[0,1,2]]}}";
	char *out = nullptr;
	const int32_t rc = garden_baker_hlod_bake_v1(req.c_str(), &out);
	return expect_ok(rc, out, "\"node_count\":3", "hlod mega_chunks dag simplified_groups");
}

bool test_hlod_decode_dds_bc7() {
	const char *req =
			"{\"op\":\"decode_dds\",\"dds_bytes\":\""
			"RERTIHwAAAAAAAAABAAAAAQAAAAAAAAAAAAAAAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
			"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAEAAAARFgxMAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
			"AAAAAAAAAAAAAAAAAABjAAAAAwAAAAAAAAABAAAAAAAAACB/AAAAAPz/AwAAAAAAAAA=\"}";
	char *out = nullptr;
	const int32_t rc = garden_baker_hlod_bake_v1(req, &out);
	return expect_ok(rc, out,
			"\"rgba8\":\"/wAA//8AAP//AAD//wAA//8AAP//AAD//wAA//8AAP//AAD//wAA//8AAP//AAD//wAA//8AAP//AAD//wAA/w==\"",
			"hlod decode_dds bc7");
}

bool test_hlod_unwrap() {
	const char *quad =
			"{\"op\":\"unwrap\",\"texel_size\":0.25,"
			"\"positions\":[0,0,0,4,0,0,4,0,4,0,0,4],"
			"\"normals\":[0,2,0,0,2,0,0,2,0,0,2,0],"
			"\"indices\":[0,1,2,0,0,1,0,2,3]}";
	char *out = nullptr;
	int32_t rc = garden_baker_hlod_bake_v1(quad, &out);
	const bool merged = rc == 0 && contains(out, "\"indices\":[0,1,2,0,2,3]") && contains(out, "\"normals\":[0,1,0,0,1,0,0,1,0,0,1,0]") && contains(out, "\"uv2\":[") && contains(out, "\"width\":");
	if (!merged) {
		std::fprintf(stderr, "FAIL hlod unwrap quad layout: %s\n", out ? out : "<null>");
	}
	if (!expect_ok(rc, out, "\"positions\":[0,0,0,4,0,0,4,0,4,0,0,4]", "hlod unwrap quad") || !merged) {
		return false;
	}
	out = nullptr;
	rc = garden_baker_hlod_bake_v1("{\"op\":\"unwrap\",\"texel_size\":0.25,\"positions\":[0,0,0,1,0,0,0,0,1],\"normals\":[0,1,0],\"indices\":[0,1,2]}", &out);
	return expect_err_msg(rc, out, "unwrap requires", "hlod unwrap mismatched normals");
}

} // namespace

int main() {
	if (!test_validation_errors()) {
		return 1;
	}
	if (!test_typed_validation_errors()) {
		return 8;
	}
	if (!test_terrain_cell_bake()) {
		return 2;
	}
	if (!test_cell_compile_batch()) {
		return 3;
	}
	if (!test_placement_dedupe()) {
		return 4;
	}
	if (!test_hlod_cpu_layer_bake()) {
		return 5;
	}
	if (!test_lod_select_and_precision()) {
		return 6;
	}
	if (!test_hlod_dag_simplified_groups()) {
		return 7;
	}
	if (!test_hlod_decode_dds_bc7()) {
		return 9;
	}
	if (!test_hlod_unwrap()) {
		return 10;
	}
	std::printf("garden_baker_smoke_world: OK\n");
	return 0;
}
