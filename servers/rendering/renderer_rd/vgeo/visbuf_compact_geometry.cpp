/**************************************************************************/
/*  visbuf_compact_geometry.cpp                                           */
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

#include "visbuf_compact_geometry.h"

#include "core/math/math_funcs.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"

#include <cfloat>
#include <cstring>

using namespace RendererRD;

namespace {

constexpr double MOST_USUAL_STEPS = double((1u << VisbufCompactGeometry::USUAL_POSITION_BITS) - 2u);
constexpr double MOST_STEPS = double((1u << VisbufCompactGeometry::MOST_POSITION_BITS) - 2u);
constexpr double MOST_UV_STEPS = 65534.0;
constexpr double MOST_EXACT_STEPS = 8388600.0;
constexpr double LARGEST_BASE = 8388607.0;
constexpr uint32_t WHITE = 0xFFFFFFFFu;
constexpr uint32_t POSITION_MASK = (1u << VisbufCompactGeometry::MOST_POSITION_BITS) - 1u;

struct GridStep {
	double size = 1.0;
	uint32_t exponent = 127u;
};

struct GridVertex {
	int32_t position[3];
	int32_t uv[2];
};

constexpr int32_t NO_UV = INT32_MAX;

}

static GridStep _get_step(double p_needed) {
	const int exponent = CLAMP(int(Math::ceil(Math::log2(CLAMP(p_needed, 1e-9, 1e30)))), -126, 127);
	return { Math::pow(2.0, double(exponent)), uint32_t(exponent + 127) };
}

static float _get_step_size(uint32_t p_word) {
	const uint32_t bits = (p_word >> 24u) << 23u;
	float size;
	memcpy(&size, &bits, sizeof(size));
	return size;
}

static int32_t _to_steps(float p_value, double p_inv_step) {
	return int32_t(CLAMP(Math::round(double(p_value) * p_inv_step), -LARGEST_BASE, LARGEST_BASE));
}

static int32_t _get_base(uint32_t p_word) {
	return int32_t(p_word << 8u) >> 8;
}

static uint32_t _store_base(int32_t p_base, uint32_t p_high) {
	return (uint32_t(p_base) & 0xFFFFFFu) | (p_high << 24u);
}

static void _write_bits(uint32_t *p_words, uint32_t p_first, uint32_t p_value, uint32_t p_count) {
	const uint32_t shift = p_first & 31u;
	p_words[p_first >> 5u] |= p_value << shift;
	if (shift + p_count > 32u) {
		p_words[(p_first >> 5u) + 1u] |= p_value >> (32u - shift);
	}
}

static uint32_t _read_bits(const uint32_t *p_words, uint32_t p_first, uint32_t p_count) {
	const uint32_t shift = p_first & 31u;
	uint32_t value = p_words[p_first >> 5u] >> shift;
	if (shift + p_count > 32u) {
		value |= p_words[(p_first >> 5u) + 1u] << (32u - shift);
	}
	return value & ((1u << p_count) - 1u);
}

static void _unfold_octahedron(double p_x, double p_y, double r_direction[3]) {
	double v[3] = { p_x, p_y, 1.0 - Math::abs(p_x) - Math::abs(p_y) };
	if (v[2] < 0.0) {
		v[0] = (1.0 - Math::abs(p_y)) * (p_x >= 0.0 ? 1.0 : -1.0);
		v[1] = (1.0 - Math::abs(p_x)) * (p_y >= 0.0 ? 1.0 : -1.0);
	}
	const double length = Math::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	for (uint32_t k = 0; k < 3u; k++) {
		r_direction[k] = v[k] / length;
	}
}

static void _get_cone(const VisbufCompactMeshletGpu &p_meshlet, double r_axis[3], double &r_sine) {
	_unfold_octahedron((double(p_meshlet.uv_base_x_cone_x >> 24u) - 127.0) / 127.0, (double(p_meshlet.uv_base_y_cone_y >> 24u) - 127.0) / 127.0, r_axis);
	r_sine = double(p_meshlet.base_z_cone_sine >> 24u) / 254.0;
}

