#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) buffer MipBuf {
	vec4 mip_rgba[];
};

layout(set = 0, binding = 1, std430) buffer CounterBuf {
	uint passed_count;
};

layout(push_constant, std430) uniform Params {
	uint src_w;
	uint src_h;
	uint dst_w;
	uint dst_h;
	uint flags; // bit 0 = apply scale mode; 0 = count coverage mode
	uint channel_map;
	uint pad0;
	uint pad1;
	float alpha_thresh;
	float var_scale; // holds alpha scale
	float max_var;
	float pad2;
} params;

float alpha_at(uint x, uint y) {
	return mip_rgba[y * params.dst_w + x].a;
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.dst_w || gid.y >= params.dst_h) {
		return;
	}

	if ((params.flags & 1u) != 0u) {
		uint idx = gid.y * params.dst_w + gid.x;
		mip_rgba[idx].a = clamp(mip_rgba[idx].a * params.var_scale, 0.0, 1.0);
		return;
	}

	uint xm = (gid.x + params.dst_w - 1u) % params.dst_w;
	uint xp = (gid.x + 1u) % params.dst_w;
	uint ym = (gid.y + params.dst_h - 1u) % params.dst_h;
	uint yp = (gid.y + 1u) % params.dst_h;

	float c = alpha_at(gid.x, gid.y);
	float l = alpha_at(xm, gid.y);
	float r = alpha_at(xp, gid.y);
	float u = alpha_at(gid.x, ym);
	float d = alpha_at(gid.x, yp);
	float ul = alpha_at(xm, ym);
	float ur = alpha_at(xp, ym);
	float dl = alpha_at(xm, yp);
	float dr = alpha_at(xp, yp);

	float q0 = 0.5625 * c + 0.1875 * (l + u) + 0.0625 * ul;
	float q1 = 0.5625 * c + 0.1875 * (r + u) + 0.0625 * ur;
	float q2 = 0.5625 * c + 0.1875 * (l + d) + 0.0625 * dl;
	float q3 = 0.5625 * c + 0.1875 * (r + d) + 0.0625 * dr;

	uint local_pass = 0u;
	if (clamp(q0 * params.var_scale, 0.0, 1.0) >= params.alpha_thresh) local_pass++;
	if (clamp(q1 * params.var_scale, 0.0, 1.0) >= params.alpha_thresh) local_pass++;
	if (clamp(q2 * params.var_scale, 0.0, 1.0) >= params.alpha_thresh) local_pass++;
	if (clamp(q3 * params.var_scale, 0.0, 1.0) >= params.alpha_thresh) local_pass++;
	if (local_pass > 0u) {
		atomicAdd(passed_count, local_pass);
	}
}
