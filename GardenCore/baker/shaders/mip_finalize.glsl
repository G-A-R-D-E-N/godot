#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcMip {
	vec4 src_rgba[];
};

layout(set = 0, binding = 1, std430) writeonly buffer DstRgba8 {
	uint dst_rgba8[];
};

layout(push_constant, std430) uniform Params {
	uint src_w;
	uint src_h;
	uint dst_w;
	uint dst_h;
	uint flags;
	uint channel_map;
	uint src_offset_u32;
	uint dst_offset_u32;
	float alpha_thresh;
	float var_scale;
	float max_var;
	float pad2;
} params;

float linear_to_srgb(float c) {
	c = clamp(c, 0.0, 1.0);
	return (c <= 0.0031308) ? (c * 12.92) : (1.055 * exp2(log2(c) * (1.0 / 2.4)) - 0.055);
}

uint pack_u8(vec4 v) {
	uvec4 q = uvec4(floor(clamp(v, 0.0, 1.0) * 255.0 + 0.5));
	return (q.r) | (q.g << 8u) | (q.b << 16u) | (q.a << 24u);
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.dst_w || gid.y >= params.dst_h) {
		return;
	}

	uint local_idx = gid.y * params.dst_w + gid.x;
	vec4 c = src_rgba[params.src_offset_u32 + local_idx];
	vec4 out_v;
	if ((params.flags & 2u) != 0u) {
		out_v = vec4(c.rgb * 0.5 + 0.5, c.a);
	} else if ((params.flags & 1u) != 0u) {
		out_v = vec4(linear_to_srgb(c.r), linear_to_srgb(c.g), linear_to_srgb(c.b), c.a);
	} else {
		out_v = c;
	}
	dst_rgba8[params.dst_offset_u32 + local_idx] = pack_u8(out_v);
}
