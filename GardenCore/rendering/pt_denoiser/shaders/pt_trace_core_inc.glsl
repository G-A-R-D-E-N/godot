#define PT_FLAG_SHARC (1u << 0u)
#define PT_FLAG_RESTIR (1u << 1u)
#define PT_FLAG_HAS_PT_SIGNALS (1u << 2u)
#define PT_FLAG_SKY_MODE_COLOR (1u << 3u)
#define PT_FLAG_SKY_MODE_SKY (1u << 4u)
#define PT_FLAG_SKY_ORIENTATION_SIGN (1u << 5u)
#define PT_FLAG_UNIFIED_DIRECT (1u << 7u)

#define PT_MISS_DISTANCE 65504.0
#define PT_MAX_RADIANCE 60000.0
#define PT_MAX_ANALYTICAL_LIGHTS 16u

struct PtRestirReservoir {
	vec4 pos_dist;
	vec4 norm_phat;
	vec4 rad_m;
	vec4 meta;
};

layout(set = 0, binding = 0) uniform texture2D depth_tex;
layout(set = 0, binding = 1) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 2) uniform texture2D diffuse_albedo_tex;
layout(set = 0, binding = 3) uniform texture2D specular_f0_rough_tex;
layout(set = 0, binding = 4) uniform sampler nearest_sampler;
layout(rgba16f, set = 0, binding = 5) uniform restrict image2D out_diffuse_rad_dist;
layout(rgba16f, set = 0, binding = 6) uniform restrict image2D out_specular_rad_dist;

layout(set = 0, binding = 7, std140) uniform PtTraceParams {
	mat4 inv_proj;
	mat4 inv_view;
	vec2 inv_size;
	uint width;
	uint height;
	uint frame_index;
	uint max_bounces;
	uint flags;
	float sky_energy;
	vec3 sky_color_or_orientation;
	float emission_exposure;
	vec2 sky_border_size;
	float ray_bias;
	float max_distance;
	vec4 cloud_shadow_u;
	vec4 cloud_shadow_v;
	vec4 cloud_shadow_params;
}
params;

layout(set = 0, binding = 8, std430) restrict writeonly buffer PtInitialReservoirs {
	PtRestirReservoir data[];
}
initial_reservoirs;

layout(rgba16f, set = 0, binding = 9) uniform restrict image2D composite_color_img;

vec3 pt_sanitize_rad(vec3 p_v) {
	if (any(isnan(p_v)) || any(isinf(p_v))) {
		return vec3(0.0);
	}
	return clamp(p_v, vec3(0.0), vec3(PT_MAX_RADIANCE));
}

float pt_decode_roughness(float p_raw_a) {
	float r = p_raw_a > 0.5 ? (1.0 - p_raw_a) : p_raw_a;
	return clamp(r / (127.0 / 255.0), 0.02, 1.0);
}

void pt_load_primary_albedo_f0(ivec2 p_px, vec2 p_uv, float p_roughness, out vec3 r_albedo, out vec3 r_f0) {
	if ((params.flags & PT_FLAG_HAS_PT_SIGNALS) != 0u) {
		r_albedo = clamp(textureLod(sampler2D(diffuse_albedo_tex, nearest_sampler), p_uv, 0.0).rgb, vec3(0.03), vec3(1.0));
		r_f0 = clamp(textureLod(sampler2D(specular_f0_rough_tex, nearest_sampler), p_uv, 0.0).rgb, vec3(0.02), vec3(1.0));
		return;
	}
	vec3 c = max(imageLoad(composite_color_img, p_px).rgb, vec3(0.0));
	if (any(isnan(c)) || any(isinf(c))) {
		c = vec3(0.5);
	}
	float peak = max(c.r, max(c.g, c.b));
	r_albedo = clamp(c / (1.0 + peak), vec3(0.03), vec3(1.0));
	r_f0 = mix(vec3(0.04), clamp(r_albedo, vec3(0.04), vec3(1.0)), clamp((1.0 - p_roughness) * 0.25, 0.0, 0.25));
}

#if defined(MODE_TRACE) || defined(MODE_TRACE_DIRECT) || defined(MODE_TRACE_DIFFUSE) || defined(MODE_TRACE_SPECULAR)

#include "../../../../servers/rendering/renderer_rd/shaders/oct_inc.glsl"

