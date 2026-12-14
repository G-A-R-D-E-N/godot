#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) buffer RoughnessMip {
	vec4 rough_rgba[];
};

layout(set = 0, binding = 1, std430) readonly buffer NormalLenMip {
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

	uvec2 npos = min((gid * uvec2(params.src_w, params.src_h)) / max(uvec2(1u), uvec2(params.dst_w, params.dst_h)),
		uvec2(params.src_w - 1u, params.src_h - 1u));
	float r = normal_len[npos.y * params.src_w + npos.x];
	float v = (r >= 0.9999) ? 0.0 : (0.25 * (1.0 - r * r) / max(3.0 * r - r * r * r, 1e-6));

	uint idx = gid.y * params.dst_w + gid.x;
	float rough = clamp(rough_rgba[idx].g, 0.0, 1.0);
	rough_rgba[idx].g = min(1.0, sqrt(rough * rough + min(params.var_scale * v, params.max_var)));
}
