/**************************************************************************/
/*  ray_scene_lights.cpp                                                 */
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

#include "GardenCore/rendering/garden_render_hooks.h"
#include "GardenCore/rendering/gi_stack/gi_epochs.h"
#include "ray_scene.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/templates/hashfuncs.h"
#include "core/templates/sort_array.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_method.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

#include <cfloat>

using namespace RendererRD;

void RayScene::pack_area(const Basis &p_basis, const Vector2 &p_area_size, Light &r_light) {
	const Vector3 half_a = p_basis.get_column(Vector3::AXIS_X).normalized() * (p_area_size.x * 0.5f);
	const Vector3 half_b = p_basis.get_column(Vector3::AXIS_Y).normalized() * (p_area_size.y * 0.5f);
	for (int k = 0; k < 3; k++) {
		r_light.half_a[k] = half_a[k];
		r_light.half_b[k] = half_b[k];
	}
	r_light.area = p_area_size.x * p_area_size.y;
}

void RayScene::pack_shape(RSE::LightType p_type, const Basis &p_basis, const Vector2 &p_area_size, float p_direct_size, Light &r_light) {
	if (p_type == RSE::LIGHT_AREA) {
		pack_area(p_basis, p_area_size, r_light);
	} else if (p_type != RSE::LIGHT_DIRECTIONAL) {
		r_light.area = p_direct_size;
	}
}