static uint32_t _find_cone(const int32_t (*p_steps)[3], const uint8_t *p_triangles, uint32_t p_triangle_count, uint32_t r_axis[2]) {
	static constexpr double WIDEST_COSINE = 0.1;
	static constexpr double SINE_ROOM = 1e-4;
	r_axis[0] = 127u;
	r_axis[1] = 127u;
	double normals[VisbufCompactGeometry::MAX_TRIANGLES][3];
	double sum[3] = {};
	uint32_t count = 0;
	for (uint32_t t = 0; t < p_triangle_count; t++) {
		const int32_t *a = p_steps[p_triangles[t * 3u + 0u] & 63u];
		const int32_t *b = p_steps[p_triangles[t * 3u + 1u] & 63u];
		const int32_t *c = p_steps[p_triangles[t * 3u + 2u] & 63u];
		const double ab[3] = { double(b[0] - a[0]), double(b[1] - a[1]), double(b[2] - a[2]) };
		const double ac[3] = { double(c[0] - a[0]), double(c[1] - a[1]), double(c[2] - a[2]) };
		const double normal[3] = { ac[1] * ab[2] - ac[2] * ab[1], ac[2] * ab[0] - ac[0] * ab[2], ac[0] * ab[1] - ac[1] * ab[0] };
		const double length = Math::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
		if (length == 0.0) {
			continue;
		}
		for (uint32_t k = 0; k < 3u; k++) {
			normals[count][k] = normal[k] / length;
			sum[k] += normals[count][k];
		}
		count++;
	}
	const double across = Math::abs(sum[0]) + Math::abs(sum[1]) + Math::abs(sum[2]);
	if (count == 0u || across < 1e-6) {
		return VisbufCompactGeometry::NO_CONE;
	}
	double oct[2] = { sum[0] / across, sum[1] / across };
	if (sum[2] < 0.0) {
		const double x = (1.0 - Math::abs(oct[1])) * (oct[0] >= 0.0 ? 1.0 : -1.0);
		oct[1] = (1.0 - Math::abs(oct[0])) * (oct[1] >= 0.0 ? 1.0 : -1.0);
		oct[0] = x;
	}
	const uint32_t packed[2] = { uint32_t(int32_t(Math::round(oct[0] * 127.0)) + 127), uint32_t(int32_t(Math::round(oct[1] * 127.0)) + 127) };
	double axis[3];
	_unfold_octahedron((double(packed[0]) - 127.0) / 127.0, (double(packed[1]) - 127.0) / 127.0, axis);
	double least = 1.0;
	for (uint32_t i = 0; i < count; i++) {
		least = MIN(least, normals[i][0] * axis[0] + normals[i][1] * axis[1] + normals[i][2] * axis[2]);
	}
	if (least <= WIDEST_COSINE) {
		return VisbufCompactGeometry::NO_CONE;
	}
	r_axis[0] = packed[0];
	r_axis[1] = packed[1];
	return uint32_t(Math::ceil((Math::sqrt(1.0 - least * least) + SINE_ROOM) * 254.0));
}

