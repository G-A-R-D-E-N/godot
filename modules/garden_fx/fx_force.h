/**************************************************************************/
/*  fx_force.h                                                            */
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

namespace GardenFx {

enum ForceFlags : uint32_t {
	FORCE_FLAG_WORLD_AXIS = 1,
};

struct ForceGPU {
	float center_type[4];
	float axis_decay[4];
	float shape[4];
};
static_assert(sizeof(ForceGPU) == 48, "ForceGPU must match ForceParams in fx_sim.glsl");

inline float bits_to_float(uint32_t p_value) {
	float f;
	memcpy(&f, &p_value, sizeof(float));
	return f;
}

} // namespace GardenFx

class FxForce : public Resource {
	GDCLASS(FxForce, Resource);

public:
	enum Type {
		TYPE_DIRECTIONAL,
		TYPE_RADIAL,
		TYPE_VORTEX,
		TYPE_DRAG,
		TYPE_TURBULENCE,
		TYPE_AIR_VORTEX,
	};

	enum Symmetry {
		SYMMETRY_SPHERICAL,
		SYMMETRY_CYLINDRICAL,
		SYMMETRY_PLANAR,
	};

	enum Decay {
		DECAY_NONE,
		DECAY_LINEAR,
		DECAY_EXPONENTIAL,
	};

private:
	bool enabled = true;
	Type type = TYPE_DIRECTIONAL;
	float strength = 1.0f;
	Vector3 center;
	Vector3 axis = Vector3(0, -1, 0);
	bool world_axis = false;
	Symmetry symmetry = SYMMETRY_SPHERICAL;
	Decay decay = DECAY_NONE;
	float decay_rate = 0.0f;
	float range = 0.0f;
	float range_falloff = 0.0f;
	float turbulence_scale = 1.0f;
	float turbulence_speed = 0.25f;
	float inflow_speed = 0.0f;
	float updraft_speed = 0.0f;
	float column_height = 4.0f;

protected:
	static void _bind_methods();

public:
	void fill_gpu(GardenFx::ForceGPU &r_force) const;

	void set_enabled(bool p_enabled);
	bool is_enabled() const { return enabled; }
	void set_type(Type p_type);
	Type get_type() const { return type; }
	void set_strength(float p_strength);
	float get_strength() const { return strength; }
	void set_center(const Vector3 &p_center);
	Vector3 get_center() const { return center; }
	void set_axis(const Vector3 &p_axis);
	Vector3 get_axis() const { return axis; }
	void set_world_axis(bool p_world);
	bool is_world_axis() const { return world_axis; }
	void set_symmetry(Symmetry p_symmetry);
	Symmetry get_symmetry() const { return symmetry; }
	void set_decay(Decay p_decay);
	Decay get_decay() const { return decay; }
	void set_decay_rate(float p_rate);
	float get_decay_rate() const { return decay_rate; }
	void set_range(float p_range);
	float get_range() const { return range; }
	void set_range_falloff(float p_width);
	float get_range_falloff() const { return range_falloff; }
	void set_turbulence_scale(float p_scale);
	float get_turbulence_scale() const { return turbulence_scale; }
	void set_turbulence_speed(float p_speed);
	float get_turbulence_speed() const { return turbulence_speed; }
	void set_inflow_speed(float p_speed);
	float get_inflow_speed() const { return inflow_speed; }
	void set_updraft_speed(float p_speed);
	float get_updraft_speed() const { return updraft_speed; }
	void set_column_height(float p_height);
	float get_column_height() const { return column_height; }
};

VARIANT_ENUM_CAST(FxForce::Type);
VARIANT_ENUM_CAST(FxForce::Symmetry);
VARIANT_ENUM_CAST(FxForce::Decay);
