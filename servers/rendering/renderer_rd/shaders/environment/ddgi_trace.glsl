#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_samplerless_texture_functions : enable

#if defined(MODE_DEBUG_RAYS) || defined(MODE_RTGI) || defined(MODE_REFLECT)
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
#elif defined(MODE_LIGHT_QUERY)
layout(local_size_x = GI_LIGHT_QUERY_THREADS, local_size_y = 1, local_size_z = 1) in;
#else
layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;
#endif

#define DDGI_SET 0
#define DDGI_UBO_BINDING 0
#define DDGI_SAMPLING

layout(set = 0, binding = 3) uniform utexture2DArray ddgi_probe_texture;
layout(set = 0, binding = 4) uniform texture2DArray ddgi_irradiance_texture;
layout(set = 0, binding = 5) uniform texture2DArray ddgi_distance_texture;
layout(set = 0, binding = 6) uniform sampler ddgi_linear_sampler;

#include "ddgi_inc.glsl"

layout(set = 0, binding = 1, std430) restrict readonly buffer ProbeList {
	uint count;
	uint header[DDGI_LIST_HEADER - 1];
	uint entries[];
}
probe_list;

#ifdef MODE_REFLECT
layout(rgba16f, set = 0, binding = 2) uniform restrict image2D ray_image;
#else
layout(rgba16f, set = 0, binding = 2) uniform restrict writeonly image2D ray_image;
#endif

#ifdef MODE_RTGI
#define RAY_SCENE_REPLAY
#endif
#if defined(MODE_PROBE_TRACE) || defined(MODE_SURFEL_TRACE)
#define RAY_SCENE_STATIC_ONLY
#endif
#define RAY_SCENE_SET 1
#include "ray_scene_inc.glsl"

#ifdef USE_RADIANCE_OCTMAP_ARRAY
layout(set = 2, binding = 0) uniform texture2DArray sky_radiance;
#else
layout(set = 2, binding = 0) uniform texture2D sky_radiance;
#endif
layout(set = 2, binding = 1) uniform sampler sky_sampler;

#define SKY_FLAGS_MODE_COLOR 0x01
#define SKY_FLAGS_MODE_SKY 0x02
#define SKY_FLAGS_ORIENTATION_SIGN 0x04
#define SKY_FLAGS_PORTAL_SKY 0x08

#define DDGI_MISS_DISTANCE 65504.0
#define DDGI_MAX_RADIANCE 60000.0

layout(push_constant, std430) uniform Params {
	vec3 sky_color_or_orientation;
	uint sky_flags;

	vec2 sky_border_size;
	float sky_energy;
	float bounce_energy;

	float emission_exposure;
	uint debug_mode;
	vec2 screen_size;

	mat4 debug_inv_view_projection;
}
params;

vec3 sample_sky_map(vec3 p_direction) {
	float sky_sign = bool(params.sky_flags & SKY_FLAGS_ORIENTATION_SIGN) ? 1.0 : -1.0;
	vec4 sky_quat = vec4(params.sky_color_or_orientation, sky_sign * sqrt(max(0.0, 1.0 - dot(params.sky_color_or_orientation, params.sky_color_or_orientation))));
	vec3 sky_dir = cross(sky_quat.xyz, p_direction);
	sky_dir = p_direction + ((sky_dir * sky_quat.w) + cross(sky_quat.xyz, sky_dir)) * 2.0;
#ifdef USE_RADIANCE_OCTMAP_ARRAY
	return textureLod(sampler2DArray(sky_radiance, sky_sampler), vec3(vec3_to_oct_with_border(sky_dir, params.sky_border_size), 0.0), 2.0).rgb * params.sky_energy;
#else
	return textureLod(sampler2D(sky_radiance, sky_sampler), vec3_to_oct_with_border(sky_dir, params.sky_border_size), 2.0).rgb * params.sky_energy;
#endif
}

vec3 sky_radiance_in(vec3 p_direction) {
	if (bool(params.sky_flags & SKY_FLAGS_MODE_SKY)) {
		return sample_sky_map(p_direction);
	}
	if (bool(params.sky_flags & SKY_FLAGS_MODE_COLOR)) {
		return params.sky_color_or_orientation * params.sky_energy;
	}
	return vec3(0.0);
}

vec3 portal_sky_radiance_in(vec3 p_direction) {
	if (bool(params.sky_flags & (SKY_FLAGS_MODE_SKY | SKY_FLAGS_PORTAL_SKY))) {
		return sample_sky_map(p_direction);
	}
	return sky_radiance_in(p_direction);
}

#ifdef MODE_SURFEL_TRACE
#define SURFEL_SET 3
#define SURFEL_UBO_BINDING 0
#include "surfel_inc.glsl"

#define SURFEL_RAYS 8u
#define SURFEL_FOLLOW_RATIO 2.0
#define SURFEL_FOLLOW_MEMORY 0.7
#define SURFEL_FOLLOW_FLOOR 1e-5

layout(set = 3, binding = 1, std430) restrict buffer Surfels {
	Surfel data[];
}
surfels;

layout(set = 3, binding = 2, std430) restrict readonly buffer UpdateList {
	uint data[];
}
update_list;

layout(set = 3, binding = 3, std430) restrict readonly buffer Counters {
	SurfelCounters data;
}
counters;

layout(set = 3, binding = 4, std430) restrict readonly buffer BucketOffsets {
	uint data[];
}
surfel_offsets;

layout(set = 3, binding = 5, std430) restrict readonly buffer Cells {
	uint data[];
}
surfel_cells;

#include "surfel_gather_inc.glsl"

vec3 origin_surfel_position = vec3(0.0);
vec3 origin_surfel_normal = vec3(0.0, 1.0, 0.0);
#endif

#define RAY_SCENE_SHADE_MAX_DISTANCE ddgi.max_distance
#define RAY_SCENE_SHADE_BOUNCE_ENERGY params.bounce_energy
#define RAY_SCENE_SHADE_EMISSION_EXPOSURE params.emission_exposure
#define RAY_SCENE_SHADE_MAX_RADIANCE DDGI_MAX_RADIANCE
#define RAY_SCENE_PORTAL_SKY(dir) portal_sky_radiance_in(dir)
#include "ray_scene_hit_shade_inc.glsl"

vec4 shade_ray(vec3 p_origin, vec3 p_direction, float p_max_distance, uint p_seed) {
	RaySceneHit hit;
	if (!ray_scene_trace(p_origin, p_direction, p_max_distance, false, false, p_seed, hit)) {
		return vec4(min(sky_radiance_in(p_direction), vec3(DDGI_MAX_RADIANCE)), DDGI_MISS_DISTANCE);
	}
	return shade_hit(p_origin, p_direction, hit, p_seed);
}

