#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_shader_16bit_storage : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

layout(push_constant, std430) uniform Params {
	uint tile_w;
	uint tile_h;
	uint coarse_w;
	uint coarse_h;
	uint in_ch;
	uint out_ch;
	uint coarse_ch;
	uint pass_idx;
	uint weight_offset;
	uint bias_offset;
	uint pad_left;
	uint pad_top;
}
params;

layout(set = 0, binding = 0, std430) restrict readonly buffer WeightsBuf {
	float16_t weights[];
};

layout(set = 0, binding = 1, std430) restrict readonly buffer CoarseBuf {
	float16_t z_coarse[];
};

layout(set = 0, binding = 2, std430) restrict readonly buffer MidOrSrcBuf {
	float16_t src_buf[];
};

layout(set = 0, binding = 3, std430) restrict writeonly buffer DstBuf {
	float16_t dst_buf[];
};

float sample_coarse_bilinear_half_pixel(uint c, int y4, int x4) {
	float fy = clamp((float(y4) + 0.5) * 0.5 - 0.5, 0.0, float(params.coarse_h) - 1.0);
	float fx = clamp((float(x4) + 0.5) * 0.5 - 0.5, 0.0, float(params.coarse_w) - 1.0);
	int y0 = int(floor(fy));
	int x0 = int(floor(fx));
	int y1 = min(y0 + 1, int(params.coarse_h) - 1);
	int x1 = min(x0 + 1, int(params.coarse_w) - 1);
	float wy = fy - float(y0);
	float wx = fx - float(x0);
	uint plane = c * params.coarse_h * params.coarse_w;
	float v00 = float(z_coarse[plane + uint(y0) * params.coarse_w + uint(x0)]);
	float v01 = float(z_coarse[plane + uint(y0) * params.coarse_w + uint(x1)]);
	float v10 = float(z_coarse[plane + uint(y1) * params.coarse_w + uint(x0)]);
	float v11 = float(z_coarse[plane + uint(y1) * params.coarse_w + uint(x1)]);
	return mix(mix(v00, v01, wx), mix(v10, v11, wx), wy);
}

float load_input(uint c, int y, int x) {
	if (y < 0 || y >= int(params.tile_h) || x < 0 || x >= int(params.tile_w)) {
		return 0.0;
	}
	if (params.pass_idx == 0u) {
		if (c < params.coarse_ch) {
			return sample_coarse_bilinear_half_pixel(c, y, x);
		}
		uint mc = c - params.coarse_ch;
		return float(src_buf[mc * params.tile_h * params.tile_w + uint(y) * params.tile_w + uint(x)]);
	}
	return float(src_buf[c * params.tile_h * params.tile_w + uint(y) * params.tile_w + uint(x)]);
}

void main() {
	uint x = gl_GlobalInvocationID.x;
	uint y = gl_GlobalInvocationID.y;
	if (x >= params.tile_w || y >= params.tile_h) {
		return;
	}
	uint spatial = params.tile_h * params.tile_w;
	uint pix = y * params.tile_w + x;

	for (uint oc = 0u; oc < params.out_ch; ++oc) {
		float acc = float(weights[params.bias_offset + oc]);
		uint w_oc = params.weight_offset + oc * params.in_ch * 9u;
		for (uint ic = 0u; ic < params.in_ch; ++ic) {
			uint w_ic = w_oc + ic * 9u;
			for (int ky = -1; ky <= 1; ++ky) {
				for (int kx = -1; kx <= 1; ++kx) {
					float v = load_input(ic, int(y) + ky, int(x) + kx);
					float w = float(weights[w_ic + uint((ky + 1) * 3 + (kx + 1))]);
					acc += v * w;
				}
			}
		}
		float act = acc >= 0.0 ? acc : acc * 0.05;
		dst_buf[oc * spatial + pix] = float16_t(act);
	}
}
