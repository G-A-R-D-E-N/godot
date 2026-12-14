#[compute]
#version 450

layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer InBuf {
	vec2 in_data[];
};

layout(set = 0, binding = 1, std430) writeonly buffer OutBuf {
	vec2 out_data[];
};

layout(push_constant, std430) uniform Params {
	uint width; // N (length of each 1D FFT row, power of 2 <= 2048)
	uint height; // number of rows
	uint direction; // 0 = forward (-1), 1 = inverse (+1)
	uint stage_or_stride; // 1 = transpose output to (width x height)
	float d_inv;
	float sigma_cells;
	float scale; // 1.0 for forward, 1.0/N for inverse
	float pad0;
} params;

shared vec2 s_data[2048];

const float TWO_PI = 6.28318530717958647692;

uint bit_reverse(uint x, uint log2n) {
	uint r = 0u;
	for (uint i = 0u; i < log2n; i++) {
		r = (r << 1u) | (x & 1u);
		x >>= 1u;
	}
	return r;
}

void main() {
	uint row = gl_WorkGroupID.x;
	if (row >= params.height) {
		return;
	}
	uint n = params.width;
	uint log2n = findMSB(n);
	uint tid = gl_LocalInvocationID.x;

	for (uint i = tid; i < n; i += 256u) {
		uint rev = bit_reverse(i, log2n);
		s_data[rev] = in_data[row * n + i];
	}
	barrier();

	float sign_dir = (params.direction == 0u) ? -1.0 : 1.0;
	for (uint len = 2u; len <= n; len <<= 1u) {
		uint half_len = len >> 1u;
		uint pairs = n >> 1u;
		for (uint p = tid; p < pairs; p += 256u) {
			uint block = p / half_len;
			uint j = p - block * half_len;
			uint idx0 = block * len + j;
			uint idx1 = idx0 + half_len;

			float ang = sign_dir * TWO_PI * float(j) / float(len);
			vec2 w = vec2(cos(ang), sin(ang));
			vec2 u = s_data[idx0];
			vec2 v_src = s_data[idx1];
			vec2 v = vec2(v_src.x * w.x - v_src.y * w.y, v_src.x * w.y + v_src.y * w.x);
			s_data[idx0] = u + v;
			s_data[idx1] = u - v;
		}
		barrier();
	}

	for (uint i = tid; i < n; i += 256u) {
		vec2 val = s_data[i] * params.scale;
		if (params.stage_or_stride != 0u) {
			out_data[i * params.height + row] = val;
		} else {
			out_data[row * n + i] = val;
		}
	}
}
