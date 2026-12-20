/**************************************************************************/
/*  baker_spec_tint.h                                                     */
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

#include <cstddef>
#include <cstdint>
#include <vector>

namespace GardenBaker {

struct SpecTintPart {
	std::vector<float> uvs; // interleaved u, v
	std::vector<int32_t> tris; // three vertex indices per triangle
	float uv_scale[2] = { 1.0f, 1.0f };
	float uv_offset[2] = { 0.0f, 0.0f };
	bool clamp = false;
	double tint[3] = { 1.0, 1.0, 1.0 };
	int diffuse_group = -1;
	bool has_diffuse_weight = false;
	double diffuse_weight[3] = { 0.0, 0.0, 0.0 };
};

struct SpecTintGuard {
	int non_finite_triangles = 0;
	int whole_tile_parts = 0;
	int spread_triangles = 0;
};

struct SpecTintGroup {
	std::vector<uint8_t> spec; // sRGB-encoded, w * h * 3
	std::vector<float> smoothness; // w * h, R channel / 255
	std::vector<std::vector<double>> diffuse_layers; // one per diffuse group, w * h * 3
	SpecTintGuard guard;
};

// p_ss_rgba is w * h * 4 bytes; float precision must match the C# path bit for bit.
bool bake_spec_tint_group(const uint8_t *p_ss_rgba, int p_w, int p_h, const std::vector<SpecTintPart> &p_parts,
		int p_diffuse_groups, double p_peak, SpecTintGroup &r_out);

std::vector<double> spec_full_layer(const std::vector<float> &p_smoothness, const double p_weight[3]);

} // namespace GardenBaker
