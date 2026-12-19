/**************************************************************************/
/*  baker_gi_emission.cpp                                                 */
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

#include "garden_texture_baker.h"

#include <algorithm>

#include "baker_gi_tone.h"

Dictionary GardenTextureBaker::tone_from_rgba8(
		const PackedByteArray &p_rgba,
		int p_width,
		int p_height,
		float p_alpha_threshold,
		int p_max_size,
		bool p_alpha_weighted,
		bool p_linear) {
	Dictionary out;
	GardenBaker::ToneRequest request;
	request.rgba8 = p_rgba.ptr();
	request.rgba8_size = p_rgba.size();
	request.width = p_width;
	request.height = p_height;
	request.alpha_threshold = p_alpha_threshold;
	request.max_size = p_max_size;
	request.alpha_weighted = p_alpha_weighted;
	request.linear = p_linear;
	GardenBaker::ToneDownsample tone;
	if (!GardenBaker::tone_from_rgba8(request, tone)) {
		return out;
	}
	PackedFloat32Array colour;
	colour.resize(int(tone.colour.size()));
	std::copy(tone.colour.begin(), tone.colour.end(), colour.ptrw());
	PackedFloat32Array coverage;
	coverage.resize(int(tone.coverage.size()));
	std::copy(tone.coverage.begin(), tone.coverage.end(), coverage.ptrw());
	out["width"] = tone.width;
	out["height"] = tone.height;
	out["colour"] = colour;
	out["coverage"] = coverage;
	return out;
}

PackedByteArray GardenTextureBaker::tone_opacity_remap_rgba8(const PackedByteArray &p_rgba, float p_low, float p_high) {
	PackedByteArray out = p_rgba;
	GardenBaker::tone_opacity_remap_rgba8(out.ptrw(), out.size(), p_low, p_high);
	return out;
}
