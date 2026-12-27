#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_samplerless_texture_functions : enable

#if defined(MODE_AMBIENT)
layout(local_size_x = 27, local_size_y = 1, local_size_z = 1) in;
#elif defined(MODE_LAMP_PICK)
layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;
#elif defined(MODE_MULTISCATTER)
layout(local_size_x = MEDIA_GRID_THREADS, local_size_y = 1, local_size_z = 1) in;
#else
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
#endif

#include "../../../servers/rendering/renderer_rd/shaders/light_data_inc.glsl"
#include "media_bricks_inc.glsl"
#include "medium_contract_inc.glsl"

#define MEDIA_PIXEL_INSTANCES 8u
#define MEDIA_FLAG_FOG 1u
#define MEDIA_FLAG_DEPTH_FOG 2u
#define MEDIA_FLAG_VOLUMETRIC_FOG 4u
#define MEDIA_FLAG_AERIAL 8u
#define MEDIA_SHADOW_FADE 20.0
#define MEDIA_FOG_ENERGY_MIN 0.001
#define MEDIA_SUN_SHADOW_FADE 10.0
#define MEDIA_SUN_REACH 10000.0
#define MEDIA_BLACKBODY_SAMPLES 1024u
#define MEDIA_BLACKBODY_MAX_KK 6.0
#define MEDIA_HALF_MAX 65504.0

layout(set = 0, binding = 5, std430) restrict readonly buffer Instances {
	MediaInstance data[];
}
instances;

layout(set = 0, binding = 6, std430) restrict readonly buffer ViewInstances {
	MediaViewInstance data[];
}
view_instances;

#include "media_params_inc.glsl"

layout(set = 0, binding = 17, std430) restrict buffer Ambient {
	vec4 data[];
}
ambient;

float get_omni_attenuation(float dist, float inv_range, float decay) {
	float nd = dist * inv_range;
	nd *= nd;
	nd *= nd;
	nd = max(1.0 - nd, 0.0);
	nd *= nd;
	return nd * pow(max(dist, 0.0001), -decay);
}

float media_lamp_falloff(float p_dist, float p_size, float p_inv_range, float p_decay) {
	float core = params.lamp_min_radius > 0.0 ? max(p_size, params.lamp_min_radius) : 0.0;
	return get_omni_attenuation(max(p_dist, core), p_inv_range, p_decay);
}

#if defined(MODE_AMBIENT)

#include "../../../servers/rendering/renderer_rd/shaders/oct_inc.glsl"

#ifdef USE_DDGI
#define DDGI_SET 1
#define DDGI_UBO_BINDING 0
#define DDGI_SAMPLING
layout(set = 1, binding = 1) uniform utexture2DArray ddgi_probe_texture;
layout(set = 1, binding = 2) uniform texture2DArray ddgi_irradiance_texture;
layout(set = 1, binding = 3) uniform texture2DArray ddgi_distance_texture;
layout(set = 1, binding = 4) uniform sampler ddgi_linear_sampler;
#include "../../rendering/gi_stack/shaders/ddgi_inc.glsl"
#endif

#ifdef USE_SURFELS
#define SURFEL_SET 2
#define SURFEL_UBO_BINDING 0
#include "../../rendering/gi_stack/shaders/surfel_inc.glsl"

layout(set = 2, binding = 1, std430) restrict readonly buffer Surfels {
	Surfel data[];
}
surfels;

layout(set = 2, binding = 4, std430) restrict readonly buffer BucketOffsets {
	uint data[];
}
surfel_offsets;

layout(set = 2, binding = 5, std430) restrict readonly buffer Cells {
	uint data[];
}
surfel_cells;

#include "../../rendering/gi_stack/shaders/surfel_gather_inc.glsl"

#define MEDIA_SURFEL_STEPS 32u

float media_surfel_hit(vec3 p_pos, vec3 p_dir, float p_range) {
	float t = 0.0;
	for (uint k = 0u; k < MEDIA_SURFEL_STEPS && t < p_range; k++) {
		vec3 x = p_pos + p_dir * t;
		uint level = surfel_level(length(x - surfel_data.camera_to_anchor));
		float size = surfel_cell_size(level);
		ivec3 cell = ivec3(floor(x / size));
		float t_exit = dot(p_dir, vec3(cell) * size + size * max(p_dir, vec3(0.0)) - p_pos);
		uint bucket = surfel_bucket(level, cell);
		uint begin = min(surfel_offsets.data[bucket], surfel_data.cell_capacity);
		uint end = min(min(surfel_offsets.data[bucket + 1u], surfel_data.cell_capacity), begin + SURFEL_MAX_PER_LOOKUP);
		float best = min(t_exit, p_range);
		bool found = false;
		for (uint e = begin; e < end; e++) {
			uint index = surfel_cells.data[e];
			vec3 n = surfels.data[index].normal;
			float facing = -dot(n, p_dir);
			if (facing < 0.5) {
				continue;
			}
			vec3 q = surfels.data[index].position;
			float th = dot(p_pos - q, n) / facing;
			if (th < -0.5 * surfels.data[index].radius || th > best) {
				continue;
			}
			vec3 d = p_pos + p_dir * th - q;
			float reach = surfels.data[index].radius * SURFEL_REACH;
			if (dot(d, d) >= reach * reach) {
				continue;
			}
			uint clip = surfels.data[index].clip;
			if (clip != SURFEL_NO_CLIP && surfel_clipped(d, n, reach, clip)) {
				continue;
			}
			best = max(th, 0.0);
			found = true;
		}
		if (found) {
			return best;
		}
		t = max(t_exit, t) + size * 1.0e-3;
	}
	return -1.0;
}
#endif

#ifdef USE_RADIANCE_OCTMAP_ARRAY
layout(set = 0, binding = 23) uniform texture2DArray sky_radiance;
#else
layout(set = 0, binding = 23) uniform texture2D sky_radiance;
#endif
layout(set = 0, binding = 24) uniform sampler sky_sampler;

vec3 media_flat_ambient(vec3 p_axis) {
	if (params.ambient_sky.x <= 0.0) {
		return params.ambient_flat.rgb;
	}
	vec3 dir = vec3(dot(params.sky_basis[0].xyz, p_axis), dot(params.sky_basis[1].xyz, p_axis), dot(params.sky_basis[2].xyz, p_axis));
	vec2 uv = vec3_to_oct_with_border(dir, params.ambient_sky.zw);
#ifdef USE_RADIANCE_OCTMAP_ARRAY
	vec3 sky_light = textureLod(sampler2DArray(sky_radiance, sky_sampler), vec3(uv, MEDIA_SKY_LOD), 0.0).rgb;
#else
	vec3 sky_light = textureLod(sampler2D(sky_radiance, sky_sampler), uv, MEDIA_SKY_LOD).rgb;
#endif
	return mix(params.ambient_flat.rgb, max(sky_light, vec3(0.0)) * params.ambient_sky.y, params.ambient_sky.x);
}

void main() {
	uint v = gl_WorkGroupID.x;
	uint i = gl_LocalInvocationIndex;
	if (v >= params.atlas_bricks.w || i >= MEDIA_AMBIENT_POINTS) {
		return;
	}
	MediaViewInstance vi = view_instances.data[v];
	if ((vi.flags.x & MEDIA_VIEW_IN_FRUSTUM) == 0u) {
		return;
	}
	uvec3 c = media_unlinear(i, uvec3(MEDIA_AMBIENT_GRID));
	vec4 box = vec4(vi.extent.xyz * vec3(c) * 0.5, 1.0);
	vec3 relative = vec3(dot(vi.box_to_relative_x, box), dot(vi.box_to_relative_y, box), dot(vi.box_to_relative_z, box));
	const vec3 axes[6] = vec3[](vec3(1.0, 0.0, 0.0), vec3(-1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, -1.0, 0.0), vec3(0.0, 0.0, 1.0), vec3(0.0, 0.0, -1.0));
#ifdef USE_DDGI
	vec3 view = dot(relative, relative) > 1.0e-8 ? -normalize(relative) : vec3(0.0, 1.0, 0.0);
#endif
	vec3 sum = vec3(0.0);
#ifdef USE_DDGI
	vec3 sky_sum = vec3(0.0);
	vec3 gi_sum = vec3(0.0);
	float alpha_sum = 0.0;
#endif
#ifdef USE_SURFELS
	bool surfel_ok = params.surfel_range > 0.0 && length(relative) <= surfel_data.max_distance;
	vec3 anchor_pos = relative + surfel_data.camera_to_anchor;
#endif
	for (int a = 0; a < 6; a++) {
		vec3 flat_light = media_flat_ambient(axes[a]);
		vec3 axis_light = flat_light;
#ifdef USE_DDGI
		vec4 probe = ddgi_sample(relative, axes[a], view);
		vec3 probe_light = max(probe.rgb, vec3(0.0)) * ddgi.energy;
		float probe_alpha = clamp(probe.a, 0.0, 1.0);
		axis_light = mix(axis_light, probe_light, probe_alpha);
		sky_sum += max(flat_light, vec3(0.0)) * probe_alpha;
		gi_sum += probe_light * probe_alpha;
		alpha_sum += probe_alpha;
#endif
#ifdef USE_SURFELS
		if (surfel_ok) {
			float th = media_surfel_hit(anchor_pos, -axes[a], params.surfel_range);
			vec3 hit = anchor_pos - axes[a] * th;
			if (th >= 0.0 && length(hit - surfel_data.camera_to_anchor) <= surfel_data.max_distance) {
				SurfelLookup lookup = surfel_lookup(hit, axes[a], SURFEL_INVALID);
				vec3 surfel_light = 2.0 * max(vec3(lookup.sh_r.x, lookup.sh_g.x, lookup.sh_b.x), vec3(0.0)) * ddgi.energy;
				float blend = surfel_blend(lookup) * (1.0 - smoothstep(0.5 * params.surfel_range, params.surfel_range, th));
				axis_light = mix(axis_light, surfel_light, blend);
			}
		}
#endif
		sum += axis_light;
	}
	float sky_vis = 1.0;
#ifdef USE_DDGI
	float sky_luma = medium_luminance(sky_sum);
	if (alpha_sum > 0.0 && sky_luma > 1.0e-6) {
		float gi_luma = medium_luminance(gi_sum);
		sky_vis = mix(1.0, clamp(gi_luma / sky_luma, 0.0, 1.0), alpha_sum / 6.0);
	}
#endif
	ambient.data[v * MEDIA_AMBIENT_POINTS + i] = vec4(sum / 6.0 * params.ambient_flat.w, sky_vis);
}

#elif defined(MODE_LAMP_PICK)

#define MEDIA_PICK_THREADS 64u

layout(set = 0, binding = 10, std430) restrict readonly buffer OmniLights {
	LightData data[];
}
omni_lights;

layout(set = 0, binding = 11, std430) restrict readonly buffer SpotLights {
	LightData data[];
}
spot_lights;

layout(set = 0, binding = 27, std430) restrict writeonly buffer LampPicks {
	uint data[];
}
lamp_picks;

shared float pick_score[MEDIA_PICK_THREADS * MEDIA_LAMP_SLOTS];
shared uint pick_key[MEDIA_PICK_THREADS * MEDIA_LAMP_SLOTS];
shared uint pick_slot[MEDIA_PICK_THREADS * MEDIA_LAMP_SLOTS];
shared uint pick_head[MEDIA_PICK_THREADS];

float media_pick_cone(vec3 p_axis, vec3 p_to_centre, float p_radius, float p_cone_angle, float p_cone_attenuation) {
	float dist = length(p_to_centre);
	if (dist <= p_radius) {
		return 1.0;
	}
	float angle = acos(clamp(dot(p_axis, p_to_centre / dist), -1.0, 1.0));
	float spread = asin(clamp(p_radius / dist, 0.0, 1.0));
	float scos = max(cos(max(angle - spread, 0.0)), p_cone_angle);
	float rim = max(1.0e-4, (1.0 - scos) / max(1.0 - p_cone_angle, 1.0e-5));
	return 1.0 - pow(rim, p_cone_attenuation);
}

bool media_pick_better(float p_score, uint p_slot, float p_other_score, uint p_other_slot) {
	return p_score > p_other_score || (p_score == p_other_score && p_slot < p_other_slot);
}

void media_pick_offer(uint p_base, float p_score, uint p_key, uint p_slot) {
	uint last = p_base + MEDIA_LAMP_SLOTS - 1u;
	if (pick_key[last] != MEDIA_LAMP_NONE && !media_pick_better(p_score, p_slot, pick_score[last], pick_slot[last])) {
		return;
	}
	uint at = last;
	while (at > p_base && (pick_key[at - 1u] == MEDIA_LAMP_NONE || media_pick_better(p_score, p_slot, pick_score[at - 1u], pick_slot[at - 1u]))) {
		pick_score[at] = pick_score[at - 1u];
		pick_key[at] = pick_key[at - 1u];
		pick_slot[at] = pick_slot[at - 1u];
		at--;
	}
	pick_score[at] = p_score;
	pick_key[at] = p_key;
	pick_slot[at] = p_slot;
}

