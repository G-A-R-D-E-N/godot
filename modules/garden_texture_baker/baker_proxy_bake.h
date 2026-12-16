/**************************************************************************/
/*  baker_proxy_bake.h                                                    */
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

namespace GardenScenery {

constexpr uint32_t BAKE_FROM_OUTSIDE_BIT = 1;
constexpr uint32_t BAKE_COVERAGE_BIT = 2;
constexpr uint32_t BAKE_FAR_VIEW_BIT = 4;

constexpr int PROXY_CHANNELS = 8;

// Invariant: cover_normals is null or holds 3 floats for every index.
struct ProxyMesh {
	const float *positions{ nullptr };
	const float *normals{ nullptr };
	const float *tangents{ nullptr };
	const float *uvs{ nullptr };
	const int32_t *indices{ nullptr };
	const float *cover_normals{ nullptr };
	int32_t vertex_count{ 0 };
	int32_t index_count{ 0 };
};

// Invariant: ao_rays 0 bakes without ambient occlusion.
struct ProxyParams {
	double reach{ 0 };
	double span{ 0 };
	double ao_reach{ 0 };
	double ao_bias{ 0 };
	int32_t size{ 0 };
	int32_t samples_per_axis{ 0 };
	int32_t ao_rays{ 0 };
	uint32_t flags{ 0 };
};

// Constraint: the caller allocates every array; bake_proxy zeroes them and the counters first.
// Invariant: sums is size*size*8, cover size*size*2, emission null or size*size*3, the rest size*size.
struct ProxyOutput {
	double *sums{ nullptr };
	int32_t *hits{ nullptr };
	double *ao_sums{ nullptr };
	int32_t *ao_counts{ nullptr };
	double *cover{ nullptr };
	int32_t *samples{ nullptr };
	double *emission{ nullptr };
	int64_t rays{ 0 };
	int64_t ao_rays{ 0 };
	int64_t decal_hits{ 0 };
	int32_t texels{ 0 };
	int32_t hit_texels{ 0 };
	int32_t ao_invalid{ 0 };
};

// Invariant: reentrant, so callers may bake many proxies in parallel over one source.
void bake_proxy(const ProxySource &source, const ProxyMesh &mesh, const ProxyParams &params, ProxyOutput &out);

} // namespace GardenScenery
