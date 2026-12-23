#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_nonuniform_qualifier : require
#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_int64 : require
#endif

#include "../oct_inc.glsl"
#include "vgeo_visbuf_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifdef USE_HW_ROP
layout(r32ui, set = 0, binding = 0) uniform readonly uimage2D visbuf_payload_u32;
#elif defined(USE_INT64_ATOMIC)
layout(r64ui, set = 0, binding = 0) uniform readonly u64image2D visbuf_u64;
#else
layout(r32ui, set = 0, binding = 0) uniform readonly uimage2D visbuf_depth_u32;
layout(r32ui, set = 0, binding = 1) uniform readonly uimage2D visbuf_payload_u32;
#endif

layout(set = 0, binding = 2, std430) readonly buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 3, std430) readonly buffer MeshletDescBuffer {
	MeshletDesc meshlets[];
} meshlet_descs;

layout(set = 0, binding = 4, std430) readonly buffer InstanceDescBuffer {
	MeshletInstanceDesc instances[];
} instance_descs;

layout(set = 0, binding = 5, std430) readonly buffer ResidentVertexBuffer {
	ResidentVertex vertices[];
} resident_vertices;

layout(set = 0, binding = 6, std430) readonly buffer PackedTrianglesBuffer {
	uint packed_bytes[];
} packed_triangles;

layout(set = 0, binding = 7, std430) readonly buffer MaterialTableBuffer {
	VisbufMaterialDesc materials[];
} material_table;

layout(set = 0, binding = 8, std430) readonly buffer MaterialTileListBuffer {
	uint packed_tiles[];
} material_tile_list;

layout(set = 0, binding = 9, std140) uniform ResolveFrameUniforms {
	mat4 view_proj;
	mat4 prev_view_proj;
	mat4 view_matrix;
	mat4 shadow_matrices[4];
	vec4 shadow_split_offsets;
	vec4 shadow_bias;
	vec4 shadow_normal_bias;
	vec4 shadow_params;
	vec4 sun_view_dir;
	vec4 ambient_color_mix;
	vec4 radiance_params;
	vec4 cloud_shadow_u;
	vec4 cloud_shadow_v;
	vec4 cloud_shadow_plane;
	vec4 cloud_shadow_params;
	vec4 camera_pos_exposure;
	vec4 sun_dir_intensity;
	vec4 sun_color_ambient;
	vec4 viewport_params;
	vec4 fog_color_density;
	vec4 fog_params;
} resolve_frame;

layout(rgba16f, set = 0, binding = 10) uniform writeonly image2D out_color;
layout(rgba8, set = 0, binding = 11) uniform writeonly image2D out_normal_roughness;
layout(rg16f, set = 0, binding = 12) uniform writeonly image2D out_velocity;
layout(rgba8, set = 0, binding = 13) uniform writeonly image2D out_albedo;
layout(set = 0, binding = 14) uniform texture2D directional_shadow_atlas;
layout(set = 0, binding = 15) uniform samplerShadow directional_shadow_sampler;
layout(set = 0, binding = 16, std430) readonly buffer SkySHBuffer {
	vec4 coefficients[9];
	uvec4 meta;
} sky_sh;
#ifdef USE_RADIANCE_OCTMAP_ARRAY
layout(set = 0, binding = 17) uniform texture2DArray radiance_octmap;
#else
layout(set = 0, binding = 17) uniform texture2D radiance_octmap;
#endif
layout(set = 0, binding = 18) uniform sampler clamp_linear_sampler;

struct FarShadowSlot {
	vec4 levels[8];
	vec4 direction;
	float tan_radius;
	uint level_count;
	float eye_y;
	uint near_level_count;
};

layout(set = 0, binding = 19, std140) uniform FarShadowBlock {
	ivec4 slot_of_light[2];
	FarShadowSlot slots[2];
} far_shadow;

layout(set = 0, binding = 20) uniform texture2DArray far_shadow_heights;
layout(set = 0, binding = 21) uniform texture2DArray far_shadow_bands;
layout(set = 0, binding = 22) uniform texture2DArray far_shadow_near;
layout(set = 0, binding = 23) uniform texture2DArray far_shadow_terrain;
layout(set = 0, binding = 24) uniform texture2D cloud_shadow_texture;

layout(set = 1, binding = 0) uniform sampler linear_repeat_sampler;
layout(set = 1, binding = 1) uniform texture2D bindless_textures[8192];

layout(push_constant, std430) uniform Params {
	uint material_bucket;
	uint max_tiles_per_bucket;
	uint visible_cluster_count;
	uint material_count;
	uint output_flags;
	uint pad0;
	uint pad1;
	uint pad2;
} params;

uint read_tri_index(uint p_byte_offset) {
	uint word = packed_triangles.packed_bytes[p_byte_offset >> 2u];
	return (word >> ((p_byte_offset & 3u) * 8u)) & 0xFFu;
}

