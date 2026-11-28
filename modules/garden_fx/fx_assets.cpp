#include "fx_assets.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"

void FxEmitter::_changed() {
	revision++;
	emit_changed();
}

void FxEmitter::fill_params(GardenFx::EmitterParamsGPU &r_params) const {
	r_params = {};
	r_params.shape_extents[0] = float(shape_extents.x);
	r_params.shape_extents[1] = float(shape_extents.y);
	r_params.shape_extents[2] = float(shape_extents.z);
	Vector3 dir = direction.length_squared() > 1.0e-12 ? direction.normalized() : Vector3(0, 1, 0);
	r_params.direction_spread[0] = float(dir.x);
	r_params.direction_spread[1] = float(dir.y);
	r_params.direction_spread[2] = float(dir.z);
	r_params.direction_spread[3] = Math::cos(Math::deg_to_rad(CLAMP(spread, 0.0f, 180.0f)));
	bool relative = variation_mode == VARIATION_RELATIVE;
	r_params.speed[2] = inherit_velocity;
	r_params.size[3] = turbulence_scale;
	r_params.flipbook[0] = float(MAX(flipbook_frames, 1));
	r_params.flipbook[1] = flipbook_fps;
	r_params.color[0] = color.r;
	r_params.color[1] = color.g;
	r_params.color[2] = color.b;
	r_params.color[3] = color.a;
	r_params.collision[0] = collision_bounce;
	r_params.collision[1] = collision_friction;
	r_params.collision[2] = medium_density;
	r_params.info[0] = uint32_t(shape);
	uint32_t flags = 0;
	if (collision_enabled) {
		flags |= GardenFx::STATIC_COLLIDE;
	}
	if (flipbook_random_start) {
		flags |= GardenFx::STATIC_FLIPBOOK_RANDOM;
	}
	if (render_mode == RENDER_MESH) {
		flags |= GardenFx::STATIC_MESH_ROTATION;
	}
	if (flipbook_mode == FLIPBOOK_FPS) {
		flags |= GardenFx::STATIC_FLIPBOOK_FPS;
	}
	if (medium_conserve_mass) {
		flags |= GardenFx::STATIC_CONSERVE_MASS;
	}
	if (direction_mode == DIRECTION_ANGLES) {
		flags |= GardenFx::STATIC_DIRECTION_ANGLES;
	}
	if (!relative) {
		flags |= GardenFx::STATIC_VARIATION_ABSOLUTE;
	}
	r_params.info[1] = flags;
	r_params.info[2] = uint32_t(render_mode);
	for (uint32_t i = 0; i < GardenFx::CURVE_SAMPLES; i++) {
		float t = float(i) / float(GardenFx::CURVE_SAMPLES - 1);
		r_params.size_curve[i] = size_curve.is_valid() ? float(size_curve->sample_baked(size_curve->get_min_domain() + t * size_curve->get_domain_range())) : 1.0f;
		Color c = color_ramp.is_valid() ? color_ramp->get_color_at_offset(t) : Color(1, 1, 1, 1);
		r_params.color_curve[i * 4 + 0] = c.r;
		r_params.color_curve[i * 4 + 1] = c.g;
		r_params.color_curve[i * 4 + 2] = c.b;
		r_params.color_curve[i * 4 + 3] = c.a;
	}
}

float FxEmitter::get_max_lifetime() const {
	return variation_mode == VARIATION_RELATIVE ? lifetime : lifetime + lifetime_random;
}

void FxEmitter::fill_dynamic(GardenFx::EmitterDynamic &r_dynamic) const {
	r_dynamic = GardenFx::EmitterDynamic();
	r_dynamic.spawn_rate = spawn_rate;
	r_dynamic.active = emitter_active;
	r_dynamic.speed = speed;
	r_dynamic.speed_random = speed_random;
	r_dynamic.lifetime = lifetime;
	r_dynamic.lifetime_random = lifetime_random;
	r_dynamic.size = size;
	r_dynamic.size_random = size_random;
	r_dynamic.declination = declination;
	r_dynamic.declination_random = declination_random;
	r_dynamic.planar_angle = planar_angle;
	r_dynamic.planar_angle_random = planar_angle_random;
	r_dynamic.rotation = rotation;
	r_dynamic.rotation_random = rotation_random;
	r_dynamic.angular_speed = angular_speed;
	r_dynamic.angular_speed_random = angular_speed_random;
	r_dynamic.gravity = gravity;
	r_dynamic.drag = drag;
	r_dynamic.radial_accel = radial_accel;
	r_dynamic.turbulence_strength = turbulence_strength;
}

