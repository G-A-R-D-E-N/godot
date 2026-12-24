/**************************************************************************/
/*  smoke_rigs_hair_gaps.cpp                                              */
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

#include "garden_baker_rigs_hair_gaps.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

namespace {

std::string call_api(int32_t (*p_fn)(const char *, char **), const char *p_req, int32_t &r_rc) {
	char *res = nullptr;
	r_rc = p_fn(p_req, &res);
	std::string out = res ? res : "";
	garden_baker_free_string(res);
	return out;
}

bool expect_ok(int32_t p_rc, const std::string &p_out, const char *p_needle, const char *p_label) {
	if (p_rc == 0 && p_out.find(p_needle) != std::string::npos) {
		return true;
	}
	std::fprintf(stderr, "FAIL [%s]: rc=%d expected='%s' out=%s\n", p_label, p_rc, p_needle, p_out.c_str());
	return false;
}

bool expect_err(int32_t p_rc, const std::string &p_out, const char *p_needle, const char *p_label) {
	if (p_rc != 0 && p_out.find("\"ok\":false") != std::string::npos && p_out.find(p_needle) != std::string::npos) {
		return true;
	}
	std::fprintf(stderr, "FAIL [%s]: rc=%d expected_err='%s' out=%s\n", p_label, p_rc, p_needle, p_out.c_str());
	return false;
}

bool test_invalid_inputs() {
	int32_t rc = 0;
	const std::string s0 = call_api(garden_baker_hair_scalp_cap_v1, nullptr, rc);
	if (!expect_err(rc, s0, "\"error_message\":", "inv_scalp_cap")) {
		return false;
	}
	const std::string s1 = call_api(garden_baker_hair_skin_project_v1, "{}", rc);
	if (!expect_err(rc, s1, "\"error_message\":", "inv_hair_skin_has_error")) {
		return false;
	}
	const std::string s2 = call_api(garden_baker_skin_scatter_v1, "{}", rc);
	if (!expect_err(rc, s2, "\"error\":", "inv_skin_scatter")) {
		return false;
	}
	const std::string s3 = call_api(garden_baker_skin_weld_v1, "{}", rc);
	if (!expect_err(rc, s3, "\"error_message\":", "inv_skin_weld")) {
		return false;
	}
	const std::string s4 = call_api(garden_baker_cloth_bake_v1, "{}", rc);
	if (!expect_err(rc, s4, "\"error_message\":", "inv_cloth_empty")) {
		return false;
	}
	const std::string s5 = call_api(garden_baker_cloth_bake_v1, "{\"chains\":[{}]}", rc);
	if (!expect_err(rc, s5, "skipped", "inv_cloth_skipped_chain")) {
		return false;
	}
	const char *bad_weld =
			"{\"width\":2,\"height\":2,\"uvs\":[0,0, 1,0, 0,1],\"positions\":[0,0,0, 1,0,0, 0,1,0],\"tris\":[0,1,2],"
			"\"linear_rgb\":[0,0,0,0,0,0,0,0,0,0,0,0],\"weight\":[0,0,0,0],\"sigma\":[1,1,1,1,1,1,1,1,1,1,1,1],"
			"\"weld_settings\":{\"spacing\":0}}";
	const std::string s6 = call_api(garden_baker_skin_weld_v1, bad_weld, rc);
	return expect_err(rc, s6, "weld_settings", "inv_weld_spacing_zero");
}

bool test_scalp_and_skin() {
	int32_t rc = 0;
	const char *cap_req =
			"{\"skin_positions\":[0,0,0, 0.1,0,0, 0,0,0.1],"
			"\"skin_indices\":[0,1,2],"
			"\"strand_roots\":[0.02,0.001,0.02, 0.03,0.001,0.02],"
			"\"max_threads\":1,\"reach\":0.05,\"root_reach\":0.05}";
	const std::string cout = call_api(garden_baker_hair_scalp_cap_v1, cap_req, rc);
	if (!expect_ok(rc, cout, "\"ok\":true", "scalp_cap")) {
		return false;
	}
	const char *proj_req =
			"{\"positions\":[0,0,0, 1,0,0, 0,0,1],"
			"\"indices\":[0,1,2],"
			"\"queries\":[0.2,0.01,0.2],"
			"\"reach\":0.1,\"max_threads\":1}";
	const std::string pout = call_api(garden_baker_hair_skin_project_v1, proj_req, rc);
	return expect_ok(rc, pout, "\"hit_count\":1", "hair_skin_project");
}

bool test_skin_scatter_and_weld() {
	int32_t rc = 0;
	const char *scatter_req =
			"{\"width\":4,\"height\":4,\"factor\":1,\"max_threads\":1,\"seam_weld\":false,"
			"\"srgb_rgba\":[0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,"
			"0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,"
			"0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,"
			"0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1]}";
	const std::string sout = call_api(garden_baker_skin_scatter_v1, scatter_req, rc);
	if (!expect_ok(rc, sout, "\"ok\":true", "skin_scatter")) {
		return false;
	}
	const char *weld_req =
			"{\"width\":2,\"height\":2,\"factor\":1,\"max_threads\":1,"
			"\"uvs\":[0,0, 0.5,0, 0,0.5, 1,1, 0.5,1, 1,0.5],"
			"\"positions\":[0,0,0, 1,0,0, 0,1,0, 0,0,0, 1,0,0, 0,1,0],"
			"\"tris\":[0,1,2, 3,4,5],"
			"\"linear_rgb\":[0.5,0.3,0.2, 0.5,0.3,0.2, 0.4,0.2,0.1, 0.4,0.2,0.1],"
			"\"weight\":[0.5,0.5,0.5,0.5],"
			"\"sigma\":[1,0.5,0.2, 1,0.5,0.2, 0.8,0.4,0.15, 0.8,0.4,0.15]}";
	const std::string wout = call_api(garden_baker_skin_weld_v1, weld_req, rc);
	return expect_ok(rc, wout, "\"weld_applied\":true", "skin_weld");
}

bool test_cloth_and_pack() {
	int32_t rc = 0;
	const char *cloth_req =
			"{\"max_threads\":1,\"chains\":[{\"positions\":[0,1,0, 0,0.8,0],"
			"\"velocities\":[0,0,0, 0,0,0],\"animated_positions\":[0,1,0, 0,0.8,0],"
			"\"rest_lengths\":[0.2],\"max_swings\":[1.0],\"blend_weights\":[1.0],"
			"\"dt\":0.016,\"steps\":1}]}";
	const std::string cout = call_api(garden_baker_cloth_bake_v1, cloth_req, rc);
	if (!expect_ok(rc, cout, "\"vertex_count\":2", "cloth_bake")) {
		return false;
	}
	const char *tint_req =
			"{\"tscn_text\":\"[gd_scene format=3]\\n\\n[node name=\\\"Npc\\\" type=\\\"Node3D\\\"]\\nmetadata/female = false\\n\\n[node name=\\\"Skel\\\" type=\\\"Skeleton3D\\\" parent=\\\".\\\"]\\n\","
			"\"skin_tint\":[0.8,0.6,0.5,1.0],\"hair_tint\":[0.2,0.1,0.05,1.0]}";
	const std::string tout = call_api(garden_baker_inject_rig_tints_tscn_v1, tint_req, rc);
	if (!expect_ok(rc, tout, "metadata/skin_tint = Color(", "tint_skin") ||
			!expect_ok(rc, tout, "metadata/hair_tint = Color(", "tint_hair")) {
		return false;
	}
	namespace fs = std::filesystem;
	const fs::path gpak_path = fs::temp_directory_path() / "garden_baker_smoke_rig.gpak";
	const fs::path stamp_path = fs::temp_directory_path() / "garden_baker_smoke_rig.stamp";
	fs::remove(gpak_path);
	fs::remove(stamp_path);
	const std::string bad_pack = std::string("{\"output_gpak_path\":\"") + gpak_path.generic_string() +
			"\",\"rig_stamp\":\"bad\",\"sidecar_stamp_path\":\"" + stamp_path.generic_string() +
			"\",\"entries\":[{\"virtual_path\":\"rigs/missing.tscn\",\"source_path\":\"/no/such/file.tscn\"}]}";
	const std::string bpo = call_api(garden_baker_pack_rig_gpak_v1, bad_pack.c_str(), rc);
	if (!expect_err(rc, bpo, "\"error_message\":", "bad_pack_fails") || fs::exists(stamp_path)) {
		std::fprintf(stderr, "FAIL [sidecar_not_written_on_fail]: exists=%d\n", int(fs::exists(stamp_path)));
		fs::remove(stamp_path);
		return false;
	}
	const std::string pack_req = std::string("{\"output_gpak_path\":\"") + gpak_path.generic_string() +
			"\",\"rig_stamp\":\"stamp-v1\",\"sidecar_stamp_path\":\"" + stamp_path.generic_string() +
			"\",\"entries\":[{\"virtual_path\":\"rigs/smoke.tscn\","
			"\"tscn_text\":\"[gd_scene format=3]\\n\\n[node name=\\\"Npc\\\" type=\\\"Node3D\\\"]\\n\","
			"\"skin_tint\":[0.7,0.5,0.4,1.0]}]}";
	const std::string pout = call_api(garden_baker_pack_rig_gpak_v1, pack_req.c_str(), rc);
	const bool gpak_ok = fs::exists(gpak_path);
	const bool stamp_ok = fs::exists(stamp_path);
	fs::remove(gpak_path);
	fs::remove(stamp_path);
	if (!gpak_ok || !stamp_ok) {
		std::fprintf(stderr, "FAIL [gpak_files]: rc=%d gpak=%d stamp=%d out=%s\n", rc, int(gpak_ok), int(stamp_ok), pout.c_str());
		return false;
	}
	return expect_ok(rc, pout, "\"has_rig_stamp\":true", "gpak_stamp");
}

} // namespace

int main() {
	if (!test_invalid_inputs() || !test_scalp_and_skin() || !test_skin_scatter_and_weld() || !test_cloth_and_pack()) {
		return 1;
	}
	std::printf("PASS: garden_baker_smoke_rigs_hair_gaps\n");
	return 0;
}
