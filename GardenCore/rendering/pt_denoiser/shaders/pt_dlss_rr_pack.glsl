#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std140) uniform Params {
	mat4 clip_to_prev_clip;
	vec2 inv_size;
	uint width;
	uint height;
	uint has_emission;
	float max_radiance;
	uint use_matrices;
	uint additive;
}
params;

layout(set = 0, binding = 1) uniform sampler nearest_sampler;
#ifdef MODE_ADD_EMISSION
layout(set = 0, binding = 2) uniform texture2D emission_tex;
layout(set = 0, binding = 3, rgba16f) uniform restrict image2D out_hdr_color;
layout(set = 0, binding = 4) uniform texture2D dlss_out_tex;
layout(set = 0, binding = 5) uniform texture2D depth_tex;
layout(set = 0, binding = 6, std430) readonly buffer EvalStatus {
	uint eval_ok;
};
#else
layout(set = 0, binding = 2) uniform texture2D raw_diffuse_tex;
layout(set = 0, binding = 3) uniform texture2D raw_specular_tex;
layout(set = 0, binding = 4) uniform texture2D diffuse_albedo_tex;
layout(set = 0, binding = 5) uniform texture2D specular_f0_tex;
layout(set = 0, binding = 6) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 7) uniform texture2D depth_tex;
layout(set = 0, binding = 8) uniform texture2D primary_mv_tex;
layout(set = 0, binding = 9, rgba16f) uniform restrict writeonly image2D out_input_color;
layout(set = 0, binding = 10, rgba16f) uniform restrict writeonly image2D out_normals;
layout(set = 0, binding = 11, r16f) uniform restrict writeonly image2D out_roughness;
layout(set = 0, binding = 12, r16f) uniform restrict writeonly image2D out_spec_hit_dist;
layout(set = 0, binding = 13, rgba16f) uniform restrict writeonly image2D out_hdr_fallback;
layout(set = 0, binding = 14, rg16f) uniform restrict writeonly image2D out_mv;
#endif

vec3 sanitize_rgb(vec3 p_c, float p_max_r) {
	if (any(isnan(p_c)) || any(isinf(p_c))) {
		return vec3(0.0);
	}
	return clamp(p_c, vec3(0.0), vec3(p_max_r));
}

#ifndef MODE_ADD_EMISSION
vec3 decode_normal(vec3 p_enc) {
	vec3 n = p_enc * 2.0 - 1.0;
	float len = length(n);
	return len > 1e-4 ? (n / len) : vec3(0.0, 0.0, 1.0);
}

float decode_roughness(float p_enc) {
	float r = p_enc > 0.5 ? (1.0 - p_enc) : p_enc;
	return clamp(r / (127.0 / 255.0), 0.0, 1.0);
}
#endif

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;

#ifdef MODE_ADD_EMISSION
	if (eval_ok == 0u) {
		return;
	}
	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	if (isnan(depth) || isinf(depth) || depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		return;
	}
	vec4 orig = imageLoad(out_hdr_color, px);
	vec3 denoised = sanitize_rgb(textureLod(sampler2D(dlss_out_tex, nearest_sampler), uv, 0.0).rgb, params.max_radiance);
	vec3 em = params.has_emission != 0u ? sanitize_rgb(textureLod(sampler2D(emission_tex, nearest_sampler), uv, 0.0).rgb, params.max_radiance) : vec3(0.0);
	vec3 pt_rgb = sanitize_rgb(denoised + em, params.max_radiance);
	vec3 base_rgb = params.additive != 0u ? sanitize_rgb(orig.rgb, params.max_radiance) : vec3(0.0);
	imageStore(out_hdr_color, px, vec4(min(base_rgb + pt_rgb, vec3(params.max_radiance)), orig.a));
#else
	vec4 diff = textureLod(sampler2D(raw_diffuse_tex, nearest_sampler), uv, 0.0);
	vec4 spec = textureLod(sampler2D(raw_specular_tex, nearest_sampler), uv, 0.0);
	vec3 diff_alb = clamp(sanitize_rgb(textureLod(sampler2D(diffuse_albedo_tex, nearest_sampler), uv, 0.0).rgb, 1.0), vec3(0.0), vec3(1.0));
	vec3 spec_f0 = clamp(sanitize_rgb(textureLod(sampler2D(specular_f0_tex, nearest_sampler), uv, 0.0).rgb, 1.0), vec3(0.0), vec3(1.0));

	vec3 hdr = sanitize_rgb(diff.rgb * diff_alb + spec.rgb * spec_f0, params.max_radiance);

	vec4 nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0);
	vec3 normal = decode_normal(nr.xyz);
	float roughness = decode_roughness(nr.a);
	float hit_dist = (isnan(spec.a) || isinf(spec.a)) ? 0.0 : max(spec.a, 0.0);

	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	bool depth_ok = !isnan(depth) && !isinf(depth);
	vec2 mv = textureLod(sampler2D(primary_mv_tex, nearest_sampler), uv, 0.0).xy;
	if (mv == vec2(-1.0)) {
		if (params.use_matrices != 0u && depth_ok) {
			// FSR2 leaves (-1, -1) on static geometry; rebuild camera motion from reverse-Z [0, 1] depth.
			vec4 prev_clip = params.clip_to_prev_clip * vec4(uv * 2.0 - 1.0, depth, 1.0);
			mv = abs(prev_clip.w) > 1e-8 ? ((prev_clip.xy / prev_clip.w) * 0.5 + 0.5 - uv) : vec2(0.0);
		} else {
			mv = vec2(0.0);
		}
	}
	if (any(isnan(mv)) || any(isinf(mv))) {
		mv = vec2(0.0);
	}

	imageStore(out_input_color, px, vec4(hdr, 1.0));
	imageStore(out_hdr_fallback, px, vec4(hdr, 1.0));
	imageStore(out_normals, px, vec4(normal, 0.0));
	imageStore(out_roughness, px, vec4(roughness, 0.0, 0.0, 0.0));
	imageStore(out_spec_hit_dist, px, vec4(hit_dist, 0.0, 0.0, 0.0));
	imageStore(out_mv, px, vec4(mv, 0.0, 0.0));
#endif
}
