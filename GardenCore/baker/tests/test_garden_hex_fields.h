/**************************************************************************/
/*  test_garden_hex_fields.h                                              */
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

#include "GardenCore/baker/baker_hex_fft.h"
#include "GardenCore/baker/baker_hex_fields.h"

#include <cmath>
#include <cstdint>
#include <vector>

namespace TestGardenHexFields {

static std::vector<uint8_t> make_noise_px(int p_w, int p_h, int p_bpp, uint32_t p_seed) {
	std::vector<uint8_t> px(static_cast<size_t>(p_w) * p_h * p_bpp, 255);
	uint32_t s = p_seed;
	for (int i = 0; i < p_w * p_h; i++) {
		for (int c = 0; c < p_bpp; c++) {
			s = s * 1664525u + 1013904223u;
			px[static_cast<size_t>(i) * p_bpp + c] = static_cast<uint8_t>(64 + ((s >> 16) % 128));
		}
	}
	return px;
}

TEST_CASE("[GardenHexFields] hex_fft2 forward then inverse reproduces the input") {
	const int w = 8;
	const int h = 4;
	std::vector<double> re(w * h);
	std::vector<double> im(w * h, 0.0);
	for (int i = 0; i < w * h; i++) {
		re[i] = std::sin(0.37 * i) + 0.25 * (i % 5);
	}
	const std::vector<double> original = re;

	REQUIRE(GardenBaker::hex_fft2(re.data(), im.data(), w, h, false) == OK);
	REQUIRE(GardenBaker::hex_fft2(re.data(), im.data(), w, h, true) == OK);
	for (int i = 0; i < w * h; i++) {
		CHECK(std::fabs(re[i] - original[i]) < 1e-12);
		CHECK(std::fabs(im[i]) < 1e-12);
	}
}

TEST_CASE("[GardenHexFields] hex_fft2 of a unit impulse is flat") {
	const int w = 16;
	const int h = 8;
	std::vector<double> re(w * h, 0.0);
	std::vector<double> im(w * h, 0.0);
	re[0] = 1.0;

	REQUIRE(GardenBaker::hex_fft2(re.data(), im.data(), w, h, false) == OK);
	for (int i = 0; i < w * h; i++) {
		CHECK(std::fabs(re[i] - 1.0) < 1e-12);
		CHECK(std::fabs(im[i]) < 1e-12);
	}
}

TEST_CASE("[GardenHexFields] hex_fft2 rejects non-power-of-two sides and null buffers") {
	std::vector<double> re(6 * 4, 0.0);
	std::vector<double> im(6 * 4, 0.0);
	CHECK(GardenBaker::hex_fft2(re.data(), im.data(), 6, 4, false) != OK);
	CHECK(GardenBaker::hex_fft2(re.data(), im.data(), 4, 6, false) != OK);
	CHECK(GardenBaker::hex_fft2(nullptr, im.data(), 4, 4, false) != OK);
}

TEST_CASE("[GardenHexFields] hex field builders reject bad sizes, zero max side and short buffers") {
	const std::vector<uint8_t> px = make_noise_px(8, 8, 4, 7u);
	GardenBaker::HexField out;

	CHECK(GardenBaker::hex_slope_field(px, 6, 8, 4, 8, out) != OK);
	CHECK(GardenBaker::hex_albedo_field(px, 8, 6, 4, 8, out) != OK);
	CHECK(GardenBaker::hex_slope_field(px, 8, 8, 4, 0, out) != OK);
	CHECK(GardenBaker::hex_slope_field(px, 8, 8, 1, 8, out) != OK);
	CHECK(GardenBaker::hex_albedo_field(px, 8, 8, 2, 8, out) != OK);

	const std::vector<uint8_t> short_px(8 * 8 * 4 - 1, 128);
	CHECK(GardenBaker::hex_slope_field(short_px, 8, 8, 4, 8, out) != OK);
}

TEST_CASE("[GardenHexFields] shrink rejects a factor that does not divide the side") {
	const std::vector<uint8_t> px = make_noise_px(64, 64, 4, 3u);
	GardenBaker::HexField out;

	CHECK(GardenBaker::hex_slope_field(px, 64, 64, 4, 6, out) == ERR_INVALID_PARAMETER);
	CHECK(GardenBaker::hex_albedo_field(px, 64, 64, 4, 6, out) == ERR_INVALID_PARAMETER);
	CHECK(GardenBaker::hex_normal_field(px, 64, 64, 4, 6, GardenBaker::HexOptions(), out) == ERR_INVALID_PARAMETER);
}

TEST_CASE("[GardenHexFields] uniform slope and albedo input is flat with no channels") {
	const std::vector<uint8_t> px(16 * 16 * 4, 128);
	GardenBaker::HexField slope;
	GardenBaker::HexField albedo;

	REQUIRE(GardenBaker::hex_slope_field(px, 16, 16, 4, 16, slope) == OK);
	REQUIRE(GardenBaker::hex_albedo_field(px, 16, 16, 4, 16, albedo) == OK);
	CHECK(slope.flat);
	CHECK(albedo.flat);
	CHECK(slope.channels.empty());
	CHECK(albedo.channels.empty());
}

TEST_CASE("[GardenHexFields] slope field shrinks to the max side and normalises channel zero") {
	const std::vector<uint8_t> px = make_noise_px(32, 32, 4, 12345u);
	GardenBaker::HexField out;

	REQUIRE(GardenBaker::hex_slope_field(px, 32, 32, 4, 8, out) == OK);
	REQUIRE(!out.flat);
	REQUIRE(out.channels.size() == 2);
	for (const GardenBaker::HexChannel &ch : out.channels) {
		CHECK(ch.width == 8);
		CHECK(ch.height == 8);
		CHECK(ch.r.size() == 8 * 8);
		CHECK(std::fabs(ch.r[0] - 1.0) < 1e-12);
	}
	CHECK(out.seam >= 0.0);
	CHECK(out.density >= 0.0);
	CHECK(out.density <= 1.0);
}

TEST_CASE("[GardenHexFields] albedo field on noise gives two channels and a bounded density") {
	const std::vector<uint8_t> px = make_noise_px(16, 16, 3, 99u);
	GardenBaker::HexField out;

	REQUIRE(GardenBaker::hex_albedo_field(px, 16, 16, 3, 16, out) == OK);
	REQUIRE(!out.flat);
	CHECK(out.channels.size() == 2);
	CHECK(out.density >= 0.0);
	CHECK(out.density <= 1.0);
}

TEST_CASE("[GardenHexFields] normal field skips joint measurement when slab grids are off") {
	const std::vector<uint8_t> px = make_noise_px(16, 16, 4, 2024u);
	GardenBaker::HexOptions opts;
	opts.slab_grids = false;
	GardenBaker::HexField out;

	REQUIRE(GardenBaker::hex_normal_field(px, 16, 16, 4, 16, opts, out) == OK);
	CHECK(out.grid.kind == 0);
}

TEST_CASE("[GardenHexFields] HexChannel::at returns grid values at lattice points and wraps") {
	GardenBaker::HexChannel ch;
	ch.width = 4;
	ch.height = 4;
	ch.r.resize(16);
	double *rw = ch.r.ptrw();
	for (int i = 0; i < 16; i++) {
		rw[i] = static_cast<double>(i);
	}

	CHECK(std::fabs(ch.at(0.0, 0.0) - 0.0) < 1e-12);
	CHECK(std::fabs(ch.at(0.25, 0.0) - 1.0) < 1e-12);
	CHECK(std::fabs(ch.at(0.0, 0.25) - 4.0) < 1e-12);
	CHECK(std::fabs(ch.at(1.0, 1.0) - ch.at(0.0, 0.0)) < 1e-12);
}

} // namespace TestGardenHexFields
