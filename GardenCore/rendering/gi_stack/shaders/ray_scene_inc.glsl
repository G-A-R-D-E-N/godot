#define RAY_SCENE_LEAF_SIZE 4u
#define RAY_SCENE_NO_HIT 0xFFFFFFFFu
#define RAY_SCENE_EXACT_LIGHTS 4u

#define RAY_SCENE_LIGHT_DIRECTIONAL 0u
#define RAY_SCENE_LIGHT_SPOT 2u
#define RAY_SCENE_LIGHT_AREA 3u
#define RAY_SCENE_ALL_CASTERS 0xFFFFFFFFu

#define RAY_SCENE_MATERIAL_TWO_SIDED 1u
#define RAY_SCENE_MATERIAL_SKIP 2u
#define RAY_SCENE_MATERIAL_BLEND 4u
#define RAY_SCENE_MATERIAL_SHADOW_PASS 8u
#define RAY_SCENE_MATERIAL_SHADOW_ONLY 16u
#define RAY_SCENE_MATERIAL_SHADOW_TWO_SIDED 32u
#define RAY_SCENE_MATERIAL_SKY_PORTAL 64u
#define RAY_SCENE_MATERIAL_PROXIED_EMISSION 128u
#define RAY_SCENE_BLEND_TIE 1e-4
#define RAY_SCENE_TIE_ULPS 4.0
#define RAY_SCENE_FLOAT_EPSILON 1.1920929e-7
#define RAY_SCENE_BAND_NODE 0x80000000u

#define RAY_SCENE_SKIP_MASK(m_shadow, m_skip) (RAY_SCENE_MATERIAL_SKIP | ((m_shadow) ? RAY_SCENE_MATERIAL_SHADOW_PASS : RAY_SCENE_MATERIAL_SHADOW_ONLY) | (m_skip))
#define RAY_SCENE_CASTER_SKIPS(m_layer_mask, m_caster_mask) ((m_caster_mask) != RAY_SCENE_ALL_CASTERS && ((m_layer_mask) & (m_caster_mask)) == 0u)
#define RAY_SCENE_TIE_SCALE(m_origin) max(max(abs((m_origin).x), abs((m_origin).y)), abs((m_origin).z))
#define RAY_SCENE_TIE_ABS(m_t, m_scale) (RAY_SCENE_TIE_ULPS * RAY_SCENE_FLOAT_EPSILON * max((m_scale), (m_t)))
#define RAY_SCENE_TIE_REACH(m_t, m_scale) ((m_t) * (1.0 + RAY_SCENE_BLEND_TIE) + RAY_SCENE_TIE_ABS(m_t, m_scale))
#define RAY_SCENE_TIE_LIMIT(m_limit, m_hit, m_blend, m_scale) \
	float m_limit = (m_hit).t; \
	if ((m_hit).instance != RAY_SCENE_NO_HIT && (m_blend) != (m_hit).blend) { \
		m_limit = (m_blend) ? RAY_SCENE_TIE_REACH(m_limit, m_scale) : m_limit * (1.0 - RAY_SCENE_BLEND_TIE) - RAY_SCENE_TIE_ABS(m_limit, m_scale); \
	}
#define RAY_SCENE_COVERAGE_SEED(m_seed) ray_scene_hash((m_seed) ^ 0x6a09e667u)
#define RAY_SCENE_COVERAGE_MISSES(m_seed, m_triangle, m_instance, m_coverage) (float(ray_scene_hash(ray_scene_hash((m_seed) + (m_triangle)) + (m_instance)) >> 8u) >= (m_coverage) * 16777216.0)

const vec3 luminance_weights = vec3(0.2126, 0.7152, 0.0722);

#include "sharc_cache_inc.glsl"

struct RaySceneNode {
	vec3 bmin;
	uint left_first;
	vec3 bmax;
	uint count;
};

struct RaySceneTriangle {
	vec3 v0;
	uint surface;
	vec4 e1;
	vec4 e2;
};

struct RaySceneInstance {
	vec4 world_to_object[3];
	uint blas_root;
	uint material_offset;
	uint layer_mask;
	uint pad;
};

struct RaySceneMaterial {
	vec3 albedo;
	float coverage;
	vec3 emission;
	uint flags;
	uint emission_texture;
	uint emission_uv_set;
	vec2 emission_uv_scale;
	vec2 emission_uv_offset;
	vec2 emission_nits_range;
	float emission_texel_scale;
	uint emission_flags;
	float emission_mean_luminance;
	uint pbr_packed;
};

void ray_scene_material_pbr(RaySceneMaterial p_mat, out float r_roughness, out float r_metallic, out float r_f0) {
	if ((p_mat.pbr_packed & (1u << 24u)) == 0u) {
		r_roughness = 0.7;
		r_metallic = 0.0;
		r_f0 = 0.04;
		return;
	}
	r_roughness = float(p_mat.pbr_packed & 0xFFu) * (1.0 / 255.0);
	r_metallic = float((p_mat.pbr_packed >> 8u) & 0xFFu) * (1.0 / 255.0);
	r_f0 = float((p_mat.pbr_packed >> 16u) & 0xFFu) * (0.25 / 255.0);
}

vec3 ray_scene_eval_pbr_secondary(RaySceneMaterial p_mat, vec3 p_normal, vec3 p_view_dir, vec3 p_direct_irr, vec3 p_bounce_irr) {
	float roughness, metallic, f0_s;
	ray_scene_material_pbr(p_mat, roughness, metallic, f0_s);
	float ndv = clamp(dot(p_normal, p_view_dir), 0.0, 1.0);
	vec3 f0 = mix(vec3(f0_s), p_mat.albedo, metallic);
	float om = 1.0 - ndv;
	float om2 = om * om;
	vec3 fresnel = f0 + (vec3(1.0) - f0) * (om2 * om2 * om) * (1.0 - roughness * 0.5);
	vec3 kd = (vec3(1.0) - fresnel) * (1.0 - metallic);
	vec3 diff_term = p_mat.albedo * kd * (p_direct_irr + p_bounce_irr);
	vec3 spec_term = fresnel * mix(0.35, 1.0, 1.0 - roughness) * (p_direct_irr * 0.25 + p_bounce_irr);
	return max(diff_term + spec_term, vec3(0.0));
}

#define RAY_SCENE_EMISSION_TEXTURE_RANGES 1

struct RaySceneLight {
	vec3 color;
	float energy;
	vec3 direction;
	uint type;
	vec3 position;
	float attenuation;
	float cos_spot_angle;
	float inv_spot_attenuation;
	float inv_radius;
	uint caster_mask;
	vec3 half_a;
	float area;
	vec3 half_b;
	uint pad;
};

