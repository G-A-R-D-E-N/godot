#include "motion_vector_inc.glsl"

float motion_share(float depth) {
	return clamp(motion_blur.sharp_depth / max(depth, 1e-9) - 1.0, 0.0, 1.0);
}

float interleaved_gradient_noise(vec2 pos) {
	return fract(52.9829189 * fract(dot(pos, vec2(0.06711056, 0.00583715))));
}

vec4 camera_motion_blur(ivec2 pos) {
	vec2 uv = (vec2(pos) + 0.5) / motion_blur.resolution;
	vec4 color = textureLod(MOTION_BLUR_COLOR, uv, 0.0);
	float depth = textureLod(motion_blur_depth, uv, 0.0).x;
	float share = motion_share(depth);
	if (share > 0.0) {
		vec2 motion = derive_motion_vector(uv, depth, motion_blur.reprojection_matrix);
		vec2 pixels = all(equal(motion, vec2(2.0))) ? vec2(0.0) : motion * motion_blur.resolution * share;
		float len = length(pixels);
		if (len > 0.5) {
			motion = pixels * min(1.0, motion_blur.max_pixels / len) / motion_blur.resolution;
			uint samples = clamp(uint(min(len, motion_blur.max_pixels) * 1.5) + 1u, motion_blur.least_samples, motion_blur.samples);
			float offset = interleaved_gradient_noise(vec2(pos));
			vec3 sum = vec3(0.0);
			float weight = 0.0;
			for (uint i = 0u; i < samples; i++) {
				vec2 sample_uv = uv + motion * ((float(i) + offset) / float(samples) - 0.5);
				if (any(lessThan(sample_uv, vec2(0.0))) || any(greaterThan(sample_uv, vec2(1.0)))) {
					continue;
				}
				float w = motion_share(textureLod(motion_blur_depth, sample_uv, 0.0).x);
				sum += textureLod(MOTION_BLUR_COLOR, sample_uv, 0.0).rgb * w;
				weight += w;
			}
			if (weight > 0.0) {
				color.rgb = sum / weight;
			}
		}
	}
	return color;
}
