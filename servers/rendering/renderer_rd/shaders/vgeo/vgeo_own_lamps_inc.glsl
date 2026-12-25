#define OWN_LIGHT_LAMPS (1u << 16)
#define OWN_LIGHT_OCCLUSION (1u << 17)
#define OWN_LIGHT_DECALS (1u << 18)
#define OWN_LIGHT_PROBES (1u << 19)
#define OWN_LIGHT_NORMALS_ONLY (1u << 20)
#define OWN_LIGHT_BOUNCE (1u << 21)
#define OWN_LIGHT_WEATHER (1u << 22)
#define OWN_LIGHT_SCREEN_MIRROR (1u << 23)
#define OWN_LIGHT_BOUNCE_SOURCE (1u << 24)
#define OWN_LIGHT_MIRROR_SOURCE (1u << 25)
#define OWN_LIGHT_SKIP_COVERED (1u << 26)
#define OWN_LIGHT_FULL_HIGHLIGHTS (1u << 27)
#define OWN_LIGHT_MIRROR_INPUTS (1u << 28)
#define OWN_LIGHT_SKIP_COVERED_TEXTURES (1u << 29)

#define MAX_VIEWS 2
#include "../decal_data_inc.glsl"
#include "../half_inc.glsl"
#include "../light_data_inc.glsl"
#include "../scene_data_inc.glsl"

#define SCREEN_SPACE_EFFECTS_FLAGS_RESOLVE_SSR (1u << 3)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS (1u << 4)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_BENT_NORMALS (1u << 5)
#define SCREEN_SPACE_EFFECTS_FLAGS_STOCHASTIC_SSR (1u << 6)
#define SCREEN_SPACE_EFFECTS_FLAGS_LIGHTING_SOURCES (1u << 7)
#define SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_PROBES (1u << 10)
#define SCREEN_SPACE_EFFECTS_FLAGS_UNIFIED_LOOKUP (1u << 13)
#define SCREEN_SPACE_EFFECTS_FLAGS_HORIZON_GEOMETRIC (1u << 14)
#define SHADING_FLAGS_SKIP_UNLIT_SURFACES (1u << 0)

layout(set = 0, binding = 30, std140) uniform OwnLightUniforms {
	uint cluster_shift;
	uint cluster_width;
	uint cluster_type_size;
	uint max_cluster_element_count_div_32;
	uint ss_effects_flags;
	uint shading_flags;
	uint shader_choices;
	bool has_area_lights;
	float ssao_light_affect;
	float ssao_ao_affect;
	bool multi_bounce;
	uint suns;
	float ss_exposure;
	float mirror_level_bias;
	bool opens_engine_mirror;
} implementation_data;

layout(set = 0, binding = 31, std140) uniform SceneDataBlock {
	SceneData data;
} scene_data_block;

layout(set = 0, binding = 32, std430) restrict readonly buffer OmniLights {
	LightData data[];
} omni_lights;

layout(set = 0, binding = 33, std430) restrict readonly buffer SpotLights {
	LightData data[];
} spot_lights;

layout(set = 0, binding = 34, std430) restrict readonly buffer AreaLights {
	LightData data[];
} area_lights;

layout(set = 0, binding = 35, std430) restrict readonly buffer ReflectionProbeData {
	ReflectionData data[];
} reflections;

layout(set = 0, binding = 36, std430) restrict readonly buffer Decals {
	DecalData data[];
} decals;

layout(set = 0, binding = 37, std430) restrict readonly buffer ClusterBuffer {
	uint data[];
} cluster_buffer;

layout(set = 0, binding = 38) uniform texture2D shadow_atlas;
layout(set = 0, binding = 39) uniform texture2D area_light_atlas;
layout(set = 0, binding = 40) uniform texture2D ltc_lut1;
layout(set = 0, binding = 41) uniform texture2D ltc_lut2;
layout(set = 0, binding = 42) uniform texture2D own_textures[10];
layout(set = 0, binding = 43) uniform texture2DArray own_layered_textures[2];
layout(set = 0, binding = 44) uniform sampler own_samplers[3];
layout(set = 0, binding = 45, std140) uniform DirectionalLights {
	DirectionalLightData data[8];
} directional_lights;

