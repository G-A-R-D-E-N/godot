#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcNormals {
	uint src_rgba8[];
};

layout(set = 0, binding = 1, std430) writeonly buffer SlopePair {
	vec2 z_buf[];
};

layout(push_constant, std430) uniform Params {
	uint width;
	uint height;
	uint direction; // src_w in low 16 bits, src_h in high 16 bits
	uint stage_or_stride; // factor in low 16 bits, green_down bit in bit 16
	float d_inv;
	float sigma_cells;
	float scale;
	float pad0;
} params;

vec2 compute_pq(uint r, uint c, uint src_w, uint src_h, uint factor, float y_sign) {
	float sum_p = 0.0;
	float sum_q = 0.0;
	for (uint dy = 0u; dy < factor; dy++) {
		uint sy = min(src_h - 1u, (r * src_h) / params.height + dy);
		for (uint dx = 0u; dx < factor; dx++) {
			uint sx = min(src_w - 1u, (c * src_w) / params.width + dx);
			uint packed = src_rgba8[sy * src_w + sx];
			float nx = (float(packed & 0xFFu) / 255.0) * 2.0 - 1.0;
			float ny = (float((packed >> 8u) & 0xFFu) / 255.0) * 2.0 - 1.0;
			float nz = sqrt(max(0.0, 1.0 - nx * nx - ny * ny));
			if (nz > 0.05) {
				sum_p += -nx / nz;
				sum_q += y_sign * ny / nz;
			}
		}
	}
	float inv_area = 1.0 / float(factor * factor);
	return vec2(sum_p, sum_q) * inv_area;
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}

	uint src_w = params.direction & 0xFFFFu;
	uint src_h = (params.direction >> 16u) & 0xFFFFu;
	uint factor = max(1u, params.stage_or_stride & 0xFFFFu);
	float y_sign = ((params.stage_or_stride & (1u << 16u)) != 0u) ? -1.0 : 1.0;

	uint cn = (gid.x + 1u) % params.width;
	uint rn = (gid.y + 1u) % params.height;

	vec2 pq0 = compute_pq(gid.y, gid.x, src_w, src_h, factor, y_sign);
	vec2 pqx = compute_pq(gid.y, cn, src_w, src_h, factor, y_sign);
	vec2 pqy = compute_pq(rn, gid.x, src_w, src_h, factor, y_sign);

	float gx = 0.5 * (pq0.x + pqx.x);
	float gy = 0.5 * (pq0.y + pqy.y);
	z_buf[gid.y * params.width + gid.x] = vec2(gx, gy);
}
