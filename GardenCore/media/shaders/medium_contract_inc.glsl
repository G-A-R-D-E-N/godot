#ifndef MEDIUM_CONTRACT_INC_GLSL
#define MEDIUM_CONTRACT_INC_GLSL

#define MEDIUM_PI 3.14159265358979
#define MEDIUM_INV_4PI 0.0795774715459477
#define MEDIUM_SERIES_LIMIT 2.0e-3
#define MEDIUM_MAX_ECCENTRICITY 0.995
#define MEDIUM_LOBES 4

#define MEDIUM_PHASE_ISOTROPIC 0u
#define MEDIUM_PHASE_HG 1u
#define MEDIUM_PHASE_TWO_HG 2u
#define MEDIUM_PHASE_DRAINE 3u

#define MEDIUM_EMISSION_DISPLAY 1u

struct MediumParams {
	vec4 sigma_s;
	vec4 sigma_a;
	vec4 emission;
	vec4 phase;
	uvec4 flags;
};

struct MediumPoint {
	vec3 sigma_t;
	vec3 sigma_s;
	vec3 emission;
	vec4 lobe_g;
	vec4 lobe_alpha;
	vec4 lobe_w;
	float lobe_total;
};

MediumPoint medium_point_empty() {
	MediumPoint p;
	p.sigma_t = vec3(0.0);
	p.sigma_s = vec3(0.0);
	p.emission = vec3(0.0);
	p.lobe_g = vec4(0.0);
	p.lobe_alpha = vec4(0.0);
	p.lobe_w = vec4(0.0);
	p.lobe_total = 0.0;
	return p;
}

