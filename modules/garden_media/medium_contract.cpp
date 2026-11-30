/**************************************************************************/
/*  medium_contract.cpp                                                   */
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

#include "medium_contract.h"

#include "core/math/math_funcs.h"

namespace GardenMedia {

static constexpr double PLANCK_H = 6.62607015e-34;
static constexpr double LIGHT_C = 2.99792458e8;
static constexpr double BOLTZMANN_K = 1.380649e-23;
static constexpr double LUMINOUS_EFFICACY = 683.002;
static constexpr double MAX_ECCENTRICITY = 0.995;

static double _lobe(double p_lambda, double p_mu, double p_low, double p_high) {
	double s = p_lambda < p_mu ? p_low : p_high;
	double t = (p_lambda - p_mu) / s;
	return Math::exp(-0.5 * t * t);
}

static Vector3 _cie_xyz(double p_lambda_nm) {
	double x = 1.056 * _lobe(p_lambda_nm, 599.8, 37.9, 31.0) + 0.362 * _lobe(p_lambda_nm, 442.0, 16.0, 26.7) - 0.065 * _lobe(p_lambda_nm, 501.1, 20.4, 26.2);
	double y = 0.821 * _lobe(p_lambda_nm, 568.8, 46.9, 40.5) + 0.286 * _lobe(p_lambda_nm, 530.9, 16.3, 31.1);
	double z = 1.217 * _lobe(p_lambda_nm, 437.0, 11.8, 36.0) + 0.681 * _lobe(p_lambda_nm, 459.0, 26.0, 13.8);
	return Vector3(x, y, z);
}

static double _planck_per_nm(double p_lambda_nm, double p_kelvin) {
	double l = p_lambda_nm * 1.0e-9;
	double e = PLANCK_H * LIGHT_C / (l * BOLTZMANN_K * p_kelvin);
	if (e > 700.0) {
		return 0.0;
	}
	double b = 2.0 * PLANCK_H * LIGHT_C * LIGHT_C / (l * l * l * l * l * (Math::exp(e) - 1.0));
	return b * 1.0e-9;
}

Vector3 blackbody_radiance_nits(double p_kelvin) {
	if (!(p_kelvin > 0.0)) {
		return Vector3();
	}
	double X = 0.0, Y = 0.0, Z = 0.0;
	for (int nm = 360; nm <= 830; nm++) {
		double b = _planck_per_nm(double(nm), p_kelvin);
		Vector3 c = _cie_xyz(double(nm));
		X += c.x * b;
		Y += c.y * b;
		Z += c.z * b;
	}
	X *= LUMINOUS_EFFICACY;
	Y *= LUMINOUS_EFFICACY;
	Z *= LUMINOUS_EFFICACY;
	double r = 3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z;
	double g = -0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z;
	double bl = 0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z;
	return Vector3(MAX(r, 0.0), MAX(g, 0.0), MAX(bl, 0.0));
}

Vector<float> blackbody_table(int p_count, double p_min_kelvin, double p_max_kelvin) {
	Vector<float> out;
	ERR_FAIL_COND_V(p_count < 2 || !(p_max_kelvin > p_min_kelvin), out);
	out.resize(p_count * 4);
	float *w = out.ptrw();
	for (int i = 0; i < p_count; i++) {
		double k = p_min_kelvin + (p_max_kelvin - p_min_kelvin) * double(i) / double(p_count - 1);
		Vector3 c = blackbody_radiance_nits(k);
		w[i * 4 + 0] = float(c.x);
		w[i * 4 + 1] = float(c.y);
		w[i * 4 + 2] = float(c.z);
		w[i * 4 + 3] = float(k);
	}
	return out;
}

Medium Medium::from_albedo(const Vector3 &p_extinction_per_m, const Vector3 &p_albedo) {
	Medium m;
	m.scattering_per_m = p_extinction_per_m * p_albedo;
	m.absorption_per_m = p_extinction_per_m - m.scattering_per_m;
	return m;
}

bool Medium::is_valid() const {
	for (int i = 0; i < 3; i++) {
		if (!(scattering_per_m[i] >= 0.0) || !(absorption_per_m[i] >= 0.0) || !(emission[i] >= 0.0)) {
			return false;
		}
	}
	if (!(Math::abs(g_forward) <= MAX_ECCENTRICITY) || !(Math::abs(g_back) <= MAX_ECCENTRICITY)) {
		return false;
	}
	if (!(forward_weight >= 0.0f && forward_weight <= 1.0f) || !(draine_alpha >= 0.0f) || !(temperature_scale >= 0.0f)) {
		return false;
	}
	return phase <= PHASE_DRAINE;
}

MediumParamsGPU Medium::to_gpu() const {
	MediumParamsGPU g = {};
	for (int i = 0; i < 3; i++) {
		g.sigma_s[i] = float(scattering_per_m[i]);
		g.sigma_a[i] = float(absorption_per_m[i]);
		g.emission[i] = float(emission[i]);
	}
	g.emission[3] = temperature_scale;
	g.phase[0] = g_forward;
	g.phase[1] = g_back;
	g.phase[2] = forward_weight;
	g.phase[3] = draine_alpha;
	g.flags[0] = uint32_t(phase);
	g.flags[1] = display_emission ? 1u : 0u;
	return g;
}

static double _draine(double p_cos, double p_g, double p_alpha) {
	double e = CLAMP(p_g, -MAX_ECCENTRICITY, MAX_ECCENTRICITY);
	double k = 1.0 + e * e - 2.0 * e * p_cos;
	double hg = (1.0 - e * e) / (4.0 * Math::PI * k * Math::sqrt(k));
	return hg * (1.0 + p_alpha * p_cos * p_cos) / (1.0 + p_alpha * (1.0 + 2.0 * e * e) / 3.0);
}

double phase_integral(const Medium &p_medium, int p_steps) {
	double sum = 0.0;
	for (int i = 0; i < p_steps; i++) {
		double mu = -1.0 + (double(i) + 0.5) * 2.0 / double(p_steps);
		double p = 0.0;
		switch (p_medium.phase) {
			case PHASE_ISOTROPIC:
				p = 1.0 / (4.0 * Math::PI);
				break;
			case PHASE_HG:
				p = _draine(mu, p_medium.g_forward, 0.0);
				break;
			case PHASE_TWO_HG:
				p = p_medium.forward_weight * _draine(mu, p_medium.g_forward, 0.0) + (1.0 - p_medium.forward_weight) * _draine(mu, p_medium.g_back, 0.0);
				break;
			case PHASE_DRAINE:
				p = _draine(mu, p_medium.g_forward, p_medium.draine_alpha);
				break;
		}
		sum += p * 2.0 * Math::PI * (2.0 / double(p_steps));
	}
	return sum;
}

} // namespace GardenMedia