layout(rgba16f, set = 0, binding = 53) uniform writeonly image2D out_bounce_source;
layout(rgba16f, set = 0, binding = 54) uniform writeonly image2D out_mirror_source;
layout(rgba16f, set = 0, binding = 55) uniform writeonly image2D out_added_mirror;
layout(rgba8, set = 0, binding = 56) uniform writeonly image2D out_mirror_weight;

#define decal_atlas_srgb own_textures[0]
#define ao_buffer own_textures[1]
#define bent_normal_buffer own_textures[2]
#define scene_depth_buffer own_textures[3]
#define decal_atlas own_textures[4]
#define other_sun_clouds own_textures[5]
#define ssil_buffer own_textures[6]
#define ssr_buffer own_textures[7]
#define ssr_mip_level_buffer own_textures[8]
#define ss_exposure_texture own_textures[9]
#define reflection_atlas own_layered_textures[0]
#define sscs_buffer own_layered_textures[1]
#define shadow_sampler own_samplers[0]
#define light_projector_sampler own_samplers[1]
#define decal_sampler own_samplers[2]
#define SAMPLER_NEAREST_CLAMP clamp_linear_sampler
#define SAMPLER_LINEAR_CLAMP clamp_linear_sampler
#define SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP clamp_linear_sampler
#define DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP clamp_linear_sampler
#define MAX_ROUGHNESS_LOD resolve_frame.radiance_params.z
#define REFLECTION_MULTIPLIER 1.0

#define OWN_FACT_AREA_LIGHTS (1u << 16)
#define OWN_FACT_MULTI_BOUNCE (1u << 17)
#define OWN_FACT_OPENS_ENGINE_MIRROR (1u << 18)
#define OWN_FACT_TILES_WITHOUT_LAMPS (1u << 19)
#define OWN_FACT_TILES_WITH_LAMPS (1u << 20)
#define OWN_FACT_LAMPS_LAST (1u << 21)

uint own_shader_choices() {
	return sc_knows_numbers ? sc_shader_choices : implementation_data.shader_choices;
}

uint own_suns() {
	return sc_knows_numbers ? sc_light_facts & 0xFFFFu : implementation_data.suns;
}

bool own_has_effect(uint p_flag) {
	return ((sc_knows_numbers ? sc_effects : implementation_data.ss_effects_flags) & p_flag) != 0u;
}

bool own_has_fact(uint p_fact, bool p_value) {
	return sc_knows_numbers ? (sc_light_facts & p_fact) != 0u : p_value;
}

bool sc_use_light_projector() {
	return bitfieldExtract(own_shader_choices(), 1, 1) != 0u;
}

bool sc_use_light_soft_shadows() {
	return bitfieldExtract(own_shader_choices(), 2, 1) != 0u;
}

bool sc_decal_use_mipmaps() {
	return bitfieldExtract(own_shader_choices(), 4, 1) != 0u;
}

bool sc_projector_use_mipmaps() {
	return bitfieldExtract(own_shader_choices(), 5, 1) != 0u;
}

uint sc_soft_shadow_samples() {
	return bitfieldExtract(own_shader_choices(), 8, 6);
}

uint sc_penumbra_shadow_samples() {
	return bitfieldExtract(own_shader_choices(), 14, 6);
}

uint sc_directional_soft_shadow_samples() {
	return bitfieldExtract(own_shader_choices(), 20, 6);
}

uint sc_directional_penumbra_shadow_samples() {
	return bitfieldExtract(own_shader_choices(), 26, 6);
}

bool sc_use_direct_shadow() {
	return false;
}

bool sc_use_direct_resampled() {
	return false;
}

#define direct_shadow_slots own_layered_textures[1]
#define direct_shadow_factors own_layered_textures[1]
const int direct_head_layer = -1;
const int direct_tail_layer = -1;
const vec3 direct_tail_color = vec3(0.0);

vec4 own_frag_coord = vec4(0.0);
bool own_burley = false;
uint own_layers = 0u;
vec3 own_vertex = vec3(0.0);
vec3 own_vertex_ddx = vec3(0.0);
vec3 own_vertex_ddy = vec3(0.0);
float own_decal_coverage = 0.0;
vec3 own_decal_emission = vec3(0.0);
vec3 own_base_albedo = vec3(0.0);
float own_base_metallic = 0.0;
float own_base_share = 1.0;
vec3 own_direct_diffuse = vec3(0.0);
vec3 own_bounce_source = vec3(0.0);
vec3 own_hidden_mirror = vec3(0.0);
vec3 own_added_mirror = vec3(0.0);
vec3 own_mirror_weight = vec3(0.0);
float own_mirror_strength = 0.0;

