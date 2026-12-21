/**************************************************************************/
/*  baker_terrain_cell.h                                                  */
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

#include "core/math/color.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/variant/dictionary.h"

#include <cstdint>
#include <vector>

namespace GardenBaker {

constexpr int TERRAIN_CELL_VERTS = 33;
constexpr int TERRAIN_CELL_QUADS = 32;
constexpr int TERRAIN_CELL_RING = TERRAIN_CELL_VERTS + 2;
constexpr int TERRAIN_CELL_QUAD_VERTS = 17;
constexpr int TERRAIN_CELL_ALPHA_GRID = 17;
constexpr int TERRAIN_CELL_SPLAT_RES = 64;
constexpr int TERRAIN_CELL_MAX_SLOTS = 8;
constexpr int TERRAIN_CELL_VERSION = 1;

struct TerrainCellMesh {
	std::vector<float> heights;
	std::vector<Vector3> vertices[4];
	std::vector<Vector3> normals[4];
	std::vector<Vector2> uvs[4];
	std::vector<Color> colors[4];
	std::vector<int32_t> indices;
	std::vector<Vector3> faces;
};

// p_canonical (ring of 35x35, row y then x) wins over p_elevation (33x33, row y then x) when not null.
void build_terrain_cell_mesh(const float *p_elevation, const float *p_canonical, const uint8_t *p_colors, float p_scale, TerrainCellMesh &r_out);

// p_weights holds p_slots grids of 17x17 (row y then x); r_a and r_b are 64x64 RGBA8 and must be zeroed.
void build_terrain_cell_splat(const float *p_weights, int p_slots, uint8_t *r_a, uint8_t *r_b);

Dictionary bake_terrain_cell_v1(const Dictionary &p_spec);

} // namespace GardenBaker
