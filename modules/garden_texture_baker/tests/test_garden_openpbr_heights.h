/**************************************************************************/
/*  test_garden_openpbr_heights.h                                         */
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

#include "core/io/file_access.h"
#include "core/io/gpak_archive.h"
#include "core/io/gpak_writer.h"
#include "core/io/image.h"
#include "core/io/json.h"
#include "core/io/marshalls.h"
#include "modules/garden_texture_baker/baker_cpu_backend.h"
#include "modules/garden_texture_baker/baker_cpu_bc.h"
#include "modules/garden_texture_baker/baker_cpu_fft.h"
#include "modules/garden_texture_baker/baker_gpu_backend.h"
#include "modules/garden_texture_baker/baker_openpbr_heights.h"
#include "tests/test_utils.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace TestGardenOpenPbrHeights {

static uint8_t quantize_normal_axis(double p_axis) {
	const double v = std::clamp((p_axis * 0.5 + 0.5) * 255.0, 0.0, 255.0);
	return static_cast<uint8_t>(std::floor(v + 0.5));
}

static PackedByteArray build_bc5_dds_from_rgba(const PackedByteArray &p_rgba, int p_w, int p_h) {
	Vector<uint8_t> bc5;
	GardenBaker::encode_mip_rgba8(p_rgba.ptr(), p_w, p_h, GardenBaker::FORMAT_BC5, 0.0f, bc5);
	PackedByteArray out;
	out.resize(128 + bc5.size());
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
	if (!bc5.is_empty()) {
		std::memcpy(b + 128, bc5.ptr(), static_cast<size_t>(bc5.size()));
	}
	return out;
}

static PackedByteArray build_rgba8_dds_from_rgba(const PackedByteArray &p_rgba, int p_w, int p_h) {
	PackedByteArray out;
	out.resize(128 + p_rgba.size());
	uint8_t *b = out.ptrw();
	std::memset(b, 0, 128);
	std::memcpy(b, "DDS ", 4);
	encode_uint32(124u, b + 4);
	encode_uint32(0x1007u, b + 8);
	encode_uint32(static_cast<uint32_t>(p_h), b + 12);
	encode_uint32(static_cast<uint32_t>(p_w), b + 16);
	encode_uint32(1u, b + 28);
	encode_uint32(32u, b + 76);
	encode_uint32(0x41u, b + 80); // DDPF_RGB | DDPF_ALPHAPIXELS
	encode_uint32(32u, b + 88);
	encode_uint32(0x000000FFu, b + 92);
	encode_uint32(0x0000FF00u, b + 96);
	encode_uint32(0x00FF0000u, b + 100);
	encode_uint32(0xFF000000u, b + 104);
	encode_uint32(0x1000u, b + 108); // DDSCAPS_TEXTURE
	if (!p_rgba.is_empty()) {
		std::memcpy(b + 128, p_rgba.ptr(), static_cast<size_t>(p_rgba.size()));
	}
	return out;
}

static PackedByteArray make_flat_normal_rgba(int p_size) {
	PackedByteArray px;
	px.resize(p_size * p_size * 4);
	uint8_t *w = px.ptrw();
	for (int i = 0; i < p_size * p_size; i++) {
		w[i * 4 + 0] = 128;
		w[i * 4 + 1] = 128;
		w[i * 4 + 2] = 255;
		w[i * 4 + 3] = 255;
	}
	return px;
}

static PackedByteArray make_bumpy_normal_rgba(int p_size, double p_slope_amp, int p_cycles) {
	constexpr double kTwoPi = 6.28318530717958647692;
	PackedByteArray px;
	px.resize(p_size * p_size * 4);
	uint8_t *w = px.ptrw();
	for (int y = 0; y < p_size; y++) {
		const double ty = kTwoPi * static_cast<double>(p_cycles) * static_cast<double>(y) / static_cast<double>(p_size);
		for (int x = 0; x < p_size; x++) {
			const double tx = kTwoPi * static_cast<double>(p_cycles) * static_cast<double>(x) / static_cast<double>(p_size);
			const double p = p_slope_amp * std::cos(tx) * std::sin(ty);
			const double q = p_slope_amp * std::sin(tx) * std::cos(ty);
			const double inv_len = 1.0 / std::sqrt(1.0 + p * p + q * q);
			const int i = (y * p_size + x) * 4;
			w[i + 0] = quantize_normal_axis(-p * inv_len);
			w[i + 1] = quantize_normal_axis(-q * inv_len);
			w[i + 2] = 255;
			w[i + 3] = 255;
		}
	}
	return px;
}

