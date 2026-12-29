#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_nonuniform_qualifier : require
#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_int64 : require
#endif

#include "../oct_inc.glsl"
#include "../scene_forward_streaming_inc.glsl"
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
	StoredMeshlet meshlets[];
} meshlet_descs;

layout(set = 0, binding = 4, std430) readonly buffer PlacementsBuffer {
	VisbufPlacement items[];
} placements;

layout(set = 0, binding = 5, std430) readonly buffer ResidentVertexBuffer {
	StoredVertex vertices[];
} resident_vertices;

layout(set = 0, binding = 6, std430) readonly buffer PackedTrianglesBuffer {
	uint packed_bytes[];
} packed_triangles;

layout(set = 0, binding = 7, std430) readonly buffer MaterialTableBuffer {
	VisbufMaterialDesc materials[];
} material_table;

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
	vec4 mirror_light;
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
	vec4 sun_filter;
	vec4 sun_filter_pixel;
	vec4 surface_params;
	vec4 sun_filter_kernel[32];
	vec4 fog_height;
	vec4 aerial_haze;
	vec4 volume_haze;
} resolve_frame;

layout(rgba16f, set = 0, binding = 10) uniform writeonly image2D out_color;
layout(rgba8, set = 0, binding = 11) uniform writeonly image2D out_normal_roughness;
#ifdef TEMPORAL_METADATA
layout(rgba16f, set = 0, binding = 12) uniform writeonly image2D out_velocity;
#else
layout(rg16f, set = 0, binding = 12) uniform writeonly image2D out_velocity;
#endif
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
layout(set = 0, binding = 25) uniform texture2D dfg;
layout(set = 0, binding = 26) uniform texture3D aerial_haze_texture;
layout(set = 0, binding = 27) uniform texture3D volume_haze_texture;
layout(set = 0, binding = 28, std430) buffer MaterialFeedbackBuffer {
	uint data[];
} material_feedback;
layout(set = 0, binding = 29) uniform texture2DArray water_fog_mask;

layout(set = 1, binding = 0) uniform sampler linear_repeat_sampler;
layout(set = 1, binding = 1) uniform texture2D bindless_textures[VGEO_MAX_TEXTURES];

layout(push_constant, std430) uniform Params {
	uint visible_cluster_count;
	uint material_count;
	uint output_flags;
	uint feedback_pixel;
} params;

layout(constant_id = 0) const uint sc_known_switches = 0u;
layout(constant_id = 1) const uint sc_switches = 0u;
layout(constant_id = 2) const bool sc_knows_numbers = false;
layout(constant_id = 3) const uint sc_shader_choices = 0u;
layout(constant_id = 4) const uint sc_effects = 0u;
layout(constant_id = 5) const uint sc_light_facts = 0u;

bool has_switch(uint p_flag) {
	return ((sc_known_switches & p_flag) != 0u ? sc_switches & p_flag : params.output_flags & p_flag) != 0u;
}

vec3 compat_reflectance(vec3 p_strength) {
	return clamp(p_strength * mix(0.04, 1.0, smoothstep(0.35, 0.75, max(p_strength.r, max(p_strength.g, p_strength.b)))), vec3(0.0), vec3(1.0));
}

#include "vgeo_own_surface_inc.glsl"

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

float far_shadow_seen(vec3 p_uvw, float p_terrain, vec4 p_caster, float p_world_y, float p_tan_elevation, float p_elevation, float p_radius, bool p_near) {
	float z = max(p_world_y - p_terrain, 0.0);
	float solid = far_shadow_horizon(p_caster.r, p_caster.g, p_tan_elevation, z);
	float blocked = far_shadow_below(solid, p_elevation, p_radius);
	if (!p_near && blocked < 1.0 && p_caster.a > p_caster.b) {
		float band_distance = textureLod(sampler2DArray(far_shadow_bands, clamp_linear_sampler), p_uvw, 0.0).r;
		float low = far_shadow_horizon(p_caster.b, band_distance, p_tan_elevation, z);
		float high = far_shadow_horizon(p_caster.a, band_distance, p_tan_elevation, z);
		blocked += max(0.0, far_shadow_below(high, p_elevation, p_radius) - far_shadow_below(max(low, solid), p_elevation, p_radius));
	}
	return 1.0 - min(blocked, 1.0);
}

vec4 far_shadow_caster(vec3 p_uvw, bool p_near) {
	return p_near ? textureLod(sampler2DArray(far_shadow_near, clamp_linear_sampler), p_uvw, 0.0) : textureLod(sampler2DArray(far_shadow_heights, clamp_linear_sampler), p_uvw, 0.0);
}

float far_shadow_level(uint p_level, vec2 p_offset, float p_world_y, vec2 p_across, float p_tan_elevation, float p_elevation, float p_radius, bool p_near) {
	vec4 level = far_shadow.slots[0].levels[p_level];
	vec3 uvw = vec3((p_offset - level.xy) * level.z + 0.5, float(p_level));
	float terrain = textureLod(sampler2DArray(far_shadow_terrain, clamp_linear_sampler), uvw, 0.0).r;
	vec4 caster = far_shadow_caster(uvw, p_near);
	float spread = max(caster.g, 0.0) * far_shadow.slots[0].tan_radius * level.z;
	if (spread <= 0.0) {
		return far_shadow_seen(uvw, terrain, caster, p_world_y, p_tan_elevation, p_elevation, p_radius, p_near);
	}
	float jitter = (fract(resolve_frame.sun_filter.z * 0.618034 + 0.5) - 0.5) * 0.5;
	vec4 u = vec4(-0.75, -0.25, 0.25, 0.75) + jitter;
	vec4 w = sqrt(max(1.0 - u * u, 0.0));
	vec3 at[4];
	vec4 terrains;
	vec4 casters[4];
	for (uint k = 0u; k < 4u; k++) {
		at[k] = vec3(uvw.xy + p_across * (u[k] * spread), uvw.z);
		terrains[k] = textureLod(sampler2DArray(far_shadow_terrain, clamp_linear_sampler), at[k], 0.0).r;
		casters[k] = far_shadow_caster(at[k], p_near);
	}
	float visible = 0.0;
	for (uint k = 0u; k < 4u; k++) {
		visible += w[k] * far_shadow_seen(at[k], terrains[k], casters[k], p_world_y, p_tan_elevation, p_elevation, p_radius, p_near);
	}
	return visible / max(w.x + w.y + w.z + w.w, 0.0001);
}

float far_shadow_visibility(vec3 p_offset, float p_world_y, vec3 p_normal, bool p_near) {
	uint levels = min(p_near ? far_shadow.slots[0].near_level_count : far_shadow.slots[0].level_count, 8u);
	vec4 direction = far_shadow.slots[0].direction;
	vec2 across = dot(direction.xz, direction.xz) > 0.0 ? normalize(vec2(-direction.z, direction.x)) : vec2(1.0, 0.0);
	float elevation = atan(direction.w);
	float radius = atan(far_shadow.slots[0].tan_radius);
	for (uint k = 0u; k < levels; k++) {
		vec4 level = far_shadow.slots[0].levels[k];
		vec2 lookup = p_offset.xz + p_normal.xz * level.w;
		vec2 edge = abs((lookup - level.xy) * level.z) * 2.0;
		float outer = max(edge.x, edge.y);
		if (outer >= 1.0) {
			continue;
		}
		float visible = far_shadow_level(k, lookup, p_world_y, across, direction.w, elevation, radius, p_near);
		float blend = clamp((outer - 0.875) * 8.0, 0.0, 1.0);
		if (blend > 0.0 && k + 1u < levels) {
			vec2 next_lookup = p_offset.xz + p_normal.xz * far_shadow.slots[0].levels[k + 1u].w;
			visible = mix(visible, far_shadow_level(k + 1u, next_lookup, p_world_y, across, direction.w, elevation, radius, p_near), blend);
		}
		return visible;
	}
	return 1.0;
}

