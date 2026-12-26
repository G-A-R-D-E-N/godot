
#ifndef RAY_SCENE_HIT_SHADE_INC_GLSL
#define RAY_SCENE_HIT_SHADE_INC_GLSL

#define PT_PI 3.14159265359
#define PT_INV_PI 0.31830988618
#define PT_MIN_ROUGHNESS 0.02
#define PT_MIN_ALPHA 0.0025

#define PT_LOBE_DIFFUSE 0u
#define PT_LOBE_SPECULAR 1u
#define PT_LOBE_CLEARCOAT 2u
#define PT_LOBE_TRANSMISSION 3u

#define RAY_SCENE_PBR_EXT_COAT_W_SHIFT 1u
#define RAY_SCENE_PBR_EXT_COAT_W_MASK 0x7Fu
#define RAY_SCENE_PBR_EXT_COAT_R_SHIFT 8u
#define RAY_SCENE_PBR_EXT_COAT_R_MASK 0x7Fu
#define RAY_SCENE_PBR_EXT_TRANS_SHIFT 15u
#define RAY_SCENE_PBR_EXT_TRANS_MASK 0xFFu
#define RAY_SCENE_PBR_EXT_IOR_SHIFT 23u
#define RAY_SCENE_PBR_EXT_IOR_MASK 0xFFu
#define RAY_SCENE_PBR_EXT_VALID_BIT 0x80000000u

struct RayScenePbrHit {
	vec3 position;
	vec3 geom_normal;
	vec3 shading_normal;
	vec3 albedo;
	vec3 emission;
	float metallic;
	float roughness;
	float clearcoat_weight;
	float clearcoat_roughness;
	float specular_ior;
	float transmission_weight;
	bool front_face;
	uint material_flags;
};

struct PtBsdfSample {
	vec3 wi;
	vec3 weight;
	float pdf;
	uint lobe;
	bool is_transmission;
};

float pt_mis_weight(float p_pdf_a, float p_pdf_b) {
	float a2 = p_pdf_a * p_pdf_a;
	float b2 = p_pdf_b * p_pdf_b;
	return a2 / max(a2 + b2, 1e-12);
}

vec3 pt_offset_ray_origin(vec3 p_pos, vec3 p_geom_n, bool p_transmission) {
	vec3 n = p_transmission ? -p_geom_n : p_geom_n;
	float scale = max(max(abs(p_pos.x), abs(p_pos.y)), abs(p_pos.z));
	float eps = max(1e-4, 2e-5 * scale);
	return p_pos + n * eps;
}

void pt_build_onb(vec3 p_n, out vec3 r_t, out vec3 r_b) {
	float s = p_n.z >= 0.0 ? 1.0 : -1.0;
	float a = -1.0 / (s + p_n.z);
	float b = p_n.x * p_n.y * a;
	r_t = vec3(1.0 + s * p_n.x * p_n.x * a, s * b, -s * p_n.x);
	r_b = vec3(b, s + p_n.y * p_n.y * a, -p_n.y);
}

vec3 pt_to_local(vec3 p_v, vec3 p_t, vec3 p_b, vec3 p_n) {
	return vec3(dot(p_v, p_t), dot(p_v, p_b), dot(p_v, p_n));
}

vec3 pt_to_world(vec3 p_v, vec3 p_t, vec3 p_b, vec3 p_n) {
	return p_t * p_v.x + p_b * p_v.y + p_n * p_v.z;
}

float pt_fresnel_schlick_scalar(float p_cos_theta, float p_f0) {
	float om = clamp(1.0 - p_cos_theta, 0.0, 1.0);
	float om2 = om * om;
	return p_f0 + (1.0 - p_f0) * (om2 * om2 * om);
}

vec3 pt_fresnel_schlick(float p_cos_theta, vec3 p_f0) {
	float om = clamp(1.0 - p_cos_theta, 0.0, 1.0);
	float om2 = om * om;
	return p_f0 + (vec3(1.0) - p_f0) * (om2 * om2 * om);
}

