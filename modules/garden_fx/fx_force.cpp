/**************************************************************************/
/*  fx_force.cpp                                                          */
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

#include "fx_force.h"

#include "core/object/class_db.h"

void FxForce::fill_gpu(GardenFx::ForceGPU &r_force) const {
	r_force.center_type[0] = float(center.x);
	r_force.center_type[1] = float(center.y);
	r_force.center_type[2] = float(center.z);
	uint32_t flags = world_axis ? uint32_t(GardenFx::FORCE_FLAG_WORLD_AXIS) : 0u;
	r_force.center_type[3] = GardenFx::bits_to_float(uint32_t(type) | (uint32_t(symmetry) << 4) | (uint32_t(decay) << 8) | (flags << 12));
	Vector3 a = axis.length_squared() > 1.0e-12 ? axis.normalized() : Vector3();
	r_force.axis_decay[0] = float(a.x);
	r_force.axis_decay[1] = float(a.y);
	r_force.axis_decay[2] = float(a.z);
	r_force.axis_decay[3] = decay_rate;
	r_force.shape[0] = range;
	r_force.shape[1] = range_falloff;
	r_force.shape[2] = turbulence_scale;
	r_force.shape[3] = turbulence_speed;
	if (type == TYPE_AIR_VORTEX) {
		float per_strength = Math::abs(strength) > 1.0e-6f ? 1.0f / Math::abs(strength) : 1.0f;
		r_force.axis_decay[3] = column_height;
		r_force.shape[2] = inflow_speed * per_strength;
		r_force.shape[3] = updraft_speed * per_strength;
	}
}

void FxForce::set_enabled(bool p_enabled) {
	enabled = p_enabled;
	emit_changed();
}

void FxForce::set_type(Type p_type) {
	type = p_type;
	emit_changed();
}

void FxForce::set_strength(float p_strength) {
	strength = p_strength;
	emit_changed();
}

void FxForce::set_center(const Vector3 &p_center) {
	center = p_center;
	emit_changed();
}

void FxForce::set_axis(const Vector3 &p_axis) {
	axis = p_axis;
	emit_changed();
}

void FxForce::set_world_axis(bool p_world) {
	world_axis = p_world;
	emit_changed();
}

void FxForce::set_symmetry(Symmetry p_symmetry) {
	symmetry = p_symmetry;
	emit_changed();
}

void FxForce::set_decay(Decay p_decay) {
	decay = p_decay;
	emit_changed();
}

void FxForce::set_decay_rate(float p_rate) {
	decay_rate = MAX(p_rate, 0.0f);
	emit_changed();
}

void FxForce::set_range(float p_range) {
	range = MAX(p_range, 0.0f);
	emit_changed();
}

void FxForce::set_range_falloff(float p_width) {
	range_falloff = MAX(p_width, 0.0f);
	emit_changed();
}

void FxForce::set_turbulence_scale(float p_scale) {
	turbulence_scale = MAX(p_scale, 0.001f);
	emit_changed();
}

void FxForce::set_turbulence_speed(float p_speed) {
	turbulence_speed = p_speed;
	emit_changed();
}

void FxForce::set_inflow_speed(float p_speed) {
	inflow_speed = p_speed;
	emit_changed();
}

void FxForce::set_updraft_speed(float p_speed) {
	updraft_speed = p_speed;
	emit_changed();
}

void FxForce::set_column_height(float p_height) {
	column_height = MAX(p_height, 0.01f);
	emit_changed();
}

