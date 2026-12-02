/**************************************************************************/
/*  fx_track.h                                                            */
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
#include "core/math/vector3.h"
#include "core/variant/typed_array.h"
#include "scene/resources/curve.h"

namespace GardenFx {

static constexpr uint32_t MAX_FORCES = 8;

struct EmitterDynamic {
	float spawn_rate = 0.0f;
	bool active = true;
	float speed = 0.0f;
	float speed_random = 0.0f;
	float lifetime = 1.0f;
	float lifetime_random = 0.0f;
	float size = 0.0f;
	float size_random = 0.0f;
	float declination = 0.0f;
	float declination_random = 0.0f;
	float planar_angle = 0.0f;
	float planar_angle_random = 0.0f;
	float rotation = 0.0f;
	float rotation_random = 0.0f;
	float angular_speed = 0.0f;
	float angular_speed_random = 0.0f;
	Vector3 gravity;
	float drag = 0.0f;
	float radial_accel = 0.0f;
	float turbulence_strength = 0.0f;
	bool gravity_active = true;
	bool drag_active = true;
	bool radial_active = true;
	bool turbulence_active = true;
	bool spin_active = true;
	float force_strength[MAX_FORCES] = {};
	bool force_inactive[MAX_FORCES] = {};
};

} // namespace GardenFx

class FxTrack : public Resource {
	GDCLASS(FxTrack, Resource);

public:
	enum Target {
		TARGET_SPAWN_RATE,
		TARGET_EMITTER_ACTIVE,
		TARGET_SPEED,
		TARGET_SPEED_RANDOM,
		TARGET_LIFETIME,
		TARGET_LIFETIME_RANDOM,
		TARGET_SIZE,
		TARGET_SIZE_RANDOM,
		TARGET_DECLINATION,
		TARGET_DECLINATION_RANDOM,
		TARGET_PLANAR_ANGLE,
		TARGET_PLANAR_ANGLE_RANDOM,
		TARGET_ROTATION,
		TARGET_ROTATION_RANDOM,
		TARGET_ANGULAR_SPEED,
		TARGET_ANGULAR_SPEED_RANDOM,
		TARGET_GRAVITY_STRENGTH,
		TARGET_GRAVITY_ACTIVE,
		TARGET_DRAG,
		TARGET_DRAG_ACTIVE,
		TARGET_RADIAL_ACCEL,
		TARGET_RADIAL_ACTIVE,
		TARGET_TURBULENCE_STRENGTH,
		TARGET_TURBULENCE_ACTIVE,
		TARGET_SPIN_ACTIVE,
		TARGET_FORCE_STRENGTH,
		TARGET_FORCE_ACTIVE,
	};

	enum Blend {
		BLEND_REPLACE,
		BLEND_MULTIPLY,
	};

	enum Cycle {
		CYCLE_LOOP,
		CYCLE_REVERSE,
		CYCLE_CLAMP,
	};

private:
	bool enabled = true;
	Target target = TARGET_SPAWN_RATE;
	Ref<Curve> curve;
	float value_scale = 1.0f;
	Blend blend = BLEND_REPLACE;
	Cycle cycle = CYCLE_LOOP;
	float frequency = 1.0f;
	float phase = 0.0f;
	float start_time = 0.0f;
	float stop_time = 0.0f;
	int force_index = 0;

protected:
	static void _bind_methods();

public:
	static bool is_flag_target(Target p_target);
	static void apply_tracks(const TypedArray<FxTrack> &p_tracks, double p_time, GardenFx::EmitterDynamic &r_dynamic);

	double get_track_time(double p_time) const;
	float sample(double p_time) const;
	void apply(double p_time, GardenFx::EmitterDynamic &r_dynamic) const;

	void set_enabled(bool p_enabled);
	bool is_enabled() const { return enabled; }
	void set_target(Target p_target);
	Target get_target() const { return target; }
	void set_curve(const Ref<Curve> &p_curve);
	Ref<Curve> get_curve() const { return curve; }
	void set_value_scale(float p_scale);
	float get_value_scale() const { return value_scale; }
	void set_blend(Blend p_blend);
	Blend get_blend() const { return blend; }
	void set_cycle(Cycle p_cycle);
	Cycle get_cycle() const { return cycle; }
	void set_frequency(float p_frequency);
	float get_frequency() const { return frequency; }
	void set_phase(float p_phase);
	float get_phase() const { return phase; }
	void set_start_time(float p_time);
	float get_start_time() const { return start_time; }
	void set_stop_time(float p_time);
	float get_stop_time() const { return stop_time; }
	void set_force_index(int p_index);
	int get_force_index() const { return force_index; }
};

VARIANT_ENUM_CAST(FxTrack::Target);
VARIANT_ENUM_CAST(FxTrack::Blend);
VARIANT_ENUM_CAST(FxTrack::Cycle);
