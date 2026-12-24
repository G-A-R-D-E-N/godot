/**************************************************************************/
/*  smoke_meshes.cpp                                                      */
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

#include "garden_baker_meshes_api.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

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

bool decode_b64_key(const char *p_json, const char *p_key_prefix, std::vector<uint8_t> &r_out) {
	r_out.clear();
	if (p_json == nullptr) {
		return false;
	}
	const char *pos = std::strstr(p_json, p_key_prefix);
	if (pos == nullptr) {
		return false;
	}
	pos += std::strlen(p_key_prefix);
	const char *end = std::strchr(pos, '"');
	if (end == nullptr) {
		return false;
	}
	int q[4] = {};
	int qlen = 0;
	int pad = 0;
	for (const char *p = pos; p < end; p++) {
		if (*p == '=') {
			q[qlen++] = 0;
			pad++;
		} else {
			const int v = b64_val(*p);
			if (v < 0) {
				return false;
			}
			q[qlen++] = v;
		}
		if (qlen == 4) {
			const uint32_t t = (static_cast<uint32_t>(q[0]) << 18) | (static_cast<uint32_t>(q[1]) << 12) |
					(static_cast<uint32_t>(q[2]) << 6) | static_cast<uint32_t>(q[3]);
			r_out.push_back(static_cast<uint8_t>((t >> 16) & 0xFFu));
			if (pad < 2) {
				r_out.push_back(static_cast<uint8_t>((t >> 8) & 0xFFu));
			}
			if (pad < 1) {
				r_out.push_back(static_cast<uint8_t>(t & 0xFFu));
			}
			qlen = 0;
			pad = 0;
		}
	}
	return qlen == 0;
}

void put_u32_le(std::vector<uint8_t> &r_buf, size_t p_off, uint32_t p_v) {
	r_buf[p_off + 0] = static_cast<uint8_t>(p_v & 0xFFu);
	r_buf[p_off + 1] = static_cast<uint8_t>((p_v >> 8) & 0xFFu);
	r_buf[p_off + 2] = static_cast<uint8_t>((p_v >> 16) & 0xFFu);
	r_buf[p_off + 3] = static_cast<uint8_t>((p_v >> 24) & 0xFFu);
}

uint32_t read_u32_le(const std::vector<uint8_t> &p_buf, size_t p_off) {
	return static_cast<uint32_t>(p_buf[p_off + 0]) |
			(static_cast<uint32_t>(p_buf[p_off + 1]) << 8) |
			(static_cast<uint32_t>(p_buf[p_off + 2]) << 16) |
			(static_cast<uint32_t>(p_buf[p_off + 3]) << 24);
}

std::vector<uint8_t> make_dxt1_4x4_full_dds() {
	// 128-byte header + 3 DXT1 mips (4x4, 2x2, 1x1 -> 8 bytes each).
	std::vector<uint8_t> dds(128 + 24, 0);
	std::memcpy(dds.data(), "DDS ", 4);
	put_u32_le(dds, 4, 124);
	put_u32_le(dds, 8, 0x1u | 0x2u | 0x4u | 0x1000u | 0x20000u | 0x80000u);
	put_u32_le(dds, 12, 4);
	put_u32_le(dds, 16, 4);
	put_u32_le(dds, 20, 8);
	put_u32_le(dds, 28, 3);
	put_u32_le(dds, 76, 32);
	put_u32_le(dds, 80, 0x4u);
	std::memcpy(dds.data() + 84, "DXT1", 4);
	put_u32_le(dds, 108, 0x8u | 0x1000u | 0x400000u);
	for (int m = 0; m < 3; m++) {
		const size_t off = 128u + static_cast<size_t>(m) * 8u;
		dds[off + 0] = 0x00;
		dds[off + 1] = 0xF8; // c0 = RGB565 red (c0 > c1 -> opaque 4-color mode)
		dds[off + 2] = 0xE0;
		dds[off + 3] = 0x07; // c1 = RGB565 green
	}
	return dds;
}

