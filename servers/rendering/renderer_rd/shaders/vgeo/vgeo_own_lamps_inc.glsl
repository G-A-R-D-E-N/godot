#define OWN_LIGHT_LAMPS (1u << 16)
#define OWN_LIGHT_OCCLUSION (1u << 17)
#define OWN_LIGHT_DECALS (1u << 18)
#define OWN_LIGHT_PROBES (1u << 19)
#define OWN_LIGHT_NORMALS_ONLY (1u << 20)

#define MAX_VIEWS 2
#include "../decal_data_inc.glsl"
#include "../half_inc.glsl"
#include "../light_data_inc.glsl"
#include "../scene_data_inc.glsl"

#define SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS (1u << 4)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_BENT_NORMALS (1u << 5)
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
	uint pad;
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
layout(set = 0, binding = 42) uniform texture2D own_textures[5];
layout(set = 0, binding = 43) uniform texture2DArray own_layered_textures[2];
layout(set = 0, binding = 44) uniform sampler own_samplers[3];

layout(set = 0, binding = 45, std430) restrict readonly buffer SurfaceBatches {
	VisbufSurfaceBatch items[];
} surface_batches;

#define decal_atlas_srgb own_textures[0]
#define ao_buffer own_textures[1]
#define bent_normal_buffer own_textures[2]
#define scene_depth_buffer own_textures[3]
#define decal_atlas own_textures[4]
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

bool sc_use_light_projector() {
	return bitfieldExtract(implementation_data.shader_choices, 1, 1) != 0u;
}

bool sc_use_light_soft_shadows() {
	return bitfieldExtract(implementation_data.shader_choices, 2, 1) != 0u;
}

bool sc_decal_use_mipmaps() {
	return bitfieldExtract(implementation_data.shader_choices, 4, 1) != 0u;
}

bool sc_projector_use_mipmaps() {
	return bitfieldExtract(implementation_data.shader_choices, 5, 1) != 0u;
}

uint sc_soft_shadow_samples() {
	return bitfieldExtract(implementation_data.shader_choices, 8, 6);
}

uint sc_penumbra_shadow_samples() {
	return bitfieldExtract(implementation_data.shader_choices, 14, 6);
}

uint sc_directional_soft_shadow_samples() {
	return bitfieldExtract(implementation_data.shader_choices, 20, 6);
}

uint sc_directional_penumbra_shadow_samples() {
	return bitfieldExtract(implementation_data.shader_choices, 26, 6);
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

#define LIGHT_FRAG_COORD own_frag_coord
#define LIGHT_BURLEY_CHOICE own_burley
#define DIFFUSE_BURLEY
#define SPECULAR_SCHLICK_GGX
#include "../scene_forward_lights_inc.glsl"

void own_light_begin(uint p_batch, vec2 p_frag_coord, vec3 p_from_camera, vec3 p_ddx, vec3 p_ddy) {
	mat3 to_view = mat3(resolve_frame.view_matrix);
	own_frag_coord = vec4(p_frag_coord, 0.0, 1.0);
	own_layers = surface_batches.items[p_batch].instance_row;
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
	for (uint type = 0u; type < (implementation_data.has_area_lights ? 3u : 2u); type++) {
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
	return diffuse_light * p_diffuse_albedo * (1.0 - p.metallic) + specular_light;
}

bool own_is_visible(ivec2 p_pixel, vec4 p_clip) {
	return p_clip.z >= texelFetch(sampler2D(scene_depth_buffer, clamp_linear_sampler), p_pixel, 0).r * p_clip.w * 0.999;
}

float own_occlusion(vec2 p_frag_coord) {
	return textureLod(sampler2D(ao_buffer, clamp_linear_sampler), p_frag_coord * resolve_frame.viewport_params.zw, 0.0).r;
}

float own_direct_occlusion(float p_ao) {
	return mix(1.0, p_ao, mix(0.0, max(0.0, implementation_data.ssao_light_affect), implementation_data.ssao_ao_affect));
}

vec3 own_ambient_occlusion(float p_ao, vec3 p_albedo) {
	vec3 x = vec3(p_ao);
	if (!implementation_data.multi_bounce) {
		return x;
	}
	vec3 a = vec3(2.0404) * p_albedo - vec3(0.3324);
	vec3 b = vec3(-4.7951) * p_albedo + vec3(0.6417);
	vec3 c = vec3(2.7552) * p_albedo + vec3(0.6903);
	return max(x, ((x * a + b) * x + c) * x);
}

bool own_has_bent_normals() {
	const uint wanted = OWN_LIGHT_OCCLUSION | 1024u;
	return (params.output_flags & wanted) == wanted && (implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_BENT_NORMALS) != 0u;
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
	bool unified_lookup = (implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_UNIFIED_LOOKUP) != 0u;
	bool horizon_geometric = (implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_HORIZON_GEOMETRIC) != 0u;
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
	if ((implementation_data.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_PROBES) == 0u) {
		r_mirror = vec4(0.0);
	}
	if (unified_lookup || horizon_geometric) {
		float horizon = min(1.0 + dot(ref_vec, horizon_geometric ? to_view * p.geo_normal : normal), 1.0);
		r_mirror.rgb *= horizon * horizon;
	}
}