float pt_d_ggx(float p_ndh, float p_alpha) {
	float a2 = p_alpha * p_alpha;
	float d = p_ndh * p_ndh * (a2 - 1.0) + 1.0;
	return a2 / max(PT_PI * d * d, 1e-10);
}

float pt_g1_ggx(float p_ndv, float p_alpha) {
	float a2 = p_alpha * p_alpha;
	float ndv = max(p_ndv, 1e-4);
	return 2.0 * ndv / (ndv + sqrt(a2 + (1.0 - a2) * ndv * ndv));
}

float pt_g2_ggx(float p_ndv, float p_ndl, float p_alpha) {
	float a2 = p_alpha * p_alpha;
	float ndv = max(p_ndv, 1e-4);
	float ndl = max(p_ndl, 1e-4);
	float gv = ndl * sqrt(a2 + (1.0 - a2) * ndv * ndv);
	float gl = ndv * sqrt(a2 + (1.0 - a2) * ndl * ndl);
	return 2.0 * ndv * ndl / max(gv + gl, 1e-8);
}

vec3 pt_sample_ggx_vndf(vec3 p_wo_local, float p_alpha, vec2 p_u) {
	vec3 vh = normalize(vec3(p_alpha * p_wo_local.x, p_alpha * p_wo_local.y, max(p_wo_local.z, 1e-4)));
	float lensq = vh.x * vh.x + vh.y * vh.y;
	vec3 t1 = lensq > 1e-10 ? vec3(-vh.y, vh.x, 0.0) * inversesqrt(lensq) : vec3(1.0, 0.0, 0.0);
	vec3 t2 = cross(vh, t1);
	float r = sqrt(clamp(p_u.x, 0.0, 0.999999));
	float phi = 2.0 * PT_PI * p_u.y;
	float p1 = r * cos(phi);
	float p2 = r * sin(phi);
	float s = 0.5 * (1.0 + vh.z);
	p2 = (1.0 - s) * sqrt(max(1.0 - p1 * p1, 0.0)) + s * p2;
	vec3 nh = p1 * t1 + p2 * t2 + sqrt(max(1.0 - p1 * p1 - p2 * p2, 0.0)) * vh;
	return normalize(vec3(p_alpha * nh.x, p_alpha * nh.y, max(nh.z, 1e-4)));
}

vec3 pt_sample_cosine_hemisphere(vec2 p_u) {
	float r = sqrt(clamp(p_u.x, 0.0, 0.999999));
	float phi = 2.0 * PT_PI * p_u.y;
	return vec3(r * cos(phi), r * sin(phi), sqrt(max(1.0 - r * r, 0.0)));
}

void ray_scene_unpack_pbr_ext(RaySceneMaterial p_mat, out float r_coat_w, out float r_coat_r, out float r_trans_w, out float r_ior) {
	if ((p_mat.emission_flags & RAY_SCENE_PBR_EXT_VALID_BIT) == 0u) {
		r_coat_w = 0.0;
		r_coat_r = 0.05;
		r_trans_w = 0.0;
		r_ior = 1.5;
		return;
	}
	r_coat_w = float((p_mat.emission_flags >> RAY_SCENE_PBR_EXT_COAT_W_SHIFT) & RAY_SCENE_PBR_EXT_COAT_W_MASK) * (1.0 / 127.0);
	r_coat_r = float((p_mat.emission_flags >> RAY_SCENE_PBR_EXT_COAT_R_SHIFT) & RAY_SCENE_PBR_EXT_COAT_R_MASK) * (1.0 / 127.0);
	r_trans_w = float((p_mat.emission_flags >> RAY_SCENE_PBR_EXT_TRANS_SHIFT) & RAY_SCENE_PBR_EXT_TRANS_MASK) * (1.0 / 255.0);
	float ior_norm = float((p_mat.emission_flags >> RAY_SCENE_PBR_EXT_IOR_SHIFT) & RAY_SCENE_PBR_EXT_IOR_MASK) * (1.0 / 255.0);
	r_ior = 1.0 + ior_norm * 1.5;
}