void RayScene::_pack_light(RID p_light_instance, bool p_physical_units, float p_exposure, uint32_t p_limit, LocalVector<Light> &r_lights, LocalVector<RID> *r_ids) {
	LightStorage *light_storage = LightStorage::get_singleton();
	if (!light_storage->owns_light_instance(p_light_instance)) {
		return;
	}
	const RID light = light_storage->light_instance_get_base_light(p_light_instance);
	const RSE::LightType type = light_storage->light_get_type(light);
	if (type == RSE::LIGHT_DIRECTIONAL && light_storage->light_directional_get_sky_mode(light) == RSE::LIGHT_DIRECTIONAL_SKY_MODE_SKY_ONLY) {
		return;
	}
	const Vector2 area_size = type == RSE::LIGHT_AREA ? light_storage->light_area_get_size(light) : Vector2();
	if (type == RSE::LIGHT_AREA && !(area_size.x > 0.0f && area_size.y > 0.0f)) {
		return;
	}
	if (r_lights.size() >= p_limit) {
		light_list_trimmed = true;
		return;
	}

	const Transform3D transform = light_storage->light_instance_get_base_transform(p_light_instance);
	const Vector3 direction = -transform.basis.get_column(Vector3::AXIS_Z).normalized();
	const Vector3 position = transform.origin - anchor;
	const Color color = light_storage->light_get_color(light).srgb_to_linear();

	float raw_e = light_storage->light_get_param(light, RSE::LIGHT_PARAM_ENERGY);
	if (light_storage->light_is_negative(light)) {
		raw_e = -raw_e;
	}
	const float int_p = light_storage->light_get_param(light, RSE::LIGHT_PARAM_INTENSITY);
	const bool a_norm = type == RSE::LIGHT_AREA && light_storage->light_area_get_normalize_energy(light);
	const float direct_e = light_energy(raw_e, int_p, type, p_physical_units, p_exposure, area_size, a_norm);
	const float energy = light_energy(raw_e * light_storage->light_get_param(light, RSE::LIGHT_PARAM_INDIRECT_ENERGY), int_p, type, p_physical_units, p_exposure, area_size, a_norm);

	Light packed = {};
	for (int k = 0; k < 3; k++) {
		packed.direction[k] = direction[k];
		packed.position[k] = position[k];
	}
	packed.color[0] = color.r;
	packed.color[1] = color.g;
	packed.color[2] = color.b;
	packed.energy = energy;
	packed.type = type;
	packed.attenuation = light_storage->light_get_param(light, RSE::LIGHT_PARAM_ATTENUATION);
	packed.inv_radius = 1.0f / MAX(0.001f, light_storage->light_get_param(light, RSE::LIGHT_PARAM_RANGE));
	packed.cos_spot_angle = Math::cos(Math::deg_to_rad(light_storage->light_get_param(light, RSE::LIGHT_PARAM_SPOT_ANGLE)));
	packed.inv_spot_attenuation = 1.0f / MAX(0.0001f, light_storage->light_get_param(light, RSE::LIGHT_PARAM_SPOT_ATTENUATION));
	packed.caster_mask = light_storage->light_get_shadow_caster_mask(light);
	packed.pad = p_light_instance.get_local_index();
	DirectLightInfo dinfo;
	dinfo.direct_e = direct_e;
	dinfo.clearance = type != RSE::LIGHT_DIRECTIONAL ? light_storage->light_get_direct_clearance(light) : 0.0f;
	dinfo.radius = type != RSE::LIGHT_DIRECTIONAL ? light_storage->light_get_direct_size(light) : 0.0f;
	dinfo.casts_shadow = light_storage->light_has_shadow(light) || light_storage->light_is_direct_owned(light);
	dinfo.shell_count = type != RSE::LIGHT_DIRECTIONAL ? light_storage->light_get_direct_shells(light, dinfo.shell_instance, dinfo.shell_surface, 4) : 0;
	direct_energy_by_pad[packed.pad] = dinfo;
	{
		static HashSet<RID> lamp_near_printed;
		const Variant debug_near = ProjectSettings::get_singleton()->get_setting("rendering/global_illumination/ray_scene/debug_emitters_near", Variant());
		if (debug_near.get_type() == Variant::VECTOR3 && !lamp_near_printed.has(p_light_instance)) {
			const Vector3 near_world = debug_near;
			const float radius = float(ProjectSettings::get_singleton()->get_setting("rendering/global_illumination/ray_scene/debug_emitters_radius", 8.0));
			const float distance = transform.origin.distance_to(near_world);
			if (distance <= radius) {
				lamp_near_printed.insert(p_light_instance);
				print_line(vformat("LAMP_NEAR type %d distance %.2f world %s intensity_lm %.2f energy %.4f indirect %.4f color %.3f %.3f %.3f range %.2f cull_mask %d", int(type), distance, transform.origin, light_storage->light_get_param(light, RSE::LIGHT_PARAM_INTENSITY), light_storage->light_get_param(light, RSE::LIGHT_PARAM_ENERGY), light_storage->light_get_param(light, RSE::LIGHT_PARAM_INDIRECT_ENERGY), color.r, color.g, color.b, light_storage->light_get_param(light, RSE::LIGHT_PARAM_RANGE), int(light_storage->light_get_cull_mask(light))));
			}
		}
	}
	pack_shape(type, transform.basis, area_size, light_storage->light_get_direct_size(light), packed);
	if (type != RSE::LIGHT_DIRECTIONAL) {
		census.candidates++;
		census.area_candidates += type == RSE::LIGHT_AREA;
		census.area_projected += type == RSE::LIGHT_AREA && light_storage->light_area_get_texture(light).is_valid();
		census.masked_candidates += packed.caster_mask != 0xFFFFFFFFu;
	}
	if (tracker_observes(type, tracker_region, light_storage->light_instance_get_base_aabb(p_light_instance))) {
		_light_tracker_observe(p_light_instance, packed, anchor);
	}
	if (r_ids) {
		r_ids->push_back(p_light_instance);
	}
	if (type == RSE::LIGHT_DIRECTIONAL && r_lights.size() < 32 && direction.y < 0.0f && light_storage->light_directional_get_cloud_shadow_texture(light).is_valid()) {
		cloud_mapped_mask |= 1u << r_lights.size();
	}
	r_lights.push_back(packed);
}

struct LightOrder {
	bool operator()(const RayScene::Light &p_a, const RayScene::Light &p_b) const {
		for (int k = 0; k < 3; k++) {
			if (p_a.position[k] != p_b.position[k]) {
				return p_a.position[k] < p_b.position[k];
			}
		}
		return p_a.inv_radius < p_b.inv_radius;
	}
};

