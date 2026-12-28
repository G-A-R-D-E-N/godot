#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std140) uniform Params {
	mat4 clip_to_prev_clip;
	vec2 inv_size;
	uint width;
	uint height;
	uint history_valid;
	float max_accum_frames;
	float disocclusion_normal_cos;
	float disocclusion_depth_rel;
	float firefly_clamp_k;
	float fast_history_weight;
	uint use_matrices;
	float pad1;
}
params;

layout(set = 0, binding = 1) uniform sampler linear_sampler;
layout(set = 0, binding = 2) uniform sampler nearest_sampler;
layout(set = 0, binding = 3) uniform texture2D raw_diffuse_tex;
layout(set = 0, binding = 4) uniform texture2D raw_specular_tex;
layout(set = 0, binding = 5) uniform texture2D depth_tex;
layout(set = 0, binding = 6) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 7) uniform texture2D primary_mv_tex;
layout(set = 0, binding = 8) uniform texture2D specular_mv_tex;
layout(set = 0, binding = 9) uniform texture2D prev_diffuse_tex;
layout(set = 0, binding = 10) uniform texture2D prev_specular_tex;
layout(set = 0, binding = 11) uniform texture2D prev_moments_tex;
layout(set = 0, binding = 12) uniform texture2D prev_normal_roughness_tex;
layout(set = 0, binding = 13, rgba16f) uniform restrict writeonly image2D out_diffuse;
layout(set = 0, binding = 14, rgba16f) uniform restrict writeonly image2D out_specular;
layout(set = 0, binding = 15, rgba16f) uniform restrict writeonly image2D out_moments;

float luma(vec3 p_c) {
	return dot(p_c, vec3(0.2126, 0.7152, 0.0722));
}

vec3 sanitize_rgb(vec3 p_c) {
	if (any(isnan(p_c)) || any(isinf(p_c))) {
		return vec3(0.0);
	}
	return max(p_c, vec3(0.0));
}

vec3 decode_normal(vec3 p_enc) {
	vec3 n = p_enc * 2.0 - 1.0;
	float len = length(n);
	return len > 1e-4 ? (n / len) : vec3(0.0, 0.0, 1.0);
}

float decode_roughness(float p_enc) {
	float r = p_enc > 0.5 ? (1.0 - p_enc) : p_enc;
	return clamp(r / (127.0 / 255.0), 0.0, 1.0);
}

vec3 karis_compress(vec3 p_c) {
	return p_c / (1.0 + luma(p_c));
}

vec3 karis_expand(vec3 p_c) {
	return p_c / max(1.0 - luma(p_c), 1.0 / 65001.0);
}

void gather_neighborhood(texture2D p_tex, vec2 p_uv, out vec3 r_mean, out vec3 r_sigma) {
	vec3 m1 = vec3(0.0);
	vec3 m2 = vec3(0.0);
	for (int i = 0; i < 9; i++) {
		ivec2 off = ivec2((i % 3) - 1, (i / 3) - 1);
		vec2 suv = clamp(p_uv + vec2(off) * params.inv_size, vec2(0.0), vec2(1.0));
		vec3 s = karis_compress(sanitize_rgb(textureLod(sampler2D(p_tex, nearest_sampler), suv, 0.0).rgb));
		m1 += s;
		m2 += s * s;
	}
	r_mean = m1 * (1.0 / 9.0);
	r_sigma = sqrt(max(m2 * (1.0 / 9.0) - r_mean * r_mean, vec3(0.0)));
}

bool reproject_valid(vec2 p_prev_uv, float p_depth, vec3 p_normal, float p_rough, bool p_check_rough) {
	if (params.history_valid == 0u || any(isnan(p_prev_uv)) || any(isinf(p_prev_uv)) || p_prev_uv.x < 0.0 || p_prev_uv.x > 1.0 || p_prev_uv.y < 0.0 || p_prev_uv.y > 1.0) {
		return false;
	}
	float prev_depth = textureLod(sampler2D(prev_moments_tex, nearest_sampler), p_prev_uv, 0.0).b;
	if (isnan(prev_depth) || isinf(prev_depth)) {
		return false;
	}
	float depth_diff = abs(p_depth - prev_depth) / max(abs(p_depth), 1e-4);
	if (depth_diff > params.disocclusion_depth_rel) {
		return false;
	}
	vec4 prev_nr = textureLod(sampler2D(prev_normal_roughness_tex, nearest_sampler), p_prev_uv, 0.0);
	if (any(isnan(prev_nr)) || dot(p_normal, decode_normal(prev_nr.xyz)) < params.disocclusion_normal_cos) {
		return false;
	}
	if (p_check_rough && abs(p_rough - decode_roughness(prev_nr.a)) > 0.15) {
		return false;
	}
	return true;
}

