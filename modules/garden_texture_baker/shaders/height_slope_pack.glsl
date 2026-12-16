#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcRgba8 {
	uint src_rgba8[];
};

layout(set = 0, binding = 1, std430) writeonly buffer DstComplex {
	vec2 dst_complex[];
};

layout(push_constant, std430) uniform Params {
	uint src_w;
	uint src_h;
	uint dst_w;
	uint dst_h;
	uint flags; // bit 0: green_down (1 = DX -ny/nz, 0 = GL +ny/nz)
	uint factor;
	uint src_offset_u32;
	uint dst_offset_u32;
	uint energy_offset_u32;
	float d_inv;
	float two_pi_sq_sig2;
	float out_scale;
} params;

const float kMinNz = 0.05;

vec2 sample_cell_slope(uint r, uint c, float y_sign) {
	if (params.factor == 1u && params.src_w == params.dst_w && params.src_h == params.dst_h) {
		uint p = src_rgba8[params.src_offset_u32 + r * params.src_w + c];
		float nx = (float(p & 0xFFu) / 255.0) * 2.0 - 1.0;
		float ny = (float((p >> 8u) & 0xFFu) / 255.0) * 2.0 - 1.0;
		float nz = sqrt(max(0.0, 1.0 - nx * nx - ny * ny));
		if (nz > kMinNz) {
			float inv_nz = 1.0 / nz;
			return vec2(-nx * inv_nz, y_sign * ny * inv_nz);
		}
		return vec2(0.0);
	}

	uint base_y = (r * params.src_h) / params.dst_h;
	uint base_x = (c * params.src_w) / params.dst_w;
	vec2 sum_pq = vec2(0.0);
	for (uint dy = 0u; dy < params.factor; dy++) {
		uint sy = min(params.src_h - 1u, base_y + dy);
		for (uint dx = 0u; dx < params.factor; dx++) {
			uint sx = min(params.src_w - 1u, base_x + dx);
			uint p = src_rgba8[params.src_offset_u32 + sy * params.src_w + sx];
			float nx = (float(p & 0xFFu) / 255.0) * 2.0 - 1.0;
			float ny = (float((p >> 8u) & 0xFFu) / 255.0) * 2.0 - 1.0;
			float nz = sqrt(max(0.0, 1.0 - nx * nx - ny * ny));
			if (nz > kMinNz) {
				float inv_nz = 1.0 / nz;
				sum_pq += vec2(-nx * inv_nz, y_sign * ny * inv_nz);
			}
		}
	}
	float inv_area = 1.0 / float(params.factor * params.factor);
	return sum_pq * inv_area;
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.dst_w || gid.y >= params.dst_h) {
		return;
	}

	float y_sign = ((params.flags & 1u) != 0u) ? -1.0 : 1.0;
	uint c = gid.x;
	uint r = gid.y;
	uint cn = (c + 1u < params.dst_w) ? (c + 1u) : 0u;
	uint rn = (r + 1u < params.dst_h) ? (r + 1u) : 0u;

	vec2 pq0 = sample_cell_slope(r, c, y_sign);
	vec2 pqx = sample_cell_slope(r, cn, y_sign);
	vec2 pqy = sample_cell_slope(rn, c, y_sign);

	vec2 staggered = vec2(0.5 * (pq0.x + pqx.x), 0.5 * (pq0.y + pqy.y));
	dst_complex[params.dst_offset_u32 + r * params.dst_w + c] = staggered;
}