// Ray scene space is world minus the anchor; layout must match RayScene::TriangleEmitter: v0 at offset 0, instance at 12, v1 at 16, material at 28, v2 at 32, uv_index at 44.
struct RaySceneTriangleEmitter {
	vec3 v0;
	uint instance;
	vec3 v1;
	uint material;
	vec3 v2;
	uint uv_index;
	uint flags;
	uint pad0;
	uint pad1;
	uint pad2;
};

#define RAY_SCENE_EMITTER_PROXIED 1u

#ifndef RAY_SCENE_HW
layout(set = RAY_SCENE_SET, binding = 0, std430) restrict readonly buffer RaySceneBlasNodes {
	RaySceneNode data[];
}
ray_scene_blas_nodes;
#else
layout(set = RAY_SCENE_SET, binding = 0, std430) restrict readonly buffer RaySceneHwRemap {
	uint data[];
}
ray_scene_hw_remap;
#endif

layout(set = RAY_SCENE_SET, binding = 1, std430) restrict readonly buffer RaySceneTriangles {
	RaySceneTriangle data[];
}
ray_scene_triangles;

layout(set = RAY_SCENE_SET, binding = 2, std430) restrict readonly buffer RaySceneInstances {
	RaySceneInstance data[];
}
ray_scene_instances;

#ifndef RAY_SCENE_HW
layout(set = RAY_SCENE_SET, binding = 3, std430) restrict readonly buffer RaySceneTlasNodes {
	RaySceneNode data[];
}
ray_scene_tlas_nodes;
#endif

layout(set = RAY_SCENE_SET, binding = 4, std430) restrict readonly buffer RaySceneMaterials {
	RaySceneMaterial data[];
}
ray_scene_materials;

layout(set = RAY_SCENE_SET, binding = 5, std430) restrict readonly buffer RaySceneLights {
	RaySceneLight data[];
}
ray_scene_lights;

layout(set = RAY_SCENE_SET, binding = 6, std140) uniform RaySceneData {
	vec3 camera_to_anchor;
	uint instance_count;
	uint light_count;
	uint triangle_emitter_count;
	uint triangle_emitters_capped;
	float emissive_exposure_normalization;
	uint triangle_emitter_generation;
	uint emission_texture_count;
	uint proxy_emitters_traced;
	uint hit_emission_texel;
	vec2 room_grid_origin;
	float room_grid_cell;
	uint room_count;
	uint room_start[258];
	vec3 light_grid_origin;
	float light_grid_inv_cell;
	uvec3 light_grid_dims;
	uint light_grid_prefix;
	uint sharc_capacity;
	float sharc_voxel_size;
	uint sharc_frame;
	uint pbr_secondary_hits;
}
ray_scene;

layout(set = RAY_SCENE_SET, binding = 17, std430) coherent restrict buffer RaySceneSharcResolved {
	SharcResolvedEntry entries[];
}
ray_scene_sharc_resolved;

layout(set = RAY_SCENE_SET, binding = 18, std430) coherent restrict buffer RaySceneSharcAccum {
	SharcAccumEntry entries[];
}
ray_scene_sharc_accum;

bool ray_scene_finite(vec3 p_value) {
	uvec3 exponent = floatBitsToUint(p_value) & 0x7f800000u;
	return all(notEqual(exponent, uvec3(0x7f800000u)));
}

bool ray_scene_sharc_query(vec3 p_pos, vec3 p_normal, out vec3 r_radiance, out float r_samples) {
	r_radiance = vec3(0.0);
	r_samples = 0.0;
	uint cap = ray_scene.sharc_capacity;
	if (cap == 0u) {
		return false;
	}
	uvec2 key = sharc_spatial_key(p_pos, p_normal, ray_scene.camera_to_anchor, ray_scene.sharc_voxel_size);
	uint mask = cap - 1u;
	uint base = key.x & mask;
	for (uint s = 0u; s < SHARC_PROBE_STEPS; s++) {
		uint slot = (base + s) & mask;
		uvec2 kf = ray_scene_sharc_resolved.entries[slot].key_frame.xy;
		if (kf.x == key.x && kf.y == key.y) {
			vec4 rs = ray_scene_sharc_resolved.entries[slot].radiance_samples;
			if (rs.a >= 1.0 && ray_scene_finite(rs.rgb)) {
				r_radiance = max(rs.rgb, vec3(0.0));
				r_samples = rs.a;
				return true;
			}
			return false;
		}
	}
	return false;
}

void ray_scene_sharc_update(vec3 p_pos, vec3 p_normal, vec3 p_radiance) {
	uint cap = ray_scene.sharc_capacity;
	if (cap == 0u || !ray_scene_finite(p_radiance)) {
		return;
	}
	vec3 clamped = clamp(p_radiance, vec3(0.0), vec3(SHARC_MAX_RADIANCE));
	uvec2 key = sharc_spatial_key(p_pos, p_normal, ray_scene.camera_to_anchor, ray_scene.sharc_voxel_size);
	uint mask = cap - 1u;
	uint base = key.x & mask;
	uint target_slot = 0xFFFFFFFFu;
	uint empty_slot = 0xFFFFFFFFu;
	for (uint s = 0u; s < SHARC_PROBE_STEPS; s++) {
		uint slot = (base + s) & mask;
		uint kx = atomicAdd(ray_scene_sharc_resolved.entries[slot].key_frame.x, 0u);
		if (kx == key.x && ray_scene_sharc_resolved.entries[slot].key_frame.y == key.y) {
			target_slot = slot;
			break;
		}
		if (kx == SHARC_KEY_EMPTY && empty_slot == 0xFFFFFFFFu) {
			empty_slot = slot;
		}
	}
	if (target_slot == 0xFFFFFFFFu && empty_slot != 0xFFFFFFFFu) {
		uint prev = atomicCompSwap(ray_scene_sharc_resolved.entries[empty_slot].key_frame.x, SHARC_KEY_EMPTY, SHARC_KEY_RESERVED);
		if (prev == SHARC_KEY_EMPTY) {
			ray_scene_sharc_resolved.entries[empty_slot].key_frame.y = key.y;
			ray_scene_sharc_resolved.entries[empty_slot].key_frame.z = ray_scene.sharc_frame;
			memoryBarrierBuffer();
			atomicExchange(ray_scene_sharc_resolved.entries[empty_slot].key_frame.x, key.x);
			target_slot = empty_slot;
		} else if (prev == key.x && ray_scene_sharc_resolved.entries[empty_slot].key_frame.y == key.y) {
			target_slot = empty_slot;
		}
	}
	if (target_slot == 0xFFFFFFFFu) {
		return;
	}
	uint cur_count = atomicAdd(ray_scene_sharc_accum.entries[target_slot].count, 0u);
	bool accepted = false;
	for (uint attempt = 0u; attempt < 4u; attempt++) {
		if (cur_count >= SHARC_MAX_ACCUM_SAMPLES) {
			break;
		}
		uint prev_count = atomicCompSwap(ray_scene_sharc_accum.entries[target_slot].count, cur_count, cur_count + 1u);
		if (prev_count == cur_count) {
			accepted = true;
			break;
		}
		cur_count = prev_count;
	}
	if (accepted) {
		uvec3 q = uvec3(clamped * SHARC_FIXED_SCALE + 0.5);
		if (q.r != 0u) {
			atomicAdd(ray_scene_sharc_accum.entries[target_slot].r, q.r);
		}
		if (q.g != 0u) {
			atomicAdd(ray_scene_sharc_accum.entries[target_slot].g, q.g);
		}
		if (q.b != 0u) {
			atomicAdd(ray_scene_sharc_accum.entries[target_slot].b, q.b);
		}
	}
}

