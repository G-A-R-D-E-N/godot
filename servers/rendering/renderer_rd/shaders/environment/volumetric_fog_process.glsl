#[compute]

#version 450

#VERSION_DEFINES

#ifdef ENABLE_DDGI
#extension GL_EXT_samplerless_texture_functions : enable
#endif

#ifdef USE_VULKAN_MEMORY_MODEL
#pragma use_vulkan_memory_model
#endif

#ifdef MODE_DENSITY
layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;
#else
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
#endif

#include "../area_lights_inc.glsl"
#include "../cluster_data_inc.glsl"
#include "../light_data_inc.glsl"
#include "../oct_inc.glsl"

#define M_TAU 6.28318530718
#define M_PI 3.14159265359

#define DENSITY_SCALE 1048576.0

layout(set = 0, binding = 1) uniform texture2D shadow_atlas;
layout(set = 0, binding = 2) uniform texture2D directional_shadow_atlas;

layout(set = 0, binding = 3, std430) restrict readonly buffer OmniLights {
	LightData data[];
}
omni_lights;

layout(set = 0, binding = 4, std430) restrict readonly buffer SpotLights {
	LightData data[];
}
spot_lights;

layout(set = 0, binding = 5, std430) restrict readonly buffer AreaLights {
	LightData data[];
}
area_lights;

layout(set = 0, binding = 6, std140) uniform DirectionalLights {
	DirectionalLightData data[MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS];
}
directional_lights;

layout(set = 0, binding = 7, std430) buffer restrict readonly ClusterBuffer {
	uint data[];
}
cluster_buffer;

layout(set = 0, binding = 8) uniform sampler linear_sampler;

#ifdef MODE_DENSITY
layout(rgba16f, set = 0, binding = 9) uniform restrict writeonly image3D density_map;
#endif

#ifdef MODE_FOG
layout(rgba16f, set = 0, binding = 9) uniform restrict readonly image3D density_map;
layout(rgba16f, set = 0, binding = 10) uniform restrict writeonly image3D fog_map;
#endif

#ifdef MODE_COPY
layout(rgba16f, set = 0, binding = 9) uniform restrict readonly image3D source_map;
layout(rgba16f, set = 0, binding = 10) uniform restrict writeonly image3D dest_map;
#endif

#if defined(MODE_FILTER) || defined(MODE_TEMPORAL)
layout(rgba16f, set = 0, binding = 9) uniform restrict readonly image3D source_map;
layout(rgba16f, set = 0, binding = 10) uniform restrict writeonly image3D dest_map;
#endif

layout(set = 0, binding = 11) uniform sampler shadow_sampler;

#define MAX_VOXEL_GI_INSTANCES 8

struct VoxelGIData {
	mat4 xform; // 64 - 64

	vec3 bounds; // 12 - 76
	float dynamic_range; // 4 - 80

	float bias; // 4 - 84
	float normal_bias; // 4 - 88
	bool blend_ambient; // 4 - 92
	uint mipmaps; // 4 - 96

	vec3 octree_size; // 12 - 108
	float exposure_normalization; // 4 - 112
};

layout(set = 0, binding = 12, std140) uniform VoxelGIs {
	VoxelGIData data[MAX_VOXEL_GI_INSTANCES];
}
voxel_gi_instances;

layout(set = 0, binding = 13) uniform texture3D voxel_gi_textures[MAX_VOXEL_GI_INSTANCES];

layout(set = 0, binding = 14) uniform sampler linear_sampler_with_mipmaps;

#ifdef ENABLE_SDFGI

// SDFGI Integration on set 1
#define SDFGI_MAX_CASCADES 8

struct SDFVoxelGICascadeData {
	vec3 position;
	float to_probe;
	ivec3 probe_world_offset;
	float to_cell; // 1/bounds * grid_size
	vec3 pad;
	float exposure_normalization;
};

layout(set = 1, binding = 0, std140) uniform SDFGI {
	vec3 grid_size;
	uint max_cascades;

	bool use_occlusion;
	int probe_axis_size;
	float probe_to_uvw;
	float normal_bias;

	vec3 lightprobe_tex_pixel_size;
	float energy;

	vec3 lightprobe_uv_offset;
	float y_mult;

	vec3 occlusion_clamp;
	uint pad3;

	vec3 occlusion_renormalize;
	uint pad4;

	vec3 cascade_probe_size;
	uint pad5;

	SDFVoxelGICascadeData cascades[SDFGI_MAX_CASCADES];
}
sdfgi;

layout(set = 1, binding = 1) uniform texture2DArray sdfgi_ambient_texture;

layout(set = 1, binding = 2) uniform texture3D sdfgi_occlusion_texture;

#endif //SDFGI

#ifdef ENABLE_DDGI
#define DDGI_SET 1
#define DDGI_UBO_BINDING 0
#define DDGI_MEDIUM_SAMPLING
#define ddgi_linear_sampler linear_sampler
layout(set = 1, binding = 1) uniform utexture2DArray ddgi_probe_texture;
layout(set = 1, binding = 3) uniform texture2DArray ddgi_distance_texture;
layout(set = 1, binding = 4) uniform texture2DArray ddgi_mean_texture;
#ifdef DDGI_MEDIUM_DIRECTIONAL
layout(set = 1, binding = 5) uniform texture2DArray ddgi_moment_texture;
#endif
#include "../../../../../GardenCore/rendering/gi_stack/shaders/ddgi_inc.glsl"
#endif

layout(set = 0, binding = 15, std140) uniform Params {
	vec2 fog_frustum_size_begin;
	vec2 fog_frustum_size_end;

	float fog_frustum_end;
	float ambient_inject;
	float z_far;
	int filter_axis;

	vec3 ambient_color;
	float sky_contribution;

	ivec3 fog_volume_size;
	uint directional_light_count;

	vec3 base_emission;
	float base_density;

	vec3 base_scattering;
	float phase_g;

	float detail_spread;
	float gi_inject;
	uint max_voxel_gi_instances;
	uint cluster_type_size;

	vec2 screen_size;
	uint cluster_shift;
	uint cluster_width;

	uint max_cluster_element_count_div_32;
	bool use_temporal_reprojection;
	uint temporal_frame;
	float temporal_blend;

	vec2 sky_border_size;
	bool temporal_clamp;
	bool debug_history_clamp;

	mat3x4 cam_rotation;
	mat4 to_prev_view;

	mat3 radiance_inverse_xform;
}
params;
#ifndef MODE_COPY
layout(set = 0, binding = 16) uniform texture3D prev_density_texture;

#ifdef NO_IMAGE_ATOMICS
layout(set = 0, binding = 17) buffer density_only_map_buffer {
	uint density_only_map[];
};
layout(set = 0, binding = 18) buffer light_only_map_buffer {
	uint light_only_map[];
};
layout(set = 0, binding = 19) buffer emissive_only_map_buffer {
	uint emissive_only_map[];
};
#else
layout(r32ui, set = 0, binding = 17) uniform uimage3D density_only_map;
layout(r32ui, set = 0, binding = 18) uniform uimage3D light_only_map;
layout(r32ui, set = 0, binding = 19) uniform uimage3D emissive_only_map;
layout(r32ui, set = 0, binding = 22) uniform restrict uimage2D history_clamp_map;
#endif

