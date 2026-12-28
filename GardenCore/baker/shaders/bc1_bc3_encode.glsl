#[compute]
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcRgba8 {
	uint src_rgba8[];
};

layout(set = 0, binding = 1, std430) writeonly buffer DstBlocks {
	uint dst_u32[];
};

layout(push_constant, std430) uniform Params {
	uint width;
	uint height;
	uint blocks_x;
	uint blocks_y;
	uint format; // 0 = BC1, 1 = BC2, 2 = BC3
	uint src_offset_u32;
	uint sel_quant_range;
	uint out_offset_u32;
	float rdo_lambda;
	float max_block_sse;
	float bonus;
	float collapse_factor;
} params;

vec4 unpack_u8(uint p) {
	return vec4(float(p & 0xFFu), float((p >> 8u) & 0xFFu), float((p >> 16u) & 0xFFu), float((p >> 24u) & 0xFFu));
}

uint pack_rgb565(vec3 rgb) {
	uint r5 = uint(clamp(floor(rgb.r * (31.0 / 255.0) + 0.5), 0.0, 31.0));
	uint g6 = uint(clamp(floor(rgb.g * (63.0 / 255.0) + 0.5), 0.0, 63.0));
	uint b5 = uint(clamp(floor(rgb.b * (31.0 / 255.0) + 0.5), 0.0, 31.0));
	return (r5 << 11u) | (g6 << 5u) | b5;
}

vec3 unpack_rgb565(uint c) {
	uint r5 = (c >> 11u) & 31u;
	uint g6 = (c >> 5u) & 63u;
	uint b5 = c & 31u;
	return vec3(float((r5 << 3u) | (r5 >> 2u)), float((g6 << 2u) | (g6 >> 4u)), float((b5 << 3u) | (b5 >> 2u)));
}

uvec2 encode_bc1_color(vec4 tex[16]) {
	vec3 mean_c = vec3(0.0);
	for (int i = 0; i < 16; i++) {
		mean_c += tex[i].rgb;
	}
	mean_c *= (1.0 / 16.0);

	mat3 cov = mat3(0.0);
	for (int i = 0; i < 16; i++) {
		vec3 d = tex[i].rgb - mean_c;
		cov[0] += d * d.x;
		cov[1] += d * d.y;
		cov[2] += d * d.z;
	}

	vec3 axis = vec3(0.57735);
	for (int it = 0; it < 8; it++) {
		vec3 next_a = cov * axis;
		float len2 = dot(next_a, next_a);
		if (len2 <= 1e-12) {
			vec3 diag = vec3(cov[0][0], cov[1][1], cov[2][2]);
			if (diag.x >= diag.y && diag.x >= diag.z) {
				axis = vec3(1.0, 0.0, 0.0);
			} else if (diag.y >= diag.z) {
				axis = vec3(0.0, 1.0, 0.0);
			} else {
				axis = vec3(0.0, 0.0, 1.0);
			}
			if (max(diag.x, max(diag.y, diag.z)) <= 1e-6) {
				break;
			}
			continue;
		}
		axis = next_a * inversesqrt(len2);
	}

	float min_t = 1e30;
	float max_t = -1e30;
	vec3 cmin = tex[0].rgb;
	vec3 cmax = tex[0].rgb;
	for (int i = 0; i < 16; i++) {
		float t = dot(tex[i].rgb - mean_c, axis);
		if (t < min_t) { min_t = t; cmin = tex[i].rgb; }
		if (t > max_t) { max_t = t; cmax = tex[i].rgb; }
	}

	uint c0 = pack_rgb565(cmax);
	uint c1 = pack_rgb565(cmin);
	if (c0 < c1) { uint tmp = c0; c0 = c1; c1 = tmp; }

	if (c0 == c1) {
		return uvec2((c0 & 0xFFFFu) | ((c1 & 0xFFFFu) << 16u), 0u);
	}

	vec3 pal[4];
	pal[0] = unpack_rgb565(c0);
	pal[1] = unpack_rgb565(c1);
	pal[2] = floor((2.0 * pal[0] + pal[1] + 1.0) * (1.0 / 3.0));
	pal[3] = floor((pal[0] + 2.0 * pal[1] + 1.0) * (1.0 / 3.0));

	uint indices = 0u;
	for (int i = 0; i < 16; i++) {
		float best_d = 1e30;
		uint best_k = 0u;
		for (int k = 0; k < 4; k++) {
			vec3 diff = tex[i].rgb - pal[k];
			float d2 = dot(diff, diff);
			if (d2 < best_d) { best_d = d2; best_k = uint(k); }
		}
		indices |= (best_k << uint(i * 2));
	}
	return uvec2((c0 & 0xFFFFu) | ((c1 & 0xFFFFu) << 16u), indices);
}

