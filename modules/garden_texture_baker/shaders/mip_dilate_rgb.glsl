#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer ParentMip {
	vec4 parent_rgba[];
};

layout(set = 0, binding = 1, std430) buffer ChildMip {
	vec4 child_rgba[];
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

	uint idx = gid.y * params.dst_w + gid.x;
	vec4 c = child_rgba[idx];
	if (c.a <= (0.5 / 255.0)) {
		uvec2 p = min(gid >> 1u, uvec2(params.src_w - 1u, params.src_h - 1u));
		vec4 parent = parent_rgba[p.y * params.src_w + p.x];
		child_rgba[idx] = vec4(parent.rgb, c.a);
	}
}
