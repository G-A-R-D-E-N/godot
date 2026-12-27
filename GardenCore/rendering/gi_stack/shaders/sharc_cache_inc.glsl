#ifndef SHARC_CACHE_INC_GLSL
#define SHARC_CACHE_INC_GLSL

#define SHARC_FIXED_SCALE 256.0
#define SHARC_MAX_RADIANCE 60000.0
#define SHARC_MAX_ACCUM_SAMPLES 256u
#define SHARC_PROBE_STEPS 4u
#define SHARC_MAX_LOD 7u
#define SHARC_KEY_EMPTY 0u
#define SHARC_KEY_RESERVED 0xFFFFFFFFu

struct SharcResolvedEntry {
	vec4 radiance_samples;
	uvec4 key_frame;
};

struct SharcAccumEntry {
	uint r;
	uint g;
	uint b;
	uint count;
};

uint sharc_hash32(uint x) {
	x ^= x >> 16u;
	x *= 0x7feb352du;
	x ^= x >> 15u;
	x *= 0x846ca68bu;
	x ^= x >> 16u;
	return x;
}

uint sharc_normal_bucket(vec3 p_normal) {
	vec3 a = abs(p_normal);
	uint axis = (a.x >= a.y && a.x >= a.z) ? 0u : ((a.y >= a.z) ? 1u : 2u);
	float sign_v = axis == 0u ? p_normal.x : (axis == 1u ? p_normal.y : p_normal.z);
	return (axis << 1u) | (sign_v >= 0.0 ? 1u : 0u);
}

uint sharc_lod_level(vec3 p_world_pos, vec3 p_camera_pos, float p_voxel_size) {
	vec3 diff = p_world_pos - p_camera_pos;
	float dist2 = dot(diff, diff);
	float base_dist = max(p_voxel_size * 16.0, 0.5);
	float base_dist2 = base_dist * base_dist;
	if (dist2 <= base_dist2) {
		return 0u;
	}
	return min(uint(floor(0.5 * log2(dist2 / base_dist2))), SHARC_MAX_LOD);
}

float sharc_cell_size(vec3 p_world_pos, vec3 p_camera_pos, float p_voxel_size) {
	uint lod = sharc_lod_level(p_world_pos, p_camera_pos, p_voxel_size);
	return p_voxel_size * float(1u << lod);
}

float sharc_cell_size(vec3 p_world_pos, vec3 p_camera_pos, float p_voxel_size) {
	uint lod = sharc_lod_level(p_world_pos, p_camera_pos, p_voxel_size);
	return p_voxel_size * float(1u << lod);
}

uvec2 sharc_spatial_key(vec3 p_world_pos, vec3 p_normal, vec3 p_camera_pos, float p_voxel_size) {
	uint lod = sharc_lod_level(p_world_pos, p_camera_pos, p_voxel_size);
	float cell_size = p_voxel_size * float(1u << lod);
	ivec3 cell = ivec3(floor(p_world_pos * (1.0 / cell_size)));
	uint nb = sharc_normal_bucket(p_normal);

	uint ux = sharc_hash32(uint(cell.x) ^ 0x9e3779b1u);
	uint uy = sharc_hash32(uint(cell.y) ^ 0x85ebca77u);
	uint uz = sharc_hash32(uint(cell.z) ^ 0xc2b2ae3du);
	uint ul = sharc_hash32(lod ^ (nb << 8u) ^ 0x27d4eb2fu);

	uint k0 = sharc_hash32(ux ^ sharc_hash32(uy + 0x165667b1u) ^ sharc_hash32(uz + 0xd3a2646cu) ^ ul);
	uint k1 = sharc_hash32((ux * 0x85ebca6bu) ^ sharc_hash32(uy ^ 0xa5a5a5a5u) ^ sharc_hash32(uz * 0x27d4eb2fu) ^ sharc_hash32(ul + 0x9e3779b9u));
	if (k0 == SHARC_KEY_EMPTY || k0 == SHARC_KEY_RESERVED) {
		k0 = 1u;
	}
	return uvec2(k0, k1);
}

#endif
