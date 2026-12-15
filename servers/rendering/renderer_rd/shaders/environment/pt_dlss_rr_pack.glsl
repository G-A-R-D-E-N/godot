#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std140) uniform Params {
	vec2 inv_size;
	uint width;
	uint height;
	uint has_emission;
	float max_radiance;
	uint pad0;
	uint pad1;
}
params;

layout(set = 0, binding = 1) uniform sampler nearest_sampler;
#ifdef MODE_ADD_EMISSION
layout(set = 0, binding = 2) uniform texture2D emission_tex;
layout(set = 0, binding = 3, rgba16f) uniform restrict image2D out_hdr_color;
#else
layout(set = 0, binding = 2) uniform texture2D raw_diffuse_tex;
layout(set = 0, binding = 3) uniform texture2D raw_specular_tex;
layout(set = 0, binding = 4) uniform texture2D diffuse_albedo_tex;
layout(set = 0, binding = 5) uniform texture2D specular_f0_tex;
layout(set = 0, binding = 6) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 7, rgba16f) uniform restrict writeonly image2D out_input_color;
layout(set = 0, binding = 8, rgba16f) uniform restrict writeonly image2D out_normals;
layout(set = 0, binding = 9, r16f) uniform restrict writeonly image2D out_roughness;
layout(set = 0, binding = 10, r16f) uniform restrict writeonly image2D out_spec_hit_dist;
layout(set = 0, binding = 11, rgba16f) uniform restrict writeonly image2D out_hdr_fallback;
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
	vec3 denoised = sanitize_rgb(imageLoad(out_hdr_color, px).rgb, params.max_radiance);
	vec3 em = params.has_emission != 0u ? sanitize_rgb(textureLod(sampler2D(emission_tex, nearest_sampler), uv, 0.0).rgb, params.max_radiance) : vec3(0.0);
	imageStore(out_hdr_color, px, vec4(min(denoised + em, vec3(params.max_radiance)), 1.0));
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

	imageStore(out_input_color, px, vec4(hdr, 1.0));
	imageStore(out_hdr_fallback, px, vec4(hdr, 1.0));
	imageStore(out_normals, px, vec4(normal, 0.0));
	imageStore(out_roughness, px, vec4(roughness, 0.0, 0.0, 0.0));
	imageStore(out_spec_hit_dist, px, vec4(hit_dist, 0.0, 0.0, 0.0));
#endif
}
