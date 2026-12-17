/**************************************************************************/
/*  directional_shadow_static_cache.h                                     */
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

#include "core/math/basis.h"
#include "core/math/plane.h"
#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/templates/rid.h"
#include "core/templates/vector.h"
#include "servers/rendering/rendering_server_enums.h"

#include <cstdint>

struct ShadowStaticCacheOverride {
	RID override_fb;
	RID copy_from_tex;
	RID copy_to_tex;
};

struct DirectionalShadowCacheContext {
	RID viewport;
	uint64_t scenario_version = 0;
	uint32_t visible_layers = 0;
	bool enabled = false;
};

struct DirectionalCascadeMatchArgs {
	RID viewport;
	RID light_instance;
	RID atlas_owner;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	uint64_t atlas_generation = 0;
	uint64_t scenario_version = 0;
	uint32_t effective_caster_mask = 0;
	Basis light_basis;
	real_t x_min = 0;
	real_t x_max = 0;
	real_t y_min = 0;
	real_t y_max = 0;
	real_t z_min = 0;
	real_t z_max = 0;
};

struct DirectionalCascadeStoreArgs {
	RID viewport;
	RID light_instance;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	uint64_t atlas_generation = 0;
	uint64_t scenario_version = 0;
	uint32_t effective_caster_mask = 0;
	Basis light_basis;
	real_t x_min = 0;
	real_t x_max = 0;
	real_t y_min = 0;
	real_t y_max = 0;
	real_t z_min_cam = 0;
	real_t z_max = 0;
	Projection projection;
	Transform3D transform;
	real_t texel_size = 0;
	Vector2 uv_scale;
};

struct DirectionalCascadeCache {
	bool valid = false;
	RID viewport;
	RID light_instance;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	uint64_t atlas_generation = 0;
	uint32_t effective_caster_mask = 0;
	Basis light_basis;
	real_t x_min = 0;
	real_t x_max = 0;
	real_t y_min = 0;
	real_t y_max = 0;
	real_t z_min_cam = 0;
	real_t z_max = 0;
	Projection projection;
	Transform3D transform;
	real_t zfar = 0;
	real_t shadow_texel_size = 0;
	real_t bias_scale = 0;
	Vector2 uv_scale;
	uint64_t scenario_static_version = 0;

	bool matches(const DirectionalCascadeMatchArgs &p_args) const {
		if (!valid || viewport != p_args.viewport || light_instance != p_args.light_instance || p_args.atlas_owner != p_args.light_instance) {
			return false;
		}
		if (shadow_mode != p_args.shadow_mode || atlas_generation != p_args.atlas_generation || scenario_static_version != p_args.scenario_version || effective_caster_mask != p_args.effective_caster_mask) {
			return false;
		}
		if (light_basis.get_column(0).dot(p_args.light_basis.get_column(0)) <= 0.999999 ||
				light_basis.get_column(1).dot(p_args.light_basis.get_column(1)) <= 0.999999 ||
				light_basis.get_column(2).dot(p_args.light_basis.get_column(2)) <= 0.999999) {
			return false;
		}
		return p_args.x_min >= x_min && p_args.x_max <= x_max && p_args.y_min >= y_min && p_args.y_max <= y_max && p_args.z_min >= z_min_cam && p_args.z_max <= z_max;
	}

	Vector<Plane> build_planes(const Vector3 &p_x_vec, const Vector3 &p_y_vec, const Vector3 &p_z_vec) const {
		Vector<Plane> planes;
		planes.resize(6);
		planes.write[0] = Plane(p_x_vec, x_max);
		planes.write[1] = Plane(-p_x_vec, -x_min);
		planes.write[2] = Plane(p_y_vec, y_max);
		planes.write[3] = Plane(-p_y_vec, -y_min);
		planes.write[4] = Plane(p_z_vec, z_max + 1e6);
		planes.write[5] = Plane(-p_z_vec, -z_min_cam);
		return planes;
	}

	template <typename CascadeT>
	void apply_hit(CascadeT &r_cascade, const Vector3 &p_x_vec, const Vector3 &p_y_vec, const Vector3 &p_z_vec, const Vector3 &p_cam_origin, real_t p_split) const {
		r_cascade.frustum = decltype(r_cascade.frustum)(build_planes(p_x_vec, p_y_vec, p_z_vec));
		r_cascade.projection = projection;
		r_cascade.transform = transform;
		r_cascade.zfar = zfar;
		r_cascade.split = p_split;
		r_cascade.shadow_texel_size = shadow_texel_size;
		r_cascade.bias_scale = bias_scale;
		r_cascade.range_begin = z_max - p_z_vec.dot(p_cam_origin);
		r_cascade.uv_scale = uv_scale;
		r_cascade.static_cache_hit = true;
		r_cascade.static_cache_rebuild = false;
	}

