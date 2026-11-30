/**************************************************************************/
/*  fx_assets.h                                                           */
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

#include "fx_collision.h"
#include "fx_force.h"
#include "fx_track.h"

#include "core/io/resource.h"
#include "core/math/aabb.h"
#include "core/math/color.h"
#include "core/math/plane.h"
#include "core/math/transform_3d.h"
#include "core/variant/typed_array.h"
#include "scene/resources/curve.h"
#include "scene/resources/gradient.h"
#include "scene/resources/material.h"
#include "scene/resources/mesh.h"

namespace GardenFx {

static constexpr uint32_t CURVE_SAMPLES = 32;

enum StaticFlags : uint32_t {
	STATIC_COLLIDE = 1,
	STATIC_FLIPBOOK_RANDOM = 4,
	STATIC_MESH_ROTATION = 8,
	STATIC_FLIPBOOK_FPS = 16,
	STATIC_CONSERVE_MASS = 32,
	STATIC_DIRECTION_ANGLES = 64,
	STATIC_VARIATION_ABSOLUTE = 128,
	STATIC_SPEED_ASPECT = 256,
	STATIC_FLIPBOOK_HOLD = 512,
	STATIC_SPIN_RANDOM_SIGN = 1024,
	STATIC_ROTATION_RANDOM_AXIS = 2048,
	STATIC_GRAVITY_WORLD = 4096,
	STATIC_ROTATION_HORIZONTAL_AXIS = 8192,
	STATIC_REST = 16384,
};

static constexpr uint32_t EMISSION_HEADER = 4;
static constexpr uint32_t EMISSION_MAX_ELEMENTS = 1 << 18;

struct EmitterParamsGPU {
	float shape_extents[4];
	float direction_spread[4];
	float speed[4];
	float aspect[4];
	float flipbook_range[4];
	float size[4];
	float flipbook[4];
	float color[4];
	float collision[4];
	uint32_t info[4];
	float size_curve[CURVE_SAMPLES];
	float color_curve[CURVE_SAMPLES * 4];
	float motion[4];
	float rotation_axis[4];
	ForceGPU forces[MAX_FORCES];
	float spawn_rule[4];
	float spawn_extra[4];
	uint32_t spawn_info[4];
	float colliders[MAX_COLLIDERS][4];
};
static_assert(sizeof(EmitterParamsGPU) == 1328, "EmitterParamsGPU must match EmitterParams in fx_sim.glsl");

struct EmitterFrameGPU {
	float emitter_rows[12];
	float velocity_dt[4];
	float plane[4];
	uint32_t spawn[4];
	float time[4];
	float birth[4];
	float birth_size[4];
	float birth_angles[4];
	float field[4];
	float forces[4];
	float force_scale[MAX_FORCES];
	float world_rows[12];
	float wind[4];
	float colliders[MAX_COLLIDERS * 12];
};
static_assert(sizeof(EmitterFrameGPU) == 480, "EmitterFrameGPU must match EmitterFrame in fx_sim.glsl");

} // namespace GardenFx

class FxEmitter : public Resource {
	GDCLASS(FxEmitter, Resource);

public:
	enum Shape {
		SHAPE_POINT,
		SHAPE_BOX,
		SHAPE_SPHERE,
		SHAPE_CYLINDER,
		SHAPE_MESH,
	};

	enum RenderMode {
		RENDER_SPRITE,
		RENDER_MESH,
		RENDER_MEDIUM,
	};

	enum FlipbookMode {
		FLIPBOOK_OVER_LIFE,
		FLIPBOOK_FPS,
	};

	enum DirectionMode {
		DIRECTION_CONE,
		DIRECTION_ANGLES,
	};

	enum VariationMode {
		VARIATION_RELATIVE,
		VARIATION_ABSOLUTE,
	};

