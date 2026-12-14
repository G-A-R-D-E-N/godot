#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcBuffer {
	uint src_rgba[];
};

layout(set = 0, binding = 1, std430) writeonly buffer DstBuffer {
	vec4 dst_rgba[];
};

layout(push_constant, std430) uniform Params {
	uint src_w;
	uint src_h;
	uint dst_w;
	uint dst_h;
	uint flags;
	uint channel_map;
	uint pad0;
	uint pad1;
	float alpha_thresh;
	float var_scale;
	float max_var;
	float pad2;
} params;

float srgb_to_linear(float c) {
	c = clamp(c, 0.0, 1.0);
	return (c <= 0.04045) ? (c / 12.92) : pow((c + 0.055) / 1.055, 2.4);
}

vec4 read_rgba8(uvec2 p) {
	p = min(p, uvec2(params.src_w - 1u, params.src_h - 1u));
	uint packed = src_rgba[p.y * params.src_w + p.x];
	return vec4(
		float(packed & 0xFFu),
		float((packed >> 8u) & 0xFFu),
		float((packed >> 16u) & 0xFFu),
		float((packed >> 24u) & 0xFFu)
	) / 255.0;
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.dst_w || gid.y >= params.dst_h) {
		return;
	}

	vec4 c;
	if (params.src_w == params.dst_w && params.src_h == params.dst_h) {
		c = read_rgba8(gid);
	} else {
		vec2 uv = (vec2(gid) + 0.5) * vec2(params.src_w, params.src_h) / vec2(params.dst_w, params.dst_h) - 0.5;
		ivec2 p0 = ivec2(floor(uv));
		vec2 f = uv - vec2(p0);
		uvec2 q00 = uvec2(clamp(p0, ivec2(0), ivec2(params.src_w - 1u, params.src_h - 1u)));
		uvec2 q10 = uvec2(clamp(p0 + ivec2(1, 0), ivec2(0), ivec2(params.src_w - 1u, params.src_h - 1u)));
		uvec2 q01 = uvec2(clamp(p0 + ivec2(0, 1), ivec2(0), ivec2(params.src_w - 1u, params.src_h - 1u)));
		uvec2 q11 = uvec2(clamp(p0 + ivec2(1, 1), ivec2(0), ivec2(params.src_w - 1u, params.src_h - 1u)));
		c = mix(mix(read_rgba8(q00), read_rgba8(q10), f.x), mix(read_rgba8(q01), read_rgba8(q11), f.x), f.y);
	}

	// Optional swizzle/invert via channel_map (2 bits per channel + 4 invert bits in bits 8..11).
	vec4 mapped = vec4(
		c[(params.channel_map >> 0u) & 3u],
		c[(params.channel_map >> 2u) & 3u],
		c[(params.channel_map >> 4u) & 3u],
		c[(params.channel_map >> 6u) & 3u]
	);
	if ((params.channel_map & (1u << 8u)) != 0u) mapped.r = 1.0 - mapped.r;
	if ((params.channel_map & (1u << 9u)) != 0u) mapped.g = 1.0 - mapped.g;
	if ((params.channel_map & (1u << 10u)) != 0u) mapped.b = 1.0 - mapped.b;
	if ((params.channel_map & (1u << 11u)) != 0u) mapped.a = 1.0 - mapped.a;

	vec4 out_v = mapped;
	if ((params.flags & 2u) != 0u) {
		vec2 nxy = mapped.rg * 2.0 - 1.0;
		float nz = sqrt(max(0.0, 1.0 - dot(nxy, nxy)));
		vec3 n = vec3(nxy, nz);
		float len = length(n);
		out_v.rgb = (len > 1e-6) ? (n / len) : vec3(0.0, 0.0, 1.0);
	} else if ((params.flags & 1u) != 0u) {
		out_v.rgb = vec3(srgb_to_linear(mapped.r), srgb_to_linear(mapped.g), srgb_to_linear(mapped.b));
	}

	dst_rgba[gid.y * params.dst_w + gid.x] = out_v;
}