bool fetch_vis_payload(ivec2 p_pixel, out uint r_payload) {
#ifdef USE_HW_ROP
	uint raw = imageLoad(visbuf_payload_u32, p_pixel).r;
	if (raw == 0u) {
		r_payload = 0u;
		return false;
	}
	r_payload = raw - 1u;
	return true;
#elif defined(USE_INT64_ATOMIC)
	uint64_t packed = imageLoad(visbuf_u64, p_pixel).r;
	if (packed == 0ul) {
		r_payload = 0u;
		return false;
	}
	r_payload = vgeo_unpack_vis64_payload(packed);
	return true;
#else
	uint depth_bits = imageLoad(visbuf_depth_u32, p_pixel).r;
	if (depth_bits == 0u) {
		r_payload = 0u;
		return false;
	}
	r_payload = imageLoad(visbuf_payload_u32, p_pixel).r;
	return true;
#endif
}

vec3 sky_sh_ambient(vec3 n) {
	vec3 band0 = sky_sh.coefficients[0].rgb * 0.282095;
	vec3 band1 = (sky_sh.coefficients[1].rgb * n.y + sky_sh.coefficients[2].rgb * n.z + sky_sh.coefficients[3].rgb * n.x) * 0.488603;
	vec3 band2 = sky_sh.coefficients[4].rgb * (1.092548 * n.x * n.y);
	band2 += sky_sh.coefficients[5].rgb * (1.092548 * n.y * n.z);
	band2 += sky_sh.coefficients[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0));
	band2 += sky_sh.coefficients[7].rgb * (1.092548 * n.x * n.z);
	band2 += sky_sh.coefficients[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
	return max(band0 + band1 * (2.0 / 3.0) + band2 * 0.25, vec3(0.0));
}

float far_shadow_below(float p_angle, float p_center, float p_radius) {
	if (p_radius <= 0.0) {
		return p_angle > p_center ? 1.0 : 0.0;
	}
	float x = clamp((p_angle - p_center) / p_radius, -1.0, 1.0);
	return 0.5 + (x * sqrt(1.0 - x * x) + asin(x)) / 3.14159265;
}

float far_shadow_horizon(float p_height, float p_distance, float p_tan_elevation, float p_z) {
	float d = max(p_distance, 0.001);
	return atan((p_height + d * p_tan_elevation - p_z) / d);
}

float far_shadow_tap(vec3 p_uvw, float p_world_y, float p_tan_elevation, float p_elevation, float p_radius, bool p_near) {
	float terrain = textureLod(sampler2DArray(far_shadow_terrain, clamp_linear_sampler), p_uvw, 0.0).r;
	float z = max(p_world_y - terrain, 0.0);
	if (p_near) {
		vec2 near = textureLod(sampler2DArray(far_shadow_near, clamp_linear_sampler), p_uvw, 0.0).rg;
		return 1.0 - far_shadow_below(far_shadow_horizon(near.r, near.g, p_tan_elevation, z), p_elevation, p_radius);
	}
	vec4 heights = textureLod(sampler2DArray(far_shadow_heights, clamp_linear_sampler), p_uvw, 0.0);
	float solid = far_shadow_horizon(heights.r, heights.g, p_tan_elevation, z);
	float blocked = far_shadow_below(solid, p_elevation, p_radius);
	if (heights.a > heights.b) {
		float band_distance = textureLod(sampler2DArray(far_shadow_bands, clamp_linear_sampler), p_uvw, 0.0).r;
		float low = far_shadow_horizon(heights.b, band_distance, p_tan_elevation, z);
		float high = far_shadow_horizon(heights.a, band_distance, p_tan_elevation, z);
		blocked += max(0.0, far_shadow_below(high, p_elevation, p_radius) - far_shadow_below(max(low, solid), p_elevation, p_radius));
	}
	return 1.0 - min(blocked, 1.0);
}

float far_shadow_visibility(vec3 p_offset, float p_world_y, vec3 p_normal, bool p_near) {
	FarShadowSlot slot = far_shadow.slots[0];
	uint levels = p_near ? slot.near_level_count : slot.level_count;
	if (levels == 0u) {
		return 1.0;
	}
	float tan_elevation = slot.direction.w;
	for (uint k = 0u; k < levels && k < 8u; k++) {
		vec4 level = slot.levels[k];
		vec2 lookup = p_offset.xz + p_normal.xz * level.w;
		vec2 edge = abs((lookup - level.xy) * level.z) * 2.0;
		float outer = max(edge.x, edge.y);
		if (outer >= 1.0) {
			continue;
		}
		vec3 uvw = vec3((lookup - level.xy) * level.z + 0.5, float(k));
		float elevation = atan(tan_elevation);
		float radius = atan(slot.tan_radius);
		return far_shadow_tap(uvw, p_world_y, tan_elevation, elevation, radius, p_near);
	}
	return 1.0;
}

