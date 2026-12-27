#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcRgba8 {
	uint src_rgba8[];
};

layout(set = 0, binding = 1, std430) writeonly buffer DstBlocks {
	uvec4 dst_blocks[];
};

layout(push_constant, std430) uniform Params {
	uint width;
	uint height;
	uint blocks_x;
	uint blocks_y;
	uint format;
	uint src_offset_u32;
	uint sel_quant_range;
	uint out_offset_u32;
	float rdo_lambda;
	float max_block_sse;
	float bonus;
	float collapse_factor;
} params;

const uint WEIGHTS4[16] = uint[16](0u, 4u, 9u, 13u, 17u, 21u, 26u, 30u, 34u, 38u, 43u, 47u, 51u, 55u, 60u, 64u);

vec4 unpack_u8(uint p) {
	return vec4(float(p & 0xFFu), float((p >> 8u) & 0xFFu), float((p >> 16u) & 0xFFu), float((p >> 24u) & 0xFFu));
}

void write_bits(inout uvec4 blk, inout uint pos, uint val, uint bits) {
	uint word = pos >> 5u;
	uint bit = pos & 31u;
	uint mask = (bits >= 32u) ? 0xFFFFFFFFu : ((1u << bits) - 1u);
	uint v = val & mask;
	blk[word] |= (v << bit);
	if (bit + bits > 32u && word < 3u) {
		blk[word + 1u] |= (v >> (32u - bit));
	}
	pos += bits;
}

uint bc7_interp(uint e0, uint e1, uint w) {
	return ((64u - w) * e0 + w * e1 + 32u) >> 6u;
}

void main() {
	uvec2 bg = gl_GlobalInvocationID.xy;
	if (bg.x >= params.blocks_x || bg.y >= params.blocks_y) {
		return;
	}

	vec4 tex[16];
	vec4 mean_c = vec4(0.0);
	for (uint py = 0u; py < 4u; py++) {
		uint sy = min(params.height - 1u, bg.y * 4u + py);
		for (uint px = 0u; px < 4u; px++) {
			uint sx = min(params.width - 1u, bg.x * 4u + px);
			vec4 v = unpack_u8(src_rgba8[params.src_offset_u32 + sy * params.width + sx]);
			tex[py * 4u + px] = v;
			mean_c += v;
		}
	}
	mean_c *= (1.0 / 16.0);

	mat4 cov = mat4(0.0);
	for (int i = 0; i < 16; i++) {
		vec4 d = tex[i] - mean_c;
		cov[0] += d * d.x;
		cov[1] += d * d.y;
		cov[2] += d * d.z;
		cov[3] += d * d.w;
	}

	vec4 axis = vec4(0.5);
	for (int it = 0; it < 4; it++) {
		vec4 na = cov * axis;
		float len2 = dot(na, na);
		if (len2 <= 1e-12) break;
		axis = na * inversesqrt(len2);
	}

	float min_t = 1e30;
	float max_t = -1e30;
	uvec4 ep0 = uvec4(tex[0]);
	uvec4 ep1 = uvec4(tex[0]);
	for (int i = 0; i < 16; i++) {
		float t = dot(tex[i] - mean_c, axis);
		if (t < min_t) { min_t = t; ep0 = uvec4(tex[i]); }
		if (t > max_t) { max_t = t; ep1 = uvec4(tex[i]); }
	}

	uint p0 = (ep0.r + ep0.g + ep0.b + ep0.a) & 1u;
	uint p1 = (ep1.r + ep1.g + ep1.b + ep1.a) & 1u;
	uvec4 q0 = (ep0 & 0xFEu) | p0;
	uvec4 q1 = (ep1 & 0xFEu) | p1;

	vec4 pal[16];
	for (uint k = 0u; k < 16u; k++) {
		uint w = WEIGHTS4[k];
		pal[k] = vec4(
			float(bc7_interp(q0.r, q1.r, w)),
			float(bc7_interp(q0.g, q1.g, w)),
			float(bc7_interp(q0.b, q1.b, w)),
			float(bc7_interp(q0.a, q1.a, w))
		);
	}

	uint idx[16];
	for (int i = 0; i < 16; i++) {
		float best_d = 1e30;
		uint best_k = 0u;
		for (uint k = 0u; k < 16u; k++) {
			vec4 diff = tex[i] - pal[k];
			float d2 = dot(diff, diff);
			if (d2 < best_d) { best_d = d2; best_k = k; }
		}
		idx[i] = best_k;
	}

	if (idx[0] >= 8u) {
		uvec4 tq = q0; q0 = q1; q1 = tq;
		uint tp = p0; p0 = p1; p1 = tp;
		for (int i = 0; i < 16; i++) {
			idx[i] = 15u - idx[i];
		}
	}

	uvec4 blk = uvec4(0u);
	uint pos = 0u;
	write_bits(blk, pos, 1u << 6u, 7u);
	for (int c = 0; c < 4; c++) {
		write_bits(blk, pos, q0[c] >> 1u, 7u);
		write_bits(blk, pos, q1[c] >> 1u, 7u);
	}
	write_bits(blk, pos, p0, 1u);
	write_bits(blk, pos, p1, 1u);
	write_bits(blk, pos, idx[0], 3u);
	for (int i = 1; i < 16; i++) {
		write_bits(blk, pos, idx[i], 4u);
	}

	dst_blocks[(params.out_offset_u32 >> 2u) + bg.y * params.blocks_x + bg.x] = blk;
}
