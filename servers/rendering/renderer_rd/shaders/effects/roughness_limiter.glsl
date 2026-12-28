#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_normal;
layout(r8, set = 1, binding = 0) uniform restrict writeonly image2D dest_roughness;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	float curve;
	uint pad;
}
params;

#define HALF_PI 1.5707963267948966

shared vec3 s_normals[9][9];

vec3 fetch_unit_normal(ivec2 p_coord, ivec2 p_max) {
	vec3 n = texelFetch(source_normal, clamp(p_coord, ivec2(0), p_max), 0).xyz * 2.0 - 1.0;
	float len2 = dot(n, n);
	return len2 > 1e-12 ? n * inversesqrt(len2) : vec3(0.0, 0.0, 1.0);
}

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	ivec2 lid = ivec2(gl_LocalInvocationID.xy);
	ivec2 normal_max = textureSize(source_normal, 0) - ivec2(1);

	s_normals[lid.y][lid.x] = fetch_unit_normal(pos, normal_max);
	if (lid.x == 7) {
		s_normals[lid.y][8] = fetch_unit_normal(pos + ivec2(1, 0), normal_max);
	}
	if (lid.y == 7) {
		s_normals[8][lid.x] = fetch_unit_normal(pos + ivec2(0, 1), normal_max);
	}
	if (lid.x == 7 && lid.y == 7) {
		s_normals[8][8] = fetch_unit_normal(pos + ivec2(1, 1), normal_max);
	}
	memoryBarrierShared();
	barrier();

	if (any(greaterThanEqual(pos, params.screen_size))) {
		return;
	}

	vec3 normal_accum = (s_normals[lid.y][lid.x] + s_normals[lid.y][lid.x + 1] + s_normals[lid.y + 1][lid.x] + s_normals[lid.y + 1][lid.x + 1]) * 0.25;
	float r2 = dot(normal_accum, normal_accum);
	float limit = 0.0;
	if (r2 < 1.0) {
		float ang = acos(clamp(sqrt(r2), 0.0, 1.0)) * (1.0 / HALF_PI);
		limit = ang > 0.0 ? min(exp2(log2(ang) * (params.curve * 0.5)), 0.4) : 0.0;
	}

	imageStore(dest_roughness, pos, vec4(limit));
}