#ifdef MODE_PROBE_TRACE

void main() {
	uint ray_index = gl_GlobalInvocationID.x;
	uint list_index = gl_WorkGroupID.y;
	if (ray_index >= ddgi.rays_per_probe || list_index >= probe_list.count) {
		return;
	}

	uint entry = probe_list.entries[list_index];
	uint level = entry >> 28;
	ivec3 local = ddgi_local_from_index(entry & 0x0FFFFFFFu);
	ivec3 slot = ddgi_slot(level, local);
	uvec4 data = texelFetch(ddgi_probe_texture, ddgi_probe_texel(level, slot), 0);
	uint state = ddgi_state(data, level, local);
	vec3 offset = state == DDGI_STATE_NONE ? vec3(0.0) : ddgi_offset(data);
	vec3 origin = ddgi_probe_position(level, local, offset) + ray_scene.camera_to_anchor;
	vec3 direction = ddgi_ray_direction(ray_index);
	uint seed = ray_scene_hash(entry * 9781u + ddgi.frame * 6271u) + ray_index * 0x2c1b3c6du;
	RaySceneHit hit;
	vec4 ray;
	float geometry = DDGI_MISS_DISTANCE;
	if (!ray_scene_trace(origin, direction, ddgi.max_distance, false, false, seed, hit)) {
		ray = vec4(min(sky_radiance_in(direction), vec3(DDGI_MAX_RADIANCE)), DDGI_MISS_DISTANCE);
	} else {
		ray = shade_hit(origin, direction, hit, seed);
		geometry = ray.a;
		if (hit.blend) {
			RaySceneHit opaque;
			geometry = DDGI_MISS_DISTANCE;
			if (ray_scene_trace_opaque(origin, direction, ddgi.max_distance, seed, opaque)) {
				bool back = opaque.backface && !bool(ray_scene_hit_material(opaque).flags & RAY_SCENE_MATERIAL_TWO_SIDED);
				geometry = back ? -opaque.t : opaque.t;
			}
		}
	}
	imageStore(ray_image, ivec2(ray_index, list_index), ray);
	imageStore(ray_image, ivec2(ddgi.rays_per_probe + ray_index, list_index), vec4(0.0, 0.0, 0.0, geometry));
}

#endif

#ifdef MODE_SURFEL_TRACE

shared vec4 ray_values[64];
shared vec3 ray_directions[64];
shared uint clip_bits[64];