void FxEmitter::store_dynamic(const GardenFx::EmitterDynamic &p_dynamic, GardenFx::EmitterFrameGPU &r_frame) const {
	bool relative = variation_mode == VARIATION_RELATIVE;
	auto amount = [relative](float p_amount) { return relative ? CLAMP(p_amount, 0.0f, 1.0f) : MAX(p_amount, 0.0f); };
	r_frame.birth[0] = p_dynamic.speed;
	r_frame.birth[1] = amount(p_dynamic.speed_random);
	r_frame.birth[2] = MAX(p_dynamic.lifetime, 0.001f);
	r_frame.birth[3] = amount(p_dynamic.lifetime_random);
	r_frame.birth_size[0] = MAX(p_dynamic.size, 0.0f);
	r_frame.birth_size[1] = amount(p_dynamic.size_random);
	r_frame.birth_size[2] = Math::deg_to_rad(p_dynamic.rotation);
	r_frame.birth_size[3] = Math::deg_to_rad(MAX(p_dynamic.rotation_random, 0.0f));
	r_frame.birth_angles[0] = Math::deg_to_rad(p_dynamic.declination);
	r_frame.birth_angles[1] = Math::deg_to_rad(MAX(p_dynamic.declination_random, 0.0f));
	r_frame.birth_angles[2] = Math::deg_to_rad(p_dynamic.planar_angle);
	r_frame.birth_angles[3] = Math::deg_to_rad(MAX(p_dynamic.planar_angle_random, 0.0f));
	r_frame.field[0] = p_dynamic.spin_active ? Math::deg_to_rad(p_dynamic.angular_speed) : 0.0f;
	r_frame.field[1] = p_dynamic.spin_active ? Math::deg_to_rad(MAX(p_dynamic.angular_speed_random, 0.0f)) : 0.0f;
	r_frame.field[2] = p_dynamic.radial_active ? p_dynamic.radial_accel : 0.0f;
	r_frame.field[3] = p_dynamic.turbulence_active ? p_dynamic.turbulence_strength : 0.0f;
	Vector3 g = p_dynamic.gravity_active ? p_dynamic.gravity : Vector3();
	r_frame.forces[0] = float(g.x);
	r_frame.forces[1] = float(g.y);
	r_frame.forces[2] = float(g.z);
	r_frame.forces[3] = p_dynamic.drag_active ? MAX(p_dynamic.drag, 0.0f) : 0.0f;
	r_frame.time[1] = p_dynamic.spin_active ? 1.0f : 0.0f;
}

float FxEmitter::get_dynamic_max_lifetime(const GardenFx::EmitterDynamic &p_dynamic) const {
	float life = MAX(p_dynamic.lifetime, 0.001f);
	return variation_mode == VARIATION_RELATIVE ? life : life + MAX(p_dynamic.lifetime_random, 0.0f);
}

void FxEmitter::set_tracks(const TypedArray<FxTrack> &p_tracks) {
	tracks = p_tracks;
	_changed();
}

void FxEmitter::set_capacity(int p_capacity) {
	capacity = CLAMP(p_capacity, 1, 1 << 20);
	_changed();
}

void FxEmitter::set_spawn_rate(float p_rate) {
	spawn_rate = MAX(p_rate, 0.0f);
	_changed();
}

void FxEmitter::set_burst_count(int p_count) {
	burst_count = MAX(p_count, 0);
	_changed();
}

void FxEmitter::set_lifetime(float p_lifetime) {
	lifetime = MAX(p_lifetime, 0.001f);
	_changed();
}

void FxEmitter::set_lifetime_random(float p_random) {
	lifetime_random = MAX(p_random, 0.0f);
	_changed();
}

void FxEmitter::set_emission_duration(float p_duration) {
	emission_duration = MAX(p_duration, 0.0f);
	_changed();
}

void FxEmitter::set_local_space(bool p_local) {
	local_space = p_local;
	_changed();
}

void FxEmitter::set_emitter_active(bool p_active) {
	emitter_active = p_active;
	_changed();
}

void FxEmitter::set_variation_mode(VariationMode p_mode) {
	variation_mode = p_mode;
	_changed();
}

void FxEmitter::set_emitter_transform(const Transform3D &p_transform) {
	emitter_transform = p_transform;
	_changed();
}

void FxEmitter::set_direction_mode(DirectionMode p_mode) {
	direction_mode = p_mode;
	_changed();
}

void FxEmitter::set_declination(float p_degrees) {
	declination = CLAMP(p_degrees, -180.0f, 180.0f);
	_changed();
}

void FxEmitter::set_declination_random(float p_degrees) {
	declination_random = CLAMP(p_degrees, 0.0f, 180.0f);
	_changed();
}

void FxEmitter::set_planar_angle(float p_degrees) {
	planar_angle = CLAMP(p_degrees, -360.0f, 360.0f);
	_changed();
}

void FxEmitter::set_planar_angle_random(float p_degrees) {
	planar_angle_random = CLAMP(p_degrees, 0.0f, 180.0f);
	_changed();
}