RayScenePbrHit ray_scene_make_pbr_hit(vec3 p_pos, vec3 p_geom_n, vec3 p_shade_n, vec3 p_albedo,
		float p_metallic, float p_roughness, float p_coat_w, float p_coat_r, float p_ior, float p_trans_w) {
	RayScenePbrHit hit;
	hit.position = p_pos;
	hit.geom_normal = normalize(p_geom_n);
	hit.shading_normal = normalize(p_shade_n);
	if (dot(hit.shading_normal, hit.geom_normal) < 0.0) {
		hit.shading_normal = -hit.shading_normal;
	}
	hit.albedo = clamp(p_albedo, vec3(0.0), vec3(1.0));
	hit.emission = vec3(0.0);
	hit.metallic = clamp(p_metallic, 0.0, 1.0);
	hit.roughness = clamp(p_roughness, PT_MIN_ROUGHNESS, 1.0);
	hit.clearcoat_weight = clamp(p_coat_w, 0.0, 1.0);
	hit.clearcoat_roughness = clamp(p_coat_r, PT_MIN_ROUGHNESS, 1.0);
	hit.specular_ior = clamp(p_ior, 1.0, 2.5);
	hit.transmission_weight = clamp(p_trans_w, 0.0, 1.0);
	hit.front_face = true;
	hit.material_flags = 0u;
	return hit;
}

void ray_scene_material_pbr(RaySceneMaterial p_mat, out float r_roughness, out float r_metallic, out float r_f0) {
	uint pbr_packed = floatBitsToUint(p_mat.pad);
	if ((pbr_packed & (1u << 24u)) == 0u) {
		r_roughness = 0.7;
		r_metallic = 0.0;
		r_f0 = 0.04;
		return;
	}
	r_roughness = float(pbr_packed & 0xFFu) * (1.0 / 255.0);
	r_metallic = float((pbr_packed >> 8u) & 0xFFu) * (1.0 / 255.0);
	r_f0 = float((pbr_packed >> 16u) & 0xFFu) * (0.25 / 255.0);
}

RayScenePbrHit ray_scene_shade_hit(RaySceneHit p_hit, vec3 p_ray_origin, vec3 p_ray_dir) {
	RayScenePbrHit out_hit;
	out_hit.position = p_ray_origin + p_ray_dir * p_hit.t;
	vec3 raw_n = ray_scene_hit_normal(p_hit);
	out_hit.front_face = dot(raw_n, p_ray_dir) < 0.0;
	out_hit.geom_normal = out_hit.front_face ? raw_n : -raw_n;
	out_hit.shading_normal = out_hit.geom_normal;

	RaySceneMaterial mat = ray_scene_hit_material(p_hit);
	float rough, metal, f0_s;
	ray_scene_material_pbr(mat, rough, metal, f0_s);
	float coat_w, coat_r, trans_w, ior;
	ray_scene_unpack_pbr_ext(mat, coat_w, coat_r, trans_w, ior);

	out_hit.albedo = clamp(mat.albedo, vec3(0.0), vec3(1.0));
	out_hit.emission = ray_scene_hit_emission(p_hit, out_hit.position);
	out_hit.metallic = clamp(metal, 0.0, 1.0);
	out_hit.roughness = clamp(rough, PT_MIN_ROUGHNESS, 1.0);
	out_hit.clearcoat_weight = clamp(coat_w, 0.0, 1.0);
	out_hit.clearcoat_roughness = clamp(coat_r, PT_MIN_ROUGHNESS, 1.0);
	out_hit.specular_ior = clamp(ior, 1.0, 2.5);
	out_hit.transmission_weight = clamp(trans_w, 0.0, 1.0);
	out_hit.material_flags = mat.flags;
	return out_hit;
}