struct LightNearer {
	Vector3 camera;
	static float score(const RayScene::Light &p_light, const Vector3 &p_camera) {
		float reach = 1.0f / p_light.inv_radius;
		if (p_light.type == uint32_t(RSE::LIGHT_AREA)) {
			reach += Math::sqrt(Vector3(p_light.half_a[0], p_light.half_a[1], p_light.half_a[2]).length_squared() + Vector3(p_light.half_b[0], p_light.half_b[1], p_light.half_b[2]).length_squared());
		}
		return Vector3(p_light.position[0], p_light.position[1], p_light.position[2]).distance_to(p_camera) - reach;
	}
	bool operator()(const RayScene::Light &p_a, const RayScene::Light &p_b) const {
		return score(p_a, camera) < score(p_b, camera);
	}
};

static double light_power(const RayScene::Light &p_light) {
	return double(p_light.energy) * (0.2126 * p_light.color[0] + 0.7152 * p_light.color[1] + 0.0722 * p_light.color[2]);
}

static double light_pick_power(const RayScene::Light &p_light) {
	double power = double(p_light.energy) * (0.2126 * p_light.color[0] + 0.7152 * p_light.color[1] + 0.0722 * p_light.color[2]);
	if (p_light.type == uint32_t(RSE::LIGHT_AREA)) {
		power *= double(p_light.area);
	}
	return Math::is_finite(power) && power > 0.0 ? power : 0.0;
}

static constexpr uint32_t CANDIDATE_HASH_SEED = 0x9E3779B9u;
static constexpr double CANDIDATE_ENERGY_TOLERANCE = 1e-5;

static double power_share(double p_part, double p_rest) {
	return p_part + p_rest > 0.0 ? p_part / (p_part + p_rest) : 0.0;
}

static float light_pick_cell() {
	const int cell = GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/light_pick_cell");
	return (cell == 8 || cell == 32 || cell == 64) ? float(cell) : 16.0f;
}

void RayScene::select_nearest(LocalVector<Light> &r_lights, LocalVector<Light> &r_local_lights, const Vector3 &p_camera, uint32_t p_max_lights, uint32_t p_reserved_area, double p_inv_exposure, LightCensus &r_census) {
	if (r_lights.size() + r_local_lights.size() > p_max_lights) {
		const uint32_t keep = p_max_lights - r_lights.size();
		SortArray<Light, LightNearer> nearest;
		nearest.compare.camera = p_camera;
		LocalVector<Light> area;
		LocalVector<Light> rest;
		for (const Light &light : r_local_lights) {
			if (light.type == uint32_t(RSE::LIGHT_AREA)) {
				area.push_back(light);
			} else {
				rest.push_back(light);
			}
		}
		const uint32_t reserved = MIN(MIN(area.size(), p_reserved_area), keep);
		if (area.size() > reserved) {
			nearest.nth_element(0, area.size(), reserved, area.ptr());
		}
		for (uint32_t i = reserved; i < area.size(); i++) {
			rest.push_back(area[i]);
		}
		const uint32_t rest_keep = keep - reserved;
		if (rest.size() > rest_keep) {
			nearest.nth_element(0, rest.size(), rest_keep, rest.ptr());
		}
		for (uint32_t i = rest_keep; i < rest.size(); i++) {
			const double power = light_pick_power(rest[i]) * p_inv_exposure;
			if (rest[i].type == uint32_t(RSE::LIGHT_AREA)) {
				r_census.cut_area++;
				r_census.cut_area_power += power;
			} else {
				r_census.cut_nonarea++;
				r_census.cut_nonarea_power += power;
			}
			if (rest[i].caster_mask != 0xFFFFFFFFu) {
				r_census.masked_cut++;
				r_census.masked_cut_energy += light_power(rest[i]);
			}
		}
		rest.resize(MIN(rest.size(), rest_keep));
		r_census.area_reserved = reserved;
		r_local_lights.clear();
		for (uint32_t i = 0; i < reserved; i++) {
			r_local_lights.push_back(area[i]);
		}
		for (const Light &light : rest) {
			r_local_lights.push_back(light);
		}
	}
	for (const Light &light : r_local_lights) {
		r_census.area_packed += light.type == uint32_t(RSE::LIGHT_AREA);
		const double power = light_pick_power(light) * p_inv_exposure;
		if (light.type == uint32_t(RSE::LIGHT_AREA)) {
			r_census.packed_area_power += power;
		} else {
			r_census.packed_nonarea_power += power;
		}
		if (light.caster_mask != 0xFFFFFFFFu) {
			r_census.masked_packed_energy += light_power(light);
		}
	}
	SortArray<Light, LightOrder> ordered;
	ordered.sort(r_local_lights.ptr(), r_local_lights.size());
	for (const Light &light : r_local_lights) {
		r_lights.push_back(light);
	}
}