layout(set = RAY_SCENE_SET, binding = 11, std430) restrict readonly buffer RaySceneLightGridOffsets {
	uint data[];
}
ray_scene_light_grid_offsets;

layout(set = RAY_SCENE_SET, binding = 12, std430) restrict readonly buffer RaySceneLightGridEntries {
	uint data[];
}
ray_scene_light_grid_entries;

#ifdef RAY_SCENE_HW
layout(set = RAY_SCENE_SET, binding = 7) uniform accelerationStructureEXT ray_scene_tlas;
#endif

layout(set = RAY_SCENE_SET, binding = 8, std430) restrict readonly buffer RaySceneTriangleEmitters {
	RaySceneTriangleEmitter data[];
}
ray_scene_triangle_emitters;

layout(set = RAY_SCENE_SET, binding = 15) uniform sampler2DArray ray_scene_emission_textures;

layout(set = RAY_SCENE_SET, binding = 9, std430) restrict readonly buffer RaySceneTriangleUvs {
	uint data[];
}
ray_scene_triangle_uvs;

#ifdef RAY_SCENE_ALPHA
#define RAY_SCENE_ALPHA_SHIFT 8u
#define RAY_SCENE_ALPHA_STATE_READY 2u
#define RAY_SCENE_ALPHA_CULL_MASK 3u
#define RAY_SCENE_ALPHA_CULL_BACK 2u

layout(set = RAY_SCENE_SET, binding = 10) uniform sampler2DArray ray_scene_alpha_mean;

struct RaySceneAlphaEntry {
	uint layer;
	uint state;
	vec2 scale;
	vec2 offset;
	uint bits;
	float far_gain;
	float far_level;
	float far_veil_alpha;
	vec2 far_affine;
	float density;
	uint far_state;
};

layout(set = RAY_SCENE_SET, binding = 13, std430) restrict readonly buffer RaySceneAlphaTable {
	RaySceneAlphaEntry data[];
}
ray_scene_alpha_table;

layout(set = RAY_SCENE_SET, binding = 14) uniform sampler2DArray ray_scene_alpha_layers;
#endif

struct RaySceneHit {
	float t;
	uint instance;
	uint triangle;
	bool backface;
	bool blend;
#ifdef RAY_SCENE_POSITION_FETCH
	vec3 posed_normal;
	vec2 posed_bary;
#endif
};

RaySceneTriangleEmitter ray_scene_triangle_emitter(uint p_index) {
	return ray_scene_triangle_emitters.data[p_index];
}

bool ray_scene_triangle_emitter_proxied(uint p_index) {
	return (ray_scene_triangle_emitters.data[p_index].flags & RAY_SCENE_EMITTER_PROXIED) != 0u;
}

vec3 ray_scene_triangle_emitter_emission(uint p_material) {
	return ray_scene_materials.data[p_material].emission;
}

vec2 ray_scene_triangle_emitter_uv(uint p_uv_index, vec3 p_bary) {
	uint base = p_uv_index << 2u;
	float w0 = 1.0 - p_bary.x - p_bary.y;
	return unpackHalf2x16(ray_scene_triangle_uvs.data[base]) * w0 + unpackHalf2x16(ray_scene_triangle_uvs.data[base + 1u]) * p_bary.x + unpackHalf2x16(ray_scene_triangle_uvs.data[base + 2u]) * p_bary.y;
}

vec3 ray_scene_triangle_emitter_emission_texel(uint p_material, vec2 p_uv) {
	uint emission_texture = ray_scene_materials.data[p_material].emission_texture;
	if (emission_texture == 0u || emission_texture > ray_scene.emission_texture_count) {
		return ray_scene_materials.data[p_material].emission;
	}
	vec2 uv = p_uv * ray_scene_materials.data[p_material].emission_uv_scale + ray_scene_materials.data[p_material].emission_uv_offset;
	vec4 texel = textureLod(ray_scene_emission_textures, vec3(uv, float(emission_texture - 1u)), 0.0);
	uint emission_flags = ray_scene_materials.data[p_material].emission_flags;
	vec2 nits_range = ray_scene_materials.data[p_material].emission_nits_range;
	float nits = (emission_flags & RAY_SCENE_EMISSION_TEXTURE_RANGES) != 0u ? mix(nits_range.x, nits_range.y, texel.a) : texel.a;
	return texel.rgb * nits * ray_scene_materials.data[p_material].emission_texel_scale;
}

float ray_scene_triangle_emitter_mean_luminance(uint p_material) {
	return ray_scene_materials.data[p_material].emission_mean_luminance;
}

float ray_scene_emissive_exposure_normalization() {
	return ray_scene.emissive_exposure_normalization;
}

vec3 ray_scene_triangle_emitter_emission_light_space(uint p_material) {
	return ray_scene_triangle_emitter_emission(p_material) * ray_scene.emissive_exposure_normalization;
}

uint ray_scene_triangle_emitter_count() {
	return ray_scene.triangle_emitter_count;
}

bool ray_scene_triangle_emitters_capped() {
	return ray_scene.triangle_emitters_capped != 0u;
}

uint ray_scene_triangle_emitter_generation() {
	return ray_scene.triangle_emitter_generation;
}

uint ray_scene_hash(uint p_value) {
	p_value ^= p_value >> 16u;
	p_value *= 0x7feb352du;
	p_value ^= p_value >> 15u;
	p_value *= 0x846ca68bu;
	p_value ^= p_value >> 16u;
	return p_value;
}

#ifdef RAY_SCENE_REPLAY
bool ray_scene_replay = false;

#define RAY_SCENE_MIN_TARGET 5.421011e-20

#define RAY_SCENE_LIGHT_KEY(m_index, m_id) (ray_scene_replay ? (m_id) : (m_index))
#define RAY_SCENE_PICKS(m_stream, m_race) (ray_scene_replay ? (m_race) : (m_stream))

