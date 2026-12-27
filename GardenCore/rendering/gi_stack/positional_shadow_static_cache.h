/**************************************************************************/
/*  positional_shadow_static_cache.h                                      */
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

#include "GardenCore/rendering/gi_stack/directional_shadow_static_cache.h"
#include "core/templates/rid.h"
#include "servers/rendering/rendering_server_enums.h"

#include <cstdint>

template <typename InstanceT, typename InstanceDataT, typename GeomDataT>
inline bool is_positional_dynamic_shadow_caster(const InstanceT *p_instance) {
	if (!p_instance) {
		return false;
	}
	if (p_instance->base_type == RSE::INSTANCE_PARTICLES || p_instance->skeleton.is_valid()) {
		return true;
	}
	if (p_instance->base_data && static_cast<const GeomDataT *>(p_instance->base_data)->material_is_animated) {
		return true;
	}
	return p_instance->moved_in_scenario;
}

template <typename InstanceT, typename InstanceDataT, typename GeomDataT>
inline bool geom_casts_positional_shadow(const InstanceT *p_geom) {
	if (!p_geom || !p_geom->base_data || !((1u << p_geom->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		return false;
	}
	const auto *geom = static_cast<const GeomDataT *>(p_geom->base_data);
	return InstanceDataT::casts_raster_shadow(geom->can_cast_shadows, p_geom->no_raster_shadow);
}

template <typename InstanceT, typename InstanceDataT, typename GeomDataT, typename LightDataT>
inline void mark_positional_light_shadow_dirty_for_geom(const InstanceT *p_geom, LightDataT *p_light, bool p_force = false) {
	if (!p_light) {
		return;
	}
	if (!p_force && p_geom && !geom_casts_positional_shadow<InstanceT, InstanceDataT, GeomDataT>(p_geom)) {
		return;
	}
	if (p_geom && is_positional_dynamic_shadow_caster<InstanceT, InstanceDataT, GeomDataT>(p_geom)) {
		p_light->make_shadow_dirty();
	} else {
		p_light->make_static_shadow_dirty();
	}
}

template <typename InstanceT, typename InstanceDataT, typename GeomDataT, typename ListT, typename LightDataT>
inline void mark_paired_lights_shadow_dirty_for_geom(const InstanceT *p_geom, const ListT &p_lights, bool p_force = false) {
	if (!p_force && p_geom && !geom_casts_positional_shadow<InstanceT, InstanceDataT, GeomDataT>(p_geom)) {
		return;
	}
	const bool is_dyn = p_geom && is_positional_dynamic_shadow_caster<InstanceT, InstanceDataT, GeomDataT>(p_geom);
	for (const InstanceT *light_inst : p_lights) {
		auto *light = static_cast<LightDataT *>(light_inst->base_data);
		if (is_dyn) {
			light->make_shadow_dirty();
		} else {
			light->make_static_shadow_dirty();
		}
	}
}

template <typename InstanceT, typename InstanceDataT, typename GeomDataT, typename LightDataT>
inline void note_positional_shadow_caster_moves(InstanceT *p_instance) {
	if (p_instance->moved_in_scenario || !p_instance->scenario || p_instance->array_index < 0 || !p_instance->base_data || !((1u << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		return;
	}
	const bool was_kept = !is_positional_dynamic_shadow_caster<InstanceT, InstanceDataT, GeomDataT>(p_instance) && geom_casts_positional_shadow<InstanceT, InstanceDataT, GeomDataT>(p_instance);
	p_instance->moved_in_scenario = true;
	if (was_kept) {
		for (const InstanceT *light : static_cast<const GeomDataT *>(p_instance->base_data)->lights) {
			static_cast<LightDataT *>(light->base_data)->make_static_shadow_dirty();
		}
	}
}

struct PositionalShadowCollectPolicy {
	bool static_cache_hit = false;
	bool static_cache_rebuild = false;
	bool static_only = false;
	bool dynamic_only = false;
	uint32_t tracked_layers = UINT32_MAX;
};

template <typename InstanceT, typename InstanceDataT, typename GeomDataT, typename InstanceListT, typename RenderShadowDataT, typename ParticleInactiveFn, typename MeshUpdateFn>
inline bool collect_positional_shadow_casters(
		const InstanceListT &p_instances,
		uint32_t p_caster_mask,
		const PositionalShadowCollectPolicy &p_policy,
		RenderShadowDataT &r_shadow_data,
		ParticleInactiveFn &&p_is_particle_inactive,
		MeshUpdateFn &&p_check_mesh_update) {
	bool animated_found = false;
	const uint32_t count = (uint32_t)p_instances.size();
	for (uint32_t j = 0; j < count; j++) {
		const InstanceT *instance = p_instances[j];
		if (!instance->visible || !((1u << instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
			continue;
		}
		const auto *geom = static_cast<const GeomDataT *>(instance->base_data);
		if (!InstanceDataT::casts_raster_shadow(geom->can_cast_shadows, instance->no_raster_shadow)) {
			continue;
		}
		if (!(p_caster_mask & instance->layer_mask)) {
			continue;
		}
		if (instance->base_type == RSE::INSTANCE_PARTICLES && p_is_particle_inactive(instance->base)) {
			continue;
		}
		const bool is_dyn = !(p_policy.tracked_layers & instance->layer_mask) || is_positional_dynamic_shadow_caster<InstanceT, InstanceDataT, GeomDataT>(instance);
		animated_found |= geom->material_is_animated;
		if (p_policy.static_only) {
			if (!is_dyn) {
				p_check_mesh_update(instance);
				r_shadow_data.static_instances.push_back(geom->geometry_instance);
			}
			continue;
		}
		if (p_policy.dynamic_only || p_policy.static_cache_hit) {
			if (is_dyn) {
				p_check_mesh_update(instance);
				r_shadow_data.instances.push_back(geom->geometry_instance);
			}
			continue;
		}
		p_check_mesh_update(instance);
		if (p_policy.static_cache_rebuild && !is_dyn) {
			r_shadow_data.static_instances.push_back(geom->geometry_instance);
		} else {
			r_shadow_data.instances.push_back(geom->geometry_instance);
		}
	}
	return animated_found;
}

template <typename RenderShadowDataT, typename LightStorageT, typename EmitStaticFn>
inline ShadowStaticCacheOverride prepare_positional_shadow_static_overlay(
		const RenderShadowDataT &p_rs,
		RID p_shadow_atlas,
		LightStorageT *p_light_storage,
		EmitStaticFn &&p_emit_static) {
	ShadowStaticCacheOverride ov;
	ov.force_dual_paraboloid = p_rs.force_dual_paraboloid;
	if (!p_rs.static_cache_rebuild && !p_rs.static_cache_hit) {
		return ov;
	}
	if (p_light_storage->ensure_shadow_atlas_static_atlas(p_shadow_atlas)) {
		if (p_rs.static_cache_rebuild) {
			ShadowStaticCacheOverride static_ov;
			static_ov.override_fb = p_light_storage->shadow_atlas_get_static_fb(p_shadow_atlas);
			static_ov.force_dual_paraboloid = p_rs.force_dual_paraboloid;
			p_emit_static(static_ov);
		}
		ov.copy_from_tex = p_light_storage->shadow_atlas_get_static_texture(p_shadow_atlas);
		ov.copy_to_tex = p_light_storage->shadow_atlas_get_texture(p_shadow_atlas);
		return ov;
	}
	if (p_rs.static_cache_rebuild) {
		ShadowStaticCacheOverride fallback_ov;
		fallback_ov.force_dual_paraboloid = p_rs.force_dual_paraboloid;
		p_emit_static(fallback_ov);
	}
	return ov;
}

template <typename RenderShadowDataT, typename LightStorageT>
inline ShadowStaticCacheOverride prepare_cube_shadow_static_target(
		const RenderShadowDataT &p_rs,
		RID p_shadow_atlas,
		LightStorageT *p_light_storage) {
	ShadowStaticCacheOverride ov;
	if (p_rs.static_cache_rebuild && p_light_storage->ensure_shadow_atlas_static_atlas(p_shadow_atlas)) {
		ov.override_fb = p_light_storage->shadow_atlas_get_static_fb(p_shadow_atlas);
	}
	return ov;
}

template <typename RenderShadowDataT>
inline bool positional_shadow_clears_region(const RenderShadowDataT &p_rs, const ShadowStaticCacheOverride &p_ov) {
	if (p_ov.copy_from_tex.is_valid()) {
		return false;
	}
	return !p_rs.static_cache_rebuild;
}

template <typename LightStorageT>
inline bool query_positional_static_shadow_state(
		LightStorageT *p_light_storage,
		RID p_shadow_atlas,
		RID p_light_instance,
		uint64_t p_static_version,
		bool &r_static_hit,
		bool &r_static_rebuild) {
	r_static_hit = false;
	r_static_rebuild = false;
	if (!p_light_storage || !p_shadow_atlas.is_valid() || !p_light_instance.is_valid() || p_static_version == 0) {
		return false;
	}
	if (p_light_storage->shadow_atlas_is_light_static_valid(p_shadow_atlas, p_light_instance, p_static_version)) {
		r_static_hit = true;
		return true;
	}
	r_static_rebuild = true;
	return true;
}

template <typename RenderDataT, typename LightStorageT, typename OverrideSlotT, typename RenderPassFn>
inline void dispatch_cube_shadow_passes(const RenderDataT *p_render_data, LightStorageT *p_light_storage, OverrideSlotT &r_override, RenderPassFn &&p_render_pass) {
	for (const int &index : p_render_data->cube_shadows) {
		const auto &rs = p_render_data->render_shadows[index];
		r_override = prepare_cube_shadow_static_target(rs, p_render_data->shadow_atlas, p_light_storage);
		p_render_pass(rs, rs.static_cache_rebuild ? rs.static_instances : rs.instances);
		r_override = ShadowStaticCacheOverride();
	}
}

template <typename RenderDataT, typename LightStorageT, typename OverrideSlotT, typename RenderPassFn>
inline void dispatch_positional_shadow_passes(const RenderDataT *p_render_data, LightStorageT *p_light_storage, OverrideSlotT &r_override, RenderPassFn &&p_render_pass) {
	const uint32_t count = p_render_data->shadows.size();
	for (uint32_t i = 0; i < count; i++) {
		const auto &rs = p_render_data->render_shadows[p_render_data->shadows[i]];
		r_override = prepare_positional_shadow_static_overlay(rs, p_render_data->shadow_atlas, p_light_storage, [&](const ShadowStaticCacheOverride &p_ov) {
			r_override = p_ov;
			p_render_pass(rs, rs.static_instances, false, false, true);
		});
		p_render_pass(rs, rs.instances, false, i == count - 1, positional_shadow_clears_region(rs, r_override));
		r_override = ShadowStaticCacheOverride();
	}
}
