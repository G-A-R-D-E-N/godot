#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifdef MODE_UPSAMPLE
layout(set = 0, binding = 0) uniform sampler2D source_half_shadow;
layout(set = 0, binding = 1) uniform sampler2D depth_buffer;
layout(r8, set = 0, binding = 2) uniform restrict writeonly image2D dest_shadow;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	ivec2 half_size;
}
params;

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	float center_depth = texelFetch(depth_buffer, pixel, 0).x;
	if (center_depth <= 0.0) {
		imageStore(dest_shadow, pixel, vec4(1.0, 0.0, 0.0, 0.0));
		return;
	}

	vec2 half_coord = (vec2(pixel) + 0.5) * (vec2(params.half_size) / vec2(params.screen_size)) - 0.5;
	ivec2 base = ivec2(floor(half_coord));
	vec2 f = clamp(half_coord - vec2(base), vec2(0.0), vec2(1.0));
	vec2 inv_half = 1.0 / vec2(params.half_size);
	float inv_sigma = 1.0 / max(center_depth * 0.02, 1e-6);

	float sum = 0.0;
	float wsum = 0.0;
	float best_s = 1.0;
	float best_diff = 1e20;
	for (int dy = 0; dy <= 1; dy++) {
		float wy = dy == 0 ? (1.0 - f.y) : f.y;
		for (int dx = 0; dx <= 1; dx++) {
			float wx = dx == 0 ? (1.0 - f.x) : f.x;
			ivec2 h = clamp(base + ivec2(dx, dy), ivec2(0), params.half_size - ivec2(1));
			float s = texelFetch(source_half_shadow, h, 0).r;
			vec2 tap_uv = (vec2(h) + 0.5) * inv_half;
			float tap_depth = textureLod(depth_buffer, tap_uv, 0.0).x;
			float diff = abs(center_depth - tap_depth);
			if (tap_depth > 0.0 && diff < best_diff) {
				best_diff = diff;
				best_s = s;
			}
			float dw = tap_depth > 0.0 ? exp(-diff * inv_sigma) : 0.0;
			float w = wx * wy * dw;
			sum += s * w;
			wsum += w;
		}
	}

	float shadow = wsum > 1e-5 ? (sum / wsum) : best_s;
	imageStore(dest_shadow, pixel, vec4(shadow, 0.0, 0.0, 0.0));
}
#else
layout(set = 0, binding = 0) uniform sampler2DArray source_shadows;
layout(r8, set = 0, binding = 1) uniform restrict writeonly image2D dest_shadow;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	uint layer_count;
	uint layer_stride;
}
params;

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.screen_size))) {
		return;
	}

	float shadow = 1.0;
	for (uint i = 0u; i < params.layer_count; i++) {
		shadow = min(shadow, texelFetch(source_shadows, ivec3(pixel, int(i * params.layer_stride)), 0).r);
	}
	imageStore(dest_shadow, pixel, vec4(shadow));
}
#endif
