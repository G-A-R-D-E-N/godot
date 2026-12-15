/**************************************************************************/
/*  test_garden_texture_baker.h                                           */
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

#include "core/os/thread.h"
#include "tests/test_macros.h"

#include "modules/garden_texture_baker/baker_cpu_backend.h"
#include "modules/garden_texture_baker/baker_cpu_bc.h"
#include "modules/garden_texture_baker/baker_cpu_bc_internal.h"
#include "modules/garden_texture_baker/baker_cpu_fft.h"
#include "modules/garden_texture_baker/baker_cpu_mip.h"
#include "modules/garden_texture_baker/baker_gpu_backend.h"
#include "modules/garden_texture_baker/garden_texture_baker.h"

#include <cmath>
#include <cstring>

namespace TestGardenTextureBaker {

TEST_CASE("[GardenTextureBaker] Push constant ABI sizes and mip helpers") {
	CHECK(sizeof(GardenBaker::MipPushConstants) == 48);
	CHECK(sizeof(GardenBaker::FftPushConstants) == 32);
	CHECK(sizeof(GardenBaker::BcEncodePushConstants) == 48);
	CHECK(GardenBaker::compute_mip_count(16, 16) == 5);
	CHECK(GardenBaker::compute_mip_count(8, 4) == 4);
	CHECK(GardenBaker::format_mip_byte_size(8, 8, GardenBaker::FORMAT_BC1) == 32);
	CHECK(GardenBaker::format_mip_byte_size(8, 8, GardenBaker::FORMAT_BC3) == 64);
	CHECK(GardenBaker::format_mip_byte_size(8, 8, GardenBaker::FORMAT_BC4) == 32);
	CHECK(GardenBaker::format_mip_byte_size(8, 8, GardenBaker::FORMAT_BC5) == 64);
	CHECK(GardenBaker::format_mip_byte_size(8, 8, GardenBaker::FORMAT_BC7) == 64);
}

TEST_CASE("[GardenTextureBaker] sRGB linear conversion and linear mip chain") {
	for (int i = 0; i <= 255; i += 17) {
		const float s = static_cast<float>(i) / 255.0f;
		const float rt = GardenBaker::linear_to_srgb(GardenBaker::srgb_to_linear(s));
		CHECK(rt == doctest::Approx(s).epsilon(1e-4));
	}

	// Build a 4x4 checkerboard of black (0) and white (255) in sRGB:
	// Linear-light 2x2 average is 0.5 linear => ~0.735 sRGB (~188), not 128.
	GardenBaker::PackTextureJob job;
	job.out_width = 4;
	job.out_height = 4;
	job.format = GardenBaker::FORMAT_RGBA8;
	job.mip_flags = GardenBaker::MIP_FLAG_SRGB;
	Vector<uint8_t> src;
	src.resize(4 * 4 * 4);
	for (int y = 0; y < 4; y++) {
		for (int x = 0; x < 4; x++) {
			const uint8_t v = ((x + y) & 1) ? 255 : 0;
			const int i = (y * 4 + x) * 4;
			src.write[i + 0] = v;
			src.write[i + 1] = v;
			src.write[i + 2] = v;
			src.write[i + 3] = 255;
		}
	}
	job.channel_sources.push_back(src);
	for (int c = 0; c < 4; c++) {
		job.channels[c] = { 0, 4, 4, GardenBaker::SRC_FMT_RGBA8, c, 0 };
	}

	GardenBaker::MipLevelRGBAF mip0;
	GardenBaker::assemble_pack_mip0(job, mip0);
	GardenBaker::MipPyramid pyr;
	GardenBaker::build_mip_pyramid(mip0, job.mip_flags, 0.0f, pyr);
	REQUIRE(pyr.levels.size() == 3);

	Vector<uint8_t> mip1_rgba8;
	GardenBaker::finalize_mip_to_rgba8(pyr.levels[1], job.mip_flags, mip1_rgba8);
	REQUIRE(mip1_rgba8.size() == 2 * 2 * 4);
	CHECK(mip1_rgba8[0] >= 184);
	CHECK(mip1_rgba8[0] <= 192);
}

TEST_CASE("[GardenTextureBaker] OpenPBR channel packing with invert and constant fill") {
	GardenBaker::PackTextureJob job;
	job.out_width = 4;
	job.out_height = 4;
	job.format = GardenBaker::FORMAT_RGBA8;
	job.mip_flags = GardenBaker::MIP_FLAG_NONE;
	job.constant_fills[0] = 1.0f; // AO = 1.0
	job.constant_fills[2] = 0.0f; // Metallic = 0.0
	job.constant_fills[3] = 1.0f;

	// Gloss map (0.25) inverted into roughness (0.75 => ~191).
	Vector<uint8_t> gloss;
	gloss.resize(4 * 4);
	for (int i = 0; i < 16; i++) {
		gloss.write[i] = 64;
	}
	job.channel_sources.push_back(gloss);
	job.channels[0] = { -1, 0, 0, GardenBaker::SRC_FMT_R8, 0, 0 };
	job.channels[1] = { 0, 4, 4, GardenBaker::SRC_FMT_R8, 0, 1 }; // invert gloss -> roughness
	job.channels[2] = { -1, 0, 0, GardenBaker::SRC_FMT_R8, 0, 0 };
	job.channels[3] = { -1, 0, 0, GardenBaker::SRC_FMT_R8, 0, 0 };

	GardenBaker::MipLevelRGBAF mip0;
	GardenBaker::assemble_pack_mip0(job, mip0);
	Vector<uint8_t> rgba8;
	GardenBaker::finalize_mip_to_rgba8(mip0, job.mip_flags, rgba8);
	REQUIRE(rgba8.size() == 64);
	CHECK(rgba8[0] == 255);
	CHECK(rgba8[1] == 191);
	CHECK(rgba8[2] == 0);
	CHECK(rgba8[3] == 255);
}

TEST_CASE("[GardenTextureBaker] FFT Poisson normal-to-height flat and sinusoidal recovery") {
	// 1) Flat normal map -> zero scale guard.
	GardenBaker::NormalToHeightJob flat_job;
	flat_job.width = 16;
	flat_job.height = 16;
	flat_job.bytes_per_pixel = 4;
	flat_job.max_side = 16;
	flat_job.clip_tail = 0.01f;
	flat_job.normal_pixels.resize(16 * 16 * 4);
	for (int i = 0; i < 16 * 16; i++) {
		flat_job.normal_pixels.write[i * 4 + 0] = 128;
		flat_job.normal_pixels.write[i * 4 + 1] = 128;
		flat_job.normal_pixels.write[i * 4 + 2] = 255;
		flat_job.normal_pixels.write[i * 4 + 3] = 255;
	}
	GardenBaker::NormalHeightSolveOutput flat_out;
	GardenBaker::solve_normal_to_height_cpu(flat_job, flat_out);
	CHECK(flat_out.width == 16);
	CHECK(flat_out.height == 16);
	CHECK(flat_out.scale == doctest::Approx(0.0f).epsilon(1e-4));

	// 2) Smooth sinusoidal bump normal map -> positive scale & low residual.
	GardenBaker::NormalToHeightJob wave_job = flat_job;
	wave_job.green_down = false;
	const double two_pi = 6.28318530717958647692;
	for (int y = 0; y < 16; y++) {
		for (int x = 0; x < 16; x++) {
			const double dx = 0.25 * std::cos(two_pi * x / 16.0);
			const double dy = 0.25 * std::cos(two_pi * y / 16.0);
			const double inv_len = 1.0 / std::sqrt(dx * dx + dy * dy + 1.0);
			const double nx = -dx * inv_len;
			const double ny = -dy * inv_len;
			const int i = (y * 16 + x) * 4;
			wave_job.normal_pixels.write[i + 0] = GardenBaker::quantize_unorm8(static_cast<float>(nx * 0.5 + 0.5));
			wave_job.normal_pixels.write[i + 1] = GardenBaker::quantize_unorm8(static_cast<float>(ny * 0.5 + 0.5));
			wave_job.normal_pixels.write[i + 2] = 255;
			wave_job.normal_pixels.write[i + 3] = 255;
		}
	}
	GardenBaker::NormalHeightSolveOutput wave_out;
	GardenBaker::solve_normal_to_height_cpu(wave_job, wave_out);
	CHECK(wave_out.scale > 0.01f);
	CHECK(wave_out.slope_residual < 0.25f);

	Vector<uint8_t> r16;
	GardenBaker::encode_heights_to_r16(wave_out.normalized_heights, r16);
	CHECK(r16.size() == 16 * 16 * 2);

	Vector<uint8_t> bc4;
	GardenBaker::encode_bc4_from_float(wave_out.normalized_heights.ptr(), 16, 16, 0.0f, bc4);
	CHECK(bc4.size() == 4 * 4 * 8);

	// 3) Non-power-of-two max_side must clamp down to a power of two (12 -> 8) without OOB.
	GardenBaker::NormalToHeightJob non_pow2_job = wave_job;
	non_pow2_job.max_side = 12;
	GardenBaker::NormalHeightSolveOutput non_pow2_out;
	GardenBaker::solve_normal_to_height_cpu(non_pow2_job, non_pow2_out);
	CHECK(non_pow2_out.width == 8);
	CHECK(non_pow2_out.height == 8);
}

TEST_CASE("[GardenTextureBaker] BC1/BC3/BC4/BC5/BC7 block encoding round-trip") {
	Vector<uint8_t> img;
	img.resize(4 * 4 * 4);
	for (int y = 0; y < 4; y++) {
		for (int x = 0; x < 4; x++) {
			const int i = (y * 4 + x) * 4;
			img.write[i + 0] = static_cast<uint8_t>(40 + x * 50);
			img.write[i + 1] = static_cast<uint8_t>(30 + y * 60);
			img.write[i + 2] = static_cast<uint8_t>(200 - x * 30);
			img.write[i + 3] = static_cast<uint8_t>(100 + y * 45);
		}
	}

	Vector<uint8_t> bc1, bc3, bc4, bc5, bc7, bc7_rdo;
	GardenBaker::encode_mip_rgba8(img.ptr(), 4, 4, GardenBaker::FORMAT_BC1, 0.0f, bc1);
	GardenBaker::encode_mip_rgba8(img.ptr(), 4, 4, GardenBaker::FORMAT_BC3, 0.0f, bc3);
	GardenBaker::encode_mip_rgba8(img.ptr(), 4, 4, GardenBaker::FORMAT_BC4, 0.0f, bc4);
	GardenBaker::encode_mip_rgba8(img.ptr(), 4, 4, GardenBaker::FORMAT_BC5, 0.0f, bc5);
	GardenBaker::encode_mip_rgba8(img.ptr(), 4, 4, GardenBaker::FORMAT_BC7, 0.0f, bc7);
	GardenBaker::encode_mip_rgba8(img.ptr(), 4, 4, GardenBaker::FORMAT_BC7, 0.35f, bc7_rdo);

	REQUIRE(bc1.size() == 8);
	REQUIRE(bc3.size() == 16);
	REQUIRE(bc4.size() == 8);
	REQUIRE(bc5.size() == 16);
	REQUIRE(bc7.size() == 16);
	REQUIRE(bc7_rdo.size() == 16);

	uint8_t dec_bc1[64], dec_bc3[64], dec_bc7[64], dec_bc4[16];
	GardenBaker::decode_bc1_block(bc1.ptr(), dec_bc1);
	GardenBaker::decode_bc3_block(bc3.ptr(), dec_bc3);
	GardenBaker::decode_bc4_block(bc4.ptr(), dec_bc4);
	GardenBaker::decode_bc7_block(bc7.ptr(), dec_bc7);

	double mse_bc7 = 0.0;
	double mse_bc4 = 0.0;
	for (int i = 0; i < 16; i++) {
		const double d4 = static_cast<double>(img[i * 4 + 0]) - static_cast<double>(dec_bc4[i]);
		mse_bc4 += d4 * d4;
		for (int c = 0; c < 4; c++) {
			const double d7 = static_cast<double>(img[i * 4 + c]) - static_cast<double>(dec_bc7[i * 4 + c]);
			mse_bc7 += d7 * d7;
		}
	}
	mse_bc4 /= 16.0;
	mse_bc7 /= 64.0;
	CHECK(mse_bc4 < 25.0);
	// Orthogonal X (R/B) vs Y (G/A) gradients have a 1062.5 MSE theoretical floor for 1-subset Mode 6.
	CHECK(mse_bc7 < 1500.0);
	CHECK(dec_bc3[3] >= 90);
	CHECK(dec_bc3[3] <= 110);
	CHECK(dec_bc1[3] == 255);

	// Collinear 4D RGBA ramp verifies BC7 Mode 6 bit-packing & decoding achieves tight precision.
	Vector<uint8_t> ramp;
	ramp.resize(4 * 4 * 4);
	for (int i = 0; i < 16; i++) {
		ramp.write[i * 4 + 0] = static_cast<uint8_t>(20 + i * 14);
		ramp.write[i * 4 + 1] = static_cast<uint8_t>(240 - i * 12);
		ramp.write[i * 4 + 2] = static_cast<uint8_t>(40 + i * 10);
		ramp.write[i * 4 + 3] = static_cast<uint8_t>(80 + i * 11);
	}
	Vector<uint8_t> bc7_ramp;
	GardenBaker::encode_mip_rgba8(ramp.ptr(), 4, 4, GardenBaker::FORMAT_BC7, 0.0f, bc7_ramp);
	REQUIRE(bc7_ramp.size() == 16);
	uint8_t dec_ramp[64];
	GardenBaker::decode_bc7_block(bc7_ramp.ptr(), dec_ramp);
	double mse_ramp = 0.0;
	for (int i = 0; i < 64; i++) {
		const double d = static_cast<double>(ramp[i]) - static_cast<double>(dec_ramp[i]);
		mse_ramp += d * d;
	}
	mse_ramp /= 64.0;
	CHECK(mse_ramp < 10.0);
}

TEST_CASE("[GardenTextureBaker] CPU backend batch execution and budget clamping") {
	GardenBaker::BakerCpuBackend cpu;
	cpu.set_vram_budget_mb(32);
	CHECK(cpu.get_vram_budget_mb() == 128);
	cpu.set_vram_budget_mb(4096);
	CHECK(cpu.get_vram_budget_mb() == 1920);
	CHECK_FALSE(cpu.is_gpu_backend());
	CHECK(cpu.get_backend_type() == GardenBaker::BACKEND_CPU_FALLBACK);

	Vector<GardenBaker::BakeJob> jobs;
	GardenBaker::BakeJob j;
	j.job_id = 0;
	j.kind = GardenBaker::JOB_LINEAR_MIPS_TAIL;
	j.linear_mips.width = 4;
	j.linear_mips.height = 4;
	j.linear_mips.mip_count = 3;
	j.linear_mips.format = GardenBaker::FORMAT_BC1;
	j.linear_mips.rgba8_mip_chain.resize(4 * 4 * 4);
	for (int i = 0; i < 16; i++) {
		j.linear_mips.rgba8_mip_chain.write[i * 4 + 0] = 200;
		j.linear_mips.rgba8_mip_chain.write[i * 4 + 1] = 100;
		j.linear_mips.rgba8_mip_chain.write[i * 4 + 2] = 50;
		j.linear_mips.rgba8_mip_chain.write[i * 4 + 3] = 255;
	}
	jobs.push_back(j);

	Vector<GardenBaker::BakeJobResult> results;
	CHECK(cpu.execute_batch(jobs, results) == OK);
	REQUIRE(results.size() == 1);
	CHECK(results[0].width == 4);
	CHECK(results[0].height == 4);
	CHECK(results[0].mip_count == 3);
	// 3 mip levels (4x4, 2x2, 1x1) => 1 + 1 + 1 = 3 BC1 blocks = 24 bytes.
	CHECK(results[0].data.size() == 24);

	// Invalid format must return ERR_INVALID_PARAMETER instead of OK with empty data.
	Vector<GardenBaker::BakeJob> bad_jobs;
	GardenBaker::BakeJob bad = j;
	bad.linear_mips.format = static_cast<GardenBaker::BakeFormat>(99);
	bad_jobs.push_back(bad);
	Vector<GardenBaker::BakeJobResult> bad_results;
	CHECK(cpu.execute_batch(bad_jobs, bad_results) == ERR_INVALID_PARAMETER);
}

TEST_CASE("[GardenTextureBaker] Dictionary spec enqueue API round-trip") {
	GardenTextureBaker baker;
	const int64_t batch_id = baker.begin_batch();
	REQUIRE(batch_id > 0);

	Dictionary pack_spec;
	pack_spec["out_width"] = 4;
	pack_spec["out_height"] = 4;
	pack_spec["format"] = GardenTextureBaker::FORMAT_BC1;
	PackedFloat32Array fills;
	fills.push_back(0.5f);
	fills.push_back(0.5f);
	fills.push_back(0.5f);
	fills.push_back(1.0f);
	pack_spec["constant_fills"] = fills;
	CHECK(baker.enqueue_pack_texture(batch_id, pack_spec) == 0);

	Dictionary nh_spec;
	PackedByteArray flat;
	flat.resize(8 * 8 * 4);
	for (int i = 0; i < 64; i++) {
		flat.write[i * 4 + 0] = 128;
		flat.write[i * 4 + 1] = 128;
		flat.write[i * 4 + 2] = 255;
		flat.write[i * 4 + 3] = 255;
	}
	nh_spec["normal_pixels"] = flat;
	nh_spec["width"] = 8;
	nh_spec["height"] = 8;
	nh_spec["max_side"] = 8;
	nh_spec["output_format"] = GardenTextureBaker::FORMAT_R16;
	CHECK(baker.enqueue_normal_to_height(batch_id, nh_spec) == 1);

	CHECK(baker.submit_batch(batch_id) == OK);
	const Array out = baker.wait_batch(batch_id);
	REQUIRE(out.size() == 2);
}

TEST_CASE("[GardenTextureBaker] sRGB linear downsampling and RGTC constant-block SSE") {
	// 1) sRGB 2x1 black+white source packed into 1x1 must blend RGB in linear space (~188 sRGB) and alpha linearly (~128).
	GardenBaker::PackTextureJob srgb_job;
	srgb_job.out_width = 1;
	srgb_job.out_height = 1;
	srgb_job.format = GardenBaker::FORMAT_RGBA8;
	srgb_job.mip_flags = GardenBaker::MIP_FLAG_SRGB;
	Vector<uint8_t> bw_src;
	bw_src.resize(2 * 1 * 4);
	bw_src.write[0] = 0;
	bw_src.write[1] = 0;
	bw_src.write[2] = 0;
	bw_src.write[3] = 255;
	bw_src.write[4] = 255;
	bw_src.write[5] = 255;
	bw_src.write[6] = 255;
	bw_src.write[7] = 0;
	srgb_job.channel_sources.push_back(bw_src);
	for (int c = 0; c < 4; c++) {
		srgb_job.channels[c] = { 0, 2, 1, GardenBaker::SRC_FMT_RGBA8, c, 0 };
	}
	GardenBaker::MipLevelRGBAF srgb_mip0;
	GardenBaker::assemble_pack_mip0(srgb_job, srgb_mip0);
	Vector<uint8_t> srgb_rgba8;
	GardenBaker::finalize_mip_to_rgba8(srgb_mip0, srgb_job.mip_flags, srgb_rgba8);
	REQUIRE(srgb_rgba8.size() == 4);
	CHECK(srgb_rgba8[0] >= 184);
	CHECK(srgb_rgba8[0] <= 192);
	CHECK(srgb_rgba8[3] >= 127);
	CHECK(srgb_rgba8[3] <= 128);

	// 2) Constant-endpoint RGTC blocks must report actual quantization SSE, and 0 for exact integers.
	float frac_vals[16];
	float exact_vals[16];
	for (int i = 0; i < 16; i++) {
		frac_vals[i] = 100.49f;
		exact_vals[i] = 100.0f;
	}
	uint8_t bc4_frac[8] = {};
	uint8_t bc4_exact[8] = {};
	const float frac_sse = GardenBaker::encode_bc4_block(frac_vals, bc4_frac);
	const float exact_sse = GardenBaker::encode_bc4_block(exact_vals, bc4_exact);
	CHECK(bc4_frac[0] == 100);
	CHECK(bc4_frac[1] == 100);
	CHECK(frac_sse == doctest::Approx(16.0f * 0.49f * 0.49f).epsilon(1e-3));
	CHECK(bc4_exact[0] == 100);
	CHECK(exact_sse == doctest::Approx(0.0f).epsilon(1e-6));
}

TEST_CASE("[GardenTextureBaker] Toksvig specular AA preserves normal variance across coarse mips") {
	GardenBaker::MipLevelRGBAF rough0;
	rough0.width = 4;
	rough0.height = 4;
	rough0.rgba.resize(4 * 4 * 4);
	for (int i = 0; i < 16; i++) {
		rough0.rgba.write[i * 4 + 0] = 1.0f;
		rough0.rgba.write[i * 4 + 1] = 0.0f;
		rough0.rgba.write[i * 4 + 2] = 0.0f;
		rough0.rgba.write[i * 4 + 3] = 1.0f;
	}
	GardenBaker::MipPyramid rough_pyr;
	GardenBaker::build_mip_pyramid(rough0, GardenBaker::MIP_FLAG_NONE, 0.0f, rough_pyr);
	REQUIRE(rough_pyr.levels.size() == 3);

	Vector<uint8_t> normals;
	normals.resize(4 * 4 * 4);
	for (int y = 0; y < 4; y++) {
		for (int x = 0; x < 4; x++) {
			const int i = (y * 4 + x) * 4;
			normals.write[i + 0] = ((x + y) & 1) ? 255 : 0;
			normals.write[i + 1] = 128;
			normals.write[i + 2] = 128;
			normals.write[i + 3] = 255;
		}
	}
	GardenBaker::apply_toksvig_specular_aa(rough_pyr, normals, 4, 4);
	CHECK(rough_pyr.levels[1].rgba[1] > 0.1f);
	CHECK(rough_pyr.levels[2].rgba[1] > 0.1f);
}

TEST_CASE("[GardenTextureBaker] assemble_pack_mip0 fast-path matches generic path") {
	constexpr int w = 8;
	constexpr int h = 8;
	Vector<uint8_t> rgba;
	rgba.resize(w * h * 4);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const int i = (y * w + x) * 4;
			rgba.write[i + 0] = static_cast<uint8_t>((x * 33 + y * 7) & 255);
			rgba.write[i + 1] = static_cast<uint8_t>((y * 31 + x * 11) & 255);
			rgba.write[i + 2] = static_cast<uint8_t>((255 - x * 25 + y * 5) & 255);
			rgba.write[i + 3] = static_cast<uint8_t>((x == 0 && y == 0) ? 0 : (64 + ((x + y) * 13) % 192));
		}
	}

	const uint32_t modes[3] = {
		GardenBaker::MIP_FLAG_NONE,
		GardenBaker::MIP_FLAG_SRGB,
		GardenBaker::MIP_FLAG_NORMAL,
	};
	for (int m = 0; m < 3; m++) {
		GardenBaker::PackTextureJob fast_job;
		fast_job.out_width = w;
		fast_job.out_height = h;
		fast_job.format = GardenBaker::FORMAT_RGBA8;
		fast_job.mip_flags = modes[m];
		fast_job.channel_sources.push_back(rgba);
		for (int c = 0; c < 4; c++) {
			fast_job.channels[c] = { 0, w, h, GardenBaker::SRC_FMT_RGBA8, c, 0 };
		}

		// Force generic path by using src_idx == 1 for the same pixel data.
		GardenBaker::PackTextureJob generic_job = fast_job;
		generic_job.channel_sources.push_back(rgba);
		for (int c = 0; c < 4; c++) {
			generic_job.channels[c].src_idx = 1;
		}

		GardenBaker::MipLevelRGBAF fast_mip0;
		GardenBaker::MipLevelRGBAF generic_mip0;
		GardenBaker::assemble_pack_mip0(fast_job, fast_mip0);
		GardenBaker::assemble_pack_mip0(generic_job, generic_mip0);
		REQUIRE(fast_mip0.rgba.size() == generic_mip0.rgba.size());
		for (int i = 0; i < fast_mip0.rgba.size(); i++) {
			CHECK(fast_mip0.rgba[i] == doctest::Approx(generic_mip0.rgba[i]).epsilon(1e-6));
		}
	}
}