vec4 sun_filter_bounds(vec2 p_uv, uint p_cascade) {
	vec4 split_ends = resolve_frame.shadow_split_offsets;
	vec2 texel = resolve_frame.sun_filter_pixel.xy;
	uint shadowed = uint(resolve_frame.sun_filter_pixel.w);
	vec2 light_size = vec2(shadowed <= 1u ? 1.0 : (shadowed <= 4u ? 0.5 : 0.25), shadowed <= 2u ? 1.0 : 0.5);
	vec2 light_min = floor(clamp(p_uv, vec2(0.0), vec2(1.0 - 1e-6)) / light_size) * light_size;
	vec2 quad_size = split_ends.w > 0.0 ? (light_size * 0.5) : (split_ends.y > 0.0 ? vec2(light_size.x, light_size.y * 0.5) : light_size);
	vec2 quad_offset = split_ends.w > 0.0 ? vec2(float(p_cascade & 1u), float(p_cascade >> 1u)) : (split_ends.y > 0.0 ? vec2(0.0, float(min(p_cascade, 1u))) : vec2(0.0));
	vec2 quad_min = light_min + quad_offset * quad_size;
	vec2 quad_mid = quad_min + quad_size * 0.5;
	return vec4(min(quad_min + texel, quad_mid), max(quad_min + quad_size - texel, quad_mid));
}

float sun_cascade_shadow(uint p_cascade, vec3 p_view_pos, vec3 p_light_dir, vec3 p_normal_bias, mat2 p_turn, float p_blur) {
	vec3 v = p_view_pos + p_light_dir * resolve_frame.shadow_bias[p_cascade] + p_normal_bias * resolve_frame.shadow_normal_bias[p_cascade];
	vec4 coord = resolve_frame.shadow_matrices[p_cascade] * vec4(v, 1.0);
	coord /= coord.w;
	vec4 bounds = sun_filter_bounds(coord.xy, p_cascade);
	vec2 pos = clamp(coord.xy, bounds.xy, bounds.zw);
	uint samples = min(uint(resolve_frame.sun_filter.y), 32u);
	if (samples == 0u) {
		return textureLod(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(pos, coord.z), 0.0);
	}
	vec2 radius = resolve_frame.sun_filter_pixel.xy * max(resolve_frame.sun_filter.x * p_blur, min(resolve_frame.sun_filter.x, 1.0));
	float sum = 0.0;
	if ((samples & 3u) == 0u && uint(resolve_frame.sun_filter_kernel[0].z) >= samples) {
		for (uint i = 0u; i < samples; i += 4u) {
			vec2 at0 = clamp(pos + radius * (p_turn * resolve_frame.sun_filter_kernel[i].xy), bounds.xy, bounds.zw);
			vec2 at1 = clamp(pos + radius * (p_turn * resolve_frame.sun_filter_kernel[i + 1u].xy), bounds.xy, bounds.zw);
			vec2 at2 = clamp(pos + radius * (p_turn * resolve_frame.sun_filter_kernel[i + 2u].xy), bounds.xy, bounds.zw);
			vec2 at3 = clamp(pos + radius * (p_turn * resolve_frame.sun_filter_kernel[i + 3u].xy), bounds.xy, bounds.zw);
			float lit0 = textureLod(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(at0, coord.z), 0.0);
			float lit1 = textureLod(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(at1, coord.z), 0.0);
			float lit2 = textureLod(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(at2, coord.z), 0.0);
			float lit3 = textureLod(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(at3, coord.z), 0.0);
			sum = sum + lit0 + lit1 + lit2 + lit3;
		}
		return sum / float(samples);
	}
	for (uint i = 0u; i < samples; i++) {
		if (i == uint(resolve_frame.sun_filter_kernel[0].z) && (sum <= 0.0 || sum >= float(i))) {
			return sum / float(i);
		}
		vec2 at = clamp(pos + radius * (p_turn * resolve_frame.sun_filter_kernel[i].xy), bounds.xy, bounds.zw);
		sum += textureLod(sampler2DShadow(directional_shadow_atlas, directional_shadow_sampler), vec3(at, coord.z), 0.0);
	}
	return sum / float(samples);
}

float cloud_shadow(vec3 p_view_pos) {
	float below = clamp(-dot(resolve_frame.cloud_shadow_plane, vec4(p_view_pos, 1.0)), 0.0, 1.0);
	if (resolve_frame.cloud_shadow_params.x <= 0.0 || below <= 0.0) {
		return 1.0;
	}
	vec2 uv = vec2(dot(resolve_frame.cloud_shadow_u.xyz, p_view_pos), dot(resolve_frame.cloud_shadow_v.xyz, p_view_pos)) + vec2(resolve_frame.cloud_shadow_u.w, resolve_frame.cloud_shadow_v.w);
	float transmittance = pow(textureLod(sampler2D(cloud_shadow_texture, linear_repeat_sampler), uv, 0.0).r, resolve_frame.cloud_shadow_params.y);
	return mix(1.0, transmittance, resolve_frame.cloud_shadow_params.x * below);
}

uint own_main_sun();
float own_sun_contact_shadow(uint p_index, float p_shadow);

float sample_directional_shadow(vec3 p_world_pos, vec3 p_world_normal, vec2 p_frag_coord) {
	vec3 view_pos = (resolve_frame.view_matrix * vec4(p_world_pos, 1.0)).xyz;
	if (resolve_frame.shadow_params.w < 0.5) {
		return cloud_shadow(view_pos);
	}
	uint main_sun = own_main_sun();
	float contact = own_sun_contact_shadow(main_sun, 1.0);
	float depth_z = (uint(resolve_frame.sun_filter.w) & 8u) != 0u ? length(view_pos) : -view_pos.z;
	vec4 split_ends = resolve_frame.shadow_split_offsets;

	float sh = 1.0;
	uint cascade = depth_z < split_ends.x ? 0u : (depth_z < split_ends.y ? 1u : (depth_z < split_ends.z ? 2u : 3u));
	float split_end = split_ends[cascade];
	if (depth_z < split_end) {
		vec3 view_nrm = normalize(mat3(resolve_frame.view_matrix) * p_world_normal);
		vec3 light_dir = resolve_frame.sun_view_dir.xyz;
		vec3 normal_bias = view_nrm * (1.0 - max(0.0, dot(light_dir, -view_nrm)));
		normal_bias -= light_dir * dot(light_dir, normal_bias);
		float r = fract(52.9829189 * fract(dot(p_frag_coord + vec2(resolve_frame.sun_filter.z * 5.588238), vec2(0.06711056, 0.00583715)))) * 2.0 * 3.14159265;
		float sr = sin(r);
		float cr = cos(r);
		mat2 turn = mat2(vec2(cr, -sr), vec2(sr, cr));
		uint blend = uint(resolve_frame.sun_filter.w);
		sh = sun_cascade_shadow(cascade, view_pos, light_dir, normal_bias, turn, (blend & 1u) != 0u ? 1.0 : split_ends.x / split_end);
		if ((blend & 1u) != 0u && cascade < 3u && (cascade != 1u || split_ends.z > 0.0 || (blend & 2u) == 0u)) {
			float next = smoothstep(split_end * resolve_frame.sun_view_dir.w, split_end, depth_z);
			if (next > 0.0) {
				sh = mix(sh, sun_cascade_shadow(cascade + 1u, view_pos, light_dir, normal_bias, turn, 1.0), next);
			}
		}
	}
	float fade_from = abs(resolve_frame.shadow_params.y);
	float fade_to = max(abs(resolve_frame.shadow_params.z), fade_from + 0.001);
	float fade = smoothstep(fade_from, fade_to, (uint(resolve_frame.sun_filter.w) & 4u) != 0u ? length(view_pos) : depth_z);
	if (far_shadow.slot_of_light[main_sun >> 2u][main_sun & 3u] == 0 && far_shadow.slots[0].level_count > 0u) {
		vec3 offset = p_world_pos - resolve_frame.camera_pos_exposure.xyz;
		float world_y = offset.y + far_shadow.slots[0].eye_y;
		float all_casters = fade > 0.0 ? far_shadow_visibility(offset, world_y, p_world_normal, false) : 1.0;
		float far_casters = (fade < 1.0 && sh > 0.001) ? far_shadow_visibility(offset, world_y, p_world_normal, true) : 1.0;
		sh = mix(min(sh, far_casters), all_casters, fade);
	} else {
		sh = mix(sh, 1.0, fade);
	}
	sh = min(sh, contact);
	float final_sh = mix(1.0, sh, resolve_frame.shadow_params.x);
	return final_sh > 0.0 ? final_sh * cloud_shadow(view_pos) : 0.0;
}

