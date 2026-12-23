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

#include "core/math/aabb.h"
#include "core/math/basis.h"
#include "core/math/plane.h"
#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/os/os.h"
#include "core/os/spin_lock.h"
#include "core/string/print_string.h"
#include "core/templates/rid.h"
#include "core/templates/vector.h"
#include "servers/rendering/rendering_server_enums.h"

#include <cstdint>

struct ShadowStaticCacheOverride {
	RID override_fb;
	RID copy_from_tex;
	RID copy_to_tex;
	bool force_dual_paraboloid = false;
};

struct StaticShadowInvalidationLog;

struct DirectionalShadowCacheContext {
	RID viewport;
	const StaticShadowInvalidationLog *invalidation = nullptr;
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
	uint32_t invalidation_cooldown_frames = 0;

	bool intersects_world_aabb(const AABB &p_aabb) const {
		const Vector3 c = p_aabb.get_center();
		const Vector3 e = p_aabb.size * 0.5;
		const Vector3 x_vec = light_basis.get_column(Vector3::AXIS_X);
		const Vector3 y_vec = light_basis.get_column(Vector3::AXIS_Y);
		const Vector3 z_vec = light_basis.get_column(Vector3::AXIS_Z);
		const real_t cx = x_vec.dot(c);
		const real_t rx = Math::abs(x_vec.x) * e.x + Math::abs(x_vec.y) * e.y + Math::abs(x_vec.z) * e.z;
		if (cx + rx < x_min || cx - rx > x_max) {
			return false;
		}
		const real_t cy = y_vec.dot(c);
		const real_t ry = Math::abs(y_vec.x) * e.x + Math::abs(y_vec.y) * e.y + Math::abs(y_vec.z) * e.z;
		if (cy + ry < y_min || cy - ry > y_max) {
			return false;
		}
		const real_t cz = z_vec.dot(c);
		const real_t rz = Math::abs(z_vec.x) * e.x + Math::abs(z_vec.y) * e.y + Math::abs(z_vec.z) * e.z;
		return cz + rz >= z_min_cam;
	}

	bool matches(const DirectionalCascadeMatchArgs &p_args) const {
		if (!valid || viewport != p_args.viewport || light_instance != p_args.light_instance || p_args.atlas_owner != p_args.light_instance) {
			return false;
		}
		if (shadow_mode != p_args.shadow_mode || atlas_generation != p_args.atlas_generation || scenario_static_version != p_args.scenario_version || effective_caster_mask != p_args.effective_caster_mask) {
			return false;
		}
		if (light_basis.get_column(0).dot(p_args.light_basis.get_column(0)) <= 0.999985 ||
				light_basis.get_column(1).dot(p_args.light_basis.get_column(1)) <= 0.999985 ||
				light_basis.get_column(2).dot(p_args.light_basis.get_column(2)) <= 0.999985) {
			return false;
		}
		return p_args.x_min >= x_min && p_args.x_max <= x_max && p_args.y_min >= y_min && p_args.y_max <= y_max && p_args.z_min >= z_min_cam && p_args.z_max <= z_max;
	}