float sample_directional_shadow(vec3 p_world_pos, vec3 p_world_normal) {
	if (resolve_frame.shadow_params.w < 0.5) {
		return 1.0;
	}
	vec3 view_pos = (resolve_frame.view_matrix * vec4(p_world_pos, 1.0)).xyz;
	float depth_z = -view_pos.z;

	int c = -1;
	if (depth_z < resolve_frame.shadow_split_offsets.x) {
		c = 0;
	} else if (resolve_frame.shadow_split_offsets.y > resolve_frame.shadow_split_offsets.x && depth_z < resolve_frame.shadow_split_offsets.y) {
		c = 1;
	} else if (resolve_frame.shadow_split_offsets.z > resolve_frame.shadow_split_offsets.y && depth_z < resolve_frame.shadow_split_offsets.z) {
		c = 2;
	} else if (resolve_frame.shadow_split_offsets.w > resolve_frame.shadow_split_offsets.z && depth_z < resolve_frame.shadow_split_offsets.w) {
		c = 3;
	}

	float sh = 1.0;
	if (c >= 0) {
		vec3 view_nrm = normalize(mat3(resolve_frame.view_matrix) * p_world_normal);
		vec3 light_dir = resolve_frame.sun_view_dir.xyz;
		vec4 v = vec4(view_pos, 1.0);
		v.xyz += light_dir * resolve_frame.shadow_bias[c];
		vec3 base_nb = view_nrm * (1.0 - max(0.0, dot(light_dir, -view_nrm)));
		vec3 nb = base_nb * resolve_frame.shadow_normal_bias[c];
		nb -= light_dir * dot(light_dir, nb);
		v.xyz += nb;
		vec4 coord = resolve_frame.shadow_matrices[c] * v;
		coord /= coord.w;
		if (all(greaterThanEqual(coord.xy, vec2(0.0))) && all(lessThanEqual(coord.xy, vec2(1.0)))) {
			vec2 texel = 1.0 / max(vec2(textureSize(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), 0)), vec2(1.0));
			float s = 0.0;
			s += texture(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(coord.xy + vec2(-1.0, -1.0) * texel, coord.z));
			s += texture(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(coord.xy + vec2(0.0, -1.0) * texel, coord.z)) * 2.0;
			s += texture(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(coord.xy + vec2(1.0, -1.0) * texel, coord.z));
			s += texture(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(coord.xy + vec2(-1.0, 0.0) * texel, coord.z)) * 2.0;
			s += texture(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(coord.xy, coord.z)) * 4.0;
			s += texture(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(coord.xy + vec2(1.0, 0.0) * texel, coord.z)) * 2.0;
			s += texture(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(coord.xy + vec2(-1.0, 1.0) * texel, coord.z));
			s += texture(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(coord.xy + vec2(0.0, 1.0) * texel, coord.z)) * 2.0;
			s += texture(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(coord.xy + vec2(1.0, 1.0) * texel, coord.z));
			sh = s * (1.0 / 16.0);
		}
	}
	float fade_from = abs(resolve_frame.shadow_params.y);
	float fade_to = max(abs(resolve_frame.shadow_params.z), fade_from + 0.001);
	float fade = smoothstep(fade_from, fade_to, depth_z);
	if (far_shadow.slot_of_light[0].x == 0 && far_shadow.slots[0].level_count > 0u) {
		vec3 offset = p_world_pos - resolve_frame.camera_pos_exposure.xyz;
		float world_y = offset.y + far_shadow.slots[0].eye_y;
		float all_casters = fade > 0.0 ? far_shadow_visibility(offset, world_y, p_world_normal, false) : 1.0;
		float far_casters = (fade < 1.0 && sh > 0.001) ? far_shadow_visibility(offset, world_y, p_world_normal, true) : 1.0;
		sh = mix(min(sh, far_casters), all_casters, fade);
	} else {
		sh = mix(sh, 1.0, fade);
	}
	float final_sh = mix(1.0, sh, resolve_frame.shadow_params.x);
	if (final_sh > 0.0 && resolve_frame.cloud_shadow_params.x > 0.0) {
		float cs_below = clamp(-dot(resolve_frame.cloud_shadow_plane, vec4(view_pos, 1.0)), 0.0, 1.0);
		if (cs_below > 0.0) {
			vec2 cs_uv = vec2(dot(resolve_frame.cloud_shadow_u.xyz, view_pos), dot(resolve_frame.cloud_shadow_v.xyz, view_pos)) + vec2(resolve_frame.cloud_shadow_u.w, resolve_frame.cloud_shadow_v.w);
			float cs_trans = pow(textureLod(sampler2D(cloud_shadow_texture, linear_repeat_sampler), cs_uv, 0.0).r, resolve_frame.cloud_shadow_params.y);
			final_sh *= mix(1.0, cs_trans, resolve_frame.cloud_shadow_params.x * cs_below);
		}
	}
	return final_sh;
}

