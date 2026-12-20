/**************************************************************************/
/*  test_garden_gi_emission.h                                             */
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

#include "GardenCore/baker/baker_gi_emission.h"
#include "GardenCore/baker/baker_nif_gi_emission.h"

#include <vector>

namespace TestGardenGiEmission {

TEST_CASE("[GardenTextureBaker] Emission whole moments average linear colour and alpha-weighted colour") {
	const std::vector<uint8_t> rgba = { 255, 0, 0, 255, 0, 0, 0, 0 };
	double moments[6] = {};
	CHECK(GardenBaker::emission_whole_moments(rgba.data(), int64_t(rgba.size()), 2, 1, moments));
	CHECK(moments[0] == doctest::Approx(0.5));
	CHECK(moments[1] == doctest::Approx(0.0));
	CHECK(moments[2] == doctest::Approx(0.0));
	CHECK(moments[3] == doctest::Approx(0.5));
	CHECK(moments[4] == doctest::Approx(0.0));
	CHECK(moments[5] == doctest::Approx(0.0));
}

TEST_CASE("[GardenTextureBaker] Emission whole moments reject null, empty and short buffers") {
	const std::vector<uint8_t> rgba = { 255, 0, 0, 255, 0, 0, 0, 0 };
	double moments[6] = {};
	CHECK_FALSE(GardenBaker::emission_whole_moments(nullptr, 8, 2, 1, moments));
	CHECK_FALSE(GardenBaker::emission_whole_moments(rgba.data(), 0, 2, 1, moments));
	CHECK_FALSE(GardenBaker::emission_whole_moments(rgba.data(), 7, 2, 1, moments));
	CHECK_FALSE(GardenBaker::emission_whole_moments(rgba.data(), 8, 0, 1, moments));
}

TEST_CASE("[GardenTextureBaker] Emission surface moments weight a uniform mask by alpha and reject a zero-area surface") {
	const std::vector<uint8_t> rgba = { 255, 255, 255, 128, 255, 255, 255, 128 };
	const float positions[9] = { 0, 0, 0, 1, 0, 0, 0, 1, 0 };
	const float uvs[6] = { 0, 0, 1, 0, 0, 1 };
	const int32_t indices[3] = { 0, 1, 2 };
	double moments[6] = {};
	CHECK(GardenBaker::emission_surface_moments(rgba.data(), int64_t(rgba.size()), 2, 1, positions, 9, uvs, 6, indices, 3, 1.0, 1.0, 0.0, 0.0, moments));
	CHECK(moments[0] == doctest::Approx(1.0));
	CHECK(moments[3] == doctest::Approx(128.0 / 255.0));
	const float flat[9] = { 0, 0, 0, 1, 0, 0, 2, 0, 0 };
	CHECK_FALSE(GardenBaker::emission_surface_moments(rgba.data(), int64_t(rgba.size()), 2, 1, flat, 9, uvs, 6, indices, 3, 1.0, 1.0, 0.0, 0.0, moments));
}

TEST_CASE("[GardenTextureBaker] Surface GI emission applies tint and luminance range to the measured moments") {
	GardenBaker::GiEmissionHint hint;
	hint.present = true;
	hint.width = 2;
	hint.height = 1;
	hint.rgba8.resize(8);
	hint.rgba8.fill(255);
	hint.tint_linear = Vector3(0.5, 1, 2);
	hint.range_low = 0.0f;
	hint.range_high = 100.0f;
	PackedVector3Array verts;
	verts.push_back(Vector3(0, 0, 0));
	verts.push_back(Vector3(1, 0, 0));
	verts.push_back(Vector3(0, 1, 0));
	PackedVector2Array uvs;
	uvs.push_back(Vector2(0, 0));
	uvs.push_back(Vector2(1, 0));
	uvs.push_back(Vector2(0, 1));
	PackedInt32Array tris;
	tris.push_back(0);
	tris.push_back(1);
	tris.push_back(2);
	Vector3 radiance;
	CHECK(GardenBaker::compute_surface_gi_emission(hint, verts, tris, uvs, radiance));
	CHECK(radiance.x == doctest::Approx(50.0));
	CHECK(radiance.y == doctest::Approx(100.0));
	CHECK(radiance.z == doctest::Approx(200.0));
	CHECK_FALSE(GardenBaker::compute_surface_gi_emission(hint, verts, PackedInt32Array(), uvs, radiance));
}

} // namespace TestGardenGiEmission