void main() {
	uint v = gl_WorkGroupID.x;
	uint t = gl_LocalInvocationIndex;
	if (v >= params.atlas_bricks.w) {
		return;
	}
	MediaViewInstance vi = view_instances.data[v];
	uint base = t * MEDIA_LAMP_SLOTS;
	for (uint k = 0u; k < MEDIA_LAMP_SLOTS; k++) {
		pick_score[base + k] = 0.0;
		pick_key[base + k] = MEDIA_LAMP_NONE;
		pick_slot[base + k] = MEDIA_LAMP_NONE;
	}
	pick_head[t] = 0u;
	mat3 to_world = mat3(params.view_to_world);
	vec3 extent = vi.extent.xyz;
	vec3 centre = media_box_relative(vi, extent * 0.5);
	float radius = 0.5 * length(media_box_relative(vi, extent) - media_box_relative(vi, vec3(0.0)));
	float voxel = instances.data[uint(vi.extent.w)].origin_voxel.w;
	uint total = params.omni_count + params.spot_count;
	for (uint i = t; i < total; i += MEDIA_PICK_THREADS) {
		bool spot = i >= params.omni_count;
		uint li = spot ? i - params.omni_count : i;
		LightData light = spot ? spot_lights.data[li] : omni_lights.data[li];
		bool tracked = (light.flags & 1u) != 0u;
		if (!tracked && params.ms_grid == 0u) {
			continue;
		}
		uint slot = tracked ? (light.flags >> 1u) & 0xFFFFu : MEDIA_LAMP_NONE;
		vec3 lamp = to_world * light.position;
		vec3 nearest = media_box_relative(vi, clamp(media_box_point(vi, light.position), vec3(0.0), extent));
		float d = length(lamp - nearest);
		if (d * light.inv_radius >= 1.0 || light.volumetric_fog_energy <= MEDIA_FOG_ENERGY_MIN) {
			continue;
		}
		float score = medium_luminance(light.color) * light.volumetric_fog_energy * media_lamp_falloff(max(d, voxel), light.size, light.inv_radius, light.attenuation);
		if (spot) {
			score *= media_pick_cone(normalize(to_world * light.direction), centre - lamp, radius, light.cone_angle, light.cone_attenuation);
		}
		if (!(score > 0.0)) {
			continue;
		}
		media_pick_offer(base, score, (spot ? MEDIA_LAMP_SPOT : 0u) | li, slot);
	}
	barrier();
	if (t != 0u) {
		return;
	}
	uint keys[MEDIA_LAMP_SLOTS];
	uint slots[MEDIA_LAMP_SLOTS];
	uint wanted = params.ms_grid != 0u ? MEDIA_LAMP_SLOTS : min(params.lamp_rays, MEDIA_LAMP_SLOTS);
	uint chosen = 0u;
	uint rays = 0u;
	for (; chosen < wanted; chosen++) {
		uint best = MEDIA_LAMP_NONE;
		for (uint j = 0u; j < MEDIA_PICK_THREADS; j++) {
			uint h = pick_head[j];
			if (h >= MEDIA_LAMP_SLOTS) {
				continue;
			}
			uint at = j * MEDIA_LAMP_SLOTS + h;
			if (pick_key[at] == MEDIA_LAMP_NONE) {
				continue;
			}
			if (best == MEDIA_LAMP_NONE || media_pick_better(pick_score[at], pick_slot[at], pick_score[best], pick_slot[best])) {
				best = at;
			}
		}
		if (best == MEDIA_LAMP_NONE) {
			break;
		}
		bool ray = pick_slot[best] != MEDIA_LAMP_NONE && rays < params.lamp_rays;
		rays += ray ? 1u : 0u;
		keys[chosen] = pick_key[best];
		slots[chosen] = ray ? pick_slot[best] : MEDIA_LAMP_NONE;
		pick_head[best / MEDIA_LAMP_SLOTS]++;
	}
	for (uint a = 1u; a < chosen; a++) {
		uint key = keys[a];
		uint slot = slots[a];
		uint b = a;
		while (b > 0u && slots[b - 1u] > slot) {
			keys[b] = keys[b - 1u];
			slots[b] = slots[b - 1u];
			b--;
		}
		keys[b] = key;
		slots[b] = slot;
	}
	uint out_base = v * MEDIA_LAMP_STRIDE;
	for (uint k = 0u; k < MEDIA_LAMP_SLOTS; k++) {
		lamp_picks.data[out_base + k] = k < chosen ? keys[k] : MEDIA_LAMP_NONE;
		lamp_picks.data[out_base + MEDIA_LAMP_SLOTS + k] = k < chosen ? slots[k] : MEDIA_LAMP_NONE;
	}
}

#else

#ifndef MODE_MULTISCATTER
layout(rgba16f, set = 0, binding = 0) uniform restrict image2D color_image;
layout(set = 0, binding = 1) uniform texture2D depth_texture;
layout(set = 0, binding = 29) uniform texture2D display_exposure_texture;
#endif
#if defined(MODE_MARCH_LOW) || defined(MODE_UPSAMPLE)
layout(rgba16f, set = 0, binding = 39) uniform restrict image2D march_low_light;
layout(rgba16f, set = 0, binding = 40) uniform restrict image2D march_low_transmittance;
#endif
#if !defined(MODE_MARCH_LOW) && !defined(MODE_MULTISCATTER) && !defined(MEDIA_NO_REACTIVE)
layout(r8, set = 0, binding = 41) uniform restrict image2D reactive_image;
#endif
layout(set = 0, binding = 2) uniform sampler nearest_sampler;
layout(set = 0, binding = 3) uniform texture3D atlas_texture;
layout(set = 0, binding = 4) uniform sampler linear_sampler;

layout(set = 0, binding = 7, std430) restrict readonly buffer Pages {
	uint data[];
}
pages;

layout(set = 0, binding = 8, std430) restrict readonly buffer Occupancy {
	uvec2 data[];
}
occupancy;

layout(set = 0, binding = 9, std430) restrict readonly buffer ClusterBuffer {
	uint data[];
}
cluster_buffer;

layout(set = 0, binding = 10, std430) restrict readonly buffer OmniLights {
	LightData data[];
}
omni_lights;

layout(set = 0, binding = 11, std430) restrict readonly buffer SpotLights {
	LightData data[];
}
spot_lights;

layout(set = 0, binding = 12) uniform texture2D shadow_atlas;
layout(set = 0, binding = 14) uniform texture3D volumetric_fog_texture;
layout(set = 0, binding = 15) uniform texture3D aerial_perspective_texture;
layout(set = 0, binding = 16) uniform texture2DArray water_fog_mask;

layout(set = 0, binding = 18, std140) uniform DirectionalLights {
	DirectionalLightData data[MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS];
}
directional_lights;

layout(set = 0, binding = 19) uniform texture2D directional_shadow_atlas;
layout(set = 0, binding = 20) uniform texture2D cloud_shadow_textures[MEDIA_MAX_DIRECTIONAL_LIGHTS];
layout(set = 0, binding = 21) uniform sampler cloud_shadow_sampler;

layout(set = 0, binding = 22, std430) restrict readonly buffer Blackbody {
	vec4 data[];
}
blackbody;

layout(set = 0, binding = 24) uniform sampler area_sampler;

layout(set = 0, binding = 25, std430) restrict readonly buffer AreaLights {
	LightData data[];
}
area_lights;

layout(set = 0, binding = 26) uniform texture2D area_light_atlas;

layout(set = 0, binding = 27, std430) restrict readonly buffer LampPicks {
	uint data[];
}
lamp_picks;

layout(set = 0, binding = 28, std430) restrict readonly buffer LampStamps {
	uint data[];
}
lamp_stamps;

layout(set = 0, binding = 35) uniform texture3D lamp_vis_a;
layout(set = 0, binding = 36) uniform texture3D lamp_vis_b;

#ifdef MODE_MULTISCATTER
layout(set = 0, binding = 37, std430) restrict coherent buffer MsGrid {
	vec4 data[];
}
ms_grid;
layout(set = 0, binding = 38, std430) restrict buffer LampTau {
	uvec2 data[];
}
lamp_tau;
#else
layout(set = 0, binding = 37, std430) restrict readonly buffer MsGrid {
	vec4 data[];
}
ms_grid;
layout(set = 0, binding = 38, std430) restrict readonly buffer LampTau {
	uvec2 data[];
}
lamp_tau;
#endif

#define MEDIA_TAU_SLOTS (MEDIA_LAMP_SLOTS + 1u)
#define MEDIA_TAU_SUN MEDIA_LAMP_SLOTS
#define MEDIA_TAU_MAX 60000.0

#include "../../../servers/rendering/renderer_rd/shaders/area_lights_inc.glsl"

float max3(vec3 v) {
	return max(v.x, max(v.y, v.z));
}

vec2 media_sample_slot(uint p_index, vec3 p_box, out uint r_slot, out vec3 r_local) {
	r_slot = MEDIA_EMPTY_SLOT;
	r_local = vec3(0.0);
	float voxel = instances.data[p_index].origin_voxel.w;
	vec3 g = p_box / voxel;
	uvec3 bricks = instances.data[p_index].bricks.xyz;
	vec3 limit = vec3(bricks * MEDIA_BRICK_CELLS);
	if (any(lessThan(g, vec3(0.0))) || any(greaterThanEqual(g, limit))) {
		return vec2(0.0);
	}
	uvec3 brick = min(uvec3(g) / MEDIA_BRICK_CELLS, bricks - 1u);
	uint slot = pages.data[instances.data[p_index].bricks.w + media_linear(brick, bricks)];
	if (slot == MEDIA_EMPTY_SLOT || occupancy.data[slot].x == 0u) {
		return vec2(0.0);
	}
	vec3 local = g - vec3(brick * MEDIA_BRICK_CELLS);
	r_slot = slot;
	r_local = local;
	vec3 texel = vec3(media_slot_coord(slot, params.atlas_bricks.xyz) * MEDIA_BRICK_SAMPLES) + local + 0.5;
	return textureLod(sampler3D(atlas_texture, linear_sampler), texel * params.atlas_inv_size.xyz, 0.0).rg;
}

float media_detail_fbm(vec3 p_q, uint p_octaves) {
	float sum = 0.0;
	float amp = 0.5;
	float norm = 0.0;
	for (uint i = 0u; i < p_octaves; i++) {
		sum += amp * media_value_noise(p_q);
		norm += amp;
		p_q = p_q * 2.03 + vec3(17.1, 9.7, 3.3);
		amp *= 0.5;
	}
	return sum / max(norm, 1.0e-6);
}

vec2 media_detail_sample(uint p_index, MediaViewInstance p_vi, vec3 p_ray_dir, float p_t, float p_ds, float p_jitter, vec2 p_centre) {
	vec4 detail = instances.data[p_index].detail;
	vec4 detail_offset = instances.data[p_index].detail_offset;
	float amount = detail.x;
	float fade = 1.0 - smoothstep(amount, amount * detail_offset.w, p_centre.x);
	if (fade <= 0.0) {
		return p_centre;
	}
	uint samples = clamp(params.detail_config & 0xffu, 1u, 8u);
	uint octaves = clamp((params.detail_config >> 8u) & 0xffu, 1u, 3u);
	float half_width = 0.2 / detail.z;
	vec2 sum = vec2(0.0);
	for (uint j = 0u; j < samples; j++) {
		float offset = ((float(j) + p_jitter) / float(samples) - p_jitter) * p_ds;
		vec3 pb = media_box_point(p_vi, p_ray_dir * (p_t + offset));
		vec2 d = p_centre;
		if (samples > 1u) {
			uint slot;
			vec3 local;
			d = min(media_sample_slot(p_index, pb, slot, local), vec2(65504.0));
		}
		if (d.x <= 0.0) {
			continue;
		}
		vec3 q = (pb + detail_offset.xyz) * detail.y;
		q.y /= detail.w;
		float n = smoothstep(0.5 - half_width, 0.5 + half_width, media_detail_fbm(q, octaves));
		float keep = max(d.x - amount * (1.0 - n), 0.0) / d.x;
		sum += d * keep;
	}
	return mix(p_centre, sum / float(samples), fade);
}

uint media_pick_index(uint p_key, uint p_view) {
	if (p_view == MEDIA_LAMP_NONE) {
		return MEDIA_LAMP_SLOTS;
	}
	uint base = p_view * MEDIA_LAMP_STRIDE;
	for (uint k = 0u; k < MEDIA_LAMP_SLOTS; k++) {
		if (lamp_picks.data[base + k] == p_key) {
			return k;
		}
	}
	return MEDIA_LAMP_SLOTS;
}