std::vector<uint8_t> make_normal_16x16_rgba(bool p_flat) {
	constexpr int N = 16;
	constexpr double kTwoPi = 6.28318530717958647692;
	std::vector<uint8_t> rgba(static_cast<size_t>(N * N * 4), 255);
	for (int y = 0; y < N; y++) {
		for (int x = 0; x < N; x++) {
			double nx = 0.0;
			double ny = 0.0;
			double nz = 1.0;
			if (!p_flat) {
				const double ax = kTwoPi * static_cast<double>(x) / static_cast<double>(N);
				const double ay = kTwoPi * static_cast<double>(y) / static_cast<double>(N);
				const double dhdx = (kTwoPi / static_cast<double>(N)) * 2.0 * std::cos(ax) * std::cos(ay);
				const double dhdy = -(kTwoPi / static_cast<double>(N)) * 2.0 * std::sin(ax) * std::sin(ay);
				// dx=true (green_down): r_p = -nx/nz, r_q = -ny/nz -> nx=-dhdx, ny=-dhdy.
				const double len = std::sqrt(dhdx * dhdx + dhdy * dhdy + 1.0);
				nx = -dhdx / len;
				ny = -dhdy / len;
				nz = 1.0 / len;
			}
			const size_t o = static_cast<size_t>(y * N + x) * 4u;
			rgba[o + 0] = static_cast<uint8_t>(std::lround((nx * 0.5 + 0.5) * 255.0));
			rgba[o + 1] = static_cast<uint8_t>(std::lround((ny * 0.5 + 0.5) * 255.0));
			rgba[o + 2] = static_cast<uint8_t>(std::lround((nz * 0.5 + 0.5) * 255.0));
			rgba[o + 3] = 255;
		}
	}
	return rgba;
}

bool is_gstf_v2(const std::vector<uint8_t> &p_buf) {
	return p_buf.size() >= 28u && std::memcmp(p_buf.data(), "GSTF", 4) == 0 && read_u32_le(p_buf, 4) >= 2u;
}

bool expect_contains(const char *p_label, const char *p_json, const char *p_needle) {
	if (p_json == nullptr || std::strstr(p_json, p_needle) == nullptr) {
		std::fprintf(stderr, "FAIL [%s]: expected '%s' in '%s'\n", p_label, p_needle, p_json ? p_json : "(null)");
		return false;
	}
	return true;
}