void RayScene::_select_lights(const Vector3 &p_camera, double p_inv_exposure) {
	select_nearest(lights, local_lights, p_camera, max_lights, reserved_area_lights, p_inv_exposure, census);
}

struct PickBetter {
	bool operator()(const RayScene::PickKey &p_a, const RayScene::PickKey &p_b) const {
		if (p_a.importance != p_b.importance) {
			return p_a.importance > p_b.importance;
		}
		if (p_a.distance != p_b.distance) {
			return p_a.distance < p_b.distance;
		}
		if (p_a.kept != p_b.kept) {
			return p_a.kept > p_b.kept;
		}
		if (p_a.rid != p_b.rid) {
			return p_a.rid < p_b.rid;
		}
		return p_a.index < p_b.index;
	}
};

struct PickOrder {
	const RayScene::Light *lights = nullptr;
	const RID *ids = nullptr;
	static int compare(float p_a, float p_b) {
		const bool a_nan = Math::is_nan(p_a);
		const bool b_nan = Math::is_nan(p_b);
		if (a_nan || b_nan) {
			return a_nan == b_nan ? 0 : (a_nan ? 1 : -1);
		}
		return p_a < p_b ? -1 : (p_b < p_a ? 1 : 0);
	}
	bool operator()(uint32_t p_a, uint32_t p_b) const {
		const RayScene::Light &a = lights[p_a];
		const RayScene::Light &b = lights[p_b];
		for (int k = 0; k < 3; k++) {
			const int order = compare(a.position[k], b.position[k]);
			if (order != 0) {
				return order < 0;
			}
		}
		const int radius_order = compare(a.inv_radius, b.inv_radius);
		if (radius_order != 0) {
			return radius_order < 0;
		}
		if (ids[p_a].get_id() != ids[p_b].get_id()) {
			return ids[p_a].get_id() < ids[p_b].get_id();
		}
		return p_a < p_b;
	}
};

static double pick_importance(const RayScene::Light &p_light, const Vector3 &p_cell_origin, double p_cell) {
	const double power = light_pick_power(p_light);
	if (power <= 0.0) {
		return 0.0;
	}
	for (int k = 0; k < 3; k++) {
		if (!Math::is_finite(p_light.position[k])) {
			return 0.0;
		}
	}
	double squared = 0.0;
	for (int k = 0; k < 3; k++) {
		const double low = p_cell_origin[k];
		const double position = p_light.position[k];
		const double outside = MAX(MAX(low - position, position - (low + p_cell)), 0.0);
		squared += outside * outside;
	}
	double distance = Math::sqrt(squared);
	if (p_light.type == uint32_t(RSE::LIGHT_AREA)) {
		const double half_diagonal = Math::sqrt(Vector3(p_light.half_a[0], p_light.half_a[1], p_light.half_a[2]).length_squared() + Vector3(p_light.half_b[0], p_light.half_b[1], p_light.half_b[2]).length_squared());
		distance = MAX(distance - half_diagonal, 0.0);
	}
	double falloff = distance * double(p_light.inv_radius);
	falloff *= falloff;
	falloff *= falloff;
	falloff = MAX(1.0 - falloff, 0.0);
	falloff *= falloff;
	const double importance = power * falloff * Math::pow(MAX(distance, p_cell * 0.5), -double(p_light.attenuation));
	return Math::is_nan(importance) ? 0.0 : importance;
}