const int COMPAT_F0_BRICK_MODE = 2;

vec3 shade_pbr_surface(vec3 p_albedo, vec3 p_world_normal, vec3 p_geo_normal, vec3 p_world_pos, vec3 p_view_dir, float p_roughness, float p_metallic, float p_ao, float p_spec_weight, vec3 p_spec_color, float p_spec_ior, bool p_compat_f0, bool p_spec_pack1) {
	vec3 n = p_world_normal;
	vec3 l = resolve_frame.sun_dir_intensity.xyz;
	vec3 v = p_view_dir;

	float ndl = max(dot(n, l), 0.0);
	float ndv = max(dot(n, v), 0.001);

	vec3 albedo_eff = p_albedo;
	vec3 f0;
	vec3 f90;
	float spec_max;
	if (p_compat_f0) {
		vec3 f_c = clamp(p_spec_color * p_spec_weight, vec3(0.0), vec3(1.0));
		if (COMPAT_F0_BRICK_MODE == 1 && p_spec_pack1) {
			f_c = f_c * f_c;
		} else if (COMPAT_F0_BRICK_MODE == 2) {
			float sm = max(f_c.r, max(f_c.g, f_c.b));
			f_c = f_c * mix(0.04, 1.0, smoothstep(0.35, 0.75, sm));
		}
		float f_c_max = max(f_c.r, max(f_c.g, f_c.b));
		albedo_eff *= (1.0 - f_c_max);
		f0 = mix(f_c, albedo_eff, p_metallic);
		f90 = mix(vec3(max(f_c_max, 0.04)), vec3(1.0), p_metallic);
		spec_max = f_c_max;
	} else {
		float sw = clamp(p_spec_weight, 0.0, 2.0);
		float r0 = (p_spec_ior - 1.0) / max(p_spec_ior + 1.0, 1e-4);
		float diel_f0 = r0 * r0;
		f0 = mix(vec3(diel_f0) * sw * p_spec_color, albedo_eff, p_metallic);
		f90 = mix(vec3(clamp(sw, 0.0, 1.0)), vec3(1.0), p_metallic);
		spec_max = sw;
	}

	vec3 direct = vec3(0.0);
	if (ndl > 0.0) {
		float shadow = sample_directional_shadow(p_world_pos, p_geo_normal);
		if (shadow > 0.0) {
			vec3 h = normalize(l + v);
			float ndh = max(dot(n, h), 0.0);

			float a = max(p_roughness * p_roughness, 0.02);
			float a2 = a * a;
			float d_denom = ndh * ndh * (a2 - 1.0) + 1.0;
			float D = a2 / (3.14159265 * d_denom * d_denom + 1e-6);
			float ggx_v = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2);
			float ggx_l = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);
			float V = 0.5 / max(ggx_v + ggx_l, 1e-4);

			float f_hv = 1.0 - max(dot(h, v), 0.0);
			float f_hv2 = f_hv * f_hv;
			float f_hv5 = f_hv2 * f_hv2 * f_hv;
			vec3 fresnel = f0 + (f90 - f0) * f_hv5;
			vec3 diffuse = (1.0 - p_metallic) * (1.0 - fresnel) * albedo_eff * (1.0 / 3.14159265);

			direct = (diffuse + fresnel * min(D * V, 64.0)) * resolve_frame.sun_color_ambient.rgb * (ndl * resolve_frame.sun_dir_intensity.w * shadow);
		}
	}

	vec3 ambient_light = resolve_frame.ambient_color_mix.rgb;
	vec3 spec_ibl = vec3(0.0);
	if (sky_sh.meta.z == 1u) {
		ambient_light = mix(ambient_light, sky_sh_ambient(n) * resolve_frame.sun_color_ambient.a, resolve_frame.ambient_color_mix.a);
	} else if (resolve_frame.radiance_params.w > 0.5) {
		vec2 amb_uv = vec3_to_oct_with_border(n, resolve_frame.radiance_params.xy);
#ifdef USE_RADIANCE_OCTMAP_ARRAY
		vec3 rad_amb = textureLod(sampler2DArray(radiance_octmap, clamp_linear_sampler), vec3(amb_uv, resolve_frame.radiance_params.z), 0.0).rgb;
#else
		vec3 rad_amb = textureLod(sampler2D(radiance_octmap, clamp_linear_sampler), amb_uv, resolve_frame.radiance_params.z).rgb;
#endif
		ambient_light = mix(ambient_light, rad_amb * resolve_frame.sun_color_ambient.a, resolve_frame.ambient_color_mix.a);
	}
	if (resolve_frame.radiance_params.w > 0.5 && (spec_max > 0.001 || p_metallic > 0.001)) {
		vec3 refl = reflect(-v, n);
		refl = mix(refl, n, p_roughness * p_roughness);
		float horizon = min(1.0 + dot(refl, p_geo_normal), 1.0);
		vec2 ref_uv = vec3_to_oct_with_border(refl, resolve_frame.radiance_params.xy);
#ifdef USE_RADIANCE_OCTMAP_ARRAY
		float roughness_lod;
		float blend = modf(sqrt(clamp(p_roughness, 0.0, 1.0)) * resolve_frame.radiance_params.z, roughness_lod);
		vec3 rad_a = textureLod(sampler2DArray(radiance_octmap, clamp_linear_sampler), vec3(ref_uv, roughness_lod), 0.0).rgb;
		vec3 rad_spec = rad_a;
		if (blend > 0.0) {
			vec3 rad_b = textureLod(sampler2DArray(radiance_octmap, clamp_linear_sampler), vec3(ref_uv, min(roughness_lod + 1.0, resolve_frame.radiance_params.z)), 0.0).rgb;
			rad_spec = mix(rad_a, rad_b, blend);
		}
#else
		float ref_lod = sqrt(clamp(p_roughness, 0.0, 1.0)) * resolve_frame.radiance_params.z;
		vec3 rad_spec = textureLod(sampler2D(radiance_octmap, clamp_linear_sampler), ref_uv, ref_lod).rgb;
#endif
		rad_spec *= horizon * horizon;
		float f_nv = 1.0 - ndv;
		float f_nv2 = f_nv * f_nv;
		float f_nv5 = f_nv2 * f_nv2 * f_nv;
		vec3 f_ibl = f0 + (max(vec3(1.0 - p_roughness) * f90, f0) - f0) * f_nv5;
		spec_ibl = rad_spec * resolve_frame.sun_color_ambient.a * f_ibl * p_ao;
	}
	vec3 ambient = (1.0 - p_metallic) * albedo_eff * ambient_light * p_ao + spec_ibl;
	return (direct + ambient) * resolve_frame.camera_pos_exposure.w;
}