#define LIGHT_FRAG_COORD own_frag_coord
#define LIGHT_BURLEY_CHOICE own_burley
#define DIFFUSE_BURLEY
#define SPECULAR_SCHLICK_GGX
#include "../scene_forward_lights_inc.glsl"

void own_light_begin(uint p_batch, vec2 p_frag_coord, vec3 p_from_camera, vec3 p_ddx, vec3 p_ddy) {
	mat3 to_view = mat3(resolve_frame.view_matrix);
	own_frag_coord = vec4(p_frag_coord, 0.0, 1.0);
	own_layers = surface_batches.items[p_batch].bin;
	own_vertex = to_view * p_from_camera;
	own_vertex_ddx = to_view * p_ddx;
	own_vertex_ddy = to_view * p_ddy;
}

uint own_cluster_offset(uint p_type) {
	uvec2 cluster_pos = uvec2(own_frag_coord.xy) >> implementation_data.cluster_shift;
	return (implementation_data.cluster_width * cluster_pos.y + cluster_pos.x) * (implementation_data.max_cluster_element_count_div_32 + 32u) + implementation_data.cluster_type_size * p_type;
}

uvec4 own_cluster_range(uint p_offset) {
	uint cluster_z = uint(clamp((-own_vertex.z / scene_data_block.data.z_far) * 32.0, 0.0, 31.0));
	uint item_min_max = cluster_buffer.data[p_offset + implementation_data.max_cluster_element_count_div_32 + cluster_z];
	uint item_min = item_min_max & 0xFFFFu;
	uint item_max = item_min_max >> 16u;
	return uvec4(item_min, item_max, item_min >> 5u, item_max == 0u ? 0u : ((item_max - 1u) >> 5u) + 1u);
}

uint own_cluster_mask(uint p_offset, uint p_word, uvec4 p_range) {
	int local_min = clamp(int(p_range.x) - int(p_word) * 32, 0, 31);
	int mask_width = min(int(p_range.y) - int(p_range.x), 32 - local_min);
	return cluster_buffer.data[p_offset + p_word] & bitfieldInsert(0u, 0xFFFFFFFFu, local_min, mask_width);
}

bool own_is_in_reach(vec4 p_reach, float p_slack) {
	vec3 to_lamp = (p_reach.xyz - own_vertex) * p_reach.w;
	return dot(to_lamp, to_lamp) < p_slack;
}

bool own_is_near_lamp(ivec2 p_pixel, float p_slack, float p_depth_slack) {
	own_frag_coord = vec4(vec2(p_pixel) + 0.5, 0.0, 1.0);
	float depth = texelFetch(sampler2D(scene_depth_buffer, clamp_linear_sampler), p_pixel, 0).r;
	vec4 place = scene_data_block.data.inv_projection_matrix * vec4(own_frag_coord.xy * resolve_frame.viewport_params.zw * 2.0 - 1.0, depth, 1.0);
	if (place.w <= 0.0) {
		return false;
	}
	vec3 seen = place.xyz / place.w;
	for (uint type = 0u; type < (own_has_fact(OWN_FACT_AREA_LIGHTS, implementation_data.has_area_lights) ? 3u : 2u); type++) {
		uint offset = own_cluster_offset(type);
		own_vertex = seen * (1.0 - p_depth_slack);
		uvec4 front = own_cluster_range(offset);
		own_vertex = seen * (1.0 + p_depth_slack);
		uvec4 back = own_cluster_range(offset);
		own_vertex = seen;
		for (uint i = min(front.z, back.z); i < max(front.w, back.w); i++) {
			uint mask = own_cluster_mask(offset, i, front) | own_cluster_mask(offset, i, back);
			while (mask != 0u) {
				uint bit = uint(findMSB(mask));
				mask &= ~(1u << bit);
				uint index = 32u * i + bit;
				if (type == 2u || own_is_in_reach(type == 0u ? vec4(omni_lights.data[index].position, omni_lights.data[index].inv_radius) : vec4(spot_lights.data[index].position, spot_lights.data[index].inv_radius), p_slack)) {
					return true;
				}
			}
		}
	}
	return false;
}