static void select_best(LocalVector<RayScene::PickKey> &r_keys, uint32_t p_count) {
	if (p_count >= r_keys.size()) {
		return;
	}
	SortArray<RayScene::PickKey, PickBetter> sorter;
	sorter.nth_element(0, r_keys.size(), p_count, r_keys.ptr());
	if (p_count == 0) {
		return;
	}
	uint32_t worst = 0;
	for (uint32_t i = 1; i < p_count; i++) {
		if (sorter.compare(r_keys[worst], r_keys[i])) {
			worst = i;
		}
	}
	uint32_t best = p_count;
	for (uint32_t i = p_count + 1; i < r_keys.size(); i++) {
		if (sorter.compare(r_keys[i], r_keys[best])) {
			best = i;
		}
	}
	if (sorter.compare(r_keys[best], r_keys[worst])) {
		sorter.sort(r_keys.ptr(), r_keys.size());
	}
}

static uint32_t pick_set(LocalVector<RayScene::PickKey> &r_area, LocalVector<RayScene::PickKey> &r_rest, uint32_t p_keep, uint32_t p_reserved_area, LocalVector<uint32_t> &r_selected, LocalVector<uint32_t> *r_cut) {
	const uint32_t reserved = MIN(MIN(r_area.size(), p_reserved_area), p_keep);
	select_best(r_area, reserved);
	for (uint32_t i = reserved; i < r_area.size(); i++) {
		r_rest.push_back(r_area[i]);
	}
	const uint32_t rest_keep = p_keep - reserved;
	select_best(r_rest, rest_keep);
	for (uint32_t i = 0; i < reserved; i++) {
		r_selected.push_back(r_area[i].index);
	}
	for (uint32_t i = 0; i < r_rest.size(); i++) {
		if (i < rest_keep) {
			r_selected.push_back(r_rest[i].index);
		} else if (r_cut) {
			r_cut->push_back(r_rest[i].index);
		}
	}
	return reserved;
}

static int64_t chebyshev(const Vector3i &p_a, const Vector3i &p_b) {
	int64_t distance = 0;
	for (int k = 0; k < 3; k++) {
		const int64_t delta = int64_t(p_a[k]) - int64_t(p_b[k]);
		distance = MAX(distance, delta < 0 ? -delta : delta);
	}
	return distance;
}

static int64_t nearest_used_slot(const RayScene::PickState &p_state, const Vector3i &p_key, uint32_t p_skip) {
	int64_t found = -1;
	int64_t found_distance = 0;
	uint64_t found_used = 0;
	for (uint32_t i = 0; i < RayScene::PICK_CELL_SLOTS; i++) {
		const RayScene::PickSlot &slot = p_state.slots[i];
		if (!slot.used || i == p_skip) {
			continue;
		}
		const int64_t distance = chebyshev(slot.key, p_key);
		if (found < 0 || distance < found_distance || (distance == found_distance && slot.last_used > found_used)) {
			found = i;
			found_distance = distance;
			found_used = slot.last_used;
		}
	}
	return found;
}

static int32_t cell_index(double p_value, double p_cell) {
	const double index = Math::floor(p_value / p_cell);
	if (!Math::is_finite(index)) {
		return 0;
	}
	return int32_t(CLAMP(index, double(INT32_MIN), double(INT32_MAX)));
}

static bool region_leaves(int32_t p_region, double p_camera, double p_cell) {
	return p_camera < double(p_region) * p_cell - p_cell * 0.5 || p_camera >= (double(p_region) + 1.0) * p_cell + p_cell * 0.5;
}

static int64_t view_slot(const RayScene::PickState &p_state, const Vector3 &p_camera, double p_cell) {
	int64_t inside_slot = -1;
	int64_t follow_slot = -1;
	for (uint32_t i = 0; i < RayScene::PICK_CELL_SLOTS; i++) {
		const RayScene::PickSlot &slot = p_state.slots[i];
		if (!slot.used) {
			continue;
		}
		bool inside = true;
		bool follows = true;
		for (int k = 0; k < 3; k++) {
			inside = inside && !region_leaves(slot.region_key[k], p_camera[k], p_cell);
			follows = follows && Math::abs(double(p_camera[k]) - double(slot.camera[k])) <= p_cell * 0.5;
		}
		if (inside && (inside_slot < 0 || slot.last_used > p_state.slots[inside_slot].last_used)) {
			inside_slot = i;
		}
		if (follows && (follow_slot < 0 || slot.last_used > p_state.slots[follow_slot].last_used)) {
			follow_slot = i;
		}
	}
	return inside_slot >= 0 ? inside_slot : follow_slot;
}

