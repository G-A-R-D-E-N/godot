/**************************************************************************/
/*  smoke_rigs_hair.cpp                                                   */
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

#include "garden_baker_rigs_hair_api.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

std::string b64_encode(const uint8_t *p_data, size_t p_len) {
	static constexpr char k_tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string out;
	out.reserve(((p_len + 2) / 3) * 4);
	for (size_t i = 0; i < p_len; i += 3) {
		const uint32_t a = p_data[i];
		const uint32_t b = (i + 1 < p_len) ? p_data[i + 1] : 0u;
		const uint32_t c = (i + 2 < p_len) ? p_data[i + 2] : 0u;
		const uint32_t t = (a << 16) | (b << 8) | c;
		out.push_back(k_tbl[(t >> 18) & 63u]);
		out.push_back(k_tbl[(t >> 12) & 63u]);
		out.push_back((i + 1 < p_len) ? k_tbl[(t >> 6) & 63u] : '=');
		out.push_back((i + 2 < p_len) ? k_tbl[t & 63u] : '=');
	}
	return out;
}

int b64_val(char p_c) {
	if (p_c >= 'A' && p_c <= 'Z') {
		return p_c - 'A';
	}
	if (p_c >= 'a' && p_c <= 'z') {
		return 26 + (p_c - 'a');
	}
	if (p_c >= '0' && p_c <= '9') {
		return 52 + (p_c - '0');
	}
	if (p_c == '+') {
		return 62;
	}
	if (p_c == '/') {
		return 63;
	}
	return -1;
}

bool decode_json_b64_field(const std::string &p_json, const char *p_key, std::vector<uint8_t> &r_out) {
	const std::string needle = std::string("\"") + p_key + "\":\"";
	const size_t pos = p_json.find(needle);
	if (pos == std::string::npos) {
		return false;
	}
	const size_t start = pos + needle.size();
	const size_t end = p_json.find('"', start);
	if (end == std::string::npos) {
		return false;
	}
	r_out.clear();
	int quad[4] = {};
	int qlen = 0;
	int pad = 0;
	for (size_t i = start; i < end; i++) {
		const char c = p_json[i];
		if (c == '=') {
			quad[qlen++] = 0;
			pad++;
		} else {
			const int v = b64_val(c);
			if (v < 0) {
				return false;
			}
			quad[qlen++] = v;
		}
		if (qlen == 4) {
			const uint32_t t = (uint32_t(quad[0]) << 18) | (uint32_t(quad[1]) << 12) | (uint32_t(quad[2]) << 6) | uint32_t(quad[3]);
			r_out.push_back(uint8_t((t >> 16) & 0xFFu));
			if (pad < 2) {
				r_out.push_back(uint8_t((t >> 8) & 0xFFu));
			}
			if (pad < 1) {
				r_out.push_back(uint8_t(t & 0xFFu));
			}
			qlen = 0;
			pad = 0;
		}
	}
	return qlen == 0;
}

bool expect_contains(const std::string &p_hay, const char *p_needle, const char *p_label) {
	if (p_hay.find(p_needle) != std::string::npos) {
		return true;
	}
	std::fprintf(stderr, "FAIL [%s]: expected '%s' in: %s\n", p_label, p_needle, p_hay.c_str());
	return false;
}

bool test_invalid_inputs() {
	char *res = nullptr;
	int32_t rc = garden_baker_hair_bake_v1(nullptr, &res);
	std::string s = res ? res : "";
	garden_baker_free_string(res);
	if (rc == 0 || !expect_contains(s, "\"ok\":false", "hair_null")) {
		return false;
	}

	res = nullptr;
	rc = garden_baker_skin_tint_batch_v1("{}", &res);
	s = res ? res : "";
	garden_baker_free_string(res);
	if (rc == 0 || !expect_contains(s, "\"ok\":false", "skin_missing_items")) {
		return false;
	}

	res = nullptr;
	rc = garden_baker_npc_rig_batch_v1("not json", &res);
	s = res ? res : "";
	garden_baker_free_string(res);
	if (rc == 0 || !expect_contains(s, "\"ok\":false", "npc_bad_json")) {
		return false;
	}
	return true;
}

