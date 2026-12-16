/**************************************************************************/
/*  baker_nif_collision.h                                                 */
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

#include "baker_nif_math.h"
#include "baker_radicle_abi.h"

#include "core/math/transform_3d.h"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace GardenBaker {

struct PlacedCollisionShape {
	uint32_t kind = 0; // RadicleCollisionShapeKind
	Transform3D xform;
	Vector3 box_size = Vector3(1, 1, 1);
	float radius = 0.5f;
	float height = 2.0f;
	PackedVector3Array points;
	bool backface_collision = false;
};

struct CollisionBuildOutput {
	std::vector<PlacedCollisionShape> solid_shapes;
	std::vector<PlacedCollisionShape> pick_shapes;
	bool dynamic = false;
	float mass = 0.0f;
	uint32_t skipped_shapes = 0;
	uint32_t undecodable_systems = 0;

	bool any() const { return !solid_shapes.empty() || !pick_shapes.empty(); }
	const char *source_name() const {
		if (!any()) {
			return "none";
		}
		return !solid_shapes.empty() ? "havok" : "havok-pick";
	}
};

namespace nif_collision_detail {

inline bool place_primitive_shape(
		const radicle_collision_plain_shape &p_sh,
		const Transform3D &p_node_xf,
		PlacedCollisionShape &r_out) {
	if (p_sh.kind == RADICLE_COLLISION_SHAPE_BOX) {
		r_out.box_size = Vector3(p_sh.half_extents[0] * 2.0f, p_sh.half_extents[1] * 2.0f, p_sh.half_extents[2] * 2.0f);
		r_out.xform = p_node_xf * Transform3D(collision_row_major_to_basis(p_sh.basis), Vector3(p_sh.origin[0], p_sh.origin[1], p_sh.origin[2]));
		return true;
	}
	if (p_sh.kind == RADICLE_COLLISION_SHAPE_SPHERE) {
		r_out.radius = p_sh.radius;
		r_out.xform = p_node_xf * Transform3D(Basis(), Vector3(p_sh.origin[0], p_sh.origin[1], p_sh.origin[2]));
		return true;
	}
	if (p_sh.kind == RADICLE_COLLISION_SHAPE_CAPSULE) {
		const Vector3 a(p_sh.point_a[0], p_sh.point_a[1], p_sh.point_a[2]);
		const Vector3 b(p_sh.point_b[0], p_sh.point_b[1], p_sh.point_b[2]);
		r_out.radius = p_sh.radius;
		r_out.height = static_cast<float>((b - a).length()) + 2.0f * p_sh.radius;
		r_out.xform = p_node_xf * Transform3D(collision_capsule_basis(b - a), (a + b) * static_cast<real_t>(0.5));
		return true;
	}
	return false;
}

inline bool read_mesh_or_hull_shape(
		const RadicleAbi &p_abi,
		const radicle_collision_plain *p_plain,
		size_t p_shape_idx,
		uint32_t p_kind,
		const Transform3D &p_node_xf,
		PlacedCollisionShape &r_out) {
	float *pts = nullptr;
	size_t pcnt = 0;
	if (p_abi.fn_collision_plain_shape_points(p_plain, p_shape_idx, &pts, &pcnt) != RADICLE_STATUS_OK) {
		return false;
	}
	RadicleFloatsGuard p_guard(&p_abi, pts);
	const size_t npts = pcnt / 3;
	r_out.xform = p_node_xf;
	if (p_kind == RADICLE_COLLISION_SHAPE_CONVEX_HULL) {
		r_out.points.resize(static_cast<int64_t>(npts));
		Vector3 *dst = r_out.points.ptrw();
		for (size_t i = 0; i < npts; i++) {
			dst[i] = Vector3(pts[i * 3 + 0], pts[i * 3 + 1], pts[i * 3 + 2]);
		}
		return true;
	}
	uint32_t *idx = nullptr;
	size_t icnt = 0;
	if (p_abi.fn_collision_plain_shape_indices(p_plain, p_shape_idx, &idx, &icnt) != RADICLE_STATUS_OK) {
		return false;
	}
	RadicleU32Guard i_guard(&p_abi, idx);
	r_out.backface_collision = true;
	r_out.points.resize(static_cast<int64_t>(icnt));
	Vector3 *dst = r_out.points.ptrw();
	for (size_t i = 0; i < icnt; i++) {
		const uint32_t vi = idx[i];
		dst[i] = (vi < npts) ? Vector3(pts[vi * 3 + 0], pts[vi * 3 + 1], pts[vi * 3 + 2]) : Vector3();
	}
	return true;
}

inline bool read_placed_shape(
		const RadicleAbi &p_abi,
		const radicle_collision_plain *p_plain,
		size_t p_shape_idx,
		const Transform3D &p_node_xf,
		PlacedCollisionShape &r_out) {
	radicle_collision_plain_shape sh{};
	if (p_abi.fn_collision_plain_read_shape(p_plain, p_shape_idx, &sh) != RADICLE_STATUS_OK) {
		return false;
	}
	r_out.kind = sh.kind;
	if (place_primitive_shape(sh, p_node_xf, r_out)) {
		return true;
	}
	if (sh.kind == RADICLE_COLLISION_SHAPE_CONVEX_HULL || sh.kind == RADICLE_COLLISION_SHAPE_TRIANGLE_MESH) {
		return read_mesh_or_hull_shape(p_abi, p_plain, p_shape_idx, sh.kind, p_node_xf, r_out);
	}
	return false;
}

struct OwnedBody {
	radicle_collision_plain_body body{};
	Transform3D owner_xf;
};

inline void collect_owned_bodies(
		const RadicleAbi &p_abi,
		const radicle_collision_plain *p_plain,
		size_t p_body_count,
		std::vector<OwnedBody> &r_owned) {
	r_owned.reserve(p_body_count);
	for (size_t i = 0; i < p_body_count; i++) {
		radicle_collision_plain_body b{};
		int32_t owner_block = -1, target_node = -1;
		float trans[3] = {}, rot[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 }, scale = 1.0f;
		if (p_abi.fn_collision_plain_read_body(p_plain, i, &b) != RADICLE_STATUS_OK ||
				p_abi.fn_collision_plain_body_owner(p_plain, i, &owner_block, &target_node, trans, rot, &scale) != RADICLE_STATUS_OK ||
				owner_block < 0) {
			continue;
		}
		r_owned.push_back({ b, Transform3D(collision_row_major_to_basis(rot), Vector3(trans[0], trans[1], trans[2])) });
	}
}

inline bool is_harvest_pick(const std::vector<OwnedBody> &p_owned, const HavokLayerFilter &p_filter, NifPickRule p_pick_rule) {
	bool any_nothing = false;
	bool all_trig_or_nothing = true;
	for (const OwnedBody &ob : p_owned) {
		const bool trig = ob.body.trigger_type != 0;
		const bool nothing = p_filter.is_nothing(ob.body.layer);
		any_nothing |= (!trig && nothing);
		all_trig_or_nothing &= (trig || nothing);
	}
	return (p_pick_rule == NIF_PICK_HARVESTABLE) && any_nothing && all_trig_or_nothing;
}

inline bool classify_owned_body(
		const OwnedBody &p_ob,
		const HavokLayerFilter &p_filter,
		NifPickRule p_pick_rule,
		bool p_harvest,
		bool &r_is_pick) {
	if (p_ob.body.trigger_type != 0 || (p_filter.is_nothing(p_ob.body.layer) && !p_harvest)) {
		return false;
	}
	r_is_pick = p_harvest || p_filter.is_pick_only(p_ob.body.layer);
	return !(r_is_pick && p_pick_rule == NIF_PICK_NONE);
}

inline void place_owned_body(
		const RadicleAbi &p_abi,
		const radicle_collision_plain *p_plain,
		size_t p_shape_count,
		const OwnedBody &p_ob,
		bool p_is_pick,
		CollisionBuildOutput &r_out) {
	if (!p_is_pick && p_ob.body.dynamic != 0 && p_ob.body.has_mass != 0) {
		r_out.dynamic = true;
		r_out.mass = std::max(r_out.mass, p_ob.body.mass);
	}
	const size_t end_s = std::min(p_ob.body.first_shape + p_ob.body.shape_count, p_shape_count);
	for (size_t s = p_ob.body.first_shape; s < end_s; s++) {
		PlacedCollisionShape placed;
		if (read_placed_shape(p_abi, p_plain, s, p_ob.owner_xf, placed)) {
			(p_is_pick ? r_out.pick_shapes : r_out.solid_shapes).push_back(std::move(placed));
		}
	}
}

} // namespace nif_collision_detail