vec3 sky_mirror_light(vec3 p_direction, float p_roughness) {
	vec2 uv = vec3_to_oct_with_border(p_direction, resolve_frame.radiance_params.xy);
	float lod = sqrt(clamp(p_roughness, 0.0, 1.0)) * resolve_frame.radiance_params.z;
#ifdef USE_RADIANCE_OCTMAP_ARRAY
	float layer;
	float blend = modf(lod, layer);
	vec3 light = textureLod(sampler2DArray(radiance_octmap, clamp_linear_sampler), vec3(uv, layer), 0.0).rgb;
	if (blend > 0.0) {
		light = mix(light, textureLod(sampler2DArray(radiance_octmap, clamp_linear_sampler), vec3(uv, layer + 1.0), 0.0).rgb, blend);
	}
	return light;
#else
	return textureLod(sampler2D(radiance_octmap, clamp_linear_sampler), uv, lod).rgb;
#endif
}

struct ShadedSurface {
	vec3 albedo;
	vec3 normal;
	vec3 geo_normal;
	vec3 position;
	vec3 view;
	float roughness;
	float filtered_roughness;
	float metallic;
	float occlusion;
	float specular_weight;
	vec3 specular_color;
	float specular_ior;
	bool compat_f0;
	bool compat_diffuse;
	float edge_share;
	bool specular_adds;
	bool no_sky_mirror;
	bool engine_sky;
	bool burley;
};

#include "vgeo_own_lamps_inc.glsl"