vec4 pt_lobe_probs(RayScenePbrHit p_hit, float p_ndv) {
	float k = (p_hit.specular_ior - 1.0) / max(p_hit.specular_ior + 1.0, 1e-4);
	float f0_d = clamp(k * k, 0.0, 0.25);
	vec3 f0 = mix(vec3(f0_d), p_hit.albedo, p_hit.metallic);
	float f_spec = dot(pt_fresnel_schlick(p_ndv, f0), luminance_weights);
	float f_coat = p_hit.clearcoat_weight * pt_fresnel_schlick_scalar(p_ndv, 0.04);

	float w_coat = f_coat;
	float under = 1.0 - f_coat;
	float w_spec = under * mix(f_spec, 1.0, p_hit.metallic);
	float non_metal = under * (1.0 - p_hit.metallic) * (1.0 - f_spec);
	float w_trans = non_metal * p_hit.transmission_weight;
	float w_diff = non_metal * (1.0 - p_hit.transmission_weight) * max(dot(p_hit.albedo, luminance_weights), 0.05);

	float total = max(w_diff + w_spec + w_coat + w_trans, 1e-5);
	return vec4(w_diff, w_spec, w_coat, w_trans) / total;
}

vec3 pt_bsdf_eval(RayScenePbrHit p_hit, vec3 p_wo, vec3 p_wi, out float r_pdf) {
	r_pdf = 0.0;
	vec3 n = p_hit.shading_normal;
	float ndv = dot(n, p_wo);
	float ndl = dot(n, p_wi);
	if (ndv <= 1e-4) {
		return vec3(0.0);
	}

	vec4 probs = pt_lobe_probs(p_hit, ndv);
	float alpha = max(p_hit.roughness * p_hit.roughness, PT_MIN_ALPHA);
	float coat_alpha = max(p_hit.clearcoat_roughness * p_hit.clearcoat_roughness, PT_MIN_ALPHA);
	float k = (p_hit.specular_ior - 1.0) / max(p_hit.specular_ior + 1.0, 1e-4);
	float f0_d = clamp(k * k, 0.0, 0.25);
	vec3 f0 = mix(vec3(f0_d), p_hit.albedo, p_hit.metallic);

	if (ndl <= 1e-4) {
		if (p_hit.transmission_weight <= 1e-4 || p_hit.metallic >= 0.999) {
			return vec3(0.0);
		}
		float eta = p_hit.front_face ? (1.0 / p_hit.specular_ior) : p_hit.specular_ior;
		vec3 ht = p_wo + p_wi / eta;
		float h_len2 = dot(ht, ht);
		if (h_len2 < 1e-10) {
			return vec3(0.0);
		}
		vec3 h = ht * inversesqrt(h_len2);
		if (dot(h, n) < 0.0) {
			h = -h;
		}
		float vdh = dot(p_wo, h);
		float ldh = dot(p_wi, h);
		if (vdh * ldh >= 0.0) {
			return vec3(0.0);
		}
		float ndh = clamp(dot(n, h), 0.0, 1.0);
		float D = pt_d_ggx(ndh, alpha);
		float G = pt_g2_ggx(ndv, abs(ndl), alpha);
		float F = pt_fresnel_schlick_scalar(abs(vdh), f0_d);
		float denom = vdh + ldh / eta;
		float jacobian = abs(ldh) / max(denom * denom * eta * eta, 1e-8);
		float coat_att = 1.0 - p_hit.clearcoat_weight * pt_fresnel_schlick_scalar(ndv, 0.04);
		float pdf_t = D * pt_g1_ggx(ndv, alpha) * abs(vdh) * jacobian / max(ndv, 1e-4);
		r_pdf = probs.w * pdf_t;
		float bsdf_s = (1.0 - F) * D * G * abs(vdh) * jacobian / max(ndv, 1e-4);
		return p_hit.albedo * (coat_att * (1.0 - p_hit.metallic) * p_hit.transmission_weight * bsdf_s);
	}

	vec3 h = p_wo + p_wi;
	float h_len = length(h);
	if (h_len < 1e-6) {
		return vec3(0.0);
	}
	h /= h_len;
	float ndh = clamp(dot(n, h), 0.0, 1.0);
	float vdh = clamp(dot(p_wo, h), 0.0, 1.0);

	float f_coat = p_hit.clearcoat_weight * pt_fresnel_schlick_scalar(vdh, 0.04);
	float coat_att = 1.0 - f_coat;
	vec3 F_spec = pt_fresnel_schlick(vdh, f0);
	if (!p_hit.front_face && p_hit.transmission_weight > 1e-4) {
		float sin2_t = p_hit.specular_ior * p_hit.specular_ior * max(1.0 - vdh * vdh, 0.0);
		if (sin2_t >= 1.0) {
			F_spec = mix(vec3(1.0), F_spec, p_hit.metallic);
		}
	}

	float D_s = pt_d_ggx(ndh, alpha);
	float G_s = pt_g2_ggx(ndv, ndl, alpha);
	vec3 spec = F_spec * (D_s * G_s / max(4.0 * ndv, 1e-4));

	float D_c = pt_d_ggx(ndh, coat_alpha);
	float G_c = pt_g2_ggx(ndv, ndl, coat_alpha);
	float coat = f_coat * (D_c * G_c / max(4.0 * ndv, 1e-4));

	vec3 kd = (vec3(1.0) - F_spec) * (1.0 - p_hit.metallic) * (1.0 - p_hit.transmission_weight);
	vec3 diff = p_hit.albedo * kd * (PT_INV_PI * ndl);

	float pdf_diff = ndl * PT_INV_PI;
	float pdf_spec = D_s * pt_g1_ggx(ndv, alpha) / max(4.0 * ndv, 1e-4);
	float pdf_coat = D_c * pt_g1_ggx(ndv, coat_alpha) / max(4.0 * ndv, 1e-4);
	r_pdf = probs.x * pdf_diff + probs.y * pdf_spec + probs.z * pdf_coat;

	return coat_att * (diff + spec) + vec3(coat);
}

