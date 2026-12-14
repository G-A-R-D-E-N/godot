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

#include "tests/test_macros.h"

#include "modules/garden_texture_baker/baker_cpu_backend.h"
#include "modules/garden_texture_baker/baker_cpu_bc.h"
#include "modules/garden_texture_baker/baker_cpu_bc_internal.h"
#include "modules/garden_texture_baker/baker_cpu_fft.h"
#include "modules/garden_texture_baker/baker_cpu_mip.h"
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

} // namespace TestGardenTextureBaker
