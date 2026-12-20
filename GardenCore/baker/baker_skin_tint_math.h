/**************************************************************************/
/*  baker_skin_tint_math.h                                                */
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

#include "core/string/ustring.h"
#include "core/variant/variant.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace GardenBaker {

struct DecodedRgbaImage {
	bool ok = false;
	String error;
	int width = 0;
	int height = 0;
	bool has_alpha = false;
	bool is_mono_white = false;
	std::vector<uint8_t> rgba8;
};

struct FaceLayerSpec {
	String mask_path; // label only, never opened
	PackedByteArray mask_dds_bytes;
	PackedByteArray mask_rgba8;
	int mask_width = 0;
	int mask_height = 0;
	String mask_name;
	float r = 1.0f;
	float g = 1.0f;
	float b = 1.0f;
	float opacity = 0.0f;
	uint32_t blend_op = 0;
	bool use_texture_color = false;
	bool alpha_mask = false;
};

bool scan_has_transparent_pixels(const uint8_t *p_rgba, size_t p_bytes);
bool scan_is_monochrome_white_mask(const uint8_t *p_rgba, size_t p_bytes);
void build_rgb_luts(const float p_tint[4], bool p_hair, bool p_multiply, uint8_t r_luts[3][256]);
void apply_rgb_luts_inplace(uint8_t *p_rgba, size_t p_bytes, const uint8_t p_luts[3][256]);
void apply_palette_row_inplace(uint8_t *p_rgba, size_t p_bytes, const DecodedRgbaImage &p_pal, double p_row);
void composite_face_layer_inplace(
		uint8_t *p_rgba,
		int p_w,
		int p_h,
		const DecodedRgbaImage &p_mask,
		const FaceLayerSpec &p_layer);

} // namespace GardenBaker
