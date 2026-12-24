#define OWN_LIGHT_LAMPS (1u << 16)

#define MAX_VIEWS 2
#include "../half_inc.glsl"
#include "../light_data_inc.glsl"
#include "../scene_data_inc.glsl"

#define SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS (1u << 4)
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

layout(set = 0, binding = 37, std430) restrict readonly buffer ClusterBuffer {
	uint data[];
} cluster_buffer;

layout(set = 0, binding = 38) uniform texture2D shadow_atlas;
layout(set = 0, binding = 39) uniform texture2D area_light_atlas;
layout(set = 0, binding = 40) uniform texture2D ltc_lut1;
layout(set = 0, binding = 41) uniform texture2D ltc_lut2;
layout(set = 0, binding = 42) uniform texture2D own_textures[1];
layout(set = 0, binding = 43) uniform texture2DArray own_layered_textures[2];
layout(set = 0, binding = 44) uniform sampler own_samplers[2];

layout(set = 0, binding = 45, std430) restrict readonly buffer SurfaceBatches {
	VisbufSurfaceBatch items[];
} surface_batches;

#define decal_atlas_srgb own_textures[0]
#define reflection_atlas own_layered_textures[0]
#define sscs_buffer own_layered_textures[1]
#define shadow_sampler own_samplers[0]
#define light_projector_sampler own_samplers[1]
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
