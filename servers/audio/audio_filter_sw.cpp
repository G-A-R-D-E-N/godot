/**************************************************************************/
/*  audio_filter_sw.cpp                                                   */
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

#include "audio_filter_sw.h"

#include "core/math/math_funcs.h"

void AudioFilterSW::set_mode(Mode p_mode) {
	mode = p_mode;
}

void AudioFilterSW::set_cutoff(float p_cutoff) {
	cutoff = p_cutoff;
}

void AudioFilterSW::set_resonance(float p_resonance) {
	resonance = p_resonance;
}

void AudioFilterSW::set_gain(float p_gain) {
	gain = p_gain;
}

void AudioFilterSW::set_sampling_rate(float p_srate) {
	sampling_rate = p_srate;
}

void AudioFilterSW::prepare_coefficients(Coeffs *p_coeffs) {
	if (mode == BANDLIMIT) {
		double hicutoff = resonance;
		double centercutoff = (cutoff + resonance) * 0.5;
		double bandwidth = (Math::log(centercutoff) - Math::log(hicutoff)) / Math::LN2;
		double omega = Math::TAU * centercutoff / sampling_rate;
		double sin_w = Math::sin(omega);
		double alpha = sin_w * Math::sinh((Math::LN2 * 0.5) * bandwidth * omega / sin_w);
		double a0 = 1.0 + alpha;
		double inv_a0 = 1.0 / a0;
		double neg_inv_a0 = -inv_a0;

		p_coeffs->b0 = alpha * inv_a0;
		p_coeffs->b1 = 0.0;
		p_coeffs->b2 = -alpha * inv_a0;
		p_coeffs->a1 = (-2.0 * Math::cos(omega)) * neg_inv_a0;
		p_coeffs->a2 = (1.0 - alpha) * neg_inv_a0;
		return;
	}

	int sr_limit = (sampling_rate / 2) + 512;

	double final_cutoff = (cutoff > sr_limit) ? sr_limit : cutoff;
	if (final_cutoff < 1) {
		final_cutoff = 1; //don't allow less than this
	}

	double omega = Math::TAU * final_cutoff / sampling_rate;

	double sin_v = Math::sin(omega);
	double cos_v = Math::cos(omega);

	double Q = resonance;
	if (Q <= 0.0) {
		Q = 0.0001;
	}

	if (mode == BANDPASS) {
		Q *= 2.0;
	} else if (mode == PEAK) {
		Q *= 3.0;
	}

	if (stages > 1 && Q > 1.0) {
		Q = Math::pow(Q, 1.0 / stages);
	}
	double alpha = sin_v / (2.0 * Q);

	double a0 = 1.0 + alpha;

	switch (mode) {
		case LOWPASS: {
			const double one_minus_cos = 1.0 - cos_v;
			const double half_one_minus_cos = one_minus_cos * 0.5;
			p_coeffs->b0 = half_one_minus_cos;
			p_coeffs->b1 = one_minus_cos;
			p_coeffs->b2 = half_one_minus_cos;
			p_coeffs->a1 = -2.0 * cos_v;
			p_coeffs->a2 = 1.0 - alpha;
		} break;

		case HIGHPASS: {
			const double one_plus_cos = 1.0 + cos_v;
			const double half_one_plus_cos = one_plus_cos * 0.5;
			p_coeffs->b0 = half_one_plus_cos;
			p_coeffs->b1 = -one_plus_cos;
			p_coeffs->b2 = half_one_plus_cos;
			p_coeffs->a1 = -2.0 * cos_v;
			p_coeffs->a2 = 1.0 - alpha;
		} break;

		case BANDPASS: {
			const double bp_gain = alpha * std::sqrt(Q + 1.0);
			p_coeffs->b0 = bp_gain;
			p_coeffs->b1 = 0.0;
			p_coeffs->b2 = -bp_gain;
			p_coeffs->a1 = -2.0 * cos_v;
			p_coeffs->a2 = 1.0 - alpha;
		} break;

		case NOTCH: {
			p_coeffs->b0 = 1.0;
			p_coeffs->b1 = -2.0 * cos_v;
			p_coeffs->b2 = 1.0;
			p_coeffs->a1 = -2.0 * cos_v;
			p_coeffs->a2 = 1.0 - alpha;
		} break;
		case PEAK: {
			double tmpgain = gain < 0.001 ? 0.001 : (double)gain;
			if (stages > 1) {
				tmpgain = Math::pow(tmpgain, 1.0 / (stages + 1));
			}
			const double alpha_gain = alpha * tmpgain;
			const double neg_two_cos = -2.0 * cos_v;
			p_coeffs->b0 = 1.0 + alpha_gain;
			p_coeffs->b1 = neg_two_cos;
			p_coeffs->b2 = 1.0 - alpha_gain;
			p_coeffs->a1 = neg_two_cos;
			p_coeffs->a2 = 1.0 - alpha / tmpgain;
		} break;
		case BANDLIMIT: {
		} break;
		case LOWSHELF: {
			double tmpgain = gain < 0.001 ? 0.001 : (double)gain;
			if (stages > 1) {
				tmpgain = Math::pow(tmpgain, 1.0 / (stages + 1));
			}
			double tmpq = Math::sqrt(Q);
			if (tmpq <= 0) {
				tmpq = 0.001;
			}
			double beta = Math::sqrt(tmpgain) / tmpq;
			const double gp1 = tmpgain + 1.0;
			const double gm1 = tmpgain - 1.0;
			const double gm1_cos = gm1 * cos_v;
			const double gp1_cos = gp1 * cos_v;
			const double beta_sin = beta * sin_v;

			a0 = gp1 + gm1_cos + beta_sin;
			p_coeffs->b0 = tmpgain * (gp1 - gm1_cos + beta_sin);
			p_coeffs->b1 = 2.0 * tmpgain * (gm1 - gp1_cos);
			p_coeffs->b2 = tmpgain * (gp1 - gm1_cos - beta_sin);
			p_coeffs->a1 = -2.0 * (gm1 + gp1_cos);
			p_coeffs->a2 = gp1 + gm1_cos - beta_sin;
		} break;
		case HIGHSHELF: {
			double tmpgain = gain < 0.001 ? 0.001 : (double)gain;
			if (stages > 1) {
				tmpgain = Math::pow(tmpgain, 1.0 / (stages + 1));
			}
			double tmpq = Math::sqrt(Q);
			if (tmpq <= 0) {
				tmpq = 0.001;
			}
			double beta = Math::sqrt(tmpgain) / tmpq;
			const double gp1 = tmpgain + 1.0;
			const double gm1 = tmpgain - 1.0;
			const double gm1_cos = gm1 * cos_v;
			const double gp1_cos = gp1 * cos_v;
			const double beta_sin = beta * sin_v;

			a0 = gp1 - gm1_cos + beta_sin;
			p_coeffs->b0 = tmpgain * (gp1 + gm1_cos + beta_sin);
			p_coeffs->b1 = -2.0 * tmpgain * (gm1 + gp1_cos);
			p_coeffs->b2 = tmpgain * (gp1 + gm1_cos - beta_sin);
			p_coeffs->a1 = 2.0 * (gm1 - gp1_cos);
			p_coeffs->a2 = gp1 - gm1_cos - beta_sin;
		} break;
	}

	const double inv_a0 = 1.0 / a0;
	const double neg_inv_a0 = -inv_a0;
	p_coeffs->b0 *= inv_a0;
	p_coeffs->b1 *= inv_a0;
	p_coeffs->b2 *= inv_a0;
	p_coeffs->a1 *= neg_inv_a0;
	p_coeffs->a2 *= neg_inv_a0;
}