void FxEmitter::set_fade_near_begin(float p_distance) {
	fade_near_begin = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_fade_near_end(float p_distance) {
	fade_near_end = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_fade_far_begin(float p_distance) {
	fade_far_begin = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_fade_far_end(float p_distance) {
	fade_far_end = MAX(p_distance, 0.0f);
	_changed();
}

void FxEmitter::set_shape(Shape p_shape) {
	shape = p_shape;
	_changed();
}

void FxEmitter::set_shape_extents(const Vector3 &p_extents) {
	shape_extents = Vector3(MAX(p_extents.x, 0.0), MAX(p_extents.y, 0.0), MAX(p_extents.z, 0.0));
	_changed();
}

void FxEmitter::set_direction(const Vector3 &p_direction) {
	direction = p_direction;
	_changed();
}

void FxEmitter::set_spread(float p_degrees) {
	spread = CLAMP(p_degrees, 0.0f, 180.0f);
	_changed();
}

void FxEmitter::set_speed(float p_speed) {
	speed = p_speed;
	_changed();
}

void FxEmitter::set_speed_random(float p_random) {
	speed_random = MAX(p_random, 0.0f);
	_changed();
}

void FxEmitter::set_inherit_velocity(float p_amount) {
	inherit_velocity = p_amount;
	_changed();
}

void FxEmitter::set_gravity(const Vector3 &p_gravity) {
	gravity = p_gravity;
	_changed();
}

void FxEmitter::set_drag(float p_drag) {
	drag = MAX(p_drag, 0.0f);
	_changed();
}

void FxEmitter::set_radial_accel(float p_accel) {
	radial_accel = p_accel;
	_changed();
}

void FxEmitter::set_turbulence_strength(float p_strength) {
	turbulence_strength = MAX(p_strength, 0.0f);
	_changed();
}

void FxEmitter::set_turbulence_scale(float p_scale) {
	turbulence_scale = MAX(p_scale, 0.001f);
	_changed();
}

void FxEmitter::set_rotation(float p_degrees) {
	rotation = p_degrees;
	_changed();
}

void FxEmitter::set_rotation_random(float p_degrees) {
	rotation_random = MAX(p_degrees, 0.0f);
	_changed();
}

void FxEmitter::set_angular_speed(float p_degrees) {
	angular_speed = p_degrees;
	_changed();
}

void FxEmitter::set_angular_speed_random(float p_degrees) {
	angular_speed_random = MAX(p_degrees, 0.0f);
	_changed();
}

void FxEmitter::set_size(float p_size) {
	size = MAX(p_size, 0.0f);
	_changed();
}

void FxEmitter::set_size_random(float p_random) {
	size_random = MAX(p_random, 0.0f);
	_changed();
}

void FxEmitter::set_size_curve(const Ref<Curve> &p_curve) {
	if (size_curve.is_valid()) {
		size_curve->disconnect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	size_curve = p_curve;
	if (size_curve.is_valid()) {
		size_curve->connect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	_changed();
}

void FxEmitter::set_color(const Color &p_color) {
	color = p_color;
	_changed();
}

void FxEmitter::set_color_ramp(const Ref<Gradient> &p_ramp) {
	if (color_ramp.is_valid()) {
		color_ramp->disconnect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	color_ramp = p_ramp;
	if (color_ramp.is_valid()) {
		color_ramp->connect_changed(callable_mp(this, &FxEmitter::_changed));
	}
	_changed();
}

void FxEmitter::set_flipbook_mode(FlipbookMode p_mode) {
	flipbook_mode = p_mode;
	_changed();
}

void FxEmitter::set_flipbook_frames(int p_frames) {
	flipbook_frames = MAX(p_frames, 1);
	_changed();
}

void FxEmitter::set_flipbook_fps(float p_fps) {
	flipbook_fps = MAX(p_fps, 0.0f);
	_changed();
}

void FxEmitter::set_flipbook_random_start(bool p_random) {
	flipbook_random_start = p_random;
	_changed();
}

void FxEmitter::set_collision_enabled(bool p_enabled) {
	collision_enabled = p_enabled;
	_changed();
}

void FxEmitter::set_collision_plane(const Plane &p_plane) {
	collision_plane = p_plane;
	_changed();
}

void FxEmitter::set_collision_bounce(float p_bounce) {
	collision_bounce = CLAMP(p_bounce, 0.0f, 1.0f);
	_changed();
}

void FxEmitter::set_collision_friction(float p_friction) {
	collision_friction = CLAMP(p_friction, 0.0f, 1.0f);
	_changed();
}

void FxEmitter::set_render_mode(RenderMode p_mode) {
	render_mode = p_mode;
	_changed();
}

void FxEmitter::set_mesh(const Ref<Mesh> &p_mesh) {
	mesh = p_mesh;
	_changed();
}

void FxEmitter::set_material(const Ref<Material> &p_material) {
	material = p_material;
	_changed();
}

void FxEmitter::set_cast_shadows(bool p_cast) {
	cast_shadows = p_cast;
	_changed();
}

void FxEmitter::set_medium_density(float p_density) {
	medium_density = MAX(p_density, 0.0f);
	_changed();
}

void FxEmitter::set_medium_max_radius(float p_voxels) {
	medium_max_radius = CLAMP(p_voxels, 1.0f, 8.0f);
	_changed();
}

void FxEmitter::set_medium_conserve_mass(bool p_conserve) {
	medium_conserve_mass = p_conserve;
	_changed();
}

void FxEmitter::set_visibility_aabb(const AABB &p_aabb) {
	visibility_aabb = p_aabb;
	_changed();
}

void FxEmitter::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_revision"), &FxEmitter::get_revision);
	ClassDB::bind_method(D_METHOD("set_capacity", "capacity"), &FxEmitter::set_capacity);
	ClassDB::bind_method(D_METHOD("get_capacity"), &FxEmitter::get_capacity);
	ClassDB::bind_method(D_METHOD("set_spawn_rate", "rate"), &FxEmitter::set_spawn_rate);
	ClassDB::bind_method(D_METHOD("get_spawn_rate"), &FxEmitter::get_spawn_rate);
	ClassDB::bind_method(D_METHOD("set_burst_count", "count"), &FxEmitter::set_burst_count);
	ClassDB::bind_method(D_METHOD("get_burst_count"), &FxEmitter::get_burst_count);
	ClassDB::bind_method(D_METHOD("set_lifetime", "seconds"), &FxEmitter::set_lifetime);
	ClassDB::bind_method(D_METHOD("get_lifetime"), &FxEmitter::get_lifetime);
	ClassDB::bind_method(D_METHOD("set_lifetime_random", "amount"), &FxEmitter::set_lifetime_random);
	ClassDB::bind_method(D_METHOD("get_lifetime_random"), &FxEmitter::get_lifetime_random);
	ClassDB::bind_method(D_METHOD("set_emission_duration", "seconds"), &FxEmitter::set_emission_duration);
	ClassDB::bind_method(D_METHOD("get_emission_duration"), &FxEmitter::get_emission_duration);
	ClassDB::bind_method(D_METHOD("set_local_space", "local"), &FxEmitter::set_local_space);
	ClassDB::bind_method(D_METHOD("is_local_space"), &FxEmitter::is_local_space);
	ClassDB::bind_method(D_METHOD("set_emitter_active", "active"), &FxEmitter::set_emitter_active);
	ClassDB::bind_method(D_METHOD("is_emitter_active"), &FxEmitter::is_emitter_active);
	ClassDB::bind_method(D_METHOD("set_variation_mode", "mode"), &FxEmitter::set_variation_mode);
	ClassDB::bind_method(D_METHOD("get_variation_mode"), &FxEmitter::get_variation_mode);
	ClassDB::bind_method(D_METHOD("get_max_lifetime"), &FxEmitter::get_max_lifetime);
	ClassDB::bind_method(D_METHOD("set_emitter_transform", "transform"), &FxEmitter::set_emitter_transform);
	ClassDB::bind_method(D_METHOD("get_emitter_transform"), &FxEmitter::get_emitter_transform);
	ClassDB::bind_method(D_METHOD("set_direction_mode", "mode"), &FxEmitter::set_direction_mode);
	ClassDB::bind_method(D_METHOD("get_direction_mode"), &FxEmitter::get_direction_mode);
	ClassDB::bind_method(D_METHOD("set_declination", "degrees"), &FxEmitter::set_declination);
	ClassDB::bind_method(D_METHOD("get_declination"), &FxEmitter::get_declination);
	ClassDB::bind_method(D_METHOD("set_declination_random", "degrees"), &FxEmitter::set_declination_random);
	ClassDB::bind_method(D_METHOD("get_declination_random"), &FxEmitter::get_declination_random);
	ClassDB::bind_method(D_METHOD("set_planar_angle", "degrees"), &FxEmitter::set_planar_angle);
	ClassDB::bind_method(D_METHOD("get_planar_angle"), &FxEmitter::get_planar_angle);
	ClassDB::bind_method(D_METHOD("set_planar_angle_random", "degrees"), &FxEmitter::set_planar_angle_random);
	ClassDB::bind_method(D_METHOD("get_planar_angle_random"), &FxEmitter::get_planar_angle_random);
	ClassDB::bind_method(D_METHOD("set_fade_near_begin", "distance"), &FxEmitter::set_fade_near_begin);
	ClassDB::bind_method(D_METHOD("get_fade_near_begin"), &FxEmitter::get_fade_near_begin);
	ClassDB::bind_method(D_METHOD("set_fade_near_end", "distance"), &FxEmitter::set_fade_near_end);
	ClassDB::bind_method(D_METHOD("get_fade_near_end"), &FxEmitter::get_fade_near_end);
	ClassDB::bind_method(D_METHOD("set_fade_far_begin", "distance"), &FxEmitter::set_fade_far_begin);
	ClassDB::bind_method(D_METHOD("get_fade_far_begin"), &FxEmitter::get_fade_far_begin);
	ClassDB::bind_method(D_METHOD("set_fade_far_end", "distance"), &FxEmitter::set_fade_far_end);
	ClassDB::bind_method(D_METHOD("get_fade_far_end"), &FxEmitter::get_fade_far_end);
	ClassDB::bind_method(D_METHOD("set_tracks", "tracks"), &FxEmitter::set_tracks);
	ClassDB::bind_method(D_METHOD("get_tracks"), &FxEmitter::get_tracks);
	ClassDB::bind_method(D_METHOD("set_shape", "shape"), &FxEmitter::set_shape);
	ClassDB::bind_method(D_METHOD("get_shape"), &FxEmitter::get_shape);
	ClassDB::bind_method(D_METHOD("set_shape_extents", "extents"), &FxEmitter::set_shape_extents);
	ClassDB::bind_method(D_METHOD("get_shape_extents"), &FxEmitter::get_shape_extents);
	ClassDB::bind_method(D_METHOD("set_direction", "direction"), &FxEmitter::set_direction);
	ClassDB::bind_method(D_METHOD("get_direction"), &FxEmitter::get_direction);
	ClassDB::bind_method(D_METHOD("set_spread", "degrees"), &FxEmitter::set_spread);
	ClassDB::bind_method(D_METHOD("get_spread"), &FxEmitter::get_spread);
	ClassDB::bind_method(D_METHOD("set_speed", "speed"), &FxEmitter::set_speed);
	ClassDB::bind_method(D_METHOD("get_speed"), &FxEmitter::get_speed);
	ClassDB::bind_method(D_METHOD("set_speed_random", "amount"), &FxEmitter::set_speed_random);
	ClassDB::bind_method(D_METHOD("get_speed_random"), &FxEmitter::get_speed_random);
	ClassDB::bind_method(D_METHOD("set_inherit_velocity", "amount"), &FxEmitter::set_inherit_velocity);
	ClassDB::bind_method(D_METHOD("get_inherit_velocity"), &FxEmitter::get_inherit_velocity);
	ClassDB::bind_method(D_METHOD("set_gravity", "gravity"), &FxEmitter::set_gravity);
	ClassDB::bind_method(D_METHOD("get_gravity"), &FxEmitter::get_gravity);
	ClassDB::bind_method(D_METHOD("set_drag", "drag"), &FxEmitter::set_drag);
	ClassDB::bind_method(D_METHOD("get_drag"), &FxEmitter::get_drag);
	ClassDB::bind_method(D_METHOD("set_radial_accel", "accel"), &FxEmitter::set_radial_accel);
	ClassDB::bind_method(D_METHOD("get_radial_accel"), &FxEmitter::get_radial_accel);
	ClassDB::bind_method(D_METHOD("set_turbulence_strength", "strength"), &FxEmitter::set_turbulence_strength);
	ClassDB::bind_method(D_METHOD("get_turbulence_strength"), &FxEmitter::get_turbulence_strength);
	ClassDB::bind_method(D_METHOD("set_turbulence_scale", "scale"), &FxEmitter::set_turbulence_scale);
	ClassDB::bind_method(D_METHOD("get_turbulence_scale"), &FxEmitter::get_turbulence_scale);
	ClassDB::bind_method(D_METHOD("set_rotation", "degrees"), &FxEmitter::set_rotation);
	ClassDB::bind_method(D_METHOD("get_rotation"), &FxEmitter::get_rotation);
	ClassDB::bind_method(D_METHOD("set_rotation_random", "degrees"), &FxEmitter::set_rotation_random);
	ClassDB::bind_method(D_METHOD("get_rotation_random"), &FxEmitter::get_rotation_random);
	ClassDB::bind_method(D_METHOD("set_angular_speed", "degrees"), &FxEmitter::set_angular_speed);
	ClassDB::bind_method(D_METHOD("get_angular_speed"), &FxEmitter::get_angular_speed);
	ClassDB::bind_method(D_METHOD("set_angular_speed_random", "degrees"), &FxEmitter::set_angular_speed_random);
	ClassDB::bind_method(D_METHOD("get_angular_speed_random"), &FxEmitter::get_angular_speed_random);
	ClassDB::bind_method(D_METHOD("set_size", "size"), &FxEmitter::set_size);
	ClassDB::bind_method(D_METHOD("get_size"), &FxEmitter::get_size);
	ClassDB::bind_method(D_METHOD("set_size_random", "amount"), &FxEmitter::set_size_random);
	ClassDB::bind_method(D_METHOD("get_size_random"), &FxEmitter::get_size_random);
	ClassDB::bind_method(D_METHOD("set_size_curve", "curve"), &FxEmitter::set_size_curve);
	ClassDB::bind_method(D_METHOD("get_size_curve"), &FxEmitter::get_size_curve);
	ClassDB::bind_method(D_METHOD("set_color", "color"), &FxEmitter::set_color);
	ClassDB::bind_method(D_METHOD("get_color"), &FxEmitter::get_color);
	ClassDB::bind_method(D_METHOD("set_color_ramp", "ramp"), &FxEmitter::set_color_ramp);
	ClassDB::bind_method(D_METHOD("get_color_ramp"), &FxEmitter::get_color_ramp);
	ClassDB::bind_method(D_METHOD("set_flipbook_mode", "mode"), &FxEmitter::set_flipbook_mode);
	ClassDB::bind_method(D_METHOD("get_flipbook_mode"), &FxEmitter::get_flipbook_mode);
	ClassDB::bind_method(D_METHOD("set_flipbook_frames", "frames"), &FxEmitter::set_flipbook_frames);
	ClassDB::bind_method(D_METHOD("get_flipbook_frames"), &FxEmitter::get_flipbook_frames);
	ClassDB::bind_method(D_METHOD("set_flipbook_fps", "fps"), &FxEmitter::set_flipbook_fps);
	ClassDB::bind_method(D_METHOD("get_flipbook_fps"), &FxEmitter::get_flipbook_fps);
	ClassDB::bind_method(D_METHOD("set_flipbook_random_start", "random"), &FxEmitter::set_flipbook_random_start);
	ClassDB::bind_method(D_METHOD("is_flipbook_random_start"), &FxEmitter::is_flipbook_random_start);
	ClassDB::bind_method(D_METHOD("set_collision_enabled", "enabled"), &FxEmitter::set_collision_enabled);
	ClassDB::bind_method(D_METHOD("is_collision_enabled"), &FxEmitter::is_collision_enabled);
	ClassDB::bind_method(D_METHOD("set_collision_plane", "plane"), &FxEmitter::set_collision_plane);
	ClassDB::bind_method(D_METHOD("get_collision_plane"), &FxEmitter::get_collision_plane);
	ClassDB::bind_method(D_METHOD("set_collision_bounce", "bounce"), &FxEmitter::set_collision_bounce);
	ClassDB::bind_method(D_METHOD("get_collision_bounce"), &FxEmitter::get_collision_bounce);
	ClassDB::bind_method(D_METHOD("set_collision_friction", "friction"), &FxEmitter::set_collision_friction);
	ClassDB::bind_method(D_METHOD("get_collision_friction"), &FxEmitter::get_collision_friction);
	ClassDB::bind_method(D_METHOD("set_render_mode", "mode"), &FxEmitter::set_render_mode);
	ClassDB::bind_method(D_METHOD("get_render_mode"), &FxEmitter::get_render_mode);
	ClassDB::bind_method(D_METHOD("set_mesh", "mesh"), &FxEmitter::set_mesh);
	ClassDB::bind_method(D_METHOD("get_mesh"), &FxEmitter::get_mesh);
	ClassDB::bind_method(D_METHOD("set_material", "material"), &FxEmitter::set_material);
	ClassDB::bind_method(D_METHOD("get_material"), &FxEmitter::get_material);
	ClassDB::bind_method(D_METHOD("set_cast_shadows", "cast"), &FxEmitter::set_cast_shadows);
	ClassDB::bind_method(D_METHOD("is_casting_shadows"), &FxEmitter::is_casting_shadows);
	ClassDB::bind_method(D_METHOD("set_medium_density", "density"), &FxEmitter::set_medium_density);
	ClassDB::bind_method(D_METHOD("get_medium_density"), &FxEmitter::get_medium_density);
	ClassDB::bind_method(D_METHOD("set_medium_max_radius", "voxels"), &FxEmitter::set_medium_max_radius);
	ClassDB::bind_method(D_METHOD("get_medium_max_radius"), &FxEmitter::get_medium_max_radius);
	ClassDB::bind_method(D_METHOD("set_medium_conserve_mass", "conserve"), &FxEmitter::set_medium_conserve_mass);
	ClassDB::bind_method(D_METHOD("is_medium_conserving_mass"), &FxEmitter::is_medium_conserving_mass);
	ClassDB::bind_method(D_METHOD("set_visibility_aabb", "aabb"), &FxEmitter::set_visibility_aabb);
	ClassDB::bind_method(D_METHOD("get_visibility_aabb"), &FxEmitter::get_visibility_aabb);

	ADD_GROUP("Spawn", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "capacity", PROPERTY_HINT_RANGE, "1,1048576,1"), "set_capacity", "get_capacity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "spawn_rate", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:/s"), "set_spawn_rate", "get_spawn_rate");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "burst_count", PROPERTY_HINT_RANGE, "0,65536,1,or_greater"), "set_burst_count", "get_burst_count");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lifetime", PROPERTY_HINT_RANGE, "0.001,600,0.001,or_greater,suffix:s"), "set_lifetime", "get_lifetime");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lifetime_random", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater"), "set_lifetime_random", "get_lifetime_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "emission_duration", PROPERTY_HINT_RANGE, "0,600,0.01,or_greater,suffix:s"), "set_emission_duration", "get_emission_duration");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "local_space"), "set_local_space", "is_local_space");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "emitter_active"), "set_emitter_active", "is_emitter_active");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "variation_mode", PROPERTY_HINT_ENUM, "Relative,Absolute"), "set_variation_mode", "get_variation_mode");
	ADD_GROUP("Shape", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shape", PROPERTY_HINT_ENUM, "Point,Box,Sphere,Cylinder"), "set_shape", "get_shape");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "shape_extents", PROPERTY_HINT_NONE, "suffix:m"), "set_shape_extents", "get_shape_extents");
	ADD_PROPERTY(PropertyInfo(Variant::TRANSFORM3D, "emitter_transform", PROPERTY_HINT_NONE, "suffix:m"), "set_emitter_transform", "get_emitter_transform");
	ADD_GROUP("Velocity", "");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "direction"), "set_direction", "get_direction");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "direction_mode", PROPERTY_HINT_ENUM, "Cone,Angles"), "set_direction_mode", "get_direction_mode");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "spread", PROPERTY_HINT_RANGE, "0,180,0.1,degrees"), "set_spread", "get_spread");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "declination", PROPERTY_HINT_RANGE, "-180,180,0.1,degrees"), "set_declination", "get_declination");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "declination_random", PROPERTY_HINT_RANGE, "0,180,0.1,degrees"), "set_declination_random", "get_declination_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "planar_angle", PROPERTY_HINT_RANGE, "-360,360,0.1,degrees"), "set_planar_angle", "get_planar_angle");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "planar_angle_random", PROPERTY_HINT_RANGE, "0,180,0.1,degrees"), "set_planar_angle_random", "get_planar_angle_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed", PROPERTY_HINT_RANGE, "-100,100,0.001,or_less,or_greater,suffix:m/s"), "set_speed", "get_speed");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_random", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater"), "set_speed_random", "get_speed_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "inherit_velocity", PROPERTY_HINT_RANGE, "-2,2,0.001"), "set_inherit_velocity", "get_inherit_velocity");
	ADD_GROUP("Forces", "");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "gravity", PROPERTY_HINT_NONE, U"suffix:m/s²"), "set_gravity", "get_gravity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "drag", PROPERTY_HINT_RANGE, "0,50,0.001,or_greater,suffix:1/s"), "set_drag", "get_drag");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "radial_accel", PROPERTY_HINT_RANGE, U"-100,100,0.001,or_less,or_greater,suffix:m/s²"), "set_radial_accel", "get_radial_accel");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "turbulence_strength", PROPERTY_HINT_RANGE, U"0,50,0.001,or_greater,suffix:m/s²"), "set_turbulence_strength", "get_turbulence_strength");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "turbulence_scale", PROPERTY_HINT_RANGE, "0.001,20,0.001,or_greater,suffix:1/m"), "set_turbulence_scale", "get_turbulence_scale");
	ADD_GROUP("Rotation", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rotation", PROPERTY_HINT_RANGE, "-360,360,0.1,degrees"), "set_rotation", "get_rotation");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rotation_random", PROPERTY_HINT_RANGE, "0,180,0.1,degrees"), "set_rotation_random", "get_rotation_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "angular_speed", PROPERTY_HINT_RANGE, U"-720,720,0.1,or_less,or_greater,suffix:°/s"), "set_angular_speed", "get_angular_speed");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "angular_speed_random", PROPERTY_HINT_RANGE, U"0,720,0.1,or_greater,suffix:°/s"), "set_angular_speed_random", "get_angular_speed_random");
	ADD_GROUP("Size and Colour", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "size", PROPERTY_HINT_RANGE, "0,100,0.001,or_greater,suffix:m"), "set_size", "get_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "size_random", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater"), "set_size_random", "get_size_random");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "size_curve", PROPERTY_HINT_RESOURCE_TYPE, "Curve"), "set_size_curve", "get_size_curve");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "color"), "set_color", "get_color");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "color_ramp", PROPERTY_HINT_RESOURCE_TYPE, "Gradient"), "set_color_ramp", "get_color_ramp");
	ADD_GROUP("Flipbook", "flipbook_");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "flipbook_mode", PROPERTY_HINT_ENUM, "Over Life,Frames Per Second"), "set_flipbook_mode", "get_flipbook_mode");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "flipbook_frames", PROPERTY_HINT_RANGE, "1,1024,1"), "set_flipbook_frames", "get_flipbook_frames");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "flipbook_fps", PROPERTY_HINT_RANGE, "0,240,0.01"), "set_flipbook_fps", "get_flipbook_fps");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "flipbook_random_start"), "set_flipbook_random_start", "is_flipbook_random_start");
	ADD_GROUP("Collision", "collision_");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "collision_enabled"), "set_collision_enabled", "is_collision_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::PLANE, "collision_plane"), "set_collision_plane", "get_collision_plane");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "collision_bounce", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_collision_bounce", "get_collision_bounce");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "collision_friction", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_collision_friction", "get_collision_friction");
	ADD_GROUP("Render", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "render_mode", PROPERTY_HINT_ENUM, "Sprite,Mesh,Medium"), "set_render_mode", "get_render_mode");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "mesh", PROPERTY_HINT_RESOURCE_TYPE, "Mesh"), "set_mesh", "get_mesh");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "material", PROPERTY_HINT_RESOURCE_TYPE, "BaseMaterial3D,ShaderMaterial"), "set_material", "get_material");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cast_shadows"), "set_cast_shadows", "is_casting_shadows");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "medium_density", PROPERTY_HINT_RANGE, "0,64,0.001,or_greater"), "set_medium_density", "get_medium_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "medium_max_radius", PROPERTY_HINT_RANGE, "1,8,0.01,suffix:voxels"), "set_medium_max_radius", "get_medium_max_radius");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "medium_conserve_mass"), "set_medium_conserve_mass", "is_medium_conserving_mass");
	ADD_PROPERTY(PropertyInfo(Variant::AABB, "visibility_aabb", PROPERTY_HINT_NONE, "suffix:m"), "set_visibility_aabb", "get_visibility_aabb");
	ADD_GROUP("Distance Fade", "fade_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fade_near_begin", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_fade_near_begin", "get_fade_near_begin");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fade_near_end", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_fade_near_end", "get_fade_near_end");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fade_far_begin", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_fade_far_begin", "get_fade_far_begin");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "fade_far_end", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_fade_far_end", "get_fade_far_end");
	ADD_GROUP("Tracks", "");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "tracks", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT("FxTrack")), "set_tracks", "get_tracks");

	BIND_ENUM_CONSTANT(SHAPE_POINT);
	BIND_ENUM_CONSTANT(SHAPE_BOX);
	BIND_ENUM_CONSTANT(SHAPE_SPHERE);
	BIND_ENUM_CONSTANT(SHAPE_CYLINDER);
	BIND_ENUM_CONSTANT(RENDER_SPRITE);
	BIND_ENUM_CONSTANT(RENDER_MESH);
	BIND_ENUM_CONSTANT(RENDER_MEDIUM);
	BIND_ENUM_CONSTANT(FLIPBOOK_OVER_LIFE);
	BIND_ENUM_CONSTANT(FLIPBOOK_FPS);
	BIND_ENUM_CONSTANT(DIRECTION_CONE);
	BIND_ENUM_CONSTANT(DIRECTION_ANGLES);
	BIND_ENUM_CONSTANT(VARIATION_RELATIVE);
	BIND_ENUM_CONSTANT(VARIATION_ABSOLUTE);
}

