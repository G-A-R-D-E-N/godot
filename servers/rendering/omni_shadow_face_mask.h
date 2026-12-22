/**************************************************************************/
/*  omni_shadow_face_mask.h                                               */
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
#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/templates/rid.h"
#include "servers/rendering/rendering_server_enums.h"

struct OmniShadowFaceClassifier {
	Vector3 origin;
	Vector3 axes[3];
	real_t z_near = 0.0;
	real_t radius = 0.0;
	AABB light_bounds;

	_FORCE_INLINE_ OmniShadowFaceClassifier(const Transform3D &p_light_xform, real_t p_z_near, real_t p_radius) :
			origin(p_light_xform.origin), z_near(p_z_near), radius(p_radius), light_bounds(world_bounds(p_light_xform, p_radius)) {
		axes[0] = p_light_xform.basis.get_column(0);
		axes[1] = p_light_xform.basis.get_column(1);
		axes[2] = p_light_xform.basis.get_column(2);
	}

	static _FORCE_INLINE_ bool _plane_rejects(const Vector3 &p_normal, const Vector3 &p_rc, const Vector3 &p_extents) {
		return p_normal.dot(p_rc) > p_normal.abs().dot(p_extents);
	}

	_FORCE_INLINE_ bool _hits_face(const Vector3 &p_rc, const Vector3 &p_extents, int p_axis, bool p_negative) const {
		const Vector3 fwd = p_negative ? -axes[p_axis] : axes[p_axis];
		const real_t d = fwd.dot(p_rc);
		const real_t r = fwd.abs().dot(p_extents);
		if (d + r < z_near || d - r > radius) {
			return false;
		}
		const Vector3 &s0 = axes[(p_axis + 1) % 3];
		const Vector3 &s1 = axes[(p_axis + 2) % 3];
		if (_plane_rejects(s0 - fwd, p_rc, p_extents) || _plane_rejects(-s0 - fwd, p_rc, p_extents)) {
			return false;
		}
		return !_plane_rejects(s1 - fwd, p_rc, p_extents) && !_plane_rejects(-s1 - fwd, p_rc, p_extents);
	}

	static _FORCE_INLINE_ Transform3D face_transform(const Transform3D &p_light_xform, int p_face) {
		static const Vector3 view_normals[6] = {
			Vector3(+1, 0, 0),
			Vector3(-1, 0, 0),
			Vector3(0, -1, 0),
			Vector3(0, +1, 0),
			Vector3(0, 0, +1),
			Vector3(0, 0, -1)
		};
		static const Vector3 view_up[6] = {
			Vector3(0, -1, 0),
			Vector3(0, -1, 0),
			Vector3(0, 0, -1),
			Vector3(0, 0, +1),
			Vector3(0, -1, 0),
			Vector3(0, -1, 0)
		};
		return p_light_xform * Transform3D().looking_at(view_normals[p_face], view_up[p_face]);
	}

	static _FORCE_INLINE_ AABB world_bounds(const Transform3D &p_light_xform, real_t p_radius) {
		return p_light_xform.xform(AABB(Vector3(-p_radius, -p_radius, -p_radius), Vector3(p_radius * 2, p_radius * 2, p_radius * 2)));
	}

	_FORCE_INLINE_ uint32_t classify(const AABB &p_world_aabb) const {
		static const bool negative[6] = { false, true, true, false, false, true };
		const Vector3 extents = p_world_aabb.size * 0.5;
		const Vector3 rc = p_world_aabb.position + extents - origin;
		uint32_t mask = 0;
		for (int face = 0; face < 6; face++) {
			if (_hits_face(rc, extents, face / 2, negative[face])) {
				mask |= 1u << face;
			}
		}
		return mask;
	}

	template <typename InstanceT, typename PagedArrayT>
	struct AABBCollector {
		PagedArrayT *result = nullptr;
		_FORCE_INLINE_ bool operator()(void *p_data) {
			result->push_back(static_cast<InstanceT *>(p_data));
			return false;
		}
	};

	template <typename InstanceT, typename InstanceDataT, typename GeomDataT, typename PagedArrayT, typename ShadowDataT, typename ParticleInactiveFn, typename MeshCheckFn>
	_FORCE_INLINE_ bool collect_faces(const PagedArrayT &p_cull_result, uint32_t p_caster_mask, ShadowDataT *p_face_shadows, ParticleInactiveFn &&p_is_particle_inactive, MeshCheckFn &&p_check_mesh) const {
		bool animated_found = false;
		for (uint32_t j = 0; j < p_cull_result.size(); j++) {
			const InstanceT *instance = p_cull_result[j];
			if (!instance->visible || !((1u << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
				continue;
			}
			const GeomDataT *geom = static_cast<const GeomDataT *>(instance->base_data);
			if (!InstanceDataT::casts_raster_shadow(geom->can_cast_shadows, instance->no_raster_shadow) || !(p_caster_mask & instance->layer_mask) || (instance->base_type == RSE::INSTANCE_PARTICLES && p_is_particle_inactive(instance->base))) {
				continue;
			}
			const uint32_t face_mask = classify(instance->transformed_aabb);
			if (face_mask == 0) {
				continue;
			}
			animated_found |= geom->material_is_animated;
			p_check_mesh(instance);
			for (int face = 0; face < 6; face++) {
				if (face_mask & (1u << face)) {
					p_face_shadows[face].instances.push_back(geom->geometry_instance);
				}
			}
		}
		return animated_found;
	}

	template <typename LightStorageT, typename ShadowDataT>
	static _FORCE_INLINE_ void setup_cube_faces(LightStorageT *p_light_storage, RID p_light_instance, const Projection &p_cm, const Transform3D &p_light_xform, real_t p_radius, ShadowDataT *p_face_shadows) {
		for (int i = 0; i < 6; i++) {
			p_light_storage->light_instance_set_shadow_transform(p_light_instance, p_cm, face_transform(p_light_xform, i), p_radius, 0, i, 0);
			p_face_shadows[i].light = p_light_instance;
			p_face_shadows[i].pass = i;
		}
	}

	template <typename InstanceT, typename InstanceDataT, typename GeomDataT, typename IndexerT, typename PagedArrayT, typename LightCullerT, typename ShadowDataT, typename ParticleInactiveFn, typename MeshCheckFn>
	_FORCE_INLINE_ bool cull_cube(
			IndexerT &p_indexer,
			PagedArrayT &r_cull_result,
			LightCullerT *p_light_culler,
			uint32_t p_caster_mask,
			ShadowDataT *p_face_shadows,
			ParticleInactiveFn &&p_is_particle_inactive,
			MeshCheckFn &&p_check_mesh) const {
		r_cull_result.clear();
		AABBCollector<InstanceT, PagedArrayT> cull_aabb{ &r_cull_result };
		p_indexer.aabb_query(light_bounds, cull_aabb);
		if (p_light_culler != nullptr) {
			p_light_culler->cull_regular_light(r_cull_result);
		}
		return collect_faces<InstanceT, InstanceDataT, GeomDataT>(r_cull_result, p_caster_mask, p_face_shadows, p_is_particle_inactive, p_check_mesh);
	}
};