void main() {
	uint local = gl_LocalInvocationIndex;
	uint slot = gl_WorkGroupID.x * (64u / SURFEL_RAYS) + local / SURFEL_RAYS;
	uint ray = local % SURFEL_RAYS;
	bool valid = slot < counters.data.update_count;
	uint index = valid ? update_list.data[slot] : 0u;

	vec3 radiance = vec3(0.0);
	vec3 direction = vec3(0.0, 0.0, 1.0);
	float backface = 0.0;
	uint clip = 15u;
	bool refresh_clip = false;
	if (valid) {
		vec3 position = surfels.data[index].position;
		vec3 normal = surfels.data[index].normal;
		uint seed = surfel_hash(index * 9781u + surfel_data.frame * 6271u) + ray * 2u;
		float cos_theta = (float(ray & 1u) + surfel_random(seed)) * 0.5;
		float phi = 6.2831853 * (float(ray >> 1u) + surfel_random(seed + 1u)) * 0.25;
		float sin_theta = sqrt(max(0.0, 1.0 - cos_theta * cos_theta));
		vec3 tangent;
		vec3 bitangent;
		surfel_tangent_frame(normal, tangent, bitangent);
		direction = tangent * (sin_theta * cos(phi)) + bitangent * (sin_theta * sin(phi)) + normal * cos_theta;

		float surfel_radius = surfels.data[index].radius;
		float clip_length = surfel_radius * SURFEL_REACH;
		vec3 origin = position + normal * (0.02 + surfel_radius * 0.1);
		origin_surfel_position = position;
		origin_surfel_normal = normal;
		RaySceneHit hit;
		refresh_clip = surfels.data[index].samples == 0u || ((surfel_hash(index) + surfel_data.frame) & 63u) == 0u;
		if (refresh_clip) {
			vec2 clip_direction = surfel_clip_directions[ray];
			if (ray_scene_trace(origin, tangent * clip_direction.x + bitangent * clip_direction.y, clip_length, false, false, seed ^ 0x5bd1e995u, hit)) {
				clip = min(14u, uint(ceil(hit.t / clip_length * 14.0)));
			}
		}
		if (ray_scene_trace(origin, direction, surfel_data.ray_distance, false, false, seed, hit)) {
			vec4 shaded = shade_hit(origin, direction, hit, seed * 0x2c1b3c6du + 0x297a2d39u);
			radiance = shaded.rgb;
			backface = shaded.a < 0.0 ? 1.0 : 0.0;
		} else if (surfel_data.ray_distance < ddgi.max_distance) {
			vec4 probe_light = ddgi_sample_radiance(origin + direction * surfel_data.ray_distance - ray_scene.camera_to_anchor, -direction, -direction, direction, DDGI_NO_VIEW_LIMIT);
			radiance = probe_light.a > 0.0 ? max(probe_light.rgb, vec3(0.0)) : sky_radiance_in(direction);
		} else {
			radiance = sky_radiance_in(direction);
		}
	}
	ray_values[local] = vec4(radiance, backface);
	ray_directions[local] = direction;
	clip_bits[local] = clip << (ray * 4u);
	barrier();

	if (!valid || ray != 0u) {
		return;
	}

	vec3 normal = surfels.data[index].normal;
	vec3 mean = vec3(0.0);
	vec3 moment_r = vec3(0.0);
	vec3 moment_g = vec3(0.0);
	vec3 moment_b = vec3(0.0);
	float backfaces = 0.0;
	for (uint k = 0u; k < SURFEL_RAYS; k++) {
		vec4 value = ray_values[local + k];
		vec3 ray_direction = ray_directions[local + k];
		mean += value.rgb * dot(ray_direction, normal);
		moment_r += value.r * ray_direction;
		moment_g += value.g * ray_direction;
		moment_b += value.b * ray_direction;
		backfaces += value.a;
	}

	if (refresh_clip) {
		uint packed = 0u;
		for (uint k = 0u; k < SURFEL_RAYS; k++) {
			packed |= clip_bits[local + k];
		}
		surfels.data[index].clip = packed;
	}

	uint inside = backfaces > float(SURFEL_RAYS) * 0.5 ? surfels.data[index].inside_count + 1u : 0u;
	surfels.data[index].inside_count = inside;
	if (inside > 2u) {
		surfels.data[index].flags |= SURFEL_FLAG_KILL;
		return;
	}

	float scale = 1.0 / float(SURFEL_RAYS);
	vec4 estimate_r = vec4(mean.r, moment_r * 1.5) * scale;
	vec4 estimate_g = vec4(mean.g, moment_g * 1.5) * scale;
	vec4 estimate_b = vec4(mean.b, moment_b * 1.5) * scale;

	vec4 sh_r = surfels.data[index].sh_r;
	vec4 sh_g = surfels.data[index].sh_g;
	vec4 sh_b = surfels.data[index].sh_b;
	uint samples = surfels.data[index].samples;
	vec3 stored_state = surfels.data[index].short_mean;

	vec4 probe_light = ddgi_sample(surfels.data[index].position - ray_scene.camera_to_anchor, normal, normal);
	float probe_luma = dot(probe_light.rgb, luminance_weights);
	vec3 sample_light = surfel_eval_irradiance(estimate_r, estimate_g, estimate_b, normal);
	float sample_luma = dot(sample_light, luminance_weights);
	float current = dot(surfel_eval_irradiance(sh_r, sh_g, sh_b, normal), luminance_weights);
	float surfel_cap = max(max(probe_luma, current) * 6.0, 2.0);
	if (sample_luma > surfel_cap) {
		float scale_cap = surfel_cap / sample_luma;
		estimate_r *= scale_cap;
		estimate_g *= scale_cap;
		estimate_b *= scale_cap;
		sample_luma = surfel_cap;
	}
	float probe_reference = samples == 0u ? probe_luma : stored_state.y;
	float smoothed_luma = mix(stored_state.x, sample_luma, 0.25);
	if (samples != 0u && probe_light.a > 0.5) {
		float probe_ratio = (probe_luma + SURFEL_FOLLOW_FLOOR) / (probe_reference + SURFEL_FOLLOW_FLOOR);
		float sample_ratio = (smoothed_luma + SURFEL_FOLLOW_FLOOR) / (current + SURFEL_FOLLOW_FLOOR);
		bool dropped = probe_ratio < 1.0 / SURFEL_FOLLOW_RATIO && sample_ratio < 1.0 / SURFEL_FOLLOW_RATIO;
		bool risen = probe_ratio > SURFEL_FOLLOW_RATIO && sample_ratio > SURFEL_FOLLOW_RATIO;
		probe_reference = mix(probe_luma, probe_reference, SURFEL_FOLLOW_MEMORY);
		if (dropped || risen) {
			samples = 0u;
			probe_reference = probe_luma;
		}
	}

	float short_luma = samples == 0u ? sample_luma : smoothed_luma;
	float delta = sample_luma - short_luma;
	float variance = samples == 0u ? 0.0 : mix(surfels.data[index].variance, delta * delta, 0.25);
	if (samples > 4u && abs(short_luma - current) > 2.5 * sqrt(variance) + 0.25 * current) {
		samples = min(samples, 8u);
	}

	float blend = 1.0 / float(min(samples, surfel_data.max_samples) + 1u);
	vec4 next_sh_r = mix(sh_r, estimate_r, blend);
	vec4 next_sh_g = mix(sh_g, estimate_g, blend);
	vec4 next_sh_b = mix(sh_b, estimate_b, blend);
	SurfelLookup neighbors = surfel_lookup(surfels.data[index].position, normal, index);
	if (neighbors.light_weight > 0.0) {
		float share = 0.35 * clamp(neighbors.light_weight / SURFEL_FULL_WEIGHT, 0.0, 1.0);
		next_sh_r = mix(next_sh_r, neighbors.sh_r, share);
		next_sh_g = mix(next_sh_g, neighbors.sh_g, share);
		next_sh_b = mix(next_sh_b, neighbors.sh_b, share);
	}
	surfels.data[index].sh_r = next_sh_r;
	surfels.data[index].sh_g = next_sh_g;
	surfels.data[index].sh_b = next_sh_b;
	surfels.data[index].short_mean = vec3(short_luma, probe_reference, 0.0);
	surfels.data[index].variance = variance;
	surfels.data[index].samples = min(samples + 1u, surfel_data.max_samples);
}

#endif

#ifdef MODE_DEBUG_RAYS

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(vec2(pixel), params.screen_size))) {
		return;
	}

	vec2 uv = (vec2(pixel) + 0.5) / params.screen_size;
	vec4 world = params.debug_inv_view_projection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
	vec3 direction = normalize(world.xyz / world.w);

	vec3 color;
	if (params.debug_mode == 1u) {
		RaySceneHit hit;
		if (ray_scene_trace(ray_scene.camera_to_anchor, direction, ddgi.max_distance, false, false, uint(pixel.y) * 65537u + uint(pixel.x), hit)) {
			vec3 normal = ray_scene_hit_normal(hit);
			vec4 irradiance = ddgi_sample(direction * hit.t, hit.backface ? -normal : normal, -direction);
			color = irradiance.a > 0.0 ? irradiance.rgb : vec3(1.0, 0.0, 1.0);
		} else {
			color = sky_radiance_in(direction);
		}
	} else if (params.debug_mode == 2u) {
		color = shade_ray(ray_scene.camera_to_anchor, direction, ddgi.max_distance, uint(pixel.y) * 65537u + uint(pixel.x)).rgb;
	} else if (params.debug_mode == 4u || params.debug_mode == 5u) {
		RaySceneHit hit;
		color = vec3(0.0);
		if (ray_scene_trace(ray_scene.camera_to_anchor, direction, ddgi.max_distance, false, false, uint(pixel.y) * 65537u + uint(pixel.x), hit)) {
			vec3 position = direction * hit.t;
			vec3 normal = ray_scene_hit_normal(hit);
			normal = hit.backface ? -normal : normal;
			color = vec3(0.3);
			for (uint level = 0; level < ddgi.level_count; level++) {
				if (ddgi_level_coverage(level, position) <= 0.0) {
					continue;
				}
				if (params.debug_mode == 5u) {
					float weight_sum;
					ddgi_sample_level(level, position, normal, -direction, normal, 0.0, DDGI_NO_VIEW_LIMIT, weight_sum);
					color = weight_sum > 0.0 ? mix(vec3(1.0, 0.0, 0.0), vec3(0.0, 1.0, 0.0), clamp(weight_sum / 0.5, 0.0, 1.0)) : vec3(1.0, 0.0, 1.0);
					break;
				}
				vec3 grid = (position - ddgi.levels[level].origin) / ddgi.levels[level].spacing;
				ivec3 local = clamp(ivec3(round(grid)), ivec3(0), ddgi.dims - 1);
				uvec4 data = texelFetch(ddgi_probe_texture, ddgi_probe_texel(level, ddgi_slot(level, local)), 0);
				uint state = ddgi_state(data, level, local);
				color = state == DDGI_STATE_ACTIVE ? vec3(0.1, 0.8, 0.1) : (state == DDGI_STATE_IDLE ? vec3(0.1, 0.2, 0.9) : (state == DDGI_STATE_INSIDE ? vec3(0.9, 0.1, 0.1) : vec3(0.0)));
				vec3 edge = mix(abs(fract(grid) - 0.5), vec3(1.0), greaterThan(abs(normal), vec3(0.7)));
				if (min(edge.x, min(edge.y, edge.z)) < 0.03) {
					color *= 0.25;
				}
				break;
			}
			color *= 0.6 + 0.4 * max(0.0, dot(normal, -direction));
		}
		color = color / max(vec3(1.0) - color, vec3(1e-4));
	} else {
		RaySceneHit hit;
		if (ray_scene_trace(ray_scene.camera_to_anchor, direction, ddgi.max_distance, false, false, uint(pixel.y) * 65537u + uint(pixel.x), hit)) {
			color = hit.backface ? vec3(1.0, 0.0, 0.0) : ray_scene_hit_normal(hit) * 0.5 + 0.5;
		} else {
			color = vec3(0.0);
		}
	}
	imageStore(ray_image, pixel, vec4(color / (1.0 + color), 1.0));
}