void FxSystem::set_emitters(const TypedArray<FxEmitter> &p_emitters) {
	emitters = p_emitters;
	emit_changed();
}

void FxSystem::set_preprocess(float p_seconds) {
	preprocess = CLAMP(p_seconds, 0.0f, 60.0f);
	emit_changed();
}

void FxSystem::set_speed_scale(float p_scale) {
	speed_scale = MAX(p_scale, 0.0f);
	emit_changed();
}

void FxSystem::set_tracks(const TypedArray<FxTrack> &p_tracks) {
	tracks = p_tracks;
	emit_changed();
}

void FxSystem::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_emitters", "emitters"), &FxSystem::set_emitters);
	ClassDB::bind_method(D_METHOD("get_emitters"), &FxSystem::get_emitters);
	ClassDB::bind_method(D_METHOD("set_preprocess", "seconds"), &FxSystem::set_preprocess);
	ClassDB::bind_method(D_METHOD("get_preprocess"), &FxSystem::get_preprocess);
	ClassDB::bind_method(D_METHOD("set_speed_scale", "scale"), &FxSystem::set_speed_scale);
	ClassDB::bind_method(D_METHOD("get_speed_scale"), &FxSystem::get_speed_scale);
	ClassDB::bind_method(D_METHOD("set_tracks", "tracks"), &FxSystem::set_tracks);
	ClassDB::bind_method(D_METHOD("get_tracks"), &FxSystem::get_tracks);

	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "emitters", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT("FxEmitter")), "set_emitters", "get_emitters");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "preprocess", PROPERTY_HINT_RANGE, "0,60,0.01,suffix:s"), "set_preprocess", "get_preprocess");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_scale", PROPERTY_HINT_RANGE, "0,8,0.001,or_greater"), "set_speed_scale", "get_speed_scale");
	ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "tracks", PROPERTY_HINT_ARRAY_TYPE, MAKE_RESOURCE_TYPE_HINT("FxTrack")), "set_tracks", "get_tracks");
}