vec3 own_lamp_light(ShadedSurface p, vec3 p_f0, vec3 p_energy, vec3 p_diffuse_albedo) {
	mat3 to_view = mat3(resolve_frame.view_matrix);
	vec3 normal = to_view * p.normal;
	vec3 view = to_view * p.view;
	float taa_frame_count = scene_data_block.data.taa_frame_count;
	vec2 screen_uv = own_frag_coord.xy * resolve_frame.viewport_params.zw;
	vec3 diffuse_light = vec3(0.0);
	vec3 specular_light = vec3(0.0);
	float alpha = 1.0;
	own_burley = p.burley;
	for (uint type = 0u; type < (own_has_fact(OWN_FACT_AREA_LIGHTS, implementation_data.has_area_lights) ? 3u : 2u); type++) {
		uint offset = own_cluster_offset(type);
		uvec4 range = own_cluster_range(offset);
		for (uint i = range.z; i < range.w; i++) {
			uint mask = own_cluster_mask(offset, i, range);
			while (mask != 0u) {
				uint bit = uint(findMSB(mask));
				mask &= ~(1u << bit);
				uint index = 32u * i + bit;
				if (type == 0u) {
					if ((omni_lights.data[index].mask & own_layers) != 0u) {
						light_process_omni(index, own_vertex, view, normal, own_vertex_ddx, own_vertex_ddy, p_f0, p.filtered_roughness, p.metallic, taa_frame_count, p.albedo, alpha, screen_uv, p_energy, diffuse_light, specular_light);
					}
				} else if (type == 1u) {
					if ((spot_lights.data[index].mask & own_layers) != 0u) {
						light_process_spot(index, own_vertex, view, normal, own_vertex_ddx, own_vertex_ddy, p_f0, p.filtered_roughness, p.metallic, taa_frame_count, p.albedo, alpha, screen_uv, p_energy, diffuse_light, specular_light);
					}
				} else if ((area_lights.data[index].mask & own_layers) != 0u) {
					light_process_area(index, own_vertex, view, normal, own_vertex_ddx, own_vertex_ddy, p_f0, p.filtered_roughness, p.metallic, taa_frame_count, p.albedo, alpha, screen_uv, p_energy, diffuse_light, specular_light);
				}
			}
		}
	}
	diffuse_light *= p_diffuse_albedo * (1.0 - p.metallic);
	own_direct_diffuse += diffuse_light;
	return diffuse_light + specular_light;
}

uint own_main_sun() {
	return bitfieldExtract(own_suns(), 8, 3);
}

bool own_main_sun_reaches() {
	return (directional_lights.data[own_main_sun()].mask & own_layers) != 0u;
}

float own_sun_contact_shadow(uint p_index, float p_shadow) {
	uint layer = directional_lights.data[p_index].sscs_index;
	if (p_shadow <= 0.0 || layer == 0xFFFFFFFFu || !own_has_effect(SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS)) {
		return p_shadow;
	}
	return min(p_shadow, textureLod(sampler2DArray(sscs_buffer, clamp_linear_sampler), vec3(own_frag_coord.xy * resolve_frame.viewport_params.zw, float(layer)), 0.0).r);
}

float own_other_sun_tap(uint p_index, uint p_cascade, vec3 p_normal_bias, float p_blur) {
	vec4 v = vec4(own_vertex + directional_lights.data[p_index].direction * directional_lights.data[p_index].shadow_bias[p_cascade] + p_normal_bias * directional_lights.data[p_index].shadow_normal_bias[p_cascade], 1.0);
	vec4 coord;
	if (p_cascade == 0u) {
		coord = directional_lights.data[p_index].shadow_matrix1 * v;
	} else if (p_cascade == 1u) {
		coord = directional_lights.data[p_index].shadow_matrix2 * v;
	} else if (p_cascade == 2u) {
		coord = directional_lights.data[p_index].shadow_matrix3 * v;
	} else {
		coord = directional_lights.data[p_index].shadow_matrix4 * v;
	}
	coord /= coord.w;
	uint shadowed = uint(resolve_frame.sun_filter_pixel.w);
	vec2 atlas_size = vec2(shadowed <= 1u ? 1.0 : (shadowed <= 4u ? 0.5 : 0.25), shadowed <= 2u ? 1.0 : 0.5);
	vec2 pixel = resolve_frame.sun_filter_pixel.xy;
	vec4 bounds = directional_shadow_pcf_bounds(coord.xy, directional_lights.data[p_index].shadow_split_offsets, p_cascade, atlas_size, pixel);
	return sample_directional_pcf_shadow(directional_shadow_atlas, pixel * directional_lights.data[p_index].soft_shadow_scale * p_blur, coord, bounds, scene_data_block.data.taa_frame_count);
}