float medium_luminance(vec3 c) {
	return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

float medium_draine(float cos_theta, float g, float alpha) {
	if (g == 0.0 && alpha == 0.0) {
		return MEDIUM_INV_4PI;
	}
	float e = clamp(g, -MEDIUM_MAX_ECCENTRICITY, MEDIUM_MAX_ECCENTRICITY);
	float e2 = e * e;
	float k = 1.0 + e2 - 2.0 * e * cos_theta;
	float ik = inversesqrt(k);
	float hg = (1.0 - e2) * MEDIUM_INV_4PI * (ik * ik * ik);
	if (alpha == 0.0) {
		return hg;
	}
	return hg * (1.0 + alpha * cos_theta * cos_theta) / (1.0 + alpha * (1.0 + 2.0 * e2) * (1.0 / 3.0));
}

float medium_hg(float cos_theta, float g) {
	return medium_draine(cos_theta, g, 0.0);
}

void medium_add_lobe(inout MediumPoint p, float w, float g, float alpha) {
	if (w <= 0.0) {
		return;
	}
	int slot = -1;
	for (int i = 0; i < MEDIUM_LOBES; i++) {
		if (p.lobe_w[i] <= 0.0) {
			slot = i;
			break;
		}
		if (abs(p.lobe_g[i] - g) < 1.0e-3 && abs(p.lobe_alpha[i] - alpha) < 1.0e-3) {
			p.lobe_w[i] += w;
			p.lobe_total += w;
			return;
		}
	}
	if (slot < 0) {
		int a = 0;
		for (int i = 1; i < MEDIUM_LOBES; i++) {
			if (p.lobe_w[i] < p.lobe_w[a]) {
				a = i;
			}
		}
		float ww = p.lobe_w[a] + w;
		p.lobe_g[a] = (p.lobe_g[a] * p.lobe_w[a] + g * w) / ww;
		p.lobe_alpha[a] = (p.lobe_alpha[a] * p.lobe_w[a] + alpha * w) / ww;
		p.lobe_w[a] = ww;
		p.lobe_total += w;
		return;
	}
	p.lobe_g[slot] = g;
	p.lobe_alpha[slot] = alpha;
	p.lobe_w[slot] = w;
	p.lobe_total += w;
}

vec2 medium_moments(MediumParams m) {
	uint kind = m.flags.x;
	if (kind == MEDIUM_PHASE_HG) {
		return vec2(m.phase.x, m.phase.x * m.phase.x);
	}
	if (kind == MEDIUM_PHASE_TWO_HG) {
		return vec2(mix(m.phase.y, m.phase.x, m.phase.z), mix(m.phase.y * m.phase.y, m.phase.x * m.phase.x, m.phase.z));
	}
	if (kind == MEDIUM_PHASE_DRAINE) {
		float g = m.phase.x;
		float a = m.phase.w;
		float mean = g * (1.0 + a * (3.0 + 2.0 * g * g) / 5.0) / (1.0 + a * (1.0 + 2.0 * g * g) / 3.0);
		return vec2(mean, mean * mean);
	}
	return vec2(0.0);
}

void medium_accumulate(inout MediumPoint p, MediumParams m, float density, vec3 emission_field) {
	if (density <= 0.0 && dot(emission_field, emission_field) <= 0.0) {
		return;
	}
	vec3 s = m.sigma_s.rgb * density;
	vec3 a = m.sigma_a.rgb * density;
	p.sigma_s += s;
	p.sigma_t += s + a;
	p.emission += m.emission.rgb * density + emission_field;
	float w = medium_luminance(s);
	uint kind = m.flags.x;
	if (kind == MEDIUM_PHASE_ISOTROPIC) {
		medium_add_lobe(p, w, 0.0, 0.0);
	} else if (kind == MEDIUM_PHASE_HG) {
		medium_add_lobe(p, w, m.phase.x, 0.0);
	} else if (kind == MEDIUM_PHASE_TWO_HG) {
		medium_add_lobe(p, w * m.phase.z, m.phase.x, 0.0);
		medium_add_lobe(p, w * (1.0 - m.phase.z), m.phase.y, 0.0);
	} else {
		medium_add_lobe(p, w, m.phase.x, m.phase.w);
	}
}

float medium_phase_scaled(MediumPoint p, float cos_theta, float g_scale) {
	if (p.lobe_total <= 0.0) {
		return MEDIUM_INV_4PI;
	}
	if (p.lobe_w[1] <= 0.0 && p.lobe_w[2] <= 0.0 && p.lobe_w[3] <= 0.0) {
		return medium_draine(cos_theta, p.lobe_g[0] * g_scale, p.lobe_alpha[0]);
	}
	float sum = 0.0;
	for (int i = 0; i < MEDIUM_LOBES; i++) {
		if (p.lobe_w[i] > 0.0) {
			sum += p.lobe_w[i] * medium_draine(cos_theta, p.lobe_g[i] * g_scale, p.lobe_alpha[i]);
		}
	}
	return sum / p.lobe_total;
}

vec3 medium_segment_factor(vec3 sigma_t, float len) {
	vec3 x = sigma_t * len;
	vec3 series = len * (1.0 - x * (0.5 - x * ((1.0 / 6.0) - x * (1.0 / 24.0))));
	vec3 exact = (vec3(1.0) - exp2(-x * 1.4426950408889634)) / max(sigma_t, vec3(1.0e-12));
	return mix(exact, series, lessThan(x, vec3(MEDIUM_SERIES_LIMIT)));
}

void medium_integrate(inout vec3 radiance, inout vec3 transmittance, vec3 sigma_t, vec3 source, float len) {
	vec3 x = sigma_t * len;
	vec3 e = exp2(-x * 1.4426950408889634);
	vec3 series = len * (1.0 - x * (0.5 - x * ((1.0 / 6.0) - x * (1.0 / 24.0))));
	vec3 exact = (vec3(1.0) - e) / max(sigma_t, vec3(1.0e-12));
	radiance += transmittance * source * mix(exact, series, lessThan(x, vec3(MEDIUM_SERIES_LIMIT)));
	transmittance *= e;
}

#endif