void AudioFilterSW::set_stages(int p_stages) {
	stages = p_stages;
}

/* Fourier transform kernel to obtain response */

float AudioFilterSW::get_response(float p_freq, Coeffs *p_coeffs) {
	float freq = p_freq / sampling_rate * Math::TAU;
	const float cos_f = std::cos(freq);
	const float sin_f = std::sin(freq);
	const float cos_2f = 2.0f * cos_f * cos_f - 1.0f;
	const float sin_2f = 2.0f * sin_f * cos_f;

	float cx = p_coeffs->b0 + cos_f * p_coeffs->b1 + cos_2f * p_coeffs->b2;
	float cy = -(sin_f * p_coeffs->b1 + sin_2f * p_coeffs->b2);

	float H = cx * cx + cy * cy;
	cx = 1.0f - cos_f * p_coeffs->a1 - cos_2f * p_coeffs->a2;
	cy = sin_f * p_coeffs->a1 + sin_2f * p_coeffs->a2;

	return H / (cx * cx + cy * cy);
}

AudioFilterSW::Processor::Processor() {
	set_filter(nullptr);
}

void AudioFilterSW::Processor::set_filter(AudioFilterSW *p_filter, bool p_clear_history) {
	if (p_clear_history) {
		ha1 = ha2 = hb1 = hb2 = 0;
	}
	filter = p_filter;
}

void AudioFilterSW::Processor::update_coeffs(int p_interp_buffer_len) {
	if (!filter) {
		return;
	}

	if (p_interp_buffer_len) { //interpolate
		Coeffs old_coeffs = coeffs;
		filter->prepare_coefficients(&coeffs);
		const double inv_len = 1.0 / p_interp_buffer_len;
		incr_coeffs.a1 = (coeffs.a1 - old_coeffs.a1) * inv_len;
		incr_coeffs.a2 = (coeffs.a2 - old_coeffs.a2) * inv_len;
		incr_coeffs.b0 = (coeffs.b0 - old_coeffs.b0) * inv_len;
		incr_coeffs.b1 = (coeffs.b1 - old_coeffs.b1) * inv_len;
		incr_coeffs.b2 = (coeffs.b2 - old_coeffs.b2) * inv_len;
		coeffs = old_coeffs;
	} else {
		filter->prepare_coefficients(&coeffs);
	}
}

void AudioFilterSW::Processor::process(float *p_samples, int p_amount, int p_stride, bool p_interpolate) {
	if (!filter) {
		return;
	}

	if (p_interpolate) {
		for (int i = 0; i < p_amount; i++) {
			process_one_interp(*p_samples);
			p_samples += p_stride;
		}
	} else {
		for (int i = 0; i < p_amount; i++) {
			process_one(*p_samples);
			p_samples += p_stride;
		}
	}
}