bool test_hair_bake(const std::string &p_texel_span) {
	std::vector<uint8_t> rgba(4 * 4 * 4, 255);
	for (size_t i = 0; i < 16; i++) {
		rgba[i * 4 + 0] = 200;
		rgba[i * 4 + 1] = 120;
		rgba[i * 4 + 2] = 80;
		rgba[i * 4 + 3] = 255;
	}
	const std::string req = std::string("{") +
			"\"width\":4,\"height\":4,\"rgba_base64\":\"" + b64_encode(rgba.data(), rgba.size()) + "\"," +
			"\"positions\":[0.0,0.0,0.0, 0.05,0.0,0.0, 0.05,0.15,0.0, 0.0,0.15,0.0]," +
			"\"normals\":[0.0,0.0,1.0, 0.0,0.0,1.0, 0.0,0.0,1.0, 0.0,0.0,1.0]," +
			"\"texels\":[0.0,0.0, " + p_texel_span + ",0.0, " + p_texel_span + "," + p_texel_span + ", 0.0," + p_texel_span + "]," +
			"\"uvs\":[0.0,0.0, 1.0,0.0, 1.0,1.0, 0.0,1.0]," +
			"\"indices\":[0,1,2, 0,2,3]," +
			"\"guide_points\":4,\"strand_points\":4,\"budget\":32}";
	char *res = nullptr;
	const int32_t rc = garden_baker_hair_bake_v1(req.c_str(), &res);
	const std::string out = res ? res : "";
	garden_baker_free_string(res);
	if (rc != 0) {
		std::fprintf(stderr, "FAIL [hair_bake]: rc=%d out=%s\n", rc, out.c_str());
		return false;
	}
	std::vector<uint8_t> strand_rest;
	if (!expect_contains(out, "\"ok\":true", "hair_bake_ok") ||
			!expect_contains(out, "\"outcome\":\"built\"", "hair_bake_outcome") ||
			!decode_json_b64_field(out, "strand_rest_base64", strand_rest) ||
			strand_rest.empty()) {
		std::fprintf(stderr, "FAIL [hair_bake]: missing strand_rest bytes\n");
		return false;
	}
	return true;
}

bool test_skin_tint_batch() {
	std::vector<uint8_t> src(4 * 4 * 4, 255);
	for (size_t i = 0; i < 16; i++) {
		src[i * 4 + 0] = 200;
		src[i * 4 + 1] = 200;
		src[i * 4 + 2] = 200;
		src[i * 4 + 3] = 255;
	}
	const std::string b64 = b64_encode(src.data(), src.size());
	const std::string req = std::string("{\"items\":[") +
			"{\"mode\":\"skin\",\"source_rgba8_base64\":\"" + b64 + "\",\"source_width\":4,\"source_height\":4,\"tint\":[0.5,1.0,0.5,1.0],\"multiply\":true,\"return_rgba8\":true}," +
			"{\"mode\":\"skin\",\"source_rgba8_base64\":\"" + b64 + "\",\"source_width\":4,\"source_height\":4,\"return_rgba8\":false,\"format\":0}" +
			"]}";
	char *res = nullptr;
	const int32_t rc = garden_baker_skin_tint_batch_v1(req.c_str(), &res);
	const std::string out = res ? res : "";
	garden_baker_free_string(res);
	if (rc != 0) {
		std::fprintf(stderr, "FAIL [skin_tint]: rc=%d out=%s\n", rc, out.c_str());
		return false;
	}
	std::vector<uint8_t> rgba_out;
	std::vector<uint8_t> stex_out;
	if (!expect_contains(out, "\"ok\":true", "skin_tint_ok") ||
			!decode_json_b64_field(out, "rgba8_base64", rgba_out) ||
			rgba_out.size() != src.size() ||
			rgba_out[0] >= 150 ||
			!decode_json_b64_field(out, "stex_base64", stex_out) ||
			stex_out.size() < 4 ||
			std::memcmp(stex_out.data(), "GSTF", 4) != 0) {
		std::fprintf(stderr, "FAIL [skin_tint]: unexpected output %s\n", out.c_str());
		return false;
	}
	return true;
}

