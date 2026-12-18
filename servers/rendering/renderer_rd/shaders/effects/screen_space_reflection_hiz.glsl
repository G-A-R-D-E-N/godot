#[compute]

#version 450

#VERSION_DEFINES

#ifdef MODE_DUAL
layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;
#else
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
#endif

layout(set = 0, binding = 0) uniform sampler2D source;
#ifdef MODE_MINMAX
layout(rg32f, set = 0, binding = 1) uniform restrict writeonly image2D dest;
#ifdef MODE_DUAL
layout(rg32f, set = 0, binding = 2) uniform restrict writeonly image2D dest2;
shared vec2 s_depth[16][16];
#endif
#else
layout(r32f, set = 0, binding = 1) uniform restrict writeonly image2D dest;
#ifdef MODE_DUAL
layout(r32f, set = 0, binding = 2) uniform restrict writeonly image2D dest2;
shared float s_depth[16][16];
#endif
#endif

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	ivec2 pad;
}
params;

#ifdef MODE_MINMAX
void run_minmax(ivec2 pixel_pos) {
#ifdef MODE_COPY
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}
	float d = texelFetch(source, pixel_pos, 0).x;
	imageStore(dest, pixel_pos, vec4(d, d, 0.0, 0.0));
#elif defined(MODE_DUAL)
	bool in_bounds = all(lessThan(pixel_pos, params.screen_size));
	vec2 depth = vec2(0.0, 1.0);
	if (in_bounds) {
		ivec2 base = pixel_pos * 2;
		vec2 s00 = texelFetch(source, base + ivec2(0, 0), 0).xy;
		vec2 s10 = texelFetch(source, base + ivec2(1, 0), 0).xy;
		vec2 s01 = texelFetch(source, base + ivec2(0, 1), 0).xy;
		vec2 s11 = texelFetch(source, base + ivec2(1, 1), 0).xy;
		depth.x = max(max(s00.x, s10.x), max(s01.x, s11.x));
		depth.y = min(min(s00.y, s10.y), min(s01.y, s11.y));
		imageStore(dest, pixel_pos, vec4(depth, 0.0, 0.0));
	}
	s_depth[gl_LocalInvocationID.y][gl_LocalInvocationID.x] = depth;
	barrier();

	if (gl_LocalInvocationID.x < 8u && gl_LocalInvocationID.y < 8u) {
		ivec2 mip2_pos = ivec2(gl_WorkGroupID.xy) * 8 + ivec2(gl_LocalInvocationID.xy);
		ivec2 mip2_size = max(ivec2(1), params.screen_size >> 1);
		if (all(lessThan(mip2_pos, mip2_size))) {
			uint lx = gl_LocalInvocationID.x * 2u;
			uint ly = gl_LocalInvocationID.y * 2u;
			vec2 a = s_depth[ly][lx];
			vec2 b = s_depth[ly][lx + 1u];
			vec2 c = s_depth[ly + 1u][lx];
			vec2 d = s_depth[ly + 1u][lx + 1u];
			vec2 d2 = vec2(
					max(max(a.x, b.x), max(c.x, d.x)),
					min(min(a.y, b.y), min(c.y, d.y)));
			imageStore(dest2, mip2_pos, vec4(d2, 0.0, 0.0));
		}
	}
#else
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	ivec2 src_max = max(textureSize(source, 0) - ivec2(1), ivec2(0));
	ivec2 base = pixel_pos * 2;
	vec2 s00 = texelFetch(source, min(base + ivec2(0, 0), src_max), 0).xy;
	vec2 s10 = texelFetch(source, min(base + ivec2(1, 0), src_max), 0).xy;
	vec2 s01 = texelFetch(source, min(base + ivec2(0, 1), src_max), 0).xy;
	vec2 s11 = texelFetch(source, min(base + ivec2(1, 1), src_max), 0).xy;
	vec2 depth = vec2(
			max(max(s00.x, s10.x), max(s01.x, s11.x)),
			min(min(s00.y, s10.y), min(s01.y, s11.y)));

#ifdef MODE_ODD_WIDTH
	vec2 s20 = texelFetch(source, min(base + ivec2(2, 0), src_max), 0).xy;
	vec2 s21 = texelFetch(source, min(base + ivec2(2, 1), src_max), 0).xy;
	depth.x = max(depth.x, max(s20.x, s21.x));
	depth.y = min(depth.y, min(s20.y, s21.y));
#endif

#ifdef MODE_ODD_HEIGHT
	vec2 s02 = texelFetch(source, min(base + ivec2(0, 2), src_max), 0).xy;
	vec2 s12 = texelFetch(source, min(base + ivec2(1, 2), src_max), 0).xy;
	depth.x = max(depth.x, max(s02.x, s12.x));
	depth.y = min(depth.y, min(s02.y, s12.y));
#endif

#if defined(MODE_ODD_WIDTH) && defined(MODE_ODD_HEIGHT)
	vec2 s22 = texelFetch(source, min(base + ivec2(2, 2), src_max), 0).xy;
	depth.x = max(depth.x, s22.x);
	depth.y = min(depth.y, s22.y);
#endif

	imageStore(dest, pixel_pos, vec4(depth, 0.0, 0.0));
#endif
}
#else
void run_legacy(ivec2 pixel_pos) {
#ifdef MODE_DUAL
	bool in_bounds = all(lessThan(pixel_pos, params.screen_size));
	float depth = 0.0;
	if (in_bounds) {
		depth = texelFetch(source, pixel_pos * 2 + ivec2(0, 0), 0).x;
		depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(1, 0), 0).x);
		depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(0, 1), 0).x);
		depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(1, 1), 0).x);
		imageStore(dest, pixel_pos, vec4(depth, 0.0, 0.0, 0.0));
	}
	s_depth[gl_LocalInvocationID.y][gl_LocalInvocationID.x] = depth;
	barrier();

	if (gl_LocalInvocationID.x < 8u && gl_LocalInvocationID.y < 8u) {
		ivec2 mip2_pos = ivec2(gl_WorkGroupID.xy) * 8 + ivec2(gl_LocalInvocationID.xy);
		ivec2 mip2_size = max(ivec2(1), params.screen_size >> 1);
		if (all(lessThan(mip2_pos, mip2_size))) {
			uint lx = gl_LocalInvocationID.x * 2u;
			uint ly = gl_LocalInvocationID.y * 2u;
			float d2 = max(
					max(s_depth[ly][lx], s_depth[ly][lx + 1u]),
					max(s_depth[ly + 1u][lx], s_depth[ly + 1u][lx + 1u]));
			imageStore(dest2, mip2_pos, vec4(d2, 0.0, 0.0, 0.0));
		}
	}
#else
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	float depth = texelFetch(source, pixel_pos * 2 + ivec2(0, 0), 0).x;
	depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(1, 0), 0).x);
	depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(0, 1), 0).x);
	depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(1, 1), 0).x);

#ifdef MODE_ODD_WIDTH
	depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(2, 0), 0).x);
	depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(2, 1), 0).x);
#endif

#ifdef MODE_ODD_HEIGHT
	depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(0, 2), 0).x);
	depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(1, 2), 0).x);
#endif

#if defined(MODE_ODD_WIDTH) && defined(MODE_ODD_HEIGHT)
	depth = max(depth, texelFetch(source, pixel_pos * 2 + ivec2(2, 2), 0).x);
#endif

	imageStore(dest, pixel_pos, vec4(depth, 0.0, 0.0, 0.0));
#endif
}
#endif

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
#ifdef MODE_MINMAX
	run_minmax(pixel_pos);
#else
	run_legacy(pixel_pos);
#endif
}
