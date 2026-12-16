#[compute]
#version 450

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SrcSpectrum {
	vec2 z_freq[];
};

layout(set = 0, binding = 1, std430) writeonly buffer DstSpectrum {
	vec2 h_freq[];
};

layout(set = 0, binding = 2, std430) writeonly buffer DstEnergy {
	vec2 wg_energy[]; // x = missed_energy, y = total_energy
};

layout(push_constant, std430) uniform Params {
	uint src_w; // unused
	uint src_h; // unused
	uint dst_w; // w (kx in 0..w-1)
	uint dst_h; // h (ky in 0..h-1), stored transposed as idx = kx * h + ky
	uint flags; // bit 0: has_low_cut
	uint factor; // unused
	uint src_offset_u32; // vec2 offset in z_freq
	uint dst_offset_u32; // vec2 offset in h_freq
	uint energy_offset_u32; // vec2 offset in wg_energy
	float d_inv;
	float two_pi_sq_sig2;
	float out_scale;
} params;

shared vec2 s_energy[256];

const float kTwoPi = 6.28318530717958647692;

void main() {
	uint kx = gl_GlobalInvocationID.x;
	uint ky = gl_GlobalInvocationID.y;
	uint tid = gl_LocalInvocationID.y * 16u + gl_LocalInvocationID.x;

	vec2 local_e = vec2(0.0);

	if (kx < params.dst_w && ky < params.dst_h) {
		uint idx = kx * params.dst_h + ky;
		if (kx == 0u && ky == 0u) {
			h_freq[params.dst_offset_u32 + idx] = vec2(0.0);
		} else {
			uint kx_neg = (kx == 0u) ? 0u : (params.dst_w - kx);
			uint ky_neg = (ky == 0u) ? 0u : (params.dst_h - ky);
			vec2 zk = z_freq[params.src_offset_u32 + idx];
			vec2 zm = z_freq[params.src_offset_u32 + kx_neg * params.dst_h + ky_neg];
			vec2 zm_conj = vec2(zm.x, -zm.y);

			vec2 gx = 0.5 * (zk + zm_conj);
			vec2 diff = zk - zm_conj;
			vec2 gy = vec2(0.5 * diff.y, -0.5 * diff.x);

			float ax = kTwoPi * float(kx) / float(params.dst_w);
			float ay = kTwoPi * float(ky) / float(params.dst_h);
			vec2 fx = vec2((cos(ax) - 1.0) * params.d_inv, sin(ax) * params.d_inv);
			vec2 fy = vec2((cos(ay) - 1.0) * params.d_inv, sin(ay) * params.d_inv);

			float denom = dot(fx, fx) + dot(fy, fy);
			if (denom <= 1e-18) {
				h_freq[params.dst_offset_u32 + idx] = vec2(0.0);
			} else {
				vec2 num = vec2(
					(fx.x * gx.x + fx.y * gx.y) + (fy.x * gy.x + fy.y * gy.y),
					(fx.x * gx.y - fx.y * gx.x) + (fy.x * gy.y - fy.y * gy.x)
				);
				vec2 h = num / denom;

				vec2 rx = vec2(fx.x * h.x - fx.y * h.y, fx.x * h.y + fx.y * h.x) - gx;
				vec2 ry = vec2(fy.x * h.x - fy.y * h.y, fy.x * h.y + fy.y * h.x) - gy;
				local_e = vec2(dot(rx, rx) + dot(ry, ry), dot(gx, gx) + dot(gy, gy));

				if ((params.flags & 1u) != 0u) {
					int kx_s = (kx <= (params.dst_w >> 1u)) ? int(kx) : (int(kx) - int(params.dst_w));
					int ky_s = (ky <= (params.dst_h >> 1u)) ? int(ky) : (int(ky) - int(params.dst_h));
					float fx_n = float(kx_s) / float(params.dst_w);
					float fy_n = float(ky_s) / float(params.dst_h);
					float cut = params.two_pi_sq_sig2 * (fx_n * fx_n + fy_n * fy_n);
					float keep = cut < 1e-3 ? cut * (1.0 - 0.5 * cut) : 1.0 - exp(-cut);
					h *= keep;
				}
				h_freq[params.dst_offset_u32 + idx] = h;
			}
		}
	}

	s_energy[tid] = local_e;
	memoryBarrierShared();
	barrier();

	for (uint stride = 128u; stride > 0u; stride >>= 1u) {
		if (tid < stride) {
			s_energy[tid] += s_energy[tid + stride];
		}
		memoryBarrierShared();
		barrier();
	}

	if (tid == 0u) {
		uint wg_idx = gl_WorkGroupID.y * gl_NumWorkGroups.x + gl_WorkGroupID.x;
		wg_energy[params.energy_offset_u32 + wg_idx] = s_energy[0];
	}
}