static PackedByteArray make_curl_normal_rgba(int p_size) {
	constexpr double kTwoPi = 6.28318530717958647692;
	PackedByteArray px;
	px.resize(p_size * p_size * 4);
	uint8_t *w = px.ptrw();
	for (int y = 0; y < p_size; y++) {
		const double ty = kTwoPi * 4.0 * static_cast<double>(y) / static_cast<double>(p_size);
		for (int x = 0; x < p_size; x++) {
			const double tx = kTwoPi * 4.0 * static_cast<double>(x) / static_cast<double>(p_size);
			const double p = 0.15 * std::cos(tx) * std::sin(ty) + 1.2 * std::sin(ty);
			const double q = 0.15 * std::sin(tx) * std::cos(ty) - 1.2 * std::sin(tx);
			const double inv_len = 1.0 / std::sqrt(1.0 + p * p + q * q);
			const int i = (y * p_size + x) * 4;
			w[i + 0] = quantize_normal_axis(-p * inv_len);
			w[i + 1] = quantize_normal_axis(-q * inv_len);
			w[i + 2] = 255;
			w[i + 3] = 255;
		}
	}
	return px;
}

static Dictionary make_dds_spec(const PackedByteArray &p_dds, const String &p_vpath) {
	Dictionary s;
	s["dds_bytes"] = p_dds;
	s["virtual_path"] = p_vpath;
	return s;
}

static Dictionary make_rgba_spec(const PackedByteArray &p_rgba, int p_side, const String &p_vpath) {
	Dictionary s;
	s["normal_rgba8"] = p_rgba;
	s["normal_width"] = p_side;
	s["normal_height"] = p_side;
	s["virtual_path"] = p_vpath;
	return s;
}

static void check_sidecar_json(const Dictionary &p_res, int p_expected_side) {
	const Variant parsed = JSON::parse_string(String(p_res["sidecar_json"]));
	REQUIRE(parsed.get_type() == Variant::DICTIONARY);
	const Dictionary sc = parsed;
	const Dictionary enc = sc["png16_encoding"];
	const Dictionary dom = sc["domain"];
	const Dictionary gen = sc["generator"];
	CHECK(double(enc["S"]) == doctest::Approx(double(p_res["scale"])).epsilon(1e-6));
	CHECK(int(dom["width"]) == p_expected_side);
	CHECK(int(dom["height"]) == p_expected_side);
	CHECK(double(dom["dx"]) * static_cast<double>(p_expected_side) == doctest::Approx(1.0).epsilon(1e-6));
	CHECK(String(gen["name"]) == "Fo4OpenPbrHeights");
}

