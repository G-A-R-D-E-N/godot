/**************************************************************************/
/*  smoke_openpbr_bc5.cpp                                                 */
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
#include "garden_baker_meshes_api.h"

#include <zstd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;

constexpr char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int failures = 0;

bool check(bool p_ok, const std::string &p_what) {
	if (!p_ok) {
		std::fprintf(stderr, "FAIL: %s\n", p_what.c_str());
		failures++;
	}
	return p_ok;
}

std::string b64_encode(const Bytes &p_data) {
	std::string out;
	out.reserve(((p_data.size() + 2) / 3) * 4);
	for (size_t i = 0; i < p_data.size(); i += 3) {
		const uint32_t a = p_data[i];
		const uint32_t b = (i + 1 < p_data.size()) ? p_data[i + 1] : 0;
		const uint32_t c = (i + 2 < p_data.size()) ? p_data[i + 2] : 0;
		const uint32_t t = (a << 16) | (b << 8) | c;
		out.push_back(ALPHABET[(t >> 18) & 0x3F]);
		out.push_back(ALPHABET[(t >> 12) & 0x3F]);
		out.push_back((i + 1 < p_data.size()) ? ALPHABET[(t >> 6) & 0x3F] : '=');
		out.push_back((i + 2 < p_data.size()) ? ALPHABET[t & 0x3F] : '=');
	}
	return out;
}

Bytes b64_decode(const std::string &p_in) {
	int lut[256];
	std::fill(lut, lut + 256, -1);
	for (int i = 0; i < 64; i++) {
		lut[static_cast<uint8_t>(ALPHABET[i])] = i;
	}
	Bytes out;
	uint32_t acc = 0;
	int bits = 0;
	for (const char ch : p_in) {
		const int v = lut[static_cast<uint8_t>(ch)];
		if (v < 0) {
			continue;
		}
		acc = (acc << 6) | static_cast<uint32_t>(v);
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFFu));
		}
	}
	return out;
}

void put_u32(Bytes &r_data, size_t p_off, uint32_t p_v) {
	for (int i = 0; i < 4; i++) {
		r_data[p_off + i] = static_cast<uint8_t>((p_v >> (i * 8)) & 0xFFu);
	}
}

uint32_t get_u32(const Bytes &p_data, size_t p_off) {
	uint32_t v = 0;
	for (int i = 0; i < 4; i++) {
		v |= static_cast<uint32_t>(p_data[p_off + i]) << (i * 8);
	}
	return v;
}

int mip_count_for(int p_w, int p_h) {
	int count = 1;
	while (p_w > 1 || p_h > 1) {
		p_w = std::max(1, p_w >> 1);
		p_h = std::max(1, p_h >> 1);
		count++;
	}
	return count;
}

size_t level_bytes(int p_w, int p_h, int p_level) {
	const int w = std::max(1, p_w >> p_level);
	const int h = std::max(1, p_h >> p_level);
	return static_cast<size_t>((w + 3) / 4) * static_cast<size_t>((h + 3) / 4) * 16u;
}

uint32_t next_random(uint32_t &r_state) {
	r_state ^= r_state << 13;
	r_state ^= r_state >> 17;
	r_state ^= r_state << 5;
	return r_state;
}

void fill_bc4_block(uint8_t *p_dst, int p_mode, bool p_smooth, int p_base, uint32_t &r_state) {
	int lo = p_smooth ? p_base : static_cast<int>(next_random(r_state) % 255u);
	int hi = p_smooth ? p_base + 12 : lo + 1 + static_cast<int>(next_random(r_state) % static_cast<uint32_t>(255 - lo));
	if (p_mode == 2) {
		hi = lo;
	}
	p_dst[0] = static_cast<uint8_t>(p_mode == 0 ? hi : lo);
	p_dst[1] = static_cast<uint8_t>(p_mode == 0 ? lo : hi);
	for (int i = 2; i < 8; i++) {
		p_dst[i] = static_cast<uint8_t>(next_random(r_state) & 0xFFu);
	}
}