#ifdef USE_RADIANCE_OCTMAP_ARRAY
layout(set = 0, binding = 20) uniform texture2DArray sky_texture;
#else
layout(set = 0, binding = 20) uniform texture2D sky_texture;
#endif
#endif // MODE_COPY

layout(set = 0, binding = 21) uniform texture2D area_light_atlas;

#ifdef MODE_DENSITY
layout(set = 2, binding = 0) uniform texture2D cloud_shadow_textures[MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS];
layout(set = 2, binding = 1) uniform sampler cloud_shadow_sampler;
#endif

float get_depth_at_pos(float cell_depth_size, int z) {
	float d = float(z) * cell_depth_size + cell_depth_size * 0.5; //center of voxels
	d = pow(d, params.detail_spread);
	return params.fog_frustum_end * d;
}

vec3 hash3f(uvec3 x) {
	x = ((x >> 16) ^ x) * 0x45d9f3b;
	x = ((x >> 16) ^ x) * 0x45d9f3b;
	x = (x >> 16) ^ x;
	return vec3(x & 0xFFFFF) * (1.0 / float(0xFFFFF));
}

float get_omni_attenuation(float dist, float inv_range, float decay, float min_dist) {
	float nd = dist * inv_range;
	if (nd >= 1.0) {
		return 0.0;
	}
	nd *= nd;
	nd *= nd; // nd^4
	nd = max(1.0 - nd, 0.0);
	nd *= nd; // nd^2
	float d = max(dist, min_dist);
	if (decay == 2.0) {
		return nd / (d * d);
	}
	return nd * pow(d, -decay);
}

void cluster_get_item_range(uint p_offset, out uint item_min, out uint item_max, out uint item_from, out uint item_to) {
	uint item_min_max = cluster_buffer.data[p_offset];
	item_min = item_min_max & 0xFFFF;
	item_max = item_min_max >> 16;

	item_from = item_min >> 5;
	item_to = (item_max == 0) ? 0 : ((item_max - 1) >> 5) + 1; //side effect of how it is stored, as item_max 0 means no elements
}

uint cluster_get_range_clip_mask(uint i, uint z_min, uint z_max) {
	int local_min = clamp(int(z_min) - int(i) * 32, 0, 31);
	int mask_width = min(int(z_max) - int(z_min), 32 - local_min);
	return bitfieldInsert(uint(0), uint(0xFFFFFFFF), local_min, mask_width);
}

float henyey_greenstein(float cos_theta, float g) {
	const float k = 0.0795774715459; // 1 / (4 * PI)
	float g2 = g * g;
	float inv_sqrt = inversesqrt(max(1.0 + g2 - 2.0 * g * cos_theta, 1e-4));
	return k * (1.0 - g2) * (inv_sqrt * inv_sqrt * inv_sqrt);
}

vec3 safe_normalize(vec3 v) {
	float length_squared = dot(v, v);
	return (length_squared > 1e-12) ? v * inversesqrt(length_squared) : vec3(0.0);
}

bool vf_has_nonfinite(vec4 v) {
	return any(equal(floatBitsToUint(v) & uvec4(0x7F800000u), uvec4(0x7F800000u)));
}

#define TEMPORAL_FRAMES 16

const vec3 halton_map[TEMPORAL_FRAMES] = vec3[](
		vec3(0.5, 0.33333333, 0.2),
		vec3(0.25, 0.66666667, 0.4),
		vec3(0.75, 0.11111111, 0.6),
		vec3(0.125, 0.44444444, 0.8),
		vec3(0.625, 0.77777778, 0.04),
		vec3(0.375, 0.22222222, 0.24),
		vec3(0.875, 0.55555556, 0.44),
		vec3(0.0625, 0.88888889, 0.64),
		vec3(0.5625, 0.03703704, 0.84),
		vec3(0.3125, 0.37037037, 0.08),
		vec3(0.8125, 0.7037037, 0.28),
		vec3(0.1875, 0.14814815, 0.48),
		vec3(0.6875, 0.48148148, 0.68),
		vec3(0.4375, 0.81481481, 0.88),
		vec3(0.9375, 0.25925926, 0.12),
		vec3(0.03125, 0.59259259, 0.32));

// Higher values will make light in volumetric fog fade out sooner when it's occluded by shadow.
const float INV_FOG_FADE = 10.0;
const float LOCAL_INV_FOG_FADE = 30.0;

#ifdef MODE_FILTER
shared vec4 s_fog_filter[112];
#endif

#ifdef MODE_TEMPORAL
shared vec4 s_fog_min[10][10];
shared vec4 s_fog_max[10][10];
#endif

