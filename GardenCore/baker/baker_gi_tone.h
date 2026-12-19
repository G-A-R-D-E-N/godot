/**************************************************************************/
/*  baker_gi_tone.h                                                       */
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

#include <cstdint>
#include <vector>

namespace GardenBaker {

// Grid downsample of an RGBA8 image, as C# HlodToneTexture.FromRgba8 (HlodTone.cs).
struct ToneDownsample {
	int width = 0;
	int height = 0;
	std::vector<float> colour; // RGB per texel, linear when p_linear, else sRGB table.
	std::vector<float> coverage;
};

// Inputs for tone_from_rgba8. rgba8 must hold width * height * 4 bytes.
struct ToneRequest {
	const uint8_t *rgba8 = nullptr;
	int64_t rgba8_size = 0;
	int width = 0;
	int height = 0;
	float alpha_threshold = 0.0f;
	int max_size = 0;
	bool alpha_weighted = false;
	bool linear = false;
};

// Returns false when the size or buffer does not match.
bool tone_from_rgba8(const ToneRequest &p_request, ToneDownsample &r_out);

// In-place remap of RGB and alpha, as C# GiAlbedo.Opacity.
void tone_opacity_remap_rgba8(uint8_t *p_rgba8, int64_t p_rgba8_size, float p_low, float p_high);

} // namespace GardenBaker
