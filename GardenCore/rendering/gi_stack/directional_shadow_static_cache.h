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

#include "core/config/project_settings.h"
#include "core/math/aabb.h"
#include "core/math/basis.h"
#include "core/math/plane.h"
#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/math/rect2i.h"
#include "core/math/vector3.h"
#include "core/os/os.h"
#include "core/os/spin_lock.h"
#include "core/string/print_string.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "core/templates/vector.h"
#include "servers/rendering/rendering_server_enums.h"

#include <cstdint>

struct KeptShadowTiles {
	int cascade = -1;
	uint64_t covered = 0;
	bool drawn_whole = false;
	bool drawn_parts = false;
};

struct ShadowStaticCacheOverride {
	RID override_fb;
	RID copy_from_tex;
	RID copy_to_tex;
	bool force_dual_paraboloid = false;
	int transform_pass = -1;
	Rect2i tiles = {};
	uint64_t copy_tiles = UINT64_MAX;
	bool copy_together = false;
	bool one_zone = false;
	KeptShadowTiles kept_tiles = {};
};

struct StaticShadowInvalidationLog;

struct DirectionalShadowCacheContext {
	RID viewport;
	const StaticShadowInvalidationLog *invalidation = nullptr;
	uint32_t visible_layers = 0;
	uint32_t scene_objects = 0;
	uint32_t pixels = 0;
	uint64_t frame = 0;
	bool enabled = false;
	bool round_zones = false;
};

inline bool has_round_directional_zones(bool p_supported, bool p_orthogonal, uint32_t p_view_count, bool p_reflection_probe) {
	return p_supported && !p_orthogonal && p_view_count == 1 && !p_reflection_probe && GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/zones_around_camera") && GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/fade_by_distance");
}

struct DirectionalCascadeMatchArgs {
	RID viewport;
	RID light_instance;
	RID atlas_owner;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	uint64_t atlas_generation = 0;
	uint64_t scenario_version = 0;
	uint32_t effective_caster_mask = 0;
	real_t soft_angle = 0;
	real_t pancake_size = 0;
	Basis light_basis;
	real_t x_min = 0;
	real_t x_max = 0;
	real_t y_min = 0;
	real_t y_max = 0;
	real_t z_min = 0;
	real_t z_max = 0;
	Vector3 center;
	real_t reach = 0;
	bool redraw_can_wait = false;
};

struct DirectionalCascadeStoreArgs {
	RID viewport;
	RID light_instance;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	uint64_t atlas_generation = 0;
	uint64_t scenario_version = 0;
	uint32_t effective_caster_mask = 0;
	real_t soft_angle = 0;
	real_t pancake_size = 0;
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
	static constexpr int TILES_PER_SIDE = 8;
	static constexpr real_t ROUND_LEAST_PART = 0.85;
	static constexpr real_t ROUND_LATEST_SUN_TURN = 4.0;
	static constexpr real_t SOFT_ANGLE_STEP = 0.25;

	bool valid = false;
	RID viewport;
	RID light_instance;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	uint64_t atlas_generation = 0;
	uint32_t effective_caster_mask = 0;
	real_t soft_angle = 0;
	real_t pancake_size = 0;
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
	uint32_t append_cooldown_frames = 0;
	uint64_t changed_tiles = 0;
	bool append_waits = false;
	bool casters_left = false;
	bool tiles_are_next = false;

	bool has_waiting_parts() const {
		return valid && (changed_tiles != 0 || append_waits);
	}

	uint64_t get_tiles(const AABB &p_aabb) const {
		if (!intersects_world_aabb(p_aabb)) {
			return 0;
		}
		const Vector3 center = p_aabb.get_center();
		const Vector3 extents = p_aabb.size * 0.5;
		const real_t least[2] = { x_min, y_min };
		const real_t size[2] = { x_max - x_min, y_max - y_min };
		int from[2];
		int to[2];
		for (int i = 0; i < 2; i++) {
			const Vector3 axis = light_basis.get_column(i);
			const real_t middle = axis.dot(center) - least[i];
			const real_t radius = axis.abs().dot(extents) + size[i] * real_t(0.002);
			from[i] = CLAMP(int(Math::floor((middle - radius) / size[i] * TILES_PER_SIDE)), 0, TILES_PER_SIDE - 1);
			to[i] = CLAMP(int(Math::floor((middle + radius) / size[i] * TILES_PER_SIDE)), 0, TILES_PER_SIDE - 1);
		}
		uint64_t tiles = 0;
		for (int y = from[1]; y <= to[1]; y++) {
			for (int x = from[0]; x <= to[0]; x++) {
				tiles |= uint64_t(1) << (y * TILES_PER_SIDE + x);
			}
		}
		return tiles;
	}

	static Rect2i take_tiles(uint64_t &r_tiles, int p_most, const uint32_t *p_casters = nullptr, uint64_t p_most_casters = UINT64_MAX) {
		int first = 0;
		while ((r_tiles & (uint64_t(1) << first)) == 0) {
			first++;
		}
		const int left = first % TILES_PER_SIDE;
		const int top = first / TILES_PER_SIDE;
		const auto count_row = [&](int p_row, int p_width) {
			uint64_t casters = 0;
			for (int x = 0; p_casters && x < p_width; x++) {
				casters += p_casters[first + p_row * TILES_PER_SIDE + x];
			}
			return casters;
		};
		uint64_t row = 0;
		int width = 0;
		while (left + width < TILES_PER_SIDE && width < MAX(p_most, 1) && (r_tiles & (uint64_t(1) << (first + width))) != 0 && (width == 0 || count_row(0, width + 1) <= p_most_casters)) {
			row |= uint64_t(1) << (first + width);
			width++;
		}
		int height = 0;
		uint64_t casters = 0;
		while (top + height < TILES_PER_SIDE && (height == 0 || width * (height + 1) <= p_most) && (r_tiles & row) == row) {
			casters += count_row(height, width);
			if (height > 0 && casters > p_most_casters) {
				break;
			}
			r_tiles &= ~row;
			row <<= TILES_PER_SIDE;
			height++;
		}
		return Rect2i(left, top, width, height);
	}

	static Rect2i get_tile_pixels(const Rect2i &p_tiles, const Rect2i &p_rect) {
		const Point2i from = p_tiles.position * p_rect.size / TILES_PER_SIDE;
		const Point2i to = p_tiles.get_end() * p_rect.size / TILES_PER_SIDE;
		return Rect2i(p_rect.position + from, to - from);
	}

	Vector<Plane> build_tile_planes(const Rect2i &p_tiles) const {
		DirectionalCascadeCache part;
		const real_t width = (x_max - x_min) / TILES_PER_SIDE;
		const real_t height = (y_max - y_min) / TILES_PER_SIDE;
		part.x_min = x_min + width * (p_tiles.position.x - real_t(0.02));
		part.x_max = x_min + width * (p_tiles.get_end().x + real_t(0.02));
		part.y_min = y_min + height * (p_tiles.position.y - real_t(0.02));
		part.y_max = y_min + height * (p_tiles.get_end().y + real_t(0.02));
		part.z_min_cam = z_min_cam;
		part.z_max = z_max;
		return part.build_planes(light_basis.get_column(Vector3::AXIS_X), light_basis.get_column(Vector3::AXIS_Y), light_basis.get_column(Vector3::AXIS_Z));
	}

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

	static real_t sun_turn_limit(real_t p_part = 1.0) {
		const real_t degrees = GLOBAL_GET_CACHED(double, "rendering/lights_and_shadows/directional_shadow/static_cache_sun_turn_degrees");
		return Math::cos(Math::deg_to_rad((degrees > 0.0 ? degrees : real_t(0.314)) * p_part));
	}

	static real_t get_round_slack(real_t p_reach) {
		return MAX(p_reach * real_t(0.15), MIN(real_t(3.0), p_reach * real_t(0.3)));
	}

	real_t get_slack(const Vector3 &p_center, real_t p_reach) const {
		const real_t x = light_basis.get_column(0).dot(p_center);
		const real_t y = light_basis.get_column(1).dot(p_center);
		const real_t z = light_basis.get_column(2).dot(p_center);
		return MIN(MIN(MIN(x - x_min, x_max - x), MIN(y - y_min, y_max - y)), MIN(z - z_min_cam, z_max - z)) - p_reach;
	}

	bool covers(const DirectionalCascadeMatchArgs &p_args) const {
		if (p_args.reach > 0) {
			return get_slack(p_args.center, p_args.reach * (p_args.redraw_can_wait ? ROUND_LEAST_PART : real_t(1.0))) >= 0;
		}
		return p_args.x_min >= x_min && p_args.x_max <= x_max && p_args.y_min >= y_min && p_args.y_max <= y_max && p_args.z_min >= z_min_cam && p_args.z_max <= z_max;
	}

