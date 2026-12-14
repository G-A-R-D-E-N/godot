#[compute]
#version 450

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer ZFreqBuf {
	vec2 z_freq[];
};

layout(set = 0, binding = 1, std430) writeonly buffer HFreqBuf {
	vec2 h_freq[];
};

layout(push_constant, std430) uniform Params {
	uint width;
	uint height;
	uint direction;
	uint stage_or_stride;
	float d_inv;
	float sigma_cells;
	float scale;
	float pad0;
} params;

const float PI = 3.14159265358979323846;
const float TWO_PI = 6.28318530717958647692;

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}

	uint idx = gid.y * params.width + gid.x;
	if (gid.x == 0u && gid.y == 0u) {
		h_freq[0] = vec2(0.0);
		return;
	}

	uint kx_neg = (params.width - gid.x) % params.width;
	uint ky_neg = (params.height - gid.y) % params.height;

	vec2 zk = z_freq[idx];
	vec2 zm = z_freq[ky_neg * params.width + kx_neg];
	vec2 zm_conj = vec2(zm.x, -zm.y);

	vec2 gx = 0.5 * (zk + zm_conj);
	vec2 diff = zk - zm_conj;
	vec2 gy = vec2(0.5 * diff.y, -0.5 * diff.x);

	float ax = TWO_PI * float(gid.x) / float(params.width);
	float ay = TWO_PI * float(gid.y) / float(params.height);
	vec2 fx = vec2(cos(ax) - 1.0, sin(ax)) * params.d_inv;
	vec2 fy = vec2(cos(ay) - 1.0, sin(ay)) * params.d_inv;

	float denom = dot(fx, fx) + dot(fy, fy);
	if (denom <= 1e-12) {
		h_freq[idx] = vec2(0.0);
		return;
	}

	vec2 num = vec2(
		(fx.x * gx.x + fx.y * gx.y) + (fy.x * gy.x + fy.y * gy.y),
		(fx.x * gx.y - fx.y * gx.x) + (fy.x * gy.y - fy.y * gy.x)
	);
	vec2 h = num / denom;

	if (params.sigma_cells > 0.0) {
		int kxs = (gid.x <= params.width / 2u) ? int(gid.x) : int(gid.x) - int(params.width);
		int kys = (gid.y <= params.height / 2u) ? int(gid.y) : int(gid.y) - int(params.height);
		float fxn = float(kxs) / float(params.width);
		float fyn = float(kys) / float(params.height);
		float keep = 1.0 - exp(-2.0 * PI * PI * params.sigma_cells * params.sigma_cells * (fxn * fxn + fyn * fyn));
		h *= keep;
	}
	h_freq[idx] = h;
}
