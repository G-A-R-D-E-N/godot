#[compute]

#version 450

#VERSION_DEFINES

#include "motion_vector_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D color_buffer;
layout(set = 0, binding = 1) uniform sampler2D depth_buffer;
layout(rgba16f, set = 0, binding = 2) uniform restrict writeonly image2D blurred_buffer;

layout(push_constant, std430) uniform Params {
	highp mat4 reprojection_matrix;
	vec2 resolution;
	float max_pixels;
	float sharp_depth;
	uint samples;
	uint least_samples;
	uint pad[2];
}
params;

float motion_share(float depth) {
	return clamp(params.sharp_depth / max(depth, 1e-9) - 1.0, 0.0, 1.0);
}

float interleaved_gradient_noise(vec2 pos) {
	return fract(52.9829189 * fract(dot(pos, vec2(0.06711056, 0.00583715))));
}

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(vec2(pos), params.resolution))) {
		return;
	}

	vec2 inv_res = 1.0 / params.resolution;
	vec2 uv = (vec2(pos) + 0.5) * inv_res;
	vec4 color = textureLod(color_buffer, uv, 0.0);
	float depth = textureLod(depth_buffer, uv, 0.0).x;
	float share = motion_share(depth);
	if (share > 0.0) {
		vec2 motion = derive_motion_vector(uv, depth, params.reprojection_matrix);
		vec2 pixels = all(equal(motion, vec2(2.0))) ? vec2(0.0) : motion * params.resolution * share;
		float len2 = dot(pixels, pixels);
		if (len2 > 0.25) {
			float inv_len = inversesqrt(len2);
			float len = len2 * inv_len;
			motion = pixels * (min(1.0, params.max_pixels * inv_len) * inv_res);
			uint samples = clamp(uint(min(len, params.max_pixels) * 1.5) + 1u, params.least_samples, params.samples);
			float inv_samples = 1.0 / float(samples);
			float offset = interleaved_gradient_noise(vec2(pos));
			vec3 sum = vec3(0.0);
			float weight = 0.0;
			for (uint i = 0u; i < samples; i++) {
				vec2 sample_uv = uv + motion * ((float(i) + offset) * inv_samples - 0.5);
				if (any(lessThan(sample_uv, vec2(0.0))) || any(greaterThan(sample_uv, vec2(1.0)))) {
					continue;
				}
				float w = motion_share(textureLod(depth_buffer, sample_uv, 0.0).x);
				if (w > 0.0) {
					sum += textureLod(color_buffer, sample_uv, 0.0).rgb * w;
					weight += w;
				}
			}
			if (weight > 0.0) {
				color.rgb = sum * (1.0 / weight);
			}
		}
	}
	imageStore(blurred_buffer, pos, color);
}
