/**************************************************************************/
/*  fx_collision.cpp                                                      */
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

#include "fx_collision.h"

#include "fx_force.h"

#include "core/object/class_db.h"

void FxCollider::fill_response(float *r_response) const {
	uint32_t bits = uint32_t(shape) | (die_on_collide ? uint32_t(GardenFx::COLLIDER_DIE) : 0u) | (spawn_on_collide ? uint32_t(GardenFx::COLLIDER_SPAWN) : 0u) | (rest ? uint32_t(GardenFx::COLLIDER_REST) : 0u);
	r_response[0] = bounce;
	r_response[1] = friction;
	r_response[2] = GardenFx::bits_to_float(bits);
	r_response[3] = 0.0f;
}

void FxCollider::fill_frame(const Transform3D &p_sim_from_system, float *r_rows) const {
	Transform3D t = p_sim_from_system * transform;
	Vector3 cx = t.basis.get_column(0);
	Vector3 cy = t.basis.get_column(1);
	Vector3 cz = t.basis.get_column(2);
	Basis o = Math::is_zero_approx(t.basis.determinant()) ? Basis() : t.basis.orthonormalized();
	Vector3 x = o.get_column(0);
	Vector3 n = o.get_column(1);
	r_rows[0] = float(t.origin.x);
	r_rows[1] = float(t.origin.y);
	r_rows[2] = float(t.origin.z);
	r_rows[3] = plane_size.x > 0.0f ? MAX(0.5f * float(plane_size.x) * float(cx.length()), 1.0e-6f) : 0.0f;
	r_rows[4] = float(n.x);
	r_rows[5] = float(n.y);
	r_rows[6] = float(n.z);
	r_rows[7] = plane_size.y > 0.0f ? MAX(0.5f * float(plane_size.y) * float(cz.length()), 1.0e-6f) : 0.0f;
	r_rows[8] = float(x.x);
	r_rows[9] = float(x.y);
	r_rows[10] = float(x.z);
	r_rows[11] = radius * float((cx.length() + cy.length() + cz.length()) / 3.0);
}

void FxCollider::set_enabled(bool p_enabled) {
	enabled = p_enabled;
	emit_changed();
}

void FxCollider::set_shape(Shape p_shape) {
	shape = p_shape;
	emit_changed();
}

void FxCollider::set_transform(const Transform3D &p_transform) {
	transform = p_transform;
	emit_changed();
}

void FxCollider::set_plane_size(const Vector2 &p_size) {
	plane_size = Vector2(MAX(p_size.x, 0.0f), MAX(p_size.y, 0.0f));
	emit_changed();
}

void FxCollider::set_radius(float p_radius) {
	radius = MAX(p_radius, 0.0f);
	emit_changed();
}

void FxCollider::set_bounce(float p_bounce) {
	bounce = CLAMP(p_bounce, 0.0f, 1.0f);
	emit_changed();
}

void FxCollider::set_friction(float p_friction) {
	friction = CLAMP(p_friction, 0.0f, 1.0f);
	emit_changed();
}

void FxCollider::set_die_on_collide(bool p_die) {
	die_on_collide = p_die;
	emit_changed();
}

void FxCollider::set_spawn_on_collide(bool p_spawn) {
	spawn_on_collide = p_spawn;
	emit_changed();
}

void FxCollider::set_rest(bool p_rest) {
	rest = p_rest;
	emit_changed();
}