	enum MeshEmission {
		MESH_EMIT_VERTICES,
		MESH_EMIT_FACE_CENTERS,
		MESH_EMIT_EDGE_CENTERS,
		MESH_EMIT_FACE_SURFACE,
		MESH_EMIT_EDGE_SURFACE,
	};

	enum MeshVelocity {
		MESH_VELOCITY_DIRECTION,
		MESH_VELOCITY_NORMALS,
		MESH_VELOCITY_RANDOM,
	};

	enum Alignment {
		ALIGN_CAMERA,
		ALIGN_VELOCITY,
	};

private:
	int capacity = 256;
	float spawn_rate = 32.0f;
	int burst_count = 0;
	float lifetime = 2.0f;
	float lifetime_random = 0.0f;
	float emission_duration = 0.0f;
	bool local_space = false;
	bool emitter_active = true;
	VariationMode variation_mode = VARIATION_RELATIVE;
	Shape shape = SHAPE_POINT;
	Vector3 shape_extents = Vector3(0.5, 0.5, 0.5);
	Transform3D emitter_transform;
	Ref<Mesh> emission_mesh;
	MeshEmission mesh_emission = MESH_EMIT_VERTICES;
	MeshVelocity mesh_velocity = MESH_VELOCITY_DIRECTION;
	bool mesh_area_weighted = true;
	mutable Vector<float> emission_cache;
	mutable uint64_t emission_cache_revision = 0;
	Vector3 direction = Vector3(0, 1, 0);
	DirectionMode direction_mode = DIRECTION_CONE;
	float spread = 15.0f;
	float declination = 0.0f;
	float declination_random = 0.0f;
	float planar_angle = 0.0f;
	float planar_angle_random = 180.0f;
	float speed = 1.0f;
	float speed_random = 0.0f;
	float inherit_velocity = 0.0f;
	float inherit_velocity_chance = 1.0f;
	float inherit_velocity_random = 0.0f;
	Vector3 gravity;
	bool gravity_world_aligned = false;
	float drag = 0.0f;
	float wind_influence = 1.0f;
	float radial_accel = 0.0f;
	float turbulence_strength = 0.0f;
	float turbulence_scale = 1.0f;
	float plate_drag = 0.0f;
	float air_turbulence = 0.0f;
	float air_turbulence_scale = 2.0f;
	float air_turbulence_time = 1.5f;
	float air_turbulence_floor = 0.0f;
	float rotation = 0.0f;
	float rotation_random = 180.0f;
	float angular_speed = 0.0f;
	float angular_speed_random = 0.0f;
	bool angular_speed_random_sign = false;
	Vector3 rotation_axis = Vector3(0, 1, 0);
	bool rotation_random_axis = false;
	bool rotation_axis_horizontal = false;
	float flutter_fraction = 0.0f;
	float flutter_amplitude = 0.0f;
	float size = 0.25f;
	float size_random = 0.0f;
	Ref<Curve> size_curve;
	Color color = Color(1, 1, 1, 1);
	Ref<Gradient> color_ramp;
	FlipbookMode flipbook_mode = FLIPBOOK_OVER_LIFE;
	int flipbook_frames = 1;
	float flipbook_fps = 15.0f;
	bool flipbook_random_start = false;
	int flipbook_start_frame = 0;
	int flipbook_start_random = 0;
	int flipbook_end_frame = -1;
	int flipbook_loop_start = 0;
	int flipbook_loop_start_random = 0;
	bool flipbook_loop = true;
	float flipbook_fps_random = 0.0f;
	bool collision_enabled = false;
	Plane collision_plane = Plane(Vector3(0, 1, 0), 0);
	float collision_bounce = 0.3f;
	float collision_friction = 0.2f;
	TypedArray<FxCollider> colliders;
	Vector<Ref<FxCollider>> collider_links;
	float rest_lift_wind = 0.0f;
	float rest_scuttle = 0.5f;
	float rest_offset = 0.006f;
	Ref<FxSpawnRule> spawn_rule;
	RenderMode render_mode = RENDER_SPRITE;
	Alignment alignment = ALIGN_CAMERA;
	float aspect_ratio = 1.0f;
	bool speed_aspect_enabled = false;
	float speed_aspect_ratio = 1.0f;
	float speed_aspect_low = 0.0f;
	float speed_aspect_high = 1.0f;
	float speed_stretch = 0.0f;
	Ref<Mesh> mesh;
	Ref<Material> material;
	bool cast_shadows = false;
	float medium_density = 1.0f;
	float medium_max_radius = 3.0f;
	bool medium_conserve_mass = true;
	float medium_temperature = 0.0f;
	float medium_temperature_end = 0.0f;
	float light_lumens = 0.0f;
	Ref<Curve> light_curve;
	AABB visibility_aabb = AABB(Vector3(-4, -4, -4), Vector3(8, 8, 8));
	float fade_near_begin = 0.0f;
	float fade_near_end = 0.0f;
	float fade_far_begin = 0.0f;
	float fade_far_end = 0.0f;
	float lod_begin_distance = 0.0f;
	float lod_end_distance = 0.0f;
	float lod_end_spawn_scale = 1.0f;
	float lod_end_size_scale = 1.0f;
	TypedArray<FxTrack> tracks;
	TypedArray<FxForce> forces;
	Vector<Ref<FxForce>> force_links;
	uint64_t revision = 1;

