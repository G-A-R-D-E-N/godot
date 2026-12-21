/**************************************************************************/
/*  baker_exterior_occluder.h                                             */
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

#pragma once

#include "core/variant/dictionary.h"

#include <cstdint>
#include <string>
#include <vector>

namespace GardenBaker {

struct OccluderVec3 {
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
};

struct ExteriorOccluderMesh {
	std::vector<OccluderVec3> vertices;
	std::vector<int32_t> indices;
	int triangle_count() const { return int(indices.size() / 3); }
};

constexpr float OCCLUDER_MIN_TRIANGLE_AREA = 0.04f;
constexpr float OCCLUDER_VERTEX_WELD_QUANTUM = 0.02f;
constexpr int OCCLUDER_MAX_TRIANGLES = 4096;
constexpr int OCCLUDER_MAX_VERTICES = 8192;
constexpr int OCCLUDER_MIN_TRIANGLES_TO_EMIT = 4;
constexpr float OCCLUDER_TERRAIN_RELIEF_THRESHOLD = 1.5f;
constexpr float OCCLUDER_TERRAIN_VERTICAL_BIAS = -0.15f;

void occluder_add_terrain_shell(const float *p_heights, int p_cols, int p_rows, float p_cell_size, int p_stride, std::vector<OccluderVec3> &r_corners);
ExteriorOccluderMesh occluder_build(
		const std::vector<OccluderVec3> &p_corners,
		int p_max_triangles = OCCLUDER_MAX_TRIANGLES,
		int p_max_vertices = OCCLUDER_MAX_VERTICES,
		float p_min_triangle_area = OCCLUDER_MIN_TRIANGLE_AREA,
		float p_weld_quantum = OCCLUDER_VERTEX_WELD_QUANTUM);
std::string occluder_format_float(float p_value);
std::string occluder_format_sub_resource(const ExteriorOccluderMesh &p_mesh, const std::string &p_id);

Dictionary build_exterior_occluder_v1(const Dictionary &p_spec);

} // namespace GardenBaker