bool pt_bsdf_sample(RayScenePbrHit p_hit, vec3 p_wo, vec3 p_xi, out PtBsdfSample r_sample) {
	r_sample.wi = vec3(0.0);
	r_sample.weight = vec3(0.0);
	r_sample.pdf = 0.0;
	r_sample.lobe = PT_LOBE_DIFFUSE;
	r_sample.is_transmission = false;

	vec3 n = p_hit.shading_normal;
	float ndv = dot(n, p_wo);
	if (ndv <= 1e-4) {
		return false;
	}

	vec3 t, b;
	pt_build_onb(n, t, b);
	vec3 wo_l = pt_to_local(p_wo, t, b, n);
	vec4 probs = pt_lobe_probs(p_hit, ndv);
	float alpha = max(p_hit.roughness * p_hit.roughness, PT_MIN_ALPHA);
	float coat_alpha = max(p_hit.clearcoat_roughness * p_hit.clearcoat_roughness, PT_MIN_ALPHA);

	float u_sel = p_xi.z;
	vec2 u2 = p_xi.xy;

	if (u_sel < probs.z) {
		vec3 h_l = pt_sample_ggx_vndf(wo_l, coat_alpha, u2);
		vec3 wi_l = reflect(-wo_l, h_l);
		if (wi_l.z <= 1e-4) {
			return false;
		}
		r_sample.wi = normalize(pt_to_world(wi_l, t, b, n));
		r_sample.lobe = PT_LOBE_CLEARCOAT;
	} else if (u_sel < probs.z + probs.y) {
		vec3 h_l = pt_sample_ggx_vndf(wo_l, alpha, u2);
		vec3 wi_l = reflect(-wo_l, h_l);
		if (wi_l.z <= 1e-4) {
			return false;
		}
		r_sample.wi = normalize(pt_to_world(wi_l, t, b, n));
		r_sample.lobe = PT_LOBE_SPECULAR;
	} else if (u_sel < probs.z + probs.y + probs.w) {
		vec3 h_l = pt_sample_ggx_vndf(wo_l, alpha, u2);
		float eta = p_hit.front_face ? (1.0 / p_hit.specular_ior) : p_hit.specular_ior;
		float cos_i = dot(wo_l, h_l);
		float sin2_t = eta * eta * max(1.0 - cos_i * cos_i, 0.0);
		if (sin2_t >= 1.0) {
			vec3 wi_l = reflect(-wo_l, h_l);
			if (wi_l.z <= 1e-4) {
				return false;
			}
			r_sample.wi = normalize(pt_to_world(wi_l, t, b, n));
			r_sample.lobe = PT_LOBE_SPECULAR;
		} else {
			float cos_t = sqrt(max(1.0 - sin2_t, 0.0));
			vec3 wi_l = normalize(-eta * wo_l + (eta * cos_i - cos_t) * h_l);
			if (wi_l.z >= -1e-4) {
				return false;
			}
			r_sample.wi = normalize(pt_to_world(wi_l, t, b, n));
			r_sample.lobe = PT_LOBE_TRANSMISSION;
			r_sample.is_transmission = true;
		}
	} else {
		vec3 wi_l = pt_sample_cosine_hemisphere(u2);
		if (wi_l.z <= 1e-4) {
			return false;
		}
		r_sample.wi = normalize(pt_to_world(wi_l, t, b, n));
		r_sample.lobe = PT_LOBE_DIFFUSE;
	}

	float pdf = 0.0;
	vec3 f_cos = pt_bsdf_eval(p_hit, p_wo, r_sample.wi, pdf);
	if (pdf <= 1e-6 || any(isnan(f_cos)) || any(isinf(f_cos))) {
		return false;
	}
	r_sample.pdf = pdf;
	r_sample.weight = min(f_cos / pdf, vec3(10.0));
	return true;
}

