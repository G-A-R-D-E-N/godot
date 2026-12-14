#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcMip {
	vec4 src_rgba[];
};

layout(set = 0, binding = 1, std430) writeonly buffer DstMip {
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
	uint pad0;
	uint pad1;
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

	uvec2 s0 = min(gid * 2u, uvec2(params.src_w - 1u, params.src_h - 1u));
	uvec2 s1 = min(gid * 2u + 1u, uvec2(params.src_w - 1u, params.src_h - 1u));

	vec4 c00 = src_rgba[s0.y * params.src_w + s0.x];
	vec4 c10 = src_rgba[s0.y * params.src_w + s1.x];
	vec4 c01 = src_rgba[s1.y * params.src_w + s0.x];
	vec4 c11 = src_rgba[s1.y * params.src_w + s1.x];

	bool is_normal = (params.flags & 2u) != 0u;
	bool alpha_weighted = ((params.flags & 4u) != 0u) && !is_normal;

	vec4 avg;
	if (alpha_weighted) {
		float sum_a = c00.a + c10.a + c01.a + c11.a;
		if (sum_a > 1e-6) {
			avg.rgb = (c00.rgb * c00.a + c10.rgb * c10.a + c01.rgb * c01.a + c11.rgb * c11.a) / sum_a;
		} else {
			avg.rgb = 0.25 * (c00.rgb + c10.rgb + c01.rgb + c11.rgb);
		}
		avg.a = 0.25 * sum_a;
	} else {
		avg = 0.25 * (c00 + c10 + c01 + c11);
	}

	uint dst_idx = gid.y * params.dst_w + gid.x;
	if (is_normal) {
		float len = length(avg.rgb);
		normal_len[dst_idx] = min(1.0, len);
		avg.rgb = (len > 1e-6) ? (avg.rgb / len) : vec3(0.0, 0.0, 1.0);
	}
	dst_rgba[dst_idx] = avg;
}
