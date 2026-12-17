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
	return uvec3(p_slot % p_atlas_bricks.x, (p_slot / p_atlas_bricks.x) % p_atlas_bricks.y, p_slot / (p_atlas_bricks.x * p_atlas_bricks.y));
}

uint media_linear(uvec3 p_coord, uvec3 p_dims) {
	return p_coord.x + p_dims.x * (p_coord.y + p_dims.y * p_coord.z);
}

uvec3 media_unlinear(uint p_index, uvec3 p_dims) {
	return uvec3(p_index % p_dims.x, (p_index / p_dims.x) % p_dims.y, p_index / (p_dims.x * p_dims.y));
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
	float n000 = media_hash(b);
	float n100 = media_hash(b + uvec3(1, 0, 0));
	float n010 = media_hash(b + uvec3(0, 1, 0));
	float n110 = media_hash(b + uvec3(1, 1, 0));
	float n001 = media_hash(b + uvec3(0, 0, 1));
	float n101 = media_hash(b + uvec3(1, 0, 1));
	float n011 = media_hash(b + uvec3(0, 1, 1));
	float n111 = media_hash(b + uvec3(1, 1, 1));
	return mix(mix(mix(n000, n100, u.x), mix(n010, n110, u.x), u.y), mix(mix(n001, n101, u.x), mix(n011, n111, u.x), u.y), u.z);
}

float media_fbm(vec3 p) {
	float sum = 0.0;
	float amp = 0.5;
	for (int i = 0; i < 4; i++) {
		sum += amp * media_value_noise(p);
		p = p * 2.03 + vec3(17.1, 9.7, 3.3);
		amp *= 0.5;
	}
	return sum / 0.9375;
}

#endif