#define RAY_SCENE_SET 1
#define RAY_SCENE_HIT_SHADE_PT_ONLY
layout(set = 2, binding = 3, std430) restrict readonly buffer PtDirectExcludes {
	uvec2 data[];
}
pt_direct_excludes;
#define RAY_SCENE_EXCLUDE
uint exclude_first = 0u;
uint exclude_count = 0u;
bool ray_scene_excluded(uint p_material) {
	for (uint i = 0u; i < exclude_count; i++) {
		uvec2 entry = pt_direct_excludes.data[exclude_first + i];
		if (p_material - entry.x < entry.y) {
			return true;
		}
	}
	return false;
}
#include "../../gi_stack/shaders/ray_scene_inc.glsl"
#include "pt_pbr_bsdf_inc.glsl"

#ifdef USE_RADIANCE_OCTMAP_ARRAY
layout(set = 2, binding = 0) uniform texture2DArray sky_radiance;
#else
layout(set = 2, binding = 0) uniform texture2D sky_radiance;
#endif
layout(set = 2, binding = 1) uniform sampler sky_sampler;
layout(set = 2, binding = 2, std430) restrict readonly buffer PtDirectLightEnergies {
	vec4 data[];
}
pt_direct_energies;
layout(set = 2, binding = 4, std430) restrict readonly buffer PtEmitterCdf {
	float data[];
}
pt_emitter_cdf;
layout(set = 2, binding = 5) uniform texture2D cloud_shadow_tex;
layout(set = 2, binding = 6) uniform sampler cloud_shadow_sampler;

float pt_eval_cloud_shadow(vec3 p_anchor_pos) {
	if (params.cloud_shadow_params.x <= 0.0) {
		return 1.0;
	}
	vec3 cam_rel = p_anchor_pos - ray_scene.camera_to_anchor;
	vec2 cuv = vec2(dot(params.cloud_shadow_u.xyz, cam_rel) + params.cloud_shadow_u.w, dot(params.cloud_shadow_v.xyz, cam_rel) + params.cloud_shadow_v.w);
	float cmask = max(textureLod(sampler2D(cloud_shadow_tex, cloud_shadow_sampler), cuv, 0.0).r, 0.0);
	return mix(1.0, pow(cmask, params.cloud_shadow_params.y), params.cloud_shadow_params.x);
}

uint pt_sample_emitter_cdf(float p_u, uint p_count, out float r_tri_prob) {
	float total_p = pt_emitter_cdf.data[p_count];
	if (!(total_p > 1e-8)) {
		r_tri_prob = 1.0 / float(p_count);
		return min(uint(p_u * float(p_count)), p_count - 1u);
	}
	float target = p_u * total_p;
	uint lo = 0u;
	uint hi = p_count;
	for (uint step = 0u; step < 20u; step++) {
		if (lo + 1u >= hi) {
			break;
		}
		uint mid = (lo + hi) >> 1u;
		if (pt_emitter_cdf.data[mid] <= target) {
			lo = mid;
		} else {
			hi = mid;
		}
	}
	r_tri_prob = max(pt_emitter_cdf.data[lo + 1u] - pt_emitter_cdf.data[lo], 0.0) / total_p;
	return lo;
}

uint pt_rng_step(inout uint r_state) {
	r_state = r_state * 747796405u + 2891336453u;
	uint word = ((r_state >> ((r_state >> 28u) + 4u)) ^ r_state) * 277803737u;
	return (word >> 22u) ^ word;
}

float pt_rng_float(inout uint r_state) {
	return float(pt_rng_step(r_state) >> 8u) * (1.0 / 16777216.0);
}

vec3 pt_rng_vec3(inout uint r_state) {
	return vec3(pt_rng_float(r_state), pt_rng_float(r_state), pt_rng_float(r_state));
}

vec3 pt_sample_sky(vec3 p_dir) {
	if ((params.flags & PT_FLAG_SKY_MODE_SKY) != 0u) {
		float sky_sign = (params.flags & PT_FLAG_SKY_ORIENTATION_SIGN) != 0u ? 1.0 : -1.0;
		vec3 qv = params.sky_color_or_orientation;
		vec4 q = vec4(qv, sky_sign * sqrt(max(0.0, 1.0 - dot(qv, qv))));
		vec3 sd = cross(q.xyz, p_dir);
		sd = p_dir + ((sd * q.w) + cross(q.xyz, sd)) * 2.0;
#ifdef USE_RADIANCE_OCTMAP_ARRAY
		return pt_sanitize_rad(textureLod(sampler2DArray(sky_radiance, sky_sampler), vec3(vec3_to_oct_with_border(sd, params.sky_border_size), 0.0), 0.0).rgb * params.sky_energy);
#else
		return pt_sanitize_rad(textureLod(sampler2D(sky_radiance, sky_sampler), vec3_to_oct_with_border(sd, params.sky_border_size), 0.0).rgb * params.sky_energy);
#endif
	}
	if ((params.flags & PT_FLAG_SKY_MODE_COLOR) != 0u) {
		return pt_sanitize_rad(params.sky_color_or_orientation * params.sky_energy);
	}
	return vec3(0.0);
}