vec3 shade_pbr_surface(ShadedSurface p, vec2 p_frag_coord) {
	vec3 n = p.normal;
	vec3 v = p.view;
	float ndv = clamp(dot(n, v), 0.0001, 1.0);
	float fv = 1.0 - ndv;
	float fv2 = fv * fv;
	float fv5 = fv2 * fv2 * fv;

	vec3 dielectric;
	vec3 diffuse_albedo = p.albedo;
	if (p.compat_f0) {
		dielectric = compat_reflectance(p.specular_color * p.specular_weight);
	} else {
		float r0 = (p.specular_ior - 1.0) / max(p.specular_ior + 1.0, 1e-4);
		dielectric = vec3(clamp(p.specular_weight * r0 * r0, 0.0, 0.99999));
	}
	vec3 diffuse_left = p.compat_diffuse ? vec3(1.0) - (p.compat_f0 ? dielectric : p.specular_color * dielectric) : vec3(1.0);
	diffuse_albedo *= diffuse_left;
	float specular_limit = has_switch(OWN_LIGHT_FULL_HIGHLIGHTS) ? 2.5 : 1.0;
	float specular = clamp(2.5 * sqrt(max(dielectric.r, max(dielectric.g, dielectric.b))), 0.0, specular_limit);
	vec3 f0 = mix(vec3(0.16 * specular * specular), diffuse_albedo, p.metallic);
	bool has_decal = has_switch(OWN_LIGHT_DECALS) && !p.engine_sky && own_decal_coverage > 0.0;
	vec3 base_albedo = vec3(0.0);
	vec3 decaled_albedo = vec3(0.0);
	if (has_decal) {
		base_albedo = own_base_albedo * diffuse_left;
		decaled_albedo = p.albedo + (base_albedo - own_base_albedo) * own_base_share;
		diffuse_albedo = decaled_albedo;
		f0 = mix(vec3(0.16 * specular * specular), decaled_albedo, p.metallic);
	}

	vec2 dfg_terms = textureLod(sampler2D(dfg, clamp_linear_sampler), vec2(ndv, 1.0 - p.filtered_roughness), 0.0).rg;
	vec3 energy = vec3(1.0) + f0 * (1.0 / dfg_terms.g - 1.0);
	vec4 bounced = vec4(0.0);
	if (has_switch(OWN_LIGHT_BOUNCE)) {
		bounced = own_bounced_light(p_frag_coord);
	}
	vec3 direct = vec3(0.0);
	vec3 l = resolve_frame.sun_dir_intensity.xyz;
	float ndl = min(dot(n, l), 1.0);
	if (ndl > 0.0 && own_main_sun_reaches()) {
		float shadow = sample_directional_shadow(p.position, p.geo_normal, p_frag_coord);
		if (shadow > 0.0) {
			vec3 h = normalize(l + v);
			float ndh = clamp(dot(n, h), 0.0, 1.0);
			float ldh = clamp(dot(l, h), 0.0, 1.0);
			float fl = 1.0 - ldh;
			float fl2 = fl * fl;
			float alpha = clamp(p.filtered_roughness, 0.045, 1.0);
			alpha *= alpha;
			float a = ndh * alpha;
			float k = alpha / (1.0 - ndh * ndh + a * a);
			float g = 0.5 / mix(2.0 * ndl * ndv, ndl + ndv, alpha);
			vec3 fresnel = f0 + (vec3(clamp(dot(f0, vec3(16.5)), p.metallic, 1.0)) - f0) * (fl2 * fl2 * fl);
			vec3 mirror = energy * fresnel * min(k * k * (1.0 / 3.14159265), 65504.0) * min(g, 65504.0) * resolve_frame.surface_params.z;
			vec3 diffuse = diffuse_albedo * ((1.0 - p.metallic) * (1.0 / 3.14159265));
			if (p.burley) {
				float grazing = 2.0 * ldh * ldh * p.filtered_roughness - 0.5;
				float nl = 1.0 - ndl;
				float nl2 = nl * nl;
				diffuse *= (1.0 + grazing * fv5) * (1.0 + grazing * nl2 * nl2 * nl);
			}
			vec3 sun_light = resolve_frame.sun_color_ambient.rgb * (ndl * resolve_frame.sun_dir_intensity.w * shadow);
			direct = (diffuse + mirror) * sun_light;
			own_direct_diffuse = diffuse * sun_light;
		}
	}

	if ((own_suns() & 0xFFu) != 0u) {
		direct += own_other_suns(p, f0, energy, diffuse_albedo);
	}
	if (has_switch(OWN_LIGHT_LAMPS)) {
		direct += own_lamp_light(p, f0, energy, diffuse_albedo);
	}
	vec3 open_share = vec3(p.occlusion);
	if (has_switch(OWN_LIGHT_OCCLUSION)) {
		float direct_share = own_direct_occlusion(p.occlusion);
		direct *= direct_share;
		own_direct_diffuse *= direct_share;
		open_share = own_ambient_occlusion(p.occlusion, p.albedo);
	}
	vec3 seen_share = open_share;
	if (has_switch(OWN_LIGHT_BOUNCE)) {
		if (own_has_effect(SCREEN_SPACE_EFFECTS_FLAGS_LIGHTING_SOURCES)) {
			open_share = own_ambient_occlusion(min(p.occlusion, 1.0 - bounced.a), p.albedo);
		} else {
			open_share *= 1.0 - bounced.a;
		}
	}

	vec3 ambient_light = resolve_frame.ambient_color_mix.rgb;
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

	vec4 probe_mirror = vec4(0.0);
	if (has_switch(OWN_LIGHT_PROBES)) {
		own_probe_light(p, ambient_light, probe_mirror);
	}

	vec3 gloss = vec3(1.0 - p.roughness);
	vec3 dielectric_edge = gloss * (p.compat_f0 ? clamp(p.specular_color * p.specular_weight, vec3(0.0), vec3(1.0)) : vec3(p.edge_share));
	vec3 dielectric_sky = dielectric + (max(dielectric_edge, dielectric) - dielectric) * fv5;
	vec3 metal_albedo = has_decal ? own_base_albedo : p.albedo;
	vec3 metal_sky = metal_albedo + (max(gloss, metal_albedo) - metal_albedo) * fv5;
	vec3 base_weight = (has_decal ? own_base_albedo : p.albedo) * (p.specular_adds || p.engine_sky ? vec3(1.0) : vec3(1.0) - dielectric_sky) * (1.0 - (has_decal ? own_base_metallic : p.metallic));
	if (has_switch(OWN_LIGHT_BOUNCE_SOURCE)) {
		own_bounce_source = p.engine_sky ? own_direct_diffuse : own_direct_diffuse / clamp(base_weight / max(diffuse_albedo, vec3(1e-3)), vec3(0.25), vec3(1.0));
	}
	vec3 ambient_weight = base_weight;
	if (has_decal) {
		ambient_weight = base_weight * (1.0 - own_decal_coverage) + (decaled_albedo - base_albedo * (1.0 - own_decal_coverage)) * (1.0 - p.metallic);
	}
	vec3 ambient = (ambient_light * open_share + bounced.rgb) * ambient_weight;
	const bool has_screen_mirror = has_switch(OWN_LIGHT_SCREEN_MIRROR);
	const bool gives_mirror = has_switch(OWN_LIGHT_MIRROR_INPUTS);
	if ((resolve_frame.mirror_light.w > 0.5 || probe_mirror.a > 0.0 || has_screen_mirror || gives_mirror) && (!p.no_sky_mirror || has_decal)) {
		vec3 refl = reflect(-v, n);
		refl = mix(refl, n, p.filtered_roughness * p.filtered_roughness);
		float horizon = min(1.0 + dot(refl, has_switch(64u) ? p.geo_normal : n), 1.0);
		vec3 weight = mix(p.compat_f0 ? dielectric_sky : p.specular_color * dielectric_sky, min(p.specular_weight * metal_sky, vec3(1.0)), has_decal ? own_base_metallic : p.metallic);
		if (has_decal) {
			weight = mix(p.no_sky_mirror ? vec3(0.0) : weight, energy * ((clamp(50.0 * f0.g, p.metallic, 1.0) - f0) * dfg_terms.r + f0 * dfg_terms.g), own_decal_coverage);
		}
		vec3 open_weight = weight;
		const bool has_bent_normals = own_has_bent_normals();
		weight *= has_bent_normals ? 1.0 : clamp(pow(ndv + p.occlusion, exp2(-16.0 * p.filtered_roughness * p.filtered_roughness - 1.0)) - 1.0 + p.occlusion, 0.0, 1.0);
		if (p.engine_sky) {
			weight = energy * ((clamp(50.0 * f0.g, p.metallic, 1.0) - f0) * dfg_terms.r + f0 * dfg_terms.g);
			open_weight = weight;
			if (has_switch(1024u) && !has_bent_normals && !own_has_fact(OWN_FACT_OPENS_ENGINE_MIRROR, implementation_data.opens_engine_mirror)) {
				float seen = min(dot(ambient_light * seen_share, vec3(0.3, 0.59, 0.11)) * 8.0, 1.0);
				weight *= max(min((1.0 - p.filtered_roughness) * p.metallic * seen * 10.0, 1.0), seen);
			}
		}
		if (has_bent_normals) {
			weight *= own_bent_occlusion(p, p_frag_coord);
		}
		vec3 mirrored = vec3(0.0);
		if (resolve_frame.mirror_light.w > 0.5 && probe_mirror.a < 1.0) {
			mirrored = resolve_frame.mirror_light.rgb;
			if (resolve_frame.mirror_light.w < 1.5) {
				mirrored *= sky_mirror_light(refl, p.filtered_roughness) * (horizon * horizon);
			}
			mirrored *= weight * max(1.0 - probe_mirror.a, 0.0);
		}
		mirrored += probe_mirror.rgb * open_weight;
		ambient += mirrored;
		if (has_screen_mirror) {
			vec4 on_screen = own_screen_mirror(p.filtered_roughness, p_frag_coord);
			own_hidden_mirror = mirrored * on_screen.a - on_screen.rgb * open_weight;
			ambient -= own_hidden_mirror;
		}
		if (gives_mirror) {
			own_added_mirror = mirrored;
			own_mirror_weight = open_weight;
			own_mirror_strength = own_screen_mirror_strength(p.filtered_roughness);
		}
	}
	return (direct + ambient) * resolve_frame.camera_pos_exposure.w;
}

shared vec4 s_nrm[VGEO_VISBUF_TILE_SIZE][VGEO_VISBUF_TILE_SIZE];
shared uint s_lit[VGEO_VISBUF_TILE_SIZE][VGEO_VISBUF_TILE_SIZE];

void ask_for_texture_size(uint p_place, ivec2 p_pixel, vec2 p_duv_dx, vec2 p_duv_dy) {
	if (has_switch(32u) && p_place < material_feedback.data.length() && uint((p_pixel.y & 3) * 4 + (p_pixel.x & 3)) == params.feedback_pixel) {
		uint wanted_size = ~floatBitsToUint(streaming_footprint_sq(p_duv_dx, p_duv_dy));
		if (material_feedback.data[p_place] < wanted_size) {
			atomicMax(material_feedback.data[p_place], wanted_size);
		}
	}
}

