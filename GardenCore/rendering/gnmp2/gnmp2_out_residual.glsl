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

int read_residual_i8(uint elem_idx) {
	return bitfieldExtract(residual_q[elem_idx >> 2u], int((elem_idx & 3u) << 3u), 8);
}

struct BilinearTap {
	bool in_bounds;
	uint i00;
	uint i01;
	uint i10;
	uint i11;
	float wx;
	float wy;
};

BilinearTap setup_f2_tap(int y1, int x1) {
	BilinearTap t;
	t.in_bounds = y1 >= 0 && y1 < int(params.full_tile_h) && x1 >= 0 && x1 < int(params.full_tile_w);
	if (!t.in_bounds) {
		t.i00 = 0u;
		t.i01 = 0u;
		t.i10 = 0u;
		t.i11 = 0u;
		t.wx = 0.0;
		t.wy = 0.0;
		return t;
	}
	float fy = clamp((float(y1) + 0.5) * 0.5 - 0.5, 0.0, float(params.f2_h) - 1.0);
	float fx = clamp((float(x1) + 0.5) * 0.5 - 0.5, 0.0, float(params.f2_w) - 1.0);
	int y0 = int(floor(fy));
	int x0 = int(floor(fx));
	int y_hi = min(y0 + 1, int(params.f2_h) - 1);
	int x_hi = min(x0 + 1, int(params.f2_w) - 1);
	t.wy = fy - float(y0);
	t.wx = fx - float(x0);
	uint r0 = uint(y0) * params.f2_w;
	uint r1 = uint(y_hi) * params.f2_w;
	t.i00 = r0 + uint(x0);
	t.i01 = r0 + uint(x_hi);
	t.i10 = r1 + uint(x0);
	t.i11 = r1 + uint(x_hi);
	return t;
}

float eval_f2_tap(uint plane, BilinearTap t) {
	if (!t.in_bounds) {
		return 0.0;
	}
	float v00 = float(f2_buf[plane + t.i00]);
	float v01 = float(f2_buf[plane + t.i01]);
	float v10 = float(f2_buf[plane + t.i10]);
	float v11 = float(f2_buf[plane + t.i11]);
	return mix(mix(v00, v01, t.wx), mix(v10, v11, t.wx), t.wy);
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

	uint sy0 = tid / 18u;
	uint sx0 = tid - sy0 * 18u;
	BilinearTap tap0 = setup_f2_tap(base_y + int(sy0), base_x + int(sx0));
	bool has_tap1 = tid < 68u;
	uint sy1 = 0u;
	uint sx1 = 0u;
	BilinearTap tap1;
	if (has_tap1) {
		uint idx1 = tid + 256u;
		sy1 = idx1 / 18u;
		sx1 = idx1 - sy1 * 18u;
		tap1 = setup_f2_tap(base_y + int(sy1), base_x + int(sx1));
	}

	uint f2_plane_stride = params.f2_h * params.f2_w;
	uint stride_mc = params.hidden_ch * 9u;
	for (uint ic = 0u; ic < params.hidden_ch; ++ic) {
		uint plane = ic * f2_plane_stride;
		s_tile[sy0][sx0] = eval_f2_tap(plane, tap0);
		if (has_tap1) {
			s_tile[sy1][sx1] = eval_f2_tap(plane, tap1);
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
			val = 1.0 / (1.0 + exp2(-raw * 1.44269504));
			if (params.has_residual != 0u) {
				int rq = read_residual_i8(oc * spatial + pix);
				val = clamp(val + float(rq) * res_steps[oc], 0.0, 1.0);
			}
		}
		pbr_out[oc * spatial + pix] = float16_t(val);
	}
}
