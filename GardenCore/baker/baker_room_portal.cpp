/**************************************************************************/
/*  baker_room_portal.cpp                                                 */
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

#include "baker_room_portal.h"
#include "baker_room_portal_internal.h"

#include "GardenCore/baker/garden_texture_baker.h"

#include "core/variant/array.h"
#include "core/variant/variant.h"

namespace GardenBaker {

using namespace room_portal_detail;

namespace {

bool parse_oriented_boxes(const PackedFloat32Array &p_data, std::vector<OrientedBox> &r_boxes) {
	if (p_data.size() % 10 != 0) {
		return false;
	}
	const int count = p_data.size() / 10;
	r_boxes.resize(count);
	const float *ptr = p_data.ptr();
	for (int i = 0; i < count; i++) {
		const float *b = ptr + size_t(i) * 10;
		for (int k = 0; k < 10; k++) {
			if (!std::isfinite(b[k])) {
				return false;
			}
		}
		const float qlen_sq = b[3] * b[3] + b[4] * b[4] + b[5] * b[5] + b[6] * b[6];
		if (!(qlen_sq > k_eps)) {
			return false;
		}
		const float inv_q = 1.0f / std::sqrt(qlen_sq);
		r_boxes[i].centre = { b[0], b[1], b[2] };
		r_boxes[i].rot = { b[3] * inv_q, b[4] * inv_q, b[5] * inv_q, b[6] * inv_q };
		r_boxes[i].half = abs_v({ b[7], b[8], b[9] });
	}
	return true;
}

void add_unique_gate(std::vector<int32_t> &r_gates, int32_t p_portal_idx) {
	for (int32_t existing : r_gates) {
		if (existing == p_portal_idx) {
			return;
		}
	}
	r_gates.push_back(p_portal_idx);
}

bool parse_explicit_gate_rooms(const PackedInt32Array &p_pairs, RoomPortalScene &r_scene) {
	if (p_pairs.size() % 2 != 0) {
		return false;
	}
	const int32_t room_count = int32_t(r_scene.rooms.size());
	const int32_t portal_count = int32_t(r_scene.portals.size());
	for (int i = 0; i < p_pairs.size(); i += 2) {
		const int32_t r = p_pairs[i];
		const int32_t p = p_pairs[i + 1];
		if (r < 0 || r >= room_count || p < 0 || p >= portal_count) {
			return false;
		}
		add_unique_gate(r_scene.room_gates[size_t(r)], p);
	}
	return true;
}

bool parse_portal_ends(const PackedInt32Array &p_ends, RoomPortalScene &r_scene) {
	const int32_t room_count = int32_t(r_scene.rooms.size());
	const int32_t portal_count = int32_t(r_scene.portals.size());
	if (p_ends.size() != portal_count * 2) {
		return false;
	}
	for (int32_t p = 0; p < portal_count; p++) {
		const int32_t a = p_ends[p * 2];
		const int32_t b = p_ends[p * 2 + 1];
		if (a >= room_count || b >= room_count) {
			return false;
		}
		if (a >= 0) {
			add_unique_gate(r_scene.room_gates[size_t(a)], p);
		}
		if (b >= 0 && b != a) {
			add_unique_gate(r_scene.room_gates[size_t(b)], p);
		}
	}
	return true;
}

void infer_portal_gates(RoomPortalScene &r_scene) {
	const int32_t room_count = int32_t(r_scene.rooms.size());
	const int32_t portal_count = int32_t(r_scene.portals.size());
	for (int32_t p = 0; p < portal_count; p++) {
		Vec3f pmin, pmax;
		r_scene.portals[size_t(p)].world_bounds(pmin, pmax);
		for (int32_t r = 0; r < room_count; r++) {
			if (r_scene.rooms[size_t(r)].may_overlap(pmin, pmax, r_scene.cfg.infer_grow)) {
				add_unique_gate(r_scene.room_gates[size_t(r)], p);
			}
		}
	}
}

bool parse_portal_gates(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array portal_data = p_spec.get("portal_boxes", PackedFloat32Array());
	if (!parse_oriented_boxes(portal_data, r_scene.portals)) {
		return false;
	}
	r_scene.room_gates.assign(r_scene.rooms.size(), {});
	if (p_spec.has("portal_gate_rooms")) {
		return parse_explicit_gate_rooms(p_spec.get("portal_gate_rooms", PackedInt32Array()), r_scene);
	}
	if (p_spec.has("portal_ends")) {
		return parse_portal_ends(p_spec.get("portal_ends", PackedInt32Array()), r_scene);
	}
	infer_portal_gates(r_scene);
	return true;
}

bool parse_candidates(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array pts = p_spec.get("candidate_points", PackedFloat32Array());
	const PackedInt32Array pt_rooms = p_spec.get("candidate_rooms", PackedInt32Array());
	if (pts.is_empty() && pt_rooms.is_empty()) {
		return true;
	}
	if (pts.size() % 3 != 0 || pt_rooms.size() != pts.size() / 3) {
		return false;
	}
	const int count = pt_rooms.size();
	const int32_t room_count = int32_t(r_scene.rooms.size());
	r_scene.explicit_points.resize(count);
	r_scene.explicit_rooms.resize(count);
	const float *ptr = pts.ptr();
	for (int i = 0; i < count; i++) {
		const Vec3f pt{ ptr[size_t(i) * 3], ptr[size_t(i) * 3 + 1], ptr[size_t(i) * 3 + 2] };
		const int32_t r = pt_rooms[i];
		if (!is_finite_v(pt) || r < 0 || r >= room_count) {
			return false;
		}
		r_scene.explicit_points[size_t(i)] = pt;
		r_scene.explicit_rooms[size_t(i)] = r;
	}
	return true;
}

bool parse_triangle_vertices(const PackedFloat32Array &p_tri_verts, RoomPortalScene &r_scene) {
	if (p_tri_verts.size() % 9 != 0) {
		return false;
	}
	const int corner_count = p_tri_verts.size() / 3;
	r_scene.corners.resize(corner_count);
	const float *ptr = p_tri_verts.ptr();
	for (int i = 0; i < corner_count; i++) {
		const Vec3f v{ ptr[size_t(i) * 3], ptr[size_t(i) * 3 + 1], ptr[size_t(i) * 3 + 2] };
		if (!is_finite_v(v)) {
			return false;
		}
		r_scene.corners[size_t(i)] = v;
	}
	r_scene.tri_count = p_tri_verts.size() / 9;
	return true;
}

bool parse_indexed_triangles(
		const PackedFloat32Array &p_verts,
		const PackedInt32Array &p_indices,
		RoomPortalScene &r_scene) {
	if (p_verts.is_empty() && p_indices.is_empty()) {
		return true;
	}
	if (p_verts.size() % 3 != 0 || p_indices.size() % 3 != 0) {
		return false;
	}
	const int vert_count = p_verts.size() / 3;
	const float *vptr = p_verts.ptr();
	for (int i = 0; i < p_verts.size(); i++) {
		if (!std::isfinite(vptr[i])) {
			return false;
		}
	}
	r_scene.corners.resize(p_indices.size());
	for (int i = 0; i < p_indices.size(); i++) {
		const int32_t idx = p_indices[i];
		if (idx < 0 || idx >= vert_count) {
			return false;
		}
		r_scene.corners[size_t(i)] = {
			vptr[size_t(idx) * 3],
			vptr[size_t(idx) * 3 + 1],
			vptr[size_t(idx) * 3 + 2],
		};
	}
	r_scene.tri_count = p_indices.size() / 3;
	return true;
}

bool parse_triangles(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array tri_verts = p_spec.get("triangle_vertices", PackedFloat32Array());
	const PackedFloat32Array verts = p_spec.get("vertices", PackedFloat32Array());
	const PackedInt32Array indices = p_spec.get("indices", PackedInt32Array());
	if (!tri_verts.is_empty()) {
		if (!verts.is_empty() || !indices.is_empty()) {
			return false;
		}
		return parse_triangle_vertices(tri_verts, r_scene);
	}
	return parse_indexed_triangles(verts, indices, r_scene);
}

bool parse_surfaces(const Dictionary &p_spec, bool p_tri_surfs_empty, RoomPortalScene &r_scene) {
	const PackedInt32Array surf_objs = p_spec.get("surface_objects", PackedInt32Array());
	const PackedInt32Array surf_flags = p_spec.get("surface_flags", PackedInt32Array());
	if (!surf_objs.is_empty() && !surf_flags.is_empty() && surf_objs.size() != surf_flags.size()) {
		return false;
	}
	int32_t surf_count = int32_t(std::max(surf_objs.size(), surf_flags.size()));
	if (surf_count == 0 && r_scene.tri_count > 0 && p_tri_surfs_empty) {
		surf_count = 1;
	}
	r_scene.surfaces.resize(size_t(surf_count));
	for (int32_t s = 0; s < surf_count; s++) {
		const int32_t flags = surf_flags.is_empty() ? k_default_surface_flags : surf_flags[s];
		r_scene.surfaces[size_t(s)] = LeakSurface{
			surf_objs.is_empty() ? -1 : surf_objs[s],
			(flags & k_flag_front) != 0,
			(flags & k_flag_back) != 0,
			(flags & k_flag_blocks) != 0,
		};
	}
	return true;
}

bool parse_triangle_surfaces(const PackedInt32Array &p_tri_surfs, RoomPortalScene &r_scene) {
	if (r_scene.tri_count == 0) {
		return p_tri_surfs.is_empty();
	}
	const int32_t surf_count = int32_t(r_scene.surfaces.size());
	if (p_tri_surfs.is_empty()) {
		if (surf_count < 1) {
			return false;
		}
		r_scene.tri_surfaces.assign(size_t(r_scene.tri_count), 0);
		return true;
	}
	if (int64_t(p_tri_surfs.size()) != r_scene.tri_count) {
		return false;
	}
	r_scene.tri_surfaces.resize(size_t(r_scene.tri_count));
	for (int64_t t = 0; t < r_scene.tri_count; t++) {
		const int32_t s = p_tri_surfs[t];
		if (s < 0 || s >= surf_count) {
			return false;
		}
		r_scene.tri_surfaces[size_t(t)] = s;
	}
	return true;
}

bool parse_object_rooms(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedInt32Array offsets = p_spec.get("object_room_offsets", PackedInt32Array());
	const PackedInt32Array obj_rooms = p_spec.get("object_rooms", PackedInt32Array());
	if (offsets.is_empty()) {
		return obj_rooms.is_empty();
	}
	if (offsets[0] != 0 || offsets[offsets.size() - 1] > obj_rooms.size()) {
		return false;
	}
	const int obj_count = offsets.size() - 1;
	r_scene.object_rooms.resize(size_t(obj_count));
	for (int o = 0; o < obj_count; o++) {
		const int32_t beg = offsets[o];
		const int32_t end = offsets[o + 1];
		if (beg < 0 || end < beg) {
			return false;
		}
		auto &dst = r_scene.object_rooms[size_t(o)];
		dst.reserve(size_t(end - beg));
		for (int32_t k = beg; k < end; k++) {
			dst.push_back(obj_rooms[k]);
		}
	}
	return true;
}

bool parse_surfaces_and_objects(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedInt32Array tri_surfs = p_spec.get("triangle_surfaces", PackedInt32Array());
	return parse_surfaces(p_spec, tri_surfs.is_empty(), r_scene) &&
			parse_triangle_surfaces(tri_surfs, r_scene) &&
			parse_object_rooms(p_spec, r_scene);
}

std::vector<Vec3f> build_sphere_directions(int p_count) {
	std::vector<Vec3f> dirs(static_cast<size_t>(p_count));
	for (int j = 0; j < p_count; j++) {
		const float y = 1.0f - 2.0f * (float(j) + 0.5f) / float(p_count);
		const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
		const float phi = 2.0f * k_pi * std::fmod(float(j) * k_golden, 1.0f);
		dirs[size_t(j)] = { r * std::cos(phi), y, r * std::sin(phi) };
	}
	return dirs;
}

bool parse_custom_ray_directions(const PackedFloat32Array &p_raw, RoomPortalScene &r_scene) {
	if (p_raw.size() % 3 != 0) {
		return false;
	}
	const int count = p_raw.size() / 3;
	if (count < 1 || count > k_max_directions) {
		return false;
	}
	r_scene.ray_dirs.resize(size_t(count));
	const float *ptr = p_raw.ptr();
	for (int i = 0; i < count; i++) {
		const Vec3f d{ ptr[size_t(i) * 3], ptr[size_t(i) * 3 + 1], ptr[size_t(i) * 3 + 2] };
		const float lsq = length_sq(d);
		if (!is_finite_v(d) || !(lsq > k_eps)) {
			return false;
		}
		r_scene.ray_dirs[size_t(i)] = d * (1.0f / std::sqrt(lsq));
	}
	return true;
}

bool parse_ray_directions(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array raw = p_spec.get("ray_directions", PackedFloat32Array());
	const bool has_apply_turn = p_spec.has("apply_turn");
	if (raw.is_empty()) {
		if (r_scene.cfg.directions < 1 || r_scene.cfg.directions > k_max_directions) {
			return false;
		}
		r_scene.cfg.apply_turn = has_apply_turn ? bool(p_spec.get("apply_turn", true)) : true;
		r_scene.ray_dirs = build_sphere_directions(r_scene.cfg.directions);
		return true;
	}
	if (!parse_custom_ray_directions(raw, r_scene)) {
		return false;
	}
	r_scene.cfg.apply_turn = has_apply_turn ? bool(p_spec.get("apply_turn", false)) : false;
	return true;
}

bool parse_bake_config(const Dictionary &p_spec, BakeConfig &r_cfg) {
	r_cfg.spacing = float(p_spec.get("spacing", 1.25f));
	r_cfg.infer_grow = float(p_spec.get("infer_grow", 0.1f));
	r_cfg.sample_budget = int(p_spec.get("sample_budget", 256));
	r_cfg.directions = int(p_spec.get("directions", 256));
	r_cfg.shell_limit = int(p_spec.get("shell_limit", 13));
	r_cfg.max_threads = int(p_spec.get("max_threads", 0));
	r_cfg.filter_inside = bool(p_spec.get("filter_inside", true));
	if (!std::isfinite(r_cfg.spacing) || !std::isfinite(r_cfg.infer_grow) || r_cfg.infer_grow < 0.0f || r_cfg.sample_budget < 1) {
		return false;
	}
	if (r_cfg.spacing < 0.0f) {
		r_cfg.spacing = 0.0f;
	}
	return true;
}

bool parse_room_portal_spec(const Dictionary &p_spec, RoomPortalScene &r_scene) {
	const PackedFloat32Array room_data = p_spec.get("room_boxes", PackedFloat32Array());
	if (room_data.is_empty() || !parse_oriented_boxes(room_data, r_scene.rooms)) {
		return false;
	}
	if (!parse_bake_config(p_spec, r_scene.cfg)) {
		return false;
	}
	return parse_portal_gates(p_spec, r_scene) &&
			parse_candidates(p_spec, r_scene) &&
			parse_triangles(p_spec, r_scene) &&
			parse_surfaces_and_objects(p_spec, r_scene) &&
			parse_ray_directions(p_spec, r_scene);
}

bool any_gate_contains(const RoomPortalScene &p_scene, int32_t p_room, const Vec3f &p_point) {
	for (int32_t gate_idx : p_scene.room_gates[size_t(p_room)]) {
		if (p_scene.portals[size_t(gate_idx)].contains(p_point)) {
			return true;
		}
	}
	return false;
}

bool add_grid_candidates(const RoomPortalScene &p_scene, int32_t p_room, std::vector<SamplePoint> &r_out) {
	const OrientedBox &box = p_scene.rooms[size_t(p_room)];
	const Vec3f h = box.half;
	const float volume = std::max(0.0f, 8.0f * h.x * h.y * h.z);
	const float s = std::max(p_scene.cfg.spacing, std::cbrtf(volume / float(p_scene.cfg.sample_budget)));
	const int nx = s > 0.0f ? std::max(1, int(std::ceil(2.0f * std::max(0.0f, h.x) / s))) : 1;
	const int ny = s > 0.0f ? std::max(1, int(std::ceil(2.0f * std::max(0.0f, h.y) / s))) : 1;
	const int nz = s > 0.0f ? std::max(1, int(std::ceil(2.0f * std::max(0.0f, h.z) / s))) : 1;
	if (int64_t(nx) * int64_t(ny) * int64_t(nz) > k_max_room_candidates) {
		return false;
	}
	for (int i = 0; i < nx; i++) {
		for (int j = 0; j < ny; j++) {
			for (int k = 0; k < nz; k++) {
				const Vec3f local{
					-h.x + (float(i) + 0.5f) * 2.0f * h.x / float(nx),
					-h.y + (float(j) + 0.5f) * 2.0f * h.y / float(ny),
					-h.z + (float(k) + 0.5f) * 2.0f * h.z / float(nz),
				};
				const Vec3f point = box.centre + box.rot.rotate(local);
				if (!any_gate_contains(p_scene, p_room, point)) {
					r_out.push_back({ p_room, point });
				}
			}
		}
	}
	return true;
}

bool build_candidates(const RoomPortalScene &p_scene, std::vector<SamplePoint> &r_candidates) {
	if (!p_scene.explicit_points.empty()) {
		r_candidates.resize(p_scene.explicit_points.size());
		for (size_t i = 0; i < p_scene.explicit_points.size(); i++) {
			r_candidates[i] = { p_scene.explicit_rooms[i], p_scene.explicit_points[i] };
		}
		return true;
	}
	for (int32_t r = 0; r < int32_t(p_scene.rooms.size()); r++) {
		if (!add_grid_candidates(p_scene, r, r_candidates)) {
			return false;
		}
	}
	return true;
}

Dictionary build_result_dict(
		const RoomPortalScene &p_scene,
		const std::vector<SamplePoint> &p_kept,
		size_t p_candidate_count,
		const std::vector<uint8_t> &p_leak) {
	const int32_t room_count = int32_t(p_scene.rooms.size());
	std::vector<int32_t> per_room(size_t(room_count), 0);
	for (const SamplePoint &sp : p_kept) {
		per_room[size_t(sp.room)]++;
	}

	Array leaks_arr;
	leaks_arr.resize(room_count);
	PackedInt32Array samples_arr;
	samples_arr.resize(room_count);
	int32_t *samples_ptr = samples_arr.ptrw();
	int64_t pairs = 0;
	int64_t empty_rooms = 0;
	std::vector<int32_t> row_buf;
	row_buf.reserve(size_t(room_count));

	for (int32_t r = 0; r < room_count; r++) {
		samples_ptr[r] = per_room[size_t(r)];
		const bool is_empty = per_room[size_t(r)] == 0;
		if (is_empty) {
			empty_rooms++;
		}
		row_buf.clear();
		for (int32_t x = 0; x < room_count; x++) {
			if (x != r && (is_empty || p_leak[size_t(r) * size_t(room_count) + size_t(x)] != 0)) {
				row_buf.push_back(x);
			}
		}
		PackedInt32Array row;
		row.resize(int(row_buf.size()));
		if (!row_buf.empty()) {
			int32_t *row_ptr = row.ptrw();
			for (size_t i = 0; i < row_buf.size(); i++) {
				row_ptr[i] = row_buf[i];
			}
		}
		pairs += int64_t(row_buf.size());
		leaks_arr[r] = row;
	}

	Dictionary result;
	result["ok"] = true;
	result["leaks"] = leaks_arr;
	result["samples"] = samples_arr;
	result["candidates"] = int64_t(p_candidate_count);
	result["rays"] = int64_t(p_kept.size()) * int64_t(p_scene.ray_dirs.size());
	result["triangles"] = p_scene.tri_count;
	result["pairs"] = pairs;
	result["empty_rooms"] = empty_rooms;
	return result;
}

} // namespace

Dictionary bake_room_leaks_v1(const Dictionary &p_spec) {
	Dictionary fail;
	fail["ok"] = false;

	RoomPortalScene scene;
	if (!parse_room_portal_spec(p_spec, scene)) {
		return fail;
	}

	std::vector<SamplePoint> candidates;
	if (!build_candidates(scene, candidates)) {
		return fail;
	}

	TriangleBvh bvh;
	bvh.build(scene.corners, scene.tri_surfaces);

	const std::vector<SamplePoint> kept = filter_candidates(scene, bvh, candidates);
	const std::vector<uint8_t> leak = trace_all_samples(scene, bvh, kept);
	return build_result_dict(scene, kept, candidates.size(), leak);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_room_leaks_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_room_leaks_v1(p_spec);
}