#endif

#ifdef MODE_LIGHT_QUERY

struct GiLightQueryEntry {
	vec3 position;
	uint slot;
	vec3 facing;
	float sun_factor;
};

struct GiLightQueryResult {
	vec3 rgb;
	float y;
	float coverage;
	float body_y;
	uint slot;
	uint frame;
	uint flags;
	uint pad0;
	uint pad1;
	uint pad2;
};

layout(set = 3, binding = 0, std430) restrict readonly buffer GiLightQueries {
	vec3 ambient_color;
	float ambient_sky_mix;
	uint count;
	uint frame;
	uint flags;
	uint sun_mask;
	GiLightQueryEntry data[];
}
light_queries;

layout(set = 3, binding = 1, std430) restrict writeonly buffer GiLightQueryResults {
	GiLightQueryResult data[];
}
light_query_results;

shared uint light_query_directional[GI_LIGHT_QUERY_MAX_LIGHTS];
shared uint light_query_area[GI_LIGHT_QUERY_MAX_LIGHTS];
shared uint light_query_point[GI_LIGHT_QUERY_MAX_LIGHTS];
shared uint light_query_directional_count;
shared uint light_query_area_count;
shared uint light_query_point_count;
shared vec3 light_query_direct[GI_LIGHT_QUERY_THREADS];
shared vec3 light_query_body[GI_LIGHT_QUERY_THREADS];

float light_query_random(uint p_seed) {
	return float(ray_scene_hash(p_seed) >> 8u) * (1.0 / 16777216.0);
}