void VisbufCompactGeometry::pack(const LocalVector<VisbufResidentVertexGpu> &p_vertices, const LocalVector<uint32_t> &p_numbers, const LocalVector<uint8_t> &p_triangle_bytes,
		const LocalVector<VisbufMeshletDescGpu> &p_meshlets, const AABB &p_mesh_aabb, Packed &r_packed) {
	static constexpr double ROOM = 1.001;
	static constexpr double SPHERE_ROOM = 1.0001;
	static constexpr double LEAST_RADIUS = 0.01;
	r_packed = Packed();

	double pos_low[3] = { DBL_MAX, DBL_MAX, DBL_MAX };
	double pos_high[3] = { -DBL_MAX, -DBL_MAX, -DBL_MAX };
	for (uint32_t number : p_numbers) {
		const VisbufResidentVertexGpu &v = p_vertices[number];
		if (Math::is_finite(v.px)) {
			pos_low[0] = MIN(pos_low[0], double(v.px));
			pos_high[0] = MAX(pos_high[0], double(v.px));
		}
		if (Math::is_finite(v.py)) {
			pos_low[1] = MIN(pos_low[1], double(v.py));
			pos_high[1] = MAX(pos_high[1], double(v.py));
		}
		if (Math::is_finite(v.pz)) {
			pos_low[2] = MIN(pos_low[2], double(v.pz));
			pos_high[2] = MAX(pos_high[2], double(v.pz));
		}
	}
	double extent = 0.0;
	double farthest = 0.0;
	for (uint32_t k = 0; k < 3u; k++) {
		const double mesh_low = double(p_mesh_aabb.position[k]);
		const double mesh_size = double(p_mesh_aabb.size[k]);
		extent = MAX(extent, mesh_size * ROOM);
		farthest = MAX(farthest, MAX(Math::abs(mesh_low), Math::abs(mesh_low + mesh_size)) * ROOM);
		if (pos_low[k] <= pos_high[k]) {
			extent = MAX(extent, pos_high[k] - pos_low[k]);
			farthest = MAX(farthest, MAX(Math::abs(pos_low[k]), Math::abs(pos_high[k])));
		}
	}

	double uv_extent = 0.0;
	double uv_farthest = 0.0;
	for (const VisbufMeshletDescGpu &source : p_meshlets) {
		ERR_FAIL_COND(source.vertex_count > MAX_VERTICES || source.triangle_count > MAX_TRIANGLES);
		double low_u = DBL_MAX;
		double high_u = -DBL_MAX;
		double low_v = DBL_MAX;
		double high_v = -DBL_MAX;
		for (uint32_t i = 0; i < source.vertex_count; i++) {
			const VisbufResidentVertexGpu &v = p_vertices[p_numbers[source.vertex_offset + i]];
			if (Math::is_finite(v.u)) {
				low_u = MIN(low_u, double(v.u));
				high_u = MAX(high_u, double(v.u));
			}
			if (Math::is_finite(v.v)) {
				low_v = MIN(low_v, double(v.v));
				high_v = MAX(high_v, double(v.v));
			}
		}
		if (low_u <= high_u) {
			uv_extent = MAX(uv_extent, high_u - low_u);
			uv_farthest = MAX(uv_farthest, MAX(Math::abs(low_u), Math::abs(high_u)));
		}
		if (low_v <= high_v) {
			uv_extent = MAX(uv_extent, high_v - low_v);
			uv_farthest = MAX(uv_farthest, MAX(Math::abs(low_v), Math::abs(high_v)));
		}
	}

	const double usual = MAX(COARSEST_USUAL_STEP, extent / MOST_STEPS);
	const GridStep step = _get_step(MAX(MIN(extent / MOST_USUAL_STEPS, usual), farthest / MOST_EXACT_STEPS));
	const GridStep uv_step = _get_step(MAX(uv_extent / MOST_UV_STEPS, uv_farthest / MOST_EXACT_STEPS));
	const double inv_step = 1.0 / step.size;
	const double inv_uv_step = 1.0 / uv_step.size;

	const float fallback_corner[3] = {
		Math::is_finite(float(p_mesh_aabb.position[0])) ? float(p_mesh_aabb.position[0]) : 0.0f,
		Math::is_finite(float(p_mesh_aabb.position[1])) ? float(p_mesh_aabb.position[1]) : 0.0f,
		Math::is_finite(float(p_mesh_aabb.position[2])) ? float(p_mesh_aabb.position[2]) : 0.0f,
	};
	bool colored = false;
	LocalVector<GridVertex> grid;
	grid.resize(p_vertices.size());
	for (uint32_t number : p_numbers) {
		const VisbufResidentVertexGpu &v = p_vertices[number];
		GridVertex &gv = grid[number];
		gv.position[0] = _to_steps(Math::is_finite(v.px) ? v.px : fallback_corner[0], inv_step);
		gv.position[1] = _to_steps(Math::is_finite(v.py) ? v.py : fallback_corner[1], inv_step);
		gv.position[2] = _to_steps(Math::is_finite(v.pz) ? v.pz : fallback_corner[2], inv_step);
		gv.uv[0] = Math::is_finite(v.u) ? _to_steps(v.u, inv_uv_step) : NO_UV;
		gv.uv[1] = Math::is_finite(v.v) ? _to_steps(v.v, inv_uv_step) : NO_UV;
		colored = colored || v.color_rgba8 != WHITE;
	}

	LocalVector<uint32_t> places;
	places.resize(p_vertices.size());
	uint32_t block_start = 0;
	uint32_t block_vertices = MOST_SHARED_VERTICES;
	r_packed.vertex_words.reserve(p_vertices.size() * (colored ? 5u : 4u));
	r_packed.triangle_words.reserve((p_numbers.size() + 1u) / 2u + p_triangle_bytes.size() / 5u + p_meshlets.size() * 2u);
	r_packed.meshlets.resize(p_meshlets.size());
	for (uint32_t mi = 0; mi < p_meshlets.size(); mi++) {
		const VisbufMeshletDescGpu &source = p_meshlets[mi];
		const uint32_t vertex_count = source.vertex_count;
		const uint32_t *numbers = p_numbers.ptr() + source.vertex_offset;
		int32_t steps[MAX_VERTICES][3] = {};
		int32_t base[3];
		int32_t uv_base[2];
		uint32_t bits[3];

		int32_t low[3] = { vertex_count > 0u ? INT32_MAX : 0, vertex_count > 0u ? INT32_MAX : 0, vertex_count > 0u ? INT32_MAX : 0 };
		int32_t high[3] = { vertex_count > 0u ? INT32_MIN : 0, vertex_count > 0u ? INT32_MIN : 0, vertex_count > 0u ? INT32_MIN : 0 };
		uv_base[0] = NO_UV;
		uv_base[1] = NO_UV;
		for (uint32_t i = 0; i < vertex_count; i++) {
			const GridVertex &gv = grid[numbers[i]];
			steps[i][0] = gv.position[0];
			steps[i][1] = gv.position[1];
			steps[i][2] = gv.position[2];
			low[0] = MIN(low[0], gv.position[0]);
			high[0] = MAX(high[0], gv.position[0]);
			low[1] = MIN(low[1], gv.position[1]);
			high[1] = MAX(high[1], gv.position[1]);
			low[2] = MIN(low[2], gv.position[2]);
			high[2] = MAX(high[2], gv.position[2]);
			uv_base[0] = MIN(uv_base[0], gv.uv[0]);
			uv_base[1] = MIN(uv_base[1], gv.uv[1]);
		}
		for (uint32_t k = 0; k < 3u; k++) {
			base[k] = low[k];
			bits[k] = LEAST_POSITION_BITS;
			while (bits[k] < MOST_POSITION_BITS && (uint32_t(high[k] - low[k]) >> bits[k]) != 0u) {
				bits[k]++;
			}
		}
		uv_base[0] = uv_base[0] == NO_UV ? 0 : uv_base[0];
		uv_base[1] = uv_base[1] == NO_UV ? 0 : uv_base[1];

		if (block_vertices + vertex_count > MOST_SHARED_VERTICES) {
			if (!places.is_empty()) {
				memset(places.ptr(), 0xFF, places.size() * sizeof(uint32_t));
			}
			block_start = r_packed.vertex_words.size();
			block_vertices = 0;
		}

		VisbufCompactMeshletGpu &meshlet = r_packed.meshlets[mi];
		meshlet = {};
		memcpy(meshlet.lod_bounds, source.lod_bounds, sizeof(meshlet.lod_bounds));
		memcpy(meshlet.parent_lod_bounds, source.parent_lod_bounds, sizeof(meshlet.parent_lod_bounds));
		memcpy(meshlet.surface_sphere, source.surface_sphere, sizeof(meshlet.surface_sphere));
		meshlet.lod_error = source.lod_error;
		meshlet.parent_error = source.parent_error;
		meshlet.counts = vertex_count | (source.triangle_count << 7u) | (bits[0] << 14u) | (bits[1] << 19u) | (bits[2] << 24u) | (colored ? 0x20000000u : 0u);
		meshlet.vertex_offset = block_start;
		meshlet.triangle_offset = r_packed.triangle_words.size();
		const uint32_t number_words = (vertex_count + 1u) / 2u;
		r_packed.triangle_words.resize_initialized(meshlet.triangle_offset + number_words + (source.triangle_count * 18u + 31u) / 32u);
		uint32_t *words = r_packed.triangle_words.ptr() + meshlet.triangle_offset;

		for (uint32_t i = 0; i < vertex_count; i++) {
			uint32_t &place = places[numbers[i]];
			if (place == UINT32_MAX) {
				place = block_vertices++;
				const VisbufResidentVertexGpu &v = p_vertices[numbers[i]];
				const GridVertex &on_grid = grid[numbers[i]];
				const uint32_t x = uint32_t(on_grid.position[0]) & POSITION_MASK;
				const uint32_t y = uint32_t(on_grid.position[1]) & POSITION_MASK;
				const uint32_t z = uint32_t(on_grid.position[2]) & POSITION_MASK;
				r_packed.vertex_words.push_back(x | (y << 21u));
				r_packed.vertex_words.push_back((y >> 11u) | (z << 10u) | (v.tangent_oct_sign & 0x80000000u));
				r_packed.vertex_words.push_back(VisbufGeometryPool::pack_normal_tangent(v));
				const uint32_t u = uint32_t(on_grid.uv[0] == NO_UV ? uv_base[0] : on_grid.uv[0]);
				const uint32_t w = uint32_t(on_grid.uv[1] == NO_UV ? uv_base[1] : on_grid.uv[1]);
				r_packed.vertex_words.push_back((u & 0xFFFFu) | (w << 16u));
				if (colored) {
					r_packed.vertex_words.push_back(v.color_rgba8);
				}
			}
			words[i >> 1u] |= place << ((i & 1u) * 16u);
		}

		const uint8_t *triangles = p_triangle_bytes.ptr() + source.triangle_offset;
		for (uint32_t c = 0; c < source.triangle_count * 3u; c++) {
			_write_bits(words + number_words, c * 6u, triangles[c] & 63u, 6u);
		}

		double center[3];
		for (uint32_t k = 0; k < 3u; k++) {
			const double span = double((1u << bits[k]) - 1u);
			const double wanted = Math::is_finite(source.bound_sphere[k]) ? (double(source.bound_sphere[k]) * inv_step - base[k]) / span * 1023.0 : 0.0;
			const uint32_t part = uint32_t(CLAMP(Math::round(wanted), 0.0, 1023.0));
			meshlet.bound_center |= part << (k * 10u);
			center[k] = base[k] + double(part) / 1023.0 * span;
		}
		double radius_squared = 0.0;
		for (uint32_t i = 0; i < vertex_count; i++) {
			double distance_squared = 0.0;
			for (uint32_t k = 0; k < 3u; k++) {
				const double along = steps[i][k] - center[k];
				distance_squared += along * along;
			}
			radius_squared = MAX(radius_squared, distance_squared);
		}
		meshlet.bound_radius = float(MAX((Math::sqrt(radius_squared) * SPHERE_ROOM + 2.0) * step.size, LEAST_RADIUS));

		uint32_t cone_axis[2];
		const uint32_t cone_sine = _find_cone(steps, triangles, source.triangle_count, cone_axis);
		meshlet.base_x_step = _store_base(base[0], step.exponent);
		meshlet.base_y_uv_step = _store_base(base[1], uv_step.exponent);
		meshlet.base_z_cone_sine = _store_base(base[2], cone_sine);
		meshlet.uv_base_x_cone_x = _store_base(uv_base[0], cone_axis[0]);
		meshlet.uv_base_y_cone_y = _store_base(uv_base[1], cone_axis[1]);
	}
}

