#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

#include "../../../servers/rendering/renderer_rd/shaders/light_data_inc.glsl"
#include "media_bricks_inc.glsl"
#include "medium_contract_inc.glsl"

#define MEDIA_RAY_PI 3.14159265359
#define MEDIA_RAY_KEEP 0u
#define MEDIA_RAY_TRACE 1u
#define MEDIA_RAY_DROP 2u
#define MEDIA_RAY_NONE 3u

struct MediaDirectLamp {
	uint caster_mask;
	float size;
	uint reset_frame;
	uint dynamic;
	float clearance;
	uint exclude;
	float anchor_offset_x;
	float anchor_offset_y;
	float anchor_offset_z;
	float mean_r;
	float mean_g;
	float mean_b;
};

layout(set = 0, binding = 5, std430) restrict readonly buffer Instances {
	MediaInstance data[];
}
instances;

layout(set = 0, binding = 6, std430) restrict readonly buffer ViewInstances {
	MediaViewInstance data[];
}
view_instances;

#include "media_params_inc.glsl"

layout(set = 0, binding = 7, std430) restrict readonly buffer Pages {
	uint data[];
}
pages;

layout(set = 0, binding = 8, std430) restrict readonly buffer Occupancy {
	uvec2 data[];
}
occupancy;

layout(set = 0, binding = 10, std430) restrict readonly buffer OmniLights {
	LightData data[];
}
omni_lights;

layout(set = 0, binding = 11, std430) restrict readonly buffer SpotLights {
	LightData data[];
}
spot_lights;

layout(set = 0, binding = 27, std430) restrict readonly buffer LampPicks {
	uint data[];
}
lamp_picks;

layout(set = 0, binding = 28, std430) restrict buffer LampStamps {
	uint data[];
}
lamp_stamps;

layout(set = 0, binding = 30, std430) restrict buffer LampBudget {
	uint used;
}
lamp_budget;

layout(rgba8, set = 0, binding = 31) uniform restrict image3D lamp_vis_a;
layout(rgba8, set = 0, binding = 32) uniform restrict image3D lamp_vis_b;

layout(set = 0, binding = 33, std430) restrict readonly buffer DirectLamps {
	MediaDirectLamp data[];
}
direct_lamps;

layout(set = 0, binding = 34, std430) restrict readonly buffer DirectExcludes {
	uvec2 data[];
}
direct_excludes;

#define RAY_SCENE_EXCLUDE
uint exclude_first = 0u;
uint exclude_count = 0u;

bool ray_scene_excluded(uint p_material) {
	for (uint i = 0u; i < exclude_count; i++) {
		uvec2 entry = direct_excludes.data[exclude_first + i];
		if (p_material - entry.x < entry.y) {
			return true;
		}
	}
	return false;
}

#define RAY_SCENE_SET 1
#include "../../rendering/gi_stack/shaders/ray_scene_inc.glsl"

shared uint ray_verdict[MEDIA_LAMP_SLOTS];
shared uint ray_stamp[MEDIA_LAMP_SLOTS];
shared float ray_vis[64];

uint ray_rng = 0u;

float media_ray_random() {
	ray_rng = ray_scene_hash(ray_rng);
	return float(ray_rng >> 8u) * (1.0 / 16777216.0);
}

uint media_ray_hash3(uint p_h, vec3 p_v) {
	p_h = ray_scene_hash(p_h ^ floatBitsToUint(p_v.x));
	p_h = ray_scene_hash(p_h ^ floatBitsToUint(p_v.y));
	return ray_scene_hash(p_h ^ floatBitsToUint(p_v.z));
}

uint media_ray_stamp_base(uint p_dlt, MediaDirectLamp p_lamp, float p_inv_radius, vec3 p_ltw_x, vec3 p_ltw_y, vec3 p_ltw_z, float p_voxel) {
	uint h = ray_scene_hash(p_dlt ^ 0x9e3779b9u);
	h = ray_scene_hash(h ^ p_lamp.reset_frame);
	h = media_ray_hash3(h, vec3(p_lamp.anchor_offset_x, p_lamp.anchor_offset_y, p_lamp.anchor_offset_z));
	h = media_ray_hash3(h, vec3(p_lamp.size, p_lamp.clearance, p_inv_radius));
	h = ray_scene_hash(h ^ p_lamp.caster_mask);
	h = ray_scene_hash(h ^ p_lamp.exclude);
	h = media_ray_hash3(h, p_ltw_x);
	h = media_ray_hash3(h, p_ltw_y);
	h = media_ray_hash3(h, p_ltw_z);
	h = ray_scene_hash(h ^ floatBitsToUint(p_voxel));
	h = ray_scene_hash(h ^ params.lamp_ray_samples);
	return ray_scene_hash(h ^ floatBitsToUint(params.lamp_ray_bias));
}

