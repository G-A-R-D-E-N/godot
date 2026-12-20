/**************************************************************************/
/*  baker_gi_emission.h                                                   */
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

namespace GardenBaker {

// Mean linear RGB over an RGBA8 mask, and the same mean weighted by alpha.
// r_moments[0..2] = mean linear colour, r_moments[3..5] = mean of colour * alpha.
// Returns false when the size is not positive or the buffer holds fewer than width * height * 4 bytes.
bool emission_whole_moments(const uint8_t *p_rgba8, int64_t p_rgba8_size, int p_width, int p_height, double r_moments[6]);

// Area-weighted bilinear sampling of the mask over the UV triangles of one surface, same moment layout as emission_whole_moments.
// p_positions / p_uvs are flat xyz / uv float arrays with their float counts; UVs are scaled then offset before sampling.
// Returns false for an unusable mask, or when no triangle has a finite positive area.
bool emission_surface_moments(const uint8_t *p_rgba8, int64_t p_rgba8_size, int p_width, int p_height,
		const float *p_positions, int64_t p_position_floats, const float *p_uvs, int64_t p_uv_floats,
		const int32_t *p_indices, int64_t p_index_count,
		double p_scale_u, double p_scale_v, double p_offset_u, double p_offset_v, double r_moments[6]);

} // namespace GardenBaker