#ifndef RAY_SCENE_HIT_SHADE_PT_ONLY

#if defined(MODE_SURFEL_TRACE) || defined(RAY_SCENE_SHADE_NEAR_ORIGIN)
vec3 ray_scene_shade_near_origin_bounce(vec3 p_position, vec3 p_normal, vec3 p_direction, float p_hit_t, vec3 p_origin_position, vec3 p_origin_normal, vec3 p_origin_view) {
	float spacing = ddgi.levels[0].spacing;
	float near_origin = (1.0 - smoothstep(spacing, spacing * 2.0, p_hit_t)) * (1.0 - smoothstep(spacing * 0.4, spacing, max(dot(p_position - p_origin_position, p_origin_normal), 0.0)));
	vec3 bounce = vec3(0.0);
	if (near_origin > 0.0) {
		bounce = near_origin * ddgi_sample_direction(p_origin_position - ray_scene.camera_to_anchor, p_origin_normal, p_origin_view, p_normal, 0.0, DDGI_NO_VIEW_LIMIT).rgb;
	}
	if (near_origin < 1.0) {
		bounce += (1.0 - near_origin) * ddgi_sample_direction(p_position - ray_scene.camera_to_anchor, p_normal, -p_direction, p_normal, 0.0, p_hit_t * 0.5).rgb;
	}
	return bounce;
}
#endif