void light_query_basis(vec3 p_normal, out vec3 r_tangent, out vec3 r_bitangent) {
	vec3 up = abs(p_normal.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
	r_tangent = normalize(cross(up, p_normal));
	r_bitangent = cross(p_normal, r_tangent);
}

vec3 light_query_point_value(RaySceneLight p_light, vec3 p_position, vec3 p_facing, out vec3 r_to_light, out float r_distance) {
	vec3 relative = p_light.position - p_position;
	r_distance = length(relative);
	r_to_light = relative / max(r_distance, 1e-4);
	float attenuation = ray_scene_omni_attenuation(max(r_distance, GI_LIGHT_QUERY_POINT_FLOOR), p_light.inv_radius, p_light.attenuation);
	if (p_light.type == RAY_SCENE_LIGHT_SPOT) {
		float spot_cos = max(dot(-r_to_light, p_light.direction), p_light.cos_spot_angle);
		float spot_rim = max(1e-4, (1.0 - spot_cos) / (1.0 - p_light.cos_spot_angle));
		attenuation *= 1.0 - pow(spot_rim, p_light.inv_spot_attenuation);
	}
	float n_dot_l = dot(p_facing, r_to_light);
	if (n_dot_l <= 0.0 || attenuation <= 0.0) {
		return vec3(0.0);
	}
	return p_light.color * (p_light.energy * attenuation * n_dot_l / 3.14159265359);
}

float light_query_area_window(RaySceneLight p_light, vec3 p_position) {
	vec3 offset = p_position - p_light.position;
	if (dot(p_light.direction, offset) <= 0.0) {
		return 0.0;
	}
	vec2 extent = max(vec2(dot(p_light.half_a, p_light.half_a), dot(p_light.half_b, p_light.half_b)), vec2(1e-12));
	vec2 closest = clamp(vec2(dot(offset, p_light.half_a), dot(offset, p_light.half_b)) / extent, -1.0, 1.0);
	float closest_distance = length(offset - p_light.half_a * closest.x - p_light.half_b * closest.y);
	return ray_scene_omni_attenuation(closest_distance, p_light.inv_radius, p_light.attenuation) * closest_distance * closest_distance;
}

vec3 light_query_area_sample(RaySceneLight p_light, uint p_sample, vec3 p_position, vec3 p_facing, uint p_seed) {
	float window = light_query_area_window(p_light, p_position);
	if (window <= 0.0) {
		return vec3(0.0);
	}
	float u_long = (float(p_sample % GI_LIGHT_QUERY_AREA_LONG) + 0.5) * (2.0 / float(GI_LIGHT_QUERY_AREA_LONG)) - 1.0;
	float u_short = (float(p_sample / GI_LIGHT_QUERY_AREA_LONG) + 0.5) * (2.0 / float(GI_LIGHT_QUERY_AREA_SHORT)) - 1.0;
	vec2 rect_uv = dot(p_light.half_a, p_light.half_a) >= dot(p_light.half_b, p_light.half_b) ? vec2(u_long, u_short) : vec2(u_short, u_long);
	vec3 relative = p_light.position + p_light.half_a * rect_uv.x + p_light.half_b * rect_uv.y - p_position;
	float distance = length(relative);
	vec3 to_light = relative / max(distance, 1e-4);
	float attenuation = window * p_light.area * max(dot(-to_light, p_light.direction), 0.0) / max(distance * distance, 1e-8);
	float n_dot_l = dot(p_facing, to_light);
	if (n_dot_l <= 0.0 || attenuation <= 0.0) {
		return vec3(0.0);
	}
	if (!ray_scene_unshadowed(p_position, p_facing, GI_LIGHT_QUERY_BIAS, to_light, distance, p_light.caster_mask, p_seed)) {
		return vec3(0.0);
	}
	return p_light.color * (p_light.energy * attenuation * n_dot_l / 3.14159265359 / float(GI_LIGHT_QUERY_AREA_SAMPLES));
}

vec3 light_query_directional_sample(RaySceneLight p_light, uint p_sample, vec3 p_position, vec3 p_facing, vec3 p_tangent, vec3 p_bitangent, uint p_seed) {
	vec3 to_light = -p_light.direction;
	float n_dot_l = dot(p_facing, to_light);
	if (n_dot_l <= 0.0) {
		return vec3(0.0);
	}
	float angle = (float(p_sample) + light_query_random(p_seed)) * (6.2831853 / float(GI_LIGHT_QUERY_SUN_RAYS));
	float radius = GI_LIGHT_QUERY_SUN_DISC * sqrt(light_query_random(p_seed ^ 0x2f8f3d5bu));
	vec3 origin = p_position + (p_tangent * cos(angle) + p_bitangent * sin(angle)) * radius;
	if (!ray_scene_unshadowed(origin, p_facing, GI_LIGHT_QUERY_BIAS, to_light, ddgi.max_distance, p_light.caster_mask, p_seed)) {
		return vec3(0.0);
	}
	return p_light.color * (p_light.energy * n_dot_l / 3.14159265359 / float(GI_LIGHT_QUERY_SUN_RAYS));
}

vec3 light_query_finite(vec3 p_value) {
	bvec3 bad = bvec3(uvec3(isnan(p_value)) | uvec3(isinf(p_value)));
	return mix(p_value, vec3(0.0), bad);
}

vec3 light_query_clean(vec3 p_value) {
	return max(light_query_finite(p_value), vec3(0.0));
}

float light_query_sun_scale(uint p_light, float p_sun_factor) {
	return p_light < 32u && ((light_queries.sun_mask >> p_light) & 1u) != 0u ? p_sun_factor : 1.0;
}

vec3 light_query_sky(vec3 p_facing, vec3 p_tangent, vec3 p_bitangent) {
	vec3 sum = vec3(0.0);
	uint ring = GI_LIGHT_QUERY_SKY_SAMPLES / 2u;
	for (uint i = 0u; i < GI_LIGHT_QUERY_SKY_SAMPLES; i++) {
		float u = (float(i & 1u) + 0.5) * 0.5;
		float phi = (float(i >> 1u) + 0.25 + 0.5 * float(i & 1u)) * (6.2831853 / float(ring));
		float sin_theta = sqrt(u);
		vec3 direction = p_tangent * (sin_theta * cos(phi)) + p_bitangent * (sin_theta * sin(phi)) + p_facing * sqrt(1.0 - u);
		sum += min(sky_radiance_in(direction), vec3(DDGI_MAX_RADIANCE));
	}
	return sum / float(GI_LIGHT_QUERY_SKY_SAMPLES);
}

void main() {
	uint local = gl_LocalInvocationIndex;
	uint query_index = gl_WorkGroupID.x;
	if (query_index >= light_queries.count) {
		return;
	}

	GiLightQueryEntry query = light_queries.data[query_index];
	vec3 position = query.position;
	vec3 facing = query.facing;
	vec3 tangent;
	vec3 bitangent;
	light_query_basis(facing, tangent, bitangent);

	if (local == 0u) {
		light_query_directional_count = 0u;
		light_query_area_count = 0u;
		light_query_point_count = 0u;
	}
	memoryBarrierShared();
	barrier();

	uint threads = uint(GI_LIGHT_QUERY_THREADS);
	uint light_count = min(ray_scene.light_count, uint(GI_LIGHT_QUERY_MAX_LIGHTS));
	for (uint i = local; i < light_count; i += threads) {
		RaySceneLight light = ray_scene_lights.data[i];
		if (light.type == RAY_SCENE_LIGHT_DIRECTIONAL) {
			if (dot(facing, -light.direction) > 0.0) {
				light_query_directional[atomicAdd(light_query_directional_count, 1u)] = i;
			}
			continue;
		}
		if (dot(light.color * light.energy, luminance_weights) <= 0.0) {
			continue;
		}
		if (light.type == RAY_SCENE_LIGHT_AREA) {
			if (light_query_area_window(light, position) > 0.0) {
				light_query_area[atomicAdd(light_query_area_count, 1u)] = i;
			}
			continue;
		}
		vec3 to_light;
		float distance;
		if (dot(light_query_point_value(light, position, facing, to_light, distance), luminance_weights) > 0.0) {
			light_query_point[atomicAdd(light_query_point_count, 1u)] = i;
		}
	}
	memoryBarrierShared();
	barrier();

	uint seed_base = ray_scene_hash(query.slot * 9781u + 0x5bd1e995u);
	vec3 direct = vec3(0.0);
	vec3 body = vec3(0.0);
	if (local != 0u) {
		uint directional_end = light_query_directional_count * GI_LIGHT_QUERY_SUN_RAYS;
		uint area_end = directional_end + light_query_area_count * GI_LIGHT_QUERY_AREA_SAMPLES;
		uint total = area_end + light_query_point_count;
		for (uint k = local - 1u; k < total; k += threads - 1u) {
			uint seed = seed_base + k * 0x632be5abu;
			if (k < directional_end) {
				uint light_index = light_query_directional[k / GI_LIGHT_QUERY_SUN_RAYS];
				RaySceneLight light = ray_scene_lights.data[light_index];
				body += light_query_directional_sample(light, k % GI_LIGHT_QUERY_SUN_RAYS, position, facing, tangent, bitangent, seed) * light_query_sun_scale(light_index, query.sun_factor);
			} else if (k < area_end) {
				uint area_index = k - directional_end;
				RaySceneLight light = ray_scene_lights.data[light_query_area[area_index / GI_LIGHT_QUERY_AREA_SAMPLES]];
				direct += light_query_area_sample(light, area_index % GI_LIGHT_QUERY_AREA_SAMPLES, position, facing, seed);
			} else {
				RaySceneLight light = ray_scene_lights.data[light_query_point[k - area_end]];
				vec3 to_light;
				float distance;
				vec3 value = light_query_point_value(light, position, facing, to_light, distance);
				if (ray_scene_unshadowed(position, facing, GI_LIGHT_QUERY_BIAS, to_light, distance, light.caster_mask, seed)) {
					direct += value;
				}
			}
		}
	}
	light_query_direct[local] = light_query_finite(direct);
	light_query_body[local] = light_query_finite(body);

	vec3 indirect = vec3(0.0);
	float coverage = 0.0;
	if (local == 0u) {
		vec4 probe = ddgi_sample_direction(position - ray_scene.camera_to_anchor, facing, vec3(0.0), facing, 0.0, DDGI_NO_VIEW_LIMIT);
		vec3 ambient = light_queries.ambient_color;
		if (light_queries.ambient_sky_mix > 0.0) {
			ambient = mix(ambient, light_query_sky(facing, tangent, bitangent), light_queries.ambient_sky_mix);
		}
		coverage = isnan(probe.a) ? 0.0 : clamp(probe.a, 0.0, 1.0);
		indirect = mix(light_query_finite(ambient), light_query_finite(probe.rgb * ddgi.energy), coverage);
	}
	memoryBarrierShared();
	barrier();

	if (local != 0u) {
		return;
	}
	vec3 direct_sum = vec3(0.0);
	vec3 body_sum = vec3(0.0);
	for (uint i = 1u; i < threads; i++) {
		direct_sum += light_query_direct[i];
		body_sum += light_query_body[i];
	}
	float inv_exposure = params.emission_exposure > 0.0 && !isinf(params.emission_exposure) ? 1.0 / params.emission_exposure : 0.0;
	if (inv_exposure <= 0.0) {
		coverage = 0.0;
	}
	vec3 rgb = light_query_clean((indirect + direct_sum + body_sum) * inv_exposure);
	vec3 body_rgb = min(light_query_clean(body_sum * inv_exposure), rgb);
	uint flags = light_queries.flags;
	flags |= ray_scene.light_count > uint(GI_LIGHT_QUERY_MAX_LIGHTS) ? GI_LIGHT_QUERY_FLAG_TRIMMED : 0u;
	flags |= query.sun_factor < 1.0 && light_queries.sun_mask != 0u ? GI_LIGHT_QUERY_FLAG_PARTIAL_CLOUD : 0u;
	flags |= coverage <= 0.0 ? GI_LIGHT_QUERY_FLAG_NO_COVERAGE : 0u;

	GiLightQueryResult result;
	result.rgb = rgb;
	result.y = dot(rgb, luminance_weights);
	result.coverage = coverage;
	result.body_y = dot(body_rgb, luminance_weights);
	result.slot = query.slot;
	result.frame = light_queries.frame;
	result.flags = flags;
	result.pad0 = 0u;
	result.pad1 = 0u;
	result.pad2 = 0u;
	light_query_results.data[query_index] = result;
}

#endif

#ifdef MODE_RTGI

#include "rtgi_inc.glsl"

layout(set = 3, binding = 0, std140) uniform RtgiData {
	mat4 inv_projection;
	mat4 cam_transform;
	ivec2 screen_size;
	ivec2 trace_size;
	uint frame;
	uint seed;
	int scale;
	uint flags;
	float origin_scale;
	float ray_fraction;
	float origin_floor;
	uint mirror_below_surface;
}
rtgi;

layout(set = 3, binding = 1) uniform texture2D rtgi_depth;
layout(set = 3, binding = 2) uniform texture2D rtgi_normal_roughness;
layout(set = 3, binding = 3) uniform utexture2D rtgi_tiles;
layout(rgba32ui, set = 3, binding = 4) uniform restrict writeonly uimage2D rtgi_candidate_first;
layout(rgba32ui, set = 3, binding = 5) uniform restrict writeonly uimage2D rtgi_candidate_second;

#define RTGI_ORIGIN_VIEW_ULPS 4.0
#define RTGI_ORIGIN_ANCHOR_ULPS 4.0
#define RTGI_ORIGIN_RASTER 0.00390625
#define RTGI_FLOAT_EPSILON 1.1920929e-7

vec3 rtgi_view_position_at(ivec2 p_pixel, float p_depth) {
	vec2 uv = (vec2(p_pixel) + 0.5) / vec2(rtgi.screen_size);
	vec4 clip = rtgi.inv_projection * vec4(uv * 2.0 - 1.0, p_depth, 1.0);
	return clip.xyz / clip.w;
}

vec3 rtgi_geometric_normal(ivec2 p_pixel, vec3 p_view_position, vec3 p_fallback, out float r_footprint) {
	r_footprint = length(rtgi_view_position_at(p_pixel + ivec2(1, 0), texelFetch(rtgi_depth, p_pixel, 0).x) - p_view_position);
	ivec2 limit = rtgi.screen_size - 1;
	vec3 best[2];
	float best_gap[2];
	for (int axis = 0; axis < 2; axis++) {
		best[axis] = vec3(0.0);
		best_gap[axis] = 1e30;
		for (int side = -1; side <= 1; side += 2) {
			ivec2 tap = clamp(p_pixel + (axis == 0 ? ivec2(side, 0) : ivec2(0, side)), ivec2(0), limit);
			float tap_depth = texelFetch(rtgi_depth, tap, 0).x;
			if (tap_depth == 0.0 || tap == p_pixel) {
				continue;
			}
			vec3 delta = (rtgi_view_position_at(tap, tap_depth) - p_view_position) * float(side);
			float gap = abs(dot(delta, normalize(p_view_position)));
			if (gap < best_gap[axis]) {
				best_gap[axis] = gap;
				best[axis] = delta;
			}
		}
	}
	if (best_gap[0] > 1e29 || best_gap[1] > 1e29) {
		return p_fallback;
	}
	r_footprint = max(length(best[0]), length(best[1]));
	vec3 n = cross(best[0], best[1]);
	float n_length = length(n);
	if (n_length <= 0.0) {
		return p_fallback;
	}
	n /= n_length;
	return dot(n, p_view_position) > 0.0 ? -n : n;
}

float rtgi_origin_offset(float p_view_distance, vec3 p_anchor_position, float p_footprint) {
	float anchor_extent = max(abs(p_anchor_position.x), max(abs(p_anchor_position.y), abs(p_anchor_position.z)));
	float error = RTGI_FLOAT_EPSILON * (RTGI_ORIGIN_VIEW_ULPS * p_view_distance + RTGI_ORIGIN_ANCHOR_ULPS * anchor_extent) + p_footprint * RTGI_ORIGIN_RASTER;
	return max(rtgi.origin_scale * error, rtgi.origin_floor * p_view_distance);
}

void store_dropped(ivec2 p_pixel, uint p_flags, uint p_tag) {
	imageStore(rtgi_candidate_first, p_pixel, uvec4(0u));
	imageStore(rtgi_candidate_second, p_pixel, uvec4(0u, p_flags << 16u, 0u, p_tag));
	imageStore(ray_image, p_pixel, vec4(0.0, 0.0, 0.0, -1.0));
}

void main() {
	ivec2 trace_pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(trace_pixel, rtgi.trace_size))) {
		return;
	}
	ray_scene_replay = (rtgi.flags & RTGI_FRAME_FLAG_REPLAY) != 0u;

	uint tag = uint(trace_pixel.y * rtgi.trace_size.x + trace_pixel.x) ^ rtgi.frame;
	uint tile = texelFetch(rtgi_tiles, trace_pixel / RTGI_TILE, 0).r;
	ivec2 pixel = rtgi_anchor_pixel(trace_pixel, rtgi.scale, rtgi.screen_size);
	float depth = texelFetch(rtgi_depth, pixel, 0).x;

	bool candidate = (tile & RTGI_TILE_TRACE) != 0u && depth != 0.0;
	bool traced = candidate && rtgi_thin_keeps(uvec2(trace_pixel), rtgi.frame, rtgi.seed, rtgi.ray_fraction);
	if (!traced) {
		store_dropped(trace_pixel, RTGI_FLAG_NO_CANDIDATE | RTGI_FLAG_NOT_TRACED | (candidate ? RTGI_FLAG_THINNED : 0u), tag);
		return;
	}

	vec4 normal_roughness = texelFetch(rtgi_normal_roughness, pixel, 0);
	vec2 uv = (vec2(pixel) + 0.5) / vec2(rtgi.screen_size);
	vec4 clip = rtgi.inv_projection * vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec3 view_position = clip.xyz / clip.w;
	mat3 to_world = mat3(rtgi.cam_transform);
	vec3 normal = normalize(to_world * normalize(normal_roughness.xyz * 2.0 - 1.0));
	float view_distance = length(view_position);
	vec3 shading_normal_view = normalize(normal_roughness.xyz * 2.0 - 1.0);
	float footprint;
	vec3 geometric_view = rtgi_geometric_normal(pixel, view_position, shading_normal_view, footprint);
	vec3 offset_normal = dot(geometric_view, shading_normal_view) > 0.7 ? normalize(to_world * geometric_view) : normal;
	vec3 anchor_position = to_world * view_position + ray_scene.camera_to_anchor;
	vec3 origin = anchor_position + offset_normal * rtgi_origin_offset(view_distance, anchor_position, footprint);

	vec2 u = rtgi_rand2(uvec2(trace_pixel), rtgi.frame, RTGI_RNG_DIRECTION, rtgi.seed);
	vec3 direction = rtgi_cosine_direction(normal, u);
	bool mirror = rtgi.mirror_below_surface != 0u && dot(offset_normal, normal) > 0.999;
	if (mirror) {
		direction -= 2.0 * min(dot(direction, offset_normal), 0.0) * offset_normal;
	}
	float pdf = max(dot(direction, normal), 1e-4) * 0.31830988;
	if (ray_scene_replay && mirror) {
		pdf += max(dot(direction - 2.0 * dot(direction, offset_normal) * offset_normal, normal), 1e-4) * 0.31830988;
	}

	RaySceneHit hit;
	vec3 radiance;
	vec3 point;
	uint normal_packed = 0u;
	uint flags = 0u;
	float hit_distance = DDGI_MISS_DISTANCE;
	uint seed = ray_scene_hash(rtgi_shade_key(pixel, rtgi.frame));
	if (!rtgi_is_finite(origin) || !rtgi_is_finite(direction)) {
		flags |= RTGI_FLAG_NONFINITE_ORIGIN;
	}
	if (ray_scene_trace(origin, direction, ddgi.max_distance, false, false, seed, hit)) {
		vec3 hit_normal = ray_scene_hit_normal(hit);
		if ((rtgi.flags & RTGI_FRAME_FLAG_DEBUG_NONFINITE_NORMAL) != 0u) {
			hit_normal = vec3(uintBitsToFloat(0x7fc00000u));
		}
		if (!rtgi_is_finite(hit_normal)) {
			store_dropped(trace_pixel, flags | RTGI_FLAG_NONFINITE_NORMAL | RTGI_FLAG_NO_CANDIDATE | RTGI_FLAG_THINNED, tag);
			return;
		}
		vec4 shaded = shade_hit(origin, direction, hit, seed);
		radiance = shaded.rgb;
		hit_distance = hit.t;
		point = origin + direction * hit.t;
		normal_packed = rtgi_pack_normal(hit.backface ? -hit_normal : hit_normal);
		if (shaded.a < 0.0) {
			flags |= RTGI_FLAG_BACKFACE;
		}
		const RaySceneMaterial hit_mat = ray_scene_hit_material(hit);
		if (dot(hit_mat.emission, vec3(1.0)) > 0.0 || bool(hit_mat.flags & RAY_SCENE_MATERIAL_SKY_PORTAL)) {
			flags |= RTGI_FLAG_EMISSIVE;
		}
	} else {
		radiance = min(sky_radiance_in(direction), vec3(DDGI_MAX_RADIANCE));
		point = direction;
		flags |= RTGI_FLAG_MISS_SKY;
	}

	uvec4 first;
	uvec4 second;
	rtgi_pack_candidate(point, normal_packed, radiance, flags, pdf, tag, first, second);
	imageStore(rtgi_candidate_first, trace_pixel, first);
	imageStore(rtgi_candidate_second, trace_pixel, second);
	imageStore(ray_image, trace_pixel, vec4(radiance, hit_distance));
}