Vector3i RayScene::pick_cell_key(const Vector3 &p_world, float p_cell) {
	Vector3i key;
	for (int k = 0; k < 3; k++) {
		key[k] = cell_index(double(p_world[k]), double(p_cell));
	}
	return key;
}

uint32_t RayScene::match_slot(PickState &r_state, const Vector3 &p_camera_world, float p_cell, uint64_t p_serial) {
	const Vector3i key = pick_cell_key(p_camera_world, p_cell);
	const int64_t view = view_slot(r_state, p_camera_world, p_cell);
	if (view >= 0) {
		PickSlot &slot = r_state.slots[view];
		slot.key = key;
		slot.camera = p_camera_world;
		slot.last_used = p_serial;
		return uint32_t(view);
	}
	uint32_t target = PICK_CELL_SLOTS;
	for (uint32_t i = 0; i < PICK_CELL_SLOTS; i++) {
		if (!r_state.slots[i].used) {
			target = i;
			break;
		}
	}
	if (target == PICK_CELL_SLOTS) {
		target = 0;
		for (uint32_t i = 1; i < PICK_CELL_SLOTS; i++) {
			if (r_state.slots[i].last_used < r_state.slots[target].last_used) {
				target = i;
			}
		}
	}
	const int64_t seed = nearest_used_slot(r_state, key, target);
	PickSlot &slot = r_state.slots[target];
	if (seed >= 0) {
		slot.kept = r_state.slots[seed].kept;
	} else {
		slot.kept.clear();
	}
	slot.used = true;
	slot.fresh = true;
	slot.key = key;
	slot.region_key = key;
	slot.camera = p_camera_world;
	slot.last_used = p_serial;
	return target;
}

AABB RayScene::light_region(PickSlot &r_slot, const Vector3 &p_camera_world, const Vector3 &p_region_half, float p_cell) {
	const double cell = p_cell;
	Vector3 position;
	Vector3 size;
	for (int k = 0; k < 3; k++) {
		const double camera = p_camera_world[k];
		if (region_leaves(r_slot.region_key[k], camera, cell)) {
			r_slot.region_key[k] = cell_index(camera, cell);
		}
		const double half = double(p_region_half[k]) + cell;
		const double center = (double(r_slot.region_key[k]) + 0.5) * cell;
		position[k] = real_t(center - half);
		size[k] = real_t(half * 2.0);
	}
	return AABB(position, size);
}

void RayScene::count_swaps(LocalVector<uint32_t> &r_last, LocalVector<uint32_t> &r_now, uint32_t &r_in, uint32_t &r_out) {
	r_now.sort();
	r_in = 0;
	r_out = 0;
	uint32_t i = 0;
	uint32_t j = 0;
	while (i < r_last.size() || j < r_now.size()) {
		if (j >= r_now.size() || (i < r_last.size() && r_last[i] < r_now[j])) {
			r_out++;
			i++;
		} else if (i >= r_last.size() || r_now[j] < r_last[i]) {
			r_in++;
			j++;
		} else {
			i++;
			j++;
		}
	}
	r_last = r_now;
}

