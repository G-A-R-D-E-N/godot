#[compute]
#version 450

layout(local_size_x = 16, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer CandidateBlocks {
	uvec4 cand_blocks[];
};

layout(set = 0, binding = 1, std430) writeonly buffer OutBlocks {
	uvec4 out_blocks[];
};

layout(set = 0, binding = 2, std430) readonly buffer SrcRgba8 {
	uint src_rgba8[];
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

shared uvec4 s_tile[128];

uint read_bits(uvec4 blk, inout uint pos, uint bits) {
	uint word = pos >> 5u;
	uint bit = pos & 31u;
	uint v = blk[word] >> bit;
	if (bit + bits > 32u && word < 3u) {
		v |= blk[word + 1u] << (32u - bit);
	}
	pos += bits;
	return v & ((1u << bits) - 1u);
}

uint bc7_interp(uint e0, uint e1, uint w) {
	return ((64u - w) * e0 + w * e1 + 32u) >> 6u;
}

vec4 unpack_u8(uint p) {
	return vec4(float(p & 0xFFu), float((p >> 8u) & 0xFFu), float((p >> 16u) & 0xFFu), float((p >> 24u) & 0xFFu));
}

float eval_bc7_mode6_sse(uvec4 blk, vec4 tex[16]) {
	// Only Mode 6 blocks (mode bits 0000001) are decoded here; other modes return huge SSE.
	if ((blk.x & 0x7Fu) != 0x40u) {
		return 1e30;
	}
	uint pos = 7u;
	uvec4 e0, e1;
	for (int c = 0; c < 4; c++) {
		e0[c] = read_bits(blk, pos, 7u) << 1u;
		e1[c] = read_bits(blk, pos, 7u) << 1u;
	}
	uint p0 = read_bits(blk, pos, 1u);
	uint p1 = read_bits(blk, pos, 1u);
	e0 |= p0;
	e1 |= p1;

	float sse = 0.0;
	for (int i = 0; i < 16; i++) {
		uint k = read_bits(blk, pos, (i == 0) ? 3u : 4u);
		uint w = WEIGHTS4[k];
		vec4 dec = vec4(
			float(bc7_interp(e0.r, e1.r, w)),
			float(bc7_interp(e0.g, e1.g, w)),
			float(bc7_interp(e0.b, e1.b, w)),
			float(bc7_interp(e0.a, e1.a, w))
		);
		vec4 diff = tex[i] - dec;
		sse += dot(diff, diff);
	}
	return sse;
}

void main() {
	uvec2 bg = gl_GlobalInvocationID.xy;
	uint lid = gl_LocalInvocationID.y * 16u + gl_LocalInvocationID.x;
	bool in_bounds = (bg.x < params.blocks_x && bg.y < params.blocks_y);
	uint blk_idx = bg.y * params.blocks_x + bg.x;

	uvec4 self_blk = in_bounds ? cand_blocks[(params.out_offset_u32 >> 2u) + blk_idx] : uvec4(0u);
	s_tile[lid] = self_blk;
	barrier();

	if (!in_bounds) {
		return;
	}

	uvec4 chosen = self_blk;
	if (params.rdo_lambda > 0.0) {
		vec4 tex[16];
		for (uint py = 0u; py < 4u; py++) {
			uint sy = min(params.height - 1u, bg.y * 4u + py);
			for (uint px = 0u; px < 4u; px++) {
				uint sx = min(params.width - 1u, bg.x * 4u + px);
				tex[py * 4u + px] = unpack_u8(src_rgba8[params.src_offset_u32 + sy * params.width + sx]);
			}
		}

		float base_sse = eval_bc7_mode6_sse(self_blk, tex);
		float best_score = base_sse;
		float sse_cap = base_sse + params.max_block_sse;

		// Evaluate left, above, and above-left tile neighbours with distortion budget check.
		uint neigh_ids[3] = uint[3](lid - 1u, lid - 16u, lid - 17u);
		bool neigh_ok[3] = bool[3](
			gl_LocalInvocationID.x > 0u,
			gl_LocalInvocationID.y > 0u,
			gl_LocalInvocationID.x > 0u && gl_LocalInvocationID.y > 0u
		);
		for (int n = 0; n < 3; n++) {
			if (!neigh_ok[n]) {
				continue;
			}
			uvec4 cand = s_tile[neigh_ids[n]];
			float sse = eval_bc7_mode6_sse(cand, tex);
			if (sse <= sse_cap && (sse - params.bonus) < best_score) {
				best_score = sse - params.bonus;
				chosen = cand;
			}
		}
	}
	out_blocks[(params.out_offset_u32 >> 2u) + blk_idx] = chosen;
}