float media_traced_visibility(uint p_k, uint p_slot, vec3 p_local) {
	if (p_k >= MEDIA_LAMP_SLOTS || p_slot == MEDIA_EMPTY_SLOT || lamp_stamps.data[p_slot * MEDIA_LAMP_SLOTS + p_k] == 0u) {
		return -1.0;
	}
	vec3 coord = (vec3(media_slot_coord(p_slot, params.atlas_bricks.xyz) * 2u) + clamp(p_local * 0.25, vec3(0.5), vec3(1.5))) * (0.5 / vec3(params.atlas_bricks.xyz));
	vec4 vis = p_k < 4u ? textureLod(sampler3D(lamp_vis_a, linear_sampler), coord, 0.0) : textureLod(sampler3D(lamp_vis_b, linear_sampler), coord, 0.0);
	return vis[p_k & 3u];
}

vec3 media_tau(uint p_at) {
	uvec2 packed = lamp_tau.data[p_at];
	return vec3(unpackHalf2x16(packed.x), unpackHalf2x16(packed.y).x);
}

struct MediaTauCell {
	uint at;
	uint row;
	uint slab;
	vec3 f;
	float near;
	bool valid;
};

MediaTauCell media_tau_cell(uint p_view, vec3 p_box) {
	MediaTauCell cell;
	cell.valid = params.ms_grid != 0u && p_view != MEDIA_LAMP_NONE;
	cell.at = 0u;
	cell.row = 0u;
	cell.slab = 0u;
	cell.f = vec3(0.0);
	cell.near = 0.0;
	if (cell.valid) {
		uint n = params.ms_grid & 0xFFu;
		vec3 extent = max(view_instances.data[p_view].extent.xyz, vec3(1.0e-4));
		vec3 u = clamp(p_box / extent * float(n) - 0.5, vec3(-0.5), vec3(float(n) - 0.5));
		uvec3 c0 = uvec3(clamp(floor(u), vec3(0.0), vec3(float(n) - 2.0)));
		cell.f = u - vec3(c0);
		cell.near = length(extent) / float(n);
		cell.at = (p_view * n * n * n + media_linear(c0, uvec3(n))) * MEDIA_TAU_SLOTS;
		cell.row = n * MEDIA_TAU_SLOTS;
		cell.slab = n * n * MEDIA_TAU_SLOTS;
	}
	return cell;
}

vec3 media_tau_lerp(MediaTauCell p_cell, uint p_k) {
	uint i = p_cell.at + p_k;
	uint x = MEDIA_TAU_SLOTS;
	uint y = p_cell.row;
	uint z = p_cell.slab;
	vec3 a = mix(media_tau(i), media_tau(i + x), p_cell.f.x);
	vec3 b = mix(media_tau(i + y), media_tau(i + y + x), p_cell.f.x);
	vec3 c = mix(media_tau(i + z), media_tau(i + z + x), p_cell.f.x);
	vec3 d = mix(media_tau(i + y + z), media_tau(i + y + z + x), p_cell.f.x);
	return max(mix(mix(a, b, p_cell.f.y), mix(c, d, p_cell.f.y), p_cell.f.z), vec3(0.0));
}

float media_density(uint p_index, vec3 p_box) {
	uint slot;
	vec3 local;
	return media_sample_slot(p_index, p_box, slot, local).x;
}

vec4 media_density_of_four(float p_voxel, uvec4 p_bricks, vec3 p_boxes[4]) {
	vec3 limit = vec3(p_bricks.xyz * MEDIA_BRICK_CELLS);
	vec3 local[4];
	uint slot[4];
	bool inside[4];
	for (int i = 0; i < 4; i++) {
		vec3 g = p_boxes[i] / p_voxel;
		inside[i] = all(greaterThanEqual(g, vec3(0.0))) && all(lessThan(g, limit));
		g = clamp(g, vec3(0.0), limit);
		uvec3 brick = min(uvec3(g) / MEDIA_BRICK_CELLS, p_bricks.xyz - 1u);
		local[i] = g - vec3(brick * MEDIA_BRICK_CELLS);
		slot[i] = pages.data[p_bricks.w + media_linear(brick, p_bricks.xyz)];
	}
	uint occupied[4];
	vec4 density;
	for (int i = 0; i < 4; i++) {
		inside[i] = inside[i] && slot[i] != MEDIA_EMPTY_SLOT;
		slot[i] = inside[i] ? slot[i] : 0u;
		occupied[i] = occupancy.data[slot[i]].x;
		vec3 texel = vec3(media_slot_coord(slot[i], params.atlas_bricks.xyz) * MEDIA_BRICK_SAMPLES) + local[i] + 0.5;
		density[i] = textureLod(sampler3D(atlas_texture, linear_sampler), texel * params.atlas_inv_size.xyz, 0.0).r;
	}
	return mix(vec4(0.0), density, bvec4(inside[0] && occupied[0] != 0u, inside[1] && occupied[1] != 0u, inside[2] && occupied[2] != 0u, inside[3] && occupied[3] != 0u));
}

vec3 media_blackbody(float p_kk) {
	float x = clamp(p_kk * (1.0 / MEDIA_BLACKBODY_MAX_KK), 0.0, 1.0) * float(MEDIA_BLACKBODY_SAMPLES - 1u);
	uint i = min(uint(x), MEDIA_BLACKBODY_SAMPLES - 2u);
	return mix(blackbody.data[i].rgb, blackbody.data[i + 1u].rgb, x - float(i));
}

vec4 media_ambient_at(uint p_visible, vec3 p_box, vec3 p_size) {
	vec3 a = clamp(p_box / max(p_size, vec3(1.0e-4)), vec3(0.0), vec3(1.0)) * 2.0;
	uvec3 base = min(uvec3(a), uvec3(1u));
	vec3 f = a - vec3(base);
	vec4 sum = vec4(0.0);
	for (uint k = 0u; k < 8u; k++) {
		uvec3 corner = uvec3(k & 1u, (k >> 1u) & 1u, (k >> 2u) & 1u);
		vec3 w3 = mix(1.0 - f, f, vec3(corner));
		uint point = media_linear(base + corner, uvec3(MEDIA_AMBIENT_GRID));
		sum += ambient.data[p_visible * MEDIA_AMBIENT_POINTS + point] * (w3.x * w3.y * w3.z);
	}
	return sum;
}

#ifdef MEDIA_MS_INIT
#define MEDIA_NEAR_WORDS 72u
#define media_optical_depth_of(m_from, m_to, m_k) media_optical_depth_near(m_from, m_to, m_k)
shared uint media_tau_near[MEDIA_NEAR_WORDS + 8u];