void main() {
	vec3 fog_cell_size = 1.0 / vec3(params.fog_volume_size);

#ifdef MODE_DENSITY

	ivec3 pos = ivec3(gl_GlobalInvocationID.xyz);
	if (any(greaterThanEqual(pos, params.fog_volume_size))) {
		return; //do not compute
	}
#ifdef NO_IMAGE_ATOMICS
	uint lpos = pos.z * params.fog_volume_size.x * params.fog_volume_size.y + pos.y * params.fog_volume_size.x + pos.x;
#endif

	vec3 posf = vec3(pos);

	//posf += mix(vec3(0.0),vec3(1.0),0.3) * hash3f(uvec3(pos)) * 2.0 - 1.0;

	vec3 fog_unit_pos = posf * fog_cell_size + fog_cell_size * 0.5; //center of voxels

	fog_unit_pos.z = pow(fog_unit_pos.z, params.detail_spread);

	vec3 view_pos;
	view_pos.xy = (fog_unit_pos.xy * 2.0 - 1.0) * mix(params.fog_frustum_size_begin, params.fog_frustum_size_end, vec2(fog_unit_pos.z));
	view_pos.z = -params.fog_frustum_end * fog_unit_pos.z;
	view_pos.y = -view_pos.y;

	vec4 reprojected_density = vec4(0.0);
	float reproject_amount = 0.0;

	if (params.use_temporal_reprojection) {
		float inv_fog_frustum_end = 1.0 / params.fog_frustum_end;
		vec3 prev_view = (params.to_prev_view * vec4(view_pos, 1.0)).xyz;
		//undo transform into prev view
		prev_view.y = -prev_view.y;
		//z back to unit size
		prev_view.z *= -inv_fog_frustum_end;
		if (prev_view.z > 0.0 && prev_view.z < 1.0) {
			//xy back to unit size
			prev_view.xy /= mix(params.fog_frustum_size_begin, params.fog_frustum_size_end, vec2(prev_view.z));
			prev_view.xy = prev_view.xy * 0.5 + 0.5;
			if (all(greaterThan(prev_view.xy, vec2(0.0))) && all(lessThan(prev_view.xy, vec2(1.0)))) {
				prev_view.z = pow(prev_view.z, 1.0 / params.detail_spread);
				reprojected_density = textureLod(sampler3D(prev_density_texture, linear_sampler), prev_view, 0.0);
				reproject_amount = params.temporal_blend;

				// Since we can reproject, now we must jitter the current view pos.
				// This is done here because cells that can't reproject should not jitter.

				fog_unit_pos = posf * fog_cell_size + fog_cell_size * halton_map[params.temporal_frame]; //center of voxels, offset by halton table

				fog_unit_pos.z = pow(fog_unit_pos.z, params.detail_spread);

				view_pos.xy = (fog_unit_pos.xy * 2.0 - 1.0) * mix(params.fog_frustum_size_begin, params.fog_frustum_size_end, vec2(fog_unit_pos.z));
				view_pos.z = -params.fog_frustum_end * fog_unit_pos.z;
				view_pos.y = -view_pos.y;
			}
		}
	}

	uvec2 screen_pos = uvec2(fog_unit_pos.xy * params.screen_size);
	uvec2 cluster_pos = screen_pos >> params.cluster_shift;
	uint cluster_offset = (params.cluster_width * cluster_pos.y + cluster_pos.x) * (params.max_cluster_element_count_div_32 + 32);

	uint cluster_z = uint(clamp((abs(view_pos.z) / params.z_far) * 32.0, 0.0, 31.0));

	vec3 total_light = vec3(0.0);

	float total_density = params.base_density;
#ifdef NO_IMAGE_ATOMICS
	uint pos_density = density_only_map[lpos * 2u];
	uint neg_density = density_only_map[lpos * 2u + 1u];
	float net_density = pos_density >= neg_density ? float(pos_density - neg_density) : -float(neg_density - pos_density);
	total_density += net_density * (1.0 / DENSITY_SCALE);
#else
	bool split_density = imageSize(density_only_map).z > params.fog_volume_size.z;
	uint pos_density = 0u;
	uint neg_density = 0u;
	uint local_density = 0u;
	if (split_density) {
		ivec3 d_pos = ivec3(pos.xy, pos.z * 2);
		pos_density = imageLoad(density_only_map, d_pos).x;
		neg_density = imageLoad(density_only_map, d_pos + ivec3(0, 0, 1)).x;
		float net_density = pos_density >= neg_density ? float(pos_density - neg_density) : -float(neg_density - pos_density);
		total_density += net_density * (1.0 / DENSITY_SCALE);
	} else {
		local_density = imageLoad(density_only_map, pos).x;
		total_density += float(int(local_density)) * (1.0 / DENSITY_SCALE);
	}
#endif
	total_density = max(0.0, total_density);

	vec3 scattering;
	vec3 emission;
	bool exact_color = false;
	uint scattering_u = 0u;
	uint emission_u = 0u;
#ifndef NO_IMAGE_ATOMICS
	uvec4 exact_light_u = uvec4(0u);
	uvec3 exact_emit_u = uvec3(0u);
	exact_color = imageSize(light_only_map).z > params.fog_volume_size.z;
	if (exact_color) {
		ivec3 light_pos = ivec3(pos.xy, pos.z * 4);
		ivec3 emission_pos = ivec3(pos.xy, pos.z * 3);
		exact_light_u = uvec4(
				imageLoad(light_only_map, light_pos).x,
				imageLoad(light_only_map, light_pos + ivec3(0, 0, 1)).x,
				imageLoad(light_only_map, light_pos + ivec3(0, 0, 2)).x,
				imageLoad(light_only_map, light_pos + ivec3(0, 0, 3)).x);
		exact_emit_u = uvec3(
				imageLoad(emissive_only_map, emission_pos).x,
				imageLoad(emissive_only_map, emission_pos + ivec3(0, 0, 1)).x,
				imageLoad(emissive_only_map, emission_pos + ivec3(0, 0, 2)).x);
		vec3 volume_scattering = vec3(exact_light_u.xyz) * (1.0 / DENSITY_SCALE);
		float positive_density = float(exact_light_u.w) * (1.0 / DENSITY_SCALE);
		vec3 volume_emission = vec3(exact_emit_u) * (1.0 / DENSITY_SCALE);
		float medium = params.base_density + positive_density;
		float carve = medium > 0.0 ? min(1.0, total_density / medium) : 0.0;
		scattering = (volume_scattering + params.base_scattering * params.base_density) * carve;
		emission = (volume_emission + params.base_emission * params.base_density) * carve;
	} else
#endif
	{
#ifdef NO_IMAGE_ATOMICS
		scattering_u = light_only_map[lpos];
#else
		scattering_u = imageLoad(light_only_map, pos).x;
#endif
		scattering = vec3(scattering_u >> 21, (scattering_u << 11) >> 21, scattering_u & 1023u) * vec3(1.0 / 2047.0, 1.0 / 2047.0, 1.0 / 1023.0);
		scattering += params.base_scattering * params.base_density;

#ifdef NO_IMAGE_ATOMICS
		emission_u = emissive_only_map[lpos];
#else
		emission_u = imageLoad(emissive_only_map, pos).x;
#endif
		emission = vec3(emission_u >> 21, (emission_u << 11) >> 21, emission_u & 1023u) * vec3(1.0 / 511.0, 1.0 / 511.0, 1.0 / 255.0);
		emission += params.base_emission * params.base_density;
	}

	//compute directional lights

	if (total_density > 1e-6) {
		vec3 view_dir = safe_normalize(view_pos);
		for (uint i = 0; i < params.directional_light_count; i++) {
			if (directional_lights.data[i].volumetric_fog_energy > 0.001) {
				vec3 shadow_attenuation = vec3(1.0);

				if (directional_lights.data[i].shadow_opacity > 0.001) {
					float depth_z = directional_zone_depth(directional_lights.data[i].fade_by_distance, view_pos);
					float fade_from = directional_lights.data[i].fade_from;
					float fade_to = directional_lights.data[i].fade_to;
					if (-depth_z < fade_to || fade_to <= fade_from) {
						vec4 pssm_coord;
						vec4 v = vec4(view_pos, 1.0);
						float z_range;

						if (depth_z < directional_lights.data[i].shadow_split_offsets.x) {
							pssm_coord = (directional_lights.data[i].shadow_matrix1 * v);
							z_range = directional_lights.data[i].shadow_z_range.x;

						} else if (depth_z < directional_lights.data[i].shadow_split_offsets.y) {
							pssm_coord = (directional_lights.data[i].shadow_matrix2 * v);
							z_range = directional_lights.data[i].shadow_z_range.y;

						} else if (depth_z < directional_lights.data[i].shadow_split_offsets.z) {
							pssm_coord = (directional_lights.data[i].shadow_matrix3 * v);
							z_range = directional_lights.data[i].shadow_z_range.z;

						} else {
							pssm_coord = (directional_lights.data[i].shadow_matrix4 * v);
							z_range = directional_lights.data[i].shadow_z_range.w;
						}
						pssm_coord *= 1.0 / pssm_coord.w;

						float depth = texture(sampler2D(directional_shadow_atlas, linear_sampler), pssm_coord.xy).r;
						float shadow = exp2(min(0.0, (pssm_coord.z - depth)) * (z_range * (INV_FOG_FADE * 1.4426950408889634)));

						shadow = mix(shadow, 1.0, smoothstep(fade_from, fade_to, -depth_z));

						shadow_attenuation = mix(vec3(1.0 - directional_lights.data[i].shadow_opacity), vec3(1.0), shadow);
					}
				}

				if (directional_lights.data[i].cloud_shadow_strength > 0.0) {
					float cloud_below = clamp(-dot(directional_lights.data[i].cloud_shadow_plane, vec4(view_pos, 1.0)), 0.0, 1.0);
					if (cloud_below > 0.0) {
						vec2 cloud_uv = vec2(dot(directional_lights.data[i].cloud_shadow_u.xyz, view_pos), dot(directional_lights.data[i].cloud_shadow_v.xyz, view_pos)) + vec2(directional_lights.data[i].cloud_shadow_u.w, directional_lights.data[i].cloud_shadow_v.w);
						shadow_attenuation *= mix(1.0, pow(max(textureLod(sampler2D(cloud_shadow_textures[i], cloud_shadow_sampler), cloud_uv, 0.0).r, 0.0), directional_lights.data[i].cloud_shadow_exponent), directional_lights.data[i].cloud_shadow_strength * cloud_below);
					}
				}

				total_light += shadow_attenuation * directional_lights.data[i].color * directional_lights.data[i].energy * henyey_greenstein(dot(view_dir, safe_normalize(directional_lights.data[i].direction)), params.phase_g) * directional_lights.data[i].volumetric_fog_energy;
			}
		}

#ifdef ENABLE_DDGI
		vec3 ddgi_world_pos = mat3(params.cam_rotation) * view_pos;
#ifdef DDGI_MEDIUM_DIRECTIONAL
		vec3 ddgi_moment[3];
		vec4 ddgi_medium = ddgi_sample_medium(ddgi_world_pos, ddgi_moment);
#else
		vec4 ddgi_medium = ddgi_sample_medium(ddgi_world_pos);
#endif
#endif

		// Compute light from sky
#ifdef ENABLE_DDGI
		if (params.ambient_inject > 0.0 && ddgi_medium.a < 1.0) {
#else
		if (params.ambient_inject > 0.0) {
#endif
			vec3 isotropic = vec3(0.0);
			vec3 anisotropic = vec3(0.0);
			if (params.sky_contribution > 0.0) {
				float mip_bias = 2.0 + total_density * (MAX_SKY_LOD - 2.0); // Not physically based, but looks nice
#ifdef USE_RADIANCE_OCTMAP_ARRAY
				isotropic = texture(sampler2DArray(sky_texture, linear_sampler_with_mipmaps), vec3(vec3_to_oct_with_border(vec3(0.0, 1.0, 0.0), params.sky_border_size), mip_bias)).rgb;
				if (params.phase_g != 0.0) {
					vec3 scatter_direction = (params.radiance_inverse_xform * view_dir) * sign(params.phase_g);
					anisotropic = texture(sampler2DArray(sky_texture, linear_sampler_with_mipmaps), vec3(vec3_to_oct_with_border(scatter_direction, params.sky_border_size), mip_bias)).rgb;
				}
#else
				isotropic = textureLod(sampler2D(sky_texture, linear_sampler_with_mipmaps), vec3_to_oct_with_border(vec3(0.0, 1.0, 0.0), params.sky_border_size), mip_bias).rgb;
				if (params.phase_g != 0.0) {
					vec3 scatter_direction = (params.radiance_inverse_xform * view_dir) * sign(params.phase_g);
					anisotropic = textureLod(sampler2D(sky_texture, linear_sampler_with_mipmaps), vec3_to_oct_with_border(scatter_direction, params.sky_border_size), mip_bias).rgb;
				}
#endif //USE_RADIANCE_OCTMAP_ARRAY
			}

#ifdef ENABLE_DDGI
			total_light += mix(params.ambient_color, mix(isotropic, anisotropic, abs(params.phase_g)), params.sky_contribution) * params.ambient_inject * (1.0 - ddgi_medium.a);
#else
			total_light += mix(params.ambient_color, mix(isotropic, anisotropic, abs(params.phase_g)), params.sky_contribution) * params.ambient_inject;
#endif
		}

#ifdef ENABLE_DDGI
		if (ddgi_medium.a > 0.0 && params.gi_inject > 0.0) {
#ifdef DDGI_MEDIUM_DIRECTIONAL
			vec3 ddgi_view = safe_normalize(ddgi_world_pos);
			vec3 ddgi_first = vec3(dot(ddgi_view, ddgi_moment[0]), dot(ddgi_view, ddgi_moment[1]), dot(ddgi_view, ddgi_moment[2]));
			vec3 ddgi_light = max(ddgi_medium.rgb + 3.0 * params.phase_g * ddgi_first, vec3(0.0));
			total_light += ddgi_light * (ddgi_medium.a * ddgi.energy * params.gi_inject);
#else
			total_light += ddgi_medium.rgb * (ddgi_medium.a * ddgi.energy * params.gi_inject);
#endif
		}
#endif

		//compute lights from cluster

		{ //omni lights

			uint cluster_omni_offset = cluster_offset;

			uint item_min;
			uint item_max;
			uint item_from;
			uint item_to;

			cluster_get_item_range(cluster_omni_offset + params.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

			for (uint i = item_from; i < item_to; i++) {
				uint mask = cluster_buffer.data[cluster_omni_offset + i];
				mask &= cluster_get_range_clip_mask(i, item_min, item_max);
				uint merged_mask = mask;

				while (merged_mask != 0) {
					uint bit = findLSB(merged_mask);
					merged_mask &= merged_mask - 1u;

					uint light_index = 32 * i + bit;
					float fog_energy = omni_lights.data[light_index].volumetric_fog_energy;
					if (fog_energy <= 0.001) {
						continue;
					}
					vec3 light_rel_vec = omni_lights.data[light_index].position - view_pos;
					float d_sq = dot(light_rel_vec, light_rel_vec);
					float inv_r = omni_lights.data[light_index].inv_radius;
					float shadow_attenuation = 1.0;

					if (d_sq * (inv_r * inv_r) < 1.0) {
						float inv_d = d_sq > 1e-12 ? inversesqrt(d_sq) : 0.0;
						float d = d_sq * inv_d;
						float attenuation = get_omni_attenuation(d, inv_r, omni_lights.data[light_index].attenuation, 0.35);

						vec3 light = omni_lights.data[light_index].color;

						float shadow_opacity = omni_lights.data[light_index].shadow_opacity;
						if (shadow_opacity > 0.001) {
							//has shadow
							vec4 uv_rect = omni_lights.data[light_index].atlas_rect;
							vec2 flip_offset = omni_lights.data[light_index].direction.xy;

							vec3 local_vert = (omni_lights.data[light_index].shadow_matrix * vec4(view_pos, 1.0)).xyz;

							float local_len_sq = dot(local_vert, local_vert);
							float inv_local_len = local_len_sq > 1e-12 ? inversesqrt(local_len_sq) : 0.0;
							float shadow_len = local_len_sq * inv_local_len;
							vec3 shadow_sample = local_vert * inv_local_len;

							if (shadow_sample.z >= 0.0) {
								uv_rect.xy += flip_offset;
							}

							shadow_sample.z = 1.0 + abs(shadow_sample.z);
							vec3 pos = vec3(shadow_sample.xy * (1.0 / shadow_sample.z), shadow_len - omni_lights.data[light_index].shadow_bias);
							pos.z *= inv_r;
							pos.z = 1.0 - pos.z;

							pos.xy = pos.xy * 0.5 + 0.5;
							pos.xy = uv_rect.xy + pos.xy * uv_rect.zw;

							float depth = texture(sampler2D(shadow_atlas, linear_sampler), pos.xy).r;

							if (pos.z < depth) {
								shadow_attenuation = mix(1.0 - shadow_opacity, 1.0, exp((pos.z - depth) / inv_r * LOCAL_INV_FOG_FADE));
							}
						}
						total_light += light * attenuation * shadow_attenuation * henyey_greenstein(dot(light_rel_vec * inv_d, view_dir), params.phase_g) * fog_energy;
					}
				}
			}
		}

		{ //spot lights

			uint cluster_spot_offset = cluster_offset + params.cluster_type_size;

			uint item_min;
			uint item_max;
			uint item_from;
			uint item_to;

			cluster_get_item_range(cluster_spot_offset + params.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

			for (uint i = item_from; i < item_to; i++) {
				uint mask = cluster_buffer.data[cluster_spot_offset + i];
				mask &= cluster_get_range_clip_mask(i, item_min, item_max);
				uint merged_mask = mask;

				while (merged_mask != 0) {
					uint bit = findLSB(merged_mask);
					merged_mask &= merged_mask - 1u;

					uint light_index = 32 * i + bit;
					float fog_energy = spot_lights.data[light_index].volumetric_fog_energy;
					if (fog_energy <= 0.001) {
						continue;
					}
					vec3 light_rel_vec = spot_lights.data[light_index].position - view_pos;
					float d_sq = dot(light_rel_vec, light_rel_vec);
					float inv_r = spot_lights.data[light_index].inv_radius;

					if (d_sq * (inv_r * inv_r) < 1.0) {
						float inv_d = d_sq > 1e-12 ? inversesqrt(d_sq) : 0.0;
						vec3 light_dir_norm = light_rel_vec * inv_d;
						vec3 spot_dir = spot_lights.data[light_index].direction;
						float cone_angle = spot_lights.data[light_index].cone_angle;
						float spot_cos = dot(-light_dir_norm, spot_dir);
						if (spot_cos <= cone_angle) {
							continue;
						}
						float d = d_sq * inv_d;
						float attenuation = get_omni_attenuation(d, inv_r, spot_lights.data[light_index].attenuation, 0.35);

						float spot_rim = max(0.0001, (1.0 - spot_cos) / (1.0 - cone_angle));
						attenuation *= 1.0 - pow(spot_rim, spot_lights.data[light_index].cone_attenuation);

						vec3 light = spot_lights.data[light_index].color;
						float shadow_attenuation = 1.0;

						float shadow_opacity = spot_lights.data[light_index].shadow_opacity;
						if (shadow_opacity > 0.001) {
							//has shadow
							vec4 uv_rect = spot_lights.data[light_index].atlas_rect;

							vec4 v = vec4(view_pos, 1.0);

							vec4 splane = (spot_lights.data[light_index].shadow_matrix * v);
							splane.z += spot_lights.data[light_index].shadow_bias;
							float safe_w = abs(splane.w) > 1e-6 ? splane.w : (splane.w >= 0.0 ? 1e-6 : -1e-6);
							splane *= 1.0 / safe_w;

							vec3 pos = vec3(splane.xy * uv_rect.zw + uv_rect.xy, splane.z);

							float depth = texture(sampler2D(shadow_atlas, linear_sampler), pos.xy).r;

							float z_far = 1.0 / max(inv_r, 1e-6);
							float z_near = min(0.025, z_far);
							float z_diff = z_far - z_near;
							float z_nf = z_near * z_far;
							float sample_dist = z_nf / max(z_near + clamp(pos.z, 0.0, 1.0) * z_diff, 1e-6);
							float occluder_dist = z_nf / max(z_near + clamp(depth, 0.0, 1.0) * z_diff, 1e-6);

							if (occluder_dist < sample_dist) {
								shadow_attenuation = mix(1.0 - shadow_opacity, 1.0, exp((occluder_dist - sample_dist) * LOCAL_INV_FOG_FADE));
							}
						}
						total_light += light * attenuation * shadow_attenuation * henyey_greenstein(dot(light_dir_norm, view_dir), params.phase_g) * fog_energy;
					}
				}
			}
		}

		{ //area lights

			uint cluster_area_offset = cluster_offset + params.cluster_type_size * 2;

			uint item_min;
			uint item_max;
			uint item_from;
			uint item_to;

			cluster_get_item_range(cluster_area_offset + params.max_cluster_element_count_div_32 + cluster_z, item_min, item_max, item_from, item_to);

			for (uint i = item_from; i < item_to; i++) {
				uint mask = cluster_buffer.data[cluster_area_offset + i];
				mask &= cluster_get_range_clip_mask(i, item_min, item_max);
				uint merged_mask = mask;

				while (merged_mask != 0) {
					uint bit = findLSB(merged_mask);
					merged_mask &= merged_mask - 1u;

					uint light_index = 32 * i + bit;
					float fog_energy = area_lights.data[light_index].volumetric_fog_energy;
					if (fog_energy <= 0.001) {
						continue;
					}
					float shadow_attenuation = 1.0;

					vec3 area_width = area_lights.data[light_index].area_width;
					vec3 area_height = area_lights.data[light_index].area_height;
					vec3 area_direction = area_lights.data[light_index].direction;
					float EPSILON = 1e-4f;
					float w_len_sq = dot(area_width, area_width);
					float h_len_sq = dot(area_height, area_height);

					if (w_len_sq > EPSILON && h_len_sq > EPSILON) {
						vec3 light_center = area_lights.data[light_index].position;
						vec3 light_to_vert = view_pos - light_center;
						float front_dot = dot(area_direction, light_to_vert);
						if (front_dot <= 0.0) {
							continue;
						}
						float inv_a_len = inversesqrt(w_len_sq);
						float inv_b_len = inversesqrt(h_len_sq);
						float a_half_len = 0.5 * w_len_sq * inv_a_len;
						float b_half_len = 0.5 * h_len_sq * inv_b_len;
						vec3 area_width_norm = area_width * inv_a_len;
						vec3 area_height_norm = area_height * inv_b_len;
						vec3 pos_local_to_light = vec3(dot(light_to_vert, area_width_norm), dot(light_to_vert, area_height_norm), -front_dot);
						vec3 closest_point_local_to_light = vec3(clamp(pos_local_to_light.x, -a_half_len, a_half_len), clamp(pos_local_to_light.y, -b_half_len, b_half_len), 0.0); // LIGHT SPACE
						float inv_center_range = area_lights.data[light_index].cone_attenuation;
						vec3 closest_point_on_light = light_center + closest_point_local_to_light.x * area_width_norm + closest_point_local_to_light.y * area_height_norm; // VIEW SPACE

						vec3 light_rel_vec = closest_point_on_light - view_pos;
						float rel_len_sq = dot(light_rel_vec, light_rel_vec);
						float inv_rel_len = rel_len_sq > EPSILON * EPSILON ? inversesqrt(rel_len_sq) : 0.0;
						float d = rel_len_sq * inv_rel_len;

						// Due to jitter, we get extreme flickering at voxels intersecting the light.
						// A quick fix is to set the distance to be at least 1.0. This has the side effect,
						// that a light with a range of less than 1.0 will not affect fog, but that is an uncommon scenario.
						vec3 light_vec = inv_rel_len > 0.0 ? light_rel_vec * inv_rel_len : area_direction;
						d = max(d, 1.0);

						if (d * inv_center_range < 1.0) { // view_pos in range
							// solid angle already decreases by inverse square, but subtracting 1 leads to results closer to spotlight, I'm somewhat unsure why
							float attenuation = get_omni_attenuation(d, area_lights.data[light_index].inv_radius, area_lights.data[light_index].attenuation - 1.0, 0.0001);
							vec3 h_area_width = area_width * 0.5;
							vec3 h_area_height = area_height * 0.5;
							vec3 light_points[4];
							light_points[0] = light_center - h_area_width - h_area_height - view_pos;
							light_points[1] = light_center + h_area_width - h_area_height - view_pos;
							light_points[2] = light_center + h_area_width + h_area_height - view_pos;
							light_points[3] = light_center - h_area_width + h_area_height - view_pos;

							float cutoff = smoothstep(0.0, 0.1, front_dot);
							float ltc_diffuse = 0.0;
							vec3 normal = light_vec;
							float max_mipmap = area_lights.data[light_index].cone_angle;
							vec3 texture_color = vec3(1.0);
							ltc_evaluate_diff(normal, light_points, area_lights.data[light_index].projector_rect, max_mipmap, area_light_atlas, linear_sampler_with_mipmaps, ltc_diffuse, texture_color);
							attenuation *= ltc_diffuse * cutoff;
							vec3 light_color = area_lights.data[light_index].color * texture_color;

							float shadow_opacity = area_lights.data[light_index].shadow_opacity;
							if (shadow_opacity > 0.001) {
								//has shadow
								vec4 uv_rect = area_lights.data[light_index].atlas_rect;

								vec3 local_vert = (area_lights.data[light_index].shadow_matrix * vec4(view_pos, 1.0)).xyz;

								float local_len_sq = dot(local_vert, local_vert);
								float inv_local_len = local_len_sq > 1e-12 ? inversesqrt(local_len_sq) : 0.0;
								float shadow_len = local_len_sq * inv_local_len;
								vec3 shadow_sample = local_vert * inv_local_len;

								shadow_sample.z = 1.0 + abs(shadow_sample.z);
								vec3 pos = vec3(shadow_sample.xy * (1.0 / shadow_sample.z), shadow_len - area_lights.data[light_index].shadow_bias);
								pos.z *= inv_center_range;
								pos.z = 1.0 - pos.z;

								pos.xy = pos.xy * 0.5 + 0.5;
								pos.xy = uv_rect.xy + pos.xy * uv_rect.zw;

								float depth = texture(sampler2D(shadow_atlas, linear_sampler), pos.xy).r;

								if (pos.z < depth) {
									shadow_attenuation = mix(1.0 - shadow_opacity, 1.0, exp((pos.z - depth) / inv_center_range * INV_FOG_FADE));
								}
							}
							float cos_theta = rel_len_sq > EPSILON ? dot(light_vec, view_dir) : 0.0;
							total_light += light_color * attenuation * shadow_attenuation * henyey_greenstein(cos_theta, params.phase_g) * fog_energy;
						}
					}
				}
			}
		}

#ifdef ENABLE_DDGI
		vec3 world_pos = ddgi_world_pos;
#elif defined(ENABLE_SDFGI)
		vec3 world_pos = mat3(params.cam_rotation) * view_pos;
#else
		vec3 world_pos = params.max_voxel_gi_instances > 0u ? (mat3(params.cam_rotation) * view_pos) : vec3(0.0);
#endif

		for (uint i = 0; i < params.max_voxel_gi_instances; i++) {
			vec3 position = (voxel_gi_instances.data[i].xform * vec4(world_pos, 1.0)).xyz;

			//this causes corrupted pixels, i have no idea why..
			if (all(bvec2(all(greaterThanEqual(position, vec3(0.0))), all(lessThan(position, voxel_gi_instances.data[i].bounds))))) {
				position /= voxel_gi_instances.data[i].octree_size;

				vec4 light = vec4(0.0);
				for (uint j = 0; j < voxel_gi_instances.data[i].mipmaps; j++) {
					vec4 slight = textureLod(sampler3D(voxel_gi_textures[i], linear_sampler_with_mipmaps), position, float(j));
					float a = (1.0 - light.a);
					light += a * slight;
				}

				light.rgb *= voxel_gi_instances.data[i].dynamic_range * params.gi_inject * voxel_gi_instances.data[i].exposure_normalization;

				total_light += light.rgb;
			}
		}

		//sdfgi
#ifdef ENABLE_SDFGI

		{
			float blend = -1.0;
			vec3 ambient_total = vec3(0.0);

			for (uint i = 0; i < sdfgi.max_cascades; i++) {
				vec3 cascade_pos = (world_pos - sdfgi.cascades[i].position) * sdfgi.cascades[i].to_probe;

				if (any(lessThan(cascade_pos, vec3(0.0))) || any(greaterThanEqual(cascade_pos, sdfgi.cascade_probe_size))) {
					continue; //skip cascade
				}

				vec3 base_pos = floor(cascade_pos);
				ivec3 probe_base_pos = ivec3(base_pos);

				vec4 ambient_accum = vec4(0.0);

				ivec3 tex_pos = ivec3(probe_base_pos.xy, int(i));
				tex_pos.x += probe_base_pos.z * sdfgi.probe_axis_size;

				for (uint j = 0; j < 8; j++) {
					ivec3 offset = (ivec3(j) >> ivec3(0, 1, 2)) & ivec3(1, 1, 1);
					ivec3 probe_posi = probe_base_pos;
					probe_posi += offset;

					// Compute weight

					vec3 probe_pos = vec3(probe_posi);
					vec3 probe_to_pos = cascade_pos - probe_pos;

					vec3 trilinear = vec3(1.0) - abs(probe_to_pos);
					float weight = trilinear.x * trilinear.y * trilinear.z;

					// Compute lightprobe occlusion

					if (sdfgi.use_occlusion) {
						ivec3 occ_indexv = abs((sdfgi.cascades[i].probe_world_offset + probe_posi) & ivec3(1, 1, 1)) * ivec3(1, 2, 4);
						vec4 occ_mask = mix(vec4(0.0), vec4(1.0), equal(ivec4(occ_indexv.x | occ_indexv.y), ivec4(0, 1, 2, 3)));

						vec3 occ_pos = clamp(cascade_pos, probe_pos - sdfgi.occlusion_clamp, probe_pos + sdfgi.occlusion_clamp) * sdfgi.probe_to_uvw;
						occ_pos.z += float(i);
						if (occ_indexv.z != 0) { //z bit is on, means index is >=4, so make it switch to the other half of textures
							occ_pos.x += 1.0;
						}

						occ_pos *= sdfgi.occlusion_renormalize;
						float occlusion = dot(textureLod(sampler3D(sdfgi_occlusion_texture, linear_sampler), occ_pos, 0.0), occ_mask);

						weight *= max(occlusion, 0.01);
					}

					// Compute ambient texture position

					ivec3 uvw = tex_pos;
					uvw.xy += offset.xy;
					uvw.x += offset.z * sdfgi.probe_axis_size;

					vec3 ambient = texelFetch(sampler2DArray(sdfgi_ambient_texture, linear_sampler), uvw, 0).rgb;

					ambient_accum.rgb += ambient * weight * sdfgi.cascades[i].exposure_normalization;
					ambient_accum.a += weight;
				}

				if (ambient_accum.a > 0) {
					ambient_accum.rgb /= ambient_accum.a;
				}
				ambient_total = ambient_accum.rgb;
				break;
			}

			total_light += ambient_total * params.gi_inject;
		}

#endif
	}

	vec4 final_density = vec4(total_light * scattering + emission, total_density);
	bool is_reprojected_density_invalid = vf_has_nonfinite(reprojected_density);
	bool is_final_density_invalid = vf_has_nonfinite(final_density);

	if (is_final_density_invalid) {
		final_density = is_reprojected_density_invalid ? vec4(0.0) : reprojected_density;
	} else if (!is_reprojected_density_invalid) {
		final_density = mix(final_density, reprojected_density, params.temporal_clamp ? 0.0 : reproject_amount);
	}
	final_density = clamp(final_density, vec4(0.0), vec4(65504.0));

	imageStore(density_map, pos, final_density);
#ifdef NO_IMAGE_ATOMICS
	if (pos_density != 0u) {
		density_only_map[lpos * 2u] = 0u;
	}
	if (neg_density != 0u) {
		density_only_map[lpos * 2u + 1u] = 0u;
	}
	if (scattering_u != 0u) {
		light_only_map[lpos] = 0u;
	}
	if (emission_u != 0u) {
		emissive_only_map[lpos] = 0u;
	}
#else
	if (split_density) {
		if (pos_density != 0u) {
			imageStore(density_only_map, ivec3(pos.xy, pos.z * 2), uvec4(0));
		}
		if (neg_density != 0u) {
			imageStore(density_only_map, ivec3(pos.xy, pos.z * 2 + 1), uvec4(0));
		}
	} else if (local_density != 0u) {
		imageStore(density_only_map, pos, uvec4(0));
	}
	if (exact_color) {
		if (any(notEqual(exact_light_u, uvec4(0u)))) {
			ivec3 light_pos = ivec3(pos.xy, pos.z * 4);
			for (int c = 0; c < 4; c++) {
				if (exact_light_u[c] != 0u) {
					imageStore(light_only_map, light_pos + ivec3(0, 0, c), uvec4(0));
				}
			}
		}
		if (any(notEqual(exact_emit_u, uvec3(0u)))) {
			ivec3 emission_pos = ivec3(pos.xy, pos.z * 3);
			for (int c = 0; c < 3; c++) {
				if (exact_emit_u[c] != 0u) {
					imageStore(emissive_only_map, emission_pos + ivec3(0, 0, c), uvec4(0));
				}
			}
		}
	} else {
		if (scattering_u != 0u) {
			imageStore(light_only_map, pos, uvec4(0));
		}
		if (emission_u != 0u) {
			imageStore(emissive_only_map, pos, uvec4(0));
		}
	}
#endif
#endif

#ifdef MODE_FOG

	ivec3 pos = ivec3(gl_GlobalInvocationID.xy, 0);

	if (any(greaterThanEqual(pos, params.fog_volume_size))) {
		return; //do not compute
	}

	if (!(params.fog_frustum_end > 0.0)) {
		for (int i = 0; i < params.fog_volume_size.z; i++) {
			imageStore(fog_map, pos + ivec3(0, 0, i), vec4(0.0, 0.0, 0.0, 1.0));
		}
		return;
	}

	vec4 fog_accum = vec4(0.0, 0.0, 0.0, 1.0);
	float prev_z = 0.0;

	vec2 column_ndc = (vec2(pos.xy) + 0.5) * fog_cell_size.xy * 2.0 - 1.0;
	vec2 column_slope = column_ndc * (params.fog_frustum_size_end - params.fog_frustum_size_begin) * (1.0 / params.fog_frustum_end);
	float path_scale = sqrt(1.0 + dot(column_slope, column_slope));

	for (int i = 0; i < params.fog_volume_size.z; i++) {
		ivec3 fog_pos = pos + ivec3(0, 0, i);
		vec4 fog = imageLoad(density_map, fog_pos);
		float z = get_depth_at_pos(fog_cell_size.z, i);
		if (fog.a > 0.0) {
			float d = abs(prev_z - z) * path_scale;
			float tau = d * fog.a;
			float transmittance = exp2(-tau * 1.4426950408889634);
			vec3 in_scatter = tau > 0.05 ? fog.rgb * ((1.0 - transmittance) / fog.a) : fog.rgb * (d * (1.0 - tau * (0.5 - tau * (1.0 / 6.0 - tau * (1.0 / 24.0)))));
			fog_accum.rgb += in_scatter * fog_accum.a;
			fog_accum.a *= transmittance;
		}
		prev_z = z;
		vec4 final_fog = vf_has_nonfinite(fog_accum) ? vec4(0.0) : clamp(fog_accum, vec4(0.0), vec4(65504.0));
		imageStore(fog_map, fog_pos, final_fog);
	}

#endif

#ifdef MODE_FILTER
	ivec3 pos = ivec3(gl_GlobalInvocationID.xyz);
	ivec3 max_pos = params.fog_volume_size - ivec3(1);
	int axis = params.filter_axis;
	if (axis == 0 || axis == 1) {
		ivec3 wg_origin = ivec3(gl_WorkGroupID.xy * 8u, gl_WorkGroupID.z);
		bool in_z = wg_origin.z < params.fog_volume_size.z;
		if (in_z) {
			uint lid = gl_LocalInvocationIndex;
			for (uint idx = lid; idx < 112u; idx += 64u) {
				ivec3 sp;
				if (axis == 0) {
					int ly = int(idx / 14u);
					int lx = int(idx - uint(ly) * 14u);
					sp = ivec3(wg_origin.x + lx - 3, wg_origin.y + ly, wg_origin.z);
				} else {
					int ly = int(idx / 8u);
					int lx = int(idx - uint(ly) * 8u);
					sp = ivec3(wg_origin.x + lx, wg_origin.y + ly - 3, wg_origin.z);
				}
				s_fog_filter[idx] = imageLoad(source_map, clamp(sp, ivec3(0), max_pos));
			}
		}
		memoryBarrierShared();
		barrier();
		if (any(greaterThanEqual(pos, params.fog_volume_size))) {
			return;
		}
		int lx = int(gl_LocalInvocationID.x);
		int ly = int(gl_LocalInvocationID.y);
		int center = axis == 0 ? (ly * 14 + lx + 3) : ((ly + 3) * 8 + lx);
		int stride = axis == 0 ? 1 : 8;
		vec4 accum = s_fog_filter[center] * 0.214607 +
				(s_fog_filter[center - stride] + s_fog_filter[center + stride]) * 0.189879 +
				(s_fog_filter[center - stride * 2] + s_fog_filter[center + stride * 2]) * 0.131514 +
				(s_fog_filter[center - stride * 3] + s_fog_filter[center + stride * 3]) * 0.071303;
		imageStore(dest_map, pos, accum);
		return;
	}
	if (any(greaterThanEqual(pos, params.fog_volume_size))) {
		return;
	}
	ivec3 offset = ivec3(0, 0, 1);
	vec4 accum = imageLoad(source_map, pos) * 0.214607 +
			(imageLoad(source_map, clamp(pos - offset, ivec3(0), max_pos)) + imageLoad(source_map, clamp(pos + offset, ivec3(0), max_pos))) * 0.189879 +
			(imageLoad(source_map, clamp(pos - offset * 2, ivec3(0), max_pos)) + imageLoad(source_map, clamp(pos + offset * 2, ivec3(0), max_pos))) * 0.131514 +
			(imageLoad(source_map, clamp(pos - offset * 3, ivec3(0), max_pos)) + imageLoad(source_map, clamp(pos + offset * 3, ivec3(0), max_pos))) * 0.071303;
	imageStore(dest_map, pos, accum);
#endif

#ifdef MODE_TEMPORAL
	ivec3 pos = ivec3(gl_GlobalInvocationID.xyz);
	ivec3 max_pos = params.fog_volume_size - ivec3(1);
	ivec3 wg_origin = ivec3(gl_WorkGroupID.xy * 8u, gl_WorkGroupID.z);
	if (wg_origin.z < params.fog_volume_size.z) {
		int zm = max(wg_origin.z - 1, 0);
		int zc = wg_origin.z;
		int zp = min(wg_origin.z + 1, max_pos.z);
		for (uint idx = gl_LocalInvocationIndex; idx < 100u; idx += 64u) {
			int ty = int(idx / 10u);
			int tx = int(idx - uint(ty) * 10u);
			ivec2 xy = clamp(wg_origin.xy + ivec2(tx - 1, ty - 1), ivec2(0), max_pos.xy);
			vec4 v0 = imageLoad(source_map, ivec3(xy, zm));
			vec4 v1 = imageLoad(source_map, ivec3(xy, zc));
			vec4 v2 = imageLoad(source_map, ivec3(xy, zp));
			s_fog_min[ty][tx] = min(min(v0, v1), v2);
			s_fog_max[ty][tx] = max(max(v0, v1), v2);
		}
	}
	memoryBarrierShared();
	barrier();
	if (any(greaterThanEqual(pos, params.fog_volume_size))) {
		return;
	}

	int lx = int(gl_LocalInvocationID.x);
	int ly = int(gl_LocalInvocationID.y);
	vec4 current = imageLoad(source_map, pos);

	vec3 fog_unit_pos = vec3(pos) * fog_cell_size + fog_cell_size * 0.5;
	fog_unit_pos.z = pow(fog_unit_pos.z, params.detail_spread);
	vec3 view_pos = vec3((fog_unit_pos.xy * 2.0 - 1.0) * mix(params.fog_frustum_size_begin, params.fog_frustum_size_end, vec2(fog_unit_pos.z)), -params.fog_frustum_end * fog_unit_pos.z);
	view_pos.y = -view_pos.y;

	vec3 prev_view = (params.to_prev_view * vec4(view_pos, 1.0)).xyz;
	prev_view.y = -prev_view.y;
	prev_view.z /= -params.fog_frustum_end;

	vec4 result = current;
	if (prev_view.z > 0.0 && prev_view.z < 1.0) {
		prev_view.xy /= mix(params.fog_frustum_size_begin, params.fog_frustum_size_end, vec2(prev_view.z));
		prev_view.xy = prev_view.xy * 0.5 + 0.5;
		if (all(greaterThan(prev_view.xy, vec2(0.0))) && all(lessThan(prev_view.xy, vec2(1.0)))) {
			prev_view.z = pow(prev_view.z, 1.0 / params.detail_spread);
			vec4 history = textureLod(sampler3D(prev_density_texture, linear_sampler), prev_view, 0.0);
			if (!vf_has_nonfinite(history)) {
				vec4 neighborhood_min = s_fog_min[ly + 1][lx + 1];
				vec4 neighborhood_max = s_fog_max[ly + 1][lx + 1];
				for (int dy = 0; dy <= 2; dy++) {
					for (int dx = 0; dx <= 2; dx++) {
						if (dx == 1 && dy == 1) {
							continue;
						}
						neighborhood_min = min(neighborhood_min, s_fog_min[ly + dy][lx + dx]);
						neighborhood_max = max(neighborhood_max, s_fog_max[ly + dy][lx + dx]);
					}
				}
				vec4 clamped_history = clamp(history, neighborhood_min, neighborhood_max);
				result = mix(current, clamped_history, params.temporal_blend);
#ifndef NO_IMAGE_ATOMICS
				if (params.debug_history_clamp) {
					vec4 moved = abs(history - clamped_history);
					vec4 reference = max(history, current);
					const vec3 luminance = vec3(0.2126, 0.7152, 0.0722);
					float amount = max(dot(moved.rgb, luminance) / max(dot(reference.rgb, luminance), 1e-4), moved.a / max(reference.a, 1e-4));
					imageAtomicMax(history_clamp_map, pos.xy, floatBitsToUint(clamp(amount, 0.0, 1.0)));
				}
#endif
			}
		}
	}

	imageStore(dest_map, pos, result);
#endif

#ifdef MODE_COPY
	ivec3 pos = ivec3(gl_GlobalInvocationID.xyz);
	if (any(greaterThanEqual(pos, params.fog_volume_size))) {
		return; //do not compute
	}

	imageStore(dest_map, pos, imageLoad(source_map, pos));

#endif
}
