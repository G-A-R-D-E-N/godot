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
	uint reserved0;
	uint reserved1;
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

shared float s_tile[18][18];

struct TileTap {
	bool in_bounds;
	uint src_pix;
	uint c00;
	uint c01;
	uint c10;
	uint c11;
	float wx;
	float wy;
};

TileTap setup_tap(int y, int x) {
	TileTap t;
	t.in_bounds = y >= 0 && y < int(params.tile_h) && x >= 0 && x < int(params.tile_w);
	if (!t.in_bounds) {
		t.src_pix = 0u;
		t.c00 = 0u;
		t.c01 = 0u;
		t.c10 = 0u;
		t.c11 = 0u;
		t.wx = 0.0;
		t.wy = 0.0;
		return t;
	}
	t.src_pix = uint(y) * params.tile_w + uint(x);
	if (params.pass_idx == 0u) {
		float fy = clamp((float(y) + 0.5) * 0.5 - 0.5, 0.0, float(params.coarse_h) - 1.0);
		float fx = clamp((float(x) + 0.5) * 0.5 - 0.5, 0.0, float(params.coarse_w) - 1.0);
		int y0 = int(floor(fy));
		int x0 = int(floor(fx));
		int y1 = min(y0 + 1, int(params.coarse_h) - 1);
		int x1 = min(x0 + 1, int(params.coarse_w) - 1);
		t.wy = fy - float(y0);
		t.wx = fx - float(x0);
		uint r0 = uint(y0) * params.coarse_w;
		uint r1 = uint(y1) * params.coarse_w;
		t.c00 = r0 + uint(x0);
		t.c01 = r0 + uint(x1);
		t.c10 = r1 + uint(x0);
		t.c11 = r1 + uint(x1);
	}
	return t;
}

float eval_tap(uint c, uint coarse_plane, uint src_plane, TileTap t) {
	if (!t.in_bounds) {
		return 0.0;
	}
	if (params.pass_idx == 0u) {
		if (c < params.coarse_ch) {
			uint plane = c * coarse_plane;
			float v00 = float(z_coarse[plane + t.c00]);
			float v01 = float(z_coarse[plane + t.c01]);
			float v10 = float(z_coarse[plane + t.c10]);
			float v11 = float(z_coarse[plane + t.c11]);
			return mix(mix(v00, v01, t.wx), mix(v10, v11, t.wx), t.wy);
		}
		return float(src_buf[(c - params.coarse_ch) * src_plane + t.src_pix]);
	}
	return float(src_buf[c * src_plane + t.src_pix]);
}

void main() {
	uint oc_base = gl_GlobalInvocationID.z * 4u;
	if (oc_base >= params.out_ch) {
		return;
	}
	int base_x = int(gl_WorkGroupID.x * 16u) - 1;
	int base_y = int(gl_WorkGroupID.y * 16u) - 1;
	uint lx = gl_LocalInvocationID.x;
	uint ly = gl_LocalInvocationID.y;
	uint tid = ly * 16u + lx;

	vec4 acc = vec4(
			float(weights[params.bias_offset + oc_base + 0u]),
			float(weights[params.bias_offset + oc_base + 1u]),
			float(weights[params.bias_offset + oc_base + 2u]),
			float(weights[params.bias_offset + oc_base + 3u]));

	uint stride_oc = params.in_ch * 9u;
	uint w0_base = params.weight_offset + (oc_base + 0u) * stride_oc;
	uint w1_base = params.weight_offset + (oc_base + 1u) * stride_oc;
	uint w2_base = params.weight_offset + (oc_base + 2u) * stride_oc;
	uint w3_base = params.weight_offset + (oc_base + 3u) * stride_oc;

	uint sy0 = tid / 18u;
	uint sx0 = tid - sy0 * 18u;
	TileTap tap0 = setup_tap(base_y + int(sy0), base_x + int(sx0));
	bool has_tap1 = tid < 68u;
	uint sy1 = 0u;
	uint sx1 = 0u;
	TileTap tap1;
	if (has_tap1) {
		uint idx1 = tid + 256u;
		sy1 = idx1 / 18u;
		sx1 = idx1 - sy1 * 18u;
		tap1 = setup_tap(base_y + int(sy1), base_x + int(sx1));
	}

	uint coarse_plane = params.coarse_h * params.coarse_w;
	uint src_plane = params.tile_h * params.tile_w;
	for (uint ic = 0u; ic < params.in_ch; ++ic) {
		s_tile[sy0][sx0] = eval_tap(ic, coarse_plane, src_plane, tap0);
		if (has_tap1) {
			s_tile[sy1][sx1] = eval_tap(ic, coarse_plane, src_plane, tap1);
		}
		barrier();

		uint ic_off = ic * 9u;
		for (uint ky = 0u; ky < 3u; ++ky) {
			for (uint kx = 0u; kx < 3u; ++kx) {
				float v = s_tile[ly + ky][lx + kx];
				uint k_idx = ic_off + ky * 3u + kx;
				acc.x += v * float(weights[w0_base + k_idx]);
				acc.y += v * float(weights[w1_base + k_idx]);
				acc.z += v * float(weights[w2_base + k_idx]);
				acc.w += v * float(weights[w3_base + k_idx]);
			}
		}
		barrier();
	}

	uint gx = gl_GlobalInvocationID.x;
	uint gy = gl_GlobalInvocationID.y;
	if (gx >= params.tile_w || gy >= params.tile_h) {
		return;
	}
	uint spatial = params.tile_h * params.tile_w;
	uint pix = gy * params.tile_w + gx;
	vec4 act = mix(acc * 0.05, acc, greaterThanEqual(acc, vec4(0.0)));
	dst_buf[(oc_base + 0u) * spatial + pix] = float16_t(act.x);
	dst_buf[(oc_base + 1u) * spatial + pix] = float16_t(act.y);
	dst_buf[(oc_base + 2u) * spatial + pix] = float16_t(act.z);
	dst_buf[(oc_base + 3u) * spatial + pix] = float16_t(act.w);
}
