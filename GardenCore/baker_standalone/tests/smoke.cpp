/**************************************************************************/
/*  smoke.cpp                                                             */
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

#include "garden_baker_c_api.h"

#include "core/io/image.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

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

bool decode_b64(const std::string &p_in, std::vector<uint8_t> &r_out) {
	r_out.clear();
	int quad[4] = {};
	int qlen = 0;
	int pad = 0;
	for (char c : p_in) {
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
			const uint32_t t = (static_cast<uint32_t>(quad[0]) << 18) | (static_cast<uint32_t>(quad[1]) << 12) |
					(static_cast<uint32_t>(quad[2]) << 6) | static_cast<uint32_t>(quad[3]);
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

bool extract_first_bytes_base64(const char *p_json, std::vector<uint8_t> &r_out) {
	if (p_json == nullptr) {
		return false;
	}
	const char *key = "\"bytes_base64\":\"";
	const char *pos = std::strstr(p_json, key);
	if (pos == nullptr) {
		return false;
	}
	pos += std::strlen(key);
	const char *end = std::strchr(pos, '"');
	if (end == nullptr) {
		return false;
	}
	return decode_b64(std::string(pos, static_cast<size_t>(end - pos)), r_out);
}

struct RsrcReader {
	const uint8_t *data = nullptr;
	size_t size = 0;
	size_t pos = 0;

	bool read_u16(uint16_t &r_v) {
		if (pos + 2 > size) {
			return false;
		}
		r_v = static_cast<uint16_t>(data[pos]) | (static_cast<uint16_t>(data[pos + 1]) << 8);
		pos += 2;
		return true;
	}
	bool read_u32(uint32_t &r_v) {
		if (pos + 4 > size) {
			return false;
		}
		r_v = static_cast<uint32_t>(data[pos]) | (static_cast<uint32_t>(data[pos + 1]) << 8) |
				(static_cast<uint32_t>(data[pos + 2]) << 16) | (static_cast<uint32_t>(data[pos + 3]) << 24);
		pos += 4;
		return true;
	}
	bool read_u64(uint64_t &r_v) {
		if (pos + 8 > size) {
			return false;
		}
		uint64_t v = 0;
		for (int i = 7; i >= 0; i--) {
			v = (v << 8) | static_cast<uint64_t>(data[pos + i]);
		}
		pos += 8;
		r_v = v;
		return true;
	}
	bool read_f32(float &r_v) {
		uint32_t bits = 0;
		if (!read_u32(bits)) {
			return false;
		}
		std::memcpy(&r_v, &bits, 4);
		return true;
	}
	bool read_string(std::string &r_s) {
		uint32_t len = 0;
		if (!read_u32(len) || pos + len > size) {
			return false;
		}
		const size_t text_len = (len > 0 && data[pos + len - 1] == 0) ? (len - 1) : len;
		r_s.assign(reinterpret_cast<const char *>(data + pos), text_len);
		pos += len;
		return true;
	}
	bool skip(size_t p_n) {
		if (pos + p_n > size) {
			return false;
		}
		pos += p_n;
		return true;
	}
};

bool skip_rsrc_variant(RsrcReader &r, uint32_t p_tag, bool p_real64) {
	const size_t real_sz = p_real64 ? 8u : 4u;
	switch (p_tag) {
		case 1: // NIL
			return true;
		case 2: // BOOL
		case 3: // INT
			return r.skip(4);
		case 4: // FLOAT
			return r.skip(real_sz);
		case 5: // STRING
		case 44: { // STRING_NAME
			std::string s;
			return r.read_string(s);
		}
		case 22: { // NODE_PATH
			uint16_t nc = 0, snc = 0;
			if (!r.read_u16(nc) || !r.read_u16(snc)) {
				return false;
			}
			const uint32_t total = static_cast<uint32_t>(nc) + static_cast<uint32_t>(snc & 0x7FFFu);
			for (uint32_t i = 0; i < total; i++) {
				uint32_t ref = 0;
				if (!r.read_u32(ref)) {
					return false;
				}
				if ((ref & 0x80000000u) != 0u) {
					const uint32_t len = ref & 0x7FFFFFFFu;
					if (!r.skip(len)) {
						return false;
					}
				}
			}
			return true;
		}
		case 33: { // PACKED_FLOAT32_ARRAY
			uint32_t len = 0;
			return r.read_u32(len) && r.skip(static_cast<size_t>(len) * 4u);
		}
		case 40: // INT64
		case 41: // DOUBLE
			return r.skip(8);
		case 49: { // PACKED_FLOAT64_ARRAY
			uint32_t len = 0;
			return r.read_u32(len) && r.skip(static_cast<size_t>(len) * 8u);
		}
		default:
			return false;
	}
}

bool verify_root_motion_deltas_packed_f32(const std::vector<uint8_t> &p_rsrc, const float *p_expected, size_t p_count) {
	if (p_rsrc.size() < 4 || std::memcmp(p_rsrc.data(), "RSRC", 4) != 0) {
		return false;
	}
	RsrcReader r{ p_rsrc.data(), p_rsrc.size(), 4 };
	uint32_t big_endian = 0, use_real64 = 0, maj = 0, min = 0, fmt_ver = 0, fmt_flags = 0, st_count = 0, ext_count = 0, int_count = 0;
	uint64_t importmd = 0, uid = 0;
	std::string main_type;
	if (!r.read_u32(big_endian) || !r.read_u32(use_real64) || !r.read_u32(maj) || !r.read_u32(min) || !r.read_u32(fmt_ver) ||
			!r.read_string(main_type) || !r.read_u64(importmd) || !r.read_u32(fmt_flags) || !r.read_u64(uid) || !r.skip(11 * 4)) {
		return false;
	}
	if (fmt_ver != 6u || !r.read_u32(st_count)) {
		return false;
	}
	const bool real64 = (fmt_flags & 4u) != 0u;
	std::vector<std::string> st(st_count);
	for (uint32_t i = 0; i < st_count; i++) {
		if (!r.read_string(st[i])) {
			return false;
		}
	}
	if (!r.read_u32(ext_count)) {
		return false;
	}
	for (uint32_t i = 0; i < ext_count; i++) {
		std::string t, p;
		uint64_t euid = 0;
		if (!r.read_string(t) || !r.read_string(p) || !r.read_u64(euid)) {
			return false;
		}
	}
	if (!r.read_u32(int_count) || int_count == 0) {
		return false;
	}
	std::string ipath;
	uint64_t iofs = 0;
	if (!r.read_string(ipath) || !r.read_u64(iofs) || iofs >= p_rsrc.size()) {
		return false;
	}
	r.pos = static_cast<size_t>(iofs);
	std::string rtype;
	uint32_t prop_count = 0;
	if (!r.read_string(rtype) || !r.read_u32(prop_count)) {
		return false;
	}
	for (uint32_t i = 0; i < prop_count; i++) {
		uint32_t name_idx = 0, tag = 0;
		if (!r.read_u32(name_idx) || name_idx >= st.size() || !r.read_u32(tag)) {
			return false;
		}
		if (st[name_idx] == "metadata/root_motion_deltas") {
			if (tag != 33u) { // RSRC_VARIANT_PACKED_FLOAT32_ARRAY
				std::fprintf(stderr, "metadata/root_motion_deltas tag=%u, expected 33 (PACKED_FLOAT32_ARRAY)\n", tag);
				return false;
			}
			uint32_t len = 0;
			if (!r.read_u32(len) || len != p_count) {
				std::fprintf(stderr, "metadata/root_motion_deltas len=%u, expected %zu\n", len, p_count);
				return false;
			}
			for (size_t k = 0; k < p_count; k++) {
				float fv = 0.0f;
				if (!r.read_f32(fv) || !std::isfinite(fv) || std::fabs(fv - p_expected[k]) > 1e-6f) {
					std::fprintf(stderr, "metadata/root_motion_deltas[%zu]=%f, expected %f\n", k, fv, p_expected[k]);
					return false;
				}
			}
			return true;
		}
		if (!skip_rsrc_variant(r, tag, real64)) {
			std::fprintf(stderr, "Failed to skip RSRC property '%s' (tag=%u)\n", st[name_idx].c_str(), tag);
			return false;
		}
	}
	std::fprintf(stderr, "metadata/root_motion_deltas property not found in RSRC\n");
	return false;
}

} // namespace

int main() {
	if (garden_baker_abi_version() != GARDEN_BAKER_ABI_VERSION) {
		std::fprintf(stderr, "ABI version mismatch\n");
		return 1;
	}

	// 1. Pack two in-memory entries (with dedup) into a GPAK v1 memory buffer.
	const std::string payload = "Hello standalone garden_baker GPAK v1 payload! Repeated text for zstd compression check 1234567890 1234567890.";
	garden_baker_gpak_entry entries[2] = {
		{ "data/a.txt", reinterpret_cast<const uint8_t *>(payload.data()), payload.size(), 1 },
		{ "data/b.txt", reinterpret_cast<const uint8_t *>(payload.data()), payload.size(), 1 },
	};
	garden_baker_gpak_batch_options gpak_opts = {};
	gpak_opts.zstd_level = 3;
	gpak_opts.max_threads = 2;

	uint8_t *archive = nullptr;
	size_t archive_size = 0;
	char *json = nullptr;
	int32_t rc = garden_baker_pack_resources_batch(entries, 2, nullptr, &gpak_opts, &archive, &archive_size, &json);
	std::printf("pack_resources_batch rc=%d size=%zu json=%s\n", rc, archive_size, json ? json : "(null)");
	garden_baker_free_string(json);
	if (rc != 0 || archive == nullptr || archive_size < 128 || std::memcmp(archive, "GPAK", 4) != 0) {
		std::fprintf(stderr, "pack_resources_batch failed or bad GPAK header\n");
		garden_baker_free_bytes(archive);
		return 2;
	}
	garden_baker_free_bytes(archive);

	// 2. Compile a minimal 1-track animation clip to RSRC v6 (with root_motion_deltas).
	const char *anim_json = R"json([
		{
			"path": "anims/idle.anim",
			"clip": {
				"length": 1.0,
				"key_count": 2,
				"loop_mode": 1,
				"track_paths": ["Skeleton3D:Hips"],
				"translations": [0, 0, 0, 0, 1, 0],
				"rotations": [0, 0, 0, 1, 0, 0, 0, 1],
				"scales": [1, 1, 1, 1, 1, 1],
				"meta": {
					"source": "smoke",
					"root_motion_deltas": [0.0, 0.25, -0.5, 1.0]
				}
			}
		}
	])json";
	char *compile_json = nullptr;
	rc = garden_baker_compile_animations_v1(anim_json, 2, 0, &compile_json);
	std::printf("compile_animations_v1 rc=%d json=%s\n", rc, compile_json ? compile_json : "(null)");
	const bool compile_ok = (rc == 0 && compile_json != nullptr && std::strstr(compile_json, "\"ok\":true") != nullptr);
	std::vector<uint8_t> compiled_rsrc;
	const bool b64_ok = compile_ok && extract_first_bytes_base64(compile_json, compiled_rsrc);
	garden_baker_free_string(compile_json);
	if (!compile_ok || !b64_ok) {
		std::fprintf(stderr, "compile_animations_v1 failed or missing bytes_base64\n");
		return 3;
	}
	const float expected_rm[4] = { 0.0f, 0.25f, -0.5f, 1.0f };
	if (!verify_root_motion_deltas_packed_f32(compiled_rsrc, expected_rm, 4)) {
		std::fprintf(stderr, "root_motion_deltas was not emitted as PackedFloat32Array in RSRC v6\n");
		return 5;
	}

	// 3. Pack the same animation clip into a GPAK v1 memory buffer.
	uint8_t *anim_archive = nullptr;
	size_t anim_archive_size = 0;
	char *anim_pack_json = nullptr;
	rc = garden_baker_pack_animations_v1(anim_json, nullptr, &gpak_opts, &anim_archive, &anim_archive_size, &anim_pack_json);
	std::printf("pack_animations_v1 rc=%d size=%zu json=%s\n", rc, anim_archive_size, anim_pack_json ? anim_pack_json : "(null)");
	garden_baker_free_string(anim_pack_json);
	if (rc != 0 || anim_archive == nullptr || anim_archive_size < 128 || std::memcmp(anim_archive, "GPAK", 4) != 0) {
		std::fprintf(stderr, "pack_animations_v1 failed or bad GPAK header\n");
		garden_baker_free_bytes(anim_archive);
		return 4;
	}
	garden_baker_free_bytes(anim_archive);

	// 4. Exercise software Image: create, pixel R/W, convert (supported + unsupported), resize, mipmaps.
	Ref<Image> img = Image::create_empty(4, 4, false, Image::FORMAT_RGBA8);
	if (img.is_null() || img->is_empty() || img->get_width() != 4 || img->get_height() != 4) {
		std::fprintf(stderr, "Image::create_empty(4x4 RGBA8) failed\n");
		return 6;
	}
	img->set_pixel(1, 2, Color(1.0f, 0.5f, 0.25f, 0.75f));
	const Color px = img->get_pixel(1, 2);
	if (!std::isfinite(px.r) || !std::isfinite(px.g) || !std::isfinite(px.b) || !std::isfinite(px.a) ||
			std::fabs(px.r - 1.0f) > 0.01f || std::fabs(px.g - 0.5f) > 0.01f ||
			std::fabs(px.b - 0.25f) > 0.01f || std::fabs(px.a - 0.75f) > 0.01f) {
		std::fprintf(stderr, "Image pixel round-trip mismatch: (%f,%f,%f,%f)\n", px.r, px.g, px.b, px.a);
		return 7;
	}
	img->convert(Image::FORMAT_RGB8);
	if (img->get_format() != Image::FORMAT_RGB8 || img->get_data().size() != 4 * 4 * 3) {
		std::fprintf(stderr, "Image::convert(FORMAT_RGB8) failed\n");
		return 8;
	}
	const Vector<uint8_t> before_unsupported = img->get_data();
	img->convert(Image::FORMAT_RGBAH);
	if (img->get_format() != Image::FORMAT_RGB8 || img->get_data() != before_unsupported) {
		std::fprintf(stderr, "Image::convert(unsupported) mutated image data or format\n");
		return 9;
	}
	img->resize(2, 2, Image::INTERPOLATE_BILINEAR);
	if (img->get_width() != 2 || img->get_height() != 2 || img->get_data().size() != 2 * 2 * 3) {
		std::fprintf(stderr, "Image::resize(2x2) failed\n");
		return 10;
	}
	if (img->generate_mipmaps(false) != OK || !img->has_mipmaps() || img->get_mipmap_offset(1) != 2 * 2 * 3 ||
			img->get_mipmap_offset(-1) != -1 || img->get_mipmap_offset(2) != -1) {
		std::fprintf(stderr, "Image::generate_mipmaps failed\n");
		return 11;
	}
	img->clear_mipmaps();
	if (img->has_mipmaps() || img->get_data().size() != 2 * 2 * 3) {
		std::fprintf(stderr, "Image::clear_mipmaps failed\n");
		return 12;
	}

	// 5. Verify BC5 (ATI2) DDS load + decompress matches engine (blue=0, alpha=255).
	Vector<uint8_t> bc5_dds;
	bc5_dds.resize(128 + 16);
	uint8_t *bp = bc5_dds.ptrw();
	std::memset(bp, 0, 128 + 16);
	std::memcpy(bp + 0, "DDS ", 4);
	bp[4] = 124; // dwSize
	bp[12] = 4; // height
	bp[16] = 4; // width
	bp[28] = 1; // mipMapCount
	bp[80] = 4; // DDPF_FOURCC
	std::memcpy(bp + 84, "ATI2", 4);
	bp[128 + 0] = 255; // red endpoint 0
	bp[128 + 1] = 0; // red endpoint 1
	bp[128 + 8] = 64; // green endpoint 0
	bp[128 + 9] = 0; // green endpoint 1
	Ref<Image> bc5_img;
	bc5_img.instantiate();
	if (bc5_img->load_dds_from_buffer(bc5_dds) != OK || bc5_img->get_format() != Image::FORMAT_RGTC_RG || bc5_img->decompress() != OK) {
		std::fprintf(stderr, "Image BC5 DDS load/decompress failed\n");
		return 13;
	}
	const Vector<uint8_t> bc5_rgba = bc5_img->get_data();
	if (bc5_rgba.size() != 4 * 4 * 4 || bc5_rgba[0] != 255 || bc5_rgba[1] != 64 || bc5_rgba[2] != 0 || bc5_rgba[3] != 255) {
		std::fprintf(stderr, "Image BC5 pixel mismatch: (%u,%u,%u,%u), expected (255,64,0,255)\n",
				bc5_rgba.size() > 0 ? bc5_rgba[0] : 0u,
				bc5_rgba.size() > 1 ? bc5_rgba[1] : 0u,
				bc5_rgba.size() > 2 ? bc5_rgba[2] : 0u,
				bc5_rgba.size() > 3 ? bc5_rgba[3] : 0u);
		return 14;
	}

	std::printf("garden_baker_smoke PASSED\n");
	return 0;
}