float VisbufCompactGeometry::get_position_step(const VisbufCompactMeshletGpu &p_meshlet) {
	return _get_step_size(p_meshlet.base_x_step);
}

float VisbufCompactGeometry::get_uv_step(const VisbufCompactMeshletGpu &p_meshlet) {
	return _get_step_size(p_meshlet.base_y_uv_step);
}

void VisbufCompactGeometry::get_bound_sphere(const VisbufCompactMeshletGpu &p_meshlet, float r_sphere[4]) {
	const uint32_t bases[3] = { p_meshlet.base_x_step, p_meshlet.base_y_uv_step, p_meshlet.base_z_cone_sine };
	const float pos_step = get_position_step(p_meshlet);
	for (uint32_t k = 0; k < 3u; k++) {
		const float part = float((p_meshlet.bound_center >> (k * 10u)) & 1023u) * (1.0f / 1023.0f);
		r_sphere[k] = (float(_get_base(bases[k])) + part * float((1u << get_position_bits(p_meshlet, k)) - 1u)) * pos_step;
	}
	r_sphere[3] = p_meshlet.bound_radius;
}

uint32_t VisbufCompactGeometry::unpack_corner(const uint32_t *p_triangle_words, const VisbufCompactMeshletGpu &p_meshlet, uint32_t p_triangle, uint32_t p_corner) {
	return _read_bits(p_triangle_words + p_meshlet.triangle_offset + (get_vertex_count(p_meshlet) + 1u) / 2u, p_triangle * 18u + p_corner * 6u, 6u);
}