bool pt_trace_shadow(vec3 p_origin, vec3 p_dir, float p_dist, uint p_mask, uint p_seed) {
	float min_dist = max(params.ray_bias * 2.0, 1e-3);
	if (p_dist <= min_dist || !ray_scene_finite(p_origin) || !ray_scene_finite(p_dir)) {
		return true;
	}
	float dlen = length(p_dir);
	if (dlen < 0.5) {
		return true;
	}
	float t_max = max(p_dist - params.ray_bias, 1e-4);
	RaySceneHit shadow;
	return !ray_scene_trace_masked_near(p_origin, p_dir / dlen, t_max, true, true, 0u, p_mask, p_seed, 0.25, shadow);
}

bool pt_eval_light_geom(RaySceneLight p_light, vec3 p_pos, inout uint r_rng, out vec3 r_to_light, out float r_dist, out float r_atten) {
	r_to_light = vec3(0.0);
	r_dist = params.max_distance;
	r_atten = 1.0;
	if (p_light.type == RAY_SCENE_LIGHT_DIRECTIONAL) {
		vec3 base_dir = -p_light.direction;
		if (length(base_dir) <= 0.5) {
			return false;
		}
		if (p_light.area > 1e-5) {
			vec3 up = abs(base_dir.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
			vec3 t = normalize(cross(up, base_dir));
			vec3 b = cross(base_dir, t);
			float r = p_light.area * sqrt(pt_rng_float(r_rng));
			float phi = 6.2831853 * pt_rng_float(r_rng);
			r_to_light = normalize(base_dir + (t * cos(phi) + b * sin(phi)) * r);
		} else {
			r_to_light = base_dir;
		}
		r_atten = pt_eval_cloud_shadow(p_pos);
		return true;
	}
	if (p_light.type == RAY_SCENE_LIGHT_AREA) {
		vec3 offset = p_pos - p_light.position;
		if (dot(p_light.direction, offset) <= 0.0) {
			return false;
		}
		vec2 ru = vec2(pt_rng_float(r_rng), pt_rng_float(r_rng)) * 2.0 - 1.0;
		vec3 rel = p_light.position + p_light.half_a * ru.x + p_light.half_b * ru.y - p_pos;
		r_dist = length(rel);
		if (r_dist <= params.ray_bias * 2.0) {
			return false;
		}
		r_to_light = rel / r_dist;
		vec2 ext = max(vec2(dot(p_light.half_a, p_light.half_a), dot(p_light.half_b, p_light.half_b)), vec2(1e-12));
		vec2 cl = clamp(vec2(dot(offset, p_light.half_a), dot(offset, p_light.half_b)) / ext, -1.0, 1.0);
		float cd = length(offset - p_light.half_a * cl.x - p_light.half_b * cl.y);
		float win = ray_scene_omni_attenuation(cd, p_light.inv_radius, p_light.attenuation) * cd * cd;
		r_atten = win * p_light.area * max(dot(-r_to_light, p_light.direction), 0.0) / max(r_dist * r_dist, 1e-8);
		return r_atten > 0.0;
	}
	vec3 rel = p_light.position - p_pos;
	r_dist = length(rel);
	if (r_dist <= params.ray_bias * 2.0) {
		return false;
	}
	r_to_light = rel / r_dist;
	r_atten = ray_scene_omni_attenuation(r_dist, p_light.inv_radius, p_light.attenuation);
	if (p_light.type == RAY_SCENE_LIGHT_SPOT) {
		float sc = max(dot(-r_to_light, p_light.direction), p_light.cos_spot_angle);
		float sr = max(1e-4, (1.0 - sc) / max(1.0 - p_light.cos_spot_angle, 1e-4));
		r_atten *= 1.0 - pow(sr, p_light.inv_spot_attenuation);
	}
	return r_atten > 0.0;
}

void pt_pick_emitter_candidate(RayScenePbrHit p_hit, vec3 p_wo, inout uint r_rng, inout vec3 r_val, inout vec3 r_dir, inout float r_dist, inout uint r_mask, inout float r_chosen_w, inout float r_total_w, inout bool r_chosen_is_emitter) {
	uint count = ray_scene_triangle_emitter_count();
	if (count == 0u) {
		return;
	}
	float tri_prob = 0.0;
	uint idx = pt_sample_emitter_cdf(pt_rng_float(r_rng), count, tri_prob);
	if (tri_prob <= 1e-12) {
		return;
	}
	RaySceneTriangleEmitter tri = ray_scene_triangle_emitter(idx);
	if ((tri.flags & RAY_SCENE_EMITTER_PROXIED) != 0u && ray_scene.proxy_emitters_traced == 0u) {
		return;
	}
	float su = sqrt(pt_rng_float(r_rng));
	float b1 = 1.0 - su;
	float b2 = pt_rng_float(r_rng) * su;
	vec3 emit_pos = tri.v0 * (1.0 - b1 - b2) + tri.v1 * b1 + tri.v2 * b2;
	vec3 cross_e = cross(tri.v1 - tri.v0, tri.v2 - tri.v0);
	float area = 0.5 * length(cross_e);
	if (area <= 1e-7) {
		return;
	}
	vec3 delta = emit_pos - p_hit.position;
	float dist2 = dot(delta, delta);
	float dist = sqrt(max(dist2, 0.0));
	if (dist <= params.ray_bias * 2.0) {
		return;
	}
	vec3 to_emit = delta / dist;
	float cos_emit = abs(dot(cross_e / (2.0 * area), -to_emit));
	if (cos_emit <= 1e-4) {
		return;
	}
	float bsdf_pdf = 0.0;
	vec3 f_cos = pt_bsdf_eval(p_hit, p_wo, to_emit, bsdf_pdf);
	vec2 uv = ray_scene_triangle_emitter_uv(tri.uv_index, vec3(b1, b2, 0.0));
	vec3 le = ray_scene_triangle_emitter_emission_texel(tri.material, uv) * ray_scene.emissive_exposure_normalization;
	float pdf_sa = (tri_prob * dist2) / max(area * cos_emit, 1e-8);
	float mis = pt_mis_weight(pdf_sa, bsdf_pdf);
	vec3 contrib = pt_sanitize_rad(f_cos * le * (mis / max(pdf_sa, 1e-8)));
	float w = dot(contrib, luminance_weights);
	if (w <= 1e-7) {
		return;
	}
	r_total_w += w;
	if (pt_rng_float(r_rng) * r_total_w < w) {
		r_val = contrib;
		r_dir = to_emit;
		r_dist = max(dist - 0.05, 0.0);
		r_mask = RAY_SCENE_ALL_CASTERS;
		r_chosen_w = w;
		r_chosen_is_emitter = true;
	}
}

vec3 pt_eval_unified_nee(RayScenePbrHit p_hit, vec3 p_wo, inout uint r_rng) {
	uint grid_start = 0u;
	bool grid_listed = false;
	uint prefix = ray_scene.light_grid_prefix;
	uint total = prefix + ray_scene_light_list(p_hit.position, grid_start, grid_listed);
	uint max_k = min(total, PT_MAX_ANALYTICAL_LIGHTS);
	uint stride = max_k > 0u ? ((total + max_k - 1u) / max_k) : 1u;
	uint offset = stride > 1u ? (pt_rng_step(r_rng) % stride) : 0u;
	float stride_scale = float(stride);

	vec3 chosen_val = vec3(0.0);
	vec3 chosen_dir = vec3(0.0);
	float chosen_dist = 0.0;
	uint chosen_mask = RAY_SCENE_ALL_CASTERS;
	float chosen_w = 0.0;
	float total_w = 0.0;
	bool chosen_is_emitter = false;
	vec3 f0 = max(mix(vec3(0.04), p_hit.albedo, p_hit.metallic), vec3(0.04));
	vec3 diff_proxy = p_hit.albedo * ((1.0 - p_hit.metallic) * PT_INV_PI);
	float rough_p = max(p_hit.roughness, 0.08);
	float a2_p = rough_p * rough_p;
	a2_p *= a2_p;
	bool has_trans = p_hit.transmission_weight > 1e-4;

	for (uint s = 0u; s < max_k; s++) {
		uint k = s * stride + offset;
		if (k >= total) {
			continue;
		}
		uint idx = (grid_listed && k >= prefix) ? ray_scene_light_grid_entries.data[grid_start + (k - prefix)] : k;
		RaySceneLight light = ray_scene_lights.data[idx];
		vec3 to_l;
		float dist;
		float atten;
		if (!pt_eval_light_geom(light, p_hit.position, r_rng, to_l, dist, atten)) {
			continue;
		}
		float raw_ndl = dot(p_hit.shading_normal, to_l);
		if (!has_trans && raw_ndl <= 1e-4) {
			continue;
		}
		float cos_term = has_trans ? abs(raw_ndl) : raw_ndl;
		if (cos_term <= 1e-4) {
			continue;
		}
		vec3 light_rad = light.color * (light.energy * atten * stride_scale);
		vec3 proxy_brdf;
		if (raw_ndl > 0.0) {
			vec3 h_vec = p_wo + to_l;
			float h_len2 = dot(h_vec, h_vec);
			float ndh = h_len2 > 1e-8 ? max(dot(p_hit.shading_normal, h_vec * inversesqrt(h_len2)), 0.0) : 0.0;
			float d_denom = ndh * ndh * (a2_p - 1.0) + 1.0;
			float spec_proxy = min(a2_p / (PT_PI * d_denom * d_denom + 1e-6), 16.0);
			proxy_brdf = diff_proxy + f0 * spec_proxy;
		} else {
			proxy_brdf = p_hit.albedo * ((1.0 - p_hit.metallic) * p_hit.transmission_weight * PT_INV_PI);
		}
		float w = dot(light_rad * proxy_brdf, luminance_weights) * cos_term;
		if (w <= 1e-7) {
			continue;
		}
		total_w += w;
		if (pt_rng_float(r_rng) * total_w < w) {
			chosen_val = light_rad;
			chosen_dir = to_l;
			chosen_dist = dist;
			chosen_mask = light.caster_mask;
			chosen_w = w;
			chosen_is_emitter = false;
		}
	}

	pt_pick_emitter_candidate(p_hit, p_wo, r_rng, chosen_val, chosen_dir, chosen_dist, chosen_mask, chosen_w, total_w, chosen_is_emitter);
	if (chosen_w <= 0.0) {
		return vec3(0.0);
	}
	vec3 shadow_origin = pt_offset_ray_origin(p_hit.position, p_hit.geom_normal, dot(chosen_dir, p_hit.geom_normal) < 0.0);
	if (!pt_trace_shadow(shadow_origin, chosen_dir, chosen_dist, chosen_mask, pt_rng_step(r_rng))) {
		return vec3(0.0);
	}
	if (!chosen_is_emitter) {
		float bsdf_pdf = 0.0;
		chosen_val = pt_bsdf_eval(p_hit, p_wo, chosen_dir, bsdf_pdf) * chosen_val;
	}
	return pt_sanitize_rad(chosen_val * (total_w / chosen_w));
}

void pt_store_empty_reservoir(uint p_idx) {
	if ((params.flags & PT_FLAG_RESTIR) == 0u) {
		return;
	}
	PtRestirReservoir empty_res;
	empty_res.pos_dist = vec4(0.0, 0.0, 0.0, PT_MISS_DISTANCE);
	empty_res.norm_phat = vec4(0.0);
	empty_res.rad_m = vec4(0.0);
	empty_res.meta = vec4(0.0);
	initial_reservoirs.data[p_idx] = empty_res;
}

vec3 pt_clamp_firefly(vec3 p_rad, float p_max_luma) {
	vec3 r = pt_sanitize_rad(p_rad);
	float lum = dot(r, luminance_weights);
	if (lum > p_max_luma && lum > 1e-6) {
		float compressed = p_max_luma * (1.0 + log(1.0 + (lum - p_max_luma) / p_max_luma));
		r *= min(compressed, p_max_luma * 1.5) / lum;
	}
	return r;
}

void pt_eval_primary_direct_lobe(vec3 p_n, vec3 p_wo, vec3 p_wi, vec3 p_f0, float p_rough, vec3 p_light_rad, out vec3 r_diff, out vec3 r_spec) {
	r_diff = vec3(0.0);
	r_spec = vec3(0.0);
	float ndl = dot(p_n, p_wi);
	if (ndl <= 1e-4) {
		return;
	}
	float ndv = max(dot(p_n, p_wo), 1e-4);
	vec3 h_vec = p_wo + p_wi;
	float h_len = length(h_vec);
	if (h_len <= 1e-5) {
		return;
	}
	h_vec /= h_len;
	float ndh = max(dot(p_n, h_vec), 0.0);
	float vdh = max(dot(p_wo, h_vec), 0.0);
	float alpha = max(p_rough * p_rough, PT_MIN_ALPHA);
	vec3 f_dielectric = pt_fresnel_schlick(vdh, vec3(0.04));
	vec3 fresnel = pt_fresnel_schlick(vdh, p_f0);
	float d_term = pt_d_ggx(ndh, alpha);
	float g_term = pt_g2_ggx(ndv, ndl, alpha);
	r_diff = pt_sanitize_rad(((vec3(1.0) - f_dielectric) * PT_INV_PI * ndl) * p_light_rad);
	vec3 f_ratio = fresnel / max(p_f0, vec3(0.02));
	r_spec = pt_sanitize_rad((d_term * g_term / max(4.0 * ndv, 1e-5)) * f_ratio * p_light_rad);
}

bool pt_trace_direct_shadow(vec3 p_origin, vec3 p_dir, float p_dist, float p_clear, float p_radius, uint p_flags, uint p_mask, inout uint r_rng) {
	if ((p_flags & 1u) == 0u) {
		return true;
	}
	float clear = max(p_clear, max(p_radius, 0.0));
	if (clear > 0.0 && p_dist <= clear) {
		return true;
	}
	vec3 dir = p_dir;
	float reach = p_dist - clear;
	if (p_radius > 0.0 && p_dist > p_radius) {
		float sin_max = clamp(p_radius / p_dist, 0.0, 0.999);
		float cos_max = sqrt(max(1.0 - sin_max * sin_max, 0.0));
		float cos_theta = mix(cos_max, 1.0, pt_rng_float(r_rng));
		float sin_theta = sqrt(max(1.0 - cos_theta * cos_theta, 0.0));
		float phi = 2.0 * PT_PI * pt_rng_float(r_rng);
		vec3 side = abs(p_dir.y) < 0.99 ? normalize(cross(p_dir, vec3(0.0, 1.0, 0.0))) : normalize(cross(p_dir, vec3(1.0, 0.0, 0.0)));
		vec3 up = cross(p_dir, side);
		dir = normalize(side * (cos(phi) * sin_theta) + up * (sin(phi) * sin_theta) + p_dir * cos_theta);
		reach = p_dist * cos_theta - sqrt(max(clear * clear - p_dist * p_dist * sin_theta * sin_theta, 0.0));
	}
	if (reach <= max(params.ray_bias * 2.0, 1e-3)) {
		return true;
	}
	uint ex = p_flags >> 1u;
	exclude_first = ex >> 3u;
	exclude_count = ex & 7u;
	bool unoccluded = pt_trace_shadow(p_origin, dir, reach, p_mask, pt_rng_step(r_rng));
	exclude_count = 0u;
	return unoccluded;
}

void pt_eval_primary_direct(RayScenePbrHit p_hit, vec3 p_wo, vec3 p_geom_n, float p_cam_len, vec3 p_f0, float p_backlight, inout uint r_rng, out vec3 r_dir_diff, out vec3 r_dir_spec) {
	float sbias = max(params.ray_bias, 0.015);
	float bbias = max(sbias * 4.0, 0.08);
	float term_scale = clamp(p_cam_len * 0.025, 0.05, 0.55);
	vec3 sun_diff = vec3(0.0);
	vec3 sun_spec = vec3(0.0);
	uint prefix = ray_scene.light_grid_prefix;
	uint dir_cap = min(prefix, 8u);
	for (uint k = 0u; k < dir_cap; k++) {
		RaySceneLight light = ray_scene_lights.data[k];
		if (light.type != RAY_SCENE_LIGHT_DIRECTIONAL) {
			continue;
		}
		vec4 dm = pt_direct_energies.data[k];
		float direct_e = dm.x;
		if (direct_e <= 1e-7) {
			continue;
		}
		vec3 to_l;
		float dist;
		float atten;
		if (!pt_eval_light_geom(light, p_hit.position, r_rng, to_l, dist, atten)) {
			continue;
		}
		float raw_ndl = dot(p_hit.shading_normal, to_l);
		bool is_back = (raw_ndl < -1e-4 && p_backlight > 1e-4);
		if (raw_ndl <= 1e-4 && !is_back) {
			continue;
		}
		float g_ndl = dot(is_back ? -p_geom_n : p_geom_n, to_l);
		float term_gap = max((is_back ? -raw_ndl : raw_ndl) - g_ndl, 0.0);
		float term_off = term_gap > 0.02 ? clamp(term_gap * term_scale, 0.0, 0.45) : 0.0;
		vec3 s_orig = is_back ? (p_hit.position - p_geom_n * (bbias + term_off)) : (p_hit.position + p_geom_n * (sbias + term_off) + p_hit.shading_normal * (sbias * 0.5));
		if (!pt_trace_direct_shadow(s_orig, to_l, dist, 0.0, 0.0, floatBitsToUint(dm.w), light.caster_mask, r_rng)) {
			continue;
		}
		if (is_back) {
			sun_diff += pt_sanitize_rad((p_backlight * PT_INV_PI * (-raw_ndl)) * light.color * (direct_e * atten));
		} else {
			vec3 ld;
			vec3 ls;
			pt_eval_primary_direct_lobe(p_hit.shading_normal, p_wo, to_l, p_f0, p_hit.roughness, light.color * (direct_e * atten), ld, ls);
			sun_diff += ld;
			sun_spec += ls;
		}
	}

	vec3 loc_diff = vec3(0.0);
	vec3 loc_spec = vec3(0.0);
	uint grid_start = 0u;
	bool grid_listed = false;
	uint local_count = ray_scene_light_list(p_hit.position, grid_start, grid_listed);
	bool fallback_prefix = (local_count == 0u && prefix > 0u);
	uint eff_local = fallback_prefix ? prefix : local_count;
	if (eff_local > 0u) {
		uint max_k = min(eff_local, PT_MAX_ANALYTICAL_LIGHTS);
		uint stride = (eff_local + max_k - 1u) / max_k;
		float stride_scale = float(stride);
		vec3 diff_proxy = p_hit.albedo * PT_INV_PI;
		float rough_p = max(p_hit.roughness, 0.08);
		float a2_p = rough_p * rough_p;
		a2_p *= a2_p;

		uint offset = stride > 1u ? (pt_rng_step(r_rng) % stride) : 0u;
		vec3 chosen_val = vec3(0.0);
		vec3 chosen_dir = vec3(0.0);
		float chosen_dist = 0.0;
		float chosen_clear = 0.0;
		float chosen_radius = 0.0;
		uint chosen_flags = 1u;
		uint chosen_mask = RAY_SCENE_ALL_CASTERS;
		bool chosen_back = false;
		float chosen_w = 0.0;
		float total_w = 0.0;
		for (uint s = 0u; s < max_k; s++) {
			uint lk = s * stride + offset;
			if (lk >= eff_local) {
				continue;
			}
			uint idx = fallback_prefix ? lk : (grid_listed ? ray_scene_light_grid_entries.data[grid_start + lk] : (prefix + lk));
			RaySceneLight light = ray_scene_lights.data[idx];
			if (light.type == RAY_SCENE_LIGHT_DIRECTIONAL) {
				continue;
			}
			vec4 dm = pt_direct_energies.data[idx];
			float direct_e = dm.x;
			if (direct_e <= 1e-7) {
				continue;
			}
			vec3 to_l;
			float dist;
			float atten;
			if (!pt_eval_light_geom(light, p_hit.position, r_rng, to_l, dist, atten)) {
				continue;
			}
			float raw_ndl = dot(p_hit.shading_normal, to_l);
			bool is_back = (raw_ndl < -1e-4 && p_backlight > 1e-4);
			if (raw_ndl <= 1e-4 && !is_back) {
				continue;
			}
			vec3 light_rad = light.color * (direct_e * atten * stride_scale);
			float w;
			if (is_back) {
				w = dot(light_rad * diff_proxy, luminance_weights) * (-raw_ndl) * p_backlight;
			} else {
				vec3 h_vec = p_wo + to_l;
				float h_len2 = dot(h_vec, h_vec);
				float ndh = h_len2 > 1e-8 ? max(dot(p_hit.shading_normal, h_vec * inversesqrt(h_len2)), 0.0) : 0.0;
				float d_denom = ndh * ndh * (a2_p - 1.0) + 1.0;
				float spec_proxy = min(a2_p / (PT_PI * d_denom * d_denom + 1e-6), 16.0);
				w = dot(light_rad * (diff_proxy + p_f0 * spec_proxy), luminance_weights) * raw_ndl;
			}
			if (w <= 1e-7) {
				continue;
			}
			total_w += w;
			if (pt_rng_float(r_rng) * total_w < w) {
				chosen_val = light_rad;
				chosen_dir = to_l;
				chosen_dist = dist;
				chosen_clear = dm.y;
				chosen_radius = dm.z;
				chosen_flags = floatBitsToUint(dm.w);
				chosen_mask = light.caster_mask;
				chosen_back = is_back;
				chosen_w = w;
			}
		}
		vec3 loc_orig = chosen_back ? (p_hit.position - p_geom_n * bbias) : (p_hit.position + p_geom_n * sbias);
		if (chosen_w > 0.0 && pt_trace_direct_shadow(loc_orig, chosen_dir, chosen_dist, chosen_clear, chosen_radius, chosen_flags, chosen_mask, r_rng)) {
			if (chosen_back) {
				float bcos = max(-dot(p_hit.shading_normal, chosen_dir), 0.0);
				loc_diff += pt_sanitize_rad((p_backlight * PT_INV_PI * bcos) * chosen_val * (total_w / chosen_w));
			} else {
				vec3 ld;
				vec3 ls;
				pt_eval_primary_direct_lobe(p_hit.shading_normal, p_wo, chosen_dir, p_f0, p_hit.roughness, chosen_val * (total_w / chosen_w), ld, ls);
				loc_diff += ld;
				loc_spec += ls;
			}
		}
	}
	uint tri_count = ray_scene_triangle_emitter_count();
	if (tri_count > 0u) {
		vec3 diff_proxy = p_hit.albedo * PT_INV_PI;
		vec3 e_val = vec3(0.0);
		vec3 e_dir = vec3(0.0);
		vec3 e_pos = vec3(0.0);
		bool e_back = false;
		float e_chosen_w = 0.0;
		float e_total_w = 0.0;
		float sun_luma = dot(sun_diff * p_hit.albedo, luminance_weights);
		uint emit_cands = sun_luma > 0.05 ? 2u : 4u;
		float inv_emit_cands = 1.0 / float(emit_cands);
		for (uint ec = 0u; ec < emit_cands; ec++) {
			float tri_prob = 0.0;
			uint tidx = pt_sample_emitter_cdf(pt_rng_float(r_rng), tri_count, tri_prob);
			if (tri_prob <= 1e-12) {
				continue;
			}
			RaySceneTriangleEmitter tri = ray_scene_triangle_emitter(tidx);
			if ((tri.flags & RAY_SCENE_EMITTER_PROXIED) != 0u && ray_scene.proxy_emitters_traced == 0u) {
				continue;
			}
			float su = sqrt(pt_rng_float(r_rng));
			float b1 = 1.0 - su;
			float b2 = pt_rng_float(r_rng) * su;
			vec3 emit_pos = tri.v0 * (1.0 - b1 - b2) + tri.v1 * b1 + tri.v2 * b2;
			vec3 cross_e = cross(tri.v1 - tri.v0, tri.v2 - tri.v0);
			float area = 0.5 * length(cross_e);
			if (area <= 1e-7) {
				continue;
			}
			vec3 delta = emit_pos - p_hit.position;
			float dist2 = dot(delta, delta);
			float dist = sqrt(max(dist2, 0.0));
			if (dist <= params.ray_bias * 2.0) {
				continue;
			}
			vec3 to_emit = delta / dist;
			float raw_ndl = dot(p_hit.shading_normal, to_emit);
			bool is_back = (raw_ndl < -1e-4 && p_backlight > 1e-4);
			if (raw_ndl <= 1e-4 && !is_back) {
				continue;
			}
			float cos_emit = abs(dot(cross_e / (2.0 * area), -to_emit));
			if (cos_emit <= 1e-4) {
				continue;
			}
			vec2 tuv = ray_scene_triangle_emitter_uv(tri.uv_index, vec3(b1, b2, 0.0));
			vec3 le = ray_scene_triangle_emitter_emission_texel(tri.material, tuv) * ray_scene.emissive_exposure_normalization;
			float pdf_sa = (tri_prob * dist2) / max(area * cos_emit, 1e-8);
			vec3 emit_rad = pt_sanitize_rad(le / max(pdf_sa, 1e-8));
			float w = dot(emit_rad * diff_proxy, luminance_weights) * (is_back ? ((-raw_ndl) * p_backlight) : raw_ndl);
			if (w <= 1e-7) {
				continue;
			}
			e_total_w += w;
			if (pt_rng_float(r_rng) * e_total_w < w) {
				e_val = emit_rad;
				e_dir = to_emit;
				e_pos = emit_pos;
				e_back = is_back;
				e_chosen_w = w;
			}
		}
		if (e_chosen_w > 0.0 && (sun_luma <= 1e-4 || (e_total_w * inv_emit_cands) >= 0.002 * sun_luma)) {
			vec3 e_orig = e_back ? (p_hit.position - p_geom_n * bbias) : (p_hit.position + p_geom_n * sbias + p_hit.shading_normal * (sbias * 0.5));
			vec3 e_to = e_pos - e_orig;
			float e_sdist = length(e_to);
			if (e_sdist > params.ray_bias * 2.0 && pt_trace_shadow(e_orig, e_to / e_sdist, max(e_sdist - 0.05, 0.0), RAY_SCENE_ALL_CASTERS, pt_rng_step(r_rng))) {
				if (e_back) {
					float bcos = max(-dot(p_hit.shading_normal, e_dir), 0.0);
					loc_diff += pt_sanitize_rad((p_backlight * PT_INV_PI * bcos) * e_val * (e_total_w * inv_emit_cands / e_chosen_w));
				} else {
					vec3 ld;
					vec3 ls;
					pt_eval_primary_direct_lobe(p_hit.shading_normal, p_wo, e_dir, p_f0, p_hit.roughness, e_val * (e_total_w * inv_emit_cands / e_chosen_w), ld, ls);
					loc_diff += ld;
				}
			}
		}
	}

	r_dir_diff = pt_sanitize_rad(sun_diff + pt_clamp_firefly(loc_diff, 48.0));
	r_dir_spec = pt_sanitize_rad(sun_spec + pt_clamp_firefly(loc_spec, 48.0));
}

#include "pt_trace_passes_inc.glsl"