vec4 shade_hit(vec3 p_origin, vec3 p_direction, RaySceneHit hit, uint p_seed) {
	RaySceneMaterial material = ray_scene_hit_material(hit);
	bool two_sided = hit.blend || bool(material.flags & RAY_SCENE_MATERIAL_TWO_SIDED);
	if (hit.backface && !two_sided) {
		return vec4(0.0, 0.0, 0.0, -hit.t);
	}
	if (bool(material.flags & RAY_SCENE_MATERIAL_SKY_PORTAL)) {
#ifdef RAY_SCENE_PORTAL_SKY
		vec3 portal_radiance = material.emission * RAY_SCENE_SHADE_EMISSION_EXPOSURE + material.albedo * RAY_SCENE_PORTAL_SKY(p_direction);
#else
		vec3 portal_radiance = material.emission * RAY_SCENE_SHADE_EMISSION_EXPOSURE;
#endif
		return vec4(min(portal_radiance, vec3(RAY_SCENE_SHADE_MAX_RADIANCE)), hit.t);
	}

	vec3 normal = ray_scene_hit_normal(hit);
	if (hit.backface) {
		normal = -normal;
	}
	vec3 position = p_origin + p_direction * hit.t;
#ifndef RAY_SCENE_REPLAY
	if (ray_scene.sharc_capacity > 0u) {
		bool sharc_refresh = (((p_seed ^ (ray_scene.sharc_frame * 0x9e3779b9u)) & 3u) == 0u);
		if (!sharc_refresh) {
			vec3 sharc_rad;
			float sharc_samples;
			if (ray_scene_sharc_query(position, normal, sharc_rad, sharc_samples) && sharc_samples >= 4.0) {
				return vec4(min(sharc_rad, vec3(RAY_SCENE_SHADE_MAX_RADIANCE)), hit.t);
			}
		}
	}
#endif
	float bias = 0.01 + hit.t * 0.001;
	vec3 direct_irradiance = gi_hit_direct_light(position, normal, bias, RAY_SCENE_SHADE_MAX_DISTANCE, p_seed);
	vec3 bounce_irradiance = vec3(0.0);
	if (RAY_SCENE_SHADE_BOUNCE_ENERGY > 0.0) {
		vec3 bounce = vec3(0.0);
#ifdef MODE_SURFEL_TRACE
		SurfelLookup lookup = surfel_lookup(position, normal, SURFEL_INVALID);
		float surfel_weight = surfel_blend(lookup);
		if (surfel_weight < 1.0) {
			bounce = ray_scene_shade_near_origin_bounce(position, normal, p_direction, hit.t, origin_surfel_position, origin_surfel_normal, origin_surfel_normal);
			bounce = mix(bounce, surfel_eval_irradiance(lookup.sh_r, lookup.sh_g, lookup.sh_b, normal), surfel_weight);
		} else {
			bounce = surfel_eval_irradiance(lookup.sh_r, lookup.sh_g, lookup.sh_b, normal);
		}
#elif defined(RAY_SCENE_SHADE_NEAR_ORIGIN)
		bounce = ray_scene_shade_near_origin_bounce(position, normal, p_direction, hit.t, origin_receiver_position, origin_receiver_normal, origin_receiver_view);
#else
		bounce = ddgi_sample_direction(position - ray_scene.camera_to_anchor, normal, -p_direction, normal, 0.0, hit.t * 0.5).rgb;
#endif
		bounce_irradiance = bounce * RAY_SCENE_SHADE_BOUNCE_ENERGY;
	}
	vec3 surface_radiance = (ray_scene.pbr_secondary_hits != 0u)
			? ray_scene_eval_pbr_secondary(material, normal, -p_direction, direct_irradiance, bounce_irradiance)
			: material.albedo * (direct_irradiance + bounce_irradiance);
	vec3 radiance = ray_scene_hit_emission(hit, position) * RAY_SCENE_SHADE_EMISSION_EXPOSURE + surface_radiance;
	vec3 final_radiance = min(radiance, vec3(RAY_SCENE_SHADE_MAX_RADIANCE));
	if (ray_scene.sharc_capacity > 0u) {
		ray_scene_sharc_update(position, normal, final_radiance);
	}
	return vec4(final_radiance, hit.t);
}

#endif

#endif
