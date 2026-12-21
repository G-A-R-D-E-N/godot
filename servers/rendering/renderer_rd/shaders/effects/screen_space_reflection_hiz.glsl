#[compute]

#version 450

#VERSION_DEFINES

#if defined(MODE_DUAL) || defined(MODE_TRIPLE) || defined(MODE_TAIL)
layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;
#else
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
#endif

layout(set = 0, binding = 0) uniform sampler2D source;
#ifdef MODE_MINMAX
layout(rg32f, set = 0, binding = 1) uniform restrict writeonly image2D dest;
#if defined(MODE_DUAL) || defined(MODE_TRIPLE) || defined(MODE_TAIL)
layout(rg32f, set = 0, binding = 2) uniform restrict writeonly image2D dest2;
shared vec2 s_depth[16][16];
#endif
#ifdef MODE_TRIPLE
layout(rg32f, set = 0, binding = 3) uniform restrict writeonly image2D dest0;
#endif
#ifdef MODE_TAIL
layout(rg32f, set = 0, binding = 3) uniform restrict writeonly image2D dest3;
layout(rg32f, set = 0, binding = 4) uniform restrict writeonly image2D dest4;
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
#elif defined(MODE_TRIPLE)
	bool in_bounds = all(lessThan(pixel_pos, params.screen_size));
	vec2 depth = vec2(0.0, 1.0);
	if (in_bounds) {
		ivec2 base = pixel_pos * 2;
		float d00 = texelFetch(source, base + ivec2(0, 0), 0).x;
		float d10 = texelFetch(source, base + ivec2(1, 0), 0).x;
		float d01 = texelFetch(source, base + ivec2(0, 1), 0).x;
		float d11 = texelFetch(source, base + ivec2(1, 1), 0).x;
		imageStore(dest0, base + ivec2(0, 0), vec4(d00, d00, 0.0, 0.0));
		imageStore(dest0, base + ivec2(1, 0), vec4(d10, d10, 0.0, 0.0));
		imageStore(dest0, base + ivec2(0, 1), vec4(d01, d01, 0.0, 0.0));
		imageStore(dest0, base + ivec2(1, 1), vec4(d11, d11, 0.0, 0.0));
		depth.x = max(max(d00, d10), max(d01, d11));
		depth.y = min(min(d00, d10), min(d01, d11));
		imageStore(dest, pixel_pos, vec4(depth, 0.0, 0.0));
	}
	s_depth[gl_LocalInvocationID.y][gl_LocalInvocationID.x] = depth;
	memoryBarrierShared();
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
#elif defined(MODE_TAIL)
	ivec2 lx_ly = ivec2(gl_LocalInvocationID.xy);
	ivec2 cur_size = params.screen_size;
	ivec2 src_size = textureSize(source, 0);
	ivec2 src_max = max(src_size - ivec2(1), ivec2(0));
	bool src_odd_x = (src_size.x & 1) != 0 && src_size.x > 1;
	bool src_odd_y = (src_size.y & 1) != 0 && src_size.y > 1;
	vec2 depth = vec2(0.0, 1.0);
	if (all(lessThan(lx_ly, cur_size))) {
		ivec2 base = lx_ly * 2;
		vec2 s00 = texelFetch(source, min(base + ivec2(0, 0), src_max), 0).xy;
		vec2 s10 = texelFetch(source, min(base + ivec2(1, 0), src_max), 0).xy;
		vec2 s01 = texelFetch(source, min(base + ivec2(0, 1), src_max), 0).xy;
		vec2 s11 = texelFetch(source, min(base + ivec2(1, 1), src_max), 0).xy;
		depth = vec2(max(max(s00.x, s10.x), max(s01.x, s11.x)), min(min(s00.y, s10.y), min(s01.y, s11.y)));
		if (src_odd_x) {
			vec2 s20 = texelFetch(source, min(base + ivec2(2, 0), src_max), 0).xy;
			vec2 s21 = texelFetch(source, min(base + ivec2(2, 1), src_max), 0).xy;
			depth.x = max(depth.x, max(s20.x, s21.x));
			depth.y = min(depth.y, min(s20.y, s21.y));
		}
		if (src_odd_y) {
			vec2 s02 = texelFetch(source, min(base + ivec2(0, 2), src_max), 0).xy;
			vec2 s12 = texelFetch(source, min(base + ivec2(1, 2), src_max), 0).xy;
			depth.x = max(depth.x, max(s02.x, s12.x));
			depth.y = min(depth.y, min(s02.y, s12.y));
		}
		if (src_odd_x && src_odd_y) {
			vec2 s22 = texelFetch(source, min(base + ivec2(2, 2), src_max), 0).xy;
			depth.x = max(depth.x, s22.x);
			depth.y = min(depth.y, s22.y);
		}
		imageStore(dest, lx_ly, vec4(depth, 0.0, 0.0));
	}
	s_depth[lx_ly.y][lx_ly.x] = depth;
	memoryBarrierShared();
	barrier();

	int tail_count = params.pad.x;
	for (int s = 1; s < 4; s++) {
		if (s >= tail_count) {
			break;
		}
		ivec2 prev_size = cur_size;
		ivec2 prev_max = max(prev_size - ivec2(1), ivec2(0));
		cur_size = max(ivec2(1), prev_size >> 1);
		bool odd_x = (prev_size.x & 1) != 0 && prev_size.x > 1;
		bool odd_y = (prev_size.y & 1) != 0 && prev_size.y > 1;
		vec2 next_d = vec2(0.0, 1.0);
		if (all(lessThan(lx_ly, cur_size))) {
			ivec2 b = lx_ly * 2;
			ivec2 b00 = min(b, prev_max);
			ivec2 b10 = min(b + ivec2(1, 0), prev_max);
			ivec2 b01 = min(b + ivec2(0, 1), prev_max);
			ivec2 b11 = min(b + ivec2(1, 1), prev_max);
			vec2 a = s_depth[b00.y][b00.x];
			vec2 b_v = s_depth[b10.y][b10.x];
			vec2 c = s_depth[b01.y][b01.x];
			vec2 d = s_depth[b11.y][b11.x];
			next_d = vec2(max(max(a.x, b_v.x), max(c.x, d.x)), min(min(a.y, b_v.y), min(c.y, d.y)));
			if (odd_x) {
				ivec2 b20 = min(b + ivec2(2, 0), prev_max);
				ivec2 b21 = min(b + ivec2(2, 1), prev_max);
				vec2 s20 = s_depth[b20.y][b20.x];
				vec2 s21 = s_depth[b21.y][b21.x];
				next_d.x = max(next_d.x, max(s20.x, s21.x));
				next_d.y = min(next_d.y, min(s20.y, s21.y));
			}
			if (odd_y) {
				ivec2 b02 = min(b + ivec2(0, 2), prev_max);
				ivec2 b12 = min(b + ivec2(1, 2), prev_max);
				vec2 s02 = s_depth[b02.y][b02.x];
				vec2 s12 = s_depth[b12.y][b12.x];
				next_d.x = max(next_d.x, max(s02.x, s12.x));
				next_d.y = min(next_d.y, min(s02.y, s12.y));
			}
			if (odd_x && odd_y) {
				ivec2 b22 = min(b + ivec2(2, 2), prev_max);
				vec2 s22 = s_depth[b22.y][b22.x];
				next_d.x = max(next_d.x, s22.x);
				next_d.y = min(next_d.y, s22.y);
			}
			if (s == 1) {
				imageStore(dest2, lx_ly, vec4(next_d, 0.0, 0.0));
			} else if (s == 2) {
				imageStore(dest3, lx_ly, vec4(next_d, 0.0, 0.0));
			} else {
				imageStore(dest4, lx_ly, vec4(next_d, 0.0, 0.0));
			}
		}
		memoryBarrierShared();
		barrier();
		s_depth[lx_ly.y][lx_ly.x] = next_d;
		memoryBarrierShared();
		barrier();
	}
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