Bytes make_chain(int p_w, int p_h, uint32_t p_seed, bool p_smooth) {
	Bytes chain;
	uint32_t state = p_seed;
	size_t block = 0;
	for (int level = 0; level < mip_count_for(p_w, p_h); level++) {
		const size_t bytes = level_bytes(p_w, p_h, level);
		const size_t start = chain.size();
		chain.resize(start + bytes);
		for (size_t off = 0; off < bytes; off += 16, block++) {
			const int ramp = static_cast<int>((block / 4) % 400);
			const int base = 20 + (ramp < 200 ? ramp : 400 - ramp);
			fill_bc4_block(&chain[start + off], static_cast<int>(block % 3), p_smooth, base, state);
			fill_bc4_block(&chain[start + off + 8], static_cast<int>((block / 3) % 3), p_smooth, 235 - base, state);
		}
	}
	return chain;
}

Bytes make_uniform_chain(int p_w, int p_h, uint8_t p_red, uint8_t p_green) {
	Bytes chain;
	for (int level = 0; level < mip_count_for(p_w, p_h); level++) {
		for (size_t off = 0; off < level_bytes(p_w, p_h, level); off += 16) {
			const uint8_t block[16] = { p_red, p_red, 0, 0, 0, 0, 0, 0, p_green, p_green, 0, 0, 0, 0, 0, 0 };
			chain.insert(chain.end(), block, block + 16);
		}
	}
	return chain;
}

enum class Fourcc {
	ATI2,
	BC5U,
	BC5S,
	DX10,
};

Bytes make_dds(int p_w, int p_h, int p_mips, Fourcc p_fourcc, const uint8_t *p_data, size_t p_len) {
	const size_t header = p_fourcc == Fourcc::DX10 ? 148 : 128;
	Bytes out(header, 0);
	std::memcpy(out.data(), "DDS ", 4);
	put_u32(out, 4, 124);
	put_u32(out, 8, 0x21007u);
	put_u32(out, 12, static_cast<uint32_t>(p_h));
	put_u32(out, 16, static_cast<uint32_t>(p_w));
	put_u32(out, 28, static_cast<uint32_t>(p_mips));
	put_u32(out, 76, 32);
	put_u32(out, 80, 0x4u);
	const char *tag = p_fourcc == Fourcc::ATI2 ? "ATI2" : (p_fourcc == Fourcc::BC5U ? "BC5U" : (p_fourcc == Fourcc::BC5S ? "BC5S" : "DX10"));
	std::memcpy(out.data() + 84, tag, 4);
	if (p_fourcc == Fourcc::DX10) {
		put_u32(out, 128, 83);
		put_u32(out, 132, 3);
		put_u32(out, 140, 1);
	}
	out.insert(out.end(), p_data, p_data + p_len);
	return out;
}

std::string make_spec(const Bytes &p_dds, const std::string &p_extra) {
	return "{\"dds_bytes_base64\":\"" + b64_encode(p_dds) +
			"\",\"smooth_spec_rel_path\":\"textures/smoke/bc5_s.dds\",\"streaming_min\":3,\"streaming_max\":9" + p_extra + "}";
}

struct Baked {
	std::string meta;
	std::vector<Bytes> stex;
	double ms = 0.0;
};

Baked bake(const std::string &p_specs) {
	const std::string request = "{\"mode\":\"slots\",\"specs\":[" + p_specs + "]}";
	char *out = nullptr;
	const auto start = std::chrono::steady_clock::now();
	const int32_t rc = garden_baker_openpbr_pack_v1(request.c_str(), &out);
	const auto stop = std::chrono::steady_clock::now();
	Baked baked;
	baked.ms = std::chrono::duration<double, std::milli>(stop - start).count();
	baked.meta = out != nullptr ? out : "";
	garden_baker_free_string(out);
	const std::string key = "\"rough_stex_bytes_base64\":\"";
	size_t at = baked.meta.find(key);
	while (at != std::string::npos) {
		const size_t from = at + key.size();
		const size_t to = baked.meta.find('"', from);
		if (to == std::string::npos) {
			break;
		}
		baked.stex.push_back(b64_decode(baked.meta.substr(from, to - from)));
		baked.meta.erase(from, to - from);
		at = baked.meta.find(key, from);
	}
	check(rc == 0 && baked.meta.find("\"ok\":false") == std::string::npos && !baked.stex.empty(), "bake failed: " + baked.meta);
	return baked;
}

