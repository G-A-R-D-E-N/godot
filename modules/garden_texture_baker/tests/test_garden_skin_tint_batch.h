/**************************************************************************/
/*  test_garden_skin_tint_batch.h                                         */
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

#include "core/io/gpak_writer.h"
#include "core/io/image.h"
#include "modules/garden_texture_baker/garden_texture_baker.h"

#include <cmath>

namespace TestGardenSkinTintBatch {

static PackedByteArray make_solid_rgba8(int p_w, int p_h, uint8_t p_r, uint8_t p_g, uint8_t p_b, uint8_t p_a) {
	PackedByteArray out;
	out.resize(p_w * p_h * 4);
	uint8_t *ptr = out.ptrw();
	for (int i = 0; i < p_w * p_h; i++) {
		ptr[i * 4 + 0] = p_r;
		ptr[i * 4 + 1] = p_g;
		ptr[i * 4 + 2] = p_b;
		ptr[i * 4 + 3] = p_a;
	}
	return out;
}

TEST_CASE("[GardenTextureBaker] bake_skin_tint_batch_to_gpak matches skin softlight, hair tint, face layers, and palette LUT math") {
	GardenTextureBaker baker;

	const PackedByteArray base_mid = make_solid_rgba8(4, 4, 128, 128, 128, 255);
	const PackedByteArray mask_full = make_solid_rgba8(4, 4, 255, 0, 0, 255);

	// 1) Skin softlight tint + AlphaBlend face tint layer
	Dictionary skin_spec;
	skin_spec["mode"] = "skin";
	skin_spec["source_rgba8"] = base_mid;
	skin_spec["source_width"] = 4;
	skin_spec["source_height"] = 4;
	PackedFloat32Array skin_tint;
	skin_tint.push_back(0.8f);
	skin_tint.push_back(0.6f);
	skin_tint.push_back(0.4f);
	skin_tint.push_back(1.0f);
	skin_spec["tint"] = skin_tint;
	Array layers;
	Dictionary layer;
	layer["mask_rgba8"] = mask_full;
	layer["mask_width"] = 4;
	layer["mask_height"] = 4;
	layer["r"] = 1.0f;
	layer["g"] = 0.0f;
	layer["b"] = 0.0f;
	layer["opacity"] = 0.5f;
	layer["blend_op"] = 0;
	layers.push_back(layer);
	skin_spec["layers"] = layers;
	skin_spec["return_rgba8"] = true;

	// 2) Hair tint: 2 * d * t clamped
	Dictionary hair_spec;
	hair_spec["mode"] = "hair";
	hair_spec["source_rgba8"] = base_mid;
	hair_spec["source_width"] = 4;
	hair_spec["source_height"] = 4;
	PackedFloat32Array hair_tint;
	hair_tint.push_back(0.5f);
	hair_tint.push_back(0.25f);
	hair_tint.push_back(1.0f);
	hair_tint.push_back(1.0f);
	hair_spec["tint"] = hair_tint;
	hair_spec["return_rgba8"] = true;

	// 3) Palette LUT row lookup (2x2 palette)
	PackedByteArray pal_rgba;
	pal_rgba.resize(2 * 2 * 4);
	uint8_t *p = pal_rgba.ptrw();
	// Row 0: (10,20,30) -> (210,220,230)
	p[0] = 10; p[1] = 20; p[2] = 30; p[3] = 255;
	p[4] = 210; p[5] = 220; p[6] = 230; p[7] = 255;
	// Row 1: (50,60,70) -> (150,160,170)
	p[8] = 50; p[9] = 60; p[10] = 70; p[11] = 255;
	p[12] = 150; p[13] = 160; p[14] = 170; p[15] = 255;

	Dictionary pal_spec;
	pal_spec["mode"] = "palette";
	pal_spec["source_rgba8"] = make_solid_rgba8(4, 4, 0, 0, 0, 200);
	pal_spec["source_width"] = 4;
	pal_spec["source_height"] = 4;
	pal_spec["palette_rgba8"] = pal_rgba;
	pal_spec["palette_width"] = 2;
	pal_spec["palette_height"] = 2;
	pal_spec["palette_row"] = 0.0;
	pal_spec["return_rgba8"] = true;

	// 4) Full STEX encode path (no writer -> returns stex_bytes)
	Dictionary stex_spec;
	stex_spec["mode"] = "skin";
	stex_spec["source_rgba8"] = base_mid;
	stex_spec["source_width"] = 4;
	stex_spec["source_height"] = 4;
	stex_spec["tint"] = skin_tint;
	stex_spec["srgb"] = true;

	Array specs;
	specs.push_back(skin_spec);
	specs.push_back(hair_spec);
	specs.push_back(pal_spec);
	specs.push_back(stex_spec);

	const Array results = baker.bake_skin_tint_batch_to_gpak(specs);
	REQUIRE(results.size() == 4);

	// Check skin + layer
	const Dictionary r0 = results[0];
	CHECK(bool(r0["ok"]));
	const PackedByteArray skin_out = r0["rgba8"];
	REQUIRE(skin_out.size() == 64);
	// SoftLight(128/255, 0.8, 1.0) -> ~0.625 -> byte 159, then AlphaBlend with 1.0 @ 0.5 -> ~207
	CHECK(skin_out[0] >= 205);
	CHECK(skin_out[0] <= 209);
	CHECK(skin_out[3] == 255);

	// Check hair tint: d=128/255 (~0.502), t=(0.5, 0.25, 1.0) => (128, 64, 255)
	const Dictionary r1 = results[1];
	CHECK(bool(r1["ok"]));
	const PackedByteArray hair_out = r1["rgba8"];
	REQUIRE(hair_out.size() == 64);
	CHECK(hair_out[0] == 128);
	CHECK(hair_out[1] == 64);
	CHECK(hair_out[2] == 255);
	CHECK(hair_out[3] == 255);

	// Check palette lookup at g=0, row=0 -> pixel (0,0) = (10,20,30) preserving alpha 200
	const Dictionary r2 = results[2];
	CHECK(bool(r2["ok"]));
	const PackedByteArray pal_out = r2["rgba8"];
	REQUIRE(pal_out.size() == 64);
	CHECK(pal_out[0] == 10);
	CHECK(pal_out[1] == 20);
	CHECK(pal_out[2] == 30);
	CHECK(pal_out[3] == 200);

	// Check STEX encode output
	const Dictionary r3 = results[3];
	CHECK(bool(r3["ok"]));
	CHECK(int(r3["godot_format"]) == Image::FORMAT_DXT1);
	const PackedByteArray stex_bytes = r3["stex_bytes"];
	CHECK(stex_bytes.size() > 16);
}

TEST_CASE("[GardenTextureBaker] bake_skin_tint_batch_to_gpak rejects missing face mask and unsupported GSTF formats") {
	GardenTextureBaker baker;
	const PackedByteArray base_mid = make_solid_rgba8(4, 4, 128, 128, 128, 255);

	// 1) Missing face mask must fail the item instead of silently skipping
	Dictionary bad_mask_spec;
	bad_mask_spec["mode"] = "skin";
	bad_mask_spec["source_rgba8"] = base_mid;
	bad_mask_spec["source_width"] = 4;
	bad_mask_spec["source_height"] = 4;
	Array bad_layers;
	Dictionary bad_layer;
	bad_layer["opacity"] = 0.75f;
	bad_layers.push_back(bad_layer);
	bad_mask_spec["layers"] = bad_layers;
	bad_mask_spec["return_rgba8"] = true;

	// 2) R16 / R32F must be rejected on GSTF path instead of mapping to DXT5
	Dictionary r16_spec;
	r16_spec["mode"] = "skin";
	r16_spec["source_rgba8"] = base_mid;
	r16_spec["source_width"] = 4;
	r16_spec["source_height"] = 4;
	r16_spec["format"] = GardenTextureBaker::FORMAT_R16;

	Dictionary r32f_spec;
	r32f_spec["mode"] = "skin";
	r32f_spec["source_rgba8"] = base_mid;
	r32f_spec["source_width"] = 4;
	r32f_spec["source_height"] = 4;
	r32f_spec["format"] = GardenTextureBaker::FORMAT_R32F;

	Array specs;
	specs.push_back(bad_mask_spec);
	specs.push_back(r16_spec);
	specs.push_back(r32f_spec);

	const Array results = baker.bake_skin_tint_batch_to_gpak(specs);
	REQUIRE(results.size() == 3);

	const Dictionary r0 = results[0];
	CHECK_FALSE(bool(r0["ok"]));
	CHECK_FALSE(String(r0["error"]).is_empty());

	const Dictionary r1 = results[1];
	CHECK_FALSE(bool(r1["ok"]));
	CHECK_FALSE(String(r1["error"]).is_empty());

	const Dictionary r2 = results[2];
	CHECK_FALSE(bool(r2["ok"]));
	CHECK_FALSE(String(r2["error"]).is_empty());
}

} // namespace TestGardenSkinTintBatch