float ray_scene_precise_divide(float p_a, float p_b) {
	precise float quotient = p_a / p_b;
	precise float residual = fma(-quotient, p_b, p_a);
	precise float corrected = fma(residual, 1.0 / p_b, quotient);
	return corrected;
}

float ray_scene_race_exponential(uint p_seed_hash, uint p_id) {
	uint k = ray_scene_hash(p_seed_hash ^ ray_scene_hash(p_id)) >> 9u;
	if (k < 4194304u) {
		return -log((float(k) + 0.5) * exp2(-23.0));
	}
	precise float v = (8388607.5 - float(k)) * exp2(-23.0);
	precise float t = v / (2.0 - v);
	precise float t2 = t * t;
	precise float series = 1.0 / 13.0;
	series = fma(series, t2, 1.0 / 11.0);
	series = fma(series, t2, 1.0 / 9.0);
	series = fma(series, t2, 1.0 / 7.0);
	series = fma(series, t2, 1.0 / 5.0);
	series = fma(series, t2, 1.0 / 3.0);
	series = fma(series, t2, 1.0);
	return 2.0 * t * series;
}

bool ray_scene_race_step(inout float r_key, inout uint r_id, uint p_seed_hash, uint p_id, float p_weight) {
	float key = ray_scene_precise_divide(ray_scene_race_exponential(p_seed_hash, p_id), p_weight);
	if (key < r_key || (key == r_key && p_id < r_id)) {
		r_key = key;
		r_id = p_id;
		return true;
	}
	return false;
}
#else
#define RAY_SCENE_LIGHT_KEY(m_index, m_id) (m_index)
#define RAY_SCENE_PICKS(m_stream, m_race) (m_stream)
#endif

#ifdef RAY_SCENE_ALPHA
bool ray_scene_alpha_culled(uint p_bits, uint p_flags, bool p_backface, bool p_shadow) {
	uint cull = p_bits & RAY_SCENE_ALPHA_CULL_MASK;
	if (cull == 0u || (p_shadow && (p_flags & RAY_SCENE_MATERIAL_SHADOW_TWO_SIDED) != 0u)) {
		return false;
	}
	bool seen_back = p_backface != p_shadow;
	return cull == RAY_SCENE_ALPHA_CULL_BACK ? seen_back : !seen_back;
}

bool ray_scene_alpha_covered(uint p_layer, vec2 p_scale, vec2 p_offset, uint p_triangle, uint p_instance, vec2 p_bary, uint p_seed) {
	uint base = p_triangle << 2u;
	float w0 = 1.0 - p_bary.x - p_bary.y;
	vec2 uv = unpackHalf2x16(ray_scene_triangle_uvs.data[base]) * w0 + unpackHalf2x16(ray_scene_triangle_uvs.data[base + 1u]) * p_bary.x + unpackHalf2x16(ray_scene_triangle_uvs.data[base + 2u]) * p_bary.y;
	uv = uv * p_scale + p_offset;
	float coverage = textureLod(ray_scene_alpha_layers, vec3(uv, float(p_layer)), 0.0).r;
#ifdef RAY_SCENE_ALPHA_THRESHOLD
	return coverage >= 0.5;
#else
	return coverage > float(ray_scene_hash(ray_scene_hash(p_seed ^ (p_triangle * 0x9e3779b9u)) + p_instance) >> 8u) * (1.0 / 16777216.0);
#endif
}

bool ray_scene_alpha_passes(uint p_flags, uint p_triangle, uint p_instance, vec2 p_bary, uint p_seed, bool p_backface, bool p_shadow) {
	uint index = p_flags >> RAY_SCENE_ALPHA_SHIFT;
	if (index == 0u) {
		return true;
	}
	if (ray_scene_alpha_table.data[index].state != RAY_SCENE_ALPHA_STATE_READY) {
		return true;
	}
	if (ray_scene_alpha_culled(ray_scene_alpha_table.data[index].bits, p_flags, p_backface, p_shadow)) {
		return false;
	}
	return ray_scene_alpha_covered(ray_scene_alpha_table.data[index].layer, ray_scene_alpha_table.data[index].scale, ray_scene_alpha_table.data[index].offset, p_triangle, p_instance, p_bary, p_seed);
}
#endif

vec3 ray_scene_safe_inverse(vec3 p_direction) {
	vec3 safe = mix(vec3(1e-20), abs(p_direction), greaterThan(abs(p_direction), vec3(1e-20)));
	return 1.0 / (safe * mix(vec3(-1.0), vec3(1.0), greaterThanEqual(p_direction, vec3(0.0))));
}

bool ray_scene_box(vec3 p_origin, vec3 p_inv_direction, vec3 p_min, vec3 p_max, float p_t_max, out float r_t_near) {
	vec3 t0 = (p_min - p_origin) * p_inv_direction;
	vec3 t1 = (p_max - p_origin) * p_inv_direction;
	vec3 t_min = min(t0, t1);
	vec3 t_max = max(t0, t1);
	r_t_near = max(max(t_min.x, t_min.y), max(t_min.z, 0.0));
	float t_far = min(min(t_max.x, t_max.y), min(t_max.z, p_t_max));
	return r_t_near <= t_far;
}

