#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_color;
layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D dest_level0;
layout(rgba16f, set = 0, binding = 2) uniform restrict writeonly image2D dest_level1;
layout(rgba16f, set = 0, binding = 3) uniform restrict writeonly image2D dest_level2;
layout(rgba16f, set = 0, binding = 4) uniform restrict writeonly image2D dest_level3;
layout(rgba16f, set = 0, binding = 5) uniform restrict writeonly image2D dest_level4;

#define FLAG_COPIES_SOURCE 1u
#define FLAG_ROUNDS_LEVELS 2u

layout(push_constant, std430) uniform Params {
	ivec2 size;
	int levels;
	uint flags;
}
params;

shared vec4 texels[16][16];

vec4 average(vec4 p_sum) {
	vec4 color = p_sum / 4.0;
	color = mix(color, vec4(100.0, 100.0, 100.0, 1.0), isinf(color));
	return mix(color, vec4(100.0, 100.0, 100.0, 1.0), isnan(color));
}

vec4 as_stored(vec4 p_color) {
	return vec4(unpackHalf2x16(packHalf2x16(p_color.xy)), unpackHalf2x16(packHalf2x16(p_color.zw)));
}

void store(int p_level, ivec2 p_pos, vec4 p_color) {
	if (p_level == 1) {
		imageStore(dest_level1, p_pos, p_color);
	} else if (p_level == 2) {
		imageStore(dest_level2, p_pos, p_color);
	} else if (p_level == 3) {
		imageStore(dest_level3, p_pos, p_color);
	} else {
		imageStore(dest_level4, p_pos, p_color);
	}
}

void main() {
	ivec2 local = ivec2(gl_LocalInvocationID.xy);
	ivec2 group = ivec2(gl_WorkGroupID.xy) * 16;
	ivec2 size = params.size;
	ivec2 pos = group + local;
	vec4 color = vec4(0.0);

	if (all(lessThan(pos, size))) {
		if ((params.flags & FLAG_COPIES_SOURCE) != 0u) {
			color = texelFetch(source_color, pos, 0);
		} else {
			ivec2 last = textureSize(source_color, 0) - ivec2(1);
			ivec2 a = min(pos << 1, last);
			ivec2 b = min((pos << 1) + ivec2(1), last);
			color = texelFetch(source_color, a, 0);
			color += texelFetch(source_color, ivec2(a.x, b.y), 0);
			color += texelFetch(source_color, ivec2(b.x, a.y), 0);
			color += texelFetch(source_color, b, 0);
			color = average(color);
			if ((params.flags & FLAG_ROUNDS_LEVELS) != 0u) {
				color = as_stored(color);
			}
		}
		imageStore(dest_level0, pos, color);
	}
	texels[local.y][local.x] = color;
	memoryBarrierShared();
	barrier();

	for (int level = 1; level < params.levels; level++) {
		ivec2 last = size - ivec2(1) - group;
		size = max(size >> 1, ivec2(1));
		group >>= 1;
		pos = group + local;
		if (all(lessThan(local, ivec2(16 >> level))) && all(lessThan(pos, size))) {
			ivec2 a = min(local << 1, last);
			ivec2 b = min((local << 1) + ivec2(1), last);
			color = average(texels[a.y][a.x] + texels[b.y][a.x] + texels[a.y][b.x] + texels[b.y][b.x]);
			if ((params.flags & FLAG_ROUNDS_LEVELS) != 0u) {
				color = as_stored(color);
			}
			store(level, pos, color);
		}
		memoryBarrierShared();
		barrier();
		texels[local.y][local.x] = color;
		memoryBarrierShared();
		barrier();
	}
}