bool media_lamp_ray(vec3 p_rel, vec3 p_lamp, MediaDirectLamp p_data, float p_u, float p_v, uint p_seed) {
	vec3 rel = p_lamp - p_rel;
	float dist_sq = dot(rel, rel);
	float radius = max(p_data.size, 0.0);
	float clear = max(p_data.clearance, radius);
	float clear_sq = clear * clear;
	if (clear > 0.0 && dist_sq <= clear_sq) {
		return true;
	}
	float inv_dist = inversesqrt(max(dist_sq, 1e-10));
	float distance = dist_sq * inv_dist;
	vec3 axis = rel * inv_dist;
	vec3 direction = axis;
	float reach = distance - clear;
	if (radius > 0.0) {
		float sin_max = radius * inv_dist;
		float cos_max = sqrt(max(1.0 - sin_max * sin_max, 0.0));
		float cos_theta = mix(cos_max, 1.0, p_u);
		float sin_theta_sq = max(1.0 - cos_theta * cos_theta, 0.0);
		float sin_theta = sqrt(sin_theta_sq);
		float phi = 2.0 * MEDIA_RAY_PI * p_v;
		vec3 side = abs(axis.y) < 0.99 ? vec3(-axis.z, 0.0, axis.x) : vec3(0.0, axis.z, -axis.y);
		side *= inversesqrt(dot(side, side));
		vec3 up = cross(axis, side);
		direction = (side * cos(phi) + up * sin(phi)) * sin_theta + axis * cos_theta;
		reach = distance * cos_theta - sqrt(max(clear_sq - dist_sq * sin_theta_sq, 0.0));
	}
	exclude_first = p_data.exclude >> 3u;
	exclude_count = p_data.exclude & 7u;
	return ray_scene_unshadowed(p_rel + ray_scene.camera_to_anchor, direction, params.lamp_ray_bias, direction, reach, p_data.caster_mask, p_seed);
}