#endif

#ifdef MODE_REFLECT

#define REFLECT_FLAG_FORCE 0x01u
#define REFLECT_ORIGIN_BIAS 0.01
#define REFLECT_ORIGIN_SLOPE 0.002
#define REFLECT_FILL_RAMP 0.1

layout(set = 3, binding = 0, std140) uniform ReflectData {
	mat4 cam_transform;
	ivec2 trace_size;
	int rays;
	uint frame;
	float roughness_limit;
	float max_distance;
	float max_radiance;
	uint view_index;
	uint flags;
	uint pad0;
	uint pad1;
	uint pad2;
}
reflect_data;

layout(set = 3, binding = 1, std140) uniform ReflectSceneData {
	mat4 projection[2];
	mat4 inv_projection[2];
	mat4 reprojection[2];
	vec4 eye_offset[2];
	mat4 prev_inv_projection[2];
	mat4 cur_to_prev;
}
reflect_scene;

layout(set = 3, binding = 2) uniform texture2D reflect_hiz;
layout(set = 3, binding = 3) uniform texture2D reflect_normal_roughness;
layout(rgba16f, set = 3, binding = 4) uniform restrict image2D reflect_ray_hit;

float reflect_decode_roughness(float p_encoded) {
	float roughness = p_encoded;
	if (roughness > 0.5) {
		roughness = 1.0 - roughness;
	}
	return roughness / (127.0 / 255.0);
}