vec4 simple_fog(vec3 p_world_pos, vec3 p_ray, float p_view_depth, float p_distance) {
	float fog_amount;
	if (resolve_frame.fog_params.w > 0.0) {
		float fog_z = smoothstep(resolve_frame.fog_params.y, resolve_frame.fog_params.z, p_distance);
		fog_amount = pow(fog_z, resolve_frame.fog_params.w) * resolve_frame.fog_color_density.w;
	} else {
		fog_amount = 1.0 - exp(min(0.0, -p_distance * resolve_frame.fog_color_density.w));
	}
	if (abs(resolve_frame.fog_height.y) >= 0.0001) {
		float height_amount = 1.0 - exp(min(0.0, (p_world_pos.y - resolve_frame.fog_height.x) * resolve_frame.fog_height.y));
		fog_amount = max(height_amount, fog_amount);
	}
	if (fog_amount == 0.0) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}
	vec3 fog_color = resolve_frame.fog_color_density.rgb;
	if (resolve_frame.fog_params.x > 0.0 && resolve_frame.radiance_params.w > 0.5) {
		float lod_span = resolve_frame.radiance_params.z;
		float z_near = resolve_frame.sun_filter_pixel.z;
		float mip_level = mix(1.0 / lod_span, 1.0, 1.0 - (p_view_depth - z_near) / (resolve_frame.volume_haze.w - z_near)) * lod_span;
		vec2 fog_uv = vec3_to_oct_with_border(p_ray, resolve_frame.radiance_params.xy);
#ifdef USE_RADIANCE_OCTMAP_ARRAY
		float layer;
		float blend = modf(mip_level, layer);
		vec3 sky_a = textureLod(sampler2DArray(radiance_octmap, clamp_linear_sampler), vec3(fog_uv, layer), 0.0).rgb;
		vec3 sky_b = textureLod(sampler2DArray(radiance_octmap, clamp_linear_sampler), vec3(fog_uv, layer + 1.0), 0.0).rgb;
		vec3 sky_fog = mix(sky_a, sky_b, blend);
#else
		vec3 sky_fog = textureLod(sampler2D(radiance_octmap, clamp_linear_sampler), fog_uv, mip_level).rgb;
#endif
		fog_color = mix(fog_color, sky_fog, resolve_frame.fog_params.x);
	}
	if (resolve_frame.fog_height.z > 0.001) {
		float s = max(dot(p_ray, resolve_frame.sun_dir_intensity.xyz), 0.0);
		s *= s;
		s *= s;
		if (s > 0.0) {
			fog_color += resolve_frame.sun_color_ambient.rgb * resolve_frame.sun_dir_intensity.w * cloud_shadow(vec3(0.0)) * (s * s) * resolve_frame.fog_height.z;
		}
		fog_color += own_other_sun_haze(mat3(resolve_frame.view_matrix) * p_ray) * resolve_frame.fog_height.z;
	}
	return vec4(fog_color * fog_amount, 1.0 - fog_amount);
}

vec4 scene_haze(vec2 p_screen_uv, vec3 p_world_pos, vec3 p_ray, float p_distance) {
	vec4 haze = vec4(0.0, 0.0, 0.0, 1.0);
	float view_depth = -(resolve_frame.view_matrix * vec4(p_world_pos, 1.0)).z;
	bool fog_on = resolve_frame.fog_height.w > 0.5;
	if (fog_on) {
		haze = simple_fog(p_world_pos, p_ray, view_depth, p_distance);
	}
	bool aerial_on = resolve_frame.aerial_haze.x > 0.0;
	if (aerial_on) {
		vec3 uvw = vec3(p_screen_uv, p_distance * resolve_frame.aerial_haze.x);
		vec4 aerial = textureLod(sampler3D(aerial_haze_texture, clamp_linear_sampler), uvw, 0.0);
		aerial = mix(vec4(0.0, 0.0, 0.0, 1.0), aerial, clamp(uvw.z * resolve_frame.aerial_haze.z * 2.0, 0.0, 1.0));
		haze = vec4(aerial.rgb * resolve_frame.aerial_haze.y * haze.a + haze.rgb, aerial.a * haze.a);
	}
	if (resolve_frame.volume_haze.z > 0.5) {
		vec3 fog_pos = vec3(p_screen_uv, view_depth * resolve_frame.volume_haze.x);
		vec4 volume = vec4(0.0, 0.0, 0.0, 1.0);
		if (fog_pos.z >= 0.0) {
			if (fog_pos.z < 1.0) {
				fog_pos.z = pow(fog_pos.z, resolve_frame.volume_haze.y);
				float inv_depth = 1.0 / float(max(textureSize(sampler3D(volume_haze_texture, clamp_linear_sampler), 0).z, 1));
				fog_pos.z = max(fog_pos.z - inv_depth * (1.0 - smoothstep(0.25, 0.65, fog_pos.z)), 0.0);
			}
			volume = textureLod(sampler3D(volume_haze_texture, clamp_linear_sampler), fog_pos, 0.0);
		}
		bool legacy = resolve_frame.aerial_haze.w > 0.5;
		if (!fog_on && !aerial_on) {
			haze = legacy ? vec4(volume.rgb * (1.0 - volume.a), volume.a) : volume;
		} else if (legacy) {
			haze = vec4(mix(volume.rgb, haze.rgb, volume.a), mix(0.0, haze.a, volume.a));
		} else {
			haze = vec4(haze.rgb * volume.a + volume.rgb, haze.a * volume.a);
		}
	}
	if (has_switch(128u) && texelFetch(sampler2DArray(water_fog_mask, clamp_linear_sampler), ivec3(ivec2(p_screen_uv * vec2(textureSize(sampler2DArray(water_fog_mask, clamp_linear_sampler), 0).xy)), 0), 0).r > 0.5) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}
	return haze;
}

vec3 debug_view_color(uint p_view, VisbufClusterRef p_cluster, MeshletDesc p_meshlet, uint p_triangle) {
	if (p_view == 3u) {
		if (p_meshlet.lod_error <= 0.0) {
			return vec3(0.05, 0.8, 0.1);
		}
		float coarseness = p_meshlet.parent_error > 1e20 ? 1.0 : clamp((log2(p_meshlet.lod_error / max(p_meshlet.surface_sphere.w, 1e-4)) + 13.0) * 0.1, 0.2, 0.8);
		return coarseness < 0.5 ? mix(vec3(0.05, 0.8, 0.1), vec3(0.9, 0.8, 0.05), coarseness * 2.0) : mix(vec3(0.9, 0.8, 0.05), vec3(0.9, 0.05, 0.05), coarseness * 2.0 - 1.0);
	}
	uint number = p_cluster.meshlet_index * 747796405u + p_cluster.placement_index * 2891336453u + (p_view == 2u ? p_triangle * 1597334677u : 0u);
	number = ((number >> 16u) ^ number) * 73244475u;
	number = ((number >> 16u) ^ number) * 73244475u;
	number = (number >> 16u) ^ number;
	float hue = float(number & 1023u) * (6.0 / 1024.0);
	vec3 color = clamp(abs(mod(vec3(hue, hue + 4.0, hue + 2.0), 6.0) - 3.0) - 1.0, 0.0, 1.0);
	return mix(vec3(1.0), color, 0.55 + 0.4 * float((number >> 10u) & 255u) / 255.0) * (0.35 + 0.55 * float((number >> 18u) & 255u) / 255.0);
}

