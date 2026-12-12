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
	uint mip_level;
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

shared float16_t s_w[4096];

f16vec4 gelu4(f16vec4 x) {
	vec4 xf = vec4(x);
	vec4 t = tanh(0.7978845608 * (xf + 0.044715 * xf * xf * xf));
	return f16vec4(0.5 * xf * (1.0 + t));
}

float16_t sample_fine_half_pixel(uint c, uint y, uint x) {
	if (params.mip_level >= 2u) {
		return float16_t(0.0);
	}
	if (params.mip_level == 1u) {
		return grid_fine[c * params.fine_h * params.fine_w + y * params.fine_w + x];
	}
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
	return float16_t(mix(mix(v00, v01, wx), mix(v10, v11, wx), wy));
}

float16_t sample_coarse_half_pixel(uint c, uint y, uint x) {
	if (params.mip_level >= 2u) {
		return grid_coarse[c * params.coarse_h * params.coarse_w + y * params.coarse_w + x];
	}
	float scale = params.mip_level == 1u ? 0.5 : 0.25;
	float fy = clamp((float(y) + 0.5) * scale - 0.5, 0.0, float(params.coarse_h) - 1.0);
	float fx = clamp((float(x) + 0.5) * scale - 0.5, 0.0, float(params.coarse_w) - 1.0);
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
	return float16_t(mix(mix(v00, v01, wx), mix(v10, v11, wx), wy));
}

void main() {
	uint in_ch = params.c_micro + params.c_fine + params.c_coarse;
	uint required_weights = 48u * in_ch + 48u + 48u * 48u + 48u + 10u * 48u + 10u;
	if (params.hidden != 48u || in_ch == 0u || in_ch > 16u || params.total_weight_f16 < required_weights || params.total_weight_f16 > 4096u) {
		return;
	}

	uint tid = gl_LocalInvocationID.y * 16u + gl_LocalInvocationID.x;
	for (uint i = tid; i < params.total_weight_f16; i += 256u) {
		s_w[i] = mlp_w[i];
	}
	barrier();

	uint x = gl_GlobalInvocationID.x;
	uint y = gl_GlobalInvocationID.y;
	if (x >= params.out_w || y >= params.out_h) {
		return;
	}

	uint spatial = params.out_h * params.out_w;
	uint pix = y * params.out_w + x;

	float16_t feat[16];
	uint fi = 0u;
	if (params.mip_level == 0u) {
		for (uint c = 0u; c < params.c_micro; ++c) {
			feat[fi++] = grid_micro[c * spatial + pix];
		}
	} else {
		for (uint c = 0u; c < params.c_micro; ++c) {
			feat[fi++] = float16_t(0.0);
		}
	}
	for (uint c = 0u; c < params.c_fine; ++c) {
		feat[fi++] = sample_fine_half_pixel(c, y, x);
	}
	for (uint c = 0u; c < params.c_coarse; ++c) {
		feat[fi++] = sample_coarse_half_pixel(c, y, x);
	}

	uint w0_off = 0u;
	uint b0_off = w0_off + 48u * in_ch;
	uint w1_off = b0_off + 48u;
	uint b1_off = w1_off + 48u * 48u;
	uint w2_off = b1_off + 48u;
	uint b2_off = w2_off + 10u * 48u;

	f16vec4 h0[12];
	for (uint g = 0u; g < 12u; ++g) {
		uint r0 = g * 4u;
		f16vec4 acc = f16vec4(s_w[b0_off + r0 + 0u], s_w[b0_off + r0 + 1u], s_w[b0_off + r0 + 2u], s_w[b0_off + r0 + 3u]);
		uint o0 = w0_off + (r0 + 0u) * in_ch;
		uint o1 = w0_off + (r0 + 1u) * in_ch;
		uint o2 = w0_off + (r0 + 2u) * in_ch;
		uint o3 = w0_off + (r0 + 3u) * in_ch;
		for (uint j = 0u; j < in_ch; ++j) {
			f16vec4 fv = f16vec4(feat[j]);
			f16vec4 wv = f16vec4(s_w[o0 + j], s_w[o1 + j], s_w[o2 + j], s_w[o3 + j]);
			acc = fma(fv, wv, acc);
		}
		h0[g] = gelu4(acc);
	}

	f16vec4 h1[12];
	for (uint g = 0u; g < 12u; ++g) {
		uint r0 = g * 4u;
		f16vec4 acc = f16vec4(s_w[b1_off + r0 + 0u], s_w[b1_off + r0 + 1u], s_w[b1_off + r0 + 2u], s_w[b1_off + r0 + 3u]);
		uint o0 = w1_off + (r0 + 0u) * 48u;
		uint o1 = w1_off + (r0 + 1u) * 48u;
		uint o2 = w1_off + (r0 + 2u) * 48u;
		uint o3 = w1_off + (r0 + 3u) * 48u;
		for (uint k = 0u; k < 12u; ++k) {
			f16vec4 hv = h0[k];
			uint c0 = k * 4u;
			acc = fma(f16vec4(hv.x), f16vec4(s_w[o0 + c0 + 0u], s_w[o1 + c0 + 0u], s_w[o2 + c0 + 0u], s_w[o3 + c0 + 0u]), acc);
			acc = fma(f16vec4(hv.y), f16vec4(s_w[o0 + c0 + 1u], s_w[o1 + c0 + 1u], s_w[o2 + c0 + 1u], s_w[o3 + c0 + 1u]), acc);
			acc = fma(f16vec4(hv.z), f16vec4(s_w[o0 + c0 + 2u], s_w[o1 + c0 + 2u], s_w[o2 + c0 + 2u], s_w[o3 + c0 + 2u]), acc);
			acc = fma(f16vec4(hv.w), f16vec4(s_w[o0 + c0 + 3u], s_w[o1 + c0 + 3u], s_w[o2 + c0 + 3u], s_w[o3 + c0 + 3u]), acc);
		}
		h1[g] = gelu4(acc);
	}

	for (uint oc = 0u; oc < 10u; ++oc) {
		float16_t acc = s_w[b2_off + oc];
		uint row = w2_off + oc * 48u;
		for (uint k = 0u; k < 12u; ++k) {
			f16vec4 hv = h1[k];
			uint c0 = k * 4u;
			f16vec4 wv = f16vec4(s_w[row + c0 + 0u], s_w[row + c0 + 1u], s_w[row + c0 + 2u], s_w[row + c0 + 3u]);
			f16vec4 prod = hv * wv;
			acc += (prod.x + prod.y) + (prod.z + prod.w);
		}
		pbr_out[oc * spatial + pix] = float16_t(1.0 / (1.0 + exp(-float(acc))));
	}
}
