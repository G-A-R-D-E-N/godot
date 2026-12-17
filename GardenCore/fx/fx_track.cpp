/**************************************************************************/
/*  fx_track.cpp                                                          */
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

#include "fx_track.h"

#include "core/object/class_db.h"

bool FxTrack::is_flag_target(Target p_target) {
	switch (p_target) {
		case TARGET_EMITTER_ACTIVE:
		case TARGET_GRAVITY_ACTIVE:
		case TARGET_DRAG_ACTIVE:
		case TARGET_RADIAL_ACTIVE:
		case TARGET_TURBULENCE_ACTIVE:
		case TARGET_SPIN_ACTIVE:
		case TARGET_FORCE_ACTIVE:
			return true;
		default:
			return false;
	}
}

void FxTrack::apply_tracks(const TypedArray<FxTrack> &p_tracks, double p_time, GardenFx::EmitterDynamic &r_dynamic) {
	for (int i = 0; i < p_tracks.size(); i++) {
		Ref<FxTrack> track = p_tracks[i];
		if (track.is_valid()) {
			track->apply(p_time, r_dynamic);
		}
	}
}

double FxTrack::get_track_time(double p_time) const {
	double t = p_time * double(frequency) + double(phase);
	double lo = double(start_time);
	double hi = double(stop_time);
	if (hi <= lo && curve.is_valid()) {
		hi = double(curve->get_max_domain());
	}
	double span = hi - lo;
	if (span <= 0.0) {
		return lo;
	}
	switch (cycle) {
		case CYCLE_LOOP: {
			double m = Math::fmod(t - lo, span);
			return lo + (m < 0.0 ? m + span : m);
		}
		case CYCLE_REVERSE: {
			double m = Math::fmod(t - lo, 2.0 * span);
			m = m < 0.0 ? m + 2.0 * span : m;
			return lo + (m <= span ? m : 2.0 * span - m);
		}
		default:
			return CLAMP(t, lo, hi);
	}
}

float FxTrack::sample(double p_time) const {
	if (curve.is_null() || curve->get_point_count() == 0) {
		return value_scale;
	}
	real_t x = real_t(get_track_time(p_time));
	if (is_flag_target(target)) {
		real_t y = curve->get_point_position(0).y;
		for (int i = 1; i < curve->get_point_count(); i++) {
			Vector2 p = curve->get_point_position(i);
			if (p.x > x) {
				break;
			}
			y = p.y;
		}
		return float(y) * value_scale;
	}
	return float(curve->sample(x)) * value_scale;
}

void FxTrack::apply(double p_time, GardenFx::EmitterDynamic &r_dynamic) const {
	if (!enabled) {
		return;
	}
	float v = sample(p_time);
	bool multiply = blend == BLEND_MULTIPLY;
	auto value = [v, multiply](float &r_value) { r_value = multiply ? r_value * v : v; };
	auto flag = [v, multiply](bool &r_flag) { r_flag = multiply ? (r_flag && v >= 0.5f) : v >= 0.5f; };
	switch (target) {
		case TARGET_SPAWN_RATE:
			value(r_dynamic.spawn_rate);
			break;
		case TARGET_EMITTER_ACTIVE:
			flag(r_dynamic.active);
			break;
		case TARGET_SPEED:
			value(r_dynamic.speed);
			break;
		case TARGET_SPEED_RANDOM:
			value(r_dynamic.speed_random);
			break;
		case TARGET_LIFETIME:
			value(r_dynamic.lifetime);
			break;
		case TARGET_LIFETIME_RANDOM:
			value(r_dynamic.lifetime_random);
			break;
		case TARGET_SIZE:
			value(r_dynamic.size);
			break;
		case TARGET_SIZE_RANDOM:
			value(r_dynamic.size_random);
			break;
		case TARGET_DECLINATION:
			value(r_dynamic.declination);
			break;
		case TARGET_DECLINATION_RANDOM:
			value(r_dynamic.declination_random);
			break;
		case TARGET_PLANAR_ANGLE:
			value(r_dynamic.planar_angle);
			break;
		case TARGET_PLANAR_ANGLE_RANDOM:
			value(r_dynamic.planar_angle_random);
			break;
		case TARGET_ROTATION:
			value(r_dynamic.rotation);
			break;
		case TARGET_ROTATION_RANDOM:
			value(r_dynamic.rotation_random);
			break;
		case TARGET_ANGULAR_SPEED:
			value(r_dynamic.angular_speed);
			break;
		case TARGET_ANGULAR_SPEED_RANDOM:
			value(r_dynamic.angular_speed_random);
			break;
		case TARGET_GRAVITY_STRENGTH:
			if (multiply) {
				r_dynamic.gravity *= real_t(v);
			} else {
				Vector3 dir = r_dynamic.gravity.length_squared() > 1.0e-12 ? r_dynamic.gravity.normalized() : Vector3(0, -1, 0);
				r_dynamic.gravity = dir * real_t(v);
			}
			break;
		case TARGET_GRAVITY_ACTIVE:
			flag(r_dynamic.gravity_active);
			break;
		case TARGET_DRAG:
			value(r_dynamic.drag);
			break;
		case TARGET_DRAG_ACTIVE:
			flag(r_dynamic.drag_active);
			break;
		case TARGET_RADIAL_ACCEL:
			value(r_dynamic.radial_accel);
			break;
		case TARGET_RADIAL_ACTIVE:
			flag(r_dynamic.radial_active);
			break;
		case TARGET_TURBULENCE_STRENGTH:
			value(r_dynamic.turbulence_strength);
			break;
		case TARGET_TURBULENCE_ACTIVE:
			flag(r_dynamic.turbulence_active);
			break;
		case TARGET_SPIN_ACTIVE:
			flag(r_dynamic.spin_active);
			break;
		case TARGET_FORCE_STRENGTH:
			value(r_dynamic.force_strength[force_index]);
			break;
		case TARGET_FORCE_ACTIVE: {
			bool on = !r_dynamic.force_inactive[force_index];
			flag(on);
			r_dynamic.force_inactive[force_index] = !on;
		} break;
	}
}