shared vec4 s_nrm[VGEO_VISBUF_TILE_SIZE][VGEO_VISBUF_TILE_SIZE];

void main() {
	uint lx = gl_LocalInvocationID.x;
	uint ly = gl_LocalInvocationID.y;
	s_nrm[ly][lx] = vec4(0.0);

	uvec2 tile_coord;
	if ((params.output_flags & 8u) != 0u) {
		tile_coord = gl_WorkGroupID.xy;
	} else {
		uint tile_slot = params.material_bucket * params.max_tiles_per_bucket + gl_WorkGroupID.x;
		uint packed_tile = material_tile_list.packed_tiles[tile_slot];
		tile_coord = uvec2(packed_tile & 0xFFFFu, packed_tile >> 16u);
	}
	ivec2 pixel = ivec2(tile_coord * VGEO_VISBUF_TILE_SIZE + gl_LocalInvocationID.xy);
	ivec2 vp_size = ivec2(resolve_frame.viewport_params.xy);

	bool valid_px = !any(greaterThanEqual(pixel, vp_size));
	uint payload = 0u;
	if (valid_px && !fetch_vis_payload(pixel, payload)) {
		valid_px = false;
	}

	uint cluster_slot = 0u;
	uint tri_id = 0u;
	if (valid_px) {
		cluster_slot = vgeo_unpack_cluster_id(payload);
		tri_id = vgeo_unpack_tri_id(payload);
		if (cluster_slot >= params.visible_cluster_count) {
			valid_px = false;
		}
	}

	VisbufClusterRef cref;
	MeshletDesc m;
	uint mat_id_raw = 0u;
	if (valid_px) {
		cref = visible_clusters.clusters[cluster_slot];
		m = meshlet_descs.meshlets[cref.meshlet_index];
		mat_id_raw = (cref.material_id != 0xFFFFFFFFu) ? cref.material_id : m.material_id;
		uint mat_bucket = (cref.material_id != 0xFFFFFFFFu) ? 0u : (m.material_id & 63u);
		if (mat_bucket != params.material_bucket || tri_id >= m.triangle_count) {
			valid_px = false;
		}
	}

	vec2 pixel_ndc = ((vec2(pixel) + 0.5) * resolve_frame.viewport_params.zw) * 2.0 - 1.0;
	vec3 world_pos = vec3(0.0);
	vec3 world_normal = vec3(0.0, 1.0, 0.0);
	vec3 geo_normal = vec3(0.0, 1.0, 0.0);
	vec3 albedo = vec3(0.0);
	float roughness = 0.5;
	float metallic = 0.0;
	float ao = 1.0;
	float normal_var = 0.0;
	float cam_dist = 0.0;
	vec3 view_dir = vec3(0.0, 0.0, 1.0);
	float spec_weight = 1.0;
	vec3 spec_color = vec3(1.0);
	float spec_ior = 1.5;
	bool compat_f0 = false;
	bool spec_pack1 = false;

	if (valid_px) {
		MeshletInstanceDesc inst = instance_descs.instances[cref.instance_index];
		uint base = m.triangle_offset + tri_id * 3u;
		ResidentVertex v0 = resident_vertices.vertices[m.vertex_offset + read_tri_index(base + 0u)];
		ResidentVertex v1 = resident_vertices.vertices[m.vertex_offset + read_tri_index(base + 1u)];
		ResidentVertex v2 = resident_vertices.vertices[m.vertex_offset + read_tri_index(base + 2u)];

		uint mat_idx = min(mat_id_raw, max(params.material_count, 1u) - 1u);
		VisbufMaterialDesc mat = material_table.materials[mat_idx];
		spec_weight = mat.metallic_roughness_emissive.w;
		spec_color = mat.specular_color_ior.rgb;
		spec_ior = mat.specular_color_ior.w;
		compat_f0 = (mat.extra_flags & 8u) != 0u;
		spec_pack1 = (mat.flags & 16u) != 0u && (mat.extra_flags & 2u) == 0u;
		vec3 wp0 = (inst.model_matrix * vec4(v0.px, v0.py, v0.pz, 1.0)).xyz;
		vec3 wp1 = (inst.model_matrix * vec4(v1.px, v1.py, v1.pz, 1.0)).xyz;
		vec3 wp2 = (inst.model_matrix * vec4(v2.px, v2.py, v2.pz, 1.0)).xyz;
		float depth_off = float(mat.flags >> 24u) * 0.0001;
		if (depth_off > 0.0) {
			wp0 = mix(wp0, resolve_frame.camera_pos_exposure.xyz, depth_off);
			wp1 = mix(wp1, resolve_frame.camera_pos_exposure.xyz, depth_off);
			wp2 = mix(wp2, resolve_frame.camera_pos_exposure.xyz, depth_off);
		}

		vec4 c0 = resolve_frame.view_proj * vec4(wp0, 1.0);
		vec4 c1 = resolve_frame.view_proj * vec4(wp1, 1.0);
		vec4 c2 = resolve_frame.view_proj * vec4(wp2, 1.0);

		VisbufBarycentrics bc = vgeo_compute_barycentrics(c0, c1, c2, pixel_ndc, resolve_frame.viewport_params.zw);
		if (!bc.valid) {
			valid_px = false;
		} else {
			world_pos = wp0 * bc.bary.x + wp1 * bc.bary.y + wp2 * bc.bary.z;

			mat3 m3 = mat3(inst.model_matrix);
			float c0_sq = dot(m3[0], m3[0]);
			float c1_sq = dot(m3[1], m3[1]);
			float c2_sq = dot(m3[2], m3[2]);
			float m3_det = determinant(m3);
			bool non_uniform = (abs(c0_sq - c1_sq) + abs(c0_sq - c2_sq)) > (c0_sq * 1e-3);
			mat3 nrm_mat = (non_uniform && abs(m3_det) > 1e-12) ? transpose(inverse(m3)) : m3;
			float inv_scale = 1.0 / max(inst.scale_and_flags.x, 1e-4);
			vec3 ln0 = vgeo_unpack_oct_snorm16(v0.normal_oct);
			vec3 ln1 = vgeo_unpack_oct_snorm16(v1.normal_oct);
			vec3 ln2 = vgeo_unpack_oct_snorm16(v2.normal_oct);
			world_normal = normalize(nrm_mat * (ln0 * bc.bary.x + ln1 * bc.bary.y + ln2 * bc.bary.z));
			geo_normal = world_normal;
			vec3 dnrm_dx = m3 * (ln0 * bc.dbary_dx.x + ln1 * bc.dbary_dx.y + ln2 * bc.dbary_dx.z);
			vec3 dnrm_dy = m3 * (ln0 * bc.dbary_dy.x + ln1 * bc.dbary_dy.y + ln2 * bc.dbary_dy.z);
			normal_var = clamp((dot(dnrm_dx, dnrm_dx) + dot(dnrm_dy, dnrm_dy)) * (inv_scale * inv_scale), 0.0, 1.0);

			vec2 uv0 = vec2(v0.u, v0.v);
			vec2 uv1 = vec2(v1.u, v1.v);
			vec2 uv2 = vec2(v2.u, v2.v);
			vec2 uv = uv0 * bc.bary.x + uv1 * bc.bary.y + uv2 * bc.bary.z;
			vec2 duv_dx = uv0 * bc.dbary_dx.x + uv1 * bc.dbary_dx.y + uv2 * bc.dbary_dx.z;
			vec2 duv_dy = uv0 * bc.dbary_dy.x + uv1 * bc.dbary_dy.y + uv2 * bc.dbary_dy.z;

			vec2 scaled_uv = uv * mat.uv_scale_offset.xy + mat.uv_scale_offset.zw;
			vec2 scaled_duv_dx = duv_dx * mat.uv_scale_offset.xy;
			vec2 scaled_duv_dy = duv_dy * mat.uv_scale_offset.xy;

			albedo = mat.base_color_factor.rgb;
			if ((mat.flags & 1u) != 0u && mat.albedo_tex_index < 8192u) {
				vec3 tex_col = textureGrad(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_tex_index)], linear_repeat_sampler), scaled_uv, scaled_duv_dx, scaled_duv_dy).rgb;
				albedo *= tex_col;
			}
			if ((mat.flags & 32u) != 0u) {
				vec3 vc = unpackUnorm4x8(v0.color_rgba8).rgb * bc.bary.x +
						unpackUnorm4x8(v1.color_rgba8).rgb * bc.bary.y +
						unpackUnorm4x8(v2.color_rgba8).rgb * bc.bary.z;
				if ((mat.flags & 128u) != 0u) {
					vc = mix(vc / 12.92, pow((vc + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), vc));
				}
				albedo *= vc;
			}

			roughness = mat.metallic_roughness_emissive.y;
			metallic = mat.metallic_roughness_emissive.x;
			ao = 1.0;
			vec4 spec_col_tex = vec4(1.0);
			if ((mat.extra_flags & 1u) != 0u && mat.spec_tex_index < 8192u) {
				spec_col_tex = textureGrad(sampler2D(bindless_textures[nonuniformEXT(mat.spec_tex_index)], linear_repeat_sampler), scaled_uv, scaled_duv_dx, scaled_duv_dy);
				spec_color *= spec_col_tex.rgb;
			}
			if ((mat.flags & 4u) != 0u && mat.orm_tex_index < 8192u) {
				vec4 orm = textureGrad(sampler2D(bindless_textures[nonuniformEXT(mat.orm_tex_index)], linear_repeat_sampler), scaled_uv, scaled_duv_dx, scaled_duv_dy);
				float r_sample = orm.r;
				float m_sample = (mat.flags & 16u) != 0u ? 0.0 : orm.g;
				float ao_sample = (mat.flags & 16u) != 0u ? 1.0 : orm.b;
				float w_sample = ((mat.flags & 16u) != 0u) ? (((mat.extra_flags & 2u) != 0u) ? dot(spec_col_tex.rgb, vec3(0.2126, 0.7152, 0.0722)) : orm.g) : orm.a;
				if ((mat.flags & 64u) != 0u) {
					roughness = mix(mat.base_color_factor.a, mat.metallic_roughness_emissive.y, r_sample);
					metallic = mat.metallic_roughness_emissive.x * m_sample;
				} else {
					roughness = mat.metallic_roughness_emissive.y * r_sample;
					metallic = mat.metallic_roughness_emissive.x * m_sample;
				}
				if ((mat.extra_flags & 4u) != 0u) {
					spec_weight = mix(mat.specular_weight_range.x, mat.specular_weight_range.y, w_sample);
				} else {
					spec_weight *= w_sample;
				}
				ao = mix(1.0, ao_sample, mat.metallic_roughness_emissive.z);
			}

			if ((mat.flags & 2u) != 0u && mat.normal_tex_index < 8192u) {
				float sign_w;
				float tan_s1;
				float tan_s2;
				vec3 lt0 = vgeo_unpack_oct_tan15(v0.tangent_oct_sign, sign_w);
				vec3 lt1 = vgeo_unpack_oct_tan15(v1.tangent_oct_sign, tan_s1);
				vec3 lt2 = vgeo_unpack_oct_tan15(v2.tangent_oct_sign, tan_s2);
				vec3 world_tan = m3 * (lt0 * bc.bary.x + lt1 * bc.bary.y + lt2 * bc.bary.z);
				if (dot(world_tan, world_tan) > 1e-10) {
					vec3 T = normalize(world_tan - world_normal * dot(world_normal, world_tan));
					vec3 B = cross(world_normal, T) * ((m3_det < 0.0) ? -sign_w : sign_w);
					vec2 nm_xy = textureGrad(sampler2D(bindless_textures[nonuniformEXT(mat.normal_tex_index)], linear_repeat_sampler), scaled_uv, scaled_duv_dx, scaled_duv_dy).rg * 2.0 - 1.0;
					if ((mat.flags & 8u) != 0u) {
						nm_xy.y = -nm_xy.y;
					}
					vec3 nm = vec3(nm_xy, sqrt(max(1.0 - dot(nm_xy, nm_xy), 0.0)));
					float normal_scale = unpackHalf2x16(mat.extra_flags).y;
					nm = normalize(normal_scale < 1.0 ? mix(vec3(0.0, 0.0, 1.0), nm, normal_scale) : vec3(nm.xy * normal_scale, nm.z));
					world_normal = normalize(T * nm.x + B * nm.y + world_normal * nm.z);
				}
			}

			vec3 to_cam = resolve_frame.camera_pos_exposure.xyz - world_pos;
			float cam_dist_sq = dot(to_cam, to_cam);
			float inv_cam_dist = inversesqrt(max(cam_dist_sq, 1e-12));
			cam_dist = cam_dist_sq * inv_cam_dist;
			view_dir = to_cam * inv_cam_dist;
			if (inst.scale_and_flags.y > 0.5 && dot(world_normal, to_cam) < 0.0) {
				world_normal = -world_normal;
			}
			if (inst.scale_and_flags.y > 0.5 && dot(geo_normal, to_cam) < 0.0) {
				geo_normal = -geo_normal;
			}
			s_nrm[ly][lx] = vec4(world_normal, float(cref.instance_index + 1u));
		}
	}

	memoryBarrierShared();
	barrier();

	if (!valid_px) {
		return;
	}

	float self_id = float(cref.instance_index + 1u);
	vec4 nx = s_nrm[ly][lx ^ 1u];
	vec4 ny = s_nrm[ly ^ 1u][lx];
	float nm_var = 0.0;
	if (nx.w == self_id) {
		vec3 dnx = nx.xyz - world_normal;
		nm_var = max(nm_var, dot(dnx, dnx));
	}
	if (ny.w == self_id) {
		vec3 dny = ny.xyz - world_normal;
		nm_var = max(nm_var, dot(dny, dny));
	}
	roughness = clamp(sqrt(roughness * roughness + min(max(normal_var * 0.5, nm_var * 0.5), 0.36)), 0.08, 1.0);
	metallic = clamp(metallic, 0.0, 1.0);

	vec3 shaded = shade_pbr_surface(clamp(albedo, vec3(0.0), vec3(1.0)), world_normal, geo_normal, world_pos, view_dir, roughness, metallic, ao, spec_weight, spec_color, spec_ior, compat_f0, spec_pack1);
	if (resolve_frame.fog_color_density.w > 0.0) {
		float fog_amt = 0.0;
		if (resolve_frame.fog_params.w > 0.0) {
			float fz = smoothstep(resolve_frame.fog_params.y, resolve_frame.fog_params.z, cam_dist);
			fog_amt = fz > 0.0 ? pow(fz, resolve_frame.fog_params.w) * resolve_frame.fog_color_density.w : 0.0;
		} else {
			fog_amt = 1.0 - exp(min(0.0, -cam_dist * resolve_frame.fog_color_density.w));
		}
		if (fog_amt > 0.0) {
			vec3 fog_col = resolve_frame.fog_color_density.rgb;
			if (resolve_frame.fog_params.x > 0.0 && resolve_frame.radiance_params.w > 0.5) {
				vec2 fog_uv = vec3_to_oct_with_border(-view_dir, resolve_frame.radiance_params.xy);
#ifdef USE_RADIANCE_OCTMAP_ARRAY
				vec3 sky_fog = textureLod(sampler2DArray(radiance_octmap, clamp_linear_sampler), vec3(fog_uv, 1.0), 0.0).rgb;
#else
				vec3 sky_fog = textureLod(sampler2D(radiance_octmap, clamp_linear_sampler), fog_uv, 1.0).rgb;
#endif
				fog_col = mix(fog_col, sky_fog, resolve_frame.fog_params.x);
			}
			shaded = mix(shaded, fog_col, min(fog_amt, 1.0));
		}
	}
	imageStore(out_color, pixel, vec4(shaded, (params.output_flags & 16u) != 0u ? 0.0 : 1.0));

	if ((params.output_flags & 1u) != 0u) {
		vec3 view_nrm = normalize(mat3(resolve_frame.view_matrix) * world_normal);
		imageStore(out_normal_roughness, pixel, vec4(view_nrm * 0.5 + 0.5, roughness * (127.0 / 255.0)));
	}
	if ((params.output_flags & 2u) != 0u) {
		vec4 prev_clip = resolve_frame.prev_view_proj * vec4(world_pos, 1.0);
		vec2 prev_ndc = prev_clip.xy / max(prev_clip.w, 1e-6);
		vec2 curr_ndc = pixel_ndc - resolve_frame.cloud_shadow_params.zw;
		vec2 velocity = (prev_ndc - curr_ndc) * 0.5;
		imageStore(out_velocity, pixel, vec4(velocity, 0.0, 0.0));
	}
	if ((params.output_flags & 4u) != 0u) {
		imageStore(out_albedo, pixel, vec4(clamp(albedo, vec3(0.0), vec3(1.0)), metallic));
	}
}