float own_other_sun_shadow(uint p_index, vec3 p_geo_normal) {
	float shadow = 1.0;
	if (directional_lights.data[p_index].shadow_opacity > 0.001) {
		float fade = smoothstep(directional_lights.data[p_index].fade_from, directional_lights.data[p_index].fade_to, (directional_lights.data[p_index].fade_by_distance & 1u) != 0u ? -length(own_vertex) : own_vertex.z);
		if (fade < 1.0) {
			float depth_z = directional_zone_depth(directional_lights.data[p_index].fade_by_distance, own_vertex);
			vec3 light_dir = directional_lights.data[p_index].direction;
			vec3 normal_bias = p_geo_normal * (1.0 - max(0.0, dot(light_dir, -p_geo_normal)));
			normal_bias -= light_dir * dot(light_dir, normal_bias);
			vec4 ends = directional_lights.data[p_index].shadow_split_offsets;
			uint cascade = depth_z < ends.x ? 0u : (depth_z < ends.y ? 1u : (depth_z < ends.z ? 2u : 3u));
			bool blends = directional_lights.data[p_index].blend_splits;
			shadow = own_other_sun_tap(p_index, cascade, normal_bias, blends ? 1.0 : ends.x / ends[cascade]);
			if (blends && cascade < 3u && (cascade != 1u || ends.z > 0.0 || (uint(resolve_frame.sun_filter.w) & 2u) == 0u)) {
				float next = smoothstep(ends[cascade] * directional_lights.data[p_index].split_blend_start, ends[cascade], depth_z);
				if (next > 0.0) {
					shadow = mix(shadow, own_other_sun_tap(p_index, cascade + 1u, normal_bias, 1.0), next);
				}
			}
			shadow = mix(shadow, 1.0, fade);
		}
		shadow = mix(1.0, own_sun_contact_shadow(p_index, shadow), directional_lights.data[p_index].shadow_opacity);
	}
	if (shadow > 0.0 && directional_lights.data[p_index].cloud_shadow_strength > 0.0) {
		vec2 uv = vec2(dot(directional_lights.data[p_index].cloud_shadow_u.xyz, own_vertex), dot(directional_lights.data[p_index].cloud_shadow_v.xyz, own_vertex)) + vec2(directional_lights.data[p_index].cloud_shadow_u.w, directional_lights.data[p_index].cloud_shadow_v.w);
		float below = clamp(-dot(directional_lights.data[p_index].cloud_shadow_plane, vec4(own_vertex, 1.0)), 0.0, 1.0);
		float through = pow(textureLod(sampler2D(other_sun_clouds, linear_repeat_sampler), uv, 0.0).r, directional_lights.data[p_index].cloud_shadow_exponent);
		shadow *= mix(1.0, through, directional_lights.data[p_index].cloud_shadow_strength * below);
	}
	return shadow;
}

vec3 own_other_suns(ShadedSurface p, vec3 p_f0, vec3 p_energy, vec3 p_diffuse_albedo) {
	mat3 to_view = mat3(resolve_frame.view_matrix);
	vec3 normal = to_view * p.normal;
	vec3 geo_normal = normalize(to_view * p.geo_normal);
	vec3 view = to_view * p.view;
	vec2 screen_uv = own_frag_coord.xy * resolve_frame.viewport_params.zw;
	vec3 diffuse_light = vec3(0.0);
	vec3 specular_light = vec3(0.0);
	float alpha = 1.0;
	own_burley = p.burley;
	uint left = own_suns() & 0xFFu;
	while (left != 0u) {
		uint index = uint(findLSB(left));
		left &= left - 1u;
		if ((directional_lights.data[index].mask & own_layers) == 0u || dot(normal, directional_lights.data[index].direction) <= 0.0) {
			continue;
		}
		float shadow = own_other_sun_shadow(index, geo_normal);
		if (shadow > 0.0) {
			light_compute(normal, directional_lights.data[index].direction, view, 0.0, directional_lights.data[index].color * directional_lights.data[index].energy, true, shadow, p_f0, p.filtered_roughness, p.metallic, directional_lights.data[index].specular, p.albedo, alpha, screen_uv, p_energy, diffuse_light, specular_light);
		}
	}
	diffuse_light *= p_diffuse_albedo * (1.0 - p.metallic);
	own_direct_diffuse += diffuse_light;
	return diffuse_light + specular_light;
}

