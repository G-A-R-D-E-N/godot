#[compute]
#version 450

layout(local_size_x = 256, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer HSpatialBuf {
	vec2 h_spatial[];
};

layout(set = 0, binding = 1, std430) writeonly buffer OutFloatBuf {
	float out_heights[];
};

layout(push_constant, std430) uniform Params {
	uint width;
	uint height;
	uint direction; // 0 = raw mean-subtracted, 1 = normalized [0,1]
	uint stage_or_stride;
	float d_inv; // mean
	float sigma_cells; // low
	float scale; // high - low
	float pad0;
} params;

void main() {
	uint idx = gl_GlobalInvocationID.x;
	uint n = params.width * params.height;
	if (idx >= n) {
		return;
	}

	float centered = h_spatial[idx].x - params.d_inv;
	if (params.direction == 0u) {
		out_heights[idx] = centered;
	} else if (params.scale > 0.0) {
		out_heights[idx] = clamp((centered - params.sigma_cells) / params.scale, 0.0, 1.0);
	} else {
		out_heights[idx] = 0.0;
	}
}