bool unpack_stex(const Bytes &p_stex, std::vector<Bytes> &r_mips) {
	if (p_stex.size() < 44 || std::memcmp(p_stex.data(), "GSTF", 4) != 0) {
		return false;
	}
	const int count = static_cast<int>(get_u32(p_stex, 24)) + 1;
	const size_t table_end = 28 + static_cast<size_t>(count) * 8;
	const size_t payload = table_end + 16;
	if (count > 17 || p_stex.size() < payload) {
		return false;
	}
	const int width = static_cast<int>(get_u32(p_stex, 8));
	const int height = static_cast<int>(get_u32(p_stex, 12));
	r_mips.clear();
	for (int i = 0; i < count; i++) {
		const size_t off = payload + get_u32(p_stex, 28 + i * 8);
		const uint32_t field = get_u32(p_stex, 28 + i * 8 + 4);
		const size_t stored = field & 0x7FFFFFFFu;
		if (off + stored > p_stex.size()) {
			return false;
		}
		Bytes mip(level_bytes(width, height, i));
		if ((field & 0x80000000u) != 0) {
			if (ZSTD_decompress(mip.data(), mip.size(), p_stex.data() + off, stored) != mip.size()) {
				return false;
			}
		} else if (stored == mip.size()) {
			std::memcpy(mip.data(), p_stex.data() + off, stored);
		} else {
			return false;
		}
		r_mips.push_back(mip);
	}
	return true;
}

void decode_bc4(const uint8_t *p_block, uint8_t r_out[16]) {
	const int e0 = p_block[0];
	const int e1 = p_block[1];
	int palette[8] = { e0, e1, 0, 0, 0, 0, 0, 255 };
	if (e0 > e1) {
		for (int i = 1; i <= 6; i++) {
			palette[i + 1] = ((7 - i) * e0 + i * e1 + 3) / 7;
		}
	} else {
		for (int i = 1; i <= 4; i++) {
			palette[i + 1] = ((5 - i) * e0 + i * e1 + 2) / 5;
		}
	}
	uint64_t bits = 0;
	for (int i = 0; i < 6; i++) {
		bits |= static_cast<uint64_t>(p_block[2 + i]) << (i * 8);
	}
	for (int i = 0; i < 16; i++) {
		r_out[i] = static_cast<uint8_t>(palette[(bits >> (i * 3)) & 7u]);
	}
}

void check_texels(const std::string &p_name, const Bytes &p_stex, const uint8_t *p_chain, int p_w, int p_h) {
	std::vector<Bytes> mips;
	if (!check(unpack_stex(p_stex, mips), p_name + ": unreadable GSTF")) {
		return;
	}
	if (!check(static_cast<int>(mips.size()) == mip_count_for(p_w, p_h), p_name + ": wrong mip count")) {
		return;
	}
	size_t source = 0;
	size_t bad = 0;
	size_t texels = 0;
	for (int level = 0; level < static_cast<int>(mips.size()); level++) {
		const int w = std::max(1, p_w >> level);
		const int h = std::max(1, p_h >> level);
		const int blocks_x = (w + 3) / 4;
		for (int by = 0; by < (h + 3) / 4; by++) {
			for (int bx = 0; bx < blocks_x; bx++) {
				const size_t block = static_cast<size_t>(by * blocks_x + bx) * 16;
				uint8_t src_red[16], src_green[16], out_red[16], out_green[16];
				decode_bc4(p_chain + source + block, src_red);
				decode_bc4(p_chain + source + block + 8, src_green);
				decode_bc4(&mips[level][block], out_red);
				decode_bc4(&mips[level][block + 8], out_green);
				for (int y = 0; y < 4 && by * 4 + y < h; y++) {
					for (int x = 0; x < 4 && bx * 4 + x < w; x++) {
						const int i = y * 4 + x;
						texels++;
						bad += (out_red[i] != 255 - src_green[i] || out_green[i] != src_red[i]) ? 1 : 0;
					}
				}
			}
		}
		source += level_bytes(p_w, p_h, level);
	}
	check(bad == 0, p_name + ": " + std::to_string(bad) + " of " + std::to_string(texels) + " texels are not (255 - green, red)");
}

