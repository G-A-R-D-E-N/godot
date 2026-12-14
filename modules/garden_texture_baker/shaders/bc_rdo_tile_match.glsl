#[compute]
#version 450

layout(local_size_x = 16, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer CandidateBlocks {
	uvec4 cand_blocks[];
};

layout(set = 0, binding = 1, std430) writeonly buffer OutBlocks {
	uvec4 out_blocks[];
};

layout(push_constant, std430) uniform Params {
	uint width;
	uint height;
	uint blocks_x;
	uint blocks_y;
	uint format;
	uint ep_quant_shift;
	uint sel_quant_range;
	uint out_offset_u32;
	float rdo_lambda;
	float max_block_sse;
	float bonus;
	float collapse_factor;
} params;

shared uvec4 s_tile[128];

void main() {
	uvec2 bg = gl_GlobalInvocationID.xy;
	uint lid = gl_LocalInvocationID.y * 16u + gl_LocalInvocationID.x;
	bool in_bounds = (bg.x < params.blocks_x && bg.y < params.blocks_y);
	uint blk_idx = bg.y * params.blocks_x + bg.x;

	uvec4 self_blk = in_bounds ? cand_blocks[params.out_offset_u32 + blk_idx] : uvec4(0u);
	s_tile[lid] = self_blk;
	barrier();

	if (!in_bounds) {
		return;
	}

	uvec4 chosen = self_blk;
	if (params.rdo_lambda > 0.0 && gl_LocalInvocationID.x > 0u) {
		uvec4 left_blk = s_tile[lid - 1u];
		// Exact endpoint match reuse within tile to improve Zstd/LZ77 compressibility.
		if (left_blk.x == self_blk.x && left_blk.y == self_blk.y) {
			chosen = left_blk;
		}
	}
	out_blocks[params.out_offset_u32 + blk_idx] = chosen;
}