void FxTrack::set_enabled(bool p_enabled) {
	enabled = p_enabled;
	emit_changed();
}

void FxTrack::set_target(Target p_target) {
	target = p_target;
	emit_changed();
}

void FxTrack::set_curve(const Ref<Curve> &p_curve) {
	curve = p_curve;
	emit_changed();
}

void FxTrack::set_value_scale(float p_scale) {
	value_scale = p_scale;
	emit_changed();
}

void FxTrack::set_blend(Blend p_blend) {
	blend = p_blend;
	emit_changed();
}

void FxTrack::set_cycle(Cycle p_cycle) {
	cycle = p_cycle;
	emit_changed();
}

void FxTrack::set_frequency(float p_frequency) {
	frequency = MAX(p_frequency, 0.0f);
	emit_changed();
}

void FxTrack::set_phase(float p_phase) {
	phase = p_phase;
	emit_changed();
}

void FxTrack::set_start_time(float p_time) {
	start_time = MAX(p_time, 0.0f);
	emit_changed();
}

void FxTrack::set_stop_time(float p_time) {
	stop_time = MAX(p_time, 0.0f);
	emit_changed();
}

void FxTrack::set_force_index(int p_index) {
	force_index = CLAMP(p_index, 0, int(GardenFx::MAX_FORCES) - 1);
	emit_changed();
}