TEST_CASE("[GardenTextureBaker] RGTC O(1) projection quantization matches exhaustive 8-way palette") {
	auto eval_exhaustive = [](const float p_vals[16], uint32_t p_e0, uint32_t p_e1, uint32_t r_idx[16]) -> float {
		float pal[8];
		pal[0] = static_cast<float>(p_e0);
		pal[1] = static_cast<float>(p_e1);
		for (int i = 1; i <= 6; i++) {
			pal[i + 1] = ((7.0f - static_cast<float>(i)) * pal[0] + static_cast<float>(i) * pal[1]) / 7.0f;
		}
		float sse = 0.0f;
		for (int i = 0; i < 16; i++) {
			float best_d = 1e30f;
			uint32_t best_k = 0u;
			for (uint32_t k = 0u; k < 8u; k++) {
				const float d = p_vals[i] - pal[k];
				if (d * d < best_d) {
					best_d = d * d;
					best_k = k;
				}
			}
			r_idx[i] = best_k;
			sse += best_d;
		}
		return sse;
	};

	auto eval_o1 = [](const float p_vals[16], uint32_t p_e0, uint32_t p_e1, uint32_t r_idx[16]) -> float {
		const float f0 = static_cast<float>(p_e0);
		const float f1 = static_cast<float>(p_e1);
		const float inv_span = 7.0f / (f0 - f1);
		float sse = 0.0f;
		for (int i = 0; i < 16; i++) {
			const float qf = std::max(0.0f, std::min(7.0f, std::ceil((f0 - p_vals[i]) * inv_span - 0.5f)));
			const float p = ((7.0f - qf) * f0 + qf * f1) / 7.0f;
			const float d = p_vals[i] - p;
			sse += d * d;
			const uint32_t q = static_cast<uint32_t>(qf);
			r_idx[i] = (q == 0u) ? 0u : ((q == 7u) ? 1u : (q + 1u));
		}
		return sse;
	};

	const uint32_t pairs[][2] = {
		{ 255u, 0u },
		{ 1u, 0u },
		{ 255u, 254u },
		{ 200u, 50u },
		{ 130u, 120u },
	};
	float test_blocks[3][16];
	for (int i = 0; i < 16; i++) {
		test_blocks[0][i] = static_cast<float>(i * 17); // 0..255 exact boundaries
		test_blocks[1][i] = 45.0f + static_cast<float>(i) * 10.3f; // interior + overshoot
		test_blocks[2][i] = (i & 1) ? 0.0f : 255.0f; // extremes
	}

	for (int b = 0; b < 3; b++) {
		for (int p = 0; p < 5; p++) {
			uint32_t idx_ref[16] = {};
			uint32_t idx_fast[16] = {};
			const float sse_ref = eval_exhaustive(test_blocks[b], pairs[p][0], pairs[p][1], idx_ref);
			const float sse_fast = eval_o1(test_blocks[b], pairs[p][0], pairs[p][1], idx_fast);
			CHECK(sse_fast == doctest::Approx(sse_ref).epsilon(1e-3));
			// Compare reconstructed palette values (handles exact midpoint tie-breaking).
			for (int i = 0; i < 16; i++) {
				const float f0 = static_cast<float>(pairs[p][0]);
				const float f1 = static_cast<float>(pairs[p][1]);
				auto decode_pal = [&](uint32_t k) -> float {
					if (k == 0u) {
						return f0;
					}
					if (k == 1u) {
						return f1;
					}
					return ((7.0f - static_cast<float>(k - 1u)) * f0 + static_cast<float>(k - 1u) * f1) / 7.0f;
				};
				const float err_ref = std::abs(test_blocks[b][i] - decode_pal(idx_ref[i]));
				const float err_fast = std::abs(test_blocks[b][i] - decode_pal(idx_fast[i]));
				CHECK(err_fast == doctest::Approx(err_ref).epsilon(1e-4));
			}
		}
	}
}