	void store(const DirectionalCascadeStoreArgs &p_args) {
		valid = true;
		viewport = p_args.viewport;
		light_instance = p_args.light_instance;
		shadow_mode = p_args.shadow_mode;
		atlas_generation = p_args.atlas_generation;
		scenario_static_version = p_args.scenario_version;
		effective_caster_mask = p_args.effective_caster_mask;
		light_basis = p_args.light_basis;
		x_min = p_args.x_min;
		x_max = p_args.x_max;
		y_min = p_args.y_min;
		y_max = p_args.y_max;
		z_min_cam = p_args.z_min_cam;
		z_max = p_args.z_max;
		projection = p_args.projection;
		transform = p_args.transform;
		zfar = p_args.z_max - p_args.z_min_cam;
		shadow_texel_size = p_args.texel_size;
		bias_scale = p_args.z_max - p_args.z_min_cam;
		uv_scale = p_args.uv_scale;
	}
};

inline void invalidate_directional_cascade_cache(DirectionalCascadeCache p_caches[4]) {
	for (int i = 0; i < 4; i++) {
		p_caches[i].valid = false;
	}
}

template <typename ShadowPassT, typename RDT>
inline void copy_static_shadow_if_needed(const ShadowPassT &p_pass, RDT *p_rd) {
	if (p_pass.copy_from_tex.is_valid() && p_pass.copy_to_tex.is_valid()) {
		p_rd->texture_copy(
				p_pass.copy_from_tex,
				p_pass.copy_to_tex,
				Vector3(p_pass.rect.position.x, p_pass.rect.position.y, 0),
				Vector3(p_pass.rect.position.x, p_pass.rect.position.y, 0),
				Vector3(p_pass.rect.size.x, p_pass.rect.size.y, 1),
				0, 0, 0, 0);
	}
}

template <typename RenderDataT>
inline bool all_directional_shadows_cached(const RenderDataT *p_render_data) {
	for (uint32_t i = 0; i < p_render_data->directional_shadows.size(); i++) {
		const auto &rs = p_render_data->render_shadows[p_render_data->directional_shadows[i]];
		if (!rs.static_cache_hit && !rs.static_cache_rebuild) {
			return false;
		}
	}
	return true;
}

template <typename ScenarioT>
inline void bump_static_shadow_version_if_geometry(ScenarioT *p_scenario, RSE::InstanceType p_base_type) {
	if (p_scenario && ((1 << p_base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		p_scenario->static_shadow_version++;
	}
}

template <typename InstanceT, typename InstanceDataT>
inline void mark_dynamic_shadow_caster_on_transform(InstanceT *p_instance) {
	if (p_instance->scenario && p_instance->array_index >= 0 && ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		uint32_t &flags = p_instance->scenario->instance_data[p_instance->array_index].flags;
		if (!(flags & InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER)) {
			flags |= InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER;
			if (InstanceDataT::casts_raster_shadow(flags)) {
				p_instance->scenario->static_shadow_version++;
			}
		}
	}
}

template <typename InstanceT, typename InstanceDataT>
inline void bump_static_shadow_on_visibility(InstanceT *p_instance) {
	if (p_instance->scenario && ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		bool is_dyn = p_instance->array_index >= 0 && (p_instance->scenario->instance_data[p_instance->array_index].flags & InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER);
		if (!is_dyn) {
			p_instance->scenario->static_shadow_version++;
		}
	}
}

template <typename InstanceT, typename InstanceDataT>
inline void handle_static_shadow_dependency_update(InstanceT *p_instance, bool p_is_animated) {
	if (p_is_animated) {
		mark_dynamic_shadow_caster_on_transform<InstanceT, InstanceDataT>(p_instance);
	} else {
		bump_static_shadow_on_visibility<InstanceT, InstanceDataT>(p_instance);
	}
}

template <typename InstanceDataT, typename GeomDataT>
inline bool is_dynamic_directional_shadow_caster(const InstanceDataT &p_idata, uint32_t p_shadow_base_type) {
	if ((p_idata.flags & InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER) || p_shadow_base_type == RSE::INSTANCE_PARTICLES) {
		return true;
	}
	const auto *inst = p_idata.instance;
	if (inst->skeleton.is_valid() || inst->visibility_index >= 0 || inst->visibility_parent != nullptr || inst->visibility_range_begin > 0.0f || inst->visibility_range_end > 0.0f) {
		return true;
	}
	if (inst->base_data && static_cast<const GeomDataT *>(inst->base_data)->material_is_animated) {
		return true;
	}
	return false;
}
