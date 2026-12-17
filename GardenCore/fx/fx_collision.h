/**************************************************************************/
/*  fx_collision.h                                                        */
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

#include "core/io/resource.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"

namespace GardenFx {

static constexpr uint32_t MAX_COLLIDERS = 4;
static constexpr uint32_t MAX_CHILDREN_PER_EVENT = 64;

enum ColliderFlags : uint32_t {
	COLLIDER_DIE = 16,
	COLLIDER_SPAWN = 32,
	COLLIDER_REST = 64,
};

enum SpawnFlags : uint32_t {
	SPAWN_ON_DEATH = 1,
};

struct SpawnRecordGPU {
	float position_generation[4];
	float velocity[4];
};
static_assert(sizeof(SpawnRecordGPU) == 32, "SpawnRecordGPU must match SpawnRecord in fx_sim.glsl");

} // namespace GardenFx

class FxCollider : public Resource {
	GDCLASS(FxCollider, Resource);

public:
	enum Shape {
		SHAPE_PLANE,
		SHAPE_SPHERE,
	};

private:
	bool enabled = true;
	Shape shape = SHAPE_PLANE;
	Transform3D transform;
	Vector2 plane_size;
	float radius = 1.0f;
	float bounce = 0.3f;
	float friction = 0.0f;
	bool die_on_collide = false;
	bool spawn_on_collide = false;
	bool rest = false;

protected:
	static void _bind_methods();

public:
	void fill_response(float *r_response) const;
	void fill_frame(const Transform3D &p_sim_from_system, float *r_rows) const;

	void set_enabled(bool p_enabled);
	bool is_enabled() const { return enabled; }
	void set_shape(Shape p_shape);
	Shape get_shape() const { return shape; }
	void set_transform(const Transform3D &p_transform);
	Transform3D get_transform() const { return transform; }
	void set_plane_size(const Vector2 &p_size);
	Vector2 get_plane_size() const { return plane_size; }
	void set_radius(float p_radius);
	float get_radius() const { return radius; }
	void set_bounce(float p_bounce);
	float get_bounce() const { return bounce; }
	void set_friction(float p_friction);
	float get_friction() const { return friction; }
	void set_die_on_collide(bool p_die);
	bool is_die_on_collide() const { return die_on_collide; }
	void set_spawn_on_collide(bool p_spawn);
	bool is_spawn_on_collide() const { return spawn_on_collide; }
	void set_rest(bool p_rest);
	bool is_rest() const { return rest; }
};

class FxSpawnRule : public Resource {
	GDCLASS(FxSpawnRule, Resource);

	bool enabled = true;
	bool spawn_on_death = false;
	int generations = 1;
	float chance = 1.0f;
	int count_min = 1;
	int count_max = 1;
	float inherit_velocity = 1.0f;
	float speed_random = 0.0f;
	float direction_random = 0.0f;
	float lifetime = 0.0f;
	float lifetime_random = 0.0f;
	float size_scale = 1.0f;
	int capacity = 256;

protected:
	static void _bind_methods();

public:
	float get_tail(float p_parent_life) const;

	void set_enabled(bool p_enabled);
	bool is_enabled() const { return enabled; }
	void set_spawn_on_death(bool p_spawn);
	bool is_spawn_on_death() const { return spawn_on_death; }
	void set_generations(int p_generations);
	int get_generations() const { return generations; }
	void set_chance(float p_chance);
	float get_chance() const { return chance; }
	void set_count_min(int p_count);
	int get_count_min() const { return count_min; }
	void set_count_max(int p_count);
	int get_count_max() const { return count_max; }
	void set_inherit_velocity(float p_scale);
	float get_inherit_velocity() const { return inherit_velocity; }
	void set_speed_random(float p_random);
	float get_speed_random() const { return speed_random; }
	void set_direction_random(float p_degrees);
	float get_direction_random() const { return direction_random; }
	void set_lifetime(float p_seconds);
	float get_lifetime() const { return lifetime; }
	void set_lifetime_random(float p_random);
	float get_lifetime_random() const { return lifetime_random; }
	void set_size_scale(float p_scale);
	float get_size_scale() const { return size_scale; }
	void set_capacity(int p_capacity);
	int get_capacity() const { return capacity; }
};

VARIANT_ENUM_CAST(FxCollider::Shape);
