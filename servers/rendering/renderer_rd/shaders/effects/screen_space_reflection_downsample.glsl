#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_depth;
layout(set = 0, binding = 1) uniform sampler2D source_normal_roughness;
#ifndef MODE_NORMAL_ONLY
#ifdef MODE_MINMAX
layout(rg32f, set = 0, binding = 2) uniform restrict writeonly image2D dest_depth;
#else
layout(r32f, set = 0, binding = 2) uniform restrict writeonly image2D dest_depth;
#endif
#endif
layout(rgba8, set = 0, binding = 3) uniform restrict writeonly image2D dest_normal_roughness;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	ivec2 pad;
}
params;

#if defined(MODE_ODD_WIDTH) || defined(MODE_ODD_HEIGHT)
void get_sample(ivec2 sample_pos, inout float depth, inout float min_depth, inout ivec2 winner_sample_pos) {
	float sample_depth = texelFetch(source_depth, sample_pos, 0).x;

	if (depth < sample_depth) {
		depth = sample_depth;
		winner_sample_pos = sample_pos;
	}
#ifdef MODE_MINMAX
	min_depth = min(min_depth, sample_depth);
#endif
}
#endif

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);

	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	ivec2 base_pos = pixel_pos * 2;
	ivec2 sample_pos = base_pos;
	vec4 d = textureGather(source_depth, (vec2(base_pos) + vec2(1.0)) / vec2(textureSize(source_depth, 0)), 0);
	float depth = d.w;
#ifdef MODE_MINMAX
	float min_depth = min(min(d.w, d.z), min(d.x, d.y));
#else
	float min_depth = depth;
#endif
	if (depth < d.z) {
		depth = d.z;
		sample_pos = base_pos + ivec2(1, 0);
	}
	if (depth < d.x) {
		depth = d.x;
		sample_pos = base_pos + ivec2(0, 1);
	}
	if (depth < d.y) {
		depth = d.y;
		sample_pos = base_pos + ivec2(1, 1);
	}

#ifdef MODE_ODD_WIDTH
	get_sample(base_pos + ivec2(2, 0), depth, min_depth, sample_pos);
	get_sample(base_pos + ivec2(2, 1), depth, min_depth, sample_pos);
#endif

#ifdef MODE_ODD_HEIGHT
	get_sample(base_pos + ivec2(0, 2), depth, min_depth, sample_pos);
	get_sample(base_pos + ivec2(1, 2), depth, min_depth, sample_pos);
#endif

#if defined(MODE_ODD_WIDTH) && defined(MODE_ODD_HEIGHT)
	get_sample(base_pos + ivec2(2, 2), depth, min_depth, sample_pos);
#endif

#ifndef MODE_NORMAL_ONLY
#ifdef MODE_MINMAX
	imageStore(dest_depth, pixel_pos, vec4(depth, min_depth, 0.0, 0.0));
#else
	imageStore(dest_depth, pixel_pos, vec4(depth, 0.0, 0.0, 0.0));
#endif
#endif
	imageStore(dest_normal_roughness, pixel_pos, texelFetch(source_normal_roughness, sample_pos, 0));
}