bool test_npc_rig_batch() {
	namespace fs = std::filesystem;
	const fs::path tmp_path = fs::temp_directory_path() / "garden_baker_smoke_rig.tscn";
	fs::remove(tmp_path);
	const std::string req = std::string("{\"max_threads\":1,\"specs\":[{") +
			"\"npc_key\":\"smoke_npc\"," +
			"\"output_path\":\"" + tmp_path.generic_string() + "\"," +
			"\"race\":\"HumanRace\",\"female\":false,\"scale\":1.0,\"overwrite\":true," +
			"\"skeleton_bones\":[{\"name\":\"Root\",\"parent\":-1,\"rest_pos\":[0,0,0]},{\"name\":\"Mirrored\",\"parent\":0,\"rest_scale\":[-1,1,1]},{\"name\":\"Sheared\",\"parent\":0,\"rest_rot\":[0,0,0.38268343,0.92387953],\"rest_scale\":[2,1,1]}]," +
			"\"parts\":[{\"name\":\"Body\",\"positions\":[0,0,0, 1,0,0, 0,1,0],\"indices\":[0,1,2]," +
			"\"normals\":[0,0,1, 0,0,1, 0,0,1],\"uvs\":[0,0, 1,0, 0,1]," +
			"\"bone_indices\":[0,0,0,0, 0,0,0,0, 0,0,0,0]," +
			"\"bone_weights\":[1,0,0,0, 1,0,0,0, 1,0,0,0]," +
			"\"skin_bone_names\":[\"Root\"]," +
			"\"skin_inverse_binds\":[[1,0,0, 0,1,0, 0,0,1, 0,0,0]]}]}]}";
	char *res = nullptr;
	const int32_t rc = garden_baker_npc_rig_batch_v1(req.c_str(), &res);
	const std::string out = res ? res : "";
	garden_baker_free_string(res);
	if (rc != 0) {
		fs::remove(tmp_path);
		std::fprintf(stderr, "FAIL [npc_rig]: rc=%d out=%s\n", rc, out.c_str());
		return false;
	}
	std::ifstream ifs(tmp_path, std::ios::binary);
	std::ostringstream oss;
	oss << ifs.rdbuf();
	const std::string tscn = oss.str();
	fs::remove(tmp_path);
	return expect_contains(out, "\"baked\":1", "npc_rig_baked") &&
			expect_contains(tscn, "[gd_scene format=3]", "npc_rig_header") &&
			expect_contains(tscn, "ArrayMesh", "npc_rig_mesh") &&
			expect_contains(tscn, "Skeleton3D", "npc_rig_skel") &&
			expect_contains(tscn, "bones/1/scale = Vector3(-1.0, -1.0, -1.0)", "npc_rig_mirror_scale") &&
			expect_contains(tscn, "bones/1/rotation = Quaternion(1.0, 0.0, 0.0, 0.0)", "npc_rig_mirror_rot") &&
			expect_contains(tscn, "bones/2/rotation = Quaternion(0.0, 0.0, 0.229753, 0.973249)", "npc_rig_shear_rot");
}

} // namespace

int main() {
	if (!test_invalid_inputs() || !test_hair_bake("4.0") || !test_hair_bake("3000.0") || !test_skin_tint_batch() || !test_npc_rig_batch()) {
		return 1;
	}
	std::printf("PASS: garden_baker_smoke_rigs_hair\n");
	return 0;
}