vec3 media_optical_depth_near(vec3 p_from, vec3 p_to, uint p_k) {
#else
#define media_optical_depth_of(m_from, m_to, m_k) media_optical_depth(m_from, m_to)

vec3 media_optical_depth(vec3 p_from, vec3 p_to) {
#endif
	vec3 tau = vec3(0.0);
	vec3 dir = p_to - p_from;
	float len = length(dir);
	if (len <= 1.0e-5) {
		return tau;
	}
	dir /= len;
#ifdef MEDIA_MS_INIT
	for (uint w = 0u; w < 8u; w++) {
		uint bits = media_tau_near[p_k * 8u + w];
		while (bits != 0u) {
			uint v = w * 32u + uint(findLSB(bits));
			bits &= bits - 1u;
#else
	uint count = params.atlas_bricks.w;
	{
		for (uint v = 0u; v < count; v++) {
#endif
		vec4 bound = view_instances.data[v].bound;
		vec3 to_centre = bound.xyz - p_from;
		vec3 off = to_centre - dir * clamp(dot(to_centre, dir), 0.0, len);
		if (dot(off, off) > bound.w * bound.w) {
			continue;
		}
		MediaViewInstance vi = view_instances.data[v];
		vec3 o = media_box_point(vi, p_from);
		vec3 d = media_box_direction(vi, dir);
		float t0;
		float t1;
		if (!media_box_interval(o, d, vi.extent.xyz, t0, t1)) {
			continue;
		}
		t0 = max(t0, 0.0);
		t1 = min(t1, len);
		if (t1 <= t0) {
			continue;
		}
		uint index = uint(vi.extent.w);
		float voxel = instances.data[index].origin_voxel.w;
		uint n = clamp(uint(ceil((t1 - t0) / (voxel * 2.0))), 1u, max(uint(params.shadow_steps), 1u));
		float ds = (t1 - t0) / float(n);
		float sum = 0.0;
#ifdef MEDIA_MS_INIT
		uvec4 bricks = instances.data[index].bricks;
		for (uint k = 0u; k < n; k += 4u) {
			vec4 at = t0 + (vec4(float(k)) + vec4(0.5, 1.5, 2.5, 3.5)) * ds;
			vec4 rho = media_density_of_four(voxel, bricks, vec3[](o + d * at.x, o + d * at.y, o + d * at.z, o + d * at.w));
			rho = mix(vec4(0.0), rho, lessThan(uvec4(k) + uvec4(0u, 1u, 2u, 3u), uvec4(n)));
			sum = sum + rho.x + rho.y + rho.z + rho.w;
		}
#else
		for (uint k = 0u; k < n; k++) {
			sum += media_density(index, o + d * (t0 + (float(k) + 0.5) * ds));
		}
#endif
		tau += (instances.data[index].medium.sigma_s.rgb + instances.data[index].medium.sigma_a.rgb) * (sum * ds);
		}
	}
	return tau;
}

#ifdef MEDIA_MS_INIT
#define MEDIA_NEAR_ALL 9u

vec3 media_optical_depth(vec3 p_from, vec3 p_to) {
	return media_optical_depth_near(p_from, p_to, MEDIA_NEAR_ALL);
}
#endif

uint media_octaves(bool p_grid_lit) {
	return p_grid_lit && params.ms_grid != 0u ? 1u : max(uint(params.multi_scatter.x), 1u);
}

vec3 media_scatter(MediumPoint p_mp, float p_cos, vec3 p_tau, uint p_octaves) {
	float albedo = clamp(medium_luminance(p_mp.sigma_s) / max(medium_luminance(p_mp.sigma_t), 1.0e-12), 0.0, 1.0);
	vec3 total = vec3(0.0);
	float a = 1.0;
	float b = 1.0;
	float c = 1.0;
	for (uint i = 0u; i < p_octaves; i++) {
		total += a * medium_phase_scaled(p_mp, p_cos, c) * exp(-b * p_tau);
		a *= params.multi_scatter.y * albedo;
		b *= params.multi_scatter.z;
		c *= params.multi_scatter.w;
	}
	return total;
}

void cluster_get_item_range(uint p_offset, out uint item_min, out uint item_max, out uint item_from, out uint item_to) {
	uint item_min_max = cluster_buffer.data[p_offset];
	item_min = item_min_max & 0xFFFFu;
	item_max = item_min_max >> 16u;
	item_from = item_min >> 5u;
	item_to = (item_max == 0u) ? 0u : ((item_max - 1u) >> 5u) + 1u;
}

uint cluster_get_range_clip_mask(uint i, uint z_min, uint z_max) {
	int local_min = clamp(int(z_min) - int(i) * 32, 0, 31);
	int mask_width = min(int(z_max) - int(z_min), 32 - local_min);
	return bitfieldInsert(uint(0), uint(0xFFFFFFFF), local_min, mask_width);
}

vec3 safe_normalize(vec3 v) {
	float length_squared = dot(v, v);
	return (length_squared > 1e-12) ? v * inversesqrt(length_squared) : vec3(0.0);
}

float media_omni_shadow(uint li, vec3 p) {
	if (omni_lights.data[li].shadow_opacity <= 0.001) {
		return 1.0;
	}
	vec4 uv_rect = omni_lights.data[li].atlas_rect;
	vec2 flip_offset = omni_lights.data[li].direction.xy;
	vec3 local_vert = (omni_lights.data[li].shadow_matrix * vec4(p, 1.0)).xyz;
	float shadow_len = length(local_vert);
	vec3 shadow_sample = safe_normalize(local_vert);
	if (shadow_sample.z >= 0.0) {
		uv_rect.xy += flip_offset;
	}
	shadow_sample.z = 1.0 + abs(shadow_sample.z);
	vec3 pos = vec3(shadow_sample.xy / shadow_sample.z, shadow_len - omni_lights.data[li].shadow_bias);
	pos.z *= omni_lights.data[li].inv_radius;
	pos.z = 1.0 - pos.z;
	pos.xy = pos.xy * 0.5 + 0.5;
	pos.xy = uv_rect.xy + pos.xy * uv_rect.zw;
	float depth = textureLod(sampler2D(shadow_atlas, linear_sampler), pos.xy, 0.0).r;
	return mix(1.0 - omni_lights.data[li].shadow_opacity, 1.0, exp(min(0.0, (pos.z - depth)) / omni_lights.data[li].inv_radius * MEDIA_SHADOW_FADE));
}

float media_spot_shadow(uint li, vec3 p) {
	if (spot_lights.data[li].shadow_opacity <= 0.001) {
		return 1.0;
	}
	vec4 splane = spot_lights.data[li].shadow_matrix * vec4(p, 1.0);
	splane.z += spot_lights.data[li].shadow_bias;
	float safe_w = abs(splane.w) > 1e-6 ? splane.w : (splane.w >= 0.0 ? 1e-6 : -1e-6);
	splane /= safe_w;
	vec3 pos = vec3(splane.xy * spot_lights.data[li].atlas_rect.zw + spot_lights.data[li].atlas_rect.xy, splane.z);
	float depth = textureLod(sampler2D(shadow_atlas, linear_sampler), pos.xy, 0.0).r;
	float z_far = 1.0 / max(spot_lights.data[li].inv_radius, 1e-6);
	float z_near = min(0.025, z_far);
	float z_diff = z_far - z_near;
	float sample_dist = z_near * z_far / max(z_near + clamp(pos.z, 0.0, 1.0) * z_diff, 1e-6);
	float occluder_dist = z_near * z_far / max(z_near + clamp(depth, 0.0, 1.0) * z_diff, 1e-6);
	return mix(1.0 - spot_lights.data[li].shadow_opacity, 1.0, exp(min(0.0, occluder_dist - sample_dist) * MEDIA_SHADOW_FADE));
}

float media_area_shadow(uint li, vec3 p) {
	if (area_lights.data[li].shadow_opacity <= 0.001) {
		return 1.0;
	}
	vec4 uv_rect = area_lights.data[li].atlas_rect;
	float inv_center_range = area_lights.data[li].cone_attenuation;
	vec3 local_vert = (area_lights.data[li].shadow_matrix * vec4(p, 1.0)).xyz;
	float shadow_len = length(local_vert);
	vec3 shadow_sample = safe_normalize(local_vert);
	shadow_sample.z = 1.0 + abs(shadow_sample.z);
	vec3 pos = vec3(shadow_sample.xy / shadow_sample.z, shadow_len - area_lights.data[li].shadow_bias);
	pos.z *= inv_center_range;
	pos.z = 1.0 - pos.z;
	pos.xy = pos.xy * 0.5 + 0.5;
	pos.xy = uv_rect.xy + pos.xy * uv_rect.zw;
	float depth = textureLod(sampler2D(shadow_atlas, linear_sampler), pos.xy, 0.0).r;
	return mix(1.0 - area_lights.data[li].shadow_opacity, 1.0, exp(min(0.0, (pos.z - depth)) / inv_center_range * MEDIA_SHADOW_FADE));
}

vec3 media_area_light(uint li, vec3 p, vec3 ray_dir, MediumPoint mp) {
	float fog = area_lights.data[li].volumetric_fog_energy;
	if (fog <= MEDIA_FOG_ENERGY_MIN) {
		return vec3(0.0);
	}
	vec3 width = area_lights.data[li].area_width;
	vec3 height = area_lights.data[li].area_height;
	float width_len = length(width);
	float height_len = length(height);
	if (width_len < 1.0e-4 || height_len < 1.0e-4) {
		return vec3(0.0);
	}
	vec3 centre = area_lights.data[li].position;
	vec3 rel = p - centre;
	if (dot(area_lights.data[li].direction, rel) <= 0.0) {
		return vec3(0.0);
	}
	vec3 width_dir = width / width_len;
	vec3 height_dir = height / height_len;
	vec2 half_size = vec2(width_len, height_len) * 0.5;
	vec2 nearest = clamp(vec2(dot(rel, width_dir), dot(rel, height_dir)), -half_size, half_size);
	vec3 closest = centre + width_dir * nearest.x + height_dir * nearest.y;
	float d = max(length(closest - p), 1.0e-4);
	float inv_radius = area_lights.data[li].inv_radius;
	if (d * inv_radius >= 1.0) {
		return vec3(0.0);
	}
	float range_falloff = d * inv_radius;
	range_falloff *= range_falloff;
	range_falloff = max(1.0 - range_falloff * range_falloff, 0.0);
	float window = range_falloff * range_falloff * pow(d, 2.0 - area_lights.data[li].attenuation);
	if (window <= 0.0) {
		return vec3(0.0);
	}
	vec3 corners[4];
	corners[0] = centre - width * 0.5 - height * 0.5 - p;
	corners[1] = centre + width * 0.5 - height * 0.5 - p;
	corners[2] = centre + width * 0.5 + height * 0.5 - p;
	corners[3] = centre - width * 0.5 + height * 0.5 - p;
	float solid_angle = quad_solid_angle(corners);
	if (!(solid_angle > 0.0)) {
		return vec3(0.0);
	}
	float shadow = media_area_shadow(li, p);
	if (shadow <= 0.0) {
		return vec3(0.0);
	}
	vec3 l = safe_normalize(safe_normalize(corners[0]) + safe_normalize(corners[1]) + safe_normalize(corners[2]) + safe_normalize(corners[3]));
	vec3 color = area_lights.data[li].color;
	if (area_lights.data[li].projector_rect != vec4(0.0)) {
		float lod = log(2048.0 * d / sqrt(width_len * height_len)) / log(3.0);
		vec2 uv = (nearest + half_size) / (half_size * 2.0);
		color *= fetch_ltc_lod(vec2(1.0) - uv, area_lights.data[li].projector_rect, lod, area_lights.data[li].cone_angle, area_light_atlas, area_sampler);
	}
	return color * (solid_angle * window * shadow * fog) * media_scatter(mp, dot(l, ray_dir), media_optical_depth(p, closest), media_octaves(false));
}

const float MEDIA_GL_X[15] = float[](0.0, -0.57735027, 0.57735027, 0.0, -0.77459667, 0.77459667, -0.33998104, 0.33998104, -0.86113631, 0.86113631, 0.0, -0.53846931, 0.53846931, -0.90617985, 0.90617985);
const float MEDIA_GL_W[15] = float[](2.0, 1.0, 1.0, 0.88888889, 0.55555556, 0.55555556, 0.65214515, 0.65214515, 0.34785485, 0.34785485, 0.56888889, 0.47862867, 0.47862867, 0.23692689, 0.23692689);

vec2 media_lamp_node(vec4 p_arc, float p_x) {
	float a = p_arc.x + p_arc.y * p_x;
	return p_arc.w == 0.0 ? vec2(cos(a), sin(a)) : vec2(sin(a), p_arc.w * cos(a));
}

float media_lamp_window(float p_hr, float p_cos) {
	float q = p_hr / max(p_cos, 1.0e-30);
	q *= q;
	q = max(1.0 - q * q, 0.0);
	return q * q;
}

float media_lamp_segment(vec3 p_to_light, vec3 p_dir, vec2 p_seg, float p_size, float p_inv_range, uint p_nodes, out vec4 p_arc) {
	p_arc = vec4(0.0);
	float along = dot(p_to_light, p_dir);
	float core = params.lamp_min_radius > 0.0 ? max(p_size, params.lamp_min_radius) : 0.0;
	float h = max(length(p_to_light - along * p_dir), max(core, 1.0e-4));
	float hr = h * p_inv_range;
	if (hr >= 1.0 || p_seg.y <= p_seg.x) {
		return 0.0;
	}
	float reach = sqrt(1.0 - hr * hr) / p_inv_range;
	float x0 = clamp(p_seg.x - along, -reach, reach);
	float x1 = clamp(p_seg.y - along, -reach, reach);
	if (x1 <= x0) {
		return 0.0;
	}
	float span = atan(h * (x1 - x0), h * h + x0 * x1);
	if (x0 * x1 > 0.0) {
		p_arc = vec4(atan(h, max(abs(x0), abs(x1))) + 0.5 * span, 0.5 * span, hr, sign(x0));
	} else {
		p_arc = vec4(atan(x0, h) + 0.5 * span, 0.5 * span, hr, 0.0);
	}
	uint first = p_nodes * (p_nodes - 1u) / 2u;
	float window = 0.0;
	for (uint i = 0u; i < p_nodes; i++) {
		window += MEDIA_GL_W[first + i] * media_lamp_window(hr, media_lamp_node(p_arc, MEDIA_GL_X[first + i]).x);
	}
	return 0.5 * window * span / (h * (p_seg.y - p_seg.x));
}

vec3 media_lamp_phase(MediumPoint p_mp, vec4 p_arc, vec3 p_tau, uint p_octaves, uint p_nodes) {
	uint first = p_nodes * (p_nodes - 1u) / 2u;
	vec3 total = vec3(0.0);
	float weight = 0.0;
	for (uint i = 0u; i < p_nodes; i++) {
		vec2 node = media_lamp_node(p_arc, MEDIA_GL_X[first + i]);
		float w = MEDIA_GL_W[first + i] * media_lamp_window(p_arc.z, node.x);
		total += w * media_scatter(p_mp, -node.y, p_tau, p_octaves);
		weight += w;
	}
	return weight > 0.0 ? total / weight : media_scatter(p_mp, -media_lamp_node(p_arc, 0.0).y, p_tau, p_octaves);
}

uint media_cluster_slice(float p_z) {
	return uint(clamp((abs(p_z) / params.z_far) * 32.0, 0.0, 31.0));
}

vec3 media_lamps(vec3 p, vec3 ray_dir, vec2 p_seg, uint cluster_offset, MediumPoint mp, uint p_lamp_view, uint p_lamp_slot, vec3 p_lamp_local, MediaTauCell p_tau, inout float p_cull) {
	vec3 total = vec3(0.0);
	uint octaves = media_octaves(true);
	uint nodes = min(params.lamp_segment_nodes, 5u);
	float seg_reach = max(abs(p_seg.x), abs(p_seg.y));
	uint cluster_z = media_cluster_slice(p.z);
	uint z_first = nodes > 0u ? min(media_cluster_slice(p.z + ray_dir.z * p_seg.x), media_cluster_slice(p.z + ray_dir.z * p_seg.y)) : cluster_z;
	uint z_last = nodes > 0u ? max(media_cluster_slice(p.z + ray_dir.z * p_seg.x), media_cluster_slice(p.z + ray_dir.z * p_seg.y)) : cluster_z;
	uint kinds = params.area_scale > 0.0 ? 3u : 2u;
	bool traced = params.lamp_rays > 0u && p_lamp_slot != MEDIA_EMPTY_SLOT;
	bool picked = traced || p_tau.valid;
	for (uint kind = 0u; kind < kinds; kind++) {
		if ((kind == 0u && params.omni_count == 0u) || (kind == 1u && params.spot_count == 0u)) {
			continue;
		}
		uint base = cluster_offset + kind * params.cluster_type_size;
		uint item_min = 0u;
		uint item_max = 0u;
		if (cluster_z < z_first || cluster_z > z_last) {
			uint z_from;
			uint z_to;
			cluster_get_item_range(base + params.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, z_from, z_to);
		}
		for (uint z = z_first; z <= z_last; z++) {
			uint z_min;
			uint z_max;
			uint z_from;
			uint z_to;
			cluster_get_item_range(base + params.max_cluster_element_count_div_32 + z, z_min, z_max, z_from, z_to);
			if (z_max > z_min) {
				bool empty = item_max <= item_min;
				item_min = empty ? z_min : min(item_min, z_min);
				item_max = empty ? z_max : max(item_max, z_max);
			}
		}
		uint item_from = item_min >> 5u;
		uint item_to = (item_max == 0u) ? 0u : ((item_max - 1u) >> 5u) + 1u;
		for (uint i = item_from; i < item_to; i++) {
			uint mask = cluster_buffer.data[base + i] & cluster_get_range_clip_mask(i, item_min, item_max);
			while (mask != 0u) {
				uint bit = findMSB(mask);
				mask &= ~(1u << bit);
				uint li = 32u * i + bit;
				if (kind == 2u) {
					total += media_area_light(li, p, ray_dir, mp) * params.area_scale;
					continue;
				}
				float fog = kind == 0u ? omni_lights.data[li].volumetric_fog_energy : spot_lights.data[li].volumetric_fog_energy;
				vec3 light_pos = kind == 0u ? omni_lights.data[li].position : spot_lights.data[li].position;
				float inv_radius = kind == 0u ? omni_lights.data[li].inv_radius : spot_lights.data[li].inv_radius;
				vec3 to_light = light_pos - p;
				float d = length(to_light);
				float size = kind == 0u ? omni_lights.data[li].size : spot_lights.data[li].size;
				float decay = kind == 0u ? omni_lights.data[li].attenuation : spot_lights.data[li].attenuation;
				bool segment = nodes > 0u && decay == 2.0;
				if ((segment ? d - seg_reach : d) * inv_radius >= 1.0 || fog <= MEDIA_FOG_ENERGY_MIN) {
					continue;
				}
				vec3 l = to_light / max(d, 1.0e-4);
				vec4 arc = vec4(0.0);
				float attenuation = segment ? media_lamp_segment(to_light, ray_dir, p_seg, size, inv_radius, nodes, arc) : media_lamp_falloff(d, size, inv_radius, decay);
				vec3 color;
				if (kind == 0u) {
					color = omni_lights.data[li].color;
				} else {
					float cone_angle = spot_lights.data[li].cone_angle;
					float scos = max(dot(-l, spot_lights.data[li].direction), cone_angle);
					float spot_rim = max(0.0001, (1.0 - scos) / max(1.0 - cone_angle, 1.0e-5));
					attenuation *= 1.0 - pow(spot_rim, spot_lights.data[li].cone_attenuation);
					color = spot_lights.data[li].color;
				}
				if (attenuation <= 0.0) {
					continue;
				}
				float cos_l = dot(l, ray_dir);
				vec3 scatter_max = segment ? media_lamp_phase(mp, arc, vec3(0.0), octaves, nodes) : media_scatter(mp, cos_l, vec3(0.0), octaves);
				float bound = max3(abs(mp.sigma_s * color * (attenuation * fog) * scatter_max));
				if (bound <= p_cull) {
					p_cull -= bound;
					continue;
				}
				uint k = picked ? media_pick_index(kind == 0u ? li : (li | MEDIA_LAMP_SPOT), p_lamp_view) : MEDIA_LAMP_SLOTS;
				float shadow = traced ? media_traced_visibility(k, p_lamp_slot, p_lamp_local) : -1.0;
				if (shadow < 0.0) {
					shadow = kind == 0u ? media_omni_shadow(li, p) : media_spot_shadow(li, p);
				}
				if (shadow <= 0.0) {
					continue;
				}
				vec3 tau = p_tau.valid && k < MEDIA_LAMP_SLOTS && d > p_tau.near ? media_tau_lerp(p_tau, k) : media_optical_depth(p, light_pos);
				total += color * (attenuation * shadow * fog) * (octaves == 1u ? scatter_max * exp(-tau) : segment ? media_lamp_phase(mp, arc, tau, octaves, nodes)
																												   : media_scatter(mp, cos_l, tau, octaves));
			}
		}
	}
	return total;
}

vec3 media_sun_shadow(uint i, vec3 p) {
	vec3 shadow = vec3(1.0);
	if (directional_lights.data[i].shadow_opacity > 0.001) {
		float depth_z = directional_zone_depth(directional_lights.data[i].fade_by_distance, p);
		float fade = smoothstep(-directional_lights.data[i].fade_from, -directional_lights.data[i].fade_to, depth_z);
		if (fade < 1.0) {
			vec4 v = vec4(p, 1.0);
			vec4 coord;
			float z_range;
			if (depth_z < directional_lights.data[i].shadow_split_offsets.x || directional_lights.data[i].shadow_split_offsets.y <= 0.0) {
				coord = directional_lights.data[i].shadow_matrix1 * v;
				z_range = directional_lights.data[i].shadow_z_range.x;
			} else if (depth_z < directional_lights.data[i].shadow_split_offsets.y || directional_lights.data[i].shadow_split_offsets.z <= 0.0) {
				coord = directional_lights.data[i].shadow_matrix2 * v;
				z_range = directional_lights.data[i].shadow_z_range.y;
			} else if (depth_z < directional_lights.data[i].shadow_split_offsets.z || directional_lights.data[i].shadow_split_offsets.w <= 0.0) {
				coord = directional_lights.data[i].shadow_matrix3 * v;
				z_range = directional_lights.data[i].shadow_z_range.z;
			} else {
				coord = directional_lights.data[i].shadow_matrix4 * v;
				z_range = directional_lights.data[i].shadow_z_range.w;
			}
			coord /= coord.w;
			float depth = textureLod(sampler2D(directional_shadow_atlas, linear_sampler), coord.xy, 0.0).r;
			float lit = exp(min(0.0, coord.z - depth) * z_range * MEDIA_SUN_SHADOW_FADE);
			lit = mix(lit, 1.0, fade);
			shadow = vec3(mix(1.0 - directional_lights.data[i].shadow_opacity, 1.0, lit));
		}
	}
	if (directional_lights.data[i].cloud_shadow_strength > 0.0 && max3(shadow) > 0.0) {
		float below = clamp(-dot(directional_lights.data[i].cloud_shadow_plane, vec4(p, 1.0)), 0.0, 1.0);
		if (below > 0.0) {
			vec2 cloud_uv = vec2(dot(directional_lights.data[i].cloud_shadow_u.xyz, p), dot(directional_lights.data[i].cloud_shadow_v.xyz, p)) + vec2(directional_lights.data[i].cloud_shadow_u.w, directional_lights.data[i].cloud_shadow_v.w);
			float cloud = pow(textureLod(sampler2D(cloud_shadow_textures[i], cloud_shadow_sampler), cloud_uv, 0.0).r, directional_lights.data[i].cloud_shadow_exponent);
			shadow *= mix(1.0, cloud, directional_lights.data[i].cloud_shadow_strength * below);
		}
	}
	return shadow;
}

vec3 media_sun(vec3 p, vec3 ray_dir, MediumPoint mp, MediaTauCell p_tau, inout float p_cull) {
	vec3 total = vec3(0.0);
	uint octaves = media_octaves(true);
	for (uint i = 0u; i < params.directional_light_count; i++) {
		float energy = directional_lights.data[i].energy;
		if (energy <= 0.0) {
			continue;
		}
		vec3 l = directional_lights.data[i].direction;
		vec3 shadow = media_sun_shadow(i, p);
		if (max3(shadow) <= 0.0) {
			continue;
		}
		float cos_l = dot(l, ray_dir);
		vec3 scatter_max = media_scatter(mp, cos_l, vec3(0.0), octaves);
		float bound = max3(abs(mp.sigma_s * directional_lights.data[i].color * (energy * params.sun_scale) * shadow * scatter_max));
		if (bound <= p_cull) {
			p_cull -= bound;
			continue;
		}
		vec3 tau = i == 0u && p_tau.valid ? media_tau_lerp(p_tau, MEDIA_TAU_SUN) : media_optical_depth(p, p + l * MEDIA_SUN_REACH);
		total += directional_lights.data[i].color * energy * shadow * (octaves == 1u ? scatter_max * exp(-tau) : media_scatter(mp, cos_l, tau, octaves));
	}
	return total * params.sun_scale;
}

vec4 media_fog(vec3 p_view, vec2 p_uv, float p_aerial_vis) {
	vec4 fog = vec4(0.0, 0.0, 0.0, 1.0);
	if ((params.flags & (MEDIA_FLAG_FOG | MEDIA_FLAG_AERIAL | MEDIA_FLAG_VOLUMETRIC_FOG)) == 0u) {
		return fog;
	}
	float dist = length(p_view);
	if ((params.flags & MEDIA_FLAG_FOG) != 0u) {
		float amount;
		if ((params.flags & MEDIA_FLAG_DEPTH_FOG) != 0u) {
			float fog_z = smoothstep(params.fog_depth_begin, params.fog_depth_end, dist);
			amount = pow(fog_z, params.fog_depth_curve) * params.fog_light_color.w;
		} else {
			amount = 1.0 - exp(min(0.0, -dist * params.fog_light_color.w));
		}
		if (abs(params.fog_height_density) >= 0.0001) {
			float y = (params.view_to_world * vec4(p_view, 1.0)).y;
			float vfog_amount = 1.0 - exp(min(0.0, (y - params.fog_height) * params.fog_height_density));
			amount = max(vfog_amount, amount);
		}
		fog = vec4(params.fog_light_color.rgb * amount, 1.0 - amount);
	}
	if ((params.flags & MEDIA_FLAG_AERIAL) != 0u) {
		vec3 uvw = vec3(p_uv, dist * params.aerial_inv_distance);
		vec4 aerial = textureLod(sampler3D(aerial_perspective_texture, linear_sampler), uvw, 0.0);
		float slices = float(textureSize(sampler3D(aerial_perspective_texture, linear_sampler), 0).z);
		float aerial_vis = mix(p_aerial_vis, 1.0, smoothstep(20.0, 96.0, dist));
		aerial = mix(vec4(0.0, 0.0, 0.0, 1.0), aerial, clamp(uvw.z * slices * 2.0, 0.0, 1.0) * aerial_vis);
		fog = vec4(aerial.rgb * params.aerial_exposure * fog.a + fog.rgb, aerial.a * fog.a);
	}
	if ((params.flags & MEDIA_FLAG_VOLUMETRIC_FOG) != 0u) {
		vec3 fog_pos = vec3(p_uv, -p_view.z * params.vol_fog_inv_length);
		vec4 volumetric = vec4(0.0, 0.0, 0.0, 1.0);
		if (fog_pos.z >= 0.0) {
			if (fog_pos.z < 1.0) {
				fog_pos.z = pow(fog_pos.z, params.vol_fog_detail_spread);
			}
			volumetric = textureLod(sampler3D(volumetric_fog_texture, linear_sampler), fog_pos, 0.0);
		}
		if ((params.flags & (MEDIA_FLAG_FOG | MEDIA_FLAG_AERIAL)) != 0u) {
			fog = vec4(fog.rgb * volumetric.a + volumetric.rgb, fog.a * volumetric.a);
		} else {
			fog = volumetric;
		}
	}
	if (textureLod(sampler2DArray(water_fog_mask, nearest_sampler), vec3(p_uv, 0.0), 0.0).r > 0.5) {
		fog = vec4(0.0, 0.0, 0.0, 1.0);
	}
	return fog;
}

#ifdef MODE_MULTISCATTER

#define MEDIA_MS_VACUUM 0.05
#define MEDIA_MS_EXTRAPOLATION 2.131
#define MEDIA_MS_SOR 1.5

void media_tau_put(uint p_at, vec3 p_tau) {
	vec3 tau = min(p_tau, vec3(MEDIA_TAU_MAX));
	lamp_tau.data[p_at] = uvec2(packHalf2x16(tau.rg), packHalf2x16(vec2(tau.b, 0.0)));
}

void media_tau_store(vec3 p, uint p_v, uint p_at, float p_reach) {
	uint base = p_v * MEDIA_LAMP_STRIDE;
	for (uint k = 0u; k < MEDIA_LAMP_SLOTS; k++) {
		uint key = lamp_picks.data[base + k];
		vec3 tau = vec3(0.0);
		if (key != MEDIA_LAMP_NONE) {
			uint li = key & ~MEDIA_LAMP_SPOT;
			bool spot = (key & MEDIA_LAMP_SPOT) != 0u;
			vec3 lamp = spot ? spot_lights.data[li].position : omni_lights.data[li].position;
			float inv_radius = spot ? spot_lights.data[li].inv_radius : omni_lights.data[li].inv_radius;
			if (max(distance(lamp, p) - p_reach, 0.0) * inv_radius < 1.0) {
				tau = media_optical_depth_of(p, lamp, k);
			}
		}
		media_tau_put(p_at + k, tau);
	}
	vec3 sun = vec3(0.0);
	if (params.directional_light_count > 0u && directional_lights.data[0].energy > 0.0) {
		sun = media_optical_depth_of(p, p + directional_lights.data[0].direction * MEDIA_SUN_REACH, MEDIA_TAU_SUN);
	}
	media_tau_put(p_at + MEDIA_TAU_SUN, sun);
}

vec3 media_ms_light(vec3 p, uint p_v, uint p_slot, vec3 p_local, float p_delta, uint p_at) {
	vec3 total = vec3(0.0);
	uint base = p_v * MEDIA_LAMP_STRIDE;
	for (uint k = 0u; k < MEDIA_LAMP_SLOTS; k++) {
		uint key = lamp_picks.data[base + k];
		if (key == MEDIA_LAMP_NONE) {
			continue;
		}
		uint li = key & ~MEDIA_LAMP_SPOT;
		bool spot = (key & MEDIA_LAMP_SPOT) != 0u;
		LightData light = spot ? spot_lights.data[li] : omni_lights.data[li];
		vec3 to_light = light.position - p;
		float d2 = dot(to_light, to_light);
		if (d2 * light.inv_radius * light.inv_radius >= 1.0) {
			continue;
		}
		float d = sqrt(d2);
		vec3 l = to_light * (1.0 / max(d, 1.0e-4));
		float attenuation = media_lamp_falloff(d, light.size, light.inv_radius, light.attenuation);
		if (spot) {
			float scos = max(dot(-l, light.direction), light.cone_angle);
			float spot_rim = max(0.0001, (1.0 - scos) / max(1.0 - light.cone_angle, 1.0e-5));
			attenuation *= 1.0 - pow(spot_rim, light.cone_attenuation);
		}
		if (attenuation <= 0.0) {
			continue;
		}
		float shadow = params.lamp_rays > 0u ? media_traced_visibility(k, p_slot, p_local) : -1.0;
		if (shadow < 0.0) {
			shadow = spot ? media_spot_shadow(li, p) : media_omni_shadow(li, p);
		}
		if (shadow <= 0.0) {
			continue;
		}
		total += light.color * (attenuation * shadow * light.volumetric_fog_energy) * exp(-p_delta * media_tau(p_at + k));
	}
	vec3 sun = vec3(0.0);
	for (uint i = 0u; i < params.directional_light_count; i++) {
		float energy = directional_lights.data[i].energy;
		if (energy <= 0.0) {
			continue;
		}
		vec3 shadow = media_sun_shadow(i, p);
		if (max3(shadow) <= 0.0) {
			continue;
		}
		vec3 tau = i == 0u ? media_tau(p_at + MEDIA_TAU_SUN) : media_optical_depth(p, p + directional_lights.data[i].direction * MEDIA_SUN_REACH);
		sun += directional_lights.data[i].color * energy * shadow * exp(-p_delta * tau);
	}
	return total + sun * params.sun_scale;
}

struct MediaMsGrid {
	uint index;
	uint n;
	uint count;
	uint base;
	uint source;
	vec3 h;
	mat3 to_view;
	vec3 box_origin;
	vec2 moments;
	float delta;
	float min_h;
	float reach;
};

MediaMsGrid media_ms_grid_of(uint p_v, MediaViewInstance p_vi, MediumParams p_m) {
	MediaMsGrid g;
	g.index = uint(p_vi.extent.w);
	g.n = params.ms_grid & 0xFFu;
	g.count = g.n * g.n * g.n;
	g.base = p_v * g.count;
	g.source = (params.atlas_bricks.w + p_v) * g.count;
	g.h = p_vi.extent.xyz / float(g.n);
	g.to_view = inverse(transpose(mat3(p_vi.view_to_box_x.xyz, p_vi.view_to_box_y.xyz, p_vi.view_to_box_z.xyz)));
	g.box_origin = vec3(p_vi.view_to_box_x.w, p_vi.view_to_box_y.w, p_vi.view_to_box_z.w);
	g.moments = medium_moments(p_m);
	g.delta = 1.0 - clamp(medium_luminance(p_m.sigma_s.rgb) / max(medium_luminance(p_m.sigma_s.rgb + p_m.sigma_a.rgb), 1.0e-12), 0.0, 1.0) * g.moments.y;
	g.min_h = min(g.h.x, min(g.h.y, g.h.z));
	g.reach = length(g.h);
	return g;
}

bool media_ms_lit(uint p_v) {
	bool lit = params.directional_light_count > 0u;
	for (uint k = 0u; k < MEDIA_LAMP_SLOTS && !lit; k++) {
		lit = lamp_picks.data[p_v * MEDIA_LAMP_STRIDE + k] != MEDIA_LAMP_NONE;
	}
	return lit;
}

#ifdef MEDIA_MS_INIT
void media_tau_gather(uint p_v, MediaMsGrid p_g, uint p_t) {
	uint size = gl_WorkGroupSize.x;
	for (uint i = p_t; i < MEDIA_NEAR_WORDS + 8u; i += size) {
		media_tau_near[i] = 0u;
	}
	memoryBarrierShared();
	barrier();
	uint n = p_g.n;
	uint c0 = min(gl_WorkGroupID.y * size, p_g.count - 1u);
	uvec3 lo = media_unlinear(c0, uvec3(n));
	uvec3 hi = media_unlinear(min(c0 + size, p_g.count) - 1u, uvec3(n));
	if (lo.z != hi.z) {
		lo.xy = uvec2(0u);
		hi.xy = uvec2(n - 1u);
	} else if (lo.y != hi.y) {
		lo.x = 0u;
		hi.x = n - 1u;
	}
	vec3 centre = p_g.to_view * ((vec3(lo + hi) + 1.0) * 0.5 * p_g.h - p_g.box_origin);
	vec3 a = p_g.to_view[0] * (float(hi.x - lo.x) * 0.5 * p_g.h.x);
	vec3 b = p_g.to_view[1] * (float(hi.y - lo.y) * 0.5 * p_g.h.y);
	vec3 c = p_g.to_view[2] * (float(hi.z - lo.z) * 0.5 * p_g.h.z);
	float spread = max(max(length(a + b + c), length(a + b - c)), max(length(a - b + c), length(b + c - a)));
	uint count = params.atlas_bricks.w;
	for (uint i = p_t; i < count * (MEDIA_NEAR_ALL + 1u); i += size) {
		uint v = i / (MEDIA_NEAR_ALL + 1u);
		uint k = i % (MEDIA_NEAR_ALL + 1u);
		if (k < MEDIA_NEAR_ALL) {
			vec3 to = vec3(0.0);
			if (k == MEDIA_TAU_SUN) {
				if (params.directional_light_count == 0u) {
					continue;
				}
				to = directional_lights.data[0].direction * MEDIA_SUN_REACH;
			} else {
				uint key = lamp_picks.data[p_v * MEDIA_LAMP_STRIDE + k];
				if (key == MEDIA_LAMP_NONE) {
					continue;
				}
				uint li = key & ~MEDIA_LAMP_SPOT;
				to = ((key & MEDIA_LAMP_SPOT) != 0u ? spot_lights.data[li].position : omni_lights.data[li].position) - centre;
			}
			float len = length(to);
			vec3 dir = to / max(len, 1.0e-5);
			vec4 bound = view_instances.data[v].bound;
			vec3 to_centre = bound.xyz - centre;
			vec3 off = to_centre - dir * clamp(dot(to_centre, dir), 0.0, len);
			if (length(off) > bound.w * 1.001 + spread * 1.001 + 0.02) {
				continue;
			}
		}
		atomicOr(media_tau_near[k * 8u + (v >> 5u)], 1u << (v & 31u));
	}
	memoryBarrierShared();
	barrier();
}
#endif

void media_ms_cell(uint p_v, MediaMsGrid p_g, MediumParams p_m, uint p_c) {
	vec3 centre = (vec3(media_unlinear(p_c, uvec3(p_g.n))) + 0.5) * p_g.h;
	vec3 at_view = p_g.to_view * (centre - p_g.box_origin);
	uint at = (p_g.base + p_c) * MEDIA_TAU_SLOTS;
	media_tau_store(at_view, p_v, at, p_g.reach);
	float rho = 0.0;
	float voxel = instances.data[p_g.index].origin_voxel.w;
	uvec4 bricks = instances.data[p_g.index].bricks;
	for (uint sub = 0u; sub < 8u; sub += 4u) {
		vec3 corners[4];
		for (uint i = 0u; i < 4u; i++) {
			corners[i] = centre + (vec3(media_sub_coord(sub + i)) - 0.5) * 0.5 * p_g.h;
		}
		vec4 part = media_density_of_four(voxel, bricks, corners);
		rho = rho + part.x + part.y + part.z + part.w;
	}
	rho *= 0.125;
	vec3 s = p_m.sigma_s.rgb * rho;
	float absorb = medium_luminance(p_m.sigma_a.rgb) * rho;
	float sig_tr = medium_luminance(s) * (1.0 - p_g.moments.x) + absorb;
	bool medium = sig_tr * p_g.min_h > MEDIA_MS_VACUUM;
	vec3 q = vec3(0.0);
	if (medium) {
		uint slot;
		vec3 local;
		media_sample_slot(p_g.index, centre, slot, local);
		q = s * (1.0 - p_g.moments.y) * media_ms_light(at_view, p_v, slot, local, p_g.delta, at);
	}
	ms_grid.data[p_g.source + p_c] = vec4(q, medium ? absorb : -1.0);
	ms_grid.data[p_g.base + p_c] = vec4(0.0, 0.0, 0.0, medium ? 1.0 / (3.0 * sig_tr) : 0.0);
}

#ifdef MEDIA_MS_SOLVE
shared vec4 media_ms_shared[MEDIA_MS_SHARED_CELLS];
shared uint media_ms_any;
#endif

vec4 media_ms_get(MediaMsGrid p_g, bool p_shared, uint p_c) {
#ifdef MEDIA_MS_SOLVE
	if (p_shared) {
		return media_ms_shared[p_c];
	}
#endif
	return ms_grid.data[p_g.base + p_c];
}

void media_ms_set(MediaMsGrid p_g, bool p_shared, uint p_c, vec4 p_value) {
#ifdef MEDIA_MS_SOLVE
	if (p_shared) {
		media_ms_shared[p_c] = p_value;
		return;
	}
#endif
	ms_grid.data[p_g.base + p_c] = p_value;
}

void media_ms_sync() {
#ifdef MEDIA_MS_SOLVE
	memoryBarrierShared();
#endif
	memoryBarrierBuffer();
	barrier();
}

bool media_ms_medium(MediaMsGrid p_g, bool p_shared, uint p_c) {
#ifdef MEDIA_MS_SOLVE
	if (p_shared) {
		return media_ms_shared[p_c].w > 0.0;
	}
#endif
	return ms_grid.data[p_g.source + p_c].w >= 0.0;
}

#ifdef MEDIA_MS_SOLVE
#define MEDIA_MS_OWN ((MEDIA_MS_SHARED_CELLS + 2 * MEDIA_GRID_THREADS - 1) / (2 * MEDIA_GRID_THREADS))

uint media_ms_coloured(uint p_j, uint p_n, uint p_colour) {
	uint c = 2u * p_j;
	uint row = c / p_n;
	return c + ((p_n & 1u) != 0u ? p_colour : (row % p_n + row / p_n + p_colour) & 1u);
}

void media_ms_sweep(MediaMsGrid p_g, uint p_t, uint p_iterations, vec3 p_inv_h2) {
	uint own_cell[2 * MEDIA_MS_OWN];
	vec4 own_source[2 * MEDIA_MS_OWN];
	vec3 own_below[2 * MEDIA_MS_OWN];
	vec3 own_above[2 * MEDIA_MS_OWN];
	uvec3 hop = uvec3(1u, p_g.n, p_g.n * p_g.n);
	bool lit = false;
	for (int i = 0; i < 2 * MEDIA_MS_OWN; i++) {
		own_cell[i] = 0xFFFFFFFFu;
		own_source[i] = vec4(0.0);
		own_below[i] = vec3(0.0);
		own_above[i] = vec3(0.0);
		uint c = media_ms_coloured(p_t + uint(i % MEDIA_MS_OWN) * gl_WorkGroupSize.x, p_g.n, uint(i / MEDIA_MS_OWN));
		if (c >= p_g.count) {
			continue;
		}
		float here = media_ms_shared[c].w;
		if (here <= 0.0) {
			continue;
		}
		vec4 src = ms_grid.data[p_g.source + c];
		uvec3 cell = media_unlinear(c, uvec3(p_g.n));
		float diag = src.w;
		for (int axis = 0; axis < 3; axis++) {
			float open_side = here / (p_g.h[axis] * (0.5 * p_g.h[axis] + MEDIA_MS_EXTRAPOLATION * here));
			bool has_below = cell[axis] > 0u;
			bool has_above = cell[axis] + 1u < p_g.n;
			float below = media_ms_shared[has_below ? c - hop[axis] : c].w;
			float above = media_ms_shared[has_above ? c + hop[axis] : c].w;
			float k_below = has_below && below > 0.0 ? 2.0 * here * below / (here + below) * p_inv_h2[axis] : 0.0;
			float k_above = has_above && above > 0.0 ? 2.0 * here * above / (here + above) * p_inv_h2[axis] : 0.0;
			diag += has_below && below > 0.0 ? k_below : open_side;
			diag += has_above && above > 0.0 ? k_above : open_side;
			own_below[i][axis] = k_below;
			own_above[i][axis] = k_above;
		}
		own_cell[i] = c;
		own_source[i] = vec4(src.rgb, 1.0 / max(diag, 1.0e-12));
		lit = lit || any(greaterThan(src.rgb, vec3(0.0)));
	}
	if (lit) {
		atomicOr(media_ms_any, 1u);
	}
	memoryBarrierShared();
	barrier();
	if (media_ms_any == 0u) {
		return;
	}

	for (uint it = 0u; it < p_iterations; it++) {
		for (int colour = 0; colour < 2; colour++) {
			for (int s = 0; s < MEDIA_MS_OWN; s++) {
				int at = colour * MEDIA_MS_OWN + s;
				uint c = own_cell[at];
				if (c == 0xFFFFFFFFu) {
					continue;
				}
				vec4 src = own_source[at];
				vec3 below = own_below[at];
				vec3 above = own_above[at];
				uvec3 lo = c - mix(uvec3(0u), hop, greaterThan(below, vec3(0.0)));
				uvec3 hi = c + mix(uvec3(0u), hop, greaterThan(above, vec3(0.0)));
				vec3 sum = src.rgb;
				sum += below.x * media_ms_shared[lo.x].rgb;
				sum += above.x * media_ms_shared[hi.x].rgb;
				sum += below.y * media_ms_shared[lo.y].rgb;
				sum += above.y * media_ms_shared[hi.y].rgb;
				sum += below.z * media_ms_shared[lo.z].rgb;
				sum += above.z * media_ms_shared[hi.z].rgb;
				media_ms_shared[c].rgb = max(mix(media_ms_shared[c].rgb, sum * src.w, MEDIA_MS_SOR), vec3(0.0));
			}
			memoryBarrierShared();
			barrier();
		}
	}
}
#endif

void media_ms_solve(MediaMsGrid p_g, uint p_t) {
	uint stride = gl_WorkGroupSize.x;
#ifdef MEDIA_MS_SOLVE
	bool in_shared = p_g.count <= MEDIA_MS_SHARED_CELLS;
	if (p_t == 0u) {
		media_ms_any = 0u;
	}
	if (in_shared) {
		for (uint c = p_t; c < p_g.count; c += stride) {
			media_ms_shared[c] = ms_grid.data[p_g.base + c];
		}
	}
#else
	const bool in_shared = false;
#endif
	media_ms_sync();

	uint iterations = (params.ms_grid >> 8u) & 0xFFu;
	vec3 inv_h2 = 1.0 / (p_g.h * p_g.h);
#ifdef MEDIA_MS_SOLVE
	if (in_shared) {
		media_ms_sweep(p_g, p_t, iterations, inv_h2);
		iterations = 0u;
	}
#endif
	for (uint it = 0u; it < iterations; it++) {
		for (uint colour = 0u; colour < 2u; colour++) {
			for (uint c = p_t; c < p_g.count; c += stride) {
				uvec3 cell = media_unlinear(c, uvec3(p_g.n));
				if (((cell.x + cell.y + cell.z) & 1u) != colour) {
					continue;
				}
				vec4 here = media_ms_get(p_g, in_shared, c);
				if (here.w <= 0.0) {
					continue;
				}
				vec4 src = ms_grid.data[p_g.source + c];
				vec3 sum = src.rgb;
				float diag = src.w;
				for (uint face = 0u; face < 6u; face++) {
					uint axis = face >> 1u;
					ivec3 nb = ivec3(cell);
					nb[axis] += (face & 1u) == 0u ? -1 : 1;
					vec4 other = nb[axis] >= 0 && nb[axis] < int(p_g.n) ? media_ms_get(p_g, in_shared, media_linear(uvec3(nb), uvec3(p_g.n))) : vec4(0.0);
					if (other.w > 0.0) {
						float k = 2.0 * here.w * other.w / (here.w + other.w) * inv_h2[axis];
						sum += k * other.rgb;
						diag += k;
					} else {
						diag += here.w / (p_g.h[axis] * (0.5 * p_g.h[axis] + MEDIA_MS_EXTRAPOLATION * here.w));
					}
				}
				media_ms_set(p_g, in_shared, c, vec4(max(mix(here.rgb, sum / max(diag, 1.0e-12), MEDIA_MS_SOR), vec3(0.0)), here.w));
			}
			media_ms_sync();
		}
	}

	for (uint c = p_t; c < p_g.count; c += stride) {
		if (media_ms_medium(p_g, in_shared, c)) {
			continue;
		}
		uvec3 cell = media_unlinear(c, uvec3(p_g.n));
		vec4 ghost = vec4(0.0);
		float sides = 0.0;
		for (uint face = 0u; face < 6u; face++) {
			uint axis = face >> 1u;
			ivec3 nb = ivec3(cell);
			nb[axis] += (face & 1u) == 0u ? -1 : 1;
			if (nb[axis] < 0 || nb[axis] >= int(p_g.n)) {
				continue;
			}
			uint j = media_linear(uvec3(nb), uvec3(p_g.n));
			if (!media_ms_medium(p_g, in_shared, j)) {
				continue;
			}
			vec4 o = media_ms_get(p_g, in_shared, j);
			ghost += vec4(o.rgb * max(1.0 - p_g.h[axis] / (0.5 * p_g.h[axis] + MEDIA_MS_EXTRAPOLATION * o.w), 0.0), o.w);
			sides += 1.0;
		}
		if (sides > 0.0) {
			ghost /= sides;
			media_ms_set(p_g, in_shared, c, vec4(ghost.rgb, in_shared ? -ghost.w : ghost.w));
		}
	}

#ifdef MEDIA_MS_SOLVE
	if (in_shared) {
		media_ms_sync();
		for (uint c = p_t; c < p_g.count; c += stride) {
			ms_grid.data[p_g.base + c] = vec4(media_ms_shared[c].rgb, abs(media_ms_shared[c].w));
		}
	}
#endif
}

void main() {
	uint v = gl_WorkGroupID.x;
	uint t = gl_LocalInvocationIndex;
	if (v >= params.atlas_bricks.w) {
		return;
	}
	MediaViewInstance vi = view_instances.data[v];
	if ((vi.flags.x & MEDIA_VIEW_IN_FRUSTUM) == 0u) {
		return;
	}
	MediumParams m = instances.data[uint(vi.extent.w)].medium;
	MediaMsGrid g = media_ms_grid_of(v, vi, m);
	bool lit = media_ms_lit(v);
#if defined(MEDIA_MS_INIT)
	uint c = gl_WorkGroupID.y * gl_WorkGroupSize.x + t;
	if (lit) {
		media_tau_gather(v, g, t);
	}
	if (c >= g.count) {
		return;
	}
	if (!lit) {
		ms_grid.data[g.base + c] = vec4(0.0);
		return;
	}
	media_ms_cell(v, g, m, c);
#elif defined(MEDIA_MS_SOLVE)
	if (!lit) {
		return;
	}
	media_ms_solve(g, t);
#else
	if (!lit) {
		for (uint c = t; c < g.count; c += gl_WorkGroupSize.x) {
			ms_grid.data[g.base + c] = vec4(0.0);
		}
		return;
	}
	for (uint c = t; c < g.count; c += gl_WorkGroupSize.x) {
		media_ms_cell(v, g, m, c);
	}
	media_ms_solve(g, t);
#endif
}
#else

vec4 media_ms_sample(uint p_v, uint p_n, vec3 p_u) {
	vec3 u = clamp(p_u, vec3(0.0), vec3(float(p_n) - 1.0));
	uvec3 c0 = min(uvec3(u), uvec3(p_n - 2u));
	vec3 f = u - vec3(c0);
	uint i000 = p_v * p_n * p_n * p_n + media_linear(c0, uvec3(p_n));
	uint sz = p_n * p_n;
	vec4 y0 = mix(mix(ms_grid.data[i000], ms_grid.data[i000 + 1u], f.x), mix(ms_grid.data[i000 + p_n], ms_grid.data[i000 + p_n + 1u], f.x), f.y);
	vec4 y1 = mix(mix(ms_grid.data[i000 + sz], ms_grid.data[i000 + sz + 1u], f.x), mix(ms_grid.data[i000 + sz + p_n], ms_grid.data[i000 + sz + p_n + 1u], f.x), f.y);
	return mix(y0, y1, f.z);
}

vec3 media_ms_radiance(uint p_v, vec3 p_box, vec3 p_size, vec3 p_dir_box, float p_g) {
	uint n = params.ms_grid & 0xFFu;
	vec3 to_grid = float(n) / p_size;
	vec3 u = p_box * to_grid - 0.5;
	vec4 value = media_ms_sample(p_v, n, u);
	if (p_g == 0.0 || value.w == 0.0 || value.rgb == vec3(0.0)) {
		return value.rgb * MEDIUM_INV_4PI;
	}
	float max_to_grid = max(to_grid.x, max(to_grid.y, to_grid.z));
	float half_step = 0.5 / max_to_grid;
	vec3 du = p_dir_box * to_grid * half_step;
	vec3 slope = (media_ms_sample(p_v, n, u + du).rgb - media_ms_sample(p_v, n, u - du).rgb) * max_to_grid;
	vec3 flux = clamp(-3.0 * value.w * slope, -value.rgb, value.rgb);
	return (value.rgb + p_g * flux) * MEDIUM_INV_4PI;
}

vec3 media_pixel_point(ivec2 p_pixel, out float r_depth) {
	r_depth = texelFetch(sampler2D(depth_texture, nearest_sampler), p_pixel, 0).r;
	vec2 uv = (vec2(p_pixel) + 0.5) * params.pixel_size;
	vec4 h = params.inv_projection * vec4(uv * 2.0 - 1.0, max(r_depth, 1.0e-7), 1.0);
	return h.xyz / h.w;
}

#define MEDIA_REACTIVE_KNEE 0.04
#ifdef MEDIA_NO_REACTIVE
#define MEDIA_REACTIVE_Q 0u
#else
#define MEDIA_REACTIVE_Q ((params.detail_config >> 16u) & 0xffu)
#endif

shared uint s_tile_mask[8];
shared uint s_tile_any;

void media_tile_cull(vec2 p_min_uv, vec2 p_max_uv) {
	uint lid = gl_LocalInvocationIndex;
	if (lid < 8u) {
		s_tile_mask[lid] = 0u;
	}
	if (lid == 0u) {
		s_tile_any = 0u;
	}
	memoryBarrierShared();
	barrier();
	uint count = params.atlas_bricks.w;
	uint local_any = 0u;
	for (uint v = lid; v < count; v += 64u) {
		MediaViewInstance vi = view_instances.data[v];
		if ((vi.flags.x & MEDIA_VIEW_IN_FRUSTUM) == 0u) {
			continue;
		}
		vec4 rect = vi.screen_rect;
		if (rect.z < p_min_uv.x || rect.x > p_max_uv.x || rect.w < p_min_uv.y || rect.y > p_max_uv.y) {
			continue;
		}
		if (v < 256u) {
			atomicOr(s_tile_mask[v >> 5u], 1u << (v & 31u));
			local_any |= 1u;
		} else {
			local_any |= 2u;
		}
	}
	if (local_any != 0u) {
		atomicOr(s_tile_any, local_any);
	}
	memoryBarrierShared();
	barrier();
}

void media_test_instance(uint p_v, vec3 p_ray_dir, float p_surface_dist, inout float r_enter[MEDIA_PIXEL_INSTANCES], inout float r_leave[MEDIA_PIXEL_INSTANCES], inout uint r_ids[MEDIA_PIXEL_INSTANCES], inout uint r_n) {
	MediaViewInstance vi = view_instances.data[p_v];
	if ((vi.flags.x & MEDIA_VIEW_IN_FRUSTUM) == 0u) {
		return;
	}
	vec3 o = vec3(vi.view_to_box_x.w, vi.view_to_box_y.w, vi.view_to_box_z.w);
	vec3 d = media_box_direction(vi, p_ray_dir);
	float t0;
	float t1;
	if (media_box_interval(o, d, vi.extent.xyz, t0, t1)) {
		t0 = max(t0, params.z_near);
		t1 = min(t1, p_surface_dist);
		if (t1 > t0) {
			r_enter[r_n] = t0;
			r_leave[r_n] = t1;
			r_ids[r_n] = p_v;
			r_n++;
		}
	}
}

bool media_march_pixel(ivec2 p_pixel, out vec3 r_transmittance, out vec4 r_fog, out vec3 r_radiance, out float r_dist, out float r_cover) {
	r_transmittance = vec3(1.0);
	r_fog = vec4(0.0);
	r_radiance = vec3(0.0);
	r_cover = 0.0;
	uint count = params.atlas_bricks.w;
	float depth;
	vec3 point = media_pixel_point(p_pixel, depth);
	vec2 uv = (vec2(p_pixel) + 0.5) * params.pixel_size;
	float point_len = length(point);
	float surface_dist = depth <= 0.0 ? params.z_far : point_len;
	r_dist = surface_dist;
	if (s_tile_any == 0u) {
		return false;
	}
	vec3 ray_dir = point * (1.0 / max(point_len, 1.0e-6));

	float enter[MEDIA_PIXEL_INSTANCES];
	float leave[MEDIA_PIXEL_INSTANCES];
	uint ids[MEDIA_PIXEL_INSTANCES];
	uint n = 0u;
	if ((s_tile_any & 1u) != 0u) {
		for (uint w = 0u; w < 8u && n < MEDIA_PIXEL_INSTANCES; w++) {
			uint bits = s_tile_mask[w];
			while (bits != 0u && n < MEDIA_PIXEL_INSTANCES) {
				int b = findLSB(bits);
				bits &= bits - 1u;
				uint v = (w << 5u) | uint(b);
				media_test_instance(v, ray_dir, surface_dist, enter, leave, ids, n);
			}
		}
	}
	if ((s_tile_any & 2u) != 0u) {
		for (uint v = 256u; v < count && n < MEDIA_PIXEL_INSTANCES; v++) {
			media_test_instance(v, ray_dir, surface_dist, enter, leave, ids, n);
		}
	}
	if (n == 0u) {
		return false;
	}

	float bounds[2u * MEDIA_PIXEL_INSTANCES];
	uint bound_count = 0u;
	for (uint i = 0u; i < n; i++) {
		bounds[bound_count++] = enter[i];
		bounds[bound_count++] = leave[i];
	}
	if (n > 1u) {
		for (uint i = 1u; i < bound_count; i++) {
			float key = bounds[i];
			int j = int(i) - 1;
			while (j >= 0 && bounds[j] > key) {
				bounds[j + 1] = bounds[j];
				j--;
			}
			bounds[j + 1] = key;
		}
	}

	float jitter = fract(52.9829189 * fract(dot(vec2(p_pixel) + 5.588238 * float(params.frame & 63u), vec2(0.06711056, 0.00583715))));
	uvec2 cluster_pos = uvec2(p_pixel) >> params.cluster_shift;
	uint cluster_offset = (params.cluster_width * cluster_pos.y + cluster_pos.x) * (params.max_cluster_element_count_div_32 + 32u);
	float cutoff = params.atlas_inv_size.w;
	float display = params.display_exposure / max(texelFetch(display_exposure_texture, ivec2(0), 0).r, 1.0e-6);
	float inv_emissive_display = 1.0 / max(params.emissive_exposure * display, 1.0e-12);
	bool want_cover = MEDIA_REACTIVE_Q != 0u;
	float emit_acc = 0.0;

	vec3 radiance = vec3(0.0);
	vec3 transmittance = vec3(1.0);
	float depth_sum = 0.0;
	float depth_weight = 0.0;
	float aerial_vis_sum = 0.0;
	bool done = false;

	for (uint s = 0u; s + 1u < bound_count && !done; s++) {
		float a = bounds[s];
		float b = bounds[s + 1u];
		if (b - a <= 1.0e-5) {
			continue;
		}
		float mid = 0.5 * (a + b);
		uint mask = 0u;
		float voxel = 1.0e9;
		for (uint i = 0u; i < n; i++) {
			if (enter[i] <= mid && mid <= leave[i]) {
				mask |= 1u << i;
				voxel = min(voxel, instances.data[uint(view_instances.data[ids[i]].extent.w)].origin_voxel.w);
			}
		}
		if (mask == 0u) {
			continue;
		}
		float step_len = max(voxel * params.step_scale, 1.0e-3);
		uint steps = clamp(uint(ceil((b - a) / step_len)), 1u, max(params.max_steps, 1u));
		float ds = (b - a) / float(steps);
		for (uint k = 0u; k < steps; k++) {
			float t = a + (float(k) + jitter) * ds;
			vec3 p = ray_dir * t;
			MediumPoint mp = medium_point_empty();
			vec3 ambient_in = vec3(0.0);
			float step_vis_sum = 0.0;
			float step_vis_weight = 0.0;
			uint lamp_view = MEDIA_LAMP_NONE;
			uint lamp_slot = MEDIA_EMPTY_SLOT;
			vec3 lamp_local = vec3(0.0);
			vec3 lamp_box = vec3(0.0);
			float lamp_weight = 0.0;
			vec3 eroded_emission = vec3(0.0);
			uint active_mask = mask;
			while (active_mask != 0u) {
				uint i = uint(findLSB(active_mask));
				active_mask &= active_mask - 1u;
				uint v = ids[i];
				MediaViewInstance vi = view_instances.data[v];
				uint index = uint(vi.extent.w);
				vec3 pb = media_box_point(vi, p);
				uint slot;
				vec3 local;
				vec2 sampled = media_sample_slot(index, pb, slot, local);
				if (sampled.x > 0.0 && instances.data[index].detail.x > 0.0) {
					sampled = media_detail_sample(index, vi, ray_dir, t, ds, jitter, sampled);
				}
				float density = sampled.x;
				if (density > 0.0) {
					MediumParams m = instances.data[index].medium;
					vec3 glow = vec3(0.0);
					if (m.emission.w > 0.0 && sampled.y > 0.0) {
						glow = m.sigma_a.rgb * (density * m.emission.w) * media_blackbody(sampled.y / density);
					}
					if ((m.flags.y & MEDIUM_EMISSION_DISPLAY) != 0u) {
						m.emission.rgb *= inv_emissive_display;
						glow *= inv_emissive_display;
					}
					if (want_cover && instances.data[index].detail.x > 0.0) {
						eroded_emission += m.emission.rgb * density + glow;
					}
					medium_accumulate(mp, m, density, glow);
					vec4 amb = media_ambient_at(v, pb, vi.extent.xyz);
					ambient_in += m.sigma_s.rgb * density * amb.rgb;
					step_vis_sum += density * amb.w;
					step_vis_weight += density;
					if (params.ms_grid != 0u && max3(m.sigma_s.rgb) > 0.0) {
						ambient_in += m.sigma_s.rgb * density * media_ms_radiance(v, pb, vi.extent.xyz, media_box_direction(vi, -ray_dir), medium_moments(m).x);
					}
					float weight = density * medium_luminance(m.sigma_s.rgb);
					if (weight > lamp_weight) {
						lamp_weight = weight;
						lamp_view = v;
						lamp_slot = slot;
						lamp_local = local;
						lamp_box = pb;
					}
				}
			}
			if (max3(mp.sigma_t) <= 0.0 && max3(mp.emission) <= 0.0) {
				continue;
			}
			vec3 source = mp.emission * params.emissive_exposure + ambient_in;
			if (max3(mp.sigma_s) > 0.0) {
				float lamp_cull = max3(source) * params.lamp_cull;
				MediaTauCell tau_cell = media_tau_cell(lamp_view, lamp_box);
				vec3 light_in = media_lamps(p, ray_dir, vec2(-jitter, 1.0 - jitter) * ds, cluster_offset, mp, lamp_view, lamp_slot, lamp_local, tau_cell, lamp_cull);
				if (params.directional_light_count > 0u) {
					light_in += media_sun(p, ray_dir, mp, tau_cell, lamp_cull);
				}
				source += mp.sigma_s * light_in;
			}
			vec3 before = transmittance;
			vec3 radiance_before = radiance;
			medium_integrate(radiance, transmittance, mp.sigma_t, source, ds);
			if (want_cover) {
				vec3 share = clamp(eroded_emission * params.emissive_exposure / max(source, vec3(1.0e-12)), vec3(0.0), vec3(1.0));
				emit_acc += medium_luminance((radiance - radiance_before) * share);
			}
			float opacity_step = medium_luminance(before - transmittance);
			depth_sum += opacity_step * t;
			depth_weight += opacity_step;
			aerial_vis_sum += opacity_step * (step_vis_weight > 0.0 ? step_vis_sum / step_vis_weight : 1.0);
			if (medium_luminance(transmittance) < cutoff) {
				done = true;
				break;
			}
		}
	}

	if (depth_weight <= 0.0 && max3(radiance) <= 0.0) {
		return false;
	}
	float inv_depth_weight = depth_weight > 0.0 ? (1.0 / depth_weight) : 0.0;
	float representative = depth_weight > 0.0 ? depth_sum * inv_depth_weight : bounds[0];
	float aerial_vis = depth_weight > 0.0 ? clamp(aerial_vis_sum * inv_depth_weight, 0.0, 1.0) : 1.0;
	r_fog = media_fog(ray_dir * representative, uv, aerial_vis);
	r_transmittance = transmittance;
	r_radiance = radiance;
	if (want_cover) {
		float x = emit_acc * display * clamp(r_fog.a, 0.0, 1.0);
		r_cover = x / (x + MEDIA_REACTIVE_KNEE);
	}
	return true;
}

void media_compose(ivec2 p_pixel, vec3 p_transmittance, vec4 p_fog, vec3 p_radiance) {
	vec4 color = imageLoad(color_image, p_pixel);
	vec3 composed = p_transmittance * color.rgb + (vec3(1.0) - p_transmittance) * p_fog.rgb + p_fog.a * p_radiance;
	imageStore(color_image, p_pixel, vec4(min(composed, vec3(MEDIA_HALF_MAX)), color.a));
}

#ifndef MODE_MARCH_LOW
void media_reactive_write(ivec2 p_pixel, float p_cover) {
#ifndef MEDIA_NO_REACTIVE
	uint q = MEDIA_REACTIVE_Q;
	if (q != 0u && p_cover > 0.0) {
		float value = float(q) * (1.0 / 255.0) * min(p_cover, 1.0);
		float old = imageLoad(reactive_image, p_pixel).r;
		imageStore(reactive_image, p_pixel, vec4(max(old, value), 0.0, 0.0, 0.0));
	}
#endif
}
#endif

#if defined(MODE_UPSAMPLE) || defined(MODE_MARCH_LOW) || (!defined(MODE_AMBIENT) && !defined(MODE_LAMP_PICK) && !defined(MODE_MULTISCATTER))
layout(push_constant, std430) uniform DispatchOffset {
	uvec4 group_offset;
}
dispatch_offset;
#endif

#if defined(MODE_UPSAMPLE)

void main() {
	uvec2 wg = gl_WorkGroupID.xy + dispatch_offset.group_offset.xy;
	vec2 halo = vec2(float(params.march_low.z)) * params.pixel_size;
	vec2 tile_min_uv = vec2(wg * 8u) * params.pixel_size - halo;
	vec2 tile_max_uv = vec2(wg * 8u + 8u) * params.pixel_size + halo;
	media_tile_cull(tile_min_uv, tile_max_uv);
	if (s_tile_any == 0u) {
		return;
	}
	ivec2 pixel = ivec2(wg * 8u + gl_LocalInvocationID.xy);
	if (any(greaterThanEqual(uvec2(pixel), params.screen_size))) {
		return;
	}
	ivec2 low_max = ivec2(params.march_low.xy) - 1;
	vec2 f = (vec2(pixel) - float(params.march_low.w)) * (1.0 / float(params.march_low.z));
	ivec2 base = ivec2(floor(f));
	f -= vec2(base);
	vec4 bilinear = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
	float depth;
	float dist = length(media_pixel_point(pixel, depth));
	dist = min(depth <= 0.0 ? params.z_far : dist, MEDIA_HALF_MAX);
	vec3 added = vec3(0.0);
	vec3 transmittance = vec3(0.0);
	float total = 0.0;
	float best = 0.0;
	float cover = 0.0;
	bool empty = true;
	float inv_dist_sharp = params.march_depth_sharpness / max(dist, params.z_near);
	for (int i = 0; i < 4; i++) {
		ivec2 q = clamp(base + ivec2(i & 1, i >> 1), ivec2(0), low_max);
		vec4 light = imageLoad(march_low_light, q);
		vec4 trans_tap = imageLoad(march_low_transmittance, q);
		vec3 trans = trans_tap.rgb;
		empty = empty && max3(light.rgb) <= 0.0 && min(trans.r, min(trans.g, trans.b)) >= 1.0;
		float similar = 1.0 / (1.0 + abs(light.a - dist) * inv_dist_sharp);
		best = max(best, similar);
		float w = (bilinear[i] + 1.0e-3) * similar * similar;
		added += w * light.rgb;
		transmittance += w * trans;
		cover += w * trans_tap.a;
		total += w;
	}
	if (best < params.march_edge_similarity) {
		vec4 fog;
		vec3 radiance;
		float fallback_cover;
		if (media_march_pixel(pixel, transmittance, fog, radiance, dist, fallback_cover)) {
			media_compose(pixel, transmittance, fog, radiance);
			media_reactive_write(pixel, fallback_cover);
		}
		return;
	}
	if (empty) {
		return;
	}
	float inv_total = 1.0 / total;
	vec4 color = imageLoad(color_image, pixel);
	imageStore(color_image, pixel, vec4(min((transmittance * color.rgb + added) * inv_total, vec3(MEDIA_HALF_MAX)), color.a));
	media_reactive_write(pixel, cover * inv_total);
}

#elif defined(MODE_MARCH_LOW)

void main() {
	uvec2 wg = gl_WorkGroupID.xy + dispatch_offset.group_offset.xy;
	vec2 tile_min_uv = vec2(wg * 8u * params.march_low.z) * params.pixel_size;
	vec2 tile_max_uv = vec2((wg * 8u + 8u) * params.march_low.z) * params.pixel_size;
	media_tile_cull(tile_min_uv, tile_max_uv);
	ivec2 low = ivec2(wg * 8u + gl_LocalInvocationID.xy);
	if (any(greaterThanEqual(uvec2(low), params.march_low.xy))) {
		return;
	}
	ivec2 pixel = min(low * int(params.march_low.z) + int(params.march_low.w), ivec2(params.screen_size) - 1);
	if (s_tile_any == 0u) {
		float depth;
		float dist = length(media_pixel_point(pixel, depth));
		dist = min(depth <= 0.0 ? params.z_far : dist, MEDIA_HALF_MAX);
		imageStore(march_low_light, low, vec4(0.0, 0.0, 0.0, dist));
		imageStore(march_low_transmittance, low, vec4(1.0, 1.0, 1.0, 0.0));
		return;
	}
	vec3 transmittance;
	vec4 fog;
	vec3 radiance;
	float dist;
	float cover;
	vec3 added = vec3(0.0);
	if (media_march_pixel(pixel, transmittance, fog, radiance, dist, cover)) {
		added = (vec3(1.0) - transmittance) * fog.rgb + fog.a * radiance;
	}
	imageStore(march_low_light, low, vec4(min(added, vec3(MEDIA_HALF_MAX)), min(dist, MEDIA_HALF_MAX)));
	imageStore(march_low_transmittance, low, vec4(transmittance, cover));
}

#else

void main() {
	uvec2 wg = gl_WorkGroupID.xy + dispatch_offset.group_offset.xy;
	vec2 tile_min_uv = vec2(wg * 8u) * params.pixel_size;
	vec2 tile_max_uv = vec2(wg * 8u + 8u) * params.pixel_size;
	media_tile_cull(tile_min_uv, tile_max_uv);
	if (s_tile_any == 0u) {
		return;
	}
	ivec2 pixel = ivec2(wg * 8u + gl_LocalInvocationID.xy);
	if (any(greaterThanEqual(uvec2(pixel), params.screen_size))) {
		return;
	}
	vec3 transmittance;
	vec4 fog;
	vec3 radiance;
	float dist;
	float cover;
	if (media_march_pixel(pixel, transmittance, fog, radiance, dist, cover)) {
		media_compose(pixel, transmittance, fog, radiance);
		media_reactive_write(pixel, cover);
	}
}

#endif

#endif

#endif
