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
	uint decode_ycocg;
	uint additive;
}
params;

layout(set = 0, binding = 1) uniform sampler nearest_sampler;
layout(set = 0, binding = 2) uniform texture2D denoised_diffuse_tex;
layout(set = 0, binding = 3) uniform texture2D denoised_specular_tex;
layout(set = 0, binding = 4) uniform texture2D diffuse_albedo_tex;
layout(set = 0, binding = 5) uniform texture2D specular_f0_rough_tex;
layout(set = 0, binding = 6) uniform texture2D emission_tex;
layout(set = 0, binding = 7, rgba16f) uniform restrict image2D out_hdr_color;
layout(set = 0, binding = 8) uniform texture2D depth_tex;

vec3 sanitize_rgb(vec3 p_c) {
	if (any(isnan(p_c)) || any(isinf(p_c))) {
		return vec3(0.0);
	}
	return max(p_c, vec3(0.0));
}

vec3 ycocg_to_linear(vec3 p_c) {
	if (any(isnan(p_c)) || any(isinf(p_c))) {
		return vec3(0.0);
	}
	float t = p_c.x - p_c.z;
	return max(vec3(t + p_c.y, p_c.x + p_c.z, t - p_c.y), vec3(0.0));
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;

	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	if (isnan(depth) || isinf(depth) || depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		return;
	}

	vec4 orig = imageLoad(out_hdr_color, px);
	vec3 raw_diff = textureLod(sampler2D(denoised_diffuse_tex, nearest_sampler), uv, 0.0).rgb;
	vec3 raw_spec = textureLod(sampler2D(denoised_specular_tex, nearest_sampler), uv, 0.0).rgb;
	vec3 diff = params.decode_ycocg != 0u ? ycocg_to_linear(raw_diff) : sanitize_rgb(raw_diff);
	vec3 spec = params.decode_ycocg != 0u ? ycocg_to_linear(raw_spec) : sanitize_rgb(raw_spec);
	vec3 diff_albedo = clamp(sanitize_rgb(textureLod(sampler2D(diffuse_albedo_tex, nearest_sampler), uv, 0.0).rgb), vec3(0.0), vec3(1.0));
	vec3 spec_f0 = clamp(sanitize_rgb(textureLod(sampler2D(specular_f0_rough_tex, nearest_sampler), uv, 0.0).rgb), vec3(0.0), vec3(1.0));
	vec3 emission = vec3(0.0);
	if (params.has_emission != 0u) {
		emission = sanitize_rgb(textureLod(sampler2D(emission_tex, nearest_sampler), uv, 0.0).rgb);
	}

	vec3 pt_rgb = sanitize_rgb(diff * diff_albedo + spec * spec_f0 + emission);
	vec3 base_rgb = params.additive != 0u ? sanitize_rgb(orig.rgb) : vec3(0.0);
	vec3 hdr = min(base_rgb + pt_rgb, vec3(params.max_radiance));
	imageStore(out_hdr_color, px, vec4(hdr, orig.a));
}
