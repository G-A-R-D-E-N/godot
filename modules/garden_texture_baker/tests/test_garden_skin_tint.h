/**************************************************************************/
/*  test_garden_skin_tint.h                                               */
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

#include "modules/garden_texture_baker/baker_skin_tint.h"

#include <initializer_list>

namespace TestGardenSkinTint {

static PackedByteArray bytes(std::initializer_list<uint8_t> p_values) {
	PackedByteArray out;
	for (uint8_t v : p_values) {
		out.push_back(v);
	}
	return out;
}

static Dictionary make_spec(const PackedByteArray &p_pixels, const PackedByteArray &p_mask, int p_mask_width, int p_mask_height, float p_tint, float p_opacity) {
	Dictionary d;
	d["pixels"] = p_pixels;
	d["mask"] = p_mask;
	d["width"] = p_pixels.size() / 4;
	d["height"] = 1;
	d["mask_width"] = p_mask_width;
	d["mask_height"] = p_mask_height;
	d["r"] = p_tint;
	d["g"] = p_tint;
	d["b"] = p_tint;
	d["opacity"] = p_opacity;
	d["blend_op"] = 0;
	d["use_texture_color"] = false;
	d["alpha_mask"] = false;
	d["mask_has_alpha"] = false;
	return d;
}

TEST_CASE("[GardenTextureBaker] Skin tint layer with zero mask weight leaves pixels unchanged") {
	const PackedByteArray pixels = bytes({ 10, 20, 30, 255, 40, 50, 60, 255 });
	const PackedByteArray mask = bytes({ 0, 0, 0, 0, 0, 0, 0, 0 });
	Array specs;
	specs.push_back(make_spec(pixels, mask, 2, 1, 1.0f, 1.0f));
	const Array out = GardenBaker::composite_tint_layers_batch(specs);
	REQUIRE(out.size() == 1);
	const PackedByteArray result = out[0];
	REQUIRE(result.size() == pixels.size());
	for (int i = 0; i < pixels.size(); i++) {
		CHECK(result[i] == pixels[i]);
	}
}

TEST_CASE("[GardenTextureBaker] Skin tint layer rounds half to even") {
	const PackedByteArray pixels = bytes({ 0, 0, 0, 255 });
	const PackedByteArray mask = bytes({ 255, 255, 255, 255 });
	Array specs;
	specs.push_back(make_spec(pixels, mask, 1, 1, 0.5f, 1.0f));
	const Array out = GardenBaker::composite_tint_layers_batch(specs);
	REQUIRE(out.size() == 1);
	const PackedByteArray result = out[0];
	REQUIRE(result.size() == 4);
	CHECK(result[0] == 128);
	CHECK(result[1] == 128);
	CHECK(result[2] == 128);
	CHECK(result[3] == 255);
}

TEST_CASE("[GardenTextureBaker] Skin tint layer samples a smaller mask for every texel") {
	const PackedByteArray pixels = bytes({ 200, 200, 200, 255, 200, 200, 200, 255 });
	const PackedByteArray mask = bytes({ 255, 255, 255, 255 });
	Array specs;
	specs.push_back(make_spec(pixels, mask, 1, 1, 0.0f, 1.0f));
	const Array out = GardenBaker::composite_tint_layers_batch(specs);
	REQUIRE(out.size() == 1);
	const PackedByteArray result = out[0];
	REQUIRE(result.size() == 8);
	for (int i = 0; i < 8; i += 4) {
		CHECK(result[i] == 0);
		CHECK(result[i + 1] == 0);
		CHECK(result[i + 2] == 0);
		CHECK(result[i + 3] == 255);
	}
}

TEST_CASE("[GardenTextureBaker] Skin tint LUTs map each colour channel and keep alpha") {
	PackedByteArray luts;
	luts.resize(768);
	for (int i = 0; i < 768; i++) {
		luts.write[i] = static_cast<uint8_t>(i % 256 + i / 256 + 1);
	}
	const PackedByteArray result = GardenBaker::apply_rgb_luts(bytes({ 10, 20, 30, 40 }), luts);
	REQUIRE(result.size() == 4);
	CHECK(result[0] == 11);
	CHECK(result[1] == 22);
	CHECK(result[2] == 33);
	CHECK(result[3] == 40);
	CHECK(GardenBaker::apply_rgb_luts(bytes({ 10, 20, 30, 40 }), bytes({ 0 })).is_empty());
}

} // namespace TestGardenSkinTint