vec3 reflect_view_pos(vec3 p_screen_pos) {
	vec4 pos = reflect_scene.inv_projection[reflect_data.view_index] * vec4(p_screen_pos.xy * 2.0 - 1.0, p_screen_pos.z, 1.0);
	return pos.xyz / pos.w;
}

vec3 reflect_geometric_normal(ivec2 p_pixel, float p_depth, vec3 p_view) {
	vec4 h = vec4(
			texelFetch(reflect_hiz, p_pixel + ivec2(-1, 0), 0).x,
			texelFetch(reflect_hiz, p_pixel + ivec2(-2, 0), 0).x,
			texelFetch(reflect_hiz, p_pixel + ivec2(1, 0), 0).x,
			texelFetch(reflect_hiz, p_pixel + ivec2(2, 0), 0).x);
	vec4 v = vec4(
			texelFetch(reflect_hiz, p_pixel + ivec2(0, -1), 0).x,
			texelFetch(reflect_hiz, p_pixel + ivec2(0, -2), 0).x,
			texelFetch(reflect_hiz, p_pixel + ivec2(0, 1), 0).x,
			texelFetch(reflect_hiz, p_pixel + ivec2(0, 2), 0).x);
	vec2 he = abs((2.0 * h.xz - h.yw) - p_depth);
	vec2 ve = abs((2.0 * v.xz - v.yw) - p_depth);
	int h_sign = he.x < he.y ? -1 : 1;
	int v_sign = ve.x < ve.y ? -1 : 1;
	vec2 size = vec2(reflect_data.trace_size);
	vec3 view_h = reflect_view_pos(vec3((vec2(p_pixel) + vec2(h_sign, 0) + 0.5) / size, h[1 + h_sign]));
	vec3 view_v = reflect_view_pos(vec3((vec2(p_pixel) + vec2(0, v_sign) + 0.5) / size, v[1 + v_sign]));
	return cross(float(v_sign) * (view_v - p_view), float(h_sign) * (view_h - p_view));
}

