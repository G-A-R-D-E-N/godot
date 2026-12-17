/**************************************************************************/
/*  baker_impostor_trace.h                                                */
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

#include "baker_proxy_surface.h"

#include <cstdint>

namespace GardenBaker {

// Invariant: a framed view spans -1..1 scaled by radius, else -half..half; jitter holds width*height*n*n (s, t) pairs in row order.
struct ImpostorView {
	GardenScenery::Vec centre, right, up, toward;
	double half_u{ 0 };
	double half_v{ 0 };
	double radius{ 0 };
	double reach{ 0 };
	const double *jitter{ nullptr };
	int32_t owner{ -1 };
	int32_t x{ 0 };
	int32_t y{ 0 };
	int32_t width{ 0 };
	int32_t height{ 0 };
};

// Invariant: views lie inside size*size; plane_points and plane_normals hold 3 doubles per plane.
struct ImpostorJob {
	const ImpostorView *views{ nullptr };
	const double *plane_points{ nullptr };
	const double *plane_normals{ nullptr };
	int32_t view_count{ 0 };
	int32_t plane_count{ 0 };
	int32_t size{ 0 };
	int32_t rays_per_axis{ 0 };
	bool framed{ false };
};

// Constraint: the caller allocates size*size*4 floats for each map.
struct ImpostorPixels {
	float *albedo{ nullptr };
	float *normal{ nullptr };
	float *smooth_spec{ nullptr };
	int64_t rays{ 0 };
	int64_t hits{ 0 };
	int64_t decal_hits{ 0 };
};

// Invariant: reentrant, so callers may bake many atlases in parallel over one source.
void bake_impostor(const GardenScenery::ProxySource &source, const ImpostorJob &job, ImpostorPixels &out);

} // namespace GardenBaker