void RayScene::pick_lights(const LocalVector<Light> &p_candidates, const LocalVector<RID> &p_ids, const PickParams &p_params, PickState &r_state, LocalVector<uint32_t> &r_selected, PickCensus &r_census) {
	r_census = PickCensus();
	r_selected.clear();
	ERR_FAIL_COND(p_ids.size() != p_candidates.size());
	ERR_FAIL_UNSIGNED_INDEX(p_params.slot, PICK_CELL_SLOTS);
	PickSlot &slot = r_state.slots[p_params.slot];
	const double cell = p_params.cell_size;
	const Vector3 center = p_params.cell_origin + Vector3(1, 1, 1) * real_t(p_params.cell_size * 0.5f);
	const double boost = 1.0 + double(p_params.keep_share);

	LocalVector<PickKey> area;
	LocalVector<PickKey> rest;
	LocalVector<PickKey> plain_area;
	LocalVector<PickKey> plain_rest;
	for (uint32_t i = 0; i < p_candidates.size(); i++) {
		const Light &light = p_candidates[i];
		PickKey key;
		key.importance = pick_importance(light, p_params.cell_origin, cell);
		key.distance = LightNearer::score(light, center);
		if (Math::is_nan(key.distance)) {
			key.distance = FLT_MAX;
		}
		key.kept = slot.kept.has(p_ids[i]) ? 1 : 0;
		key.rid = p_ids[i].get_id();
		key.index = i;
		const bool is_area = light.type == uint32_t(RSE::LIGHT_AREA);
		if (p_params.want_held) {
			(is_area ? plain_area : plain_rest).push_back(key);
		}
		if (key.kept) {
			key.importance *= boost;
			key.distance -= p_params.keep_distance;
		}
		(is_area ? area : rest).push_back(key);
	}

	LocalVector<uint32_t> cut;
	if (p_candidates.size() > p_params.keep) {
		r_census.area_reserved = pick_set(area, rest, p_params.keep, p_params.reserved_area, r_selected, &cut);
		if (p_params.want_held) {
			LocalVector<uint32_t> plain;
			pick_set(plain_area, plain_rest, p_params.keep, p_params.reserved_area, plain, nullptr);
			HashSet<uint32_t> plain_set;
			for (const uint32_t index : plain) {
				plain_set.insert(index);
			}
			for (const uint32_t index : r_selected) {
				if (slot.kept.has(p_ids[index]) && !plain_set.has(index)) {
					r_census.held++;
				}
			}
		}
	} else {
		for (uint32_t i = 0; i < p_candidates.size(); i++) {
			r_selected.push_back(i);
		}
	}

	for (const uint32_t index : cut) {
		const Light &light = p_candidates[index];
		const double power = light_pick_power(light) * p_params.inv_exposure;
		if (light.type == uint32_t(RSE::LIGHT_AREA)) {
			r_census.cut_area++;
			r_census.cut_area_power += power;
		} else {
			r_census.cut_nonarea++;
			r_census.cut_nonarea_power += power;
		}
		if (light.caster_mask != 0xFFFFFFFFu) {
			r_census.masked_cut++;
			r_census.masked_cut_energy += light_power(light);
		}
	}

	SortArray<uint32_t, PickOrder> order;
	order.compare.lights = p_candidates.ptr();
	order.compare.ids = p_ids.ptr();
	order.sort(r_selected.ptr(), r_selected.size());

	HashSet<RID> now;
	LocalVector<uint32_t> pads;
	pads.reserve(r_selected.size());
	for (const uint32_t index : r_selected) {
		const Light &light = p_candidates[index];
		r_census.area_packed += light.type == uint32_t(RSE::LIGHT_AREA);
		const double power = light_pick_power(light) * p_params.inv_exposure;
		if (light.type == uint32_t(RSE::LIGHT_AREA)) {
			r_census.packed_area_power += power;
		} else {
			r_census.packed_nonarea_power += power;
		}
		if (light.caster_mask != 0xFFFFFFFFu) {
			r_census.masked_packed_energy += light_power(light);
		}
		if (!slot.kept.has(p_ids[index])) {
			r_census.slot_in++;
		}
		now.insert(p_ids[index]);
		pads.push_back(light.pad);
	}
	for (const RID &id : slot.kept) {
		if (!now.has(id)) {
			r_census.slot_out++;
		}
	}
	slot.kept = now;
	r_census.slot_new = slot.fresh;
	slot.fresh = false;
	count_swaps(r_state.last_packed, pads, r_census.packed_in, r_census.packed_out);
}