vec3 own_other_sun_haze(vec3 p_view_ray) {
	vec3 light = vec3(0.0);
	uint left = own_suns() & 0xFFu;
	while (left != 0u) {
		uint index = uint(findLSB(left));
		left &= left - 1u;
		float s = max(dot(p_view_ray, directional_lights.data[index].direction), 0.0);
		s *= s;
		light += directional_lights.data[index].color * (directional_lights.data[index].energy * s * s);
	}
	return light;
}

bool own_is_visible(ivec2 p_pixel, vec4 p_clip) {
	return p_clip.z >= texelFetch(sampler2D(scene_depth_buffer, clamp_linear_sampler), p_pixel, 0).r * p_clip.w * 0.999;
}

bool own_is_covered(ivec2 p_pixel, vec4 p_corner0, vec4 p_corner1, vec4 p_corner2) {
	float slack = 0.002 + 2e-6 * dot(abs(resolve_frame.camera_pos_exposure.xyz), vec3(1.0));
	vec3 to_viewer = vec3(resolve_frame.view_matrix[0].z, resolve_frame.view_matrix[1].z, resolve_frame.view_matrix[2].z);
	vec4 moved = resolve_frame.view_proj * vec4(to_viewer * slack, 0.0);
	float seen_depth = max(texelFetch(sampler2D(scene_depth_buffer, clamp_linear_sampler), p_pixel, 0).r - 1.2e-7, 0.0) * 0.999;
	vec3 z = vec3(p_corner0.z, p_corner1.z, p_corner2.z) + moved.z;
	vec3 w = vec3(p_corner0.w, p_corner1.w, p_corner2.w) + moved.w;
	return all(lessThan(z, seen_depth * w));
}

float own_occlusion(vec2 p_frag_coord) {
	return textureLod(sampler2D(ao_buffer, clamp_linear_sampler), p_frag_coord * resolve_frame.viewport_params.zw, 0.0).r;
}

float own_direct_occlusion(float p_ao) {
	return mix(1.0, p_ao, mix(0.0, max(0.0, implementation_data.ssao_light_affect), implementation_data.ssao_ao_affect));
}

vec3 own_ambient_occlusion(float p_ao, vec3 p_albedo) {
	vec3 x = vec3(p_ao);
	if (!own_has_fact(OWN_FACT_MULTI_BOUNCE, implementation_data.multi_bounce)) {
		return x;
	}
	vec3 a = vec3(2.0404) * p_albedo - vec3(0.3324);
	vec3 b = vec3(-4.7951) * p_albedo + vec3(0.6417);
	vec3 c = vec3(2.7552) * p_albedo + vec3(0.6903);
	return max(x, ((x * a + b) * x + c) * x);
}

vec4 own_bounced_light(vec2 p_frag_coord) {
	return max(textureLod(sampler2D(ssil_buffer, clamp_linear_sampler), p_frag_coord * resolve_frame.viewport_params.zw, 0.0), vec4(0.0));
}

float own_screen_mirror_strength(float p_roughness) {
	return own_has_effect(SCREEN_SPACE_EFFECTS_FLAGS_STOCHASTIC_SSR) ? 1.0 : smoothstep(0.0, 1.0, 1.0 - clamp((p_roughness - 0.6) / (0.7 - 0.6), 0.0, 1.0));
}

vec4 own_screen_mirror(float p_roughness, vec2 p_frag_coord) {
	vec2 screen_uv = p_frag_coord * resolve_frame.viewport_params.zw;
	bool resolves = own_has_effect(SCREEN_SPACE_EFFECTS_FLAGS_RESOLVE_SSR);
	float level = resolves ? textureLod(sampler2D(ssr_mip_level_buffer, clamp_linear_sampler), screen_uv, 0.0).x * 14.0 : 0.0;
	vec4 light = textureLod(sampler2D(ssr_buffer, clamp_linear_sampler), screen_uv, level + implementation_data.mirror_level_bias);
	if (resolves) {
		light.rgb *= max(texelFetch(sampler2D(ss_exposure_texture, clamp_linear_sampler), ivec2(0), 0).r, 1e-6) / (max(1.0 - dot(light.rgb, vec3(0.2126, 0.7152, 0.0722)), 1e-4) * implementation_data.ss_exposure);
	}
	return light * own_screen_mirror_strength(p_roughness);
}