	void _changed();
	int _flipbook_end() const;
	Vector<float> _bake_emission() const;

protected:
	static void _bind_methods();

public:
	uint64_t get_revision() const { return revision; }
	void fill_params(GardenFx::EmitterParamsGPU &r_params) const;
	float get_max_lifetime() const;
	void fill_dynamic(GardenFx::EmitterDynamic &r_dynamic) const;
	void store_dynamic(const GardenFx::EmitterDynamic &p_dynamic, GardenFx::EmitterFrameGPU &r_frame) const;
	float get_dynamic_max_lifetime(const GardenFx::EmitterDynamic &p_dynamic) const;
	Vector<float> get_emission_data() const;
	int get_child_capacity() const;
	int get_total_capacity() const { return capacity + get_child_capacity(); }
	float get_spawn_tail(float p_parent_life) const;
	void store_colliders(const Transform3D &p_sim_from_system, GardenFx::EmitterFrameGPU &r_frame) const;

	void set_capacity(int p_capacity);
	int get_capacity() const { return capacity; }
	void set_spawn_rate(float p_rate);
	float get_spawn_rate() const { return spawn_rate; }
	void set_burst_count(int p_count);
	int get_burst_count() const { return burst_count; }
	void set_lifetime(float p_lifetime);
	float get_lifetime() const { return lifetime; }
	void set_lifetime_random(float p_random);
	float get_lifetime_random() const { return lifetime_random; }
	void set_emission_duration(float p_duration);
	float get_emission_duration() const { return emission_duration; }
	void set_local_space(bool p_local);
	bool is_local_space() const { return local_space; }
	void set_emitter_active(bool p_active);
	bool is_emitter_active() const { return emitter_active; }
	void set_variation_mode(VariationMode p_mode);
	VariationMode get_variation_mode() const { return variation_mode; }
	void set_shape(Shape p_shape);
	Shape get_shape() const { return shape; }
	void set_shape_extents(const Vector3 &p_extents);
	Vector3 get_shape_extents() const { return shape_extents; }
	void set_emission_mesh(const Ref<Mesh> &p_mesh);
	Ref<Mesh> get_emission_mesh() const { return emission_mesh; }
	void set_mesh_emission(MeshEmission p_mode);
	MeshEmission get_mesh_emission() const { return mesh_emission; }
	void set_mesh_velocity(MeshVelocity p_mode);
	MeshVelocity get_mesh_velocity() const { return mesh_velocity; }
	void set_mesh_area_weighted(bool p_weighted);
	bool is_mesh_area_weighted() const { return mesh_area_weighted; }
	void set_emitter_transform(const Transform3D &p_transform);
	Transform3D get_emitter_transform() const { return emitter_transform; }
	void set_direction(const Vector3 &p_direction);
	Vector3 get_direction() const { return direction; }
	void set_spread(float p_degrees);
	float get_spread() const { return spread; }
	void set_direction_mode(DirectionMode p_mode);
	DirectionMode get_direction_mode() const { return direction_mode; }
	void set_declination(float p_degrees);
	float get_declination() const { return declination; }
	void set_declination_random(float p_degrees);
	float get_declination_random() const { return declination_random; }
	void set_planar_angle(float p_degrees);
	float get_planar_angle() const { return planar_angle; }
	void set_planar_angle_random(float p_degrees);
	float get_planar_angle_random() const { return planar_angle_random; }
	void set_speed(float p_speed);
	float get_speed() const { return speed; }
	void set_speed_random(float p_random);
	float get_speed_random() const { return speed_random; }
	void set_inherit_velocity(float p_amount);
	float get_inherit_velocity() const { return inherit_velocity; }
	void set_inherit_velocity_chance(float p_chance);
	float get_inherit_velocity_chance() const { return inherit_velocity_chance; }
	void set_inherit_velocity_random(float p_random);
	float get_inherit_velocity_random() const { return inherit_velocity_random; }
	void set_gravity(const Vector3 &p_gravity);
	Vector3 get_gravity() const { return gravity; }
	void set_gravity_world_aligned(bool p_world);
	bool is_gravity_world_aligned() const { return gravity_world_aligned; }
	void set_drag(float p_drag);
	float get_drag() const { return drag; }
	void set_wind_influence(float p_influence);
	float get_wind_influence() const { return wind_influence; }
	void set_radial_accel(float p_accel);
	float get_radial_accel() const { return radial_accel; }
	void set_turbulence_strength(float p_strength);
	float get_turbulence_strength() const { return turbulence_strength; }
	void set_turbulence_scale(float p_scale);
	float get_turbulence_scale() const { return turbulence_scale; }
	void set_plate_drag(float p_ratio);
	float get_plate_drag() const { return plate_drag; }
	void set_air_turbulence(float p_fraction);
	float get_air_turbulence() const { return air_turbulence; }
	void set_air_turbulence_scale(float p_meters);
	float get_air_turbulence_scale() const { return air_turbulence_scale; }
	void set_air_turbulence_time(float p_seconds);
	float get_air_turbulence_time() const { return air_turbulence_time; }
	void set_air_turbulence_floor(float p_speed);
	float get_air_turbulence_floor() const { return air_turbulence_floor; }
	void set_rotation(float p_degrees);
	float get_rotation() const { return rotation; }
	void set_rotation_random(float p_degrees);
	float get_rotation_random() const { return rotation_random; }
	void set_angular_speed(float p_degrees);
	float get_angular_speed() const { return angular_speed; }
	void set_angular_speed_random(float p_degrees);
	float get_angular_speed_random() const { return angular_speed_random; }
	void set_angular_speed_random_sign(bool p_random);
	bool is_angular_speed_random_sign() const { return angular_speed_random_sign; }
	void set_rotation_axis(const Vector3 &p_axis);
	Vector3 get_rotation_axis() const { return rotation_axis; }
	void set_rotation_random_axis(bool p_random);
	bool is_rotation_random_axis() const { return rotation_random_axis; }
	void set_rotation_axis_horizontal(bool p_horizontal);
	bool is_rotation_axis_horizontal() const { return rotation_axis_horizontal; }
	void set_flutter_fraction(float p_fraction);
	float get_flutter_fraction() const { return flutter_fraction; }
	void set_flutter_amplitude(float p_radians);
	float get_flutter_amplitude() const { return flutter_amplitude; }
	void set_size(float p_size);
	float get_size() const { return size; }
	void set_size_random(float p_random);
	float get_size_random() const { return size_random; }
	void set_size_curve(const Ref<Curve> &p_curve);
	Ref<Curve> get_size_curve() const { return size_curve; }
	void set_color(const Color &p_color);
	Color get_color() const { return color; }
	void set_color_ramp(const Ref<Gradient> &p_ramp);
	Ref<Gradient> get_color_ramp() const { return color_ramp; }
	void set_flipbook_mode(FlipbookMode p_mode);
	FlipbookMode get_flipbook_mode() const { return flipbook_mode; }
	void set_flipbook_frames(int p_frames);
	int get_flipbook_frames() const { return flipbook_frames; }
	void set_flipbook_fps(float p_fps);
	float get_flipbook_fps() const { return flipbook_fps; }
	void set_flipbook_random_start(bool p_random);
	bool is_flipbook_random_start() const { return flipbook_random_start; }
	void set_flipbook_start_frame(int p_frame);
	int get_flipbook_start_frame() const { return flipbook_start_frame; }
	void set_flipbook_start_random(int p_frames);
	int get_flipbook_start_random() const { return flipbook_start_random; }
	void set_flipbook_end_frame(int p_frame);
	int get_flipbook_end_frame() const { return flipbook_end_frame; }
	void set_flipbook_loop_start(int p_frame);
	int get_flipbook_loop_start() const { return flipbook_loop_start; }
	void set_flipbook_loop_start_random(int p_frames);
	int get_flipbook_loop_start_random() const { return flipbook_loop_start_random; }
	void set_flipbook_loop(bool p_loop);
	bool is_flipbook_loop() const { return flipbook_loop; }
	void set_flipbook_fps_random(float p_fps);
	float get_flipbook_fps_random() const { return flipbook_fps_random; }
	void set_collision_enabled(bool p_enabled);
	bool is_collision_enabled() const { return collision_enabled; }
	void set_collision_plane(const Plane &p_plane);
	Plane get_collision_plane() const { return collision_plane; }
	void set_collision_bounce(float p_bounce);
	float get_collision_bounce() const { return collision_bounce; }
	void set_collision_friction(float p_friction);
	float get_collision_friction() const { return collision_friction; }
	void set_colliders(const TypedArray<FxCollider> &p_colliders);
	TypedArray<FxCollider> get_colliders() const { return colliders; }
	void set_rest_lift_wind(float p_speed);
	float get_rest_lift_wind() const { return rest_lift_wind; }
	void set_rest_scuttle(float p_fraction);
	float get_rest_scuttle() const { return rest_scuttle; }
	void set_rest_offset(float p_meters);
	float get_rest_offset() const { return rest_offset; }
	void set_spawn_rule(const Ref<FxSpawnRule> &p_rule);
	Ref<FxSpawnRule> get_spawn_rule() const { return spawn_rule; }
	void set_render_mode(RenderMode p_mode);
	RenderMode get_render_mode() const { return render_mode; }
	void set_alignment(Alignment p_alignment);
	Alignment get_alignment() const { return alignment; }
	void set_aspect_ratio(float p_ratio);
	float get_aspect_ratio() const { return aspect_ratio; }
	void set_speed_aspect_enabled(bool p_enabled);
	bool is_speed_aspect_enabled() const { return speed_aspect_enabled; }
	void set_speed_aspect_ratio(float p_ratio);
	float get_speed_aspect_ratio() const { return speed_aspect_ratio; }
	void set_speed_aspect_low(float p_speed);
	float get_speed_aspect_low() const { return speed_aspect_low; }
	void set_speed_aspect_high(float p_speed);
	float get_speed_aspect_high() const { return speed_aspect_high; }
	void set_speed_stretch(float p_seconds);
	float get_speed_stretch() const { return speed_stretch; }
	void set_mesh(const Ref<Mesh> &p_mesh);
	Ref<Mesh> get_mesh() const { return mesh; }
	void set_material(const Ref<Material> &p_material);
	Ref<Material> get_material() const { return material; }
	void set_cast_shadows(bool p_cast);
	bool is_casting_shadows() const { return cast_shadows; }
	void set_medium_density(float p_density);
	float get_medium_density() const { return medium_density; }
	void set_medium_max_radius(float p_voxels);
	float get_medium_max_radius() const { return medium_max_radius; }
	void set_medium_conserve_mass(bool p_conserve);
	bool is_medium_conserving_mass() const { return medium_conserve_mass; }
	void set_medium_temperature(float p_kelvin);
	float get_medium_temperature() const { return medium_temperature; }
	void set_medium_temperature_end(float p_kelvin);
	float get_medium_temperature_end() const { return medium_temperature_end; }
	void set_light_lumens(float p_lumens);
	float get_light_lumens() const { return light_lumens; }
	void set_light_curve(const Ref<Curve> &p_curve);
	Ref<Curve> get_light_curve() const { return light_curve; }
	float sample_light(float p_age_fraction) const;
	void set_visibility_aabb(const AABB &p_aabb);
	AABB get_visibility_aabb() const { return visibility_aabb; }
	void set_fade_near_begin(float p_distance);
	float get_fade_near_begin() const { return fade_near_begin; }
	void set_fade_near_end(float p_distance);
	float get_fade_near_end() const { return fade_near_end; }
	void set_fade_far_begin(float p_distance);
	float get_fade_far_begin() const { return fade_far_begin; }
	void set_fade_far_end(float p_distance);
	float get_fade_far_end() const { return fade_far_end; }
	void set_lod_begin_distance(float p_distance);
	float get_lod_begin_distance() const { return lod_begin_distance; }
	void set_lod_end_distance(float p_distance);
	float get_lod_end_distance() const { return lod_end_distance; }
	void set_lod_end_spawn_scale(float p_scale);
	float get_lod_end_spawn_scale() const { return lod_end_spawn_scale; }
	void set_lod_end_size_scale(float p_scale);
	float get_lod_end_size_scale() const { return lod_end_size_scale; }
	void set_tracks(const TypedArray<FxTrack> &p_tracks);
	TypedArray<FxTrack> get_tracks() const { return tracks; }
	void set_forces(const TypedArray<FxForce> &p_forces);
	TypedArray<FxForce> get_forces() const { return forces; }
};