#ifndef RAY_SCENE_HW
void ray_scene_trace_blas(uint p_root, uint p_material_offset, uint p_instance, vec3 p_origin, vec3 p_direction, bool p_any, bool p_shadow, uint p_skip, uint p_seed, bool p_band, float p_tie_scale, float p_near_backface, inout RaySceneHit r_hit) {
	vec3 inv_direction = ray_scene_safe_inverse(p_direction);
	uint skip_mask = RAY_SCENE_SKIP_MASK(p_shadow, p_skip);
	uint stack[RAY_SCENE_BLAS_STACK_SIZE];
	uint sp = 0;

	float t_near;
	RaySceneNode node = ray_scene_blas_nodes.data[p_root];
	if (!ray_scene_box(p_origin, inv_direction, node.bmin, node.bmax, RAY_SCENE_TIE_REACH(r_hit.t, p_tie_scale), t_near)) {
		return;
	}
	bool band = p_band || t_near > r_hit.t;

	while (true) {
		if (node.count > 0u) {
			for (uint i = 0u; i < min(node.count, RAY_SCENE_LEAF_SIZE); i++) {
				uint triangle_index = node.left_first + i;
				RaySceneTriangle triangle = ray_scene_triangles.data[triangle_index];
				vec3 p = cross(p_direction, triangle.e2.xyz);
				float det = dot(triangle.e1.xyz, p);
				if (abs(det) < 1e-14) {
					continue;
				}
				float inv_det = 1.0 / det;
				vec3 s = p_origin - triangle.v0;
				float u = dot(s, p) * inv_det;
				if (u < 0.0 || u > 1.0) {
					continue;
				}
				vec3 q = cross(s, triangle.e1.xyz);
				float v = dot(p_direction, q) * inv_det;
				if (v < 0.0 || u + v > 1.0) {
					continue;
				}
				float t = dot(triangle.e2.xyz, q) * inv_det;
				if (t > 0.0 && t < RAY_SCENE_TIE_REACH(r_hit.t, p_tie_scale)) {
					uint material_index = p_material_offset + triangle.surface;
#ifdef RAY_SCENE_EXCLUDE
					if (exclude_count != 0u && ray_scene_excluded(material_index)) {
						continue;
					}
#endif
					uint flags = ray_scene_materials.data[material_index].flags;
					if ((flags & skip_mask) != 0u) {
						continue;
					}
					if (t < p_near_backface && det > 0.0 && (flags & (RAY_SCENE_MATERIAL_TWO_SIDED | RAY_SCENE_MATERIAL_BLEND)) == 0u) {
						continue;
					}
#ifdef RAY_SCENE_ALPHA
					if (!ray_scene_alpha_passes(flags, triangle_index, p_instance, vec2(u, v), p_seed, det > 0.0, p_shadow)) {
						continue;
					}
#endif
					bool blend = (flags & RAY_SCENE_MATERIAL_BLEND) != 0u;
					if (band && !blend) {
						continue;
					}
					RAY_SCENE_TIE_LIMIT(limit, r_hit, blend, p_tie_scale);
					if (t >= limit) {
						continue;
					}
					if (blend && RAY_SCENE_COVERAGE_MISSES(p_seed, triangle_index, p_instance, ray_scene_materials.data[material_index].coverage)) {
						continue;
					}
					r_hit.t = t;
					r_hit.instance = p_instance;
					r_hit.triangle = triangle_index;
					r_hit.backface = det > 0.0;
					r_hit.blend = blend;
					if (p_any) {
						return;
					}
				}
			}
		} else {
			uint left = node.left_first;
			RaySceneNode a = ray_scene_blas_nodes.data[left];
			RaySceneNode b = ray_scene_blas_nodes.data[left + 1u];
			float ta;
			float tb;
			float reach = RAY_SCENE_TIE_REACH(r_hit.t, p_tie_scale);
			bool hit_a = ray_scene_box(p_origin, inv_direction, a.bmin, a.bmax, reach, ta);
			bool hit_b = ray_scene_box(p_origin, inv_direction, b.bmin, b.bmax, reach, tb);
			bool band_a = band || ta > r_hit.t;
			bool band_b = band || tb > r_hit.t;
			if (hit_a && hit_b) {
				bool a_first = ta <= tb;
				stack[sp++] = a_first ? (left + 1u) | (band_b ? RAY_SCENE_BAND_NODE : 0u) : left | (band_a ? RAY_SCENE_BAND_NODE : 0u);
				node = a_first ? a : b;
				band = a_first ? band_a : band_b;
				continue;
			} else if (hit_a || hit_b) {
				node = hit_a ? a : b;
				band = hit_a ? band_a : band_b;
				continue;
			}
		}

		if (sp == 0u) {
			break;
		}
		uint entry = stack[--sp];
		band = (entry & RAY_SCENE_BAND_NODE) != 0u;
		node = ray_scene_blas_nodes.data[entry & ~RAY_SCENE_BAND_NODE];
	}
}

bool ray_scene_trace_masked_near(vec3 p_origin, vec3 p_direction, float p_t_max, bool p_any, bool p_shadow, uint p_skip, uint p_caster_mask, uint p_seed, float p_near_backface, out RaySceneHit r_hit) {
	r_hit.t = p_t_max;
	r_hit.instance = RAY_SCENE_NO_HIT;
	r_hit.triangle = 0u;
	r_hit.backface = false;
	r_hit.blend = false;
	if (ray_scene.instance_count == 0u) {
		return false;
	}

	vec3 inv_direction = ray_scene_safe_inverse(p_direction);
	uint seed = RAY_SCENE_COVERAGE_SEED(p_seed);
	float tie_scale = RAY_SCENE_TIE_SCALE(p_origin);
	uint stack[RAY_SCENE_TLAS_STACK_SIZE];
	uint sp = 0;

	float t_near;
	RaySceneNode node = ray_scene_tlas_nodes.data[0u];
	if (!ray_scene_box(p_origin, inv_direction, node.bmin, node.bmax, RAY_SCENE_TIE_REACH(r_hit.t, tie_scale), t_near)) {
		return false;
	}
	bool band = t_near > r_hit.t;

	while (true) {
		if (node.count > 0u) {
			for (uint i = 0u; i < min(node.count, RAY_SCENE_LEAF_SIZE); i++) {
				RaySceneInstance instance = ray_scene_instances.data[node.left_first + i];
				if (RAY_SCENE_CASTER_SKIPS(instance.layer_mask, p_caster_mask)) {
					continue;
				}
				vec4 origin = vec4(p_origin, 1.0);
				vec3 local_origin = vec3(dot(instance.world_to_object[0], origin), dot(instance.world_to_object[1], origin), dot(instance.world_to_object[2], origin));
				vec3 local_direction = vec3(dot(instance.world_to_object[0].xyz, p_direction), dot(instance.world_to_object[1].xyz, p_direction), dot(instance.world_to_object[2].xyz, p_direction));
				ray_scene_trace_blas(instance.blas_root, instance.material_offset, node.left_first + i, local_origin, local_direction, p_any, p_shadow, p_skip, seed, band, tie_scale, p_near_backface, r_hit);
				if (p_any && r_hit.instance != RAY_SCENE_NO_HIT) {
					return true;
				}
			}
		} else {
			uint left = node.left_first;
			RaySceneNode a = ray_scene_tlas_nodes.data[left];
			RaySceneNode b = ray_scene_tlas_nodes.data[left + 1u];
			float ta;
			float tb;
			float reach = RAY_SCENE_TIE_REACH(r_hit.t, tie_scale);
			bool hit_a = ray_scene_box(p_origin, inv_direction, a.bmin, a.bmax, reach, ta);
			bool hit_b = ray_scene_box(p_origin, inv_direction, b.bmin, b.bmax, reach, tb);
			bool band_a = band || ta > r_hit.t;
			bool band_b = band || tb > r_hit.t;
			if (hit_a && hit_b) {
				bool a_first = ta <= tb;
				stack[sp++] = a_first ? (left + 1u) | (band_b ? RAY_SCENE_BAND_NODE : 0u) : left | (band_a ? RAY_SCENE_BAND_NODE : 0u);
				node = a_first ? a : b;
				band = a_first ? band_a : band_b;
				continue;
			} else if (hit_a || hit_b) {
				node = hit_a ? a : b;
				band = hit_a ? band_a : band_b;
				continue;
			}
		}

		if (sp == 0u) {
			break;
		}
		uint entry = stack[--sp];
		band = (entry & RAY_SCENE_BAND_NODE) != 0u;
		node = ray_scene_tlas_nodes.data[entry & ~RAY_SCENE_BAND_NODE];
	}
	return r_hit.instance != RAY_SCENE_NO_HIT;
}