bool own_has_bent_normals() {
	return has_switch(OWN_LIGHT_OCCLUSION) && has_switch(1024u) && own_has_effect(SCREEN_SPACE_EFFECTS_FLAGS_USE_BENT_NORMALS);
}

float specular_occlusion_cone(float p_ao, float p_roughness, vec3 p_bent_normal, vec3 p_reflection) {
	float cos_a_v = sqrt(1.0 - clamp(p_ao, 0.0, 1.0));
	float limited_roughness = max(p_roughness, 0.01);
	float cos_a_s = exp2((-log(10.0) / log(2.0)) * limited_roughness * limited_roughness);
	float cos_b = dot(p_bent_normal, p_reflection);

	float r1 = acos(clamp(cos_a_v, -1.0, 1.0));
	float r2 = acos(clamp(cos_a_s, -1.0, 1.0));
	float d = acos(clamp(cos_b, -1.0, 1.0));
	float area = 0.0;

	if (d <= max(r1, r2) - min(r1, r2)) {
		area = M_TAU - M_TAU * max(cos_a_v, cos_a_s);
	} else if (d >= r1 + r2) {
		area = 0.0;
	} else {
		float delta = abs(r1 - r2);
		float x = 1.0 - clamp((d - delta) / (r1 + r2 - delta), 0.0, 1.0);
		area = smoothstep(0.0, 1.0, x);
		area *= M_TAU - M_TAU * max(cos_a_v, cos_a_s);
	}

	return area / (M_TAU * (1.0 - cos_a_s));
}

float own_bent_occlusion(ShadedSurface p, vec2 p_frag_coord) {
	mat3 to_view = mat3(resolve_frame.view_matrix);
	vec3 normal = to_view * p.normal;
	vec3 bent = textureLod(sampler2D(bent_normal_buffer, clamp_linear_sampler), p_frag_coord * resolve_frame.viewport_params.zw, 0.0).xyz * 2.0 - 1.0;
	bent = dot(bent, bent) > 0.0 ? normalize(bent) : normal;
	return specular_occlusion_cone(p.occlusion, p.filtered_roughness, bent, reflect(to_view * -p.view, normal));
}

#define OWN_DECAL_TEXEL(m_atlas, m_rect) (sc_decal_use_mipmaps() ? textureGrad(sampler2D(m_atlas, decal_sampler), uv_local.xz * m_rect.zw + m_rect.xy, ddx * m_rect.zw, ddy * m_rect.zw) : textureLod(sampler2D(m_atlas, decal_sampler), uv_local.xz * m_rect.zw + m_rect.xy, 0.0))