void check_same_container(const std::string &p_name, const Baked &p_new, const Baked &p_current) {
	check(p_new.meta == p_current.meta, p_name + ": result fields differ\n  new     " + p_new.meta + "\n  current " + p_current.meta);
	if (p_new.stex.empty() || p_current.stex.empty()) {
		return;
	}
	const Bytes &a = p_new.stex[0];
	const Bytes &b = p_current.stex[0];
	if (!check(a.size() >= 44 && b.size() >= 44, p_name + ": GSTF too short")) {
		return;
	}
	check(std::memcmp(a.data(), b.data(), 28) == 0, p_name + ": GSTF header differs");
	const size_t table_end = 28 + (static_cast<size_t>(get_u32(a, 24)) + 1) * 8;
	check(a.size() >= table_end + 16 && b.size() >= table_end + 16 && std::memcmp(&a[table_end], &b[table_end], 16) == 0,
			p_name + ": GSTF flags or streaming fields differ");
}

struct RewriteCase {
	const char *name;
	int width;
	int height;
	int skip;
	Fourcc fourcc;
	std::string extra;
};

void run_rewrite_case(const RewriteCase &p_case, const Bytes &p_chain) {
	const int top_w = std::max(1, p_case.width >> p_case.skip);
	const int top_h = std::max(1, p_case.height >> p_case.skip);
	size_t top_off = 0;
	for (int level = 0; level < p_case.skip; level++) {
		top_off += level_bytes(p_case.width, p_case.height, level);
	}
	const std::string cap = p_case.skip > 0 ? ",\"max_dim\":" + std::to_string(std::max(top_w, top_h)) : "";
	const Bytes full = make_dds(p_case.width, p_case.height, mip_count_for(p_case.width, p_case.height), p_case.fourcc, p_chain.data(), p_chain.size());
	const Bytes top = make_dds(top_w, top_h, 1, p_case.fourcc, p_chain.data() + top_off, level_bytes(top_w, top_h, 0));
	const Baked fresh = bake(make_spec(full, p_case.extra + cap));
	const Baked current = bake(make_spec(top, p_case.extra));
	check_same_container(p_case.name, fresh, current);
	if (!fresh.stex.empty()) {
		check_texels(p_case.name, fresh.stex[0], p_chain.data() + top_off, top_w, top_h);
	}
}

void run_fallback_case(const std::string &p_name, const Bytes &p_full, const Bytes &p_top, const std::string &p_extra) {
	const Baked full = bake(make_spec(p_full, p_extra));
	const Baked top = bake(make_spec(p_top, p_extra));
	check(full.meta == top.meta && full.stex == top.stex, p_name + ": did not fall back to the current path");
}

void test_rewrite_cases() {
	const std::string mismatched_tint = ",\"spec_tint_rgb8_base64\":\"" + b64_encode(Bytes(12, 90)) + "\",\"spec_tint_width\":2,\"spec_tint_height\":2";
	const RewriteCase cases[] = {
		{ "square ATI2", 64, 64, 0, Fourcc::ATI2, "" },
		{ "wide BC5U", 256, 32, 0, Fourcc::BC5U, ",\"smoothness\":1.0" },
		{ "DX10 header", 16, 16, 0, Fourcc::DX10, "" },
		{ "non power of two", 12, 20, 0, Fourcc::ATI2, "" },
		{ "max_dim skips mips", 64, 64, 2, Fourcc::ATI2, "" },
		{ "mismatched tint is ignored", 32, 32, 0, Fourcc::ATI2, mismatched_tint },
	};
	uint32_t seed = 1234567u;
	for (const RewriteCase &c : cases) {
		run_rewrite_case(c, make_chain(c.width, c.height, seed++, false));
	}
	const RewriteCase uniform = { "uniform channels", 8, 8, 0, Fourcc::ATI2, "" };
	run_rewrite_case(uniform, make_uniform_chain(8, 8, 128, 192));
	const Bytes chain = make_uniform_chain(8, 8, 128, 192);
	const Baked flat = bake(make_spec(make_dds(8, 8, 4, Fourcc::ATI2, chain.data(), chain.size()), ""));
	check(flat.meta.find("\"is_uniform_roughness\":true") != std::string::npos && flat.meta.find("\"is_uniform_weight\":true") != std::string::npos,
			"uniform channels: flags not set: " + flat.meta);
}

