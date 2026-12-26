/**************************************************************************/
/*  visbuf_compact_geometry.h                                             */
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

#include "core/math/aabb.h"
#include "core/math/vector3.h"
#include "core/templates/local_vector.h"

#include <cstdint>

namespace RendererRD {

struct VisbufResidentVertexGpu;
struct VisbufMeshletDescGpu;

struct VisbufCompactMeshletGpu {
	float lod_bounds[4];
	float parent_lod_bounds[4];
	float surface_sphere[4];
	float lod_error;
	float parent_error;
	uint32_t bound_center;
	float bound_radius;
	uint32_t vertex_offset;
	uint32_t triangle_offset;
	uint32_t counts;
	uint32_t base_x_step;
	uint32_t base_y_uv_step;
	uint32_t base_z_cone_sine;
	uint32_t uv_base_x_cone_x;
	uint32_t uv_base_y_cone_y;
};

static_assert(sizeof(VisbufCompactMeshletGpu) == 96, "VisbufCompactMeshletGpu must be 96 bytes for std430.");

struct VisbufCompactVertex {
	float position[3];
	float normal[3];
	float tangent[3];
	float tangent_sign;
	float uv[2];
	uint32_t color_rgba8;
};

class VisbufCompactGeometry {
public:
	static constexpr uint32_t MAX_VERTICES = 64u;
	static constexpr uint32_t MAX_TRIANGLES = 127u;
	static constexpr uint32_t LEAST_POSITION_BITS = 4u;
	static constexpr uint32_t USUAL_POSITION_BITS = 16u;
	static constexpr uint32_t MOST_POSITION_BITS = 21u;
	static constexpr double COARSEST_USUAL_STEP = 1.0 / 262144.0;
	static constexpr uint32_t MOST_SHARED_VERTICES = 65536u;
	static constexpr uint32_t NO_CONE = 255u;

	struct Packed {
		LocalVector<uint32_t> vertex_words;
		LocalVector<uint32_t> triangle_words;
		LocalVector<VisbufCompactMeshletGpu> meshlets;
	};

	static void pack(const LocalVector<VisbufResidentVertexGpu> &p_vertices, const LocalVector<uint32_t> &p_numbers, const LocalVector<uint8_t> &p_triangle_bytes,
			const LocalVector<VisbufMeshletDescGpu> &p_meshlets, const AABB &p_mesh_aabb, Packed &r_packed);

	static uint32_t get_vertex_count(const VisbufCompactMeshletGpu &p_meshlet) { return p_meshlet.counts & 127u; }
	static uint32_t get_triangle_count(const VisbufCompactMeshletGpu &p_meshlet) { return (p_meshlet.counts >> 7u) & 127u; }
	static uint32_t get_position_bits(const VisbufCompactMeshletGpu &p_meshlet, uint32_t p_axis) { return (p_meshlet.counts >> (14u + p_axis * 5u)) & 31u; }
	static bool has_color(const VisbufCompactMeshletGpu &p_meshlet) { return (p_meshlet.counts & 0x20000000u) != 0u; }
	static bool has_cone(const VisbufCompactMeshletGpu &p_meshlet) { return (p_meshlet.base_z_cone_sine >> 24u) != NO_CONE; }
	static float get_position_step(const VisbufCompactMeshletGpu &p_meshlet);
	static float get_uv_step(const VisbufCompactMeshletGpu &p_meshlet);
	static void get_bound_sphere(const VisbufCompactMeshletGpu &p_meshlet, float r_sphere[4]);

	static uint32_t unpack_corner(const uint32_t *p_triangle_words, const VisbufCompactMeshletGpu &p_meshlet, uint32_t p_triangle, uint32_t p_corner);
	static uint32_t find_vertex(const uint32_t *p_triangle_words, const VisbufCompactMeshletGpu &p_meshlet, uint32_t p_vertex);
	static VisbufCompactVertex unpack_vertex(const Packed &p_packed, const VisbufCompactMeshletGpu &p_meshlet, uint32_t p_vertex);
	static bool faces_away(const VisbufCompactMeshletGpu &p_meshlet, const Vector3 &p_local_camera);
};

} // namespace RendererRD