bool ray_scene_trace_occluded_near(vec3 p_origin, vec3 p_direction, float p_t_max, bool p_shadow, uint p_skip, uint p_caster_mask, uint p_seed, float p_near_backface) {
	RaySceneHit hit;
	return ray_scene_trace_masked_near(p_origin, p_direction, p_t_max, true, p_shadow, p_skip, p_caster_mask, p_seed, p_near_backface, hit);
}
#else
#include "ray_scene_hw_inc.glsl"
#endif

// Ray scene space only; the caller biases p_from off the emitter surface. Requires the ray scene TLAS bindings when RAY_SCENE_HW is set.
bool ray_scene_sampled_visibility(vec3 p_from, vec3 p_to, uint p_instance_mask, uint p_seed) {
	vec3 offset = p_to - p_from;
	float distance = length(offset);
	if (distance <= 0.0) {
		return true;
	}
	return !ray_scene_trace_occluded_near(p_from, offset / distance, distance, true, 0u, p_instance_mask, p_seed, 0.0);
}
bool ray_scene_sampled_visibility_blocker(vec3 p_from, vec3 p_to, uint p_instance_mask, uint p_seed, int p_skip_instance, out uint r_blocker, out float r_blocker_distance, out uint r_blocker_triangle) {
	r_blocker = 0xFFFFFFFFu;
	vec3 offset = p_to - p_from;
	float distance = length(offset);
	if (distance <= 0.0) {
		return true;
	}
	vec3 direction = offset / distance;
	float travelled = 0.0;
	for (int i = 0; i < 4; i++) {
		RaySceneHit hit;
		if (!ray_scene_trace_masked_near(p_from + direction * travelled, direction, distance - travelled, true, true, 0u, p_instance_mask, p_seed, 0.0, hit)) {
			return true;
		}
		if (p_skip_instance < 0 || int(hit.instance) != p_skip_instance) {
			r_blocker = hit.instance;
			r_blocker_triangle = hit.triangle;
			r_blocker_distance = travelled + hit.t;
			return false;
		}
		travelled += hit.t + 1e-4;
		if (travelled >= distance) {
			return true;
		}
	}
	return true;
}
bool ray_scene_sampled_visibility_skipping(vec3 p_from, vec3 p_to, uint p_instance_mask, uint p_seed, int p_skip_instance) {
	vec3 offset = p_to - p_from;
	float distance = length(offset);
	if (distance <= 0.0) {
		return true;
	}
	vec3 direction = offset / distance;
	float travelled = 0.0;
	for (int i = 0; i < 4; i++) {
		RaySceneHit hit;
		if (!ray_scene_trace_masked_near(p_from + direction * travelled, direction, distance - travelled, true, true, 0u, p_instance_mask, p_seed, 0.0, hit)) {
			return true;
		}
		if (p_skip_instance < 0 || int(hit.instance) != p_skip_instance) {
			return false;
		}
		travelled += hit.t + 1e-4;
		if (travelled >= distance) {
			return true;
		}
	}
	return true;
}

bool ray_scene_trace_masked(vec3 p_origin, vec3 p_direction, float p_t_max, bool p_any, bool p_shadow, uint p_skip, uint p_caster_mask, uint p_seed, out RaySceneHit r_hit) {
	return ray_scene_trace_masked_near(p_origin, p_direction, p_t_max, p_any, p_shadow, p_skip, p_caster_mask, p_seed, 0.0, r_hit);
}

bool ray_scene_trace(vec3 p_origin, vec3 p_direction, float p_t_max, bool p_any, bool p_shadow, uint p_seed, out RaySceneHit r_hit) {
	return ray_scene_trace_masked(p_origin, p_direction, p_t_max, p_any, p_shadow, 0u, RAY_SCENE_ALL_CASTERS, p_seed, r_hit);
}

bool ray_scene_trace_opaque(vec3 p_origin, vec3 p_direction, float p_t_max, uint p_seed, out RaySceneHit r_hit) {
	return ray_scene_trace_masked(p_origin, p_direction, p_t_max, false, false, RAY_SCENE_MATERIAL_BLEND, RAY_SCENE_ALL_CASTERS, p_seed, r_hit);
}

vec3 ray_scene_hit_position_object(RaySceneHit p_hit, vec3 p_position) {
	RaySceneInstance instance = ray_scene_instances.data[p_hit.instance];
	vec3 row0 = instance.world_to_object[0].xyz;
	vec3 row1 = instance.world_to_object[1].xyz;
	vec3 row2 = instance.world_to_object[2].xyz;
	vec3 shift = vec3(instance.world_to_object[0].w, instance.world_to_object[1].w, instance.world_to_object[2].w);
	return vec3(dot(row0, p_position), dot(row1, p_position), dot(row2, p_position)) + shift;
}

vec2 ray_scene_hit_bary(RaySceneHit p_hit, vec3 p_position) {
#ifdef RAY_SCENE_POSITION_FETCH
	if (dot(p_hit.posed_normal, p_hit.posed_normal) > 0.0) {
		return p_hit.posed_bary;
	}
#endif
	RaySceneTriangle triangle = ray_scene_triangles.data[p_hit.triangle];
	vec3 point = ray_scene_hit_position_object(p_hit, p_position);
	vec3 e1 = triangle.e1.xyz;
	vec3 e2 = triangle.e2.xyz;
	vec3 ep = point - triangle.v0;
	float d11 = dot(e1, e1);
	float d12 = dot(e1, e2);
	float d22 = dot(e2, e2);
	float dp1 = dot(ep, e1);
	float dp2 = dot(ep, e2);
	float denom = d11 * d22 - d12 * d12;
	if (abs(denom) < 1e-20) {
		return vec2(0.0);
	}
	return vec2((d22 * dp1 - d12 * dp2) / denom, (d11 * dp2 - d12 * dp1) / denom);
}