void test_fallback_cases() {
	const Bytes chain = make_chain(64, 64, 99u, false);
	const Bytes full = make_dds(64, 64, 7, Fourcc::ATI2, chain.data(), chain.size());
	const Bytes top = make_dds(64, 64, 1, Fourcc::ATI2, chain.data(), level_bytes(64, 64, 0));
	const std::string grey_tint = ",\"spec_tint_rgb8_base64\":\"" + b64_encode(Bytes(64 * 64 * 3, 90)) + "\",\"spec_tint_width\":64,\"spec_tint_height\":64";
	run_fallback_case("smoothness below one", full, top, ",\"smoothness\":0.5");
	run_fallback_case("tinted", full, top, grey_tint);
	run_fallback_case("rdo requested", full, top, ",\"rdo_lambda\":0.35");
	run_fallback_case("partial mip chain", make_dds(64, 64, 3, Fourcc::ATI2, chain.data(), chain.size()), top, "");
	run_fallback_case("truncated mip chain", make_dds(64, 64, 7, Fourcc::ATI2, chain.data(), chain.size() - 16), top, "");
	run_fallback_case("signed BC5", make_dds(64, 64, 7, Fourcc::BC5S, chain.data(), chain.size()),
			make_dds(64, 64, 1, Fourcc::BC5S, chain.data(), level_bytes(64, 64, 0)), "");
	const Bytes odd = make_chain(10, 8, 7u, false);
	run_fallback_case("dimensions not multiple of four", make_dds(10, 8, 4, Fourcc::ATI2, odd.data(), odd.size()),
			make_dds(10, 8, 1, Fourcc::ATI2, odd.data(), level_bytes(10, 8, 0)), "");
}

void test_dedup() {
	const Bytes chain = make_chain(32, 32, 5u, false);
	const Bytes full = make_dds(32, 32, 6, Fourcc::ATI2, chain.data(), chain.size());
	const Bytes top = make_dds(32, 32, 1, Fourcc::ATI2, chain.data(), level_bytes(32, 32, 0));
	const Baked fresh_first = bake(make_spec(full, "") + "," + make_spec(top, ""));
	const Baked current_first = bake(make_spec(top, "") + "," + make_spec(full, ""));
	if (!check(fresh_first.stex.size() == 2 && current_first.stex.size() == 2, "dedup: expected two results per batch")) {
		return;
	}
	check(fresh_first.stex[0] == fresh_first.stex[1], "dedup: duplicate did not take the rewritten owner bytes");
	check(current_first.stex[0] == current_first.stex[1], "dedup: duplicate did not take the encoded owner bytes");
	check(fresh_first.meta.find("\"textures_written\":0") != std::string::npos && current_first.meta.find("\"textures_written\":0") != std::string::npos,
			"dedup: duplicate was written twice");
	check_texels("dedup owner", fresh_first.stex[0], chain.data(), 32, 32);
}

void time_large_texture() {
	const Bytes chain = make_chain(2048, 2048, 4242u, true);
	const Bytes full = make_dds(2048, 2048, 12, Fourcc::ATI2, chain.data(), chain.size());
	const Bytes top = make_dds(2048, 2048, 1, Fourcc::ATI2, chain.data(), level_bytes(2048, 2048, 0));
	const Baked fresh = bake(make_spec(full, ""));
	const Baked current = bake(make_spec(top, ""));
	check_same_container("2048", fresh, current);
	if (fresh.stex.empty() || current.stex.empty()) {
		return;
	}
	check_texels("2048", fresh.stex[0], chain.data(), 2048, 2048);
	std::printf("2048x2048 BC5 slot bake through the C API: rewrite %.1f ms (%zu bytes), current path %.1f ms (%zu bytes)\n",
			fresh.ms, fresh.stex[0].size(), current.ms, current.stex[0].size());
}

} // namespace

int main() {
	test_rewrite_cases();
	test_fallback_cases();
	test_dedup();
	time_large_texture();
	if (failures != 0) {
		std::fprintf(stderr, "smoke_openpbr_bc5: %d failure(s)\n", failures);
		return 1;
	}
	std::printf("smoke_openpbr_bc5: all checks passed\n");
	return 0;
}