	const char *mismatch_reason(const DirectionalCascadeMatchArgs &p_args) const {
		if (!valid || viewport != p_args.viewport || light_instance != p_args.light_instance || p_args.atlas_owner != p_args.light_instance) {
			return "new";
		}
		if (shadow_mode != p_args.shadow_mode || atlas_generation != p_args.atlas_generation || effective_caster_mask != p_args.effective_caster_mask) {
			return "setup";
		}
		for (int i = 0; i < 3; i++) {
			if (light_basis.get_column(i).dot(p_args.light_basis.get_column(i)) <= 0.999985) {
				return "sun_turned";
			}
		}
		if (p_args.x_min < x_min || p_args.x_max > x_max || p_args.y_min < y_min || p_args.y_max > y_max || p_args.z_min < z_min_cam || p_args.z_max > z_max) {
			return "camera_moved";
		}
		return "objects_changed";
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

	template <typename CascadeT, typename QueryT>
	void apply_hit(CascadeT &r_cascade, const QueryT &p_q) const {
		r_cascade.frustum = decltype(r_cascade.frustum)(build_planes(p_q.x_vec, p_q.y_vec, p_q.z_vec));
		r_cascade.projection = projection;
		r_cascade.transform = transform;
		r_cascade.zfar = zfar;
		r_cascade.split = p_q.split;
		r_cascade.shadow_texel_size = shadow_texel_size;
		r_cascade.bias_scale = bias_scale;
		r_cascade.range_begin = z_max - p_q.z_vec.dot(p_q.cam_origin);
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
		invalidation_cooldown_frames = 64;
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

struct StaticShadowInvalidationLog {
	static constexpr uint32_t RING_SIZE = 16384;

	struct Entry {
		uint64_t version = 0;
		AABB aabb;
		uint8_t cascade_mask = 0xFF;
		bool full = true;
	};

	uint64_t version = 1;
	uint64_t pending_version = 0;
	Entry ring[RING_SIZE];
	SpinLock concurrent_lock;

	void invalidate_aabb_concurrent(const AABB &p_aabb, uint8_t p_cascade_mask = 0xFF) {
		concurrent_lock.lock();
		invalidate_aabb(p_aabb, p_cascade_mask);
		concurrent_lock.unlock();
	}

	void invalidate_all() {
		version++;
		pending_version = 0;
		ring[version & (RING_SIZE - 1)] = { version, AABB(), 0xFF, true };
	}

	void invalidate_aabb(const AABB &p_aabb, uint8_t p_cascade_mask = 0xFF) {
		if (p_cascade_mask == 0) {
			return;
		}
		if (p_aabb.size == Vector3()) {
			invalidate_all();
			return;
		}
		if (pending_version == version && version > 1) {
			Entry &cur = ring[version & (RING_SIZE - 1)];
			if (!cur.full && cur.cascade_mask == p_cascade_mask && cur.aabb.intersects_inclusive(p_aabb)) {
				cur.aabb.merge_with(p_aabb);
				return;
			}
		}
		version++;
		pending_version = version;
		ring[version & (RING_SIZE - 1)] = { version, p_aabb, p_cascade_mask, false };
	}

	void seal_frame() {
		pending_version = 0;
	}

	bool affects_cascade(uint64_t p_cached_version, const DirectionalCascadeCache &p_cc, int p_cascade_idx = -1) const {
		if (p_cached_version == version) {
			return false;
		}
		if (version < p_cached_version || (version - p_cached_version) > RING_SIZE) {
			return true;
		}
		for (uint64_t v = p_cached_version + 1; v <= version; v++) {
			const Entry &e = ring[v & (RING_SIZE - 1)];
			if (e.version != v || e.full) {
				return true;
			}
			if (p_cascade_idx >= 0 && p_cascade_idx < 8 && (e.cascade_mask & (1u << p_cascade_idx)) == 0) {
				continue;
			}
			if (p_cc.intersects_world_aabb(e.aabb)) {
				return true;
			}
		}
		return false;
	}
};

template <typename ScenarioT>
inline void bump_static_shadow_version_if_geometry(ScenarioT *p_scenario, RSE::InstanceType p_base_type) {
	if (p_scenario && ((1 << p_base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		p_scenario->static_shadow_invalidation.invalidate_all();
	}
}

template <typename InstanceDataT, typename ScenarioT, typename InstanceT>
inline void invalidate_static_shadow_for_instance(ScenarioT *p_scenario, const InstanceT *p_instance, bool p_force = false) {
	if (!p_scenario || !((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) || ((p_instance->base_type == RSE::INSTANCE_PARTICLES || p_instance->skeleton.is_valid()) && p_instance->static_shadow_cached_cascades == 0)) {
		return;
	}
	if (!p_force && p_instance->array_index >= 0 && !InstanceDataT::casts_raster_shadow(p_scenario->instance_data[p_instance->array_index].flags)) {
		return;
	}
	AABB box = p_instance->transformed_aabb;
	if (p_instance->prev_transformed_aabb.size != Vector3()) {
		box = box.size != Vector3() ? box.merge(p_instance->prev_transformed_aabb) : p_instance->prev_transformed_aabb;
	}
	if (box.size != Vector3()) {
		p_scenario->static_shadow_invalidation.invalidate_aabb(box);
	} else if (p_instance->static_shadow_cached_cascades != 0) {
		p_scenario->static_shadow_invalidation.invalidate_all();
	}
}

static constexpr uint64_t STATIC_SHADOW_SETTLE_FRAMES = 120;

template <typename InstanceT, typename InstanceDataT>
inline void mark_dynamic_shadow_caster_on_transform(InstanceT *p_instance, uint64_t p_frame = 0) {
	if (p_instance->scenario && p_instance->array_index >= 0 && ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		p_instance->static_shadow_last_mutated_frame = p_frame;
		uint32_t &flags = p_instance->scenario->instance_data[p_instance->array_index].flags;
		if (!(flags & InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER)) {
			flags |= InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER;
			if (InstanceDataT::casts_raster_shadow(flags)) {
				invalidate_static_shadow_for_instance<InstanceDataT>(p_instance->scenario, p_instance, true);
			}
		}
	}
}

template <typename InstanceT, typename InstanceDataT>
inline void bump_static_shadow_on_visibility(InstanceT *p_instance, bool p_force = false) {
	if (p_instance->scenario && ((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		bool is_dyn = p_instance->array_index >= 0 && (p_instance->scenario->instance_data[p_instance->array_index].flags & InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER);
		if (!is_dyn) {
			invalidate_static_shadow_for_instance<InstanceDataT>(p_instance->scenario, p_instance, p_force);
		}
	}
}

template <typename InstanceT>
inline bool is_range_end_only_visibility(const InstanceT *p_instance) {
	return p_instance != nullptr && p_instance->visibility_parent == nullptr && p_instance->visibility_range_begin <= 0.0f && p_instance->visibility_range_end > 0.0f;
}

template <typename InstanceDataT, typename InstanceT>
inline void invalidate_static_shadow_on_visibility_range_flip(const InstanceT *p_instance, bool p_was_range_end_only) {
}

template <typename InstanceT, typename InstanceDataT, typename GeomDataT>
inline bool is_instance_dynamic_shadow_caster(const InstanceT *p_instance) {
	if (p_instance->base_type == RSE::INSTANCE_PARTICLES || p_instance->skeleton.is_valid() || is_range_end_only_visibility(p_instance)) {
		return true;
	}
	if (p_instance->base_data && static_cast<const GeomDataT *>(p_instance->base_data)->material_is_animated) {
		return true;
	}
	if (p_instance->scenario && p_instance->array_index >= 0 && (p_instance->scenario->instance_data[p_instance->array_index].flags & InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER)) {
		return true;
	}
	return false;
}

template <typename InstanceT, typename InstanceDataT, typename GeomDataT>
inline void invalidate_static_shadow_on_aabb_change(InstanceT *p_instance, uint64_t p_frame = 0) {
	if (!p_instance->scenario || p_instance->array_index < 0 || !((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		return;
	}
	uint32_t &flags = p_instance->scenario->instance_data[p_instance->array_index].flags;
	if (!InstanceDataT::casts_raster_shadow(flags)) {
		return;
	}
	p_instance->static_shadow_last_mutated_frame = p_frame;
	if (!is_instance_dynamic_shadow_caster<InstanceT, InstanceDataT, GeomDataT>(p_instance)) {
		flags |= InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER;
		invalidate_static_shadow_for_instance<InstanceDataT>(p_instance->scenario, p_instance, true);
	}
}

template <typename InstanceT, typename InstanceDataT, typename GeomDataT>
inline void invalidate_static_shadow_on_bvh_insert(const InstanceT *p_instance) {
	if (!p_instance->scenario || !((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		return;
	}
	if (!InstanceDataT::casts_raster_shadow(p_instance->cast_shadows != RSE::SHADOW_CASTING_SETTING_OFF, p_instance->no_raster_shadow)) {
		return;
	}
	if (!is_instance_dynamic_shadow_caster<InstanceT, InstanceDataT, GeomDataT>(p_instance)) {
		p_instance->scenario->static_shadow_invalidation.invalidate_aabb(p_instance->transformed_aabb);
	}
}

template <typename InstanceT, typename InstanceDataT>
inline void handle_static_shadow_dependency_update(InstanceT *p_instance, bool p_is_animated, uint64_t p_frame = 0) {
	if (!p_instance->scenario || p_instance->array_index < 0 || !((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK)) {
		return;
	}
	uint32_t &flags = p_instance->scenario->instance_data[p_instance->array_index].flags;
	if (p_is_animated || (flags & InstanceDataT::FLAG_STATIC_SHADOW_DEP_SEEN)) {
		mark_dynamic_shadow_caster_on_transform<InstanceT, InstanceDataT>(p_instance, p_frame);
	} else {
		flags |= InstanceDataT::FLAG_STATIC_SHADOW_DEP_SEEN;
		bump_static_shadow_on_visibility<InstanceT, InstanceDataT>(p_instance);
	}
}

template <typename InstanceDataT, typename GeomDataT, typename ScenarioT>
inline bool try_promote_settled_dynamic_shadow_caster(InstanceDataT &r_idata, uint32_t p_shadow_base_type, ScenarioT *p_scenario, uint64_t p_frame, bool p_any_hit) {
	if (!(r_idata.flags & InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER) || p_shadow_base_type == RSE::INSTANCE_PARTICLES) {
		return false;
	}
	const auto *inst = r_idata.instance;
	if (!inst || inst->skeleton.is_valid()) {
		return false;
	}
	if (inst->base_data && static_cast<const GeomDataT *>(inst->base_data)->material_is_animated) {
		return false;
	}
	if (p_frame <= inst->static_shadow_last_mutated_frame || (p_frame - inst->static_shadow_last_mutated_frame) < STATIC_SHADOW_SETTLE_FRAMES) {
		return false;
	}
	r_idata.flags &= ~InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER;
	if (p_any_hit && p_scenario) {
		p_scenario->static_shadow_invalidation.invalidate_aabb_concurrent(inst->transformed_aabb);
	}
	return p_any_hit;
}

template <typename InstanceDataT, typename GeomDataT>
inline bool is_always_dynamic_directional_shadow_caster(const InstanceDataT &p_idata, uint32_t p_shadow_base_type) {
	if ((p_idata.flags & InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER) || p_shadow_base_type == RSE::INSTANCE_PARTICLES) {
		return true;
	}
	const auto *inst = p_idata.instance;
	if (inst->skeleton.is_valid()) {
		return true;
	}
	if (inst->base_data && static_cast<const GeomDataT *>(inst->base_data)->material_is_animated) {
		return true;
	}
	return false;
}

template <typename InstanceDataT, typename GeomDataT>
inline bool is_dynamic_directional_shadow_caster(const InstanceDataT &p_idata, uint32_t p_shadow_base_type) {
	return is_always_dynamic_directional_shadow_caster<InstanceDataT, GeomDataT>(p_idata, p_shadow_base_type) || is_range_end_only_visibility(p_idata.instance);
}

template <typename InstanceT>
inline bool is_range_end_dynamic_for_cascade(const InstanceT *p_instance, real_t p_cascade_split, real_t p_cam_dist = -1.0, real_t p_range_margin = 0.0) {
	return false;
}

template <typename CullT>
inline void query_static_shadow_cache_state(const CullT *p_cull, bool &r_active, bool &r_any_hit) {
	r_active = false;
	r_any_hit = false;
	if (!p_cull || p_cull->shadow_count == 0) {
		return;
	}
	const auto &sh = p_cull->shadows[0];
	for (uint32_t k = 0; k < sh.cascade_count; k++) {
		if (sh.cascades[k].static_cache_hit) {
			r_active = true;
			r_any_hit = true;
		} else if (sh.cascades[k].static_cache_rebuild) {
			r_active = true;
		}
	}
}

template <typename ShadowT, typename InstanceT>
inline uint8_t static_shadow_cascade_mask_for_instance(const ShadowT &p_shadow, const InstanceT *p_instance) {
	uint8_t mask = 0;
	for (uint32_t k = 0; k < p_shadow.cascade_count && k < 8; k++) {
		if (!is_range_end_dynamic_for_cascade(p_instance, p_shadow.cascades[k].split)) {
			mask |= uint8_t(1u << k);
		}
	}
	return mask;
}

template <typename InstanceDataT, typename GeomDataT, typename ScenarioT>
inline bool sync_static_shadow_visibility_transition(InstanceDataT &r_idata, ScenarioT *p_scenario, bool p_now_hidden, bool p_any_hit, real_t p_min_cached_split = -1.0, uint8_t p_static_cascade_mask = 0xFF, uint8_t *p_cached_mask = nullptr) {
	const auto *inst = r_idata.instance;
	const uint8_t cached_bits = p_cached_mask ? *p_cached_mask : 0u;
	const uint8_t effective_mask = uint8_t(p_static_cascade_mask | cached_bits);
	if (!inst || effective_mask == 0 || (inst->visibility_parent == nullptr && inst->visibility_range_begin <= 0.0f)) {
		return false;
	}
	const bool was_hidden = (r_idata.flags & InstanceDataT::FLAG_STATIC_SHADOW_VIS_HIDDEN) != 0;
	if (p_now_hidden == was_hidden) {
		return false;
	}
	const uint32_t shadow_base_type = r_idata.flags & InstanceDataT::FLAG_BASE_TYPE_MASK;
	const bool cached_in_static = cached_bits != 0;
	const bool is_dyn = is_always_dynamic_directional_shadow_caster<InstanceDataT, GeomDataT>(r_idata, shadow_base_type) ||
			(!cached_in_static && (p_min_cached_split < 0.0 ? is_range_end_only_visibility(inst) : is_range_end_dynamic_for_cascade(inst, p_min_cached_split)));
	if (is_dyn) {
		return false;
	}
	if (p_now_hidden) {
		r_idata.flags |= InstanceDataT::FLAG_STATIC_SHADOW_VIS_HIDDEN;
	} else {
		r_idata.flags &= ~InstanceDataT::FLAG_STATIC_SHADOW_VIS_HIDDEN;
	}
	if (p_cached_mask) {
		*p_cached_mask = 0;
	}
	if (p_any_hit && p_scenario) {
		p_scenario->static_shadow_invalidation.invalidate_aabb_concurrent(inst->transformed_aabb, effective_mask);
	}
	return p_any_hit && !p_now_hidden;
}

struct DirectionalShadowStaticAtlas {
	RID depth;
	RID fb;
	uint64_t generation = 0;
	RID owner;

	void invalidate() {
		generation++;
		owner = RID();
	}

	template <typename RDT>
	void reset(RDT *p_rd) {
		if (depth.is_valid()) {
			p_rd->free_rid(depth);
			depth = RID();
			fb = RID();
		}
		invalidate();
	}

	template <typename RDT>
	bool ensure(RDT *p_rd, int p_size, typename RDT::DataFormat p_format, uint32_t p_usage_bits) {
		if (depth.is_valid() && fb.is_valid()) {
			return true;
		}
		if (p_size <= 0) {
			return false;
		}
		if (depth.is_valid()) {
			p_rd->free_rid(depth);
			depth = RID();
			fb = RID();
		}
		typename RDT::TextureFormat tf;
		tf.format = p_format;
		tf.width = p_size;
		tf.height = p_size;
		tf.usage_bits = p_usage_bits | RDT::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
		depth = p_rd->texture_create(tf, typename RDT::TextureView());
		if (depth.is_valid()) {
			Vector<RID> fb_tex;
			fb_tex.push_back(depth);
			fb = p_rd->framebuffer_create(fb_tex);
		}
		if (!depth.is_valid() || !fb.is_valid()) {
			reset(p_rd);
			return false;
		}
		return true;
	}
};

inline DirectionalShadowCacheContext make_directional_shadow_cache_context(RID p_viewport, StaticShadowInvalidationLog *p_invalidation, uint32_t p_visible_layers, bool p_enabled) {
	if (p_invalidation) {
		p_invalidation->seal_frame();
	}
	DirectionalShadowCacheContext ctx;
	ctx.viewport = p_viewport;
	ctx.invalidation = p_invalidation;
	ctx.visible_layers = p_visible_layers;
	ctx.enabled = p_enabled && p_invalidation != nullptr;
	return ctx;
}

struct DirectionalShadowSessionKey {
	int shadow_index = 0;
	uint32_t caster_mask = 0;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
};

struct DirectionalCascadeHitQuery {
	int split_idx = 0;
	Basis light_basis;
	real_t x_min = 0;
	real_t x_max = 0;
	real_t y_min = 0;
	real_t y_max = 0;
	real_t z_min = 0;
	real_t z_max = 0;
	Vector3 x_vec;
	Vector3 y_vec;
	Vector3 z_vec;
	Vector3 cam_origin;
	real_t split = 0;
};

struct DirectionalCascadeMissRecord {
	int split_idx = 0;
	Basis light_basis;
	real_t x_min_cam = 0;
	real_t x_max_cam = 0;
	real_t y_min_cam = 0;
	real_t y_max_cam = 0;
	real_t z_min_cam = 0;
	real_t z_max = 0;
};

struct DirectionalShadowLightCacheSession {
	bool active = false;
	bool any_rebuilt = false;
	mutable const char *miss_reason = "";
	RID viewport;
	RID light_instance;
	RID atlas_owner;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	uint64_t atlas_generation = 0;
	const StaticShadowInvalidationLog *invalidation = nullptr;
	uint64_t scenario_version = 0;
	uint32_t effective_caster_mask = 0;
	DirectionalCascadeCache *caches = nullptr;

	template <typename LightDataT, typename LightStorageT>
	DirectionalShadowLightCacheSession(const DirectionalShadowCacheContext &p_ctx, const DirectionalShadowSessionKey &p_key, LightDataT *p_light, LightStorageT *p_light_storage) {
		active = p_ctx.enabled && p_key.shadow_index == 0 && p_ctx.invalidation != nullptr;
		if (!active) {
			return;
		}
		viewport = p_ctx.viewport;
		light_instance = p_light->instance;
		shadow_mode = p_key.shadow_mode;
		atlas_generation = p_light_storage->directional_shadow_get_static_atlas_generation();
		atlas_owner = p_light_storage->directional_shadow_get_static_atlas_owner();
		invalidation = p_ctx.invalidation;
		scenario_version = p_ctx.invalidation->version;
		effective_caster_mask = p_ctx.visible_layers & p_key.caster_mask;
		caches = p_light->cascade_cache;
		if (atlas_owner != light_instance) {
			invalidate_directional_cascade_cache(caches);
		}
	}

	template <typename CascadeT>
	bool try_hit(const DirectionalCascadeHitQuery &p_q, CascadeT &r_cascade) const {
		if (!active) {
			return false;
		}
		DirectionalCascadeCache &cc = caches[p_q.split_idx];
		if (cc.valid && cc.scenario_static_version != scenario_version && !invalidation->affects_cascade(cc.scenario_static_version, cc, p_q.split_idx)) {
			cc.scenario_static_version = scenario_version;
		}
		DirectionalCascadeMatchArgs args;
		args.viewport = viewport;
		args.light_instance = light_instance;
		args.atlas_owner = atlas_owner;
		args.shadow_mode = shadow_mode;
		args.atlas_generation = atlas_generation;
		args.scenario_version = scenario_version;
		args.effective_caster_mask = effective_caster_mask;
		args.light_basis = p_q.light_basis;
		args.x_min = p_q.x_min;
		args.x_max = p_q.x_max;
		args.y_min = p_q.y_min;
		args.y_max = p_q.y_max;
		args.z_min = p_q.z_min;
		args.z_max = p_q.z_max;
		if (!cc.matches(args)) {
			miss_reason = cc.mismatch_reason(args);
			if (cc.valid && cc.scenario_static_version != scenario_version) {
				args.scenario_version = cc.scenario_static_version;
				if (cc.matches(args)) {
					if (any_rebuilt || cc.invalidation_cooldown_frames > 0) {
						if (cc.invalidation_cooldown_frames > 0) {
							cc.invalidation_cooldown_frames--;
						}
						cc.apply_hit(r_cascade, p_q);
						return true;
					}
				}
			}
			return false;
		}
		if (cc.invalidation_cooldown_frames > 0) {
			cc.invalidation_cooldown_frames--;
		}
		cc.apply_hit(r_cascade, p_q);
		return true;
	}

	template <typename CascadeT>
	void record_miss(const DirectionalCascadeMissRecord &p_rec, CascadeT &r_cascade) {
		r_cascade.static_cache_hit = false;
		r_cascade.static_cache_rebuild = active;
		if (!active) {
			return;
		}
		DirectionalCascadeStoreArgs args;
		args.viewport = viewport;
		args.light_instance = light_instance;
		args.shadow_mode = shadow_mode;
		args.atlas_generation = atlas_generation;
		args.scenario_version = scenario_version;
		args.effective_caster_mask = effective_caster_mask;
		args.light_basis = p_rec.light_basis;
		args.x_min = p_rec.x_min_cam;
		args.x_max = p_rec.x_max_cam;
		args.y_min = p_rec.y_min_cam;
		args.y_max = p_rec.y_max_cam;
		args.z_min_cam = p_rec.z_min_cam;
		args.z_max = p_rec.z_max;
		args.projection = r_cascade.projection;
		args.transform = r_cascade.transform;
		args.texel_size = r_cascade.shadow_texel_size;
		args.uv_scale = r_cascade.uv_scale;
		caches[p_rec.split_idx].store(args);
		static const bool log_redraws = OS::get_singleton() && OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
		if (unlikely(log_redraws)) {
			print_line(vformat("[GARDEN_SUN_REDRAW] cascade=%d reason=%s second_in_frame=%s", p_rec.split_idx, miss_reason, any_rebuilt));
		}
		any_rebuilt = true;
	}

	template <typename LightStorageT>
	void finish(LightStorageT *p_light_storage) const {
		if (any_rebuilt) {
			p_light_storage->directional_shadow_set_static_atlas_owner(light_instance);
		}
	}
};

template <typename RenderShadowDataT, typename CascadeT, typename InstanceListT>
inline void copy_directional_shadow_static_cache(RenderShadowDataT &r_dst, const CascadeT &p_cascade, InstanceListT &p_static_list) {
	r_dst.static_cache_hit = p_cascade.static_cache_hit;
	r_dst.static_cache_rebuild = p_cascade.static_cache_rebuild;
	if (p_cascade.static_cache_rebuild) {
		r_dst.static_instances.merge_unordered(p_static_list);
	}
}

template <typename RenderShadowDataT>
inline void clear_directional_shadow_static_cache(RenderShadowDataT &r_dst) {
	r_dst.static_instances.clear();
	r_dst.static_cache_hit = false;
	r_dst.static_cache_rebuild = false;
	r_dst.force_dual_paraboloid = false;
}

template <typename RenderShadowDataT, typename LightStorageT, typename EmitStaticFn>
inline ShadowStaticCacheOverride prepare_directional_shadow_static_overlay(const RenderShadowDataT &p_rs, LightStorageT *p_light_storage, EmitStaticFn &&p_emit_static) {
	if (!p_rs.static_cache_rebuild && !p_rs.static_cache_hit) {
		return ShadowStaticCacheOverride();
	}
	if (p_light_storage->ensure_directional_shadow_static_atlas()) {
		if (p_rs.static_cache_rebuild) {
			p_emit_static({ p_light_storage->directional_shadow_get_static_fb(), RID(), RID() });
		}
		return { RID(), p_light_storage->directional_shadow_get_static_texture(), p_light_storage->directional_shadow_get_texture() };
	}
	if (p_rs.static_cache_rebuild) {
		p_emit_static(ShadowStaticCacheOverride());
	}
	return ShadowStaticCacheOverride();
}

template <typename ListT, typename GeomT>
struct DirectionalShadowRouteTarget {
	ListT *static_list = nullptr;
	ListT *dyn_list = nullptr;
	GeomT geom = nullptr;
	bool *mesh_visible = nullptr;
};

template <typename CascadeT, typename ListT, typename GeomT, typename InFrustumFn, typename LightCullFn>
inline void route_directional_shadow_caster(const CascadeT &p_cc, bool p_is_dynamic, DirectionalShadowRouteTarget<ListT, GeomT> p_target, InFrustumFn &&p_in_frustum, LightCullFn &&p_light_cull, uint8_t *p_cached_mask = nullptr, uint8_t p_cascade_bit = 0) {
	if (p_cc.static_cache_hit && !p_is_dynamic) {
		return;
	}
	if (p_cc.static_cache_rebuild && !p_is_dynamic) {
		const bool inside = p_in_frustum();
		if (p_cached_mask) {
			*p_cached_mask = inside ? (*p_cached_mask | p_cascade_bit) : (*p_cached_mask & uint8_t(~p_cascade_bit));
		}
		if (inside) {
			p_target.static_list->push_back(p_target.geom);
			*p_target.mesh_visible = true;
		}
		return;
	}
	if (p_cc.static_cache_rebuild && p_cached_mask) {
		*p_cached_mask &= uint8_t(~p_cascade_bit);
	}
	if (p_light_cull() && p_in_frustum()) {
		p_target.dyn_list->push_back(p_target.geom);
		*p_target.mesh_visible = true;
	}
}