void main() {
	ivec2 ray_pixel = ivec2(gl_GlobalInvocationID.xy);
	if (ray_pixel.x >= reflect_data.trace_size.x * reflect_data.rays || ray_pixel.y >= reflect_data.trace_size.y) {
		return;
	}

	vec4 hit_vector = imageLoad(reflect_ray_hit, ray_pixel);
	if (hit_vector.w == 0.0) {
		return;
	}
	vec4 old_radiance = imageLoad(ray_image, ray_pixel);
	bool force = (reflect_data.flags & REFLECT_FLAG_FORCE) != 0u;
	if (!force && (old_radiance.a < 0.0 || old_radiance.a >= 1.0)) {
		return;
	}

	ivec2 pixel = ivec2(ray_pixel.x % reflect_data.trace_size.x, ray_pixel.y);
	float depth = texelFetch(reflect_hiz, pixel, 0).x;
	if (depth == 0.0) {
		return;
	}
	vec4 normal_roughness = texelFetch(reflect_normal_roughness, pixel, 0);
	float roughness = reflect_decode_roughness(normal_roughness.w);
	if (roughness >= reflect_data.roughness_limit) {
		return;
	}
	float fill_weight = 1.0 - smoothstep(reflect_data.roughness_limit - REFLECT_FILL_RAMP, reflect_data.roughness_limit, roughness);

	uint seed = ray_scene_hash(uint(ray_pixel.y * reflect_data.trace_size.x * reflect_data.rays + ray_pixel.x) ^ ray_scene_hash(reflect_data.frame));

	vec2 uv = (vec2(pixel) + 0.5) / vec2(reflect_data.trace_size);
	vec3 view_position = reflect_view_pos(vec3(uv, depth));
	vec3 normal_view = normalize(normal_roughness.xyz * 2.0 - 1.0);
	vec3 trace_vector = hit_vector.xyz;
	if (old_radiance.a != 0.0) {
		vec3 geom_normal = normalize(reflect_geometric_normal(pixel, depth, view_position));
		trace_vector -= geom_normal * (1.0 - pow(clamp(dot(normal_view, geom_normal), 0.0, 1.0), 8.0));
	}
	mat3 to_world = mat3(reflect_data.cam_transform);
	vec3 normal = normalize(to_world * normal_view);
	vec3 dir_view = normalize(trace_vector);
	vec3 direction = normalize(to_world * dir_view);
	vec3 origin = to_world * view_position + ray_scene.camera_to_anchor + normal * (REFLECT_ORIGIN_BIAS + REFLECT_ORIGIN_SLOPE * length(view_position));
	float max_distance = reflect_data.max_distance > 0.0 ? reflect_data.max_distance : ddgi.max_distance;

	RaySceneHit hit;
	if (!ray_scene_trace(origin, direction, max_distance, false, false, seed, hit)) {
		return;
	}
	vec4 shaded = shade_hit(origin, direction, hit, seed);
	if (shaded.a < 0.0 || any(isnan(shaded.rgb)) || any(isinf(shaded.rgb))) {
		return;
	}
	vec3 radiance = max(shaded.rgb, vec3(0.0));
	float radiance_luma = dot(radiance, luminance_weights);
	if (radiance_luma > reflect_data.max_radiance) {
		radiance *= reflect_data.max_radiance / radiance_luma;
	}

	float confidence = force ? 0.0 : max(old_radiance.a, 0.0);
	float fill = (1.0 - confidence) * fill_weight;
	float alpha = confidence + fill;
	imageStore(ray_image, ray_pixel, vec4((confidence * old_radiance.rgb + fill * radiance) / max(alpha, 1e-4), alpha));
	if (fill > confidence) {
		imageStore(reflect_ray_hit, ray_pixel, vec4(dir_view * hit.t, hit_vector.w));
	}
}

#endif
