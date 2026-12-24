#ifndef MEDIA_BRICKS_INC_GLSL
#define MEDIA_BRICKS_INC_GLSL

#include "medium_contract_inc.glsl"

#define MEDIA_BRICK_CELLS 8u
#define MEDIA_BRICK_SAMPLES 9u
#define MEDIA_SPLAT_SCALE 4096.0
#define MEDIA_EMPTY_SLOT 0xFFFFFFFFu
#define MEDIA_NO_ACCUM 0xFFFFFFFFu

#define MEDIA_SOURCE_BOX 0u
#define MEDIA_SOURCE_ELLIPSOID 1u
#define MEDIA_SOURCE_SPLAT 2u

#define MEDIA_AMBIENT_GRID 3u
#define MEDIA_AMBIENT_POINTS 27u

struct MediaInstance {
	vec4 local_to_world_x;
	vec4 local_to_world_y;
	vec4 local_to_world_z;
	vec4 origin_voxel;
	vec4 size_step;
	vec4 shape;
	vec4 noise_offset;
	uvec4 bricks;
	uvec4 lattice;
	uvec4 info;
	vec4 detail;
	vec4 detail_offset;
	MediumParams medium;
};

struct MediaViewInstance {
	vec4 view_to_box_x;
	vec4 view_to_box_y;
	vec4 view_to_box_z;
	vec4 box_to_relative_x;
	vec4 box_to_relative_y;
	vec4 box_to_relative_z;
	vec4 extent;
	uvec4 flags;
	vec4 bound;
	vec4 screen_rect;
};

#define MEDIA_VIEW_IN_FRUSTUM 1u

uvec3 media_slot_coord(uint p_slot, uvec3 p_atlas_bricks) {
	uint qx = p_slot / p_atlas_bricks.x;
	uint x = p_slot - qx * p_atlas_bricks.x;
	uint z = qx / p_atlas_bricks.y;
	uint y = qx - z * p_atlas_bricks.y;
	return uvec3(x, y, z);
}

uint media_linear(uvec3 p_coord, uvec3 p_dims) {
	return p_coord.x + p_dims.x * (p_coord.y + p_dims.y * p_coord.z);
}

uvec3 media_unlinear(uint p_index, uvec3 p_dims) {
	uint qx = p_index / p_dims.x;
	uint x = p_index - qx * p_dims.x;
	uint z = qx / p_dims.y;
	uint y = qx - z * p_dims.y;
	return uvec3(x, y, z);
}

vec3 media_box_point(MediaViewInstance p_vi, vec3 p_view) {
	vec4 v = vec4(p_view, 1.0);
	return vec3(dot(p_vi.view_to_box_x, v), dot(p_vi.view_to_box_y, v), dot(p_vi.view_to_box_z, v));
}

vec3 media_box_direction(MediaViewInstance p_vi, vec3 p_dir) {
	return vec3(dot(p_vi.view_to_box_x.xyz, p_dir), dot(p_vi.view_to_box_y.xyz, p_dir), dot(p_vi.view_to_box_z.xyz, p_dir));
}

bool media_box_interval(vec3 p_origin, vec3 p_dir, vec3 p_size, out float r_enter, out float r_exit) {
	vec3 inv = 1.0 / mix(p_dir, vec3(1.0e-12), lessThan(abs(p_dir), vec3(1.0e-12)));
	vec3 t0 = -p_origin * inv;
	vec3 t1 = (p_size - p_origin) * inv;
	vec3 lo = min(t0, t1);
	vec3 hi = max(t0, t1);
	r_enter = max(max(lo.x, lo.y), lo.z);
	r_exit = min(min(hi.x, hi.y), hi.z);
	return r_exit > max(r_enter, 0.0);
}

float media_hash(uvec3 p) {
	p = p * uvec3(1597334673u, 3812015801u, 2798796415u);
	uint n = (p.x ^ p.y ^ p.z) * 1597334673u;
	return float(n >> 8u) * (1.0 / 16777216.0);
}

float media_value_noise(vec3 p) {
	vec3 i = floor(p);
	vec3 f = p - i;
	vec3 u = f * f * (3.0 - 2.0 * f);
	uvec3 b = uvec3(ivec3(i) + ivec3(1 << 20));
	const uvec3 k = uvec3(1597334673u, 3812015801u, 2798796415u);
	uvec3 b0 = b * k;
	uvec3 b1 = b0 + k;
	uint y0z0 = b0.y ^ b0.z;
	uint y1z0 = b1.y ^ b0.z;
	uint y0z1 = b0.y ^ b1.z;
	uint y1z1 = b1.y ^ b1.z;
	float n000 = float(((b0.x ^ y0z0) * 1597334673u) >> 8u);
	float n100 = float(((b1.x ^ y0z0) * 1597334673u) >> 8u);
	float n010 = float(((b0.x ^ y1z0) * 1597334673u) >> 8u);
	float n110 = float(((b1.x ^ y1z0) * 1597334673u) >> 8u);
	float n001 = float(((b0.x ^ y0z1) * 1597334673u) >> 8u);
	float n101 = float(((b1.x ^ y0z1) * 1597334673u) >> 8u);
	float n011 = float(((b0.x ^ y1z1) * 1597334673u) >> 8u);
	float n111 = float(((b1.x ^ y1z1) * 1597334673u) >> 8u);
	return mix(mix(mix(n000, n100, u.x), mix(n010, n110, u.x), u.y), mix(mix(n001, n101, u.x), mix(n011, n111, u.x), u.y), u.z) * (1.0 / 16777216.0);
}

float media_fbm(vec3 p) {
	float sum = 0.0;
	float amp = 0.5;
	for (int i = 0; i < 4; i++) {
		sum += amp * media_value_noise(p);
		p = p * 2.03 + vec3(17.1, 9.7, 3.3);
		amp *= 0.5;
	}
	return sum * (1.0 / 0.9375);
}

#endif
