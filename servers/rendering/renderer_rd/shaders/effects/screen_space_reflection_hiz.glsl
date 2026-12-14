#[compute]

#version 450

#VERSION_DEFINES

#ifdef MODE_DUAL
layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;
#else
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
#endif

layout(set = 0, binding = 0) uniform sampler2D source;
layout(r32f, set = 0, binding = 1) uniform restrict writeonly image2D dest;
#ifdef MODE_DUAL
layout(r32f, set = 0, binding = 2) uniform restrict writeonly image2D dest2;
shared float s_depth[16][16];
#endif

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	ivec2 pad;
}
params;

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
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