void FxForce::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &FxForce::set_enabled);
	ClassDB::bind_method(D_METHOD("is_enabled"), &FxForce::is_enabled);
	ClassDB::bind_method(D_METHOD("set_type", "type"), &FxForce::set_type);
	ClassDB::bind_method(D_METHOD("get_type"), &FxForce::get_type);
	ClassDB::bind_method(D_METHOD("set_strength", "strength"), &FxForce::set_strength);
	ClassDB::bind_method(D_METHOD("get_strength"), &FxForce::get_strength);
	ClassDB::bind_method(D_METHOD("set_center", "center"), &FxForce::set_center);
	ClassDB::bind_method(D_METHOD("get_center"), &FxForce::get_center);
	ClassDB::bind_method(D_METHOD("set_axis", "axis"), &FxForce::set_axis);
	ClassDB::bind_method(D_METHOD("get_axis"), &FxForce::get_axis);
	ClassDB::bind_method(D_METHOD("set_world_axis", "world"), &FxForce::set_world_axis);
	ClassDB::bind_method(D_METHOD("is_world_axis"), &FxForce::is_world_axis);
	ClassDB::bind_method(D_METHOD("set_symmetry", "symmetry"), &FxForce::set_symmetry);
	ClassDB::bind_method(D_METHOD("get_symmetry"), &FxForce::get_symmetry);
	ClassDB::bind_method(D_METHOD("set_decay", "decay"), &FxForce::set_decay);
	ClassDB::bind_method(D_METHOD("get_decay"), &FxForce::get_decay);
	ClassDB::bind_method(D_METHOD("set_decay_rate", "rate"), &FxForce::set_decay_rate);
	ClassDB::bind_method(D_METHOD("get_decay_rate"), &FxForce::get_decay_rate);
	ClassDB::bind_method(D_METHOD("set_range", "range"), &FxForce::set_range);
	ClassDB::bind_method(D_METHOD("get_range"), &FxForce::get_range);
	ClassDB::bind_method(D_METHOD("set_range_falloff", "width"), &FxForce::set_range_falloff);
	ClassDB::bind_method(D_METHOD("get_range_falloff"), &FxForce::get_range_falloff);
	ClassDB::bind_method(D_METHOD("set_turbulence_scale", "scale"), &FxForce::set_turbulence_scale);
	ClassDB::bind_method(D_METHOD("get_turbulence_scale"), &FxForce::get_turbulence_scale);
	ClassDB::bind_method(D_METHOD("set_turbulence_speed", "speed"), &FxForce::set_turbulence_speed);
	ClassDB::bind_method(D_METHOD("get_turbulence_speed"), &FxForce::get_turbulence_speed);
	ClassDB::bind_method(D_METHOD("set_inflow_speed", "speed"), &FxForce::set_inflow_speed);
	ClassDB::bind_method(D_METHOD("get_inflow_speed"), &FxForce::get_inflow_speed);
	ClassDB::bind_method(D_METHOD("set_updraft_speed", "speed"), &FxForce::set_updraft_speed);
	ClassDB::bind_method(D_METHOD("get_updraft_speed"), &FxForce::get_updraft_speed);
	ClassDB::bind_method(D_METHOD("set_column_height", "height"), &FxForce::set_column_height);
	ClassDB::bind_method(D_METHOD("get_column_height"), &FxForce::get_column_height);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "type", PROPERTY_HINT_ENUM, "Directional,Radial,Vortex,Drag,Turbulence,Air Vortex"), "set_type", "get_type");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "strength", PROPERTY_HINT_RANGE, "-1000,1000,0.001,or_less,or_greater"), "set_strength", "get_strength");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "center", PROPERTY_HINT_NONE, "suffix:m"), "set_center", "get_center");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "axis"), "set_axis", "get_axis");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "world_axis"), "set_world_axis", "is_world_axis");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "symmetry", PROPERTY_HINT_ENUM, "Spherical,Cylindrical,Planar"), "set_symmetry", "get_symmetry");
	ADD_GROUP("Falloff", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "decay", PROPERTY_HINT_ENUM, "None,Linear,Exponential"), "set_decay", "get_decay");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "decay_rate", PROPERTY_HINT_RANGE, "0,100,0.0001,or_greater,suffix:1/m"), "set_decay_rate", "get_decay_rate");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "range", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_range", "get_range");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "range_falloff", PROPERTY_HINT_RANGE, "0,10000,0.01,or_greater,suffix:m"), "set_range_falloff", "get_range_falloff");
	ADD_GROUP("Turbulence", "turbulence_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "turbulence_scale", PROPERTY_HINT_RANGE, "0.001,20,0.001,or_greater,suffix:1/m"), "set_turbulence_scale", "get_turbulence_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "turbulence_speed", PROPERTY_HINT_RANGE, "-10,10,0.001,or_less,or_greater,suffix:1/s"), "set_turbulence_speed", "get_turbulence_speed");
	ADD_GROUP("Air Vortex", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "inflow_speed", PROPERTY_HINT_RANGE, "-50,50,0.01,or_less,or_greater,suffix:m/s"), "set_inflow_speed", "get_inflow_speed");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "updraft_speed", PROPERTY_HINT_RANGE, "-50,50,0.01,or_less,or_greater,suffix:m/s"), "set_updraft_speed", "get_updraft_speed");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "column_height", PROPERTY_HINT_RANGE, "0.01,100,0.01,or_greater,suffix:m"), "set_column_height", "get_column_height");

	BIND_ENUM_CONSTANT(TYPE_DIRECTIONAL);
	BIND_ENUM_CONSTANT(TYPE_RADIAL);
	BIND_ENUM_CONSTANT(TYPE_VORTEX);
	BIND_ENUM_CONSTANT(TYPE_DRAG);
	BIND_ENUM_CONSTANT(TYPE_TURBULENCE);
	BIND_ENUM_CONSTANT(TYPE_AIR_VORTEX);
	BIND_ENUM_CONSTANT(SYMMETRY_SPHERICAL);
	BIND_ENUM_CONSTANT(SYMMETRY_CYLINDRICAL);
	BIND_ENUM_CONSTANT(SYMMETRY_PLANAR);
	BIND_ENUM_CONSTANT(DECAY_NONE);
	BIND_ENUM_CONSTANT(DECAY_LINEAR);
	BIND_ENUM_CONSTANT(DECAY_EXPONENTIAL);
}