void FxCollider::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &FxCollider::set_enabled);
	ClassDB::bind_method(D_METHOD("is_enabled"), &FxCollider::is_enabled);
	ClassDB::bind_method(D_METHOD("set_shape", "shape"), &FxCollider::set_shape);
	ClassDB::bind_method(D_METHOD("get_shape"), &FxCollider::get_shape);
	ClassDB::bind_method(D_METHOD("set_transform", "transform"), &FxCollider::set_transform);
	ClassDB::bind_method(D_METHOD("get_transform"), &FxCollider::get_transform);
	ClassDB::bind_method(D_METHOD("set_plane_size", "size"), &FxCollider::set_plane_size);
	ClassDB::bind_method(D_METHOD("get_plane_size"), &FxCollider::get_plane_size);
	ClassDB::bind_method(D_METHOD("set_radius", "radius"), &FxCollider::set_radius);
	ClassDB::bind_method(D_METHOD("get_radius"), &FxCollider::get_radius);
	ClassDB::bind_method(D_METHOD("set_bounce", "bounce"), &FxCollider::set_bounce);
	ClassDB::bind_method(D_METHOD("get_bounce"), &FxCollider::get_bounce);
	ClassDB::bind_method(D_METHOD("set_friction", "friction"), &FxCollider::set_friction);
	ClassDB::bind_method(D_METHOD("get_friction"), &FxCollider::get_friction);
	ClassDB::bind_method(D_METHOD("set_die_on_collide", "die"), &FxCollider::set_die_on_collide);
	ClassDB::bind_method(D_METHOD("is_die_on_collide"), &FxCollider::is_die_on_collide);
	ClassDB::bind_method(D_METHOD("set_spawn_on_collide", "spawn"), &FxCollider::set_spawn_on_collide);
	ClassDB::bind_method(D_METHOD("is_spawn_on_collide"), &FxCollider::is_spawn_on_collide);
	ClassDB::bind_method(D_METHOD("set_rest", "rest"), &FxCollider::set_rest);
	ClassDB::bind_method(D_METHOD("is_rest"), &FxCollider::is_rest);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shape", PROPERTY_HINT_ENUM, "Plane,Sphere"), "set_shape", "get_shape");
	ADD_PROPERTY(PropertyInfo(Variant::TRANSFORM3D, "transform"), "set_transform", "get_transform");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "plane_size", PROPERTY_HINT_NONE, "suffix:m"), "set_plane_size", "get_plane_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "radius", PROPERTY_HINT_RANGE, "0,1000,0.001,or_greater,suffix:m"), "set_radius", "get_radius");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "bounce", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_bounce", "get_bounce");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "friction", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_friction", "get_friction");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "die_on_collide"), "set_die_on_collide", "is_die_on_collide");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "spawn_on_collide"), "set_spawn_on_collide", "is_spawn_on_collide");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "rest"), "set_rest", "is_rest");

	BIND_ENUM_CONSTANT(SHAPE_PLANE);
	BIND_ENUM_CONSTANT(SHAPE_SPHERE);
}

float FxSpawnRule::get_tail(float p_parent_life) const {
	if (!enabled) {
		return 0.0f;
	}
	float child_life = lifetime > 0.0f ? lifetime * (1.0f + lifetime_random) : p_parent_life;
	return float(generations) * child_life;
}

void FxSpawnRule::set_enabled(bool p_enabled) {
	enabled = p_enabled;
	emit_changed();
}

void FxSpawnRule::set_spawn_on_death(bool p_spawn) {
	spawn_on_death = p_spawn;
	emit_changed();
}

void FxSpawnRule::set_generations(int p_generations) {
	generations = CLAMP(p_generations, 0, 65535);
	emit_changed();
}

void FxSpawnRule::set_chance(float p_chance) {
	chance = CLAMP(p_chance, 0.0f, 1.0f);
	emit_changed();
}

void FxSpawnRule::set_count_min(int p_count) {
	count_min = CLAMP(p_count, 0, int(GardenFx::MAX_CHILDREN_PER_EVENT));
	emit_changed();
}

void FxSpawnRule::set_count_max(int p_count) {
	count_max = CLAMP(p_count, 0, int(GardenFx::MAX_CHILDREN_PER_EVENT));
	emit_changed();
}

void FxSpawnRule::set_inherit_velocity(float p_scale) {
	inherit_velocity = p_scale;
	emit_changed();
}

void FxSpawnRule::set_speed_random(float p_random) {
	speed_random = MAX(p_random, 0.0f);
	emit_changed();
}

void FxSpawnRule::set_direction_random(float p_degrees) {
	direction_random = CLAMP(p_degrees, 0.0f, 180.0f);
	emit_changed();
}

void FxSpawnRule::set_lifetime(float p_seconds) {
	lifetime = MAX(p_seconds, 0.0f);
	emit_changed();
}

void FxSpawnRule::set_lifetime_random(float p_random) {
	lifetime_random = CLAMP(p_random, 0.0f, 1.0f);
	emit_changed();
}

void FxSpawnRule::set_size_scale(float p_scale) {
	size_scale = MAX(p_scale, 0.0f);
	emit_changed();
}

void FxSpawnRule::set_capacity(int p_capacity) {
	capacity = CLAMP(p_capacity, 1, 65536);
	emit_changed();
}

