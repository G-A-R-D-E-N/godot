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

	static Medium from_albedo(const Vector3 &p_extinction_per_m, const Vector3 &p_albedo);
	Vector3 extinction_per_m() const { return scattering_per_m + absorption_per_m; }
	MediumParamsGPU to_gpu() const;
	bool is_valid() const;
};

double phase_integral(const Medium &p_medium, int p_steps);
Vector3 blackbody_radiance_nits(double p_kelvin);
Vector<float> blackbody_table(int p_count, double p_min_kelvin, double p_max_kelvin);

} // namespace GardenMedia