uvec2 encode_bc3_alpha(vec4 tex[16]) {
	float lo = 255.0;
	float hi = 0.0;
	for (int i = 0; i < 16; i++) {
		lo = min(lo, tex[i].a);
		hi = max(hi, tex[i].a);
	}
	uint e0 = uint(clamp(floor(hi + 0.5), 0.0, 255.0));
	uint e1 = uint(clamp(floor(lo + 0.5), 0.0, 255.0));
	if (e0 == e1) {
		return uvec2(e0 | (e1 << 8u), 0u);
	}
	float pal[8];
	pal[0] = float(e0);
	pal[1] = float(e1);
	for (int i = 1; i <= 6; i++) {
		pal[i + 1] = ((7.0 - float(i)) * pal[0] + float(i) * pal[1]) * (1.0 / 7.0);
	}
	uint w0 = e0 | (e1 << 8u);
	uint w1 = 0u;
	for (int i = 0; i < 16; i++) {
		float best_d = 1e30;
		uint best_k = 0u;
		for (int k = 0; k < 8; k++) {
			float d = abs(tex[i].a - pal[k]);
			if (d < best_d) { best_d = d; best_k = uint(k); }
		}
		uint bit_pos = 16u + uint(i * 3);
		if (bit_pos < 32u) {
			w0 |= (best_k << bit_pos);
			if (bit_pos + 3u > 32u) w1 |= (best_k >> (32u - bit_pos));
		} else {
			w1 |= (best_k << (bit_pos - 32u));
		}
	}
	return uvec2(w0, w1);
}

void main() {
	uvec2 bg = gl_GlobalInvocationID.xy;
	if (bg.x >= params.blocks_x || bg.y >= params.blocks_y) {
		return;
	}

	vec4 tex[16];
	for (uint py = 0u; py < 4u; py++) {
		uint sy = min(params.height - 1u, bg.y * 4u + py);
		for (uint px = 0u; px < 4u; px++) {
			uint sx = min(params.width - 1u, bg.x * 4u + px);
			tex[py * 4u + px] = unpack_u8(src_rgba8[params.src_offset_u32 + sy * params.width + sx]);
		}
	}

	uint blk_idx = bg.y * params.blocks_x + bg.x;
	uvec2 color_blk = encode_bc1_color(tex);

	if (params.format == 0u) {
		uint base = params.out_offset_u32 + blk_idx * 2u;
		dst_u32[base + 0u] = color_blk.x;
		dst_u32[base + 1u] = color_blk.y;
	} else if (params.format == 1u) {
		uint a_lo = 0u;
		uint a_hi = 0u;
		for (int i = 0; i < 8; i++) {
			uint q = uint(clamp(floor(tex[i].a * (15.0 / 255.0) + 0.5), 0.0, 15.0));
			a_lo |= (q << uint(i * 4));
		}
		for (int i = 0; i < 8; i++) {
			uint q = uint(clamp(floor(tex[8 + i].a * (15.0 / 255.0) + 0.5), 0.0, 15.0));
			a_hi |= (q << uint(i * 4));
		}
		uint base = params.out_offset_u32 + blk_idx * 4u;
		dst_u32[base + 0u] = a_lo;
		dst_u32[base + 1u] = a_hi;
		dst_u32[base + 2u] = color_blk.x;
		dst_u32[base + 3u] = color_blk.y;
	} else {
		uvec2 alpha_blk = encode_bc3_alpha(tex);
		uint base = params.out_offset_u32 + blk_idx * 4u;
		dst_u32[base + 0u] = alpha_blk.x;
		dst_u32[base + 1u] = alpha_blk.y;
		dst_u32[base + 2u] = color_blk.x;
		dst_u32[base + 3u] = color_blk.y;
	}
}