void main() {
	uint lx = gl_LocalInvocationID.x;
	uint ly = gl_LocalInvocationID.y;
	s_nrm[ly][lx] = vec4(0.0);

	ivec2 pixel = ivec2(gl_WorkGroupID.xy * VGEO_VISBUF_TILE_SIZE + gl_LocalInvocationID.xy);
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
		m = vgeo_load_meshlet(meshlet_descs.meshlets[cref.meshlet_index]);
		mat_id_raw = (cref.material_id != 0xFFFFFFFFu) ? cref.material_id : m.material_id;
		if (tri_id >= m.triangle_count) {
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
	bool compat_diffuse = false;
	float edge_share = 1.0;
	bool specular_adds = false;
	bool no_sky_mirror = false;
	bool engine_sky = false;
	bool burley = false;
	vec4 glow = vec4(0.0, 0.0, 0.0, own_surface.glow.z);
	bool covered = false;
	VisbufPlacement placement;
	ResidentVertex v0;
	ResidentVertex v1;
	ResidentVertex v2;
	vec3 wp0;
	vec3 wp1;
	vec3 wp2;
	vec4 c0;
	vec4 c1;
	vec4 c2;
	uint mat_idx = min(mat_id_raw, max(params.material_count, 1u) - 1u);

	if (valid_px) {
		placement = placements.items[cref.placement_index];
#ifdef VGEO_COMPACT_GEOMETRY
		uint first_bit = tri_id * 18u;
		uint first_shift = first_bit & 31u;
		uint first_word = packed_triangles.packed_bytes[m.triangle_offset + (first_bit >> 5u)];
		uint last_word = packed_triangles.packed_bytes[m.triangle_offset + ((first_bit + 17u) >> 5u)];
		uint corners = (first_word >> first_shift) | ((last_word << 1u) << (31u - first_shift));
		uint corner0 = vgeo_find_vertex(packed_triangles.packed_bytes, m, corners & 63u);
		uint corner1 = vgeo_find_vertex(packed_triangles.packed_bytes, m, (corners >> 6u) & 63u);
		uint corner2 = vgeo_find_vertex(packed_triangles.packed_bytes, m, (corners >> 12u) & 63u);
#else
		uint corner0 = vgeo_find_vertex(packed_triangles.packed_bytes, m, vgeo_load_corner(packed_triangles.packed_bytes, m, tri_id, 0u));
		uint corner1 = vgeo_find_vertex(packed_triangles.packed_bytes, m, vgeo_load_corner(packed_triangles.packed_bytes, m, tri_id, 1u));
		uint corner2 = vgeo_find_vertex(packed_triangles.packed_bytes, m, vgeo_load_corner(packed_triangles.packed_bytes, m, tri_id, 2u));
#endif
		v0 = vgeo_unpack_vertex(vgeo_load_vertex(resident_vertices.vertices, corner0, m), m);
		v1 = vgeo_unpack_vertex(vgeo_load_vertex(resident_vertices.vertices, corner1, m), m);
		v2 = vgeo_unpack_vertex(vgeo_load_vertex(resident_vertices.vertices, corner2, m), m);

		wp0 = vgeo_place(placement, v0.position);
		wp1 = vgeo_place(placement, v1.position);
		wp2 = vgeo_place(placement, v2.position);
		float depth_off = float(material_table.materials[mat_idx].flags >> 24u) * 0.0001;
		if (depth_off > 0.0) {
			wp0 = mix(wp0, resolve_frame.camera_pos_exposure.xyz, depth_off);
			wp1 = mix(wp1, resolve_frame.camera_pos_exposure.xyz, depth_off);
			wp2 = mix(wp2, resolve_frame.camera_pos_exposure.xyz, depth_off);
		}

		c0 = resolve_frame.view_proj * vec4(wp0, 1.0);
		c1 = resolve_frame.view_proj * vec4(wp1, 1.0);
		c2 = resolve_frame.view_proj * vec4(wp2, 1.0);
		covered = has_switch(OWN_LIGHT_SKIP_COVERED) && own_is_covered(pixel, c0, c1, c2);
	}

	if (has_switch(OWN_LIGHT_SKIP_COVERED_TEXTURES)) {
		s_lit[ly][lx] = valid_px && !covered ? 1u : 0u;
		memoryBarrierShared();
		barrier();
		if (valid_px && covered && s_lit[ly][lx ^ 1u] == 0u && s_lit[ly ^ 1u][lx] == 0u) {
			valid_px = false;
			VisbufBarycentrics bc = vgeo_compute_barycentrics(c0, c1, c2, pixel_ndc, resolve_frame.viewport_params.zw);
			if (bc.valid) {
				vec2 uv_scale = material_table.materials[mat_idx].uv_scale_offset.xy;
				vec2 duv_dx = v0.uv * bc.dbary_dx.x + v1.uv * bc.dbary_dx.y + v2.uv * bc.dbary_dx.z;
				vec2 duv_dy = v0.uv * bc.dbary_dy.x + v1.uv * bc.dbary_dy.y + v2.uv * bc.dbary_dy.z;
				ask_for_texture_size(material_table.materials[mat_idx].feedback_index, pixel, duv_dx * uv_scale, duv_dy * uv_scale);
			}
		}
	}

	if (valid_px) {
		bool double_sided = (cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) != 0u;
		VisbufMaterialDesc mat = material_table.materials[mat_idx];
		if (has_switch(OWN_LIGHT_NORMALS_ONLY) && !has_switch(OWN_LIGHT_WEATHER)) {
			mat.flags &= ~33u;
			mat.extra_flags &= ~1u;
		}
		spec_weight = mat.metallic_roughness_emissive.w;
		spec_color = mat.specular_color_ior.rgb;
		specular_adds = (mat.extra_flags & 64u) != 0u;
		no_sky_mirror = (mat.extra_flags & 32u) != 0u;
		engine_sky = (mat.extra_flags & 128u) != 0u;
		burley = (mat.extra_flags & 256u) != 0u;

		VisbufBarycentrics bc = vgeo_compute_barycentrics(c0, c1, c2, pixel_ndc, resolve_frame.viewport_params.zw);
		if (!bc.valid) {
			valid_px = false;
		} else {
			world_pos = wp0 * bc.bary.x + wp1 * bc.bary.y + wp2 * bc.bary.z;

			mat3 m3 = transpose(mat3(placement.rows[0].xyz, placement.rows[1].xyz, placement.rows[2].xyz));
			float c0_sq = dot(m3[0], m3[0]);
			float c1_sq = dot(m3[1], m3[1]);
			float c2_sq = dot(m3[2], m3[2]);
			float m3_det = determinant(m3);
			bool non_uniform = (abs(c0_sq - c1_sq) + abs(c0_sq - c2_sq)) > (c0_sq * 1e-3);
			mat3 nrm_mat = (non_uniform && abs(m3_det) > 1e-12) ? transpose(inverse(m3)) : m3;
			float inv_scale = 1.0 / max(vgeo_get_scale(placement), 1e-4);
			vec3 ln0 = v0.normal;
			vec3 ln1 = v1.normal;
			vec3 ln2 = v2.normal;
			world_normal = normalize(nrm_mat * (ln0 * bc.bary.x + ln1 * bc.bary.y + ln2 * bc.bary.z));
			bool is_ortho = (abs(resolve_frame.view_proj[0][3]) + abs(resolve_frame.view_proj[1][3]) + abs(resolve_frame.view_proj[2][3])) < 1e-6;
			vec3 face_view = is_ortho
					? vec3(resolve_frame.view_matrix[0][2], resolve_frame.view_matrix[1][2], resolve_frame.view_matrix[2][2])
					: (resolve_frame.camera_pos_exposure.xyz - wp0);
			float face_dot = dot(cross(wp2 - wp0, wp1 - wp0), face_view);
			if (m3_det < 0.0) {
				face_dot = -face_dot;
			}
			bool seen_from_behind = double_sided && face_dot < 0.0;
			if (seen_from_behind) {
				world_normal = -world_normal;
			}
			geo_normal = world_normal;
			vec3 dnrm_dx = m3 * (ln0 * bc.dbary_dx.x + ln1 * bc.dbary_dx.y + ln2 * bc.dbary_dx.z);
			vec3 dnrm_dy = m3 * (ln0 * bc.dbary_dy.x + ln1 * bc.dbary_dy.y + ln2 * bc.dbary_dy.z);
			normal_var = clamp((dot(dnrm_dx, dnrm_dx) + dot(dnrm_dy, dnrm_dy)) * (inv_scale * inv_scale), 0.0, 1.0);

			vec2 uv0 = v0.uv;
			vec2 uv1 = v1.uv;
			vec2 uv2 = v2.uv;
			vec2 uv = uv0 * bc.bary.x + uv1 * bc.bary.y + uv2 * bc.bary.z;
			vec2 duv_dx = uv0 * bc.dbary_dx.x + uv1 * bc.dbary_dx.y + uv2 * bc.dbary_dx.z;
			vec2 duv_dy = uv0 * bc.dbary_dy.x + uv1 * bc.dbary_dy.y + uv2 * bc.dbary_dy.z;

			vec2 scaled_uv = uv * mat.uv_scale_offset.xy + mat.uv_scale_offset.zw;
			vec2 scaled_duv_dx = duv_dx * mat.uv_scale_offset.xy;
			vec2 scaled_duv_dy = duv_dy * mat.uv_scale_offset.xy;
			bool has_albedo_tex = (mat.flags & 1u) != 0u && mat.albedo_tex_index < uint(VGEO_MAX_TEXTURES);
			bool has_spec_tex = (mat.extra_flags & 1u) != 0u && mat.spec_tex_index < uint(VGEO_MAX_TEXTURES);
			bool has_orm_tex = (mat.flags & 4u) != 0u && mat.orm_tex_index < uint(VGEO_MAX_TEXTURES);
			bool has_normal_tex = (mat.flags & 2u) != 0u && mat.normal_tex_index < uint(VGEO_MAX_TEXTURES);
			vec3 albedo_tex = vec3(1.0);
			vec4 spec_col_tex = vec4(1.0);
			vec4 orm = vec4(1.0);
			vec2 normal_tex = vec2(0.5);
			if (has_albedo_tex) {
				albedo_tex = textureGrad(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_tex_index)], linear_repeat_sampler), scaled_uv, scaled_duv_dx, scaled_duv_dy).rgb;
			}
			if (has_normal_tex) {
				normal_tex = textureGrad(sampler2D(bindless_textures[nonuniformEXT(mat.normal_tex_index)], linear_repeat_sampler), scaled_uv, scaled_duv_dx, scaled_duv_dy).rg;
			}
			if (has_orm_tex) {
				orm = textureGrad(sampler2D(bindless_textures[nonuniformEXT(mat.orm_tex_index)], linear_repeat_sampler), scaled_uv, scaled_duv_dx, scaled_duv_dy);
			}
			if (has_spec_tex) {
				spec_col_tex = textureGrad(sampler2D(bindless_textures[nonuniformEXT(mat.spec_tex_index)], linear_repeat_sampler), scaled_uv, scaled_duv_dx, scaled_duv_dy);
			}
			ask_for_texture_size(mat.feedback_index, pixel, scaled_duv_dx, scaled_duv_dy);

			albedo = mat.base_color_factor.rgb * albedo_tex;
			float base_weight = unpackHalf2x16(mat.base_weight_range).x;
			if ((mat.extra_flags & 2048u) != 0u && mat.base_weight_tex_index < uint(VGEO_MAX_TEXTURES)) {
				vec2 weight_range = unpackHalf2x16(mat.base_weight_range);
				base_weight = mix(weight_range.x, weight_range.y, textureGrad(sampler2D(bindless_textures[nonuniformEXT(mat.base_weight_tex_index)], linear_repeat_sampler), scaled_uv, scaled_duv_dx, scaled_duv_dy).b);
				albedo *= base_weight;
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
			spec_color *= spec_col_tex.rgb;
			spec_ior = mix(mat.specular_ior_min, mat.specular_color_ior.w, spec_col_tex.a);
			compat_f0 = spec_ior < 0.0001;
			compat_diffuse = compat_f0 && !specular_adds;
			if (has_orm_tex) {
				float r_sample = orm.r;
				float m_sample = (mat.flags & 16u) != 0u ? 0.0 : orm.g;
				float ao_sample = (mat.flags & 16u) != 0u ? 1.0 : orm.b;
				float w_sample = ((mat.flags & 16u) != 0u) ? (((mat.extra_flags & 2u) != 0u) ? dot(spec_col_tex.rgb, vec3(0.2126, 0.7152, 0.0722)) : orm.g) : orm.a;
				if ((mat.flags & 64u) != 0u) {
					roughness = mix(mat.base_color_factor.a, mat.metallic_roughness_emissive.y, r_sample);
					metallic = mix(mat.metalness_min, mat.metallic_roughness_emissive.x, m_sample);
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

			if (has_normal_tex) {
				float sign_w = v0.tangent_sign;
				vec3 world_tan = m3 * (v0.tangent * bc.bary.x + v1.tangent * bc.bary.y + v2.tangent * bc.bary.z);
				world_tan -= world_normal * dot(world_normal, world_tan);
				if (dot(world_tan, world_tan) > 1e-10) {
					vec3 T = normalize(world_tan);
					vec3 B = cross(world_normal, T) * (((m3_det < 0.0) != seen_from_behind) ? -sign_w : sign_w);
					vec2 nm_xy = normal_tex * 2.0 - 1.0;
					if ((mat.flags & 8u) != 0u) {
						nm_xy.y = -nm_xy.y;
					}
					vec3 nm = vec3(nm_xy, sqrt(max(1.0 - dot(nm_xy, nm_xy), 0.0)));
					float normal_scale = unpackHalf2x16(mat.extra_flags).y;
					nm = normalize(normal_scale < 1.0 || engine_sky ? mix(vec3(0.0, 0.0, 1.0), nm, normal_scale) : vec3(nm.xy * normal_scale, nm.z));
					world_normal = normalize(T * nm.x + B * nm.y + world_normal * nm.z);
				}
			}

			if ((mat.extra_flags & 8u) != 0u) {
				glow = own_glow(mat, cref.batch_index, scaled_uv, scaled_duv_dx, scaled_duv_dy);
			}

			vec3 to_cam = resolve_frame.camera_pos_exposure.xyz - world_pos;
			float cam_dist_sq = dot(to_cam, to_cam);
			float inv_cam_dist = inversesqrt(max(cam_dist_sq, 1e-12));
			cam_dist = cam_dist_sq * inv_cam_dist;
			view_dir = to_cam * inv_cam_dist;
			own_light_begin(cref.batch_index, vec2(pixel) + 0.5, -to_cam, (wp1 - wp0) * bc.dbary_dx.y + (wp2 - wp0) * bc.dbary_dx.z, (wp1 - wp0) * bc.dbary_dy.y + (wp2 - wp0) * bc.dbary_dy.z);
			if (has_switch(OWN_LIGHT_WEATHER) && (mat.extra_flags & 4096u) != 0u) {
				OwnPlace at;
				at.position = world_pos;
				at.geo_normal = geo_normal;
				at.view = view_dir;
				at.position_dx = (wp1 - wp0) * bc.dbary_dx.y + (wp2 - wp0) * bc.dbary_dx.z;
				at.position_dy = (wp1 - wp0) * bc.dbary_dy.y + (wp2 - wp0) * bc.dbary_dy.z;
				float turned_scale = seen_from_behind ? -inv_scale : inv_scale;
				at.normal_dx = (dnrm_dx - geo_normal * dot(geo_normal, dnrm_dx)) * turned_scale;
				at.normal_dy = (dnrm_dy - geo_normal * dot(geo_normal, dnrm_dy)) * turned_scale;
				at.occlusion = ao;
				at.distance = cam_dist;
				at.allow_puddles = (mat.extra_flags & 8192u) == 0u;
				bool coated = (mat.extra_flags & 32768u) != 0u;
				at.bare_ior = coated ? unpackHalf2x16(mat.base_weight_range).y : spec_ior;
				at.coat = coated ? unpackHalf2x16(mat.base_weight_tex_index) : vec2(0.0, 1.6);
				OwnSurface own = OwnSurface(albedo / max(base_weight, 1e-4), world_normal, roughness, metallic, spec_weight, spec_ior, spec_color, 1.0);
				own_weather(own, at);
				albedo = own.albedo * base_weight;
				world_normal = own.normal;
				roughness = own.roughness;
				metallic = own.metallic;
				spec_weight = own.specular_weight;
				spec_ior = own.specular_ior;
				spec_color = own.specular_color;
				edge_share = own.edge_share;
				compat_f0 = spec_ior < 0.0001;
			}
			if (has_switch(OWN_LIGHT_DECALS)) {
				own_decals(geo_normal, albedo, world_normal, roughness, metallic, ao);
			}
			s_nrm[ly][lx] = vec4(world_normal, float(cref.placement_index + 1u));
		}
	}

	memoryBarrierShared();
	barrier();

	if (!valid_px || covered) {
		return;
	}

	float self_id = float(cref.placement_index + 1u);
	vec4 nx = s_nrm[ly][lx ^ 1u];
	vec4 ny = s_nrm[ly ^ 1u][lx];
	float pixel_var = 0.0;
	if (nx.w == self_id) {
		vec3 dnx = nx.xyz - world_normal;
		pixel_var += dot(dnx, dnx);
	}
	if (ny.w == self_id) {
		vec3 dny = ny.xyz - world_normal;
		pixel_var += dot(dny, dny);
	}
	if (nx.w != self_id || ny.w != self_id) {
		pixel_var = max(pixel_var, normal_var);
	}

	ShadedSurface surface;
	surface.albedo = clamp(albedo, vec3(0.0), vec3(1.0));
	surface.normal = world_normal;
	surface.geo_normal = geo_normal;
	surface.position = world_pos;
	surface.view = view_dir;
	surface.roughness = clamp(roughness, 0.0, 1.0);
	surface.filtered_roughness = sqrt(min(1.0, surface.roughness * surface.roughness + min(2.0 * resolve_frame.surface_params.x * pixel_var, resolve_frame.surface_params.y)));
	surface.metallic = clamp(metallic, 0.0, 1.0);
	surface.occlusion = ao;
	surface.specular_weight = spec_weight;
	surface.specular_color = spec_color;
	surface.specular_ior = spec_ior;
	surface.compat_f0 = compat_f0;
	surface.compat_diffuse = compat_diffuse;
	surface.edge_share = edge_share;
	surface.specular_adds = specular_adds;
	surface.no_sky_mirror = no_sky_mirror;
	surface.engine_sky = engine_sky;
	surface.burley = burley;
	uint debug_view = (has_switch(256u) ? 1u : 0u) | (has_switch(512u) ? 2u : 0u);
	if (debug_view != 0u) {
		surface.albedo = debug_view_color(debug_view, cref, m, tri_id);
		surface.normal = geo_normal;
		surface.roughness = 1.0;
		surface.filtered_roughness = 1.0;
		surface.metallic = 0.0;
		surface.occlusion = 1.0;
		surface.specular_weight = 0.0;
		own_decal_coverage = 0.0;
	}
	roughness = surface.filtered_roughness;
	metallic = surface.metallic;
	if (has_switch(OWN_LIGHT_NORMALS_ONLY)) {
		if (own_is_visible(pixel, resolve_frame.view_proj * vec4(world_pos, 1.0))) {
			imageStore(out_normal_roughness, pixel, vec4(normalize(mat3(resolve_frame.view_matrix) * world_normal) * 0.5 + 0.5, roughness * (127.0 / 255.0)));
		}
		return;
	}
	if (has_switch(OWN_LIGHT_OCCLUSION)) {
		surface.occlusion = min(surface.occlusion, own_occlusion(vec2(pixel) + 0.5));
	}
	vec3 shaded = shade_pbr_surface(surface, vec2(pixel) + 0.5);
	vec3 emitted = own_decal_emission;
	vec4 haze = vec4(0.0, 0.0, 0.0, 1.0);
	if (debug_view == 0u) {
		emitted += glow.rgb;
		haze = scene_haze((vec2(pixel) + 0.5) * resolve_frame.viewport_params.zw, world_pos, -view_dir, cam_dist);
	}
	shaded += emitted;
	if (has_switch(OWN_LIGHT_BOUNCE_SOURCE)) {
		imageStore(out_bounce_source, pixel, vec4(own_bounce_source + emitted * (engine_sky ? 1.0 : glow.a), -own_vertex.z));
	}
	if (has_switch(OWN_LIGHT_MIRROR_SOURCE)) {
		imageStore(out_mirror_source, pixel, vec4(shaded + own_hidden_mirror, -own_vertex.z));
	}
	shaded = shaded * haze.a + haze.rgb;
	const bool gives_mirror = has_switch(OWN_LIGHT_MIRROR_INPUTS);
	const bool in_front = !gives_mirror || own_is_visible(pixel, resolve_frame.view_proj * vec4(world_pos, 1.0));
	if (gives_mirror && in_front && own_mirror_strength > 0.0) {
		imageStore(out_added_mirror, pixel, vec4(own_added_mirror * (resolve_frame.camera_pos_exposure.w * haze.a), 0.0));
		imageStore(out_mirror_weight, pixel, vec4(sqrt(clamp(own_mirror_weight * haze.a, vec3(0.0), vec3(1.0))), max(own_mirror_strength, 1.0 / 255.0)));
	}
	imageStore(out_color, pixel, vec4(shaded, has_switch(16u) ? 0.0 : 1.0));

	if (has_switch(1u) && in_front) {
		vec3 view_nrm = normalize(mat3(resolve_frame.view_matrix) * world_normal);
		imageStore(out_normal_roughness, pixel, vec4(view_nrm * 0.5 + 0.5, roughness * (127.0 / 255.0)));
	}
	if (has_switch(2u)) {
		vec4 prev_clip = resolve_frame.prev_view_proj * vec4(world_pos, 1.0);
		vec2 prev_ndc = prev_clip.xy / max(prev_clip.w, 1e-6);
		vec2 curr_ndc = pixel_ndc - resolve_frame.cloud_shadow_params.zw;
		vec2 velocity = (prev_ndc - curr_ndc) * 0.5;
		imageStore(out_velocity, pixel, vec4(velocity, 0.0, 0.0));
	}
	if (has_switch(4u)) {
		imageStore(out_albedo, pixel, vec4(clamp(albedo, vec3(0.0), vec3(1.0)), metallic));
	}
}
