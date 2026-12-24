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
#include <climits>
#include <cstring>

using namespace RendererRD;

namespace {

constexpr double MOST_USUAL_STEPS = double((1u << VisbufCompactGeometry::USUAL_POSITION_BITS) - 2u);
constexpr double MOST_STEPS = double((1u << VisbufCompactGeometry::MOST_POSITION_BITS) - 2u);
constexpr double MOST_UV_STEPS = 65534.0;
constexpr double MOST_EXACT_STEPS = 8388600.0;
constexpr double LARGEST_BASE = 8388607.0;
constexpr uint32_t WHITE = 0xFFFFFFFFu;

struct GridStep {
	double size = 1.0;
	uint32_t exponent = 127u;
};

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

static int32_t _to_steps(float p_value, double p_step) {
	return int32_t(CLAMP(Math::round(double(p_value) / p_step), -LARGEST_BASE, LARGEST_BASE));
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

void VisbufCompactGeometry::pack(const LocalVector<VisbufResidentVertexGpu> &p_vertices, const LocalVector<uint8_t> &p_triangle_bytes,
		const LocalVector<VisbufMeshletDescGpu> &p_meshlets, const AABB &p_mesh_aabb, Packed &r_packed) {
	static constexpr double ROOM = 1.001;
	static constexpr double SPHERE_ROOM = 1.0001;
	static constexpr double LEAST_RADIUS = 0.01;
	r_packed = Packed();

	double extent = 0.0;
	double farthest = 0.0;
	for (uint32_t k = 0; k < 3u; k++) {
		double low = DBL_MAX;
		double high = -DBL_MAX;
		for (const VisbufResidentVertexGpu &v : p_vertices) {
			const float position = k == 0u ? v.px : (k == 1u ? v.py : v.pz);
			if (Math::is_finite(position)) {
				low = MIN(low, double(position));
				high = MAX(high, double(position));
			}
		}
		const double mesh_low = double(p_mesh_aabb.position[k]);
		const double mesh_size = double(p_mesh_aabb.size[k]);
		extent = MAX(extent, mesh_size * ROOM);
		farthest = MAX(farthest, MAX(Math::abs(mesh_low), Math::abs(mesh_low + mesh_size)) * ROOM);
		if (low <= high) {
			extent = MAX(extent, high - low);
			farthest = MAX(farthest, MAX(Math::abs(low), Math::abs(high)));
		}
	}

	double uv_extent = 0.0;
	double uv_farthest = 0.0;
	for (const VisbufMeshletDescGpu &source : p_meshlets) {
		ERR_FAIL_COND(source.vertex_count > MAX_VERTICES || source.triangle_count > MAX_TRIANGLES);
		for (uint32_t k = 0; k < 2u; k++) {
			double low = DBL_MAX;
			double high = -DBL_MAX;
			for (uint32_t i = 0; i < source.vertex_count; i++) {
				const VisbufResidentVertexGpu &v = p_vertices[source.vertex_offset + i];
				const float uv = k == 0u ? v.u : v.v;
				if (Math::is_finite(uv)) {
					low = MIN(low, double(uv));
					high = MAX(high, double(uv));
				}
			}
			if (low <= high) {
				uv_extent = MAX(uv_extent, high - low);
				uv_farthest = MAX(uv_farthest, MAX(Math::abs(low), Math::abs(high)));
			}
		}
	}

	const double usual = MAX(COARSEST_USUAL_STEP, extent / MOST_STEPS);
	const GridStep step = _get_step(MAX(MIN(extent / MOST_USUAL_STEPS, usual), farthest / MOST_EXACT_STEPS));
	const GridStep uv_step = _get_step(MAX(uv_extent / MOST_UV_STEPS, uv_farthest / MOST_EXACT_STEPS));

	r_packed.meshlets.resize(p_meshlets.size());
	for (uint32_t mi = 0; mi < p_meshlets.size(); mi++) {
		const VisbufMeshletDescGpu &source = p_meshlets[mi];
		const uint32_t vertex_count = source.vertex_count;
		int32_t steps[MAX_VERTICES][3] = {};
		int32_t uv_steps[MAX_VERTICES][2] = {};
		int32_t base[3];
		int32_t uv_base[2];
		uint32_t bits[3];
		bool colored = false;

		for (uint32_t i = 0; i < vertex_count; i++) {
			colored = colored || p_vertices[source.vertex_offset + i].color_rgba8 != WHITE;
		}
		for (uint32_t k = 0; k < 3u; k++) {
			int32_t low = INT32_MAX;
			int32_t high = INT32_MIN;
			for (uint32_t pass = 0; pass < 2u; pass++) {
				for (uint32_t i = 0; i < vertex_count; i++) {
					const VisbufResidentVertexGpu &v = p_vertices[source.vertex_offset + i];
					const float position = k == 0u ? v.px : (k == 1u ? v.py : v.pz);
					const bool finite = Math::is_finite(position);
					if (pass == 1u) {
						steps[i][k] = finite ? steps[i][k] : low;
					} else if (finite) {
						steps[i][k] = _to_steps(position, step.size);
						low = MIN(low, steps[i][k]);
						high = MAX(high, steps[i][k]);
					}
				}
				if (low > high) {
					low = 0;
					high = 0;
				}
			}
			base[k] = low;
			bits[k] = LEAST_POSITION_BITS;
			while (bits[k] < MOST_POSITION_BITS && (uint32_t(high - low) >> bits[k]) != 0u) {
				bits[k]++;
			}
		}
		for (uint32_t k = 0; k < 2u; k++) {
			int32_t low = INT32_MAX;
			for (uint32_t i = 0; i < vertex_count; i++) {
				const VisbufResidentVertexGpu &v = p_vertices[source.vertex_offset + i];
				const float uv = k == 0u ? v.u : v.v;
				uv_steps[i][k] = Math::is_finite(uv) ? _to_steps(uv, uv_step.size) : INT32_MAX;
				low = MIN(low, uv_steps[i][k]);
			}
			uv_base[k] = low == INT32_MAX ? 0 : low;
			for (uint32_t i = 0; i < vertex_count; i++) {
				uv_steps[i][k] = uv_steps[i][k] == INT32_MAX ? 0 : MIN(uv_steps[i][k] - uv_base[k], 65535);
			}
		}

		VisbufCompactMeshletGpu &meshlet = r_packed.meshlets[mi];
		meshlet = {};
		memcpy(meshlet.lod_bounds, source.lod_bounds, sizeof(meshlet.lod_bounds));
		memcpy(meshlet.parent_lod_bounds, source.parent_lod_bounds, sizeof(meshlet.parent_lod_bounds));
		memcpy(meshlet.surface_sphere, source.surface_sphere, sizeof(meshlet.surface_sphere));
		meshlet.lod_error = source.lod_error;
		meshlet.parent_error = source.parent_error;
		meshlet.counts = vertex_count | (source.triangle_count << 7u) | (bits[0] << 14u) | (bits[1] << 19u) | (bits[2] << 24u) | (colored ? 0x20000000u : 0u);

		const uint32_t stride = bits[0] + bits[1] + bits[2];
		const uint32_t position_offset = vertex_count * (colored ? 3u : 2u);
		meshlet.vertex_offset = r_packed.vertex_words.size();
		r_packed.vertex_words.resize_initialized(meshlet.vertex_offset + position_offset + (vertex_count * stride + 31u) / 32u);
		uint32_t *words = r_packed.vertex_words.ptr() + meshlet.vertex_offset;
		for (uint32_t i = 0; i < vertex_count; i++) {
			const VisbufResidentVertexGpu &v = p_vertices[source.vertex_offset + i];
			words[i * 2u] = VisbufGeometryPool::pack_normal_tangent(v, TANGENT_TURNS) | (v.tangent_oct_sign & 0x80000000u);
			words[i * 2u + 1u] = uint32_t(uv_steps[i][0]) | (uint32_t(uv_steps[i][1]) << 16u);
			if (colored) {
				words[vertex_count * 2u + i] = v.color_rgba8;
			}
			uint32_t first = i * stride;
			for (uint32_t k = 0; k < 3u; k++) {
				_write_bits(words + position_offset, first, MIN(uint32_t(steps[i][k] - base[k]), (1u << bits[k]) - 1u), bits[k]);
				first += bits[k];
			}
		}

		const uint8_t *triangles = p_triangle_bytes.ptr() + source.triangle_offset;
		meshlet.triangle_offset = r_packed.triangle_words.size();
		r_packed.triangle_words.resize_initialized(meshlet.triangle_offset + (source.triangle_count * 18u + 31u) / 32u);
		for (uint32_t c = 0; c < source.triangle_count * 3u; c++) {
			_write_bits(r_packed.triangle_words.ptr() + meshlet.triangle_offset, c * 6u, triangles[c] & 63u, 6u);
		}

		double center[3];
		for (uint32_t k = 0; k < 3u; k++) {
			const double span = double((1u << bits[k]) - 1u);
			const double wanted = Math::is_finite(source.bound_sphere[k]) ? (double(source.bound_sphere[k]) / step.size - base[k]) / span * 1023.0 : 0.0;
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
	for (uint32_t k = 0; k < 3u; k++) {
		const float part = float((p_meshlet.bound_center >> (k * 10u)) & 1023u) * (1.0f / 1023.0f);
		r_sphere[k] = (float(_get_base(bases[k])) + part * float((1u << get_position_bits(p_meshlet, k)) - 1u)) * get_position_step(p_meshlet);
	}
	r_sphere[3] = p_meshlet.bound_radius;
}

uint32_t VisbufCompactGeometry::unpack_corner(const uint32_t *p_triangle_words, const VisbufCompactMeshletGpu &p_meshlet, uint32_t p_triangle, uint32_t p_corner) {
	return _read_bits(p_triangle_words + p_meshlet.triangle_offset, p_triangle * 18u + p_corner * 6u, 6u);
}

VisbufCompactVertex VisbufCompactGeometry::unpack_vertex(const uint32_t *p_vertex_words, const VisbufCompactMeshletGpu &p_meshlet, uint32_t p_vertex) {
	const uint32_t vertex_count = get_vertex_count(p_meshlet);
	const bool colored = has_color(p_meshlet);
	const uint32_t *words = p_vertex_words + p_meshlet.vertex_offset;
	const uint32_t bases[3] = { p_meshlet.base_x_step, p_meshlet.base_y_uv_step, p_meshlet.base_z_cone_sine };
	VisbufCompactVertex vertex = {};

	uint32_t first = p_vertex * (get_position_bits(p_meshlet, 0) + get_position_bits(p_meshlet, 1) + get_position_bits(p_meshlet, 2));
	for (uint32_t k = 0; k < 3u; k++) {
		const uint32_t bits = get_position_bits(p_meshlet, k);
		vertex.position[k] = float(_get_base(bases[k]) + int32_t(_read_bits(words + vertex_count * (colored ? 3u : 2u), first, bits))) * get_position_step(p_meshlet);
		first += bits;
	}

	const uint32_t frame = words[p_vertex * 2u];
	const double x = (double(frame & 2047u) - 1023.0) / 1023.0;
	const double y = (double((frame >> 11u) & 2047u) - 1023.0) / 1023.0;
	const double side = 1.0 - Math::abs(x) - Math::abs(y) > -0.5 / 1023.0 ? 1.0 : -1.0;
	double n[3];
	_unfold_octahedron(x, y, n);
	const double a = -1.0 / (side + n[2]);
	const double b = n[0] * n[1] * a;
	const double angle = double((frame >> 22u) & (TANGENT_TURNS - 1u)) * (Math::TAU / double(TANGENT_TURNS));
	const double across[3] = { 1.0 + side * n[0] * n[0] * a, side * b, -side * n[0] };
	const double along[3] = { b, side + n[1] * n[1] * a, -n[1] };
	for (uint32_t k = 0; k < 3u; k++) {
		vertex.normal[k] = float(n[k]);
		vertex.tangent[k] = float(across[k] * Math::cos(angle) + along[k] * Math::sin(angle));
	}
	vertex.tangent_sign = (frame & 0x80000000u) != 0u ? 1.0f : -1.0f;

	const uint32_t uv = words[p_vertex * 2u + 1u];
	vertex.uv[0] = float(_get_base(p_meshlet.uv_base_x_cone_x) + int32_t(uv & 0xFFFFu)) * get_uv_step(p_meshlet);
	vertex.uv[1] = float(_get_base(p_meshlet.uv_base_y_cone_y) + int32_t(uv >> 16u)) * get_uv_step(p_meshlet);
	vertex.color_rgba8 = colored ? words[vertex_count * 2u + p_vertex] : WHITE;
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