inline bool extract_nif_collision(
		const RadicleAbi &p_abi,
		const radicle_nif *p_nif,
		NifPickRule p_pick_rule,
		const HavokLayerFilter &p_filter,
		CollisionBuildOutput &r_out,
		String &r_error) {
	radicle_collision_plain *plain = nullptr;
	const RadicleStatus st = p_abi.fn_nif_collision_plain(p_nif, &plain);
	if (st != RADICLE_STATUS_OK || plain == nullptr) {
		r_error = vformat("radicle_nif_collision_plain failed: %s", p_abi.last_error_string(st));
		return false;
	}
	RadicleCollisionGuard guard(&p_abi, plain);

	p_abi.fn_collision_plain_counts(plain, &r_out.skipped_shapes, &r_out.undecodable_systems);
	size_t body_count = 0, shape_count = 0;
	if (p_abi.fn_collision_plain_body_count(plain, &body_count) != RADICLE_STATUS_OK ||
			p_abi.fn_collision_plain_shape_count(plain, &shape_count) != RADICLE_STATUS_OK) {
		r_error = "failed reading collision body/shape counts";
		return false;
	}

	std::vector<nif_collision_detail::OwnedBody> owned;
	nif_collision_detail::collect_owned_bodies(p_abi, plain, body_count, owned);
	const bool harvest = nif_collision_detail::is_harvest_pick(owned, p_filter, p_pick_rule);

	for (const nif_collision_detail::OwnedBody &ob : owned) {
		bool is_pick = false;
		if (nif_collision_detail::classify_owned_body(ob, p_filter, p_pick_rule, harvest, is_pick)) {
			nif_collision_detail::place_owned_body(p_abi, plain, shape_count, ob, is_pick, r_out);
		}
	}
	return true;
}

} // namespace GardenBaker