void own_decals(vec3 p_geo_normal, inout vec3 r_albedo, inout vec3 r_normal, inout float r_roughness, inout float r_metallic, inout float r_ao) {
	r_albedo = clamp(r_albedo, vec3(0.0), vec3(1.0));
	own_base_albedo = r_albedo;
	own_base_metallic = clamp(r_metallic, 0.0, 1.0);
	uint offset = own_cluster_offset(3u);
	uvec4 range = own_cluster_range(offset);
	for (uint i = range.z; i < range.w; i++) {
		uint mask = own_cluster_mask(offset, i, range);
		while (mask != 0u) {
			uint bit = uint(findMSB(mask));
			mask &= ~(1u << bit);
			uint index = 32u * i + bit;
			if ((decals.data[index].mask & own_layers) == 0u) {
				continue;
			}
			vec3 uv_local = (decals.data[index].xform * vec4(own_vertex, 1.0)).xyz;
			if (any(lessThan(uv_local, vec3(0.0, -1.0, 0.0))) || any(greaterThan(uv_local, vec3(1.0)))) {
				continue;
			}

			mat3 to_view = mat3(resolve_frame.view_matrix);
			float fade = pow(1.0 - abs(uv_local.y), uv_local.y > 0.0 ? decals.data[index].upper_fade : decals.data[index].lower_fade);
			if (decals.data[index].normal_fade > 0.0) {
				fade *= smoothstep(decals.data[index].normal_fade, 1.0, dot(to_view * p_geo_normal, decals.data[index].normal) * 0.5 + 0.5);
			}
			vec2 ddx = (decals.data[index].xform * vec4(own_vertex_ddx, 0.0)).xz;
			vec2 ddy = (decals.data[index].xform * vec4(own_vertex_ddy, 0.0)).xz;

			if (decals.data[index].albedo_rect != vec4(0.0)) {
				vec4 decal_albedo = OWN_DECAL_TEXEL(decal_atlas_srgb, decals.data[index].albedo_rect) * decals.data[index].modulate;
				decal_albedo.a *= fade;
				r_albedo = mix(r_albedo, decal_albedo.rgb, decal_albedo.a * decals.data[index].albedo_mix);
				own_base_share *= 1.0 - decal_albedo.a * decals.data[index].albedo_mix;
				own_decal_coverage = mix(own_decal_coverage, 1.0, decal_albedo.a);

				if (decals.data[index].normal_rect != vec4(0.0)) {
					vec3 decal_normal = OWN_DECAL_TEXEL(decal_atlas, decals.data[index].normal_rect).xyz;
					decal_normal.xy = decal_normal.xy * vec2(2.0, -2.0) - vec2(1.0, -1.0);
					decal_normal.z = sqrt(max(0.0, 1.0 - dot(decal_normal.xy, decal_normal.xy)));
					decal_normal = (decals.data[index].normal_xform * decal_normal.xzy).xyz;
					r_normal = normalize(mix(r_normal, transpose(to_view) * decal_normal, decal_albedo.a));
				}

				if (decals.data[index].orm_rect != vec4(0.0)) {
					vec3 decal_orm = OWN_DECAL_TEXEL(decal_atlas, decals.data[index].orm_rect).xyz;
					r_ao = mix(r_ao, decal_orm.r, decal_albedo.a);
					r_roughness = mix(r_roughness, decal_orm.g, decal_albedo.a);
					r_metallic = mix(r_metallic, decal_orm.b, decal_albedo.a);
				}
			}

			if (decals.data[index].emission_rect != vec4(0.0)) {
				own_decal_emission += OWN_DECAL_TEXEL(decal_atlas_srgb, decals.data[index].emission_rect).xyz * decals.data[index].modulate.rgb * (decals.data[index].emission_energy * fade);
			}
		}
	}
	own_decal_emission *= scene_data_block.data.emissive_exposure_normalization;
}

void own_probe_light(ShadedSurface p, inout vec3 r_ambient_light, out vec4 r_mirror) {
	r_mirror = vec4(0.0);
	uint offset = own_cluster_offset(4u);
	uvec4 range = own_cluster_range(offset);
	if (range.z >= range.w) {
		return;
	}
	mat3 to_view = mat3(resolve_frame.view_matrix);
	vec3 normal = to_view * p.normal;
	bool unified_lookup = own_has_effect(SCREEN_SPACE_EFFECTS_FLAGS_UNIFIED_LOOKUP);
	bool horizon_geometric = own_has_effect(SCREEN_SPACE_EFFECTS_FLAGS_HORIZON_GEOMETRIC);
	float bend = p.filtered_roughness * p.filtered_roughness;
	vec3 ref_vec = mix(normalize(reflect(to_view * -p.view, normal)), normal, unified_lookup ? bend : bend * bend);
	vec4 ambient_accum = vec4(0.0);
	for (uint i = range.z; i < range.w; i++) {
		uint mask = own_cluster_mask(offset, i, range);
		while (mask != 0u && (r_mirror.a < 1.0 || ambient_accum.a < 1.0)) {
			uint bit = uint(findMSB(mask));
			mask &= ~(1u << bit);
			uint index = 32u * i + bit;
			if ((reflections.data[index].mask & own_layers) != 0u) {
				reflection_process(index, own_vertex, ref_vec, normal, p.filtered_roughness, r_ambient_light, ambient_accum, r_mirror);
			}
		}
	}
	r_ambient_light = r_ambient_light * max(1.0 - ambient_accum.a, 0.0) + ambient_accum.rgb;
	if (!own_has_effect(SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_PROBES)) {
		r_mirror = vec4(0.0);
	}
	if (unified_lookup || horizon_geometric) {
		float horizon = min(1.0 + dot(ref_vec, horizon_geometric ? to_view * p.geo_normal : normal), 1.0);
		r_mirror.rgb *= horizon * horizon;
	}
}
