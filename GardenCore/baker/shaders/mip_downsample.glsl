#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcMip {
	vec4 src_rgba[];
};

layout(set = 0, binding = 1, std430) buffer DstMip {
	vec4 dst_rgba[];
};

layout(set = 0, binding = 2, std430) writeonly buffer NormalLen {
	float normal_len[];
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

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.dst_w || gid.y >= params.dst_h) {
		return;
	}

	uint local_dst_idx = gid.y * params.dst_w + gid.x;
	uint dst_idx = params.dst_offset_u32 + local_dst_idx;

	// Internal top-down transparent RGB dilation mode for MIP_FLAG_ALPHA_WEIGHTED parity with CPU.
	if ((params.flags & 0x80000000u) != 0u) {
		vec4 c = dst_rgba[dst_idx];
		if (c.a <= (0.5 / 255.0)) {
			uvec2 p = min(gid >> 1u, uvec2(params.src_w - 1u, params.src_h - 1u));
			vec4 par = src_rgba[params.src_offset_u32 + p.y * params.src_w + p.x];
			dst_rgba[dst_idx] = vec4(par.rgb, c.a);
		}
		return;
	}

	uvec2 s0 = min(gid * 2u, uvec2(params.src_w - 1u, params.src_h - 1u));
	uvec2 s1 = min(gid * 2u + 1u, uvec2(params.src_w - 1u, params.src_h - 1u));

	uint row0 = params.src_offset_u32 + s0.y * params.src_w;
	uint row1 = params.src_offset_u32 + s1.y * params.src_w;
	vec4 c00 = src_rgba[row0 + s0.x];
	vec4 c10 = src_rgba[row0 + s1.x];
	vec4 c01 = src_rgba[row1 + s0.x];
	vec4 c11 = src_rgba[row1 + s1.x];

	bool is_normal = (params.flags & 2u) != 0u;
	bool alpha_weighted = ((params.flags & 4u) != 0u) && !is_normal;

	vec4 avg;
	if (alpha_weighted) {
		float sum_a = c00.a + c10.a + c01.a + c11.a;
		if (sum_a > 1e-6) {
			avg.rgb = (c00.rgb * c00.a + c10.rgb * c10.a + c01.rgb * c01.a + c11.rgb * c11.a) * (1.0 / sum_a);
			avg.a = 0.25 * sum_a;
		} else {
			avg.rgb = 0.25 * (c00.rgb + c10.rgb + c01.rgb + c11.rgb);
			avg.a = 0.0;
		}
	} else {
		avg = 0.25 * (c00 + c10 + c01 + c11);
	}

	if (is_normal) {
		float len2 = dot(avg.rgb, avg.rgb);
		if (len2 > 1e-12) {
			float inv_len = inversesqrt(len2);
			normal_len[dst_idx] = min(1.0, len2 * inv_len);
			avg.rgb *= inv_len;
		} else {
			normal_len[dst_idx] = sqrt(len2);
			avg.rgb = vec3(0.0, 0.0, 1.0);
		}
	}
	dst_rgba[dst_idx] = avg;
}
