#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_shader_16bit_storage : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

layout(push_constant, std430) uniform Params {
	uint out_w;
	uint out_h;
	uint fine_w;
	uint fine_h;
	uint coarse_w;
	uint coarse_h;
	uint c_micro;
	uint c_fine;
	uint c_coarse;
	uint hidden;
	uint total_weight_f16;
	uint pad0;
}
params;

layout(set = 0, binding = 0, std430) restrict readonly buffer MlpWeightsBuf {
	float16_t mlp_w[];
};

layout(set = 0, binding = 1, std430) restrict readonly buffer MicroBuf {
	float16_t grid_micro[];
};

layout(set = 0, binding = 2, std430) restrict readonly buffer FineBuf {
	float16_t grid_fine[];
};

layout(set = 0, binding = 3, std430) restrict readonly buffer CoarseBuf {
	float16_t grid_coarse[];
};

layout(set = 0, binding = 4, std430) restrict writeonly buffer PbrOutBuf {
	float16_t pbr_out[];
};

shared float s_w[4096];

float gelu_exact(float x) {
	return 0.5 * x * (1.0 + tanh(0.7978845608 * (x + 0.044715 * x * x * x)));
}

float sample_fine_half_pixel(uint c, uint y, uint x) {
	float fy = clamp((float(y) + 0.5) * 0.5 - 0.5, 0.0, float(params.fine_h) - 1.0);
	float fx = clamp((float(x) + 0.5) * 0.5 - 0.5, 0.0, float(params.fine_w) - 1.0);
	uint y0 = uint(floor(fy));
	uint x0 = uint(floor(fx));
	uint y1 = min(y0 + 1u, params.fine_h - 1u);
	uint x1 = min(x0 + 1u, params.fine_w - 1u);
	float wy = fy - float(y0);
	float wx = fx - float(x0);
	uint plane = c * params.fine_h * params.fine_w;
	float v00 = float(grid_fine[plane + y0 * params.fine_w + x0]);
	float v01 = float(grid_fine[plane + y0 * params.fine_w + x1]);
	float v10 = float(grid_fine[plane + y1 * params.fine_w + x0]);
	float v11 = float(grid_fine[plane + y1 * params.fine_w + x1]);
	return mix(mix(v00, v01, wx), mix(v10, v11, wx), wy);
}

float sample_coarse_half_pixel(uint c, uint y, uint x) {
	float fy = clamp((float(y) + 0.5) * 0.25 - 0.5, 0.0, float(params.coarse_h) - 1.0);
	float fx = clamp((float(x) + 0.5) * 0.25 - 0.5, 0.0, float(params.coarse_w) - 1.0);
	uint y0 = uint(floor(fy));
	uint x0 = uint(floor(fx));
	uint y1 = min(y0 + 1u, params.coarse_h - 1u);
	uint x1 = min(x0 + 1u, params.coarse_w - 1u);
	float wy = fy - float(y0);
	float wx = fx - float(x0);
	uint plane = c * params.coarse_h * params.coarse_w;
	float v00 = float(grid_coarse[plane + y0 * params.coarse_w + x0]);
	float v01 = float(grid_coarse[plane + y0 * params.coarse_w + x1]);
	float v10 = float(grid_coarse[plane + y1 * params.coarse_w + x0]);
	float v11 = float(grid_coarse[plane + y1 * params.coarse_w + x1]);
	return mix(mix(v00, v01, wx), mix(v10, v11, wx), wy);
}

void main() {
	uint tid = gl_LocalInvocationID.y * 16u + gl_LocalInvocationID.x;
	for (uint i = tid; i < params.total_weight_f16; i += 256u) {
		s_w[i] = float(mlp_w[i]);
	}
	barrier();

	uint x = gl_GlobalInvocationID.x;
	uint y = gl_GlobalInvocationID.y;
	if (x >= params.out_w || y >= params.out_h) {
		return;
	}

	uint in_ch = params.c_micro + params.c_fine + params.c_coarse;
	uint spatial = params.out_h * params.out_w;
	uint pix = y * params.out_w + x;

	float feat[16];
	uint fi = 0u;
	for (uint c = 0u; c < params.c_micro; ++c) {
		feat[fi++] = float(grid_micro[c * spatial + pix]);
	}
	for (uint c = 0u; c < params.c_fine; ++c) {
		feat[fi++] = sample_fine_half_pixel(c, y, x);
	}
	for (uint c = 0u; c < params.c_coarse; ++c) {
		feat[fi++] = sample_coarse_half_pixel(c, y, x);
	}

	uint h = params.hidden;
	uint w0_off = 0u;
	uint b0_off = w0_off + h * in_ch;
	uint w1_off = b0_off + h;
	uint b1_off = w1_off + h * h;
	uint w2_off = b1_off + h;
	uint b2_off = w2_off + 10u * h;

	float h0[48];
	for (uint i = 0u; i < h; ++i) {
		float acc = s_w[b0_off + i];
		uint row = w0_off + i * in_ch;
		for (uint j = 0u; j < in_ch; ++j) {
			acc += feat[j] * s_w[row + j];
		}
		h0[i] = gelu_exact(acc);
	}

	float h1[48];
	for (uint i = 0u; i < h; ++i) {
		float acc = s_w[b1_off + i];
		uint row = w1_off + i * h;
		for (uint j = 0u; j < h; ++j) {
			acc += h0[j] * s_w[row + j];
		}
		h1[i] = gelu_exact(acc);
	}

	for (uint oc = 0u; oc < 10u; ++oc) {
		float acc = s_w[b2_off + oc];
		uint row = w2_off + oc * h;
		for (uint j = 0u; j < h; ++j) {
			acc += h1[j] * s_w[row + j];
		}
		pbr_out[oc * spatial + pix] = float16_t(1.0 / (1.0 + exp(-acc)));
	}
}
