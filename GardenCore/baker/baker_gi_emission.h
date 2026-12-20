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

struct EmissionMask {
	const uint8_t *rgba8 = nullptr;
	int64_t size = 0;
	int width = 0;
	int height = 0;
};

// Flat xyz / uv float arrays with their float counts, and triangle indices with their index count.
struct SurfaceGeometry {
	const float *positions = nullptr;
	int64_t position_floats = 0;
	const float *uvs = nullptr;
	int64_t uv_floats = 0;
	const int32_t *indices = nullptr;
	int64_t index_count = 0;
};

// UVs are scaled then offset before sampling.
struct UvTransform {
	double scale_u = 1.0;
	double scale_v = 1.0;
	double offset_u = 0.0;
	double offset_v = 0.0;
};

// Area-weighted bilinear sampling of the mask over the UV triangles of one surface, same moment layout as emission_whole_moments.
// Returns false for an unusable mask, or when no triangle has a finite positive area.
bool emission_surface_moments(const EmissionMask &p_mask, const SurfaceGeometry &p_geometry, const UvTransform &p_uv, double r_moments[6]);

} // namespace GardenBaker