TEST_CASE("[GardenTextureBaker] NormalToHeight threshold early-out and generate_mipmaps") {
	GardenBaker::BakerCpuBackend cpu;

	// Build a flat normal map (scale == 0 -> relief_texels == 0) and a sinusoidal normal map.
	Vector<uint8_t> flat_normals;
	Vector<uint8_t> wave_normals;
	flat_normals.resize(16 * 16 * 4);
	wave_normals.resize(16 * 16 * 4);
	const double two_pi = 6.28318530717958647692;
	for (int y = 0; y < 16; y++) {
		for (int x = 0; x < 16; x++) {
			const int i = (y * 16 + x) * 4;
			flat_normals.write[i + 0] = 128;
			flat_normals.write[i + 1] = 128;
			flat_normals.write[i + 2] = 255;
			flat_normals.write[i + 3] = 255;

			const double dx = 0.35 * std::cos(two_pi * x / 16.0);
			const double dy = 0.35 * std::cos(two_pi * y / 16.0);
			const double inv_len = 1.0 / std::sqrt(dx * dx + dy * dy + 1.0);
			wave_normals.write[i + 0] = GardenBaker::quantize_unorm8(static_cast<float>(-dx * inv_len * 0.5 + 0.5));
			wave_normals.write[i + 1] = GardenBaker::quantize_unorm8(static_cast<float>(-dy * inv_len * 0.5 + 0.5));
			wave_normals.write[i + 2] = 255;
			wave_normals.write[i + 3] = 255;
		}
	}

	// 1) min_relief_texels early-out skips BC4 encoding on flat map while keeping metadata.
	Vector<GardenBaker::BakeJob> jobs;
	{
		GardenBaker::BakeJob j;
		j.job_id = 0;
		j.kind = GardenBaker::JOB_NORMAL_TO_HEIGHT;
		j.normal_height.normal_pixels = flat_normals;
		j.normal_height.width = 16;
		j.normal_height.height = 16;
		j.normal_height.max_side = 16;
		j.normal_height.output_format = GardenBaker::FORMAT_BC4;
		j.normal_height.min_relief_texels = 0.25f;
		j.normal_height.generate_mipmaps = true;
		jobs.push_back(j);
	}
	// 2) max_slope_residual early-out skips encoding on noisy non-integrable curl map.
	{
		Vector<uint8_t> curl_normals;
		curl_normals.resize(16 * 16 * 4);
		for (int y = 0; y < 16; y++) {
			for (int x = 0; x < 16; x++) {
				const int i = (y * 16 + x) * 4;
				// Pure rotational (divergence-free) slope field has maximal curl residual.
				const double nx = 0.4 * std::sin(two_pi * y / 16.0);
				const double ny = -0.4 * std::sin(two_pi * x / 16.0);
				curl_normals.write[i + 0] = GardenBaker::quantize_unorm8(static_cast<float>(nx * 0.5 + 0.5));
				curl_normals.write[i + 1] = GardenBaker::quantize_unorm8(static_cast<float>(ny * 0.5 + 0.5));
				curl_normals.write[i + 2] = 255;
				curl_normals.write[i + 3] = 255;
			}
		}
		GardenBaker::BakeJob j;
		j.job_id = 1;
		j.kind = GardenBaker::JOB_NORMAL_TO_HEIGHT;
		j.normal_height.normal_pixels = curl_normals;
		j.normal_height.width = 16;
		j.normal_height.height = 16;
		j.normal_height.max_side = 16;
		j.normal_height.green_down = false;
		j.normal_height.output_format = GardenBaker::FORMAT_BC4;
		j.normal_height.max_slope_residual = 0.5f;
		jobs.push_back(j);
	}
	// 3) generate_mipmaps = true for FORMAT_BC4 produces full 5-mip chain (184 bytes).
	{
		GardenBaker::BakeJob j;
		j.job_id = 2;
		j.kind = GardenBaker::JOB_NORMAL_TO_HEIGHT;
		j.normal_height.normal_pixels = wave_normals;
		j.normal_height.width = 16;
		j.normal_height.height = 16;
		j.normal_height.max_side = 16;
		j.normal_height.green_down = false;
		j.normal_height.output_format = GardenBaker::FORMAT_BC4;
		j.normal_height.max_slope_residual = 0.6f;
		j.normal_height.min_relief_texels = 0.1f;
		j.normal_height.generate_mipmaps = true;
		jobs.push_back(j);
	}
	// 4) generate_mipmaps = true for FORMAT_R16 produces full 5-mip chain (682 bytes).
	{
		GardenBaker::BakeJob j = jobs[2];
		j.job_id = 3;
		j.normal_height.output_format = GardenBaker::FORMAT_R16;
		jobs.push_back(j);
	}

	Vector<GardenBaker::BakeJobResult> results;
	CHECK(cpu.execute_batch(jobs, results) == OK);
	REQUIRE(results.size() == 4);

	CHECK(results[0].data.is_empty());
	CHECK(results[0].mip_count == 0);
	CHECK(results[0].width == 16);
	CHECK(results[0].height == 16);
	CHECK(results[0].scale == doctest::Approx(0.0f).epsilon(1e-4));

	CHECK(results[1].data.is_empty());
	CHECK(results[1].mip_count == 0);
	CHECK(results[1].slope_residual > 0.5f);

	CHECK(results[2].mip_count == 5);
	CHECK(results[2].data.size() == (16 + 4 + 1 + 1 + 1) * 8);
	CHECK(results[2].scale > 0.01f);

	CHECK(results[3].mip_count == 5);
	CHECK(results[3].data.size() == (256 + 64 + 16 + 4 + 1) * 2);

	// Verify Dictionary spec API forwards the new optional keys.
	GardenTextureBaker baker;
	const int64_t bid = baker.begin_batch();
	Dictionary spec;
	spec["normal_pixels"] = flat_normals;
	spec["width"] = 16;
	spec["height"] = 16;
	spec["max_side"] = 16;
	spec["output_format"] = GardenTextureBaker::FORMAT_BC4;
	spec["min_relief_texels"] = 0.25f;
	spec["generate_mipmaps"] = true;
	CHECK(baker.enqueue_normal_to_height(bid, spec) == 0);
	CHECK(baker.submit_batch(bid) == OK);
	const Array out = baker.wait_batch(bid);
	REQUIRE(out.size() == 1);
	const Dictionary res0 = out[0];
	const PackedByteArray d0 = res0["data"];
	CHECK(d0.is_empty());
	CHECK(int(res0["mip_count"]) == 0);
}