	static real_t get_covered_soft_angle(real_t p_angle) {
		return p_angle > 0 ? Math::ceil(p_angle / SOFT_ANGLE_STEP) * SOFT_ANGLE_STEP : real_t(0.0);
	}

	bool covers_light_shape(const DirectionalCascadeMatchArgs &p_args) const {
		return p_args.soft_angle <= soft_angle && p_args.pancake_size == pancake_size;
	}

	bool matches(const DirectionalCascadeMatchArgs &p_args) const {
		if (!valid || viewport != p_args.viewport || light_instance != p_args.light_instance || p_args.atlas_owner != p_args.light_instance) {
			return false;
		}
		if (shadow_mode != p_args.shadow_mode || atlas_generation != p_args.atlas_generation || scenario_static_version != p_args.scenario_version || effective_caster_mask != p_args.effective_caster_mask) {
			return false;
		}
		const real_t turn_limit = sun_turn_limit(p_args.redraw_can_wait ? ROUND_LATEST_SUN_TURN : real_t(1.0));
		if (light_basis.get_column(0).dot(p_args.light_basis.get_column(0)) <= turn_limit ||
				light_basis.get_column(1).dot(p_args.light_basis.get_column(1)) <= turn_limit ||
				light_basis.get_column(2).dot(p_args.light_basis.get_column(2)) <= turn_limit) {
			return false;
		}
		return covers_light_shape(p_args) && covers(p_args);
	}

