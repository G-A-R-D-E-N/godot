#[compute]
#version 450

layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcComplex {
	vec2 src_data[];
};

layout(set = 0, binding = 1, std430) writeonly buffer DstFloat {
	float dst_raw[];
};

layout(push_constant, std430) uniform Params {
	uint src_w;
	uint src_h;
	uint dst_w;
	uint dst_h;
	uint flags;
	uint factor;
	uint src_offset_u32; // vec2 element offset in src_data
	uint dst_offset_u32; // element offset in dst_raw (vec2 offset if complex, float offset if real_only)
	uint energy_offset_u32;
	float d_inv;
	float two_pi_sq_sig2;
	float out_scale;
} params;

shared vec2 s_data[2048];

const float kTwoPi = 6.28318530717958647692;

void main() {
	uint row = gl_WorkGroupID.x;
	if (row >= params.dst_h) {
		return;
	}

	uint tid = gl_LocalInvocationID.x;
	uint n = params.dst_w;
	uint log2n = uint(findMSB(n));
	uint rev_shift = 32u - log2n;
	uint row_src_base = params.src_offset_u32 + row * n;

	for (uint i = tid; i < n; i += 256u) {
		uint rev = bitfieldReverse(i) >> rev_shift;
		s_data[rev] = src_data[row_src_base + i];
	}
	memoryBarrierShared();
	barrier();

	bool is_inv = (params.flags & 1u) != 0u;
	float ang_step = is_inv ? (0.5 * kTwoPi) : (-0.5 * kTwoPi);
	uint half_n = n >> 1u;
	uint stage_shift = 0u;

	for (uint half_len = 1u; half_len < n; half_len <<= 1u) {
		uint mask = half_len - 1u;
		uint group_shift = stage_shift + 1u;

		for (uint b = tid; b < half_n; b += 256u) {
			uint group = b >> stage_shift;
			uint j = b & mask;
			uint idx0 = (group << group_shift) | j;
			uint idx1 = idx0 + half_len;
			float ang = ang_step * float(j);
			vec2 w = vec2(cos(ang), sin(ang));
			vec2 u = s_data[idx0];
			vec2 v_src = s_data[idx1];
			vec2 v = vec2(v_src.x * w.x - v_src.y * w.y, v_src.x * w.y + v_src.y * w.x);
			s_data[idx0] = u + v;
			s_data[idx1] = u - v;
		}
		memoryBarrierShared();
		barrier();
		ang_step *= 0.5;
		stage_shift++;
	}

	bool do_transpose = (params.flags & 2u) != 0u;
	bool real_only = (params.flags & 4u) != 0u;
	float sc = params.out_scale;

	if (real_only) {
		uint row_dst_base = params.dst_offset_u32 + row * n;
		for (uint i = tid; i < n; i += 256u) {
			dst_raw[row_dst_base + i] = s_data[i].x * sc;
		}
	} else if (do_transpose) {
		uint rows = params.dst_h;
		uint dst_row_base = params.dst_offset_u32 + row;
		for (uint i = tid; i < n; i += 256u) {
			vec2 v = s_data[i] * sc;
			uint out_idx = (dst_row_base + i * rows) * 2u;
			dst_raw[out_idx + 0u] = v.x;
			dst_raw[out_idx + 1u] = v.y;
		}
	} else {
		uint row_dst_base = params.dst_offset_u32 + row * n;
		for (uint i = tid; i < n; i += 256u) {
			vec2 v = s_data[i] * sc;
			uint out_idx = (row_dst_base + i) * 2u;
			dst_raw[out_idx + 0u] = v.x;
			dst_raw[out_idx + 1u] = v.y;
		}
	}
}