TEST_CASE("[GardenTextureBaker] Multi-job wave batching, GPU alpha-weighted parity, and concurrent mixed batches") {
	// Helper to build a patterned RGBA8 image with alpha-transparent regions for alpha-weighted testing.
	auto make_rgba_pattern = [](int p_w, int p_h, bool p_with_transparent_holes) -> Vector<uint8_t> {
		Vector<uint8_t> buf;
		buf.resize(p_w * p_h * 4);
		for (int y = 0; y < p_h; y++) {
			for (int x = 0; x < p_w; x++) {
				const int i = (y * p_w + x) * 4;
				const bool hole = p_with_transparent_holes && ((x & 1) == 0 && (y & 1) == 0);
				if (hole) {
					buf.write[i + 0] = 0;
					buf.write[i + 1] = 0;
					buf.write[i + 2] = 0;
					buf.write[i + 3] = 0;
				} else {
					buf.write[i + 0] = static_cast<uint8_t>(180 + ((x * 7) % 70));
					buf.write[i + 1] = static_cast<uint8_t>(40 + ((y * 9) % 80));
					buf.write[i + 2] = static_cast<uint8_t>(30 + (((x + y) * 5) % 60));
					buf.write[i + 3] = 255;
				}
			}
		}
		return buf;
	};

	auto make_pack_job = [&](int32_t p_id, int p_w, int p_h, GardenBaker::BakeFormat p_fmt, uint32_t p_flags, float p_rdo, bool p_holes) {
		GardenBaker::BakeJob j;
		j.job_id = p_id;
		j.kind = GardenBaker::JOB_PACK_TEXTURE;
		j.pack.out_width = p_w;
		j.pack.out_height = p_h;
		j.pack.format = p_fmt;
		j.pack.mip_flags = p_flags;
		j.pack.rdo_lambda = p_rdo;
		j.pack.channel_sources.push_back(make_rgba_pattern(p_w, p_h, p_holes));
		for (int c = 0; c < 4; c++) {
			j.pack.channels[c] = { 0, p_w, p_h, GardenBaker::SRC_FMT_RGBA8, c, 0 };
		}
		return j;
	};

	Vector<GardenBaker::BakeJob> wave_jobs;
	wave_jobs.push_back(make_pack_job(0, 16, 16, GardenBaker::FORMAT_BC1, GardenBaker::MIP_FLAG_SRGB, 0.0f, false));
	wave_jobs.push_back(make_pack_job(1, 8, 8, GardenBaker::FORMAT_BC3, GardenBaker::MIP_FLAG_SRGB | GardenBaker::MIP_FLAG_ALPHA_WEIGHTED, 0.0f, true));
	wave_jobs.push_back(make_pack_job(2, 16, 16, GardenBaker::FORMAT_BC4, GardenBaker::MIP_FLAG_NONE, 0.0f, false));
	wave_jobs.push_back(make_pack_job(3, 8, 8, GardenBaker::FORMAT_BC5, GardenBaker::MIP_FLAG_NORMAL, 0.0f, false));
	wave_jobs.push_back(make_pack_job(4, 8, 8, GardenBaker::FORMAT_BC7, GardenBaker::MIP_FLAG_SRGB | GardenBaker::MIP_FLAG_ALPHA_WEIGHTED, 0.0f, true));
	wave_jobs.push_back(make_pack_job(5, 8, 8, GardenBaker::FORMAT_BC7, GardenBaker::MIP_FLAG_SRGB, 0.35f, false));
	{
		GardenBaker::BakeJob lm;
		lm.job_id = 6;
		lm.kind = GardenBaker::JOB_LINEAR_MIPS_TAIL;
		lm.linear_mips.width = 8;
		lm.linear_mips.height = 8;
		lm.linear_mips.mip_count = 4;
		lm.linear_mips.format = GardenBaker::FORMAT_BC1;
		lm.linear_mips.rgba8_mip_chain = make_rgba_pattern(8, 8, false);
		wave_jobs.push_back(lm);
	}
	{
		GardenBaker::BakeJob nh;
		nh.job_id = 7;
		nh.kind = GardenBaker::JOB_NORMAL_TO_HEIGHT;
		nh.normal_height.width = 8;
		nh.normal_height.height = 8;
		nh.normal_height.max_side = 8;
		nh.normal_height.output_format = GardenBaker::FORMAT_BC4;
		nh.normal_height.generate_mipmaps = true;
		nh.normal_height.normal_pixels.resize(8 * 8 * 4);
		for (int i = 0; i < 64; i++) {
			nh.normal_height.normal_pixels.write[i * 4 + 0] = static_cast<uint8_t>(110 + (i % 32));
			nh.normal_height.normal_pixels.write[i * 4 + 1] = 128;
			nh.normal_height.normal_pixels.write[i * 4 + 2] = 255;
			nh.normal_height.normal_pixels.write[i * 4 + 3] = 255;
		}
		wave_jobs.push_back(nh);
	}

	GardenBaker::BakerCpuBackend cpu;
	Vector<GardenBaker::BakeJobResult> cpu_res;
	CHECK(cpu.execute_batch(wave_jobs, cpu_res) == OK);
	REQUIRE(cpu_res.size() == wave_jobs.size());

	// Verify GPU wave batching & parity if Vulkan compute is available on this host.
	GardenBaker::BakerGpuBackend gpu;
	GardenBaker::IBakerBackend *shared_backend = &cpu;
	if (gpu.initialize()) {
		shared_backend = &gpu;
		const uint64_t gpu_jobs_before_1 = gpu.get_gpu_jobs_executed();
		Vector<GardenBaker::BakeJobResult> gpu_res;
		CHECK(gpu.execute_batch(wave_jobs, gpu_res) == OK);
		REQUIRE(gpu_res.size() == cpu_res.size());
		// All 7 GPU-eligible jobs (jobs 0..6, including BC7 + BC7 RDO + BC3 alpha-weighted + BC4) must run on Vulkan.
		CHECK(gpu.get_gpu_jobs_executed() - gpu_jobs_before_1 == 7u);

		for (int i = 0; i < wave_jobs.size(); i++) {
			CHECK(gpu_res[i].job_id == cpu_res[i].job_id);
			CHECK(gpu_res[i].width == cpu_res[i].width);
			CHECK(gpu_res[i].height == cpu_res[i].height);
			CHECK(gpu_res[i].mip_count == cpu_res[i].mip_count);
			CHECK(gpu_res[i].data.size() == cpu_res[i].data.size());
		}

		// Verify GPU MIP_FLAG_ALPHA_WEIGHTED + top-down dilation parity on BC3 mip 0 and mip 1 (job 1).
		uint8_t cpu_bc3_m0[64], gpu_bc3_m0[64];
		GardenBaker::decode_bc3_block(cpu_res[1].data.ptr(), cpu_bc3_m0);
		GardenBaker::decode_bc3_block(gpu_res[1].data.ptr(), gpu_bc3_m0);
		double mse_aw_m0 = 0.0;
		for (int k = 0; k < 64; k++) {
			const double d = static_cast<double>(cpu_bc3_m0[k]) - static_cast<double>(gpu_bc3_m0[k]);
			mse_aw_m0 += d * d;
		}
		mse_aw_m0 /= 64.0;
		CHECK(mse_aw_m0 < 64.0);
		// Transparent pixel (0,0) must have dilated red RGB (>140), not black.
		CHECK(gpu_bc3_m0[0] > 140);

		// Verify GPU RGTC (BC4 job 2) O(1) projection parity against CPU reference.
		uint8_t cpu_bc4[16], gpu_bc4[16];
		GardenBaker::decode_bc4_block(cpu_res[2].data.ptr(), cpu_bc4);
		GardenBaker::decode_bc4_block(gpu_res[2].data.ptr(), gpu_bc4);
		double mse_bc4 = 0.0;
		for (int k = 0; k < 16; k++) {
			const double d = static_cast<double>(cpu_bc4[k]) - static_cast<double>(gpu_bc4[k]);
			mse_bc4 += d * d;
		}
		mse_bc4 /= 16.0;
		CHECK(mse_bc4 < 25.0);

		// Second wave reuses the persistent arena after budget decrease and must also run all 7 jobs on Vulkan.
		gpu.set_vram_budget_mb(256);
		const uint64_t gpu_jobs_before_2 = gpu.get_gpu_jobs_executed();
		Vector<GardenBaker::BakeJobResult> gpu_res2;
		CHECK(gpu.execute_batch(wave_jobs, gpu_res2) == OK);
		REQUIRE(gpu_res2.size() == cpu_res.size());
		CHECK(gpu.get_gpu_jobs_executed() - gpu_jobs_before_2 == 7u);
		CHECK(gpu_res2[4].data == gpu_res[4].data);
	}

#ifdef THREADS_ENABLED
	// Concurrent execute_batch from multiple threads with mixed GPU + JOB_NORMAL_TO_HEIGHT jobs.
	struct WorkerCtx {
		GardenBaker::IBakerBackend *backend = nullptr;
		const Vector<GardenBaker::BakeJob> *jobs = nullptr;
		Vector<GardenBaker::BakeJobResult> results;
		Error status = ERR_UNCONFIGURED;
	};
	constexpr int kThreads = 4;
	WorkerCtx ctxs[kThreads];
	Thread threads[kThreads];
	Thread::Callback worker_fn = [](void *p_ud) {
		WorkerCtx *c = static_cast<WorkerCtx *>(p_ud);
		c->status = c->backend->execute_batch(*c->jobs, c->results);
	};
	for (int t = 0; t < kThreads; t++) {
		ctxs[t].backend = shared_backend;
		ctxs[t].jobs = &wave_jobs;
		threads[t].start(worker_fn, &ctxs[t]);
	}
	for (int t = 0; t < kThreads; t++) {
		threads[t].wait_to_finish();
		CHECK(ctxs[t].status == OK);
		REQUIRE(ctxs[t].results.size() == wave_jobs.size());
		for (int i = 0; i < wave_jobs.size(); i++) {
			CHECK(ctxs[t].results[i].job_id == cpu_res[i].job_id);
			CHECK(ctxs[t].results[i].data.size() == cpu_res[i].data.size());
		}
	}
#else
	(void)shared_backend;
#endif

	gpu.shutdown();
}

} // namespace TestGardenTextureBaker