uint32_t VisbufCompactGeometry::find_vertex(const uint32_t *p_triangle_words, const VisbufCompactMeshletGpu &p_meshlet, uint32_t p_vertex) {
	const uint32_t place = (p_triangle_words[p_meshlet.triangle_offset + (p_vertex >> 1u)] >> ((p_vertex & 1u) * 16u)) & 0xFFFFu;
	return p_meshlet.vertex_offset + place * (has_color(p_meshlet) ? 5u : 4u);
}

VisbufCompactVertex VisbufCompactGeometry::unpack_vertex(const Packed &p_packed, const VisbufCompactMeshletGpu &p_meshlet, uint32_t p_vertex) {
	const uint32_t *words = p_packed.vertex_words.ptr() + find_vertex(p_packed.triangle_words.ptr(), p_meshlet, p_vertex);
	const uint32_t bases[3] = { p_meshlet.base_x_step, p_meshlet.base_y_uv_step, p_meshlet.base_z_cone_sine };
	const uint32_t stored[3] = { words[0] & POSITION_MASK, (words[0] >> 21u) | ((words[1] & 0x3FFu) << 11u), (words[1] >> 10u) & POSITION_MASK };
	VisbufCompactVertex vertex = {};
	const float pos_step = get_position_step(p_meshlet);
	for (uint32_t k = 0; k < 3u; k++) {
		const int32_t base = _get_base(bases[k]);
		vertex.position[k] = float(base + int32_t((stored[k] - uint32_t(base)) & POSITION_MASK)) * pos_step;
	}

	const uint32_t frame = words[2];
	const double x = (double(frame & 2047u) - 1023.0) / 1023.0;
	const double y = (double((frame >> 11u) & 2047u) - 1023.0) / 1023.0;
	const double side = 1.0 - Math::abs(x) - Math::abs(y) > -0.5 / 1023.0 ? 1.0 : -1.0;
	double n[3];
	_unfold_octahedron(x, y, n);
	const double a = -1.0 / (side + n[2]);
	const double b = n[0] * n[1] * a;
	const double angle = double(frame >> 22u) * (Math::TAU / 1024.0);
	const double cos_angle = Math::cos(angle);
	const double sin_angle = Math::sin(angle);
	const double across[3] = { 1.0 + side * n[0] * n[0] * a, side * b, -side * n[0] };
	const double along[3] = { b, side + n[1] * n[1] * a, -n[1] };
	for (uint32_t k = 0; k < 3u; k++) {
		vertex.normal[k] = float(n[k]);
		vertex.tangent[k] = float(across[k] * cos_angle + along[k] * sin_angle);
	}
	vertex.tangent_sign = (words[1] & 0x80000000u) != 0u ? 1.0f : -1.0f;

	const uint32_t uv_bases[2] = { p_meshlet.uv_base_x_cone_x, p_meshlet.uv_base_y_cone_y };
	const float uv_step = get_uv_step(p_meshlet);
	for (uint32_t k = 0; k < 2u; k++) {
		const int32_t base = _get_base(uv_bases[k]);
		vertex.uv[k] = float(base + int32_t(((words[3] >> (k * 16u)) - uint32_t(base)) & 0xFFFFu)) * uv_step;
	}
	vertex.color_rgba8 = has_color(p_meshlet) ? words[4] : WHITE;
	return vertex;
}

bool VisbufCompactGeometry::faces_away(const VisbufCompactMeshletGpu &p_meshlet, const Vector3 &p_local_camera) {
	if (!has_cone(p_meshlet)) {
		return false;
	}
	float sphere[4];
	get_bound_sphere(p_meshlet, sphere);
	double axis[3];
	double sine = 0.0;
	_get_cone(p_meshlet, axis, sine);
	double along = 0.0;
	double length_squared = 0.0;
	for (uint32_t k = 0; k < 3u; k++) {
		const double away = double(sphere[k]) - double(p_local_camera[k]);
		along += away * axis[k];
		length_squared += away * away;
	}
	return along >= sine * Math::sqrt(length_squared) + double(sphere[3]);
}