	const char *mismatch_reason(const DirectionalCascadeMatchArgs &p_args) const {
		if (!valid || viewport != p_args.viewport || light_instance != p_args.light_instance || p_args.atlas_owner != p_args.light_instance) {
			return "new";
		}
		if (shadow_mode != p_args.shadow_mode || atlas_generation != p_args.atlas_generation || effective_caster_mask != p_args.effective_caster_mask) {
			return "setup";
		}
		if (!covers_light_shape(p_args)) {
			return "light_shape";
		}
		for (int i = 0; i < 3; i++) {
			if (light_basis.get_column(i).dot(p_args.light_basis.get_column(i)) <= sun_turn_limit(p_args.redraw_can_wait ? ROUND_LATEST_SUN_TURN : real_t(1.0))) {
				return "sun_turned";
			}
		}
		if (!covers(p_args)) {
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

	bool same_setup(const DirectionalCascadeCache &p_other) const {
		return viewport == p_other.viewport && light_instance == p_other.light_instance && shadow_mode == p_other.shadow_mode && atlas_generation == p_other.atlas_generation && effective_caster_mask == p_other.effective_caster_mask;
	}

	template <typename QueryT>
	const char *early_redraw_reason(const QueryT &p_q) const {
		for (int i = 0; i < 3; i++) {
			if (light_basis.get_column(i).dot(p_q.light_basis.get_column(i)) <= sun_turn_limit(0.8)) {
				return "sun_turning";
			}
		}
		if (p_q.reach > 0) {
			const real_t width = x_max - x_min;
			const real_t usual_slack = width * real_t(0.5) - p_q.reach;
			return get_slack(p_q.cam_origin, p_q.reach) < MAX(width * real_t(0.02), MIN(real_t(6.0), usual_slack * real_t(0.5))) ? "camera_moving" : nullptr;
		}
		const real_t least_slack = MIN(MIN(MIN(p_q.x_min - x_min, x_max - p_q.x_max), MIN(p_q.y_min - y_min, y_max - p_q.y_max)), MIN(p_q.z_min - z_min_cam, z_max - p_q.z_max));
		return least_slack < (x_max - x_min) * 0.02 ? "camera_moving" : nullptr;
	}

	template <typename CascadeT>
	void fill_cascade(CascadeT &r_cascade) const {
		r_cascade.frustum = decltype(r_cascade.frustum)(build_planes(light_basis.get_column(Vector3::AXIS_X), light_basis.get_column(Vector3::AXIS_Y), light_basis.get_column(Vector3::AXIS_Z)));
		r_cascade.projection = projection;
		r_cascade.transform = transform;
		r_cascade.zfar = zfar;
		r_cascade.split = 0;
		r_cascade.shadow_texel_size = shadow_texel_size;
		r_cascade.bias_scale = bias_scale;
		r_cascade.range_begin = 0;
		r_cascade.uv_scale = uv_scale;
	}

	template <typename CascadeT, typename QueryT>
	void apply_hit(CascadeT &r_cascade, const QueryT &p_q) const {
		const Vector3 x_vec = p_q.reach > 0 ? light_basis.get_column(0) : p_q.x_vec;
		const Vector3 y_vec = p_q.reach > 0 ? light_basis.get_column(1) : p_q.y_vec;
		const Vector3 z_vec = p_q.reach > 0 ? light_basis.get_column(2) : p_q.z_vec;
		r_cascade.frustum = decltype(r_cascade.frustum)(build_planes(x_vec, y_vec, z_vec));
		r_cascade.projection = projection;
		r_cascade.transform = transform;
		r_cascade.zfar = zfar;
		r_cascade.split = p_q.split;
		r_cascade.shadow_texel_size = shadow_texel_size;
		r_cascade.bias_scale = bias_scale;
		r_cascade.range_begin = z_max - z_vec.dot(p_q.cam_origin);
		r_cascade.short_by = p_q.reach > 0 ? MAX(real_t(0.0), p_q.split - get_slack(p_q.cam_origin, 0)) : real_t(0.0);
		r_cascade.uv_scale = uv_scale;
		r_cascade.static_cache_hit = true;
		r_cascade.static_cache_rebuild = false;
		r_cascade.static_cache_append = false;
		r_cascade.static_cache_tiles = Rect2i();
	}

	void store(const DirectionalCascadeStoreArgs &p_args) {
		valid = true;
		viewport = p_args.viewport;
		light_instance = p_args.light_instance;
		shadow_mode = p_args.shadow_mode;
		atlas_generation = p_args.atlas_generation;
		scenario_static_version = p_args.scenario_version;
		effective_caster_mask = p_args.effective_caster_mask;
		soft_angle = p_args.soft_angle;
		pancake_size = p_args.pancake_size;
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
		append_cooldown_frames = 0;
		changed_tiles = 0;
		append_waits = false;
		casters_left = false;
	}
};

struct DirectionalShadowLiveTiles {
	static constexpr uint64_t ALL = UINT64_MAX;
	static constexpr int CASCADES = 4;
	static constexpr uint32_t FULL_COPY_INTERVAL = 64;
	static constexpr real_t POSE_REACH = 0.5;
	static constexpr real_t VERTEX_REACH = 2.0;
	static constexpr real_t VERTEX_SPREAD = 6.0;

	uint64_t stale[CASCADES] = { ALL, ALL, ALL, ALL };
	uint32_t copies[CASCADES] = { 0, 16, 32, 48 };
	bool drawn[CASCADES] = {};
	uint64_t last_turn[CASCADES] = {};

	void mark_all() {
		for (int i = 0; i < CASCADES; i++) {
			stale[i] = ALL;
			drawn[i] = false;
		}
	}

	bool rests(int p_cascade, int p_first, uint64_t p_now_usec, uint64_t p_interval_usec) {
		if (p_interval_usec == 0 || p_first < 1 || p_cascade < p_first || p_cascade >= CASCADES) {
			return false;
		}
		const uint64_t shift = p_interval_usec * uint64_t(p_cascade - p_first) / uint64_t(CASCADES - p_first);
		const uint64_t turn = (p_now_usec + shift) / p_interval_usec;
		const bool same_turn = turn == last_turn[p_cascade];
		last_turn[p_cascade] = turn;
		return same_turn && drawn[p_cascade];
	}

	uint64_t take(int p_cascade) {
		uint64_t tiles = stale[p_cascade];
		if (++copies[p_cascade] % FULL_COPY_INTERVAL == 0) {
			tiles = ALL;
		}
		stale[p_cascade] = 0;
		drawn[p_cascade] = true;
		return tiles;
	}

	static uint64_t get_rect_tiles(const Rect2i &p_tiles) {
		uint64_t tiles = 0;
		for (int y = p_tiles.position.y; y < p_tiles.get_end().y; y++) {
			for (int x = p_tiles.position.x; x < p_tiles.get_end().x; x++) {
				tiles |= uint64_t(1) << (y * DirectionalCascadeCache::TILES_PER_SIDE + x);
			}
		}
		return tiles;
	}

	static Rect2i get_enclosing_rect(uint64_t p_tiles) {
		Rect2i rect;
		for (int i = 0; i < DirectionalCascadeCache::TILES_PER_SIDE * DirectionalCascadeCache::TILES_PER_SIDE; i++) {
			if ((p_tiles & (uint64_t(1) << i)) != 0) {
				const Rect2i tile(i % DirectionalCascadeCache::TILES_PER_SIDE, i / DirectionalCascadeCache::TILES_PER_SIDE, 1, 1);
				rect = rect.has_area() ? rect.merge(tile) : tile;
			}
		}
		return rect;
	}

	static real_t get_vertex_margin(const Projection &p_camera) {
		const real_t tiles_per_meter = MAX(Math::abs(p_camera.columns[0][0]), Math::abs(p_camera.columns[1][1])) * real_t(0.5) * DirectionalCascadeCache::TILES_PER_SIDE;
		return real_t(0.25) + MIN(real_t(1.0), VERTEX_SPREAD * tiles_per_meter);
	}

	static uint64_t get_box_tiles(const Projection &p_camera, const Transform3D &p_to_light, const AABB &p_aabb, real_t p_margin) {
		const AABB box = p_to_light.xform(p_aabb);
		const Vector3 end = box.get_end();
		int from[2];
		int to[2];
		for (int i = 0; i < 2; i++) {
			const real_t a = (box.position[i] * p_camera.columns[i][i] + p_camera.columns[3][i] + real_t(1.0)) * real_t(0.5) * DirectionalCascadeCache::TILES_PER_SIDE;
			const real_t b = (end[i] * p_camera.columns[i][i] + p_camera.columns[3][i] + real_t(1.0)) * real_t(0.5) * DirectionalCascadeCache::TILES_PER_SIDE;
			const real_t low = MIN(a, b) - p_margin;
			const real_t high = MAX(a, b) + p_margin;
			if (!Math::is_finite(low) || !Math::is_finite(high)) {
				return ALL;
			}
			if (high < 0 || low >= DirectionalCascadeCache::TILES_PER_SIDE) {
				return 0;
			}
			from[i] = int(MAX(Math::floor(low), real_t(0)));
			to[i] = int(MIN(Math::floor(high), real_t(DirectionalCascadeCache::TILES_PER_SIDE - 1)));
		}
		return get_rect_tiles(Rect2i(from[0], from[1], to[0] - from[0] + 1, to[1] - from[1] + 1));
	}
};

struct DirectionalShadowTileStore {
	static constexpr int SIDE = DirectionalCascadeCache::TILES_PER_SIDE;
	static constexpr int TILES = SIDE * SIDE;
	static constexpr int CASCADES = DirectionalShadowLiveTiles::CASCADES;
	static constexpr uint32_t LEAST_SLOTS = TILES;
	static constexpr int SLOTS_PER_ROW = SIDE * 2;
	static constexpr uint32_t FRAMES_UNTIL_USE = 300;
	static constexpr uint32_t FRAMES_UNTIL_SMALLER = 1200;
	static constexpr uint32_t LEAST_SLOTS_LEFT = 128;

	struct Copies {
		LocalVector<Rect2i> from;
		LocalVector<Point2i> to;

		void add(const Rect2i &p_from, const Point2i &p_to) {
			from.push_back(p_from);
			to.push_back(p_to);
		}
		void clear() {
			from.clear();
			to.clear();
		}
	};

	bool active = false;
	bool has_no_memory = false;
	uint32_t steady_frames = 0;
	uint32_t roomy_frames = 0;
	RID depth;
	Size2i slot_size;
	uint32_t slot_count = 0;
	uint64_t held[CASCADES] = {};
	uint16_t slots[CASCADES][TILES] = {};
	Rect2i zones[CASCADES];
	LocalVector<uint16_t> free_slots;
	Copies restore;
	Copies save;

	uint32_t get_used_slots() const { return slot_count - free_slots.size(); }
	Size2i get_map_size(uint32_t p_slots) const { return slot_size * Size2i(SLOTS_PER_ROW, p_slots / SLOTS_PER_ROW); }
	Point2i get_slot_position(uint32_t p_slot) const { return slot_size * Point2i(p_slot % SLOTS_PER_ROW, p_slot / SLOTS_PER_ROW); }
	static Rect2i get_tile_pixels(int p_tile, const Rect2i &p_zone) { return DirectionalCascadeCache::get_tile_pixels(Rect2i(p_tile % SIDE, p_tile / SIDE, 1, 1), p_zone); }

	void forget(int p_cascade) {
		for (int i = 0; i < TILES; i++) {
			if ((held[p_cascade] & (uint64_t(1) << i)) != 0) {
				free_slots.push_back(slots[p_cascade][i]);
			}
		}
		held[p_cascade] = 0;
	}

	void put_back(int p_cascade) {
		for (int i = 0; i < TILES; i++) {
			if ((held[p_cascade] & (uint64_t(1) << i)) != 0) {
				const Rect2i tile = get_tile_pixels(i, zones[p_cascade]);
				restore.add(Rect2i(get_slot_position(slots[p_cascade][i]), tile.size), tile.position);
			}
		}
	}

	uint32_t begin(const KeptShadowTiles &p_tiles, const Rect2i &p_zone) {
		const int cascade = p_tiles.cascade;
		if (p_tiles.drawn_whole || zones[cascade] != p_zone) {
			forget(cascade);
		} else {
			put_back(cascade);
		}
		zones[cascade] = p_zone;
		uint32_t missing = 0;
		for (int i = 0; i < TILES; i++) {
			const uint64_t bit = uint64_t(1) << i;
			if ((held[cascade] & bit) != 0 && (p_tiles.covered & bit) == 0) {
				free_slots.push_back(slots[cascade][i]);
				held[cascade] &= ~bit;
			}
			missing += (held[cascade] & bit) == 0 && (p_tiles.covered & bit) != 0 ? 1 : 0;
		}
		return missing > free_slots.size() ? get_used_slots() + missing : slot_count;
	}

	static uint32_t get_slot_count_for(uint32_t p_needed) {
		uint32_t count = LEAST_SLOTS;
		while (count < p_needed) {
			count *= 2;
		}
		return count;
	}

	uint32_t get_smaller_slot_count() {
		const uint32_t smaller = MAX(slot_count / 2, LEAST_SLOTS_LEFT);
		roomy_frames = smaller < slot_count && get_used_slots() <= smaller - smaller / 8 ? roomy_frames + 1 : 0;
		if (roomy_frames <= FRAMES_UNTIL_SMALLER) {
			return slot_count;
		}
		roomy_frames = 0;
		return smaller;
	}

	void move_together(uint32_t p_slots, Copies &r_moves) {
		uint16_t next = 0;
		for (int i = 0; i < CASCADES; i++) {
			for (int j = 0; j < TILES; j++) {
				if ((held[i] & (uint64_t(1) << j)) != 0) {
					r_moves.add(Rect2i(get_slot_position(slots[i][j]), slot_size), get_slot_position(next));
					slots[i][j] = next++;
				}
			}
		}
		free_slots.clear();
		slot_count = next;
		add_slots(p_slots);
	}

	void add_slots(uint32_t p_slots) {
		for (uint32_t i = p_slots; i > slot_count; i--) {
			free_slots.push_back(uint16_t(i - 1));
		}
		slot_count = p_slots;
	}

	void finish(const KeptShadowTiles &p_tiles) {
		const int cascade = p_tiles.cascade;
		for (int i = 0; i < TILES; i++) {
			const uint64_t bit = uint64_t(1) << i;
			if ((p_tiles.covered & bit) == 0) {
				continue;
			}
			if ((held[cascade] & bit) == 0) {
				slots[cascade][i] = free_slots[free_slots.size() - 1];
				free_slots.resize(free_slots.size() - 1);
				held[cascade] |= bit;
			} else if (!p_tiles.drawn_parts) {
				continue;
			}
			save.add(get_tile_pixels(i, zones[cascade]), get_slot_position(slots[cascade][i]));
		}
	}

	void clear() {
		for (int i = 0; i < CASCADES; i++) {
			held[i] = 0;
			zones[i] = Rect2i();
		}
		free_slots.clear();
		restore.clear();
		save.clear();
		slot_count = 0;
		roomy_frames = 0;
	}
};

template <typename ShadowPassT, typename RDT>
inline void copy_static_shadow_if_needed(const ShadowPassT &p_pass, RDT *p_rd) {
	if (p_pass.copy_from_tex.is_valid() && p_pass.copy_to_tex.is_valid()) {
		p_rd->texture_copy(
				p_pass.copy_from_tex,
				p_pass.copy_to_tex,
				p_pass.copies_one_zone ? Vector3() : Vector3(p_pass.rect.position.x, p_pass.rect.position.y, 0),
				Vector3(p_pass.rect.position.x, p_pass.rect.position.y, 0),
				Vector3(p_pass.rect.size.x, p_pass.rect.size.y, 1),
				0, 0, 0, 0);
	}
}

template <typename ShadowPassT>
inline void add_shadow_copy_parts(const ShadowPassT &p_pass, LocalVector<Rect2i> &r_parts) {
	const Rect2i &map = p_pass.viewport.has_area() ? p_pass.viewport : p_pass.rect;
	if (p_pass.copy_tiles == DirectionalShadowLiveTiles::ALL) {
		r_parts.push_back(map);
		return;
	}
	uint64_t tiles = p_pass.copy_tiles;
	while (tiles != 0) {
		const Rect2i part = DirectionalCascadeCache::get_tile_pixels(DirectionalCascadeCache::take_tiles(tiles, DirectionalCascadeCache::TILES_PER_SIDE * DirectionalCascadeCache::TILES_PER_SIDE), map);
		if (part.has_area()) {
			r_parts.push_back(part);
		}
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
		bool insert_only = false;
		bool range_end = false;

		uint32_t change() const {
			if (range_end) {
				return insert_only ? CHANGE_RANGE_ENTERED : CHANGE_RANGE_LEFT;
			}
			return insert_only ? CHANGE_INSERTS : CHANGE_OTHER;
		}
	};

	enum Change : uint32_t {
		CHANGE_NONE = 0,
		CHANGE_INSERTS = 1,
		CHANGE_RANGE_ENTERED = 2,
		CHANGE_RANGE_LEFT = 4,
		CHANGE_OTHER = 8,
	};

	static bool only_added(uint32_t p_change) {
		return p_change != CHANGE_NONE && (p_change & (CHANGE_RANGE_LEFT | CHANGE_OTHER)) == 0;
	}

	static uint32_t redraw_interval_ms(uint32_t p_change, uint32_t p_added_ms, int p_range_end_ms) {
		if (p_change == CHANGE_NONE || (p_change & CHANGE_OTHER) != 0) {
			return 0;
		}
		return (p_change & CHANGE_INSERTS) != 0 ? p_added_ms : MAX(p_added_ms, uint32_t(MAX(p_range_end_ms, 0)));
	}

	uint64_t version = 1;
	uint64_t pending_version = 0;
	uint64_t latest_change_version[4] = {};
	uint64_t latest_cascade_change_version[8][4] = {};
	mutable uint32_t active_spread_id = 0;
	Entry ring[RING_SIZE];
	SpinLock concurrent_lock;

	void invalidate_aabb_concurrent(const AABB &p_aabb, uint8_t p_cascade_mask = 0xFF, bool p_insert_only = false, bool p_range_end = false) {
		concurrent_lock.lock();
		invalidate_aabb(p_aabb, p_cascade_mask, p_insert_only, p_range_end);
		concurrent_lock.unlock();
	}

	void invalidate_all() {
		version++;
		pending_version = 0;
		latest_change_version[3] = version;
		for (int c = 0; c < 8; c++) {
			latest_cascade_change_version[c][3] = version;
		}
		ring[version & (RING_SIZE - 1)] = { version, AABB(), 0xFF, true, false, false };
	}

	void invalidate_aabb(const AABB &p_aabb, uint8_t p_cascade_mask = 0xFF, bool p_insert_only = false, bool p_range_end = false) {
		if (p_cascade_mask == 0) {
			return;
		}
		if (p_aabb.size == Vector3()) {
			invalidate_all();
			return;
		}
		if (pending_version == version && version > 1) {
			Entry &cur = ring[version & (RING_SIZE - 1)];
			if (!cur.full && cur.insert_only == p_insert_only && cur.range_end == p_range_end && cur.cascade_mask == p_cascade_mask && cur.aabb.intersects_inclusive(p_aabb)) {
				cur.aabb.merge_with(p_aabb);
				return;
			}
		}
		version++;
		pending_version = version;
		ring[version & (RING_SIZE - 1)] = { version, p_aabb, p_cascade_mask, false, p_insert_only, p_range_end };
		const uint32_t change_idx = p_range_end ? (p_insert_only ? 1u : 2u) : (p_insert_only ? 0u : 3u);
		latest_change_version[change_idx] = version;
		for (uint32_t mask = p_cascade_mask, c = 0; mask != 0; mask >>= 1, c++) {
			if (mask & 1u) {
				latest_cascade_change_version[c][change_idx] = version;
			}
		}
	}

	void seal_frame() {
		pending_version = 0;
	}

	uint32_t change_since(uint64_t p_cached_version, const DirectionalCascadeCache &p_cc, int p_cascade_idx = -1, bool p_first_is_enough = false) const {
		if (p_cached_version == version) {
			return CHANGE_NONE;
		}
		if (p_cached_version == 0 || version < p_cached_version || (version - p_cached_version) > RING_SIZE) {
			return CHANGE_OTHER;
		}
		const uint64_t *latest = (p_cascade_idx >= 0 && p_cascade_idx < 8) ? latest_cascade_change_version[p_cascade_idx] : latest_change_version;
		const uint64_t max_v = MAX(MAX(latest[0], latest[1]), MAX(latest[2], latest[3]));
		if (max_v <= p_cached_version) {
			return CHANGE_NONE;
		}
		uint64_t scan_end = MIN(version, max_v);
		uint32_t change = CHANGE_NONE;
		for (uint64_t v = p_cached_version + 1; v <= scan_end; v++) {
			const Entry &e = ring[v & (RING_SIZE - 1)];
			if (e.version != v || e.full) {
				return CHANGE_OTHER;
			}
			if (p_cascade_idx >= 0 && p_cascade_idx < 8 && (e.cascade_mask & (1u << p_cascade_idx)) == 0) {
				continue;
			}
			const uint32_t entry_change = e.change();
			if ((change & entry_change) == 0 && p_cc.intersects_world_aabb(e.aabb)) {
				change |= entry_change;
				if (p_first_is_enough || entry_change == CHANGE_OTHER) {
					return change;
				}
				uint64_t next_end = 0;
				if ((change & CHANGE_INSERTS) == 0 && latest[0] > v) {
					next_end = MAX(next_end, latest[0]);
				}
				if ((change & CHANGE_RANGE_ENTERED) == 0 && latest[1] > v) {
					next_end = MAX(next_end, latest[1]);
				}
				if ((change & CHANGE_RANGE_LEFT) == 0 && latest[2] > v) {
					next_end = MAX(next_end, latest[2]);
				}
				if ((change & CHANGE_OTHER) == 0 && latest[3] > v) {
					next_end = MAX(next_end, latest[3]);
				}
				if (next_end == 0) {
					return change;
				}
				scan_end = MIN(scan_end, next_end);
			}
		}
		return change;
	}

	void mark_changes(uint64_t p_cached_version, int p_cascade_idx, DirectionalCascadeCache &r_cc) const {
		if (p_cached_version == version) {
			return;
		}
		if (p_cached_version == 0 || version < p_cached_version || (version - p_cached_version) > RING_SIZE) {
			r_cc.changed_tiles = UINT64_MAX;
			r_cc.append_waits = true;
			return;
		}
		const uint64_t *latest = (p_cascade_idx >= 0 && p_cascade_idx < 8) ? latest_cascade_change_version[p_cascade_idx] : latest_change_version;
		const uint64_t max_non_insert_v = MAX(latest[2], latest[3]);
		const uint64_t max_v = MAX(MAX(latest[0], latest[1]), max_non_insert_v);
		if (max_v <= p_cached_version) {
			return;
		}
		const uint64_t scan_end = MIN(version, max_v);
		const uint64_t tile_scan_end = MIN(version, max_non_insert_v);
		for (uint64_t v = p_cached_version + 1; v <= scan_end; v++) {
			if (r_cc.append_waits && (r_cc.changed_tiles == UINT64_MAX || v > tile_scan_end)) {
				return;
			}
			const Entry &e = ring[v & (RING_SIZE - 1)];
			if (e.version != v || e.full) {
				r_cc.changed_tiles = UINT64_MAX;
				r_cc.append_waits = true;
				return;
			}
			if (p_cascade_idx >= 0 && p_cascade_idx < 8 && (e.cascade_mask & (1u << p_cascade_idx)) == 0) {
				continue;
			}
			if (!e.insert_only) {
				const uint64_t tiles = r_cc.get_tiles(e.aabb);
				if (tiles != 0) {
					r_cc.changed_tiles |= tiles;
					r_cc.append_waits = true;
				}
			} else if (!r_cc.append_waits && r_cc.intersects_world_aabb(e.aabb)) {
				r_cc.append_waits = true;
			}
		}
	}

	bool affects_cascade(uint64_t p_cached_version, const DirectionalCascadeCache &p_cc, int p_cascade_idx = -1) const {
		return change_since(p_cached_version, p_cc, p_cascade_idx, true) != CHANGE_NONE;
	}
};

struct DirectionalShadowSpreadRedraw {
	DirectionalCascadeCache cache;
	int cascade = -1;
	int slice = 0;
	int slice_count = 0;
	uint32_t id = 0;
	uint64_t last_redraw_msec[8] = {};
	int last_part = -1;
	uint64_t last_frame_usec = 0;
	uint64_t frame_usec = 0;
	uint64_t drawn_casters = 0;
	uint64_t casters[8] = {};
	uint32_t tile_casters[8][DirectionalCascadeCache::TILES_PER_SIDE * DirectionalCascadeCache::TILES_PER_SIDE] = {};
	uint32_t wants = 0;
	uint32_t wanted = 0;
	int last_cascade = -1;
	bool splits_meshes = false;
	int slices_since_part = 0;

	static constexpr int MAX_SLICES = 64;
	static constexpr int MAX_LIMITED_SLICES = 128;
	static constexpr int SLICES_PER_PART = 3;
	static constexpr uint64_t LONGEST_FRAME_USEC = 100000;

	void note_frame(uint64_t p_usec) {
		if (last_frame_usec > 0 && p_usec > last_frame_usec) {
			const uint64_t step = MIN(p_usec - last_frame_usec, LONGEST_FRAME_USEC);
			frame_usec = frame_usec == 0 ? step : (frame_usec * 7 + step) / 8;
		}
		last_frame_usec = p_usec;
	}

	bool is_next(int p_cascade) const {
		for (int i = 1; i <= 8; i++) {
			const int cascade_index = (last_cascade + i) & 7;
			if (((wants | wanted) & (1u << cascade_index)) != 0) {
				return cascade_index == p_cascade;
			}
		}
		return true;
	}

	int get_slice_count_for_casters(int p_cascade, int p_casters_per_frame, int p_frames, int p_most_slices = MAX_SLICES) const {
		const uint64_t count = casters[p_cascade & 7];
		if (p_casters_per_frame <= 0 || count == 0) {
			return p_frames;
		}
		return int(CLAMP((count + p_casters_per_frame - 1) / p_casters_per_frame, uint64_t(1), uint64_t(p_most_slices)));
	}

	static uint32_t get_slice(uint32_t p_mesh, const void *p_instance, uint32_t p_slice_count, bool p_split_meshes) {
		if (!p_split_meshes) {
			return p_mesh % p_slice_count;
		}
		const uint32_t quarter = (uint32_t(uintptr_t(p_instance) >> 6) * 2654435761u) >> 30;
		return (p_mesh + quarter * (p_slice_count / 4 + 1)) % p_slice_count;
	}

	Rect2i take_tiles(int p_cascade, uint64_t &r_tiles, int p_most, uint64_t p_most_casters) const {
		constexpr int tiles = DirectionalCascadeCache::TILES_PER_SIDE * DirectionalCascadeCache::TILES_PER_SIDE;
		const uint32_t *measured = tile_casters[p_cascade & 7];
		const uint32_t unknown = uint32_t(MIN(casters[p_cascade & 7] * 2 / tiles + 1, uint64_t(UINT32_MAX)));
		uint32_t expected[tiles];
		for (int i = 0; i < tiles; i++) {
			expected[i] = measured[i] > 0 ? measured[i] : unknown;
		}
		return DirectionalCascadeCache::take_tiles(r_tiles, p_most, expected, p_most_casters);
	}

	void note_tiles(int p_cascade, const Rect2i &p_tiles, uint64_t p_casters) {
		const uint32_t each = uint32_t(MIN(p_casters / uint64_t(MAX(p_tiles.get_area(), 1)) + 1, uint64_t(UINT32_MAX)));
		for (int y = p_tiles.position.y; y < p_tiles.get_end().y; y++) {
			for (int x = p_tiles.position.x; x < p_tiles.get_end().x; x++) {
				tile_casters[p_cascade & 7][y * DirectionalCascadeCache::TILES_PER_SIDE + x] = each;
			}
		}
	}

	int get_slice_count(int p_frames, int p_msec) const {
		if (p_msec <= 0 || frame_usec == 0) {
			return p_frames;
		}
		return MAX(p_frames, int(MIN(uint64_t(p_msec) * 1000 / frame_usec, uint64_t(MAX_SLICES))));
	}

	void cancel(const StaticShadowInvalidationLog *p_log) {
		cascade = -1;
		if (p_log->active_spread_id == id) {
			p_log->active_spread_id = 0;
		}
	}
};

template <typename CascadeT>
struct DirectionalShadowSpreadFrame {
	CascadeT cascade;
	int draw_cascade = -1;
	uint32_t draw_id = 0;
	uint32_t slice = 0;
	uint32_t slice_count = 1;
	int adopt_cascade = -1;
	uint32_t adopt_id = 0;
	uint64_t *drawn_casters = nullptr;
	uint64_t *casters = nullptr;
	DirectionalShadowSpreadRedraw *redraw = nullptr;
	DirectionalShadowSpreadRedraw *slice_owner = nullptr;
	DirectionalCascadeCache *caches = nullptr;
	uint64_t most_casters = 0;
	bool splits_meshes = false;

	void reset() {
		draw_cascade = -1;
		adopt_cascade = -1;
		redraw = nullptr;
		slice_owner = nullptr;
		caches = nullptr;
		most_casters = 0;
		drawn_casters = nullptr;
		casters = nullptr;
	}
};

struct StaticShadowState {
	uint32_t spread_id = 0;
	uint8_t cached_cascades = 0;
};

template <typename ScenarioT, typename InstanceT>
inline bool is_absent_from_static_shadow(const ScenarioT *p_scenario, const InstanceT *p_instance) {
	const uint32_t spread_id = p_scenario->static_shadow_invalidation.active_spread_id;
	const StaticShadowState &state = p_instance->static_shadow_state();
	return state.cached_cascades == 0 && (spread_id == 0 || state.spread_id != spread_id);
}

template <typename InstanceDataT, typename ScenarioT, typename InstanceT>
inline void invalidate_static_shadow_for_instance(ScenarioT *p_scenario, const InstanceT *p_instance, bool p_force = false) {
	if (!p_scenario || !((1 << p_instance->base_type) & RSE::INSTANCE_GEOMETRY_MASK) || ((p_instance->base_type == RSE::INSTANCE_PARTICLES || p_instance->skeleton.is_valid()) && p_instance->static_shadow_state().cached_cascades == 0)) {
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
		const bool absent = is_absent_from_static_shadow(p_scenario, p_instance);
		p_scenario->static_shadow_invalidation.invalidate_aabb(box, 0xFF, absent);
	} else if (p_instance->static_shadow_state().cached_cascades != 0) {
		p_scenario->static_shadow_invalidation.invalidate_all();
	}
}

static constexpr uint64_t STATIC_SHADOW_SETTLE_FRAMES = 120;
inline uint64_t static_shadow_settle_frames = STATIC_SHADOW_SETTLE_FRAMES;

inline uint64_t static_shadow_settle_frames_for(int p_msec, uint64_t p_frame_usec, uint64_t p_last_frames) {
	if (p_msec <= 0) {
		return STATIC_SHADOW_SETTLE_FRAMES;
	}
	if (p_frame_usec == 0) {
		return p_last_frames;
	}
	return MAX(STATIC_SHADOW_SETTLE_FRAMES, MAX(uint64_t(p_msec) * 1000 / p_frame_usec, p_last_frames - p_last_frames / 64));
}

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

struct ShadowCameraLayers {
	static constexpr uint32_t MOST = 16;

	LocalVector<uint32_t> seen;
	bool too_many = false;

	void note(uint32_t p_layers) {
		if (too_many || seen.has(p_layers)) {
			return;
		}
		if (seen.size() == MOST) {
			too_many = true;
			return;
		}
		seen.push_back(p_layers);
	}

	bool same_shadow(uint32_t p_before, uint32_t p_after, uint32_t p_caster_mask) const {
		if (too_many) {
			return (p_before & p_caster_mask) == (p_after & p_caster_mask);
		}
		for (const uint32_t layers : seen) {
			if (((p_before & layers & p_caster_mask) != 0) != ((p_after & layers & p_caster_mask) != 0)) {
				return false;
			}
		}
		return true;
	}
};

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
inline void invalidate_static_shadow_on_visibility_range_flip(const InstanceT *p_instance, bool p_was_range_end_only, bool p_follow_range_ends = true) {
	if (p_follow_range_ends && p_was_range_end_only != is_range_end_only_visibility(p_instance)) {
		invalidate_static_shadow_for_instance<InstanceDataT>(p_instance->scenario, p_instance);
	}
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
		const bool absent = is_absent_from_static_shadow(p_instance->scenario, p_instance);
		p_instance->scenario->static_shadow_invalidation.invalidate_aabb(p_instance->transformed_aabb, 0xFF, absent);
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
	if (p_frame <= inst->static_shadow_last_mutated_frame || (p_frame - inst->static_shadow_last_mutated_frame) < static_shadow_settle_frames) {
		return false;
	}
	r_idata.flags &= ~InstanceDataT::FLAG_DYNAMIC_SHADOW_CASTER;
	if (p_any_hit && p_scenario) {
		const bool absent = is_absent_from_static_shadow(p_scenario, inst);
		p_scenario->static_shadow_invalidation.invalidate_aabb_concurrent(inst->transformed_aabb, 0xFF, absent);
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
	if (!is_range_end_only_visibility(p_instance)) {
		return false;
	}
	const real_t range_end = real_t(p_instance->visibility_range_end);
	if (p_cam_dist >= 0.0) {
		return p_cam_dist + real_t(4.0) + p_range_margin >= range_end;
	}
	return range_end <= p_cascade_split * 1.5 + 24.0 + p_instance->transformed_aabb.size.length() * 0.5;
}

template <typename CascadeT, typename InstanceT>
inline bool is_range_end_caster_missing_from_static(const CascadeT &p_cascade, const InstanceT *p_instance, real_t p_cam_dist) {
	return (p_cascade.static_cache_hit && !p_cascade.static_cache_append) || is_range_end_dynamic_for_cascade(p_instance, p_cascade.split, p_cam_dist, real_t(p_instance->visibility_range_end_margin));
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
inline bool sync_static_shadow_visibility_transition(InstanceDataT &r_idata, ScenarioT *p_scenario, bool p_now_hidden, bool p_any_hit, real_t p_min_cached_split = -1.0, uint8_t p_static_cascade_mask = 0xFF, uint8_t *p_cached_mask = nullptr, bool p_follow_range_ends = true) {
	const auto *inst = r_idata.instance;
	const uint8_t cached_bits = p_cached_mask ? *p_cached_mask : 0u;
	const bool range_end_only = is_range_end_only_visibility(inst);
	const bool in_spread_only = range_end_only && p_scenario && cached_bits == 0 && inst->static_shadow_state().cached_cascades == 0 && !is_absent_from_static_shadow(p_scenario, inst);
	const uint8_t effective_mask = in_spread_only ? uint8_t(0xFF) : uint8_t(p_static_cascade_mask | cached_bits);
	if (!inst || (range_end_only ? !p_follow_range_ends : (effective_mask == 0 || (inst->visibility_parent == nullptr && inst->visibility_range_begin <= 0.0f)))) {
		return false;
	}
	const bool was_hidden = (r_idata.flags & InstanceDataT::FLAG_STATIC_SHADOW_VIS_HIDDEN) != 0;
	if (p_now_hidden == was_hidden) {
		return false;
	}
	const uint32_t shadow_base_type = r_idata.flags & InstanceDataT::FLAG_BASE_TYPE_MASK;
	const bool cached_in_static = cached_bits != 0 || in_spread_only;
	const bool absent = p_scenario && !cached_in_static && is_absent_from_static_shadow(p_scenario, inst);
	const bool is_dyn = is_always_dynamic_directional_shadow_caster<InstanceDataT, GeomDataT>(r_idata, shadow_base_type) ||
			(!cached_in_static && (p_min_cached_split < 0.0 ? range_end_only : is_range_end_dynamic_for_cascade(inst, p_min_cached_split)));
	if (is_dyn && !range_end_only) {
		return false;
	}
	if (p_now_hidden) {
		r_idata.flags |= InstanceDataT::FLAG_STATIC_SHADOW_VIS_HIDDEN;
	} else {
		r_idata.flags &= ~InstanceDataT::FLAG_STATIC_SHADOW_VIS_HIDDEN;
	}
	if (is_dyn || effective_mask == 0) {
		return false;
	}
	if (p_cached_mask) {
		*p_cached_mask = 0;
	}
	if (p_any_hit && p_scenario) {
		p_scenario->static_shadow_invalidation.invalidate_aabb_concurrent(inst->transformed_aabb, effective_mask, absent, range_end_only);
	}
	return p_any_hit && !p_now_hidden;
}

struct DirectionalShadowStaticAtlas {
	static constexpr uint64_t OWNER_KEEPS_FRAMES = 30;
	static constexpr int STEADY_FRAMES = 3;

	RID depth;
	RID fb;
	Size2i size;
	uint64_t generation = 0;
	RID owner;
	RID owner_viewport;
	RSE::LightDirectionalShadowMode owner_shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	int owner_light_count = 0;
	uint32_t owner_objects = 0;
	uint32_t owner_pixels = 0;
	uint64_t owner_frame = 0;
	RID larger_viewport;
	uint64_t larger_frame = 0;
	int larger_frames = 0;

	bool is_drawn_steadily(RID p_viewport, uint64_t p_frame) {
		if (larger_viewport != p_viewport || p_frame - larger_frame > 1) {
			larger_viewport = p_viewport;
			larger_frames = 1;
		} else if (p_frame != larger_frame) {
			larger_frames++;
		}
		larger_frame = p_frame;
		return larger_frames >= STEADY_FRAMES;
	}

	void invalidate() {
		generation++;
		owner = RID();
	}

	bool claim(RID p_light_instance, RID p_viewport, RSE::LightDirectionalShadowMode p_shadow_mode, int p_light_count, uint32_t p_objects, uint32_t p_pixels, uint64_t p_frame) {
		if (owner.is_valid() && owner_viewport != p_viewport && p_frame - owner_frame <= OWNER_KEEPS_FRAMES && p_objects / 2 <= owner_objects) {
			const bool has_more_pixels = p_objects >= owner_objects && p_pixels / 2 > owner_pixels;
			if (!has_more_pixels || !is_drawn_steadily(p_viewport, p_frame)) {
				return false;
			}
		}
		if (owner != p_light_instance || owner_viewport != p_viewport || owner_shadow_mode != p_shadow_mode || owner_light_count != p_light_count) {
			invalidate();
			owner = p_light_instance;
			owner_viewport = p_viewport;
			owner_shadow_mode = p_shadow_mode;
			owner_light_count = p_light_count;
		}
		owner_objects = p_objects;
		owner_pixels = p_pixels;
		owner_frame = p_frame;
		return true;
	}

	template <typename RDT>
	void free_map(RDT *p_rd) {
		if (depth.is_valid()) {
			p_rd->free_rid(depth);
			depth = RID();
			fb = RID();
		}
	}

	template <typename RDT>
	void reset(RDT *p_rd) {
		free_map(p_rd);
		invalidate();
	}

	template <typename RDT>
	bool ensure(RDT *p_rd, const Size2i &p_size, typename RDT::DataFormat p_format, uint32_t p_usage_bits) {
		if (depth.is_valid() && fb.is_valid() && size.x >= p_size.x && size.y >= p_size.y) {
			return true;
		}
		if (p_size.x <= 0 || p_size.y <= 0) {
			return false;
		}
		size = p_size;
		if (depth.is_valid()) {
			p_rd->free_rid(depth);
			depth = RID();
			fb = RID();
		}
		typename RDT::TextureFormat tf;
		tf.format = p_format;
		tf.width = p_size.x;
		tf.height = p_size.y;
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

inline DirectionalShadowCacheContext make_directional_shadow_cache_context(RID p_viewport, StaticShadowInvalidationLog *p_invalidation, uint32_t p_visible_layers, uint32_t p_scene_objects, uint32_t p_pixels, uint64_t p_frame, bool p_enabled, bool p_round_zones = false) {
	if (p_invalidation) {
		p_invalidation->seal_frame();
	}
	DirectionalShadowCacheContext ctx;
	ctx.viewport = p_viewport;
	ctx.invalidation = p_invalidation;
	ctx.visible_layers = p_visible_layers;
	ctx.scene_objects = p_scene_objects;
	ctx.pixels = p_pixels;
	ctx.frame = p_frame;
	ctx.enabled = p_enabled && p_invalidation != nullptr;
	ctx.round_zones = p_round_zones;
	return ctx;
}

struct DirectionalShadowSessionKey {
	int shadow_index = 0;
	uint32_t caster_mask = 0;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	real_t soft_angle = 0;
	real_t pancake_size = 0;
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
	real_t reach = 0;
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
	bool append_inserts = false;
	mutable bool wants_spread = false;
	int spread_frames = 0;
	int spread_msec = 0;
	int casters_per_frame = 0;
	int tiles_per_frame = 0;
	bool limits_all_redraws = false;
	mutable bool part_drawn = false;
	mutable int part_turn = -1;
	uint32_t added_interval_ms = 0;
	int range_end_interval_ms = -1;
	uint32_t rebuilt_mask = 0;
	mutable const char *miss_reason = "";
	RID viewport;
	RID light_instance;
	RID atlas_owner;
	RSE::LightDirectionalShadowMode shadow_mode = RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL;
	uint64_t atlas_generation = 0;
	const StaticShadowInvalidationLog *invalidation = nullptr;
	uint64_t scenario_version = 0;
	uint32_t effective_caster_mask = 0;
	real_t soft_angle = 0;
	real_t pancake_size = 0;
	DirectionalCascadeCache *caches = nullptr;
	DirectionalShadowSpreadRedraw *spread = nullptr;

	template <typename LightDataT, typename LightStorageT>
	DirectionalShadowLightCacheSession(const DirectionalShadowCacheContext &p_ctx, const DirectionalShadowSessionKey &p_key, LightDataT *p_light, LightStorageT *p_light_storage) {
		active = p_ctx.enabled && p_key.shadow_index == 0 && p_ctx.invalidation != nullptr && p_light_storage->directional_shadow_claim_static_atlas(p_light->instance, p_ctx.viewport, p_key.shadow_mode, p_ctx.scene_objects, p_ctx.pixels, p_ctx.frame);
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
		soft_angle = p_key.soft_angle;
		pancake_size = p_key.pancake_size;
		caches = p_light->cascade_cache;
		spread = &p_light->spread_redraw;
		spread_frames = GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/redraw_spread_frames");
		spread_msec = GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/redraw_spread_msec");
		casters_per_frame = GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/redraw_spread_casters");
		tiles_per_frame = GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/redraw_changed_tiles");
		limits_all_redraws = casters_per_frame > 0 && tiles_per_frame > 0 && spread_frames > 0 && GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/redraw_limits_all_changes");
		append_inserts = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/append_new_casters");
		added_interval_ms = GLOBAL_GET_CACHED(uint32_t, "rendering/lights_and_shadows/directional_shadow/added_redraw_interval_ms");
		range_end_interval_ms = GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/range_end_redraw_interval_ms");
	}

	template <typename SpreadT>
	void begin_frame(SpreadT &r_spread) {
		r_spread.reset();
		const int settle_msec = GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/settle_msec");
		if (active && (spread_msec > 0 || settle_msec > 0)) {
			spread->note_frame(OS::get_singleton()->get_ticks_usec());
		}
		if (active) {
			static_shadow_settle_frames = static_shadow_settle_frames_for(settle_msec, spread->frame_usec, static_shadow_settle_frames);
			spread->wanted = spread->wants;
			spread->wants = 0;
			r_spread.casters = spread->casters;
			if (limits_all_redraws) {
				r_spread.redraw = spread;
				r_spread.caches = caches;
				r_spread.most_casters = uint64_t(casters_per_frame);
			}
		}
		if (!active || spread->cascade < 0) {
			return;
		}
		if (spread->cache.viewport != viewport) {
			if (caches[spread->cascade].viewport != spread->cache.viewport) {
				spread->cancel(invalidation);
			}
			return;
		}
		if (spread_frames <= 0 || !caches[spread->cascade].valid || !spread->cache.same_setup(caches[spread->cascade]) || spread->cache.atlas_generation != atlas_generation || spread->cache.effective_caster_mask != effective_caster_mask || spread->cache.shadow_mode != shadow_mode) {
			spread->cancel(invalidation);
			return;
		}
		if (spread->slice >= spread->slice_count) {
			caches[spread->cascade] = spread->cache;
			spread->casters[spread->cascade & 7] = spread->drawn_casters;
			r_spread.adopt_cascade = spread->cascade;
			r_spread.adopt_id = spread->id;
			spread->cancel(invalidation);
		}
	}

	template <typename SpreadT>
	void end_frame(SpreadT &r_spread) {
		if (!active || spread->cascade < 0 || spread->cache.viewport != viewport) {
			return;
		}
		if (rebuilt_mask & (1u << spread->cascade)) {
			spread->cancel(invalidation);
			return;
		}
		if (any_rebuilt) {
			return;
		}
		if (limits_all_redraws && part_drawn) {
			spread->slices_since_part = 0;
			return;
		}
		spread->cache.fill_cascade(r_spread.cascade);
		r_spread.draw_cascade = spread->cascade;
		r_spread.draw_id = spread->id;
		if (spread->slice == 0) {
			spread->drawn_casters = 0;
		}
		r_spread.drawn_casters = &spread->drawn_casters;
		r_spread.slice_owner = spread;
		r_spread.slice = spread->slice;
		r_spread.slice_count = spread->slice_count;
		r_spread.splits_meshes = spread->splits_meshes;
	}

	template <typename CascadeT>
	bool take_hit(DirectionalCascadeCache &r_cc, const DirectionalCascadeHitQuery &p_q, CascadeT &r_cascade, const char *p_redraw_reason = nullptr) const {
		if (r_cc.invalidation_cooldown_frames > 0) {
			r_cc.invalidation_cooldown_frames--;
		}
		if (r_cc.append_cooldown_frames > 0) {
			r_cc.append_cooldown_frames--;
		}
		r_cc.apply_hit(r_cascade, p_q);
		if (spread_frames > 0 && (p_q.reach > 0 || (spread->cascade < 0 && !any_rebuilt))) {
			const char *early_reason = r_cc.early_redraw_reason(p_q);
			const char *reason = early_reason ? early_reason : p_redraw_reason;
			spread->wants |= reason ? 1u << (p_q.split_idx & 7) : 0u;
			if (spread->cascade < 0 && !any_rebuilt) {
				miss_reason = reason;
				wants_spread = reason != nullptr && (p_q.reach <= 0 || r_cascade.short_by > 0 || spread->is_next(p_q.split_idx));
			}
		}
		return true;
	}

	bool may_draw_part(int p_cascade) const {
		if (part_drawn || any_rebuilt || (limits_all_redraws && spread->cascade >= 0 && spread->cache.viewport == viewport && spread->slices_since_part < DirectionalShadowSpreadRedraw::SLICES_PER_PART)) {
			return false;
		}
		if (part_turn < 0) {
			const int splits = shadow_mode == RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS ? 4 : (shadow_mode == RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_2_SPLITS ? 2 : 1);
			part_turn = p_cascade;
			for (int i = 1; i <= splits; i++) {
				const int split = (spread->last_part + i) % splits;
				if (split == p_cascade || (split > p_cascade && caches[split].has_waiting_parts())) {
					part_turn = split;
					break;
				}
			}
			spread->last_part = part_turn;
		}
		return p_cascade >= part_turn;
	}

	template <typename CascadeT>
	bool take_hit_with_parts(DirectionalCascadeCache &r_cc, const DirectionalCascadeHitQuery &p_q, uint32_t p_change, CascadeT &r_cascade) const {
		if (p_change != StaticShadowInvalidationLog::CHANGE_NONE && r_cc.append_cooldown_frames == 0) {
			const uint32_t interval_ms = StaticShadowInvalidationLog::redraw_interval_ms(p_change, added_interval_ms, range_end_interval_ms);
			const uint64_t now = interval_ms > 0 ? OS::get_singleton()->get_ticks_msec() : 0;
			if (interval_ms == 0 || now - spread->last_redraw_msec[p_q.split_idx & 7] >= interval_ms) {
				invalidation->mark_changes(r_cc.scenario_static_version, p_q.split_idx, r_cc);
				r_cc.scenario_static_version = scenario_version;
				r_cc.append_cooldown_frames = 8;
				if (interval_ms > 0) {
					spread->last_redraw_msec[p_q.split_idx & 7] = now;
				}
			}
		}
		take_hit(r_cc, p_q, r_cascade);
		if (!r_cc.has_waiting_parts() || !may_draw_part(p_q.split_idx)) {
			return true;
		}
		part_drawn = true;
		spread->last_part = p_q.split_idx;
		if (r_cc.append_waits && !(limits_all_redraws && r_cc.tiles_are_next && r_cc.changed_tiles != 0)) {
			r_cc.append_waits = false;
			r_cc.casters_left = false;
			r_cc.tiles_are_next = true;
			r_cascade.static_cache_append = true;
		} else {
			r_cc.tiles_are_next = false;
			r_cascade.static_cache_tiles = limits_all_redraws ? spread->take_tiles(p_q.split_idx, r_cc.changed_tiles, tiles_per_frame, uint64_t(casters_per_frame)) : DirectionalCascadeCache::take_tiles(r_cc.changed_tiles, tiles_per_frame);
			r_cascade.static_cache_tile_frustum = decltype(r_cascade.static_cache_tile_frustum)(r_cc.build_tile_planes(r_cascade.static_cache_tiles));
		}
		return true;
	}

	template <typename CascadeT>
	bool try_hit(const DirectionalCascadeHitQuery &p_q, CascadeT &r_cascade) const {
		wants_spread = false;
		if (!active) {
			return false;
		}
		DirectionalCascadeCache &cc = caches[p_q.split_idx];
		uint32_t change = StaticShadowInvalidationLog::CHANGE_NONE;
		const bool skip_cooldown_scan = tiles_per_frame > 0 && cc.append_cooldown_frames > 0;
		if (cc.valid && !skip_cooldown_scan && cc.scenario_static_version != scenario_version) {
			change = invalidation->change_since(cc.scenario_static_version, cc, p_q.split_idx, !append_inserts && tiles_per_frame == 0 && added_interval_ms == 0 && range_end_interval_ms < 0);
			if (change == StaticShadowInvalidationLog::CHANGE_NONE) {
				cc.scenario_static_version = scenario_version;
			}
		}
		DirectionalCascadeMatchArgs args;
		args.viewport = viewport;
		args.light_instance = light_instance;
		args.atlas_owner = atlas_owner;
		args.shadow_mode = shadow_mode;
		args.atlas_generation = atlas_generation;
		args.scenario_version = scenario_version;
		args.effective_caster_mask = effective_caster_mask;
		args.soft_angle = soft_angle;
		args.pancake_size = pancake_size;
		args.light_basis = p_q.light_basis;
		args.x_min = p_q.x_min;
		args.x_max = p_q.x_max;
		args.y_min = p_q.y_min;
		args.y_max = p_q.y_max;
		args.z_min = p_q.z_min;
		args.z_max = p_q.z_max;
		args.center = p_q.cam_origin;
		args.reach = p_q.reach;
		args.redraw_can_wait = p_q.reach > 0 && spread_frames > 0;
		if (tiles_per_frame > 0) {
			args.scenario_version = cc.scenario_static_version;
			if (cc.matches(args)) {
				return take_hit_with_parts(cc, p_q, change, r_cascade);
			}
			miss_reason = cc.mismatch_reason(args);
			return false;
		}
		const bool has_waiting_parts = cc.has_waiting_parts();
		if (!has_waiting_parts && cc.matches(args)) {
			return take_hit(cc, p_q, r_cascade);
		}
		miss_reason = cc.mismatch_reason(args);
		if (has_waiting_parts || !cc.valid || cc.scenario_static_version == scenario_version) {
			return false;
		}
		args.scenario_version = cc.scenario_static_version;
		if (!cc.matches(args)) {
			return false;
		}
		const bool only_added = StaticShadowInvalidationLog::only_added(change);
		if (append_inserts && only_added && cc.append_cooldown_frames == 0) {
			cc.scenario_static_version = scenario_version;
			take_hit(cc, p_q, r_cascade);
			cc.append_cooldown_frames = 8;
			r_cascade.static_cache_append = true;
			return true;
		}
		const uint32_t interval_ms = StaticShadowInvalidationLog::redraw_interval_ms(change, added_interval_ms, range_end_interval_ms);
		const bool too_soon = interval_ms > 0 && OS::get_singleton()->get_ticks_msec() - spread->last_redraw_msec[p_q.split_idx & 7] < interval_ms;
		if (any_rebuilt || cc.invalidation_cooldown_frames > 0 || too_soon || (append_inserts && only_added)) {
			return take_hit(cc, p_q, r_cascade);
		}
		miss_reason = only_added ? "objects_added" : ((change & StaticShadowInvalidationLog::CHANGE_OTHER) != 0 ? "objects_changed" : "objects_left_range");
		if (spread_frames > 0) {
			return take_hit(cc, p_q, r_cascade, miss_reason);
		}
		return false;
	}

	template <typename CascadeT>
	void store_cascade(DirectionalCascadeCache &r_cache, const DirectionalCascadeMissRecord &p_rec, const CascadeT &p_cascade) const {
		DirectionalCascadeStoreArgs args;
		args.viewport = viewport;
		args.light_instance = light_instance;
		args.shadow_mode = shadow_mode;
		args.atlas_generation = atlas_generation;
		args.scenario_version = scenario_version;
		args.effective_caster_mask = effective_caster_mask;
		args.soft_angle = DirectionalCascadeCache::get_covered_soft_angle(soft_angle);
		args.pancake_size = pancake_size;
		args.light_basis = p_rec.light_basis;
		args.x_min = p_rec.x_min_cam;
		args.x_max = p_rec.x_max_cam;
		args.y_min = p_rec.y_min_cam;
		args.y_max = p_rec.y_max_cam;
		args.z_min_cam = p_rec.z_min_cam;
		args.z_max = p_rec.z_max;
		args.projection = p_cascade.projection;
		args.transform = p_cascade.transform;
		args.texel_size = p_cascade.shadow_texel_size;
		args.uv_scale = p_cascade.uv_scale;
		r_cache.store(args);
	}

	template <typename CascadeT>
	void begin_spread(const DirectionalCascadeMissRecord &p_rec, const CascadeT &p_cascade) {
		static uint32_t last_spread_id = 0;
		store_cascade(spread->cache, p_rec, p_cascade);
		spread->cascade = p_rec.split_idx;
		spread->last_cascade = p_rec.split_idx;
		spread->slice = 0;
		spread->slices_since_part = 0;
		spread->splits_meshes = limits_all_redraws;
		spread->slice_count = casters_per_frame > 0 ? spread->get_slice_count_for_casters(p_rec.split_idx, casters_per_frame, spread_frames, limits_all_redraws ? DirectionalShadowSpreadRedraw::MAX_LIMITED_SLICES : DirectionalShadowSpreadRedraw::MAX_SLICES) : spread->get_slice_count(spread_frames, spread_msec);
		spread->last_redraw_msec[p_rec.split_idx & 7] = OS::get_singleton()->get_ticks_msec();
		last_spread_id = last_spread_id == UINT32_MAX ? 1 : last_spread_id + 1;
		spread->id = last_spread_id;
		invalidation->active_spread_id = spread->id;
		wants_spread = false;
	}

	template <typename CascadeT>
	void record_miss(const DirectionalCascadeMissRecord &p_rec, CascadeT &r_cascade) {
		r_cascade.static_cache_hit = false;
		r_cascade.static_cache_rebuild = active;
		r_cascade.static_cache_append = false;
		r_cascade.static_cache_tiles = Rect2i();
		if (!active) {
			return;
		}
		store_cascade(caches[p_rec.split_idx], p_rec, r_cascade);
		any_rebuilt = true;
		rebuilt_mask |= 1u << p_rec.split_idx;
		spread->last_redraw_msec[p_rec.split_idx & 7] = OS::get_singleton()->get_ticks_msec();
	}
};

template <typename RenderShadowDataT, typename CascadeT, typename InstanceListT>
inline void copy_directional_shadow_static_cache(RenderShadowDataT &r_dst, const CascadeT &p_cascade, InstanceListT &p_static_list) {
	r_dst.static_cache_hit = p_cascade.static_cache_hit;
	r_dst.static_cache_rebuild = p_cascade.static_cache_rebuild;
	r_dst.static_cache_append = p_cascade.static_cache_append;
	r_dst.static_cache_tiles = p_cascade.static_cache_tiles;
	if (p_cascade.static_cache_rebuild || p_cascade.static_cache_append || p_cascade.static_cache_tiles.has_area()) {
		r_dst.static_instances.merge_unordered(p_static_list);
	}
}

template <typename RenderShadowDataT>
inline void clear_directional_shadow_static_cache(RenderShadowDataT &r_dst) {
	r_dst.static_instances.clear();
	r_dst.static_cache_hit = false;
	r_dst.static_cache_rebuild = false;
	r_dst.static_cache_append = false;
	r_dst.static_cache_tiles = Rect2i();
	r_dst.static_cache_adopt = false;
	r_dst.spread_slice = -1;
	r_dst.force_dual_paraboloid = false;
}

template <typename RenderShadowDataT, typename LightStorageT, typename EmitStaticFn>
inline ShadowStaticCacheOverride prepare_directional_shadow_static_overlay(const RenderShadowDataT &p_rs, LightStorageT *p_light_storage, EmitStaticFn &&p_emit_static) {
	if (!p_rs.static_cache_rebuild && !p_rs.static_cache_hit) {
		return ShadowStaticCacheOverride();
	}
	if (p_light_storage->ensure_directional_shadow_static_atlas()) {
		if (p_rs.static_cache_rebuild || p_rs.static_cache_tiles.has_area() || (p_rs.static_cache_append && p_rs.static_instances.size() > 0)) {
			p_emit_static({ p_light_storage->directional_shadow_get_static_fb(), RID(), RID(), false, -1, p_rs.static_cache_tiles });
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
	uint64_t most_added = 0;
	uint32_t *splits_left = nullptr;
	bool live_while_left = false;
};

template <typename CascadeT, typename ListT, typename GeomT, typename InFrustumFn, typename LightCullFn>
inline void route_directional_shadow_caster(const CascadeT &p_cc, bool p_is_dynamic, DirectionalShadowRouteTarget<ListT, GeomT> p_target, InFrustumFn &&p_in_frustum, LightCullFn &&p_light_cull, uint8_t *p_cached_mask = nullptr, uint8_t p_cascade_bit = 0) {
	if (p_cc.static_cache_hit && !p_cc.static_cache_append && !p_is_dynamic) {
		return;
	}
	if ((p_cc.static_cache_rebuild || p_cc.static_cache_append) && !p_is_dynamic) {
		const bool inside = p_in_frustum();
		if (inside && !p_cc.static_cache_rebuild && p_target.most_added > 0 && p_target.static_list->size() >= p_target.most_added) {
			*p_target.splits_left |= p_cascade_bit;
			if (p_target.live_while_left && p_light_cull()) {
				p_target.dyn_list->push_back(p_target.geom);
				*p_target.mesh_visible = true;
			}
			return;
		}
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
