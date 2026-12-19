/**************************************************************************/
/*  test_garden_gi_tone.h                                                 */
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

#include "GardenCore/baker/baker_gi_tone.h"

#include <vector>

namespace TestGardenGiTone {

GardenBaker::ToneRequest make_request(const std::vector<uint8_t> &p_rgba, int p_width, int p_height) {
	GardenBaker::ToneRequest request;
	request.rgba8 = p_rgba.data();
	request.rgba8_size = int64_t(p_rgba.size());
	request.width = p_width;
	request.height = p_height;
	request.max_size = 4;
	return request;
}

TEST_CASE("[GardenTextureBaker] Tone downsample averages a 2x1 image into one texel") {
	const std::vector<uint8_t> rgba = { 255, 255, 255, 255, 0, 0, 0, 0 };
	GardenBaker::ToneDownsample out;
	GardenBaker::ToneRequest request = make_request(rgba, 2, 1);
	request.max_size = 1;
	request.linear = true;
	CHECK(GardenBaker::tone_from_rgba8(request, out));
	REQUIRE(out.width == 1);
	REQUIRE(out.height == 1);
	REQUIRE(out.colour.size() == 3);
	CHECK(out.colour[0] == doctest::Approx(0.5));
	CHECK(out.coverage[0] == doctest::Approx(1.0));
}

TEST_CASE("[GardenTextureBaker] Tone downsample drops texels below the alpha threshold") {
	const std::vector<uint8_t> rgba = { 255, 0, 0, 255, 0, 0, 0, 0 };
	GardenBaker::ToneDownsample out;
	GardenBaker::ToneRequest request = make_request(rgba, 2, 1);
	request.alpha_threshold = 0.5f;
	request.max_size = 1;
	request.linear = true;
	CHECK(GardenBaker::tone_from_rgba8(request, out));
	// Dropped texels still count in the total, so colour is 1 / 2 here.
	CHECK(out.colour[0] == doctest::Approx(0.5));
	CHECK(out.coverage[0] == doctest::Approx(0.5));
}

TEST_CASE("[GardenTextureBaker] Tone downsample rejects null, zero and short buffers") {
	const std::vector<uint8_t> rgba = { 255, 0, 0, 255 };
	GardenBaker::ToneDownsample out;
	GardenBaker::ToneRequest null_request = make_request(rgba, 1, 1);
	null_request.rgba8 = nullptr;
	CHECK_FALSE(GardenBaker::tone_from_rgba8(null_request, out));
	GardenBaker::ToneRequest short_request = make_request(rgba, 1, 1);
	short_request.rgba8_size = 3;
	CHECK_FALSE(GardenBaker::tone_from_rgba8(short_request, out));
	GardenBaker::ToneRequest zero_request = make_request(rgba, 0, 1);
	CHECK_FALSE(GardenBaker::tone_from_rgba8(zero_request, out));
}

TEST_CASE("[GardenTextureBaker] Opacity remap writes alpha into grey and sets alpha to 255") {
	std::vector<uint8_t> rgba = { 10, 20, 30, 0, 10, 20, 30, 255 };
	GardenBaker::tone_opacity_remap_rgba8(rgba.data(), int64_t(rgba.size()), 0.25f, 1.0f);
	// alpha 0 -> 0.25 -> 64 (63.75 rounds up), alpha 255 -> 1.0 -> 255.
	CHECK(rgba[0] == 64);
	CHECK(rgba[1] == 64);
	CHECK(rgba[2] == 64);
	CHECK(rgba[3] == 255);
	CHECK(rgba[4] == 255);
	CHECK(rgba[7] == 255);
}

} // namespace TestGardenGiTone