vec3 ray_scene_hit_emission_from(RaySceneHit p_hit, vec3 p_position, uint p_material_index, RaySceneMaterial p_material) {
	if ((p_material.flags & RAY_SCENE_MATERIAL_PROXIED_EMISSION) != 0u && ray_scene.proxy_emitters_traced == 0u) {
		return vec3(0.0);
	}
	if (ray_scene.hit_emission_texel == 0u || p_material.emission_texture == 0u || p_material.emission_texture > ray_scene.emission_texture_count) {
		return p_material.emission;
	}
	vec2 bary = ray_scene_hit_bary(p_hit, p_position);
	return ray_scene_triangle_emitter_emission_texel(p_material_index, ray_scene_triangle_emitter_uv(p_hit.triangle, vec3(bary, 0.0)));
}

vec3 ray_scene_hit_emission(RaySceneHit p_hit, vec3 p_position) {
	uint material_index = ray_scene_instances.data[p_hit.instance].material_offset + ray_scene_triangles.data[p_hit.triangle].surface;
	RaySceneMaterial material = ray_scene_materials.data[material_index];
	return ray_scene_hit_emission_from(p_hit, p_position, material_index, material);
}

vec3 ray_scene_hit_normal_from(RaySceneHit p_hit, RaySceneInstance p_instance, RaySceneTriangle p_triangle) {
	mat3 normal_matrix = mat3(p_instance.world_to_object[0].xyz, p_instance.world_to_object[1].xyz, p_instance.world_to_object[2].xyz);
	vec3 face;
#ifdef RAY_SCENE_POSITION_FETCH
	if (dot(p_hit.posed_normal, p_hit.posed_normal) > 0.0) {
		face = p_hit.posed_normal;
	} else {
		face = cross(p_triangle.e2.xyz, p_triangle.e1.xyz);
	}
#else
	face = cross(p_triangle.e2.xyz, p_triangle.e1.xyz);
#endif
	return normalize(normal_matrix * face);
}

vec3 ray_scene_hit_normal(RaySceneHit p_hit) {
	mat3 normal_matrix = mat3(
			ray_scene_instances.data[p_hit.instance].world_to_object[0].xyz,
			ray_scene_instances.data[p_hit.instance].world_to_object[1].xyz,
			ray_scene_instances.data[p_hit.instance].world_to_object[2].xyz);
	vec3 face;
#ifdef RAY_SCENE_POSITION_FETCH
	if (dot(p_hit.posed_normal, p_hit.posed_normal) > 0.0) {
		face = p_hit.posed_normal;
	} else {
		face = cross(ray_scene_triangles.data[p_hit.triangle].e2.xyz, ray_scene_triangles.data[p_hit.triangle].e1.xyz);
	}
#else
	face = cross(ray_scene_triangles.data[p_hit.triangle].e2.xyz, ray_scene_triangles.data[p_hit.triangle].e1.xyz);
#endif
	return normalize(normal_matrix * face);
}

RaySceneMaterial ray_scene_hit_material(RaySceneHit p_hit) {
	return ray_scene_materials.data[ray_scene_instances.data[p_hit.instance].material_offset + ray_scene_triangles.data[p_hit.triangle].surface];
}

void ray_scene_hit_load(RaySceneHit p_hit, out uint r_material_index, out RaySceneMaterial r_material, out vec3 r_normal) {
	RaySceneInstance instance = ray_scene_instances.data[p_hit.instance];
	RaySceneTriangle triangle = ray_scene_triangles.data[p_hit.triangle];
	r_material_index = instance.material_offset + triangle.surface;
	r_material = ray_scene_materials.data[r_material_index];
	r_normal = ray_scene_hit_normal_from(p_hit, instance, triangle);
}

float ray_scene_omni_attenuation(float p_distance, float p_inv_range, float p_decay) {
	float nd = p_distance * p_inv_range;
	if (nd >= 1.0) {
		return 0.0;
	}
	nd *= nd;
	nd *= nd;
	nd = max(1.0 - nd, 0.0);
	nd *= nd;
	return nd * pow(max(p_distance, 0.0001), -p_decay);
}

bool ray_scene_unshadowed(vec3 p_position, vec3 p_normal, float p_bias, vec3 p_to_light, float p_distance, uint p_caster_mask, uint p_seed) {
	return !ray_scene_trace_occluded_near(p_position + p_normal * p_bias, p_to_light, max(p_distance - p_bias, 0.0), true, 0u, p_caster_mask, p_seed, 0.25 * p_bias);
}

uint ray_scene_light_list(vec3 p_position, out uint r_start, out bool r_listed) {
	r_start = 0u;
	r_listed = false;
	if (!ray_scene_finite(p_position)) {
		return ray_scene.light_count - ray_scene.light_grid_prefix;
	}
	r_listed = true;
	uvec3 dims = ray_scene.light_grid_dims;
	vec3 grid = (p_position - ray_scene.light_grid_origin) * ray_scene.light_grid_inv_cell;
	if (!(all(greaterThanEqual(grid, vec3(0.0))) && all(lessThan(grid, vec3(dims))))) {
		return 0u;
	}
	uvec3 cell = min(uvec3(grid), dims - 1u);
	uint index = (cell.z * dims.y + cell.y) * dims.x + cell.x;
	r_start = ray_scene_light_grid_offsets.data[index];
	return ray_scene_light_grid_offsets.data[index + 1u] - r_start;
}

