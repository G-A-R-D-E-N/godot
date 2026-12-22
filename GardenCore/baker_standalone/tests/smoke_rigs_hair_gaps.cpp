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
#include <fstream>
#include <string>
#include <vector>

namespace {

bool check_contains(const std::string &p_hay, const char *p_needle, const char *p_label) {
	if (p_hay.find(p_needle) != std::string::npos) {
		return true;
	}
	std::fprintf(stderr, "FAIL [%s]: missing '%s' in %s\n", p_label, p_needle, p_hay.c_str());
	return false;
}

std::string call_api(int32_t (*p_fn)(const char *, char **), const char *p_req, int32_t &r_rc) {
	char *res = nullptr;
	r_rc = p_fn(p_req, &res);
	std::string out = res ? res : "";
	garden_baker_free_string(res);
	return out;
}

bool test_invalid_inputs() {
	int32_t rc = 0;
	if (call_api(garden_baker_hair_scalp_cap_v1, nullptr, rc).find("\"ok\":false") == std::string::npos || rc == 0) {
		return false;
	}
	if (call_api(garden_baker_hair_skin_project_v1, "{}", rc).find("\"ok\":false") == std::string::npos || rc == 0) {
		return false;
	}
	if (call_api(garden_baker_skin_scatter_v1, "{}", rc).find("\"ok\":false") == std::string::npos || rc == 0) {
		return false;
	}
	if (call_api(garden_baker_skin_weld_v1, "{}", rc).find("\"ok\":false") == std::string::npos || rc == 0) {
		return false;
	}
	if (call_api(garden_baker_cloth_bake_v1, "{}", rc).find("\"ok\":false") == std::string::npos || rc == 0) {
		return false;
	}
	return true;
}

bool test_scalp_cap() {
	const char *req =
			"{\"skin_positions\":[0,0,0, 0.1,0,0, 0,0,0.1],"
			"\"skin_indices\":[0,1,2],"
			"\"strand_roots\":[0.02,0.001,0.02, 0.03,0.001,0.02],"
			"\"max_threads\":1,\"reach\":0.05,\"root_reach\":0.05}";
	int32_t rc = 0;
	const std::string out = call_api(garden_baker_hair_scalp_cap_v1, req, rc);
	return rc == 0 && check_contains(out, "\"ok\":true", "scalp_cap");
}

bool test_hair_skin_project() {
	const char *req =
			"{\"positions\":[0,0,0, 1,0,0, 0,0,1],"
			"\"indices\":[0,1,2],"
			"\"queries\":[0.2,0.01,0.2],"
			"\"reach\":0.1,\"max_threads\":1}";
	int32_t rc = 0;
	const std::string out = call_api(garden_baker_hair_skin_project_v1, req, rc);
	return rc == 0 && check_contains(out, "\"ok\":true", "hair_skin_ok") &&
			check_contains(out, "\"hit_count\":1", "hair_skin_hit");
}

bool test_skin_scatter_and_weld() {
	const char *scatter_req =
			"{\"width\":4,\"height\":4,\"factor\":1,\"max_threads\":1,\"seam_weld\":false,"
			"\"srgb_rgba\":[0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,"
			"0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,"
			"0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,"
			"0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1,0.8,0.5,0.4,1]}";
	int32_t rc = 0;
	const std::string sout = call_api(garden_baker_skin_scatter_v1, scatter_req, rc);
	if (rc != 0 || !check_contains(sout, "\"ok\":true", "skin_scatter")) {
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
	return rc == 0 && check_contains(wout, "\"ok\":true", "skin_weld") &&
			check_contains(wout, "\"weld_applied\":true", "skin_weld_applied");
}

bool test_cloth_and_pack() {
	const char *cloth_req =
			"{\"max_threads\":1,\"chains\":[{\"positions\":[0,1,0, 0,0.8,0],"
			"\"velocities\":[0,0,0, 0,0,0],\"animated_positions\":[0,1,0, 0,0.8,0],"
			"\"rest_lengths\":[0.2],\"max_swings\":[1.0],\"blend_weights\":[1.0],"
			"\"dt\":0.016,\"steps\":1}]}";
	int32_t rc = 0;
	const std::string cout = call_api(garden_baker_cloth_bake_v1, cloth_req, rc);
	if (rc != 0 || !check_contains(cout, "\"ok\":true", "cloth_bake")) {
		return false;
	}
	const char *tint_req =
			"{\"tscn_text\":\"[gd_scene format=3]\\n\\n[node name=\\\"Npc\\\" type=\\\"Node3D\\\"]\\nmetadata/female = false\\n\\n[node name=\\\"Skel\\\" type=\\\"Skeleton3D\\\" parent=\\\".\\\"]\\n\","
			"\"skin_tint\":[0.8,0.6,0.5,1.0],\"hair_tint\":[0.2,0.1,0.05,1.0]}";
	const std::string tout = call_api(garden_baker_inject_rig_tints_tscn_v1, tint_req, rc);
	if (rc != 0 || !check_contains(tout, "metadata/skin_tint = Color(", "tint_skin") ||
			!check_contains(tout, "metadata/hair_tint = Color(", "tint_hair")) {
		return false;
	}
	namespace fs = std::filesystem;
	const fs::path gpak_path = fs::temp_directory_path() / "garden_baker_smoke_rig.gpak";
	fs::remove(gpak_path);
	const std::string pack_req = std::string("{\"output_gpak_path\":\"") + gpak_path.generic_string() +
			"\",\"rig_stamp\":\"stamp-v1\",\"entries\":[{\"virtual_path\":\"rigs/smoke.tscn\","
			"\"tscn_text\":\"[gd_scene format=3]\\n\\n[node name=\\\"Npc\\\" type=\\\"Node3D\\\"]\\n\","
			"\"skin_tint\":[0.7,0.5,0.4,1.0]}]}";
	const std::string pout = call_api(garden_baker_pack_rig_gpak_v1, pack_req.c_str(), rc);
	const bool exists = fs::exists(gpak_path);
	fs::remove(gpak_path);
	return rc == 0 && exists && check_contains(pout, "\"has_rig_stamp\":true", "gpak_stamp");
}

} // namespace

int main() {
	if (!test_invalid_inputs() || !test_scalp_cap() || !test_hair_skin_project() ||
			!test_skin_scatter_and_weld() || !test_cloth_and_pack()) {
		return 1;
	}
	std::printf("PASS: garden_baker_smoke_rigs_hair_gaps\n");
	return 0;
}
