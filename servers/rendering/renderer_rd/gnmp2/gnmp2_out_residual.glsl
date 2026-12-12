#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_shader_16bit_storage : require
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

layout(push_constant, std430) uniform Params {
	uint out_w;
	uint out_h;
	uint crop_x;
	uint crop_y;
	uint full_tile_w;
	uint full_tile_h;
	uint f2_w;
	uint f2_h;
	uint hidden_ch;
	uint mid_out_ch;
	uint conv1_w_off;
	uint conv1_b_off;
	uint proj_w_off;
	uint proj_b_off;
	uint const_mask;
	uint has_residual;
}
params;

layout(set = 0, binding = 0, std430) restrict readonly buffer WeightsBuf {
	float16_t weights[];
};

layout(set = 0, binding = 1, std430) restrict readonly buffer F2Buf {
	float16_t f2_buf[];
};

layout(set = 0, binding = 2, std430) restrict readonly buffer ConstAndStepBuf {
	float const_vals[10];
	float res_steps[10];
};

layout(set = 0, binding = 3, std430) restrict readonly buffer ResidualTileBuf {
	int residual_q[];
};

layout(set = 0, binding = 4, std430) restrict writeonly buffer PbrOutBuf {
	float16_t pbr_out[];
};

shared float s_tile[18][18];

float sample_f2_bilinear_half_pixel(uint c, int y1, int x1) {
	if (y1 < 0 || y1 >= int(params.full_tile_h) || x1 < 0 || x1 >= int(params.full_tile_w)) {
		return 0.0;
	}
	float fy = clamp((float(y1) + 0.5) * 0.5 - 0.5, 0.0, float(params.f2_h) - 1.0);
	float fx = clamp((float(x1) + 0.5) * 0.5 - 0.5, 0.0, float(params.f2_w) - 1.0);
	int y0 = int(floor(fy));
	int x0 = int(floor(fx));
	int y_hi = min(y0 + 1, int(params.f2_h) - 1);
	int x_hi = min(x0 + 1, int(params.f2_w) - 1);
	float wy = fy - float(y0);
	float wx = fx - float(x0);
	uint plane = c * params.f2_h * params.f2_w;
	float v00 = float(f2_buf[plane + uint(y0) * params.f2_w + uint(x0)]);
	float v01 = float(f2_buf[plane + uint(y0) * params.f2_w + uint(x_hi)]);
	float v10 = float(f2_buf[plane + uint(y_hi) * params.f2_w + uint(x0)]);
	float v11 = float(f2_buf[plane + uint(y_hi) * params.f2_w + uint(x_hi)]);
	return mix(mix(v00, v01, wx), mix(v10, v11, wx), wy);
}

int read_residual_i8(uint elem_idx) {
	uint word = uint(residual_q[elem_idx >> 2u]);
	uint shift = (elem_idx & 3u) * 8u;
	int byte_val = int((word >> shift) & 0xFFu);
	return byte_val >= 128 ? (byte_val - 256) : byte_val;
}

void main() {
	if (params.hidden_ch == 0u || params.hidden_ch > 64u || (params.hidden_ch & 1u) != 0u || params.mid_out_ch == 0u || params.mid_out_ch > 32u) {
		return;
	}

	int base_x = int(gl_WorkGroupID.x * 16u + params.crop_x) - 1;
	int base_y = int(gl_WorkGroupID.y * 16u + params.crop_y) - 1;
	uint lx = gl_LocalInvocationID.x;
	uint ly = gl_LocalInvocationID.y;
	uint tid = ly * 16u + lx;

	float f1[32];
	for (uint mc = 0u; mc < params.mid_out_ch; ++mc) {
		f1[mc] = float(weights[params.conv1_b_off + mc]);
	}

	uint stride_mc = params.hidden_ch * 9u;
	for (uint ic = 0u; ic < params.hidden_ch; ++ic) {
		for (uint idx = tid; idx < 324u; idx += 256u) {
			uint sy = idx / 18u;
			uint sx = idx - sy * 18u;
			s_tile[sy][sx] = sample_f2_bilinear_half_pixel(ic, base_y + int(sy), base_x + int(sx));
		}
		barrier();

		float p00 = s_tile[ly + 0u][lx + 0u];
		float p01 = s_tile[ly + 0u][lx + 1u];
		float p02 = s_tile[ly + 0u][lx + 2u];
		float p10 = s_tile[ly + 1u][lx + 0u];
		float p11 = s_tile[ly + 1u][lx + 1u];
		float p12 = s_tile[ly + 1u][lx + 2u];
		float p20 = s_tile[ly + 2u][lx + 0u];
		float p21 = s_tile[ly + 2u][lx + 1u];
		float p22 = s_tile[ly + 2u][lx + 2u];

		uint ic_off = ic * 9u;
		for (uint mc = 0u; mc < params.mid_out_ch; ++mc) {
			uint w_ic = params.conv1_w_off + mc * stride_mc + ic_off;
			f1[mc] += p00 * float(weights[w_ic + 0u]) + p01 * float(weights[w_ic + 1u]) + p02 * float(weights[w_ic + 2u]) + p10 * float(weights[w_ic + 3u]) + p11 * float(weights[w_ic + 4u]) + p12 * float(weights[w_ic + 5u]) + p20 * float(weights[w_ic + 6u]) + p21 * float(weights[w_ic + 7u]) + p22 * float(weights[w_ic + 8u]);
		}
		barrier();
	}

	uint ox = gl_GlobalInvocationID.x;
	uint oy = gl_GlobalInvocationID.y;
	if (ox >= params.out_w || oy >= params.out_h) {
		return;
	}
	for (uint mc = 0u; mc < params.mid_out_ch; ++mc) {
		f1[mc] = f1[mc] >= 0.0 ? f1[mc] : f1[mc] * 0.05;
	}

	uint spatial = params.out_h * params.out_w;
	uint pix = oy * params.out_w + ox;
	for (uint oc = 0u; oc < 10u; ++oc) {
		float val;
		if ((params.const_mask & (1u << oc)) != 0u) {
			val = const_vals[oc];
		} else {
			float raw = float(weights[params.proj_b_off + oc]);
			uint w_oc = params.proj_w_off + oc * params.mid_out_ch;
			for (uint mc = 0u; mc < params.mid_out_ch; ++mc) {
				raw += f1[mc] * float(weights[w_oc + mc]);
			}
			val = 1.0 / (1.0 + exp(-raw));
			if (params.has_residual != 0u) {
				int rq = read_residual_i8(oc * spatial + pix);
				val = clamp(val + float(rq) * res_steps[oc], 0.0, 1.0);
			}
		}
		pbr_out[oc * spatial + pix] = float16_t(val);
	}
}
