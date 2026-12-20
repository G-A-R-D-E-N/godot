/**************************************************************************/
/*  test_room_portal.h                                                    */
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

#include "GardenCore/baker/baker_room_portal.h"

#include "tests/test_macros.h"

#include <cstdint>

namespace TestRoomPortal {

struct TriMeshBuilder {
	PackedFloat32Array tri_verts;
	PackedInt32Array tri_surfs;

	void add_tri(const Vector3 &p_a, const Vector3 &p_b, const Vector3 &p_c, int32_t p_surface) {
		tri_verts.push_back(float(p_a.x));
		tri_verts.push_back(float(p_a.y));
		tri_verts.push_back(float(p_a.z));
		tri_verts.push_back(float(p_b.x));
		tri_verts.push_back(float(p_b.y));
		tri_verts.push_back(float(p_b.z));
		tri_verts.push_back(float(p_c.x));
		tri_verts.push_back(float(p_c.y));
		tri_verts.push_back(float(p_c.z));
		tri_surfs.push_back(p_surface);
	}

	void add_quad(const Vector3 *p_v, int32_t p_surface) {
		add_tri(p_v[0], p_v[1], p_v[2], p_surface);
		add_tri(p_v[0], p_v[2], p_v[3], p_surface);
	}

	// Emits inward-facing (front-facing from interior) box walls with optional +X face skip.
	void add_inward_box(const Vector3 &p_min, const Vector3 &p_max, int32_t p_surface, bool p_skip_pos_x = false) {
		const float x0 = float(p_min.x), y0 = float(p_min.y), z0 = float(p_min.z);
		const float x1 = float(p_max.x), y1 = float(p_max.y), z1 = float(p_max.z);
		if (!p_skip_pos_x) {
			const Vector3 q[4] = { { x1, y0, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x1, y0, z1 } };
			add_quad(q, p_surface);
		}
		{
			const Vector3 q[4] = { { x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z1 }, { x0, y1, z0 } };
			add_quad(q, p_surface);
		}
		{
			const Vector3 q[4] = { { x0, y1, z0 }, { x0, y1, z1 }, { x1, y1, z1 }, { x1, y1, z0 } };
			add_quad(q, p_surface);
		}
		{
			const Vector3 q[4] = { { x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 } };
			add_quad(q, p_surface);
		}
		{
			const Vector3 q[4] = { { x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { x0, y1, z1 } };
			add_quad(q, p_surface);
		}
		{
			const Vector3 q[4] = { { x0, y0, z0 }, { x0, y1, z0 }, { x1, y1, z0 }, { x1, y0, z0 } };
			add_quad(q, p_surface);
		}
	}
};

static void push_box(PackedFloat32Array &r_boxes, const Vector3 &p_centre, const Vector3 &p_half) {
	r_boxes.push_back(float(p_centre.x));
	r_boxes.push_back(float(p_centre.y));
	r_boxes.push_back(float(p_centre.z));
	r_boxes.push_back(0.0f);
	r_boxes.push_back(0.0f);
	r_boxes.push_back(0.0f);
	r_boxes.push_back(1.0f);
	r_boxes.push_back(float(p_half.x));
	r_boxes.push_back(float(p_half.y));
	r_boxes.push_back(float(p_half.z));
}

TEST_CASE("[GardenBaker] RoomPortal rejects invalid specs") {
	Dictionary empty_spec;
	CHECK_FALSE(bool(GardenBaker::bake_room_leaks_v1(empty_spec).get("ok", false)));

	PackedFloat32Array bad_boxes;
	bad_boxes.push_back(0.0f);
	bad_boxes.push_back(0.0f);
	bad_boxes.push_back(0.0f);
	Dictionary short_spec;
	short_spec["room_boxes"] = bad_boxes;
	CHECK_FALSE(bool(GardenBaker::bake_room_leaks_v1(short_spec).get("ok", false)));

	PackedFloat32Array zero_quat;
	for (int i = 0; i < 10; i++) {
		zero_quat.push_back(i >= 7 ? 1.0f : 0.0f);
	}
	Dictionary zero_q_spec;
	zero_q_spec["room_boxes"] = zero_quat;
	CHECK_FALSE(bool(GardenBaker::bake_room_leaks_v1(zero_q_spec).get("ok", false)));

	PackedFloat32Array good_room;
	push_box(good_room, Vector3(0, 0, 0), Vector3(2, 2, 2));
	PackedFloat32Array pts;
	pts.push_back(0.0f);
	pts.push_back(0.0f);
	pts.push_back(0.0f);
	PackedInt32Array bad_pt_rooms;
	bad_pt_rooms.push_back(1);
	Dictionary bad_cand_spec;
	bad_cand_spec["room_boxes"] = good_room;
	bad_cand_spec["candidate_points"] = pts;
	bad_cand_spec["candidate_rooms"] = bad_pt_rooms;
	CHECK_FALSE(bool(GardenBaker::bake_room_leaks_v1(bad_cand_spec).get("ok", false)));
}

TEST_CASE("[GardenBaker] RoomPortal sealed room has zero leaks and open room falls back to all rooms") {
	PackedFloat32Array rooms;
	push_box(rooms, Vector3(0, 0, 0), Vector3(2, 2, 2));
	push_box(rooms, Vector3(10, 0, 0), Vector3(2, 2, 2));

	TriMeshBuilder mesh;
	mesh.add_inward_box(Vector3(-2, -2, -2), Vector3(2, 2, 2), 0);
	const Vector3 prop_quad[4] = { { 10, -1, -1 }, { 10, 1, -1 }, { 10, 1, 1 }, { 10, -1, 1 } };
	mesh.add_quad(prop_quad, 1);

	PackedInt32Array surf_objs;
	surf_objs.push_back(-1);
	surf_objs.push_back(0);
	PackedInt32Array surf_flags;
	surf_flags.push_back(1 | 4);
	surf_flags.push_back(1 | 2 | 4);

	PackedInt32Array obj_offsets;
	obj_offsets.push_back(0);
	obj_offsets.push_back(1);
	PackedInt32Array obj_rooms;
	obj_rooms.push_back(1);

	Dictionary spec;
	spec["room_boxes"] = rooms;
	spec["triangle_vertices"] = mesh.tri_verts;
	spec["triangle_surfaces"] = mesh.tri_surfs;
	spec["surface_objects"] = surf_objs;
	spec["surface_flags"] = surf_flags;
	spec["object_room_offsets"] = obj_offsets;
	spec["object_rooms"] = obj_rooms;
	spec["spacing"] = 2.0f;
	spec["sample_budget"] = 27;
	spec["directions"] = 64;
	spec["max_threads"] = 2;

	const Dictionary res = GardenBaker::bake_room_leaks_v1(spec);
	REQUIRE(bool(res.get("ok", false)));
	CHECK(int64_t(res.get("empty_rooms", -1)) == 1);
	CHECK(int64_t(res.get("triangles", -1)) == 14);
	const PackedInt32Array samples = res.get("samples", PackedInt32Array());
	REQUIRE(samples.size() == 2);
	CHECK(samples[0] > 0);
	CHECK(samples[1] == 0);

	const Array leaks = res.get("leaks", Array());
	REQUIRE(leaks.size() == 2);
	CHECK(PackedInt32Array(leaks[0]).is_empty());
	const PackedInt32Array room1_leaks = leaks[1];
	REQUIRE(room1_leaks.size() == 1);
	CHECK(room1_leaks[0] == 0);
	CHECK(int64_t(res.get("pairs", -1)) == 1);
}

TEST_CASE("[GardenBaker] RoomPortal portal gate blocks leak while unportaled gap leaks") {
	PackedFloat32Array rooms;
	push_box(rooms, Vector3(-2, 0, 0), Vector3(2, 2, 2));
	push_box(rooms, Vector3(4, 0, 0), Vector3(2, 2, 2));

	TriMeshBuilder mesh;
	mesh.add_inward_box(Vector3(-4, -2, -2), Vector3(0, 2, 2), 0, true);
	mesh.add_inward_box(Vector3(2, -2, -2), Vector3(6, 2, 2), 0);
	const Vector3 target[4] = { { 4, -1, -1 }, { 4, -1, 1 }, { 4, 1, 1 }, { 4, 1, -1 } };
	mesh.add_quad(target, 1);

	PackedInt32Array surf_objs;
	surf_objs.push_back(-1);
	surf_objs.push_back(0);
	PackedInt32Array surf_flags;
	surf_flags.push_back(1 | 4);
	surf_flags.push_back(1 | 2 | 4);
	PackedInt32Array obj_offsets;
	obj_offsets.push_back(0);
	obj_offsets.push_back(1);
	PackedInt32Array obj_rooms;
	obj_rooms.push_back(1);

	PackedFloat32Array cands;
	cands.push_back(-2.0f);
	cands.push_back(0.0f);
	cands.push_back(0.0f);
	cands.push_back(4.0f);
	cands.push_back(0.0f);
	cands.push_back(0.0f);
	PackedInt32Array cand_rooms;
	cand_rooms.push_back(0);
	cand_rooms.push_back(1);

	PackedFloat32Array dirs;
	dirs.push_back(1.0f);
	dirs.push_back(0.0f);
	dirs.push_back(0.0f);

	Dictionary unportaled;
	unportaled["room_boxes"] = rooms;
	unportaled["candidate_points"] = cands;
	unportaled["candidate_rooms"] = cand_rooms;
	unportaled["filter_inside"] = false;
	unportaled["ray_directions"] = dirs;
	unportaled["triangle_vertices"] = mesh.tri_verts;
	unportaled["triangle_surfaces"] = mesh.tri_surfs;
	unportaled["surface_objects"] = surf_objs;
	unportaled["surface_flags"] = surf_flags;
	unportaled["object_room_offsets"] = obj_offsets;
	unportaled["object_rooms"] = obj_rooms;

	const Dictionary res_leak = GardenBaker::bake_room_leaks_v1(unportaled);
	REQUIRE(bool(res_leak.get("ok", false)));
	const Array leaks_open = res_leak.get("leaks", Array());
	REQUIRE(leaks_open.size() == 2);
	const PackedInt32Array r0_open = leaks_open[0];
	REQUIRE(r0_open.size() == 1);
	CHECK(r0_open[0] == 1);

	PackedFloat32Array portals;
	push_box(portals, Vector3(0, 0, 0), Vector3(0.25f, 2, 2));
	PackedInt32Array gate_rooms;
	gate_rooms.push_back(0);
	gate_rooms.push_back(0);

	Dictionary portaled = unportaled;
	portaled["portal_boxes"] = portals;
	portaled["portal_gate_rooms"] = gate_rooms;

	const Dictionary res_gated = GardenBaker::bake_room_leaks_v1(portaled);
	REQUIRE(bool(res_gated.get("ok", false)));
	const Array leaks_gated = res_gated.get("leaks", Array());
	REQUIRE(leaks_gated.size() == 2);
	CHECK(PackedInt32Array(leaks_gated[0]).is_empty());
	CHECK(PackedInt32Array(leaks_gated[1]).is_empty());
}

TEST_CASE("[GardenBaker] RoomPortal crossing non-blocking surface before portal still propagates leak") {
	PackedFloat32Array rooms;
	push_box(rooms, Vector3(-2, 0, 0), Vector3(2, 2, 2));
	push_box(rooms, Vector3(4, 0, 0), Vector3(2, 2, 2));

	TriMeshBuilder mesh;
	const Vector3 pane[4] = { { -1, -1, -1 }, { -1, -1, 1 }, { -1, 1, 1 }, { -1, 1, -1 } };
	mesh.add_quad(pane, 0);
	const Vector3 target[4] = { { 4, -1, -1 }, { 4, -1, 1 }, { 4, 1, 1 }, { 4, 1, -1 } };
	mesh.add_quad(target, 1);

	PackedInt32Array surf_objs;
	surf_objs.push_back(-1);
	surf_objs.push_back(0);
	PackedInt32Array surf_flags;
	surf_flags.push_back(1 | 2); // non-blocking surface at x = -1 before portal at x = 0
	surf_flags.push_back(1 | 2 | 4);
	PackedInt32Array obj_offsets;
	obj_offsets.push_back(0);
	obj_offsets.push_back(1);
	PackedInt32Array obj_rooms;
	obj_rooms.push_back(1);

	PackedFloat32Array portals;
	push_box(portals, Vector3(0, 0, 0), Vector3(0.25f, 2, 2));
	PackedInt32Array gate_rooms;
	gate_rooms.push_back(0);
	gate_rooms.push_back(0);

	PackedFloat32Array cands;
	cands.push_back(-2.0f);
	cands.push_back(0.0f);
	cands.push_back(0.0f);
	cands.push_back(4.0f);
	cands.push_back(0.0f);
	cands.push_back(0.0f);
	PackedInt32Array cand_rooms;
	cand_rooms.push_back(0);
	cand_rooms.push_back(1);

	PackedFloat32Array dirs;
	dirs.push_back(1.0f);
	dirs.push_back(0.0f);
	dirs.push_back(0.0f);

	Dictionary spec;
	spec["room_boxes"] = rooms;
	spec["portal_boxes"] = portals;
	spec["portal_gate_rooms"] = gate_rooms;
	spec["candidate_points"] = cands;
	spec["candidate_rooms"] = cand_rooms;
	spec["filter_inside"] = false;
	spec["ray_directions"] = dirs;
	spec["triangle_vertices"] = mesh.tri_verts;
	spec["triangle_surfaces"] = mesh.tri_surfs;
	spec["surface_objects"] = surf_objs;
	spec["surface_flags"] = surf_flags;
	spec["object_room_offsets"] = obj_offsets;
	spec["object_rooms"] = obj_rooms;

	const Dictionary res = GardenBaker::bake_room_leaks_v1(spec);
	REQUIRE(bool(res.get("ok", false)));
	const Array leaks = res.get("leaks", Array());
	REQUIRE(leaks.size() == 2);
	const PackedInt32Array r0 = leaks[0];
	REQUIRE(r0.size() == 1);
	CHECK(r0[0] == 1);
}

TEST_CASE("[GardenBaker] RoomPortal multi-threaded trace matches single-threaded trace") {
	PackedFloat32Array rooms;
	push_box(rooms, Vector3(-2, 0, 0), Vector3(2, 2, 2));
	push_box(rooms, Vector3(4, 0, 0), Vector3(2, 2, 2));

	TriMeshBuilder mesh;
	mesh.add_inward_box(Vector3(-4, -2, -2), Vector3(0, 2, 2), 0, true);
	mesh.add_inward_box(Vector3(2, -2, -2), Vector3(6, 2, 2), 1);

	PackedInt32Array surf_objs;
	surf_objs.push_back(-1);
	surf_objs.push_back(0);
	PackedInt32Array surf_flags;
	surf_flags.push_back(1 | 4);
	surf_flags.push_back(1 | 2 | 4);
	PackedInt32Array obj_offsets;
	obj_offsets.push_back(0);
	obj_offsets.push_back(1);
	PackedInt32Array obj_rooms;
	obj_rooms.push_back(1);

	Dictionary spec;
	spec["room_boxes"] = rooms;
	spec["triangle_vertices"] = mesh.tri_verts;
	spec["triangle_surfaces"] = mesh.tri_surfs;
	spec["surface_objects"] = surf_objs;
	spec["surface_flags"] = surf_flags;
	spec["object_room_offsets"] = obj_offsets;
	spec["object_rooms"] = obj_rooms;
	spec["spacing"] = 1.25f;
	spec["sample_budget"] = 64;
	spec["directions"] = 128;
	spec["max_threads"] = 1;

	const Dictionary single = GardenBaker::bake_room_leaks_v1(spec);
	spec["max_threads"] = 4;
	const Dictionary multi = GardenBaker::bake_room_leaks_v1(spec);

	REQUIRE(bool(single.get("ok", false)));
	REQUIRE(bool(multi.get("ok", false)));
	CHECK(single.get("samples", PackedInt32Array()) == multi.get("samples", PackedInt32Array()));
	CHECK(int64_t(single.get("rays", 0)) == int64_t(multi.get("rays", 0)));
	CHECK(int64_t(single.get("pairs", -1)) == int64_t(multi.get("pairs", -2)));
	CHECK(single.get("leaks", Array()) == multi.get("leaks", Array()));
}

TEST_CASE("[GardenBaker] RoomPortal supports indexed vertices, portal_ends, and inferred portal overlap") {
	PackedFloat32Array rooms;
	push_box(rooms, Vector3(-2, 0, 0), Vector3(2, 2, 2));
	push_box(rooms, Vector3(4, 0, 0), Vector3(2, 2, 2));

	// Indexed quad at x = 4 in Room 1 (CW from -X so front-facing toward Room 0).
	PackedFloat32Array verts;
	const float vx[4][3] = {
		{ 4.0f, -1.0f, -1.0f },
		{ 4.0f, -1.0f, 1.0f },
		{ 4.0f, 1.0f, 1.0f },
		{ 4.0f, 1.0f, -1.0f },
	};
	for (int i = 0; i < 4; i++) {
		verts.push_back(vx[i][0]);
		verts.push_back(vx[i][1]);
		verts.push_back(vx[i][2]);
	}
	PackedInt32Array indices;
	indices.push_back(0);
	indices.push_back(1);
	indices.push_back(2);
	indices.push_back(0);
	indices.push_back(2);
	indices.push_back(3);

	PackedInt32Array surf_objs;
	surf_objs.push_back(0);
	PackedInt32Array surf_flags;
	surf_flags.push_back(1 | 2 | 4);
	PackedInt32Array obj_offsets;
	obj_offsets.push_back(0);
	obj_offsets.push_back(1);
	PackedInt32Array obj_rooms;
	obj_rooms.push_back(1);

	PackedFloat32Array portals;
	push_box(portals, Vector3(0, 0, 0), Vector3(0.25f, 2, 2));
	PackedInt32Array portal_ends;
	portal_ends.push_back(0);
	portal_ends.push_back(1);

	PackedFloat32Array cands;
	cands.push_back(-2.0f);
	cands.push_back(0.0f);
	cands.push_back(0.0f);
	cands.push_back(4.0f);
	cands.push_back(0.0f);
	cands.push_back(0.0f);
	PackedInt32Array cand_rooms;
	cand_rooms.push_back(0);
	cand_rooms.push_back(1);

	PackedFloat32Array dirs;
	dirs.push_back(1.0f);
	dirs.push_back(0.0f);
	dirs.push_back(0.0f);

	Dictionary spec;
	spec["room_boxes"] = rooms;
	spec["portal_boxes"] = portals;
	spec["portal_ends"] = portal_ends;
	spec["candidate_points"] = cands;
	spec["candidate_rooms"] = cand_rooms;
	spec["filter_inside"] = false;
	spec["ray_directions"] = dirs;
	spec["vertices"] = verts;
	spec["indices"] = indices;
	spec["surface_objects"] = surf_objs;
	spec["surface_flags"] = surf_flags;
	spec["object_room_offsets"] = obj_offsets;
	spec["object_rooms"] = obj_rooms;

	const Dictionary with_ends = GardenBaker::bake_room_leaks_v1(spec);
	REQUIRE(bool(with_ends.get("ok", false)));
	CHECK(int64_t(with_ends.get("triangles", 0)) == 2);
	CHECK(int64_t(with_ends.get("pairs", -1)) == 0);

	// Now omit portal_ends and rely on infer_grow=0.1f overlap between portal [-0.25..0.25] and Room 0 [-4..0].
	Dictionary inferred_spec;
	inferred_spec["room_boxes"] = rooms;
	inferred_spec["portal_boxes"] = portals;
	inferred_spec["candidate_points"] = cands;
	inferred_spec["candidate_rooms"] = cand_rooms;
	inferred_spec["filter_inside"] = false;
	inferred_spec["ray_directions"] = dirs;
	inferred_spec["vertices"] = verts;
	inferred_spec["indices"] = indices;
	inferred_spec["surface_objects"] = surf_objs;
	inferred_spec["surface_flags"] = surf_flags;
	inferred_spec["object_room_offsets"] = obj_offsets;
	inferred_spec["object_rooms"] = obj_rooms;

	const Dictionary with_infer = GardenBaker::bake_room_leaks_v1(inferred_spec);
	REQUIRE(bool(with_infer.get("ok", false)));
	CHECK(int64_t(with_infer.get("pairs", -1)) == 0);
}

} // namespace TestRoomPortal