TEST_CASE("[GardenTextureBaker] OpenPBR heights rejects flat, curl non-surface, unusable, and missing inputs") {
	GardenBaker::BakerCpuBackend cpu;
	const PackedByteArray near_flat = make_bumpy_normal_rgba(64, 0.10, 4);
	PackedByteArray corrupt_dds;
	corrupt_dds.resize(32);
	std::memset(corrupt_dds.ptrw(), 0xAA, 32);

	Dictionary missing_spec;
	missing_spec["normal_dds_path"] = TestUtils::get_temp_path("does_not_exist_normal_n.dds");
	missing_spec["virtual_path"] = "textures/missing_h.stex";

	Array specs;
	specs.push_back(make_dds_spec(build_bc5_dds_from_rgba(make_flat_normal_rgba(32), 32, 32), "textures/flat_h.stex"));
	specs.push_back(make_rgba_spec(near_flat, 64, "textures/near_flat_h.stex"));
	specs.push_back(make_rgba_spec(make_curl_normal_rgba(64), 64, "textures/curl_h.stex"));
	specs.push_back(make_dds_spec(build_bc5_dds_from_rgba(make_flat_normal_rgba(8), 8, 8), "textures/small_h.stex"));
	specs.push_back(make_dds_spec(build_bc5_dds_from_rgba(make_flat_normal_rgba(24), 24, 24), "textures/nonpow2_h.stex"));
	specs.push_back(make_dds_spec(corrupt_dds, "textures/corrupt_h.stex"));
	specs.push_back(missing_spec);

	const String gpak_path = TestUtils::get_temp_path("garden_openpbr_heights_reject.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(gpak_path, 0, "user://heights_rej/", false, 3) == OK);

	const Array res = GardenBaker::execute_openpbr_heights_batch(&cpu, specs, writer);
	CHECK(writer->finish() == OK);
	REQUIRE(res.size() == 7);
	CHECK(writer->get_entry_count() == 0);

	CHECK(String(Dictionary(res[0])["status"]) == "flat");
	CHECK(String(Dictionary(res[1])["status"]) == "flat");
	CHECK(double(Dictionary(res[1])["relief_texels"]) < 0.25);
	CHECK(String(Dictionary(res[2])["status"]) == "not_one_surface");
	CHECK(double(Dictionary(res[2])["residual"]) > 0.6);
	CHECK(String(Dictionary(res[3])["status"]) == "unusable");
	CHECK(String(Dictionary(res[4])["status"]) == "unusable");
	CHECK(String(Dictionary(res[5])["status"]) == "unusable");
	CHECK(String(Dictionary(res[6])["status"]) == "failed");
}

TEST_CASE("[GardenTextureBaker] OpenPBR heights bakes BC5 DDS to GSTF v2 stex, sidecar, and verified GPAK") {
	GardenBaker::BakerCpuBackend cpu;
	const PackedByteArray bump_dds = build_bc5_dds_from_rgba(make_bumpy_normal_rgba(64, 2.0, 4), 64, 64);
	const String dds_path = TestUtils::get_temp_path("garden_openpbr_bump_n.dds");
	{
		Ref<FileAccess> f = FileAccess::open(dds_path, FileAccess::WRITE);
		REQUIRE(f.is_valid());
		f->store_buffer(bump_dds);
	}

	Dictionary spec;
	spec["normal_dds_path"] = dds_path;
	spec["virtual_path"] = "textures/brick.openpbr_height.abcd1234.stex";
	spec["sidecar_virtual_path"] = "textures/brick.openpbr_height.abcd1234.json";
	spec["streaming_min"] = 1;
	spec["streaming_max"] = 4;
	spec["zstd_level"] = 3;
	Array specs;
	specs.push_back(spec);

	const String gpak_path = TestUtils::get_temp_path("garden_openpbr_heights_valid.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(gpak_path, 0, "user://heights_ok/", false, 3) == OK);

	const Array res = GardenBaker::execute_openpbr_heights_batch(&cpu, specs, writer);
	CHECK(writer->finish() == OK);
	REQUIRE(res.size() == 1);
	CHECK(writer->get_entry_count() == 2);
	CHECK(GpakArchive::verify(gpak_path, true));

	const Dictionary r0 = res[0];
	CHECK(bool(r0["ok"]) == true);
	CHECK(String(r0["status"]) == "baked");
	CHECK(int(r0["width"]) == 64);
	CHECK(int(r0["height"]) == 64);
	CHECK(int(r0["mip_count"]) == 7);
	CHECK(int(r0["godot_format"]) == Image::FORMAT_RGTC_R);
	CHECK(double(r0["residual"]) < 0.6);
	CHECK(double(r0["relief_texels"]) >= 0.25);
	CHECK(!r0.has("stex_bytes"));
	check_sidecar_json(r0, 64);
}

TEST_CASE("[GardenTextureBaker] OpenPBR heights null-writer mode returns valid GSTF v2 stex_bytes for BC5 and uncompressed RGBA8 DDS") {
	GardenBaker::BakerCpuBackend cpu;
	const PackedByteArray bump_rgba = make_bumpy_normal_rgba(64, 2.0, 4);
	Array specs;
	specs.push_back(make_dds_spec(build_bc5_dds_from_rgba(bump_rgba, 64, 64), String()));
	specs.push_back(make_dds_spec(build_rgba8_dds_from_rgba(bump_rgba, 64, 64), String()));

	const Array res = GardenBaker::execute_openpbr_heights_batch(&cpu, specs, Ref<GpakWriter>());
	REQUIRE(res.size() == 2);
	for (int i = 0; i < 2; i++) {
		const Dictionary ri = res[i];
		CHECK(bool(ri["ok"]) == true);
		CHECK(String(ri["status"]) == "baked");
		const PackedByteArray stex = ri["stex_bytes"];
		REQUIRE(stex.size() > 44);
		CHECK(std::memcmp(stex.ptr(), "GSTF", 4) == 0);
		CHECK(decode_uint32(stex.ptr() + 4) == 2u);
		CHECK(decode_uint32(stex.ptr() + 8) == 64u);
		CHECK(decode_uint32(stex.ptr() + 12) == 64u);
		CHECK(decode_uint32(stex.ptr() + 20) == static_cast<uint32_t>(Image::FORMAT_RGTC_R));
		CHECK(decode_uint32(stex.ptr() + 24) == 6u);
	}
}

TEST_CASE("[GardenTextureBaker] OpenPBR heights parity with solve_normal_to_height_cpu, R32F fallback, and max_dim") {
	GardenBaker::BakerCpuBackend cpu;
	const PackedByteArray bump_rgba = make_bumpy_normal_rgba(64, 2.0, 4);

	GardenBaker::NormalToHeightJob ref_job;
	ref_job.normal_pixels = bump_rgba;
	ref_job.width = 64;
	ref_job.height = 64;
	ref_job.max_side = 64;
	ref_job.low_cut_fraction = 1.0f / 64.0f;
	GardenBaker::NormalHeightSolveOutput ref_out;
	GardenBaker::solve_normal_to_height_cpu(ref_job, ref_out);

	Array specs;
	auto push_mode = [&](int p_max_dim, bool p_single_pass, int p_fmt) {
		Dictionary s = make_rgba_spec(bump_rgba, 64, String());
		s["max_dim"] = p_max_dim;
		s["single_pass_bc4"] = p_single_pass;
		s["output_format"] = p_fmt;
		specs.push_back(s);
	};
	push_mode(64, true, GardenBaker::FORMAT_BC4);
	push_mode(64, false, GardenBaker::FORMAT_R32F);
	push_mode(32, true, GardenBaker::FORMAT_BC4);
	push_mode(64, true, GardenBaker::FORMAT_R16);

	const Array res = GardenBaker::execute_openpbr_heights_batch(&cpu, specs, Ref<GpakWriter>());
	REQUIRE(res.size() == 4);

	const Dictionary r_bc4 = res[0];
	CHECK(bool(r_bc4["ok"]) == true);
	CHECK(double(r_bc4["scale"]) == doctest::Approx(static_cast<double>(ref_out.scale)).epsilon(1e-6));
	CHECK(double(r_bc4["reference_offset"]) == doctest::Approx(static_cast<double>(ref_out.reference_offset)).epsilon(1e-6));
	CHECK(double(r_bc4["residual"]) == doctest::Approx(static_cast<double>(ref_out.slope_residual)).epsilon(1e-6));

	CHECK(bool(Dictionary(res[1])["ok"]) == true);
	CHECK(int(Dictionary(res[1])["mip_count"]) == 7);
	CHECK(int(Dictionary(res[1])["godot_format"]) == Image::FORMAT_RGTC_R);
	CHECK(double(Dictionary(res[1])["scale"]) == doctest::Approx(static_cast<double>(ref_out.scale)).epsilon(1e-6));

	CHECK(bool(Dictionary(res[2])["ok"]) == true);
	CHECK(int(Dictionary(res[2])["width"]) == 32);
	CHECK(int(Dictionary(res[2])["height"]) == 32);
	CHECK(int(Dictionary(res[2])["mip_count"]) == 6);

	CHECK(bool(Dictionary(res[3])["ok"]) == true);
	CHECK(int(Dictionary(res[3])["godot_format"]) == Image::FORMAT_R16);
	CHECK(int(Dictionary(res[3])["mip_count"]) == 7);
}

TEST_CASE("[GardenTextureBaker] OpenPBR heights rejects cross-item virtual_path and sidecar collisions before GpakWriter commit") {
	GardenBaker::BakerCpuBackend cpu;
	const PackedByteArray bump_rgba = make_bumpy_normal_rgba(32, 2.0, 2);

	Dictionary s0 = make_rgba_spec(bump_rgba, 32, "textures/dup_h.stex");
	s0["sidecar_virtual_path"] = "textures/dup_h.json";

	Dictionary s1 = make_rgba_spec(bump_rgba, 32, "textures/dup_h.stex");
	s1["sidecar_virtual_path"] = "textures/dup_h_alt.json";

	Dictionary s2 = make_rgba_spec(bump_rgba, 32, "textures/orphan_guard_h.stex");
	s2["sidecar_virtual_path"] = "textures/dup_h.json";

	Dictionary s3 = make_rgba_spec(bump_rgba, 32, "textures/dup_h.json");

	Array specs;
	specs.push_back(s0);
	specs.push_back(s1);
	specs.push_back(s2);
	specs.push_back(s3);

	const String gpak_path = TestUtils::get_temp_path("garden_openpbr_heights_collision.gpak");
	Ref<GpakWriter> writer;
	writer.instantiate();
	CHECK(writer->open(gpak_path, 0, "user://heights_dup/", false, 3) == OK);

	const Array res = GardenBaker::execute_openpbr_heights_batch(&cpu, specs, writer);
	CHECK(writer->finish() == OK);
	REQUIRE(res.size() == 4);
	CHECK(writer->get_entry_count() == 2);
	CHECK(GpakArchive::verify(gpak_path, true));

	CHECK(bool(Dictionary(res[0])["ok"]) == true);
	CHECK(String(Dictionary(res[0])["status"]) == "baked");
	CHECK(bool(Dictionary(res[1])["ok"]) == false);
	CHECK(String(Dictionary(res[1])["status"]) == "failed");
	CHECK(String(Dictionary(res[1])["error"]).contains("duplicate virtual_path"));
	CHECK(bool(Dictionary(res[2])["ok"]) == false);
	CHECK(String(Dictionary(res[2])["status"]) == "failed");
	CHECK(String(Dictionary(res[2])["error"]).contains("duplicate sidecar_virtual_path"));
	CHECK(bool(Dictionary(res[3])["ok"]) == false);
	CHECK(String(Dictionary(res[3])["status"]) == "failed");
	CHECK(String(Dictionary(res[3])["error"]).contains("duplicate virtual_path"));
}

static PackedByteArray make_rect_bumpy_normal_rgba(int p_w, int p_h, double p_amp, int p_cycles) {
	constexpr double kTwoPi = 6.28318530717958647692;
	PackedByteArray px;
	px.resize(p_w * p_h * 4);
	uint8_t *w = px.ptrw();
	for (int y = 0; y < p_h; y++) {
		const double ty = kTwoPi * static_cast<double>(p_cycles) * static_cast<double>(y) / static_cast<double>(p_h);
		for (int x = 0; x < p_w; x++) {
			const double tx = kTwoPi * static_cast<double>(p_cycles) * static_cast<double>(x) / static_cast<double>(p_w);
			const double p = p_amp * std::cos(tx) * std::sin(ty);
			const double q = p_amp * std::sin(tx) * std::cos(ty);
			const double inv_len = 1.0 / std::sqrt(1.0 + p * p + q * q);
			const int i = (y * p_w + x) * 4;
			w[i + 0] = quantize_normal_axis(-p * inv_len);
			w[i + 1] = quantize_normal_axis(-q * inv_len);
			w[i + 2] = 255;
			w[i + 3] = 255;
		}
	}
	return px;
}

TEST_CASE("[GardenTextureBaker] FFT CPU rectangular/downsampled and GPU Vulkan parity + auto-GPU-BC4 routing") {
	GardenBaker::BakerCpuBackend cpu;

	Vector<GardenBaker::BakeJob> jobs;
	auto push_nh = [&](int32_t p_id, const PackedByteArray &p_px, int p_w, int p_h, int p_max_side, bool p_dx, float p_low_cut) {
		GardenBaker::BakeJob j;
		j.job_id = p_id;
		j.kind = GardenBaker::JOB_NORMAL_TO_HEIGHT;
		j.normal_height.normal_pixels = p_px;
		j.normal_height.width = p_w;
		j.normal_height.height = p_h;
		j.normal_height.bytes_per_pixel = 4;
		j.normal_height.green_down = p_dx;
		j.normal_height.max_side = p_max_side;
		j.normal_height.low_cut_fraction = p_low_cut;
		j.normal_height.clip_tail = 0.01f;
		j.normal_height.output_format = GardenBaker::FORMAT_R32F;
		jobs.push_back(j);
	};

	const PackedByteArray sq64 = make_bumpy_normal_rgba(64, 2.0, 4);
	const PackedByteArray rect64x32 = make_rect_bumpy_normal_rgba(64, 32, 1.8, 3);
	const PackedByteArray sq128 = make_bumpy_normal_rgba(128, 1.6, 5);
	const PackedByteArray curl64 = make_curl_normal_rgba(64);
	push_nh(0, sq64, 64, 64, 64, true, 1.0f / 64.0f);
	push_nh(1, rect64x32, 64, 32, 64, false, 0.0f);
	push_nh(2, sq128, 128, 128, 64, true, 1.0f / 64.0f);
	push_nh(3, curl64, 64, 64, 64, true, 1.0f / 64.0f);

	Vector<GardenBaker::BakeJobResult> cpu_res;
	CHECK(cpu.execute_batch(jobs, cpu_res) == OK);
	REQUIRE(cpu_res.size() == 4);
	CHECK(cpu_res[0].scale > 0.01f);
	CHECK(cpu_res[0].slope_residual < 0.2f);
	CHECK(cpu_res[1].width == 64);
	CHECK(cpu_res[1].height == 32);
	CHECK(cpu_res[1].scale > 0.01f);
	CHECK(cpu_res[2].width == 64);
	CHECK(cpu_res[2].height == 64);
	CHECK(cpu_res[3].slope_residual > 0.6f);

	GardenBaker::BakerGpuBackend gpu;
	if (gpu.initialize()) {
		const uint64_t fft_before = gpu.get_gpu_fft_jobs_executed();
		Vector<GardenBaker::BakeJobResult> gpu_res;
		CHECK(gpu.execute_batch(jobs, gpu_res) == OK);
		REQUIRE(gpu_res.size() == cpu_res.size());
		CHECK(gpu.get_gpu_fft_jobs_executed() - fft_before == 4u);

		for (int i = 0; i < jobs.size(); i++) {
			CHECK(gpu_res[i].width == cpu_res[i].width);
			CHECK(gpu_res[i].height == cpu_res[i].height);
			CHECK(gpu_res[i].scale == doctest::Approx(cpu_res[i].scale).epsilon(1e-3));
			CHECK(gpu_res[i].reference_offset == doctest::Approx(cpu_res[i].reference_offset).epsilon(1e-3));
			CHECK(gpu_res[i].slope_residual == doctest::Approx(cpu_res[i].slope_residual).epsilon(1e-3));
			REQUIRE(gpu_res[i].data.size() == cpu_res[i].data.size());
			const int count = static_cast<int>(gpu_res[i].data.size() / sizeof(float));
			const float *gp = reinterpret_cast<const float *>(gpu_res[i].data.ptr());
			const float *cp = reinterpret_cast<const float *>(cpu_res[i].data.ptr());
			float max_diff = 0.0f;
			for (int k = 0; k < count; k++) {
				max_diff = std::max(max_diff, std::abs(gp[k] - cp[k]));
			}
			CHECK(max_diff < 1e-3f);
		}

		// Verify OpenPBR heights automatically routes FORMAT_BC4 through GPU FFT + GPU JOB_PACK_TEXTURE even when single_pass_bc4=true.
		Array specs;
		specs.push_back(make_rgba_spec(sq64, 64, String()));
		specs.push_back(make_rgba_spec(sq64, 64, String()));
		const uint64_t fft_h_before = gpu.get_gpu_fft_jobs_executed();
		const uint64_t bc_h_before = gpu.get_gpu_jobs_executed();
		const Array gpu_heights = GardenBaker::execute_openpbr_heights_batch(&gpu, specs, Ref<GpakWriter>());
		const Array cpu_heights = GardenBaker::execute_openpbr_heights_batch(&cpu, specs, Ref<GpakWriter>());
		CHECK(gpu.get_gpu_fft_jobs_executed() - fft_h_before == 2u);
		CHECK(gpu.get_gpu_jobs_executed() - bc_h_before == 2u);
		REQUIRE(gpu_heights.size() == 2);
		for (int i = 0; i < 2; i++) {
			const Dictionary gh = gpu_heights[i];
			const Dictionary ch = cpu_heights[i];
			CHECK(bool(gh["ok"]) == true);
			CHECK(String(gh["status"]) == "baked");
			CHECK(int(gh["godot_format"]) == Image::FORMAT_RGTC_R);
			CHECK(int(gh["mip_count"]) == int(ch["mip_count"]));
			CHECK(double(gh["scale"]) == doctest::Approx(double(ch["scale"])).epsilon(1e-3));
			CHECK(double(gh["reference_offset"]) == doctest::Approx(double(ch["reference_offset"])).epsilon(1e-3));
			CHECK(double(gh["residual"]) == doctest::Approx(double(ch["residual"])).epsilon(1e-3));
		}
		gpu.shutdown();
	}
}

} // namespace TestGardenOpenPbrHeights
