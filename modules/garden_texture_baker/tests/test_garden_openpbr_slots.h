/**************************************************************************/
/*  test_garden_openpbr_slots.h                                           */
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

#include "core/io/gpak_archive.h"
#include "core/io/gpak_writer.h"
#include "core/io/image.h"
#include "core/io/marshalls.h"
#include "modules/garden_texture_baker/baker_cpu_backend.h"
#include "modules/garden_texture_baker/baker_cpu_bc.h"
#include "modules/garden_texture_baker/baker_openpbr_slots.h"
#include "tests/test_utils.h"

#include <cmath>
#include <cstring>
#include <vector>

namespace TestGardenOpenPbrSlots {

static PackedByteArray build_bc5_dds_from_rgba8(int p_w, int p_h, const Vector<uint8_t> &p_rgba) {
	Vector<uint8_t> enc;
	GardenBaker::encode_mip_rgba8(p_rgba.ptr(), p_w, p_h, GardenBaker::FORMAT_BC5, 0.0f, enc);
	PackedByteArray out;
	out.resize(128 + enc.size());
	uint8_t *b = out.ptrw();
	std::memset(b, 0, 128);
	std::memcpy(b, "DDS ", 4);
	encode_uint32(124u, b + 4);
	encode_uint32(0x1007u, b + 8);
	encode_uint32(static_cast<uint32_t>(p_h), b + 12);
	encode_uint32(static_cast<uint32_t>(p_w), b + 16);
	encode_uint32(1u, b + 28);
	encode_uint32(32u, b + 76);
	encode_uint32(0x4u, b + 80);
	std::memcpy(b + 84, "ATI2", 4);
	std::memcpy(b + 128, enc.ptr(), static_cast<size_t>(enc.size()));
	return out;
}

static PackedByteArray make_uniform_s_dds(int p_size, uint8_t p_spec_r, uint8_t p_gloss_g) {
	Vector<uint8_t> rgba;
	rgba.resize(p_size * p_size * 4);
	uint8_t *dst = rgba.ptrw();
	for (int i = 0; i < p_size * p_size; i++) {
		dst[i * 4 + 0] = p_spec_r;
		dst[i * 4 + 1] = p_gloss_g;
		dst[i * 4 + 2] = 0;
		dst[i * 4 + 3] = 255;
	}
	return build_bc5_dds_from_rgba8(p_size, p_size, rgba);
}

static PackedByteArray make_split_s_dds(int p_size, uint8_t p_top_r, uint8_t p_bot_r, uint8_t p_top_g, uint8_t p_bot_g) {
	Vector<uint8_t> rgba;
	rgba.resize(p_size * p_size * 4);
	uint8_t *dst = rgba.ptrw();
	for (int y = 0; y < p_size; y++) {
		const bool bot = (y >= p_size / 2);
		for (int x = 0; x < p_size; x++) {
			const int i = (y * p_size + x) * 4;
			dst[i + 0] = bot ? p_bot_r : p_top_r;
			dst[i + 1] = bot ? p_bot_g : p_top_g;
			dst[i + 2] = 0;
			dst[i + 3] = 255;
		}
	}
	return build_bc5_dds_from_rgba8(p_size, p_size, rgba);
}

static PackedByteArray make_rgb8_tint(int p_size, uint8_t p_r, uint8_t p_g, uint8_t p_b) {
	PackedByteArray out;
	out.resize(p_size * p_size * 3);
	uint8_t *dst = out.ptrw();
	for (int i = 0; i < p_size * p_size; i++) {
		dst[i * 3 + 0] = p_r;
		dst[i * 3 + 1] = p_g;
		dst[i * 3 + 2] = p_b;
	}
	return out;
}

static PackedByteArray make_uncompressed_rgba8_dds(int p_size, uint8_t p_spec_r, uint8_t p_gloss_g) {
	PackedByteArray out;
	out.resize(128 + p_size * p_size * 4);
	uint8_t *b = out.ptrw();
	std::memset(b, 0, 128);
	std::memcpy(b, "DDS ", 4);
	encode_uint32(124u, b + 4);
	encode_uint32(0x100Fu, b + 8);
	encode_uint32(static_cast<uint32_t>(p_size), b + 12);
	encode_uint32(static_cast<uint32_t>(p_size), b + 16);
	encode_uint32(static_cast<uint32_t>(p_size * 4), b + 20);
	encode_uint32(1u, b + 28);
	encode_uint32(32u, b + 76);
	encode_uint32(0x41u, b + 80); // DDPF_RGB | DDPF_ALPHAPIXELS
	encode_uint32(32u, b + 88);
	encode_uint32(0x000000FFu, b + 92);
	encode_uint32(0x0000FF00u, b + 96);
	encode_uint32(0x00FF0000u, b + 100);
	encode_uint32(0xFF000000u, b + 104);
	for (int i = 0; i < p_size * p_size; i++) {
		b[128 + i * 4 + 0] = p_spec_r;
		b[128 + i * 4 + 1] = p_gloss_g;
		b[128 + i * 4 + 2] = 0;
		b[128 + i * 4 + 3] = 255;
	}
	return out;
}

static bool is_valid_gstf_v2(const PackedByteArray &p_bytes, int p_w, int p_h, int p_expected_format) {
	if (p_bytes.size() < 44) {
		return false;
	}
	const uint8_t *p = p_bytes.ptr();
	return std::memcmp(p, "GSTF", 4) == 0 &&
			decode_uint32(p + 4) == 2u &&
			static_cast<int>(decode_uint32(p + 8)) == p_w &&
			static_cast<int>(decode_uint32(p + 12)) == p_h &&
			static_cast<int>(decode_uint32(p + 20)) == p_expected_format;
}

TEST_CASE("[GardenOpenPbrSlots] texture key normalization and builtin non-sheeting box table") {
	using namespace GardenBaker::OpenPbrSlotsDetail;
	CHECK(compute_texture_key("textures\\Architecture\\Wall_S.DDS") == "architecture/wall_s");
	CHECK(compute_texture_key("/Textures/a.b/Crate_s.dds") == "a.b/crate_s");
	CHECK(compute_texture_key("a.b/plain_no_ext") == "a.b/plain_no_ext");
	CHECK(round_to_even_int(0.5f) == 0);
	CHECK(round_to_even_int(1.5f) == 2);
	CHECK(round_to_even_int(2.5f) == 2);

	std::vector<NonSheetingBoxF> boxes;
	lookup_builtin_non_sheeting_boxes("textures\\SetDressing\\RoadSignCommon01_s.dds", boxes);
	CHECK(boxes.size() == 1u);
	lookup_builtin_non_sheeting_boxes("res://converted/data/textures/HighwaySignLetters_s.dds", boxes);
	CHECK(boxes.size() == 1u);
	lookup_builtin_non_sheeting_boxes("res://converted/data/textures/HighwaySignLettersDestroyed01_S.DDS", boxes);
	CHECK(boxes.size() == 3u);
	lookup_builtin_non_sheeting_boxes("textures/architecture/plain_s.dds", boxes);
	CHECK(boxes.empty());
}

TEST_CASE("[GardenOpenPbrSlots] uniform vs textured slots batch commits GSTF v2 to GPAK with dedup") {
	GardenBaker::BakerCpuBackend backend;
	Array specs;
	Dictionary s0;
	s0["dds_bytes"] = make_uniform_s_dds(8, 128, 192);
	s0["smooth_spec_rel_path"] = "textures\\props\\uniform_s.dds";
	s0["smoothness"] = 0.5;
	specs.push_back(s0);

	Dictionary s1;
	s1["dds_bytes"] = make_split_s_dds(8, 64, 224, 96, 200);
	s1["smooth_spec_rel_path"] = "textures\\props\\textured_s.dds";
	specs.push_back(s1);
	specs.push_back(s1);

	const String gpak_path = TestUtils::get_temp_path("garden_openpbr_slots.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(gpak_path, 0, "user://openpbr/", false, 3) == OK);

	const Array res = GardenBaker::execute_openpbr_slots_batch(&backend, specs, writer);
	CHECK(writer->finish() == OK);

	REQUIRE(res.size() == 3);
	CHECK(writer->get_entry_count() == 2);
	CHECK(GpakArchive::verify(gpak_path, true));

	const Dictionary r0 = res[0];
	CHECK(bool(r0["ok"]) == true);
	CHECK(int(r0["packing"]) == 1);
	CHECK(int(r0["rough_godot_format"]) == Image::FORMAT_RGTC_RG);
	CHECK(bool(r0["is_uniform_roughness"]) == true);
	CHECK(bool(r0["is_uniform_weight"]) == true);
	CHECK(std::fabs(double(r0["uniform_weight"]) - (128.0 / 255.0)) < 0.01);
	CHECK(int(r0["textures_written"]) == 1);
	CHECK(!r0.has("rough_stex_bytes"));

	const Dictionary r1 = res[1];
	const Dictionary r2 = res[2];
	CHECK(bool(r1["ok"]) == true);
	CHECK(bool(r2["ok"]) == true);
	CHECK(bool(r1["is_uniform_roughness"]) == false);
	CHECK(String(r1["rough_virtual_path"]) == String(r2["rough_virtual_path"]));
	CHECK(int(r1["textures_written"]) == 1);
	CHECK(int(r2["textures_written"]) == 0);
}

TEST_CASE("[GardenOpenPbrSlots] optional spec_tint_rgb8 colored, grey shortcut, and mismatch") {
	GardenBaker::BakerCpuBackend backend;
	const PackedByteArray dds = make_split_s_dds(8, 80, 200, 100, 180);

	Array specs;
	Dictionary s_col;
	s_col["dds_bytes"] = dds;
	s_col["smooth_spec_rel_path"] = "textures/metal/brass_s.dds";
	s_col["spec_tint_rgb8"] = make_rgb8_tint(8, 220, 160, 60);
	s_col["spec_tint_width"] = 8;
	s_col["spec_tint_height"] = 8;
	s_col["spec_tint_peak"] = 1.5;
	specs.push_back(s_col);

	Dictionary s_grey;
	s_grey["dds_bytes"] = dds;
	s_grey["smooth_spec_rel_path"] = "textures/metal/steel_s.dds";
	s_grey["spec_tint_rgb8"] = make_rgb8_tint(8, 160, 160, 160);
	s_grey["spec_tint_width"] = 8;
	s_grey["spec_tint_height"] = 8;
	specs.push_back(s_grey);

	Dictionary s_mis;
	s_mis["dds_bytes"] = dds;
	s_mis["smooth_spec_rel_path"] = "textures/metal/badtint_s.dds";
	s_mis["spec_tint_rgb8"] = make_rgb8_tint(4, 220, 160, 60);
	s_mis["spec_tint_width"] = 4;
	s_mis["spec_tint_height"] = 4;
	specs.push_back(s_mis);

	const Array res = GardenBaker::execute_openpbr_slots_batch(&backend, specs, Ref<GpakWriter>());
	REQUIRE(res.size() == 3);

	const Dictionary r_col = res[0];
	CHECK(bool(r_col["ok"]) == true);
	CHECK(bool(r_col["tinted"]) == true);
	CHECK(int(r_col["packing"]) == 2);
	CHECK(String(r_col["rough_rel"]).contains(".openpbr_r."));
	CHECK(String(r_col["spec_rel"]).contains(".openpbr_spec."));
	CHECK(int(r_col["textures_written"]) == 2);
	CHECK(is_valid_gstf_v2(PackedByteArray(r_col["rough_stex_bytes"]), 8, 8, Image::FORMAT_RGTC_R));
	CHECK(is_valid_gstf_v2(PackedByteArray(r_col["spec_stex_bytes"]), 8, 8, Image::FORMAT_BPTC_RGBA));

	const Dictionary r_grey = res[1];
	CHECK(bool(r_grey["tinted"]) == true);
	CHECK(int(r_grey["packing"]) == 1);
	CHECK(is_valid_gstf_v2(PackedByteArray(r_grey["rough_stex_bytes"]), 8, 8, Image::FORMAT_RGTC_RG));
	CHECK(PackedByteArray(r_grey["spec_stex_bytes"]).is_empty());

	const Dictionary r_mis = res[2];
	CHECK(bool(r_mis["tinted"]) == false);
	CHECK(bool(r_mis["tint_mismatch"]) == true);
	CHECK(int(r_mis["packing"]) == 1);
}

TEST_CASE("[GardenOpenPbrSlots] haze/retro uniform shortcut, non-sheeting boxes, and GPAK verify") {
	GardenBaker::BakerCpuBackend backend;
	const PackedByteArray dds_sign = make_split_s_dds(16, 100, 220, 128, 128);

	Array specs;
	Dictionary h0;
	h0["dds_bytes"] = make_uniform_s_dds(16, 120, 128);
	h0["smooth_spec_rel_path"] = "textures/vehicles/automotive/flat_s.dds";
	specs.push_back(h0);

	Dictionary h1;
	h1["dds_bytes"] = dds_sign;
	h1["smooth_spec_rel_path"] = "textures/setdressing/roadsigncommon01_s.dds";
	specs.push_back(h1);
	specs.push_back(h1);

	Dictionary h3;
	h3["dds_bytes"] = dds_sign;
	h3["smooth_spec_rel_path"] = "textures/setdressing/roadsigncommon01_s.dds";
	h3["non_sheeting_boxes"] = Array();
	specs.push_back(h3);

	const String gpak_path = TestUtils::get_temp_path("garden_openpbr_haze.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(gpak_path, 0, "user://openpbr/", false, 3) == OK);

	const Array res = GardenBaker::execute_openpbr_haze_retro_batch(&backend, specs, writer);
	CHECK(writer->finish() == OK);

	REQUIRE(res.size() == 4);
	CHECK(writer->get_entry_count() == 2);
	CHECK(GpakArchive::verify(gpak_path, true));

	const Dictionary r0 = res[0];
	CHECK(bool(r0["ok"]) == true);
	CHECK(bool(r0["uniform"]) == true);
	CHECK(std::fabs(double(r0["uniform_value"]) - (120.0 / 255.0)) < 0.01);
	CHECK(String(r0["virtual_path"]).is_empty());

	const Dictionary r1 = res[1];
	const Dictionary r2 = res[2];
	const Dictionary r3 = res[3];
	CHECK(bool(r1["ok"]) == true);
	CHECK(bool(r1["uniform"]) == false);
	CHECK(bool(r1["written"]) == true);
	CHECK(int(r1["godot_format"]) == Image::FORMAT_BPTC_RGBA);
	CHECK(String(r1["virtual_path"]) == String(r2["virtual_path"]));
	CHECK(bool(r2["reused"]) == true);
	CHECK(String(r3["virtual_path"]) != String(r1["virtual_path"]));
}

TEST_CASE("[GardenOpenPbrSlots] haze/retro channel mapping and custom box outside mask") {
	using namespace GardenBaker::OpenPbrSlotsDetail;
	HazeItem item;
	item.src_width = 8;
	item.src_height = 8;
	item.has_custom_boxes = true;
	item.custom_boxes.push_back({ 0.5f, 1.0f, 0.0f, 1.0f });
	std::vector<TexelBoxI> boxes;
	std::vector<uint8_t> outside;
	build_haze_outside(item, boxes, outside);
	REQUIRE(boxes.size() == 1u);
	CHECK(boxes[0].row0 == 4);
	CHECK(boxes[0].row1 == 8);
	CHECK(outside[0] == 1u);
	CHECK(outside[4 * 8] == 0u);

	GardenBaker::BakerCpuBackend backend;
	Array specs;
	Dictionary hi;
	hi["dds_bytes"] = make_split_s_dds(16, 100, 220, 128, 128);
	hi["smooth_spec_rel_path"] = "textures/props/custom_sign_s.dds";
	Array cboxes;
	cboxes.push_back(Vector4(0.5f, 1.0f, 0.0f, 1.0f));
	hi["non_sheeting_boxes"] = cboxes;
	specs.push_back(hi);

	const Array res = GardenBaker::execute_openpbr_haze_retro_batch(&backend, specs, Ref<GpakWriter>());
	REQUIRE(res.size() == 1);
	const Dictionary ri = res[0];
	CHECK(bool(ri["ok"]) == true);
	CHECK(bool(ri["uniform"]) == false);
	CHECK(is_valid_gstf_v2(PackedByteArray(ri["stex_bytes"]), 16, 16, Image::FORMAT_BPTC_RGBA));

	// Uncompressed 32-bit RGBA8 DDS fallback via Image::load_dds_from_buffer.
	Array raw_specs;
	Dictionary sr;
	sr["dds_bytes"] = make_uncompressed_rgba8_dds(8, 160, 200);
	sr["smooth_spec_rel_path"] = "textures/props/uncompressed_s.dds";
	raw_specs.push_back(sr);
	const Array raw_res = GardenBaker::execute_openpbr_slots_batch(&backend, raw_specs, Ref<GpakWriter>());
	REQUIRE(raw_res.size() == 1);
	const Dictionary rr = raw_res[0];
	CHECK(bool(rr["ok"]) == true);
	CHECK(int(rr["packing"]) == 1);
	CHECK(bool(rr["is_uniform_roughness"]) == true);
	CHECK(is_valid_gstf_v2(PackedByteArray(rr["rough_stex_bytes"]), 8, 8, Image::FORMAT_RGTC_RG));
}

} // namespace TestGardenOpenPbrSlots