VARIANT_ENUM_CAST(FxEmitter::Shape);
VARIANT_ENUM_CAST(FxEmitter::RenderMode);
VARIANT_ENUM_CAST(FxEmitter::FlipbookMode);
VARIANT_ENUM_CAST(FxEmitter::DirectionMode);
VARIANT_ENUM_CAST(FxEmitter::VariationMode);
VARIANT_ENUM_CAST(FxEmitter::MeshEmission);
VARIANT_ENUM_CAST(FxEmitter::MeshVelocity);
VARIANT_ENUM_CAST(FxEmitter::Alignment);

class FxSystem : public Resource {
	GDCLASS(FxSystem, Resource);

	TypedArray<FxEmitter> emitters;
	float preprocess = 0.0f;
	float speed_scale = 1.0f;
	TypedArray<FxTrack> tracks;

protected:
	static void _bind_methods();

public:
	void set_emitters(const TypedArray<FxEmitter> &p_emitters);
	TypedArray<FxEmitter> get_emitters() const { return emitters; }
	void set_preprocess(float p_seconds);
	float get_preprocess() const { return preprocess; }
	void set_speed_scale(float p_scale);
	float get_speed_scale() const { return speed_scale; }
	void set_tracks(const TypedArray<FxTrack> &p_tracks);
	TypedArray<FxTrack> get_tracks() const { return tracks; }
};