void main() {
	uint v = gl_WorkGroupID.y;
	uint t = gl_LocalInvocationIndex;
	uint k = t >> 3u;
	uint sub = t & 7u;
	if (v >= params.atlas_bricks.w) {
		return;
	}
	MediaViewInstance vi = view_instances.data[v];
	uint index = uint(vi.extent.w);
	uvec3 bricks = instances.data[index].bricks.xyz;
	uint page = instances.data[index].bricks.w;
	uint brick_count = bricks.x * bricks.y * bricks.z;
	vec3 origin = instances.data[index].origin_voxel.xyz;
	float voxel = instances.data[index].origin_voxel.w;
	vec4 ltw_x = instances.data[index].local_to_world_x;
	vec4 ltw_y = instances.data[index].local_to_world_y;
	vec4 ltw_z = instances.data[index].local_to_world_z;
	uint base = v * MEDIA_LAMP_STRIDE;
	uint key = lamp_picks.data[base + k];
	uint dlt = lamp_picks.data[base + MEDIA_LAMP_SLOTS + k];
	bool has_lamp = key != MEDIA_LAMP_NONE && dlt != MEDIA_LAMP_NONE;
	vec3 lamp_rel = vec3(0.0);
	float lamp_inv_radius = 0.0;
	MediaDirectLamp lamp;
	uint stamp_base = 0u;
	if (has_lamp) {
		uint li = key & ~MEDIA_LAMP_SPOT;
		bool spot = (key & MEDIA_LAMP_SPOT) != 0u;
		lamp_rel = mat3(params.view_to_world) * (spot ? spot_lights.data[li].position : omni_lights.data[li].position);
		lamp_inv_radius = spot ? spot_lights.data[li].inv_radius : omni_lights.data[li].inv_radius;
		lamp = direct_lamps.data[dlt];
		if (sub == 0u) {
			stamp_base = media_ray_stamp_base(dlt, lamp, lamp_inv_radius, ltw_x.xyz, ltw_y.xyz, ltw_z.xyz, voxel);
		}
	}
	float lamp_inv_rad_sq = lamp_inv_radius * lamp_inv_radius;
	uint samples = max(params.lamp_ray_samples, 1u);
	float inv_samples = 1.0 / float(samples);
	for (uint b = gl_WorkGroupID.x; b < brick_count; b += gl_NumWorkGroups.x) {
		uint slot = pages.data[page + b];
		if (slot == MEDIA_EMPTY_SLOT || occupancy.data[slot].x == 0u) {
			continue;
		}
		uvec3 brick = media_unlinear(b, bricks);
		if (sub == 0u) {
			uint verdict = MEDIA_RAY_NONE;
			uint stamp = 0u;
			if (has_lamp) {
				vec4 corner_local = vec4(origin + vec3(brick * MEDIA_BRICK_CELLS) * voxel, 1.0);
				vec3 corner_world = vec3(dot(ltw_x, corner_local), dot(ltw_y, corner_local), dot(ltw_z, corner_local));
				stamp = max(media_ray_hash3(stamp_base, corner_world), 1u);
				bool matched = lamp_stamps.data[slot * MEDIA_LAMP_SLOTS + k] == stamp;
				bool due = params.lamp_ray_refresh > 0u && (slot * MEDIA_LAMP_SLOTS + k + params.frame) % params.lamp_ray_refresh == 0u;
				if (matched && lamp.dynamic == 0u && !due) {
					verdict = MEDIA_RAY_KEEP;
				} else {
					uint cost = MEDIA_LAMP_SLOTS * samples;
					uint used = atomicAdd(lamp_budget.used, cost);
					verdict = used + cost <= params.lamp_ray_budget ? MEDIA_RAY_TRACE : (matched ? MEDIA_RAY_KEEP : MEDIA_RAY_DROP);
				}
			} else if (lamp_stamps.data[slot * MEDIA_LAMP_SLOTS + k] == 0u) {
				verdict = MEDIA_RAY_KEEP;
			}
			ray_verdict[k] = verdict;
			ray_stamp[k] = stamp;
		}
		barrier();
		bool dirty_a = false;
		bool dirty_b = false;
		bool keep_a = false;
		bool keep_b = false;
		for (uint c = 0u; c < 4u; c++) {
			bool ka = ray_verdict[c] == MEDIA_RAY_KEEP;
			bool kb = ray_verdict[c + 4u] == MEDIA_RAY_KEEP;
			dirty_a = dirty_a || !ka;
			dirty_b = dirty_b || !kb;
			keep_a = keep_a || ka;
			keep_b = keep_b || kb;
		}
		if (!dirty_a && !dirty_b) {
			barrier();
			continue;
		}
		float vis = 1.0;
		if (ray_verdict[k] == MEDIA_RAY_TRACE) {
			uvec3 cell = brick * MEDIA_BRICK_CELLS + media_sub_coord(sub) * 4u;
			vec3 cell_base = vec3(cell) * voxel;
			ray_rng = ray_scene_hash(ray_scene_hash(slot * 64u + t) ^ ray_scene_hash(params.frame ^ 0x5bd1e995u));
			float seen = 0.0;
			for (uint s = 0u; s < samples; s++) {
				vec3 jitter = vec3(media_ray_random(), media_ray_random(), media_ray_random()) * (4.0 * voxel);
				vec3 rel = media_box_relative(vi, cell_base + jitter);
				float u = media_ray_random();
				float w = media_ray_random();
				vec3 to_lamp = lamp_rel - rel;
				if (dot(to_lamp, to_lamp) * lamp_inv_rad_sq >= 1.0 || media_lamp_ray(rel, lamp_rel, lamp, u, w, ray_rng)) {
					seen += 1.0;
				}
			}
			vis = seen * inv_samples;
		}
		ray_vis[t] = vis;
		barrier();
		if (t < 8u) {
			ivec3 texel = ivec3(media_slot_coord(slot, params.atlas_bricks.xyz) * 2u + media_sub_coord(t));
			if (dirty_a) {
				vec4 old_a = keep_a ? imageLoad(lamp_vis_a, texel) : vec4(0.0);
				vec4 new_a;
				for (uint c = 0u; c < 4u; c++) {
					new_a[c] = ray_verdict[c] == MEDIA_RAY_KEEP ? old_a[c] : ray_vis[c * 8u + t];
				}
				imageStore(lamp_vis_a, texel, new_a);
			}
			if (dirty_b) {
				vec4 old_b = keep_b ? imageLoad(lamp_vis_b, texel) : vec4(0.0);
				vec4 new_b;
				for (uint c = 0u; c < 4u; c++) {
					new_b[c] = ray_verdict[c + 4u] == MEDIA_RAY_KEEP ? old_b[c] : ray_vis[(c + 4u) * 8u + t];
				}
				imageStore(lamp_vis_b, texel, new_b);
			}
		}
		if (sub == 0u && ray_verdict[k] != MEDIA_RAY_KEEP) {
			lamp_stamps.data[slot * MEDIA_LAMP_SLOTS + k] = ray_verdict[k] == MEDIA_RAY_TRACE ? ray_stamp[k] : 0u;
		}
		barrier();
	}
}