vec4 accumulate_lobe(vec3 p_curr, vec3 p_mean, vec3 p_sigma, vec4 p_prev, float p_hist_len, float p_clamp_k, bool p_valid, out float r_new_len) {
	vec3 curr_c = karis_compress(p_curr);
	if (!p_valid) {
		r_new_len = 1.0;
		float init_var = max(luma(p_sigma * p_sigma), 1e-4);
		return vec4(p_curr, init_var);
	}
	vec3 prev_c = karis_compress(sanitize_rgb(p_prev.rgb));
	vec3 clamped_c = clamp(prev_c, p_mean - p_sigma * p_clamp_k, p_mean + p_sigma * p_clamp_k);
	float new_len = min(p_hist_len + 1.0, max(params.max_accum_frames, 1.0));
	float base_alpha = 1.0 / new_len;
	float luma_jump = abs(luma(curr_c) - luma(clamped_c));
	float alpha = clamp(mix(base_alpha, max(base_alpha, params.fast_history_weight), smoothstep(0.05, 0.35, luma_jump)), 0.02, 1.0);
	vec3 out_c = mix(clamped_c, curr_c, alpha);
	float inst_var = luma_jump * luma_jump;
	float out_var = mix(max(p_prev.a, 0.0), inst_var, max(alpha, 0.15));
	r_new_len = new_len;
	return vec4(karis_expand(out_c), max(out_var, 1e-5));
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;

	vec3 curr_diff = sanitize_rgb(textureLod(sampler2D(raw_diffuse_tex, nearest_sampler), uv, 0.0).rgb);
	vec3 curr_spec = sanitize_rgb(textureLod(sampler2D(raw_specular_tex, nearest_sampler), uv, 0.0).rgb);
	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	if (isnan(depth) || isinf(depth) || depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		imageStore(out_diffuse, px, vec4(curr_diff, 0.0));
		imageStore(out_specular, px, vec4(curr_spec, 0.0));
		imageStore(out_moments, px, vec4(0.0, 0.0, 0.0, luma(curr_diff)));
		return;
	}

	vec4 nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0);
	vec3 normal = decode_normal(nr.xyz);
	float roughness = decode_roughness(nr.a);

	vec3 diff_mean;
	vec3 diff_sigma;
	gather_neighborhood(raw_diffuse_tex, uv, diff_mean, diff_sigma);
	vec3 spec_mean;
	vec3 spec_sigma;
	gather_neighborhood(raw_specular_tex, uv, spec_mean, spec_sigma);

	vec2 mv_diff = textureLod(sampler2D(primary_mv_tex, nearest_sampler), uv, 0.0).xy;
	if (params.use_matrices != 0u && mv_diff == vec2(-1.0)) {
		// FSR2 leaves (-1, -1) on static geometry; rebuild camera motion from reverse-Z [0, 1] depth.
		vec4 prev_clip = params.clip_to_prev_clip * vec4(uv * 2.0 - 1.0, depth, 1.0);
		mv_diff = abs(prev_clip.w) > 1e-8 ? ((prev_clip.xy / prev_clip.w) * 0.5 + 0.5 - uv) : vec2(0.0);
	}
	vec2 mv_spec = textureLod(sampler2D(specular_mv_tex, nearest_sampler), uv, 0.0).xy;
	vec2 prev_uv_d = uv + mv_diff;
	vec2 prev_uv_s = uv + mv_spec;

	bool diff_ok = reproject_valid(prev_uv_d, depth, normal, roughness, false);
	bool spec_ok = reproject_valid(prev_uv_s, depth, normal, roughness, true);

	vec2 safe_uv_d = (any(isnan(prev_uv_d)) || any(isinf(prev_uv_d))) ? uv : clamp(prev_uv_d, vec2(0.0), vec2(1.0));
	vec2 safe_uv_s = (any(isnan(prev_uv_s)) || any(isinf(prev_uv_s))) ? uv : clamp(prev_uv_s, vec2(0.0), vec2(1.0));
	vec4 prev_diff = textureLod(sampler2D(prev_diffuse_tex, linear_sampler), safe_uv_d, 0.0);
	vec4 prev_spec = textureLod(sampler2D(prev_specular_tex, linear_sampler), safe_uv_s, 0.0);
	float prev_len_d = textureLod(sampler2D(prev_moments_tex, nearest_sampler), safe_uv_d, 0.0).r;
	float prev_len_s = textureLod(sampler2D(prev_moments_tex, nearest_sampler), safe_uv_s, 0.0).g;
	if (isnan(prev_len_d) || isinf(prev_len_d) || prev_len_d < 0.0) {
		prev_len_d = 0.0;
	}
	if (isnan(prev_len_s) || isinf(prev_len_s) || prev_len_s < 0.0) {
		prev_len_s = 0.0;
	}

	float spec_clamp_k = mix(params.firefly_clamp_k * 0.65, params.firefly_clamp_k, roughness);
	float new_len_d = 1.0;
	float new_len_s = 1.0;
	vec4 acc_diff = accumulate_lobe(curr_diff, diff_mean, diff_sigma, prev_diff, prev_len_d, params.firefly_clamp_k, diff_ok, new_len_d);
	vec4 acc_spec = accumulate_lobe(curr_spec, spec_mean, spec_sigma, prev_spec, prev_len_s, spec_clamp_k, spec_ok, new_len_s);

	imageStore(out_diffuse, px, acc_diff);
	imageStore(out_specular, px, acc_spec);
	imageStore(out_moments, px, vec4(new_len_d, new_len_s, depth, luma(acc_diff.rgb)));
}
