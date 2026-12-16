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
	uint src_w; // unused here
	uint src_h; // unused here
	uint dst_w; // cols: 1D FFT length N (power of two in [2, 2048])
	uint dst_h; // rows: number of 1D rows to transform
	uint flags; // bit 0: inverse, bit 1: transpose_out, bit 2: real_only_out
	uint factor; // unused
	uint src_offset_u32; // vec2 element offset in src_data
	uint dst_offset_u32; // element offset in dst_raw (vec2 offset if complex, float offset if real_only)
	uint energy_offset_u32;
	float d_inv;
	float two_pi_sq_sig2;
	float out_scale;
} params;

// 2048 * 8 bytes = 16,384 bytes (fits within Vulkan 1.0 guaranteed minimum maxComputeSharedMemorySize).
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
	uint row_src_base = params.src_offset_u32 + row * n;

	// Bit-reversed load into shared memory.
	for (uint i = tid; i < n; i += 256u) {
		uint rev = bitfieldReverse(i) >> (32u - log2n);
		s_data[rev] = src_data[row_src_base + i];
	}
	memoryBarrierShared();
	barrier();

	bool is_inv = (params.flags & 1u) != 0u;
	float sign_val = is_inv ? 1.0 : -1.0;
	uint half_n = n >> 1u;

	for (uint half_len = 1u; half_len < n; half_len <<= 1u) {
		uint len = half_len << 1u;
		float ang_step = sign_val * kTwoPi / float(len);
		uint mask = half_len - 1u;
		uint stage_shift = uint(findMSB(half_len));

		for (uint b = tid; b < half_n; b += 256u) {
			uint group = b >> stage_shift;
			uint j = b & mask;
			uint idx0 = group * len + j;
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
		for (uint i = tid; i < n; i += 256u) {
			vec2 v = s_data[i] * sc;
			uint out_idx = (params.dst_offset_u32 + i * rows + row) * 2u;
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