void RayScene::_print_census() {
	LocalVector<uint32_t> masks;
	for (const Light &light : lights) {
		if (light.caster_mask != 0xFFFFFFFFu && masks.find(light.caster_mask) < 0) {
			masks.push_back(light.caster_mask);
		}
	}
	for (const Instance &instance : instances) {
		for (const uint32_t mask : masks) {
			if ((instance.layer_mask & mask) == 0u) {
				census.masked_instances++;
				break;
			}
		}
	}
	if (census != printed_census) {
		printed_census = census;
		const double cut_power = census.cut_area_power + census.cut_nonarea_power;
		const double packed_power = census.packed_area_power + census.packed_nonarea_power;
		const String region = census.has_region ? vformat("%d,%d,%d", census.region_cell.x, census.region_cell.y, census.region_cell.z) : String("-");
		const String counts = vformat("RAYSCENE_CENSUS candidates %d area_candidates %d area_packed %d area_reserved %d area_projected %d masked_candidates %d masked_cut %d masked_packed_power %f masked_cut_power %f masked_instances %d",
				census.candidates, census.area_candidates, census.area_packed, census.area_reserved, census.area_projected, census.masked_candidates, census.masked_cut, census.masked_packed_energy, census.masked_cut_energy, census.masked_instances);
		const String split = vformat(" cut %d cut_area %d cut_nonarea %d cut_power %f cut_area_power %f cut_nonarea_power %f packed_power %f packed_area_power %f packed_nonarea_power %f",
				census.cut_area + census.cut_nonarea, census.cut_area, census.cut_nonarea, cut_power, census.cut_area_power, census.cut_nonarea_power, packed_power, census.packed_area_power, census.packed_nonarea_power);
		const String pick = vformat(" cut_share %f cut_share_area %f cut_share_nonarea %f held %d pick_cell %d,%d,%d region_cell %s pick_mode %s max_lights %d",
				power_share(cut_power, packed_power), power_share(census.cut_area_power, census.packed_area_power), power_share(census.cut_nonarea_power, census.packed_nonarea_power), census.held, census.pick_cell.x, census.pick_cell.y, census.pick_cell.z, region, census.pick_mode == LIGHT_PICK_STABLE ? "stable" : "camera", census.max_lights);
		print_line(counts + split + pick);
	}
}

void RayScene::_candidate_changes(double p_inv_exposure, uint32_t &r_in, uint32_t &r_out, uint32_t &r_changed) {
	LocalVector<CandidateMark> marks;
	marks.reserve(local_lights.size());
	for (const Light &light : local_lights) {
		Light hashed = light;
		hashed.energy = 0.0f;
		CandidateMark mark;
		mark.index = light.pad;
		mark.hash = (uint64_t(hash_murmur3_buffer(&hashed, sizeof(Light), HASH_MURMUR3_SEED)) << 32) | uint64_t(hash_murmur3_buffer(&hashed, sizeof(Light), CANDIDATE_HASH_SEED));
		mark.energy = double(light.energy) * p_inv_exposure;
		marks.push_back(mark);
	}
	marks.sort();
	r_in = 0;
	r_out = 0;
	r_changed = 0;
	uint32_t i = 0;
	uint32_t j = 0;
	while (i < last_candidates.size() || j < marks.size()) {
		if (j >= marks.size() || (i < last_candidates.size() && last_candidates[i].index < marks[j].index)) {
			r_out++;
			i++;
		} else if (i >= last_candidates.size() || marks[j].index < last_candidates[i].index) {
			r_in++;
			j++;
		} else {
			const CandidateMark &before = last_candidates[i];
			const CandidateMark &now = marks[j];
			if (before.hash != now.hash || Math::abs(now.energy - before.energy) > CANDIDATE_ENERGY_TOLERANCE * MAX(Math::abs(now.energy), Math::abs(before.energy))) {
				r_changed++;
			}
			i++;
			j++;
		}
	}
	last_candidates = marks;
}

void RayScene::_pick_settings(float p_cell, bool p_stable) {
	if (p_cell == pick_cell_size && p_stable == pick_stable) {
		return;
	}
	pick_cell_size = p_cell;
	pick_stable = p_stable;
	for (PickSlot &slot : pick_state.slots) {
		slot = PickSlot();
	}
	region_recorded = false;
}

AABB RayScene::get_light_region(const Vector3 &p_camera_world, const Vector3 &p_region_half) {
	MutexLock lock(mesh_mutex);
	const float cell = light_pick_cell();
	_pick_settings(cell, true);
	const uint32_t slot = match_slot(pick_state, p_camera_world, cell, update_serial + 1);
	region_camera = p_camera_world;
	region_half = p_region_half;
	region_slot = slot;
	region_recorded = true;
	return light_region(pick_state.slots[slot], p_camera_world, p_region_half, cell);
}
