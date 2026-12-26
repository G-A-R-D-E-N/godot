/**************************************************************************/
/*  test_visbuf_compact_geometry.cpp                                      */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_visbuf_compact_geometry)

#ifdef RD_ENABLED

#include "core/math/aabb.h"
#include "core/math/math_funcs.h"
#include "core/templates/hash_set.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_compact_geometry.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"

#include <cstring>

namespace TestVisbufCompactGeometry {

using RendererRD::VisbufClusterDag;
using RendererRD::VisbufCompactGeometry;
using RendererRD::VisbufCompactMeshletGpu;
using RendererRD::VisbufCompactVertex;
using RendererRD::VisbufMeshletDescGpu;
using RendererRD::VisbufResidentVertexGpu;

struct Source {
	LocalVector<VisbufResidentVertexGpu> vertices;
	LocalVector<uint32_t> numbers;
	LocalVector<uint8_t> triangles;
	LocalVector<VisbufMeshletDescGpu> meshlets;

	const VisbufResidentVertexGpu &get_vertex(uint32_t p_meshlet, uint32_t p_vertex) const { return vertices[numbers[meshlets[p_meshlet].vertex_offset + p_vertex]]; }
};

static uint32_t _encode_normal(const Vector3 &p_normal) {
	const Vector3 n = p_normal / (Math::abs(p_normal.x) + Math::abs(p_normal.y) + Math::abs(p_normal.z));
	double x = n.x;
	double y = n.y;
	if (n.z < 0.0) {
		x = (1.0 - Math::abs(double(n.y))) * (n.x >= 0.0 ? 1.0 : -1.0);
		y = (1.0 - Math::abs(double(n.x))) * (n.y >= 0.0 ? 1.0 : -1.0);
	}
	return uint32_t(uint16_t(int16_t(Math::round(x * 32767.0)))) | (uint32_t(uint16_t(int16_t(Math::round(y * 32767.0)))) << 16u);
}

static VisbufResidentVertexGpu _make_vertex(const Vector3 &p_position, const Vector3 &p_normal, float p_u, float p_v) {
	VisbufResidentVertexGpu vertex = {};
	vertex.px = float(p_position.x);
	vertex.py = float(p_position.y);
	vertex.pz = float(p_position.z);
	vertex.normal_oct = _encode_normal(p_normal);
	vertex.u = p_u;
	vertex.v = p_v;
	vertex.tangent_oct_sign = 0x80000000u | 32766u | (16383u << 15u);
	vertex.color_rgba8 = 0xFFFFFFFFu;
	return vertex;
}

static void _add_numbered_cluster(Source &r_source, const LocalVector<uint32_t> &p_numbers, const uint8_t *p_corners, uint32_t p_triangle_count) {
	VisbufMeshletDescGpu desc = {};
	desc.vertex_offset = r_source.numbers.size();
	desc.triangle_offset = r_source.triangles.size();
	desc.vertex_count = p_numbers.size();
	desc.triangle_count = p_triangle_count;
	for (uint32_t number : p_numbers) {
		r_source.numbers.push_back(number);
	}
	for (uint32_t i = 0; i < ((p_triangle_count * 3u + 3u) & ~3u); i++) {
		r_source.triangles.push_back(i < p_triangle_count * 3u ? p_corners[i] : uint8_t(0));
	}
	r_source.meshlets.push_back(desc);
}

static void _add_cluster(Source &r_source, const LocalVector<VisbufResidentVertexGpu> &p_vertices, const uint8_t *p_corners, uint32_t p_triangle_count) {
	LocalVector<uint32_t> numbers;
	for (const VisbufResidentVertexGpu &vertex : p_vertices) {
		numbers.push_back(r_source.vertices.size());
		r_source.vertices.push_back(vertex);
	}
	_add_numbered_cluster(r_source, numbers, p_corners, p_triangle_count);
}

static Source _make_ball(float p_radius) {
	static constexpr uint32_t RINGS = 36u;
	static constexpr uint32_t SECTORS = 56u;
	LocalVector<VisbufResidentVertexGpu> vertices;
	LocalVector<uint32_t> indices;
	for (uint32_t r = 0; r <= RINGS; r++) {
		for (uint32_t s = 0; s <= SECTORS; s++) {
			const double down = double(r) / RINGS * Math::PI;
			const double around = double(s % SECTORS) / SECTORS * Math::TAU;
			const Vector3 normal(Math::sin(down) * Math::cos(around), Math::cos(down), Math::sin(down) * Math::sin(around));
			vertices.push_back(_make_vertex(normal * p_radius, normal, float(s) * 7.0f / float(SECTORS) - 3.0f, float(r) / float(RINGS)));
		}
	}
	for (uint32_t r = 0; r < RINGS; r++) {
		for (uint32_t s = 0; s < SECTORS; s++) {
			const uint32_t i0 = r * (SECTORS + 1u) + s;
			const uint32_t i2 = i0 + SECTORS + 1u;
			if (r > 0u) {
				indices.push_back(i0);
				indices.push_back(i2);
				indices.push_back(i0 + 1u);
			}
			if (r + 1u < RINGS) {
				indices.push_back(i0 + 1u);
				indices.push_back(i2);
				indices.push_back(i2 + 1u);
			}
		}
	}
	Source source;
	VisbufClusterDag::Result dag;
	REQUIRE(VisbufClusterDag::build(vertices.ptr(), vertices.size(), indices.ptr(), indices.size(), dag));
	for (VisbufResidentVertexGpu &vertex : vertices) {
		if (vertex.py < 0.0f) {
			vertex.tangent_oct_sign &= 0x7FFFFFFFu;
		}
		if (vertex.px > 0.5f * p_radius) {
			vertex.color_rgba8 = 0x80402010u;
		}
	}
	source.vertices = vertices;
	for (const VisbufClusterDag::Cluster &cluster : dag.clusters) {
		_add_numbered_cluster(source, cluster.vertices, cluster.triangles.ptr(), cluster.triangles.size() / 3u);
		VisbufMeshletDescGpu &desc = source.meshlets[source.meshlets.size() - 1u];
		memcpy(desc.bound_sphere, cluster.bound_sphere, sizeof(desc.bound_sphere));
		memcpy(desc.lod_bounds, cluster.lod_bounds, sizeof(desc.lod_bounds));
		memcpy(desc.parent_lod_bounds, cluster.parent_lod_bounds, sizeof(desc.parent_lod_bounds));
		desc.lod_error = cluster.lod_error;
		desc.parent_error = cluster.parent_error;
	}
	return source;
}

static VisbufCompactGeometry::Packed _pack(const Source &p_source, const AABB &p_aabb) {
	VisbufCompactGeometry::Packed packed;
	VisbufCompactGeometry::pack(p_source.vertices, p_source.numbers, p_source.triangles, p_source.meshlets, p_aabb, packed);
	REQUIRE(packed.meshlets.size() == p_source.meshlets.size());
	return packed;
}

static AABB _get_ball_box(float p_radius) {
	return AABB(Vector3(-p_radius, -p_radius, -p_radius), Vector3(p_radius, p_radius, p_radius) * 2.0);
}

static double _get_angle(const double p_a[3], const double p_b[3]) {
	const double x = p_a[1] * p_b[2] - p_a[2] * p_b[1];
	const double y = p_a[2] * p_b[0] - p_a[0] * p_b[2];
	const double z = p_a[0] * p_b[1] - p_a[1] * p_b[0];
	return Math::atan2(Math::sqrt(x * x + y * y + z * z), p_a[0] * p_b[0] + p_a[1] * p_b[1] + p_a[2] * p_b[2]);
}

TEST_CASE("[VisbufCompactGeometry] Positions, uvs, normals and tangents stay within their steps") {
	const Source source = _make_ball(2.5f);
	const VisbufCompactGeometry::Packed packed = _pack(source, _get_ball_box(2.5f));

	double worst_position = 0.0;
	double worst_uv = 0.0;
	double worst_normal = 0.0;
	double worst_tangent = 0.0;
	double largest_step = 0.0;
	uint32_t wrong_signs = 0;
	uint32_t wrong_colors = 0;
	uint32_t wrong_corners = 0;
	uint32_t wrong_color_marks = 0;
	uint32_t wrong_bits = 0;
	for (uint32_t mi = 0; mi < packed.meshlets.size(); mi++) {
		const VisbufMeshletDescGpu &old_meshlet = source.meshlets[mi];
		const VisbufCompactMeshletGpu &meshlet = packed.meshlets[mi];
		REQUIRE(VisbufCompactGeometry::get_vertex_count(meshlet) == old_meshlet.vertex_count);
		REQUIRE(VisbufCompactGeometry::get_triangle_count(meshlet) == old_meshlet.triangle_count);
		const double step = VisbufCompactGeometry::get_position_step(meshlet);
		const double uv_step = VisbufCompactGeometry::get_uv_step(meshlet);
		largest_step = MAX(largest_step, step);
		for (uint32_t k = 0; k < 3u; k++) {
			const uint32_t bits = VisbufCompactGeometry::get_position_bits(meshlet, k);
			wrong_bits += bits < VisbufCompactGeometry::LEAST_POSITION_BITS || bits > VisbufCompactGeometry::MOST_POSITION_BITS ? 1u : 0u;
		}
		for (uint32_t i = 0; i < old_meshlet.vertex_count; i++) {
			const VisbufResidentVertexGpu &old_vertex = source.get_vertex(mi, i);
			const VisbufCompactVertex vertex = VisbufCompactGeometry::unpack_vertex(packed, meshlet, i);
			const float position[3] = { old_vertex.px, old_vertex.py, old_vertex.pz };
			double normal[3];
			double new_normal[3];
			double tangent[3];
			double new_tangent[3];
			for (uint32_t k = 0; k < 3u; k++) {
				worst_position = MAX(worst_position, Math::abs(double(vertex.position[k]) - double(position[k])) / step);
				normal[k] = double(position[k]) / 2.5;
				new_normal[k] = vertex.normal[k];
				new_tangent[k] = vertex.tangent[k];
			}
			for (uint32_t k = 0; k < 3u; k++) {
				tangent[k] = (k == 0u ? 1.0 : 0.0) - normal[0] * normal[k];
			}
			worst_uv = MAX(worst_uv, MAX(Math::abs(double(vertex.uv[0]) - double(old_vertex.u)), Math::abs(double(vertex.uv[1]) - double(old_vertex.v))) / uv_step);
			worst_normal = MAX(worst_normal, _get_angle(normal, new_normal));
			if (Math::abs(normal[0]) < 0.95) {
				worst_tangent = MAX(worst_tangent, _get_angle(tangent, new_tangent));
			}
			wrong_signs += (vertex.tangent_sign > 0.0f) != ((old_vertex.tangent_oct_sign & 0x80000000u) != 0u) ? 1u : 0u;
			wrong_colors += vertex.color_rgba8 != old_vertex.color_rgba8 ? 1u : 0u;
		}
		wrong_color_marks += VisbufCompactGeometry::has_color(meshlet) ? 0u : 1u;
		for (uint32_t c = 0; c < old_meshlet.triangle_count * 3u; c++) {
			wrong_corners += VisbufCompactGeometry::unpack_corner(packed.triangle_words.ptr(), meshlet, c / 3u, c % 3u) != source.triangles[old_meshlet.triangle_offset + c] ? 1u : 0u;
		}
		CHECK(memcmp(meshlet.lod_bounds, old_meshlet.lod_bounds, sizeof(meshlet.lod_bounds)) == 0);
		CHECK(memcmp(meshlet.parent_lod_bounds, old_meshlet.parent_lod_bounds, sizeof(meshlet.parent_lod_bounds)) == 0);
		CHECK(meshlet.lod_error == old_meshlet.lod_error);
		CHECK(meshlet.parent_error == old_meshlet.parent_error);
	}
	CHECK(largest_step <= VisbufCompactGeometry::COARSEST_USUAL_STEP);
	CHECK(worst_position <= 0.5001);
	CHECK(worst_uv <= 0.5001);
	CHECK(worst_normal < 0.0025);
	CHECK(worst_tangent < 0.02);
	CHECK(wrong_signs == 0u);
	CHECK(wrong_colors == 0u);
	CHECK(wrong_corners == 0u);
	CHECK(wrong_color_marks == 0u);
	CHECK(wrong_bits == 0u);
	HashSet<uint32_t> used;
	for (uint32_t number : source.numbers) {
		used.insert(number);
	}
	CHECK(packed.vertex_words.size() == used.size() * 5u);
	CHECK(packed.triangle_words.size() * 4u < source.triangles.size() + source.numbers.size() * 2u + source.meshlets.size() * 2u);

	Source white = source;
	for (VisbufResidentVertexGpu &vertex : white.vertices) {
		vertex.color_rgba8 = 0xFFFFFFFFu;
	}
	const VisbufCompactGeometry::Packed packed_white = _pack(white, _get_ball_box(2.5f));
	CHECK(packed_white.vertex_words.size() == used.size() * 4u);
	CHECK_FALSE(VisbufCompactGeometry::has_color(packed_white.meshlets[0]));
	CHECK(VisbufCompactGeometry::unpack_vertex(packed_white, packed_white.meshlets[0], 0).color_rgba8 == 0xFFFFFFFFu);
}

TEST_CASE("[VisbufCompactGeometry] Equal points stay equal in every cluster and surface of a model") {
	const Source ball = _make_ball(5.0f);
	const AABB box = _get_ball_box(5.0f);
	const VisbufCompactGeometry::Packed packed = _pack(ball, box);

	LocalVector<VisbufResidentVertexGpu> seen;
	LocalVector<VisbufCompactVertex> decoded;
	uint32_t shared = 0;
	uint32_t cracks = 0;
	for (uint32_t mi = 0; mi < packed.meshlets.size(); mi++) {
		const VisbufMeshletDescGpu &old_meshlet = ball.meshlets[mi];
		for (uint32_t i = 0; i < old_meshlet.vertex_count; i++) {
			const VisbufResidentVertexGpu &old_vertex = ball.get_vertex(mi, i);
			const VisbufCompactVertex vertex = VisbufCompactGeometry::unpack_vertex(packed, packed.meshlets[mi], i);
			bool found = false;
			for (uint32_t s = 0; s < seen.size() && !found; s++) {
				if (memcmp(&seen[s].px, &old_vertex.px, 3u * sizeof(float)) == 0) {
					found = true;
					shared++;
					cracks += memcmp(decoded[s].position, vertex.position, sizeof(vertex.position)) != 0 ? 1u : 0u;
				}
			}
			if (!found) {
				seen.push_back(old_vertex);
				decoded.push_back(vertex);
			}
		}
	}
	CHECK(shared > 0u);
	CHECK(cracks == 0u);

	Source part;
	LocalVector<VisbufResidentVertexGpu> corner_vertices;
	for (uint32_t i = 0; i < 3u; i++) {
		corner_vertices.push_back(ball.get_vertex(0, i));
	}
	const uint8_t corners[3] = { 0, 1, 2 };
	_add_cluster(part, corner_vertices, corners, 1u);
	const VisbufCompactGeometry::Packed packed_part = _pack(part, box);
	for (uint32_t i = 0; i < 3u; i++) {
		const VisbufCompactVertex whole = VisbufCompactGeometry::unpack_vertex(packed, packed.meshlets[0], i);
		const VisbufCompactVertex single = VisbufCompactGeometry::unpack_vertex(packed_part, packed_part.meshlets[0], i);
		CHECK(memcmp(whole.position, single.position, sizeof(whole.position)) == 0);
	}
}

TEST_CASE("[VisbufCompactGeometry] A surface with more corners than two bytes can count is split and stays whole") {
	Source source;
	const uint8_t corners[3] = { 0, 1, 2 };
	const uint32_t cluster_count = 1200u;
	for (uint32_t i = 0; i < 70000u; i++) {
		source.vertices.push_back(_make_vertex(Vector3(double(i % 300u) * 0.25 - 30.0, double(i / 300u) * 0.25, double(i % 7u)), Vector3(0, 0, 1), float(i % 300u) * 0.5f - 40.0f, float(i / 300u) * 0.5f));
	}
	for (uint32_t ci = 0; ci < cluster_count; ci++) {
		LocalVector<uint32_t> numbers;
		for (uint32_t i = 0; i < 64u; i++) {
			numbers.push_back((ci * 58u + i) % source.vertices.size());
		}
		_add_numbered_cluster(source, numbers, corners, 1u);
	}
	const VisbufCompactGeometry::Packed packed = _pack(source, AABB(Vector3(-30.0, 0.0, 0.0), Vector3(75.0, 59.0, 6.0)));
	uint32_t blocks = 1;
	uint32_t wrong = 0;
	for (uint32_t mi = 0; mi < packed.meshlets.size(); mi++) {
		blocks += mi > 0u && packed.meshlets[mi].vertex_offset != packed.meshlets[mi - 1u].vertex_offset ? 1u : 0u;
		for (uint32_t i = 0; i < 64u; i++) {
			const VisbufResidentVertexGpu &old_vertex = source.get_vertex(mi, i);
			const VisbufCompactVertex vertex = VisbufCompactGeometry::unpack_vertex(packed, packed.meshlets[mi], i);
			wrong += vertex.position[0] != old_vertex.px || vertex.position[1] != old_vertex.py || vertex.position[2] != old_vertex.pz || vertex.uv[0] != old_vertex.u || vertex.uv[1] != old_vertex.v ? 1u : 0u;
		}
	}
	CHECK(blocks == 2u);
	CHECK(wrong == 0u);
	CHECK(packed.vertex_words.size() < (source.vertices.size() + 128u) * 4u);
}

TEST_CASE("[VisbufCompactGeometry] Wide clusters keep the fine step") {
	for (const float size : { 0.05f, 3.0f, 200.0f, 1000.0f }) {
		Source source;
		LocalVector<VisbufResidentVertexGpu> vertices;
		const Vector3 normal(0, 0, -1);
		vertices.push_back(_make_vertex(Vector3(-0.31f * size, 0.017f * size, 0.0f), normal, 0.0f, 0.0f));
		vertices.push_back(_make_vertex(Vector3(0.69f * size, 0.017f * size, 0.0f), normal, 1.0f, 0.0f));
		vertices.push_back(_make_vertex(Vector3(0.69f * size, 0.41f * size, 0.0f), normal, 1.0f, 1.0f));
		vertices.push_back(_make_vertex(Vector3(-0.31f * size, 0.41f * size, 0.0f), normal, 0.0f, 1.0f));
		const uint8_t corners[6] = { 0, 1, 2, 0, 2, 3 };
		_add_cluster(source, vertices, corners, 2u);
		const AABB box(Vector3(-0.31f * size, 0.017f * size, 0.0f), Vector3(size, 0.393f * size, 0.0f));
		const VisbufCompactGeometry::Packed packed = _pack(source, box);
		const double step = VisbufCompactGeometry::get_position_step(packed.meshlets[0]);
		CHECK(step <= MAX(VisbufCompactGeometry::COARSEST_USUAL_STEP, double(size) * 2.01 / 2097150.0));
		for (uint32_t i = 0; i < 4u; i++) {
			const VisbufCompactVertex vertex = VisbufCompactGeometry::unpack_vertex(packed, packed.meshlets[0], i);
			CHECK(Math::abs(double(vertex.position[0]) - double(vertices[i].px)) <= step * 0.5001);
			CHECK(Math::abs(double(vertex.position[1]) - double(vertices[i].py)) <= step * 0.5001);
			CHECK(vertex.position[2] == 0.0f);
		}
	}
}

TEST_CASE("[VisbufCompactGeometry] Surfaces with growing boxes and neighbouring pieces still meet") {
	const uint8_t corners[3] = { 0, 1, 2 };
	for (const float width : { 0.7313f, 1.8288f, 3.6577f, 7.3151f }) {
		const float half = width * 0.5f;
		Source source;
		LocalVector<VisbufResidentVertexGpu> vertices;
		const Vector3 normal(0, 0, -1);
		vertices.push_back(_make_vertex(Vector3(half, -half, 0.0f), normal, 0.0f, 0.0f));
		vertices.push_back(_make_vertex(Vector3(half, half, 0.0f), normal, 1.0f, 0.0f));
		vertices.push_back(_make_vertex(Vector3(-half, half, 0.0f), normal, 1.0f, 1.0f));
		_add_cluster(source, vertices, corners, 1u);
		const VisbufCompactGeometry::Packed first = _pack(source, AABB(Vector3(-half, -half, 0.0f), Vector3(width, width, 0.0f)));
		const VisbufCompactGeometry::Packed grown = _pack(source, _get_ball_box(3.95f));
		CHECK(VisbufCompactGeometry::get_position_step(first.meshlets[0]) == VisbufCompactGeometry::get_position_step(grown.meshlets[0]));
		for (uint32_t i = 0; i < 3u; i++) {
			const VisbufCompactVertex a = VisbufCompactGeometry::unpack_vertex(first, first.meshlets[0], i);
			const VisbufCompactVertex b = VisbufCompactGeometry::unpack_vertex(grown, grown.meshlets[0], i);
			CHECK(memcmp(a.position, b.position, sizeof(a.position)) == 0);
			CHECK(2.0 * Math::abs(double(a.position[0]) - double(vertices[i].px)) <= VisbufCompactGeometry::COARSEST_USUAL_STEP);
		}
	}
}

TEST_CASE("[VisbufCompactGeometry] Spheres hold their clusters and cones never hide a front face") {
	const Source source = _make_ball(5.0f);
	const VisbufCompactGeometry::Packed packed = _pack(source, _get_ball_box(5.0f));
	uint32_t outside = 0;
	uint32_t dropped = 0;
	uint32_t wrongly_dropped = 0;
	for (uint32_t mi = 0; mi < packed.meshlets.size(); mi++) {
		const VisbufCompactMeshletGpu &meshlet = packed.meshlets[mi];
		const uint32_t vertex_count = VisbufCompactGeometry::get_vertex_count(meshlet);
		LocalVector<Vector3> points;
		float sphere[4];
		VisbufCompactGeometry::get_bound_sphere(meshlet, sphere);
		for (uint32_t i = 0; i < vertex_count; i++) {
			const VisbufCompactVertex vertex = VisbufCompactGeometry::unpack_vertex(packed, meshlet, i);
			points.push_back(Vector3(vertex.position[0], vertex.position[1], vertex.position[2]));
			outside += points[i].distance_to(Vector3(sphere[0], sphere[1], sphere[2])) > sphere[3] ? 1u : 0u;
		}
		for (int32_t look = 0; look < 125; look++) {
			const Vector3 camera = Vector3(look % 5 - 2, (look / 5) % 5 - 2, look / 25 - 2) * 4.3;
			if (!VisbufCompactGeometry::faces_away(meshlet, camera)) {
				continue;
			}
			dropped++;
			for (uint32_t t = 0; t < VisbufCompactGeometry::get_triangle_count(meshlet); t++) {
				const Vector3 a = points[VisbufCompactGeometry::unpack_corner(packed.triangle_words.ptr(), meshlet, t, 0u)];
				const Vector3 b = points[VisbufCompactGeometry::unpack_corner(packed.triangle_words.ptr(), meshlet, t, 1u)];
				const Vector3 c = points[VisbufCompactGeometry::unpack_corner(packed.triangle_words.ptr(), meshlet, t, 2u)];
				wrongly_dropped += (c - a).cross(b - a).dot(a - camera) < 0.0 ? 1u : 0u;
			}
		}
	}
	CHECK(outside == 0u);
	CHECK(dropped > 0u);
	CHECK(wrongly_dropped == 0u);
}

TEST_CASE("[VisbufCompactGeometry] A flat cluster has a cone, a closed and a two-sided one have none") {
	const AABB box(Vector3(0, 0, 0), Vector3(1, 1, 1));
	LocalVector<VisbufResidentVertexGpu> vertices;
	for (uint32_t i = 0; i < 8u; i++) {
		vertices.push_back(_make_vertex(Vector3(i & 1u, (i >> 1u) & 1u, (i >> 2u) & 1u), Vector3(0, 0, 1), 0.0f, 0.0f));
	}
	const uint8_t closed[36] = {
		0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5,
		0, 4, 5, 0, 5, 1, 2, 3, 7, 2, 7, 6,
		0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3
	};
	const uint8_t flat[6] = { 0, 1, 3, 0, 3, 2 };
	const uint8_t two_sided[12] = { 0, 1, 3, 0, 3, 2, 0, 3, 1, 0, 2, 3 };
	Source source;
	_add_cluster(source, vertices, closed, 12u);
	_add_cluster(source, vertices, flat, 2u);
	_add_cluster(source, vertices, two_sided, 4u);
	const VisbufCompactGeometry::Packed packed = _pack(source, box);
	CHECK_FALSE(VisbufCompactGeometry::has_cone(packed.meshlets[0]));
	CHECK(VisbufCompactGeometry::has_cone(packed.meshlets[1]));
	CHECK_FALSE(VisbufCompactGeometry::has_cone(packed.meshlets[2]));

	CHECK(VisbufCompactGeometry::faces_away(packed.meshlets[1], Vector3(0.5, 0.5, 9.0)));
	CHECK_FALSE(VisbufCompactGeometry::faces_away(packed.meshlets[1], Vector3(0.5, 0.5, -9.0)));
	for (const float height : { -9.0f, 9.0f }) {
		CHECK_FALSE(VisbufCompactGeometry::faces_away(packed.meshlets[0], Vector3(0.5, 0.5, height)));
		CHECK_FALSE(VisbufCompactGeometry::faces_away(packed.meshlets[2], Vector3(0.5, 0.5, height)));
	}
}

} // namespace TestVisbufCompactGeometry

#endif
