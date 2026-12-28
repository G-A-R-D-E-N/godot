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
	uint format; // 3 = BC4, 4 = BC5
	uint src_offset_u32;
	uint sel_quant_range;
	uint out_offset_u32;
	float rdo_lambda;
	float max_block_sse;
	float bonus;
	float collapse_factor;
} params;

// O(1) direct projection SSE evaluation for the 8-entry interpolated RGTC mode (e0 > e1).
float eval_rgtc_sse_only(float vals[16], uint e0, uint e1) {
	float f0 = float(e0);
	float span = f0 - float(e1);
	float inv_span = 7.0 / span;
	float step_v = span * (1.0 / 7.0);
	float sse = 0.0;
	for (int i = 0; i < 16; i++) {
		float diff = f0 - vals[i];
		float q = clamp(ceil(diff * inv_span - 0.5), 0.0, 7.0);
		float d = q * step_v - diff;
		sse += d * d;
	}
	return sse;
}

void compute_rgtc_indices(float vals[16], uint e0, uint e1, out uint out_idx[16]) {
	float f0 = float(e0);
	float f1 = float(e1);
	float inv_span = 7.0 / (f0 - f1);
	for (int i = 0; i < 16; i++) {
		uint q = uint(clamp(ceil((f0 - vals[i]) * inv_span - 0.5), 0.0, 7.0));
		out_idx[i] = (q == 0u) ? 0u : ((q == 7u) ? 1u : (q + 1u));
	}
}

uvec2 encode_rgtc_chan(float vals[16]) {
	float lo = vals[0];
	float hi = vals[0];
	for (int i = 1; i < 16; i++) {
		lo = min(lo, vals[i]);
		hi = max(hi, vals[i]);
	}
	uint best_e0 = uint(clamp(floor(hi + 0.5), 0.0, 255.0));
	uint best_e1 = uint(clamp(floor(lo + 0.5), 0.0, 255.0));
	if (best_e0 == best_e1) {
		return uvec2(best_e0 | (best_e1 << 8u), 0u);
	}

	float best_sse = eval_rgtc_sse_only(vals, best_e0, best_e1);

	int lo_min = max(0, int(floor(lo)) - 4);
	int lo_max = min(255, int(ceil(lo)) + 4);
	int hi_min = max(0, int(floor(hi)) - 4);
	int hi_max = min(255, int(ceil(hi)) + 4);

	for (int e0 = hi_min; e0 <= hi_max; e0++) {
		for (int e1 = lo_min; e1 <= lo_max; e1++) {
			if (e0 <= e1) continue;
			float sse = eval_rgtc_sse_only(vals, uint(e0), uint(e1));
			if (sse < best_sse) {
				best_sse = sse;
				best_e0 = uint(e0);
				best_e1 = uint(e1);
			}
		}
	}

	uint best_idx[16];
	compute_rgtc_indices(vals, best_e0, best_e1, best_idx);

	uint w0 = best_e0 | (best_e1 << 8u);
	uint w1 = 0u;
	for (int i = 0; i < 16; i++) {
		uint bit_pos = 16u + uint(i * 3);
		uint k = best_idx[i] & 7u;
		if (bit_pos < 32u) {
			w0 |= (k << bit_pos);
			if (bit_pos + 3u > 32u) w1 |= (k >> (32u - bit_pos));
		} else {
			w1 |= (k << (bit_pos - 32u));
		}
	}
	return uvec2(w0, w1);
}

void main() {
	uvec2 bg = gl_GlobalInvocationID.xy;
	if (bg.x >= params.blocks_x || bg.y >= params.blocks_y) {
		return;
	}

	float r_vals[16];
	float g_vals[16];
	bool need_g = params.format != 3u;
	for (uint py = 0u; py < 4u; py++) {
		uint sy = min(params.height - 1u, bg.y * 4u + py);
		uint row_base = params.src_offset_u32 + sy * params.width;
		for (uint px = 0u; px < 4u; px++) {
			uint sx = min(params.width - 1u, bg.x * 4u + px);
			uint p = src_rgba8[row_base + sx];
			r_vals[py * 4u + px] = float(p & 0xFFu);
			if (need_g) {
				g_vals[py * 4u + px] = float((p >> 8u) & 0xFFu);
			}
		}
	}

	uint blk_idx = bg.y * params.blocks_x + bg.x;
	uvec2 r_blk = encode_rgtc_chan(r_vals);
	if (params.format == 3u) {
		uint base = params.out_offset_u32 + blk_idx * 2u;
		dst_u32[base + 0u] = r_blk.x;
		dst_u32[base + 1u] = r_blk.y;
	} else {
		uvec2 g_blk = encode_rgtc_chan(g_vals);
		uint base = params.out_offset_u32 + blk_idx * 4u;
		dst_u32[base + 0u] = r_blk.x;
		dst_u32[base + 1u] = r_blk.y;
		dst_u32[base + 2u] = g_blk.x;
		dst_u32[base + 3u] = g_blk.y;
	}
}