void FxSpawnRule::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &FxSpawnRule::set_enabled);
	ClassDB::bind_method(D_METHOD("is_enabled"), &FxSpawnRule::is_enabled);
	ClassDB::bind_method(D_METHOD("set_spawn_on_death", "spawn"), &FxSpawnRule::set_spawn_on_death);
	ClassDB::bind_method(D_METHOD("is_spawn_on_death"), &FxSpawnRule::is_spawn_on_death);
	ClassDB::bind_method(D_METHOD("set_generations", "generations"), &FxSpawnRule::set_generations);
	ClassDB::bind_method(D_METHOD("get_generations"), &FxSpawnRule::get_generations);
	ClassDB::bind_method(D_METHOD("set_chance", "chance"), &FxSpawnRule::set_chance);
	ClassDB::bind_method(D_METHOD("get_chance"), &FxSpawnRule::get_chance);
	ClassDB::bind_method(D_METHOD("set_count_min", "count"), &FxSpawnRule::set_count_min);
	ClassDB::bind_method(D_METHOD("get_count_min"), &FxSpawnRule::get_count_min);
	ClassDB::bind_method(D_METHOD("set_count_max", "count"), &FxSpawnRule::set_count_max);
	ClassDB::bind_method(D_METHOD("get_count_max"), &FxSpawnRule::get_count_max);
	ClassDB::bind_method(D_METHOD("set_inherit_velocity", "scale"), &FxSpawnRule::set_inherit_velocity);
	ClassDB::bind_method(D_METHOD("get_inherit_velocity"), &FxSpawnRule::get_inherit_velocity);
	ClassDB::bind_method(D_METHOD("set_speed_random", "random"), &FxSpawnRule::set_speed_random);
	ClassDB::bind_method(D_METHOD("get_speed_random"), &FxSpawnRule::get_speed_random);
	ClassDB::bind_method(D_METHOD("set_direction_random", "degrees"), &FxSpawnRule::set_direction_random);
	ClassDB::bind_method(D_METHOD("get_direction_random"), &FxSpawnRule::get_direction_random);
	ClassDB::bind_method(D_METHOD("set_lifetime", "seconds"), &FxSpawnRule::set_lifetime);
	ClassDB::bind_method(D_METHOD("get_lifetime"), &FxSpawnRule::get_lifetime);
	ClassDB::bind_method(D_METHOD("set_lifetime_random", "random"), &FxSpawnRule::set_lifetime_random);
	ClassDB::bind_method(D_METHOD("get_lifetime_random"), &FxSpawnRule::get_lifetime_random);
	ClassDB::bind_method(D_METHOD("set_size_scale", "scale"), &FxSpawnRule::set_size_scale);
	ClassDB::bind_method(D_METHOD("get_size_scale"), &FxSpawnRule::get_size_scale);
	ClassDB::bind_method(D_METHOD("set_capacity", "capacity"), &FxSpawnRule::set_capacity);
	ClassDB::bind_method(D_METHOD("get_capacity"), &FxSpawnRule::get_capacity);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "spawn_on_death"), "set_spawn_on_death", "is_spawn_on_death");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "generations", PROPERTY_HINT_RANGE, "0,16,1,or_greater"), "set_generations", "get_generations");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "chance", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_chance", "get_chance");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "count_min", PROPERTY_HINT_RANGE, "0,64,1"), "set_count_min", "get_count_min");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "count_max", PROPERTY_HINT_RANGE, "0,64,1"), "set_count_max", "get_count_max");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "inherit_velocity", PROPERTY_HINT_RANGE, "-2,2,0.001,or_less,or_greater"), "set_inherit_velocity", "get_inherit_velocity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_random", PROPERTY_HINT_RANGE, "0,1,0.001,or_greater"), "set_speed_random", "get_speed_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "direction_random", PROPERTY_HINT_RANGE, U"0,180,0.01,degrees"), "set_direction_random", "get_direction_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lifetime", PROPERTY_HINT_RANGE, "0,600,0.001,or_greater,suffix:s"), "set_lifetime", "get_lifetime");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "lifetime_random", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_lifetime_random", "get_lifetime_random");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "size_scale", PROPERTY_HINT_RANGE, "0,4,0.001,or_greater"), "set_size_scale", "get_size_scale");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "capacity", PROPERTY_HINT_RANGE, "1,65536,1"), "set_capacity", "get_capacity");
}