int test_dds_bake(const std::string &p_dds_b64) {
	char *out = nullptr;
	if (garden_baker_dds_bake_batch_v1(nullptr, &out) == 0 || !expect_contains("dds_null", out, "\"ok\":false")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const std::string req = "{\"specs\":[{\"dds_bytes_base64\":\"" + p_dds_b64 + "\",\"virtual_path\":\"textures/test.stex\"}]}";
	const int32_t rc = garden_baker_dds_bake_batch_v1(req.c_str(), &out);
	std::vector<uint8_t> stex;
	const bool ok = rc == 0 &&
			expect_contains("dds_ok", out, "\"ok\":true") &&
			expect_contains("dds_w", out, "\"width\":4") &&
			decode_b64_key(out, "\"stex_bytes_base64\":\"", stex) &&
			is_gstf_v2(stex);
	if (!ok) {
		std::fprintf(stderr, "FAIL [dds_bake]: rc=%d stex_sz=%zu json=%s\n", rc, stex.size(), out ? out : "(null)");
	}
	garden_baker_free_string(out);
	return ok ? 0 : 1;
}

int test_openpbr_pack(const std::string &p_dds_b64) {
	char *out = nullptr;
	if (garden_baker_openpbr_pack_v1("{\"mode\":\"bogus\",\"specs\":[]}", &out) == 0 || !expect_contains("pbr_bad_mode", out, "\"ok\":false")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const std::string slots_req = "{\"mode\":\"slots\",\"specs\":[{\"dds_bytes_base64\":\"" + p_dds_b64 +
			"\",\"smooth_spec_rel_path\":\"textures/test/brick_s.dds\"}]}";
	int32_t rc = garden_baker_openpbr_pack_v1(slots_req.c_str(), &out);
	std::vector<uint8_t> rough_stex;
	bool ok = rc == 0 && expect_contains("pbr_slots", out, "\"ok\":true") &&
			decode_b64_key(out, "\"rough_stex_bytes_base64\":\"", rough_stex) && is_gstf_v2(rough_stex);
	if (!ok) {
		std::fprintf(stderr, "FAIL [openpbr_slots]: rc=%d json=%s\n", rc, out ? out : "(null)");
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const std::vector<uint8_t> nrm = make_normal_16x16_rgba(false);
	const std::string h_req = "{\"mode\":\"heights\",\"specs\":[{\"normal_rgba8_base64\":\"" + b64_encode(nrm.data(), nrm.size()) +
			"\",\"normal_width\":16,\"normal_height\":16,\"min_dim\":16,\"max_dim\":16,\"dx\":true,\"min_relief_texels\":0.01}]}";
	rc = garden_baker_openpbr_pack_v1(h_req.c_str(), &out);
	std::vector<uint8_t> h_stex;
	ok = rc == 0 && expect_contains("pbr_h_ok", out, "\"status\":\"baked\"") &&
			expect_contains("pbr_h_sidecar", out, "Fo4OpenPbrHeights") &&
			decode_b64_key(out, "\"stex_bytes_base64\":\"", h_stex) && is_gstf_v2(h_stex);
	if (!ok) {
		std::fprintf(stderr, "FAIL [openpbr_heights]: rc=%d json=%s\n", rc, out ? out : "(null)");
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const std::vector<uint8_t> flat = make_normal_16x16_rgba(true);
	const std::string f_req = "{\"mode\":\"heights\",\"specs\":[{\"normal_rgba8_base64\":\"" + b64_encode(flat.data(), flat.size()) +
			"\",\"normal_width\":16,\"normal_height\":16,\"min_dim\":16,\"max_dim\":16}]}";
	rc = garden_baker_openpbr_pack_v1(f_req.c_str(), &out);
	ok = rc != 0 && expect_contains("pbr_h_flat", out, "\"status\":\"flat\"");
	garden_baker_free_string(out);
	return ok ? 0 : 1;
}

int test_nif_convert() {
	char *out = nullptr;
	if (garden_baker_nif_convert_batch_v1("{\"specs\":[]}", &out) == 0 || !expect_contains("nif_no_radicle", out, "\"ok\":false")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const char *lod_req = "{\"radicle_lib_path\":\"nonexistent.so\",\"specs\":[{\"mesh_lods\":true}]}";
	if (garden_baker_nif_convert_batch_v1(lod_req, &out) == 0 || !expect_contains("nif_lod_needs_bytes", out, "nif_bytes_base64")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const char *uv_req = "{\"radicle_lib_path\":\"nonexistent.so\",\"specs\":[{\"unwrap_texel_size\":0.5}]}";
	if (garden_baker_nif_convert_batch_v1(uv_req, &out) == 0 || !expect_contains("nif_uv_needs_bytes", out, "nif_bytes_base64")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const char *no_bytes_req = "{\"radicle_lib_path\":\"/nonexistent/libradicle.so\",\"specs\":[{\"virtual_path\":\"meshes/test.scn\"}]}";
	if (garden_baker_nif_convert_batch_v1(no_bytes_req, &out) == 0 || !expect_contains("nif_no_bytes", out, "nif_bytes_base64")) {
		garden_baker_free_string(out);
		return 1;
	}
	garden_baker_free_string(out);

	const char *miss_req = "{\"radicle_lib_path\":\"/nonexistent/libradicle.so\",\"specs\":[{\"virtual_path\":\"meshes/test.scn\",\"nif_bytes_base64\":\"TklG\"}]}";
	const int32_t rc = garden_baker_nif_convert_batch_v1(miss_req, &out);
	const bool ok = rc != 0 && expect_contains("nif_fallback", out, "\"fallback\":true");
	garden_baker_free_string(out);
	return ok ? 0 : 1;
}

} // namespace

int main() {
	const std::vector<uint8_t> dds = make_dxt1_4x4_full_dds();
	const std::string dds_b64 = b64_encode(dds.data(), dds.size());
	if (test_dds_bake(dds_b64) != 0) {
		return 1;
	}
	if (test_openpbr_pack(dds_b64) != 0) {
		return 1;
	}
	if (test_nif_convert() != 0) {
		return 1;
	}
	std::printf("garden_baker_smoke_meshes: ALL PASSED\n");
	return 0;
}