void FxTrack::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &FxTrack::set_enabled);
	ClassDB::bind_method(D_METHOD("is_enabled"), &FxTrack::is_enabled);
	ClassDB::bind_method(D_METHOD("set_target", "target"), &FxTrack::set_target);
	ClassDB::bind_method(D_METHOD("get_target"), &FxTrack::get_target);
	ClassDB::bind_method(D_METHOD("set_curve", "curve"), &FxTrack::set_curve);
	ClassDB::bind_method(D_METHOD("get_curve"), &FxTrack::get_curve);
	ClassDB::bind_method(D_METHOD("set_value_scale", "scale"), &FxTrack::set_value_scale);
	ClassDB::bind_method(D_METHOD("get_value_scale"), &FxTrack::get_value_scale);
	ClassDB::bind_method(D_METHOD("set_blend", "blend"), &FxTrack::set_blend);
	ClassDB::bind_method(D_METHOD("get_blend"), &FxTrack::get_blend);
	ClassDB::bind_method(D_METHOD("set_cycle", "cycle"), &FxTrack::set_cycle);
	ClassDB::bind_method(D_METHOD("get_cycle"), &FxTrack::get_cycle);
	ClassDB::bind_method(D_METHOD("set_frequency", "frequency"), &FxTrack::set_frequency);
	ClassDB::bind_method(D_METHOD("get_frequency"), &FxTrack::get_frequency);
	ClassDB::bind_method(D_METHOD("set_phase", "phase"), &FxTrack::set_phase);
	ClassDB::bind_method(D_METHOD("get_phase"), &FxTrack::get_phase);
	ClassDB::bind_method(D_METHOD("set_start_time", "seconds"), &FxTrack::set_start_time);
	ClassDB::bind_method(D_METHOD("get_start_time"), &FxTrack::get_start_time);
	ClassDB::bind_method(D_METHOD("set_stop_time", "seconds"), &FxTrack::set_stop_time);
	ClassDB::bind_method(D_METHOD("get_stop_time"), &FxTrack::get_stop_time);
	ClassDB::bind_method(D_METHOD("set_force_index", "index"), &FxTrack::set_force_index);
	ClassDB::bind_method(D_METHOD("get_force_index"), &FxTrack::get_force_index);
	ClassDB::bind_method(D_METHOD("get_track_time", "emitter_time"), &FxTrack::get_track_time);
	ClassDB::bind_method(D_METHOD("sample", "emitter_time"), &FxTrack::sample);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "target", PROPERTY_HINT_ENUM, "Spawn Rate,Emitter Active,Speed,Speed Random,Lifetime,Lifetime Random,Size,Size Random,Declination,Declination Random,Planar Angle,Planar Angle Random,Rotation,Rotation Random,Angular Speed,Angular Speed Random,Gravity Strength,Gravity Active,Drag,Drag Active,Radial Accel,Radial Active,Turbulence Strength,Turbulence Active,Spin Active,Force Strength,Force Active"), "set_target", "get_target");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "force_index", PROPERTY_HINT_RANGE, "0,7,1"), "set_force_index", "get_force_index");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "curve", PROPERTY_HINT_RESOURCE_TYPE, "Curve"), "set_curve", "get_curve");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "value_scale", PROPERTY_HINT_RANGE, "-10000,10000,0.001,or_less,or_greater"), "set_value_scale", "get_value_scale");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "blend", PROPERTY_HINT_ENUM, "Replace,Multiply"), "set_blend", "get_blend");
	ADD_GROUP("Time", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "cycle", PROPERTY_HINT_ENUM, "Loop,Reverse,Clamp"), "set_cycle", "get_cycle");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "frequency", PROPERTY_HINT_RANGE, "0,16,0.001,or_greater"), "set_frequency", "get_frequency");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "phase", PROPERTY_HINT_RANGE, "-600,600,0.001,or_less,or_greater,suffix:s"), "set_phase", "get_phase");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "start_time", PROPERTY_HINT_RANGE, "0,600,0.001,or_greater,suffix:s"), "set_start_time", "get_start_time");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "stop_time", PROPERTY_HINT_RANGE, "0,600,0.001,or_greater,suffix:s"), "set_stop_time", "get_stop_time");

	BIND_ENUM_CONSTANT(TARGET_SPAWN_RATE);
	BIND_ENUM_CONSTANT(TARGET_EMITTER_ACTIVE);
	BIND_ENUM_CONSTANT(TARGET_SPEED);
	BIND_ENUM_CONSTANT(TARGET_SPEED_RANDOM);
	BIND_ENUM_CONSTANT(TARGET_LIFETIME);
	BIND_ENUM_CONSTANT(TARGET_LIFETIME_RANDOM);
	BIND_ENUM_CONSTANT(TARGET_SIZE);
	BIND_ENUM_CONSTANT(TARGET_SIZE_RANDOM);
	BIND_ENUM_CONSTANT(TARGET_DECLINATION);
	BIND_ENUM_CONSTANT(TARGET_DECLINATION_RANDOM);
	BIND_ENUM_CONSTANT(TARGET_PLANAR_ANGLE);
	BIND_ENUM_CONSTANT(TARGET_PLANAR_ANGLE_RANDOM);
	BIND_ENUM_CONSTANT(TARGET_ROTATION);
	BIND_ENUM_CONSTANT(TARGET_ROTATION_RANDOM);
	BIND_ENUM_CONSTANT(TARGET_ANGULAR_SPEED);
	BIND_ENUM_CONSTANT(TARGET_ANGULAR_SPEED_RANDOM);
	BIND_ENUM_CONSTANT(TARGET_GRAVITY_STRENGTH);
	BIND_ENUM_CONSTANT(TARGET_GRAVITY_ACTIVE);
	BIND_ENUM_CONSTANT(TARGET_DRAG);
	BIND_ENUM_CONSTANT(TARGET_DRAG_ACTIVE);
	BIND_ENUM_CONSTANT(TARGET_RADIAL_ACCEL);
	BIND_ENUM_CONSTANT(TARGET_RADIAL_ACTIVE);
	BIND_ENUM_CONSTANT(TARGET_TURBULENCE_STRENGTH);
	BIND_ENUM_CONSTANT(TARGET_TURBULENCE_ACTIVE);
	BIND_ENUM_CONSTANT(TARGET_SPIN_ACTIVE);
	BIND_ENUM_CONSTANT(TARGET_FORCE_STRENGTH);
	BIND_ENUM_CONSTANT(TARGET_FORCE_ACTIVE);
	BIND_ENUM_CONSTANT(BLEND_REPLACE);
	BIND_ENUM_CONSTANT(BLEND_MULTIPLY);
	BIND_ENUM_CONSTANT(CYCLE_LOOP);
	BIND_ENUM_CONSTANT(CYCLE_REVERSE);
	BIND_ENUM_CONSTANT(CYCLE_CLAMP);
}
