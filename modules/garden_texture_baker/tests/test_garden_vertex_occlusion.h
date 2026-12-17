/**************************************************************************/
/*  test_garden_vertex_occlusion.h                                        */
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

#include "tests/test_macros.h"

#include "modules/garden_texture_baker/baker_vertex_occlusion.h"

#include <cmath>
#include <limits>

namespace TestGardenVertexOcclusion {

struct SimpleMesh {
	PackedVector3Array positions;
	PackedVector3Array normals;
	PackedInt32Array indices;
};

static void append_grid_plane(
		SimpleMesh &r_m,
		int p_grid,
		float p_size,
		bool p_vertical_wall) {
	const int start = static_cast<int>(r_m.positions.size());
	const Vector3 nrm = p_vertical_wall ? Vector3(1, 0, 0) : Vector3(0, 1, 0);
	for (int j = 0; j <= p_grid; j++) {
		for (int i = 0; i <= p_grid; i++) {
			const float u = p_size * static_cast<float>(i) / static_cast<float>(p_grid);
			const float v = p_size * static_cast<float>(j) / static_cast<float>(p_grid);
			const Vector3 pos = p_vertical_wall ? Vector3(0, v, -u) : Vector3(u, 0, -v);
			r_m.positions.push_back(pos);
			r_m.normals.push_back(nrm);
		}
	}
	for (int j = 0; j < p_grid; j++) {
		for (int i = 0; i < p_grid; i++) {
			const int a = start + j * (p_grid + 1) + i;
			const int b = a + 1;
			const int c = a + p_grid + 1;
			const int d = c + 1;
			// Godot clockwise front-face winding matching PersistentAoChecks.CreaseMesh.
			r_m.indices.push_back(a);
			r_m.indices.push_back(c);
			r_m.indices.push_back(b);
			r_m.indices.push_back(b);
			r_m.indices.push_back(c);
			r_m.indices.push_back(d);
		}
	}
}

static void append_inward_quad(SimpleMesh &r_m, const Vector3 p_q[4], const Vector3 &p_n) {
	const int base = static_cast<int>(r_m.positions.size());
	for (int i = 0; i < 4; i++) {
		r_m.positions.push_back(p_q[i]);
		r_m.normals.push_back(p_n);
	}
	// CW when viewed from inside (along -p_n).
	r_m.indices.push_back(base + 0);
	r_m.indices.push_back(base + 1);
	r_m.indices.push_back(base + 2);
	r_m.indices.push_back(base + 0);
	r_m.indices.push_back(base + 2);
	r_m.indices.push_back(base + 3);
}

static SimpleMesh make_inward_box(float p_s) {
	SimpleMesh m;
	const Vector3 q_bot[4] = { { 0, 0, 0 }, { 0, 0, -p_s }, { p_s, 0, -p_s }, { p_s, 0, 0 } };
	const Vector3 q_top[4] = { { 0, p_s, 0 }, { p_s, p_s, 0 }, { p_s, p_s, -p_s }, { 0, p_s, -p_s } };
	const Vector3 q_left[4] = { { 0, 0, 0 }, { 0, p_s, 0 }, { 0, p_s, -p_s }, { 0, 0, -p_s } };
	const Vector3 q_right[4] = { { p_s, 0, 0 }, { p_s, 0, -p_s }, { p_s, p_s, -p_s }, { p_s, p_s, 0 } };
	const Vector3 q_back[4] = { { 0, 0, -p_s }, { 0, p_s, -p_s }, { p_s, p_s, -p_s }, { p_s, 0, -p_s } };
	const Vector3 q_front[4] = { { 0, 0, 0 }, { p_s, 0, 0 }, { p_s, p_s, 0 }, { 0, p_s, 0 } };
	append_inward_quad(m, q_bot, Vector3(0, 1, 0));
	append_inward_quad(m, q_top, Vector3(0, -1, 0));
	append_inward_quad(m, q_left, Vector3(1, 0, 0));
	append_inward_quad(m, q_right, Vector3(-1, 0, 0));
	append_inward_quad(m, q_back, Vector3(0, 0, 1));
	append_inward_quad(m, q_front, Vector3(0, 0, -1));
	return m;
}

TEST_CASE("[GardenTextureBaker] Vertex occlusion open plane is unoccluded") {
	SimpleMesh plane;
	append_grid_plane(plane, 4, 2.0f, false);
	const PackedFloat32Array occ = GardenBaker::bake_vertex_occlusion(plane.positions, plane.normals, plane.indices);
	REQUIRE(occ.size() == plane.positions.size());
	for (int i = 0; i < occ.size(); i++) {
		CHECK(occ[i] >= 0.99f);
		CHECK(occ[i] <= 1.0f);
	}
}

TEST_CASE("[GardenTextureBaker] Vertex occlusion darkens 90-degree crease and closed box") {
	SimpleMesh crease;
	append_grid_plane(crease, 12, 2.0f, false);
	append_grid_plane(crease, 12, 2.0f, true);
	const PackedFloat32Array occ = GardenBaker::bake_vertex_occlusion(crease.positions, crease.normals, crease.indices);
	REQUIRE(occ.size() == crease.positions.size());

	// Vertex at (0, 0, -1) on floor is inside the crease; vertex at (2, 0, -1) is far from wall.
	const int crease_idx = 6 * 13 + 0;
	const int open_idx = 6 * 13 + 12;
	CHECK(occ[crease_idx] < 0.78f);
	CHECK(occ[open_idx] > 0.98f);

	const SimpleMesh box = make_inward_box(1.0f);
	Dictionary opts;
	opts["radius"] = 2.0f;
	const PackedFloat32Array box_occ = GardenBaker::bake_vertex_occlusion(box.positions, box.normals, box.indices, opts);
	REQUIRE(box_occ.size() == box.positions.size());
	for (int i = 0; i < box_occ.size(); i++) {
		CHECK(box_occ[i] < 0.55f);
	}
}

static PackedByteArray make_byte_pair(uint8_t p_v) {
	PackedByteArray out;
	out.push_back(p_v);
	out.push_back(p_v);
	return out;
}

TEST_CASE("[GardenTextureBaker] Vertex occlusion respects two-sided, alpha-tested, and transmissive flags") {
	SimpleMesh floor_m;
	append_grid_plane(floor_m, 2, 2.0f, false);

	// Ceiling directly above floor at y=0.25 with upward-facing CW winding (back face faces floor).
	PackedVector3Array ceiling;
	ceiling.push_back(Vector3(0, 0.25f, 0));
	ceiling.push_back(Vector3(0, 0.25f, -2));
	ceiling.push_back(Vector3(2, 0.25f, 0));
	ceiling.push_back(Vector3(2, 0.25f, 0));
	ceiling.push_back(Vector3(0, 0.25f, -2));
	ceiling.push_back(Vector3(2, 0.25f, -2));

	Dictionary base_opts;
	base_opts["radius"] = 1.0f;
	base_opts["occluder_corners"] = ceiling;

	// Single-sided backface does not occlude.
	const PackedFloat32Array single = GardenBaker::bake_vertex_occlusion(floor_m.positions, floor_m.normals, floor_m.indices, base_opts);
	REQUIRE(single.size() == floor_m.positions.size());
	CHECK(single[4] > 0.99f);

	// Two-sided opaque ceiling strongly occludes center floor vertex.
	Dictionary opts_2s = base_opts.duplicate();
	opts_2s["occluder_flags"] = make_byte_pair(GardenBaker::OCC_FLAG_TWO_SIDED);
	const PackedFloat32Array opaque_2s = GardenBaker::bake_vertex_occlusion(floor_m.positions, floor_m.normals, floor_m.indices, opts_2s);
	CHECK(opaque_2s[4] < 0.65f);

	// Alpha-tested two-sided ceiling partially occludes (strictly between opaque and open).
	Dictionary opts_at = base_opts.duplicate();
	opts_at["occluder_flags"] = make_byte_pair(GardenBaker::OCC_FLAG_TWO_SIDED | GardenBaker::OCC_FLAG_ALPHA_TESTED);
	const PackedFloat32Array alpha_2s = GardenBaker::bake_vertex_occlusion(floor_m.positions, floor_m.normals, floor_m.indices, opts_at);
	CHECK(alpha_2s[4] > opaque_2s[4] + 0.10f);
	CHECK(alpha_2s[4] < single[4] - 0.10f);

	// Transmissive ceiling with low opacity occludes less than high opacity.
	const PackedByteArray flags_tr = make_byte_pair(GardenBaker::OCC_FLAG_TWO_SIDED | GardenBaker::OCC_FLAG_TRANSMISSIVE);
	Dictionary opts_lo = base_opts.duplicate();
	opts_lo["occluder_flags"] = flags_tr;
	opts_lo["occluder_opacity"] = make_byte_pair(64);
	Dictionary opts_hi = base_opts.duplicate();
	opts_hi["occluder_flags"] = flags_tr;
	opts_hi["occluder_opacity"] = make_byte_pair(192);
	const PackedFloat32Array tr_lo = GardenBaker::bake_vertex_occlusion(floor_m.positions, floor_m.normals, floor_m.indices, opts_lo);
	const PackedFloat32Array tr_hi = GardenBaker::bake_vertex_occlusion(floor_m.positions, floor_m.normals, floor_m.indices, opts_hi);
	CHECK(tr_lo[4] > tr_hi[4] + 0.08f);
}

TEST_CASE("[GardenTextureBaker] Vertex occlusion handles empty, degenerate, and malformed inputs") {
	CHECK(GardenBaker::bake_vertex_occlusion(PackedVector3Array(), PackedVector3Array(), PackedInt32Array()).is_empty());
	CHECK(GardenBaker::bake_vertex_occlusion_batch(Array()).is_empty());

	// Unreferenced vertices + empty explicit occluders -> open (1.0).
	PackedVector3Array pts;
	pts.push_back(Vector3(0, 0, 0));
	pts.push_back(Vector3(1, 0, 0));
	Dictionary empty_occ;
	empty_occ["occluder_corners"] = PackedVector3Array();
	const PackedFloat32Array open_pts = GardenBaker::bake_vertex_occlusion(pts, PackedVector3Array(), PackedInt32Array(), empty_occ);
	REQUIRE(open_pts.size() == 2);
	CHECK(open_pts[0] == doctest::Approx(1.0f));
	CHECK(open_pts[1] == doctest::Approx(1.0f));

	// Degenerate zero-area triangle, out-of-range index, zero normal, and NaN position.
	PackedVector3Array bad_pos;
	bad_pos.push_back(Vector3(0, 0, 0));
	bad_pos.push_back(Vector3(0, 0, 0));
	bad_pos.push_back(Vector3(std::numeric_limits<float>::quiet_NaN(), 0, 0));
	PackedVector3Array bad_nrm;
	bad_nrm.push_back(Vector3(0, 0, 0));
	PackedInt32Array bad_idx;
	bad_idx.push_back(0);
	bad_idx.push_back(1);
	bad_idx.push_back(0);
	bad_idx.push_back(-1);
	bad_idx.push_back(99);
	bad_idx.push_back(0);
	const PackedFloat32Array safe = GardenBaker::bake_vertex_occlusion(bad_pos, bad_nrm, bad_idx);
	REQUIRE(safe.size() == 3);
	for (int i = 0; i < 3; i++) {
		CHECK(std::isfinite(safe[i]));
		CHECK(safe[i] >= 0.0f);
		CHECK(safe[i] <= 1.0f);
	}
}

TEST_CASE("[GardenTextureBaker] Vertex occlusion parallel, serial, and SAH parity") {
	SimpleMesh crease;
	append_grid_plane(crease, 16, 2.0f, false); // 512 tris
	append_grid_plane(crease, 16, 2.0f, true); // +512 tris => 1024 tris (> parallel threshold)

	Dictionary opts_ser;
	opts_ser["parallel"] = false;
	Dictionary opts_par;
	opts_par["parallel"] = true;
	Dictionary opts_sah;
	opts_sah["parallel"] = true;
	opts_sah["surface_area_splits"] = true;

	const PackedFloat32Array ser = GardenBaker::bake_vertex_occlusion(crease.positions, crease.normals, crease.indices, opts_ser);
	const PackedFloat32Array par = GardenBaker::bake_vertex_occlusion(crease.positions, crease.normals, crease.indices, opts_par);
	const PackedFloat32Array sah = GardenBaker::bake_vertex_occlusion(crease.positions, crease.normals, crease.indices, opts_sah);
	REQUIRE(ser.size() == crease.positions.size());
	REQUIRE(par.size() == ser.size());
	REQUIRE(sah.size() == ser.size());
	for (int i = 0; i < ser.size(); i++) {
		CHECK(par[i] == ser[i]);
		CHECK(std::fabs(sah[i] - ser[i]) < 1e-5f);
	}
}

TEST_CASE("[GardenTextureBaker] Vertex occlusion multi-shape batch shares BVH and packs RGBA8") {
	SimpleMesh floor_s, wall_s;
	append_grid_plane(floor_s, 6, 2.0f, false);
	append_grid_plane(wall_s, 6, 2.0f, true);
	Dictionary d_floor, d_wall;
	d_floor["positions"] = floor_s.positions;
	d_floor["normals"] = floor_s.normals;
	d_floor["indices"] = floor_s.indices;
	d_floor["is_occluder"] = true;
	d_wall["positions"] = wall_s.positions;
	d_wall["normals"] = wall_s.normals;
	d_wall["indices"] = wall_s.indices;
	d_wall["is_occluder"] = true;

	Array shapes;
	shapes.push_back(d_floor);
	shapes.push_back(d_wall);
	Dictionary nif_spec;
	nif_spec["shapes"] = shapes;
	nif_spec["output_rgba8"] = true;

	Array specs;
	specs.push_back(nif_spec);
	const Array batch_res = GardenBaker::bake_vertex_occlusion_batch(specs);
	REQUIRE(batch_res.size() == 1);
	const Array shape_res = batch_res[0];
	REQUIRE(shape_res.size() == 2);
	const PackedByteArray floor_rgba = shape_res[0];
	REQUIRE(floor_rgba.size() == floor_s.positions.size() * 4);
	// Check neutral tint G=B=A=128 and crease darker than open edge.
	CHECK(floor_rgba[1] == GardenBaker::OCC_NEUTRAL_TINT);
	CHECK(floor_rgba[2] == GardenBaker::OCC_NEUTRAL_TINT);
	CHECK(floor_rgba[3] == GardenBaker::OCC_NEUTRAL_TINT);
	const uint8_t crease_r = floor_rgba[(3 * 7 + 0) * 4];
	const uint8_t open_r = floor_rgba[(3 * 7 + 6) * 4];
	CHECK(crease_r < 200);
	CHECK(open_r >= 250);
}

} // namespace TestGardenVertexOcclusion