vec3 ray_scene_direct_light(vec3 p_position, vec3 p_normal, float p_bias, float p_max_distance, uint p_seed) {
	vec3 light_sum = vec3(0.0);
	vec3 chosen_light = vec3(0.0);
	vec3 chosen_direction = vec3(0.0);
	float chosen_distance = 0.0;
	float chosen_weight = 0.0;
	float total_weight = 0.0;
	vec3 exact_light[RAY_SCENE_EXACT_LIGHTS];
	vec3 exact_direction[RAY_SCENE_EXACT_LIGHTS];
	float exact_distance[RAY_SCENE_EXACT_LIGHTS];
	uint exact_mask[RAY_SCENE_EXACT_LIGHTS];
	uint chosen_mask = RAY_SCENE_ALL_CASTERS;
	uint local_count = 0u;
#ifdef RAY_SCENE_REPLAY
	uint exact_id[RAY_SCENE_EXACT_LIGHTS];
	uint race_seed = ray_scene_hash(p_seed);
	float race_key = uintBitsToFloat(0x7f800000u);
	uint race_id = 0xFFFFFFFFu;
#endif
	uint grid_start;
	bool grid_listed;
	uint grid_prefix = ray_scene.light_grid_prefix;
	uint light_total = grid_prefix + ray_scene_light_list(p_position, grid_start, grid_listed);
	for (uint k = 0u; k < light_total; k++) {
		uint i = (grid_listed && k >= grid_prefix) ? ray_scene_light_grid_entries.data[grid_start + (k - grid_prefix)] : k;
		uint light_type = ray_scene_lights.data[i].type;
		vec3 to_light;
		float attenuation = 1.0;
		float distance = p_max_distance;
		float n_dot_l = 0.0;
		if (light_type == RAY_SCENE_LIGHT_DIRECTIONAL) {
			to_light = -ray_scene_lights.data[i].direction;
			n_dot_l = dot(p_normal, to_light);
			if (n_dot_l <= 0.0) {
				continue;
			}
		} else if (light_type == RAY_SCENE_LIGHT_AREA) {
			vec3 light_pos = ray_scene_lights.data[i].position;
			vec3 light_dir = ray_scene_lights.data[i].direction;
			vec3 offset = p_position - light_pos;
			if (dot(light_dir, offset) <= 0.0) {
				continue;
			}
			vec3 half_a = ray_scene_lights.data[i].half_a;
			vec3 half_b = ray_scene_lights.data[i].half_b;
			vec2 extent = max(vec2(dot(half_a, half_a), dot(half_b, half_b)), vec2(1e-12));
			vec2 closest = clamp(vec2(dot(offset, half_a), dot(offset, half_b)) / extent, -1.0, 1.0);
			float closest_distance = length(offset - half_a * closest.x - half_b * closest.y);
			float inv_radius = ray_scene_lights.data[i].inv_radius;
			if (closest_distance * inv_radius >= 1.0) {
				continue;
			}
			uint rect_seed = ray_scene_hash(p_seed + 0x68bc21ebu) ^ (RAY_SCENE_LIGHT_KEY(i, ray_scene_lights.data[i].pad) * 0x9e3779b9u);
			vec2 rect_uv = vec2(float(ray_scene_hash(rect_seed) >> 8u), float(ray_scene_hash(rect_seed ^ 0x2f8f3d5bu) >> 8u)) * (2.0 / 16777216.0) - 1.0;
			vec3 relative = light_pos + half_a * rect_uv.x + half_b * rect_uv.y - p_position;
			if (dot(p_normal, relative) <= 0.0) {
				continue;
			}
			distance = length(relative);
			to_light = relative / max(distance, 1e-4);
			n_dot_l = dot(p_normal, to_light);
			float light_cos = dot(-to_light, light_dir);
			if (n_dot_l <= 0.0 || light_cos <= 0.0) {
				continue;
			}
			float window = ray_scene_omni_attenuation(closest_distance, inv_radius, ray_scene_lights.data[i].attenuation) * closest_distance * closest_distance;
			attenuation = window * ray_scene_lights.data[i].area * light_cos / max(distance * distance, 1e-8);
		} else {
			vec3 relative = ray_scene_lights.data[i].position - p_position;
			float dist2 = dot(relative, relative);
			float inv_radius = ray_scene_lights.data[i].inv_radius;
			if (dist2 * inv_radius * inv_radius >= 1.0 || dot(p_normal, relative) <= 0.0) {
				continue;
			}
			float inv_dist = inversesqrt(max(dist2, 1e-8));
			distance = dist2 > 1e-8 ? dist2 * inv_dist : sqrt(dist2);
			to_light = relative * inv_dist;
			if (light_type == RAY_SCENE_LIGHT_SPOT) {
				float spot_cos = dot(-to_light, ray_scene_lights.data[i].direction);
				float cos_spot_angle = ray_scene_lights.data[i].cos_spot_angle;
				if (spot_cos <= cos_spot_angle) {
					continue;
				}
				attenuation = ray_scene_omni_attenuation(distance, inv_radius, ray_scene_lights.data[i].attenuation);
				float spot_rim = max(1e-4, (1.0 - spot_cos) / (1.0 - cos_spot_angle));
				attenuation *= 1.0 - pow(spot_rim, ray_scene_lights.data[i].inv_spot_attenuation);
			} else {
				attenuation = ray_scene_omni_attenuation(distance, inv_radius, ray_scene_lights.data[i].attenuation);
			}
			n_dot_l = dot(p_normal, to_light);
		}
		if (n_dot_l <= 0.0 || attenuation <= 0.0) {
			continue;
		}
		vec3 light_color = ray_scene_lights.data[i].color;
		float light_energy = ray_scene_lights.data[i].energy;
		uint light_caster_mask = ray_scene_lights.data[i].caster_mask;
#ifdef RAY_SCENE_REPLAY
		uint light_pad = ray_scene_lights.data[i].pad;
#endif
		vec3 light_value = light_color * (light_energy * attenuation * n_dot_l / 3.14159265359);
		if (light_type == RAY_SCENE_LIGHT_DIRECTIONAL) {
			if (ray_scene_unshadowed(p_position, p_normal, p_bias, to_light, distance, light_caster_mask, (p_seed + RAY_SCENE_LIGHT_KEY(i, light_pad) * 0x632be5abu) ^ 0x85ebca6bu)) {
				light_sum += light_value;
			}
			continue;
		}
		float weight = dot(light_value, luminance_weights);
		if (weight <= 0.0) {
			continue;
		}
#ifdef RAY_SCENE_REPLAY
		if (ray_scene_replay && !(weight >= RAY_SCENE_MIN_TARGET && (floatBitsToUint(weight) & 0x7f800000u) != 0x7f800000u)) {
			continue;
		}
#endif
		total_weight += weight;
		if (local_count < RAY_SCENE_EXACT_LIGHTS) {
			exact_light[local_count] = light_value;
			exact_direction[local_count] = to_light;
			exact_distance[local_count] = distance;
			exact_mask[local_count] = light_caster_mask;
#ifdef RAY_SCENE_REPLAY
			exact_id[local_count] = light_pad;
#endif
		}
		local_count++;
		if (RAY_SCENE_PICKS(float(ray_scene_hash(p_seed ^ (i * 0x9e3779b9u)) >> 8u) * total_weight < weight * 16777216.0, ray_scene_race_step(race_key, race_id, race_seed, light_pad, weight))) {
			chosen_light = light_value;
			chosen_direction = to_light;
			chosen_distance = distance;
			chosen_weight = weight;
			chosen_mask = light_caster_mask;
		}
	}
	if (local_count <= RAY_SCENE_EXACT_LIGHTS) {
		for (uint i = 0u; i < local_count; i++) {
			if (ray_scene_unshadowed(p_position, p_normal, p_bias, exact_direction[i], exact_distance[i], exact_mask[i], p_seed + (RAY_SCENE_LIGHT_KEY(i, exact_id[i]) + 0x10000u) * 0x632be5abu)) {
				light_sum += exact_light[i];
			}
		}
	} else if (ray_scene_unshadowed(p_position, p_normal, p_bias, chosen_direction, chosen_distance, chosen_mask, p_seed ^ 0x27d4eb2fu)) {
		light_sum += chosen_light * (total_weight / chosen_weight);
	}
	return light_sum;
}

#define gi_hit_direct_light ray_scene_direct_light
