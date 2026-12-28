#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source;
layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D dest;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	uint mip_level;
	int pad;
}
params;

shared uvec2 cache[14][14];
shared uint s_any_nonzero;

vec4 load_cache(int p_y, int p_x) {
	uvec2 p = cache[p_y][p_x];
	return vec4(unpackHalf2x16(p.x), unpackHalf2x16(p.y));
}

bool is_finite4(vec4 p_v) {
	uvec4 u = floatBitsToUint(p_v) & 0x7fffffffu;
	return max(max(u.x, u.y), max(u.z, u.w)) < 0x7f800000u;
}

const float WEIGHTS[7] = float[7](
		0.07130343198685299,
		0.1315141208431224,
		0.18987923288883812,
		0.21460642856237303,
		0.18987923288883812,
		0.1315141208431224,
		0.07130343198685299);

float get_weight(vec4 c, float min_weight) {
	return mix(min_weight, 1.0, c.a);
}

vec4 apply_gaus_horz(ivec2 local, float min_weight) {
	vec4 c0 = load_cache(local.y, local.x - 3);
	float w0 = WEIGHTS[0] * get_weight(c0, min_weight);

	vec4 c1 = load_cache(local.y, local.x - 2);
	float w1 = WEIGHTS[1] * get_weight(c1, min_weight);

	vec4 c2 = load_cache(local.y, local.x - 1);
	float w2 = WEIGHTS[2] * get_weight(c2, min_weight);

	vec4 c3 = load_cache(local.y, local.x);
	float w3 = WEIGHTS[3] * get_weight(c3, min_weight);

	vec4 c4 = load_cache(local.y, local.x + 1);
	float w4 = WEIGHTS[4] * get_weight(c4, min_weight);

	vec4 c5 = load_cache(local.y, local.x + 2);
	float w5 = WEIGHTS[5] * get_weight(c5, min_weight);

	vec4 c6 = load_cache(local.y, local.x + 3);
	float w6 = WEIGHTS[6] * get_weight(c6, min_weight);

	vec4 c = c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3 + c4 * w4 + c5 * w5 + c6 * w6;
	float w = w0 + w1 + w2 + w3 + w4 + w5 + w6;

	return w > 1e-6 ? c / w : vec4(0.0);
}

shared vec4 temp_cache[14][8];

vec4 apply_gaus_vert(ivec2 local, float min_weight) {
	vec4 c0 = temp_cache[local.y - 3][local.x];
	float w0 = WEIGHTS[0] * get_weight(c0, min_weight);

	vec4 c1 = temp_cache[local.y - 2][local.x];
	float w1 = WEIGHTS[1] * get_weight(c1, min_weight);

	vec4 c2 = temp_cache[local.y - 1][local.x];
	float w2 = WEIGHTS[2] * get_weight(c2, min_weight);

	vec4 c3 = temp_cache[local.y][local.x];
	float w3 = WEIGHTS[3] * get_weight(c3, min_weight);

	vec4 c4 = temp_cache[local.y + 1][local.x];
	float w4 = WEIGHTS[4] * get_weight(c4, min_weight);

	vec4 c5 = temp_cache[local.y + 2][local.x];
	float w5 = WEIGHTS[5] * get_weight(c5, min_weight);

	vec4 c6 = temp_cache[local.y + 3][local.x];
	float w6 = WEIGHTS[6] * get_weight(c6, min_weight);

	vec4 c = c0 * w0 + c1 * w1 + c2 * w2 + c3 * w3 + c4 * w4 + c5 * w5 + c6 * w6;
	float w = w0 + w1 + w2 + w3 + w4 + w5 + w6;

	return w > 1e-6 ? c / w : vec4(0.0);
}

vec4 get_sample(ivec2 pixel_pos, vec2 inv_size) {
	vec4 s = textureLod(source, (vec2(pixel_pos) + 0.5) * inv_size, 0);
	if (!is_finite4(s)) {
		return vec4(0.0);
	}
	s.rgb = clamp(s.rgb, vec3(0.0), vec3(65000.0));
	s.a = clamp(s.a, 0.0, 1.0);
	return s;
}

void main() {
	ivec2 global = ivec2(gl_GlobalInvocationID.xy);
	ivec2 local = ivec2(gl_LocalInvocationID.xy);
	uint lid = gl_LocalInvocationIndex;
	vec2 inv_size = 1.0 / vec2(max(params.screen_size, ivec2(1)));
	float min_weight = clamp(float(params.mip_level) * 0.2, 0.0, 1.0);

	if (lid == 0u) {
		s_any_nonzero = 0u;
	}
	memoryBarrierShared();
	barrier();

	ivec2 tile_origin = ivec2(gl_WorkGroupID.xy) * 8 - ivec2(3);
	uint any_nz = 0u;
	for (uint k = lid; k < 196u; k += 64u) {
		int ly = int(k / 14u);
		int lx = int(k - uint(ly) * 14u);
		vec4 s = get_sample(tile_origin + ivec2(lx, ly), inv_size);
		cache[ly][lx] = uvec2(packHalf2x16(s.rg), packHalf2x16(s.ba));
		if (any(notEqual(s, vec4(0.0)))) {
			any_nz = 1u;
		}
	}
	if (any_nz != 0u) {
		atomicOr(s_any_nonzero, 1u);
	}

	memoryBarrierShared();
	barrier();

	if (s_any_nonzero == 0u) {
		if (all(lessThan(global, params.screen_size))) {
			imageStore(dest, global, vec4(0.0));
		}
		return;
	}

	for (uint k = lid; k < 112u; k += 64u) {
		int ry = int(k >> 3u);
		int rx = int(k & 7u);
		temp_cache[ry][rx] = apply_gaus_horz(ivec2(rx + 3, ry), min_weight);
	}

	memoryBarrierShared();
	barrier();

	if (any(greaterThanEqual(global, params.screen_size))) {
		return;
	}

	vec4 res = apply_gaus_vert(local + ivec2(0, 3), min_weight);
	if (!is_finite4(res)) {
		res = vec4(0.0);
	} else {
		res.rgb = clamp(res.rgb, vec3(0.0), vec3(65000.0));
		res.a = clamp(res.a, 0.0, 1.0);
	}
	imageStore(dest, global, res);
}
