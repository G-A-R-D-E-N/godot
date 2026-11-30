/**************************************************************************/
/*  medium_contract.h                                                     */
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

#include "core/math/vector3.h"
#include "core/templates/vector.h"

namespace GardenMedia {

enum PhaseKind : uint32_t {
	PHASE_ISOTROPIC = 0,
	PHASE_HG = 1,
	PHASE_TWO_HG = 2,
	PHASE_DRAINE = 3,
};

struct MediumParamsGPU {
	float sigma_s[4];
	float sigma_a[4];
	float emission[4];
	float phase[4];
	uint32_t flags[4];
};

static_assert(sizeof(MediumParamsGPU) == 80, "MediumParamsGPU must match MediumParams in medium_contract_inc.glsl");

struct Medium {
	Vector3 scattering_per_m;
	Vector3 absorption_per_m;
	Vector3 emission;
	PhaseKind phase = PHASE_HG;
	float g_forward = 0.0f;
	float g_back = 0.0f;
	float forward_weight = 1.0f;
	float draine_alpha = 0.0f;
	float temperature_scale = 0.0f;
	bool display_emission = false;

	static Medium from_albedo(const Vector3 &p_extinction_per_m, const Vector3 &p_albedo);
	Vector3 extinction_per_m() const { return scattering_per_m + absorption_per_m; }
	MediumParamsGPU to_gpu() const;
	bool is_valid() const;
};

double phase_integral(const Medium &p_medium, int p_steps);
Vector3 blackbody_radiance_nits(double p_kelvin);
Vector<float> blackbody_table(int p_count, double p_min_kelvin, double p_max_kelvin);

} // namespace GardenMedia
