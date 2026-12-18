#[compute]

#version 450

#VERSION_DEFINES

#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_atomic_int64 : require
#endif

#include "vgeo_visbuf_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifdef USE_INT64_ATOMIC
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
	vec4 camera_pos_exposure;
	vec4 sun_dir_intensity;
	vec4 sun_color_ambient;
	vec4 viewport_params;
} resolve_frame;

layout(rgba16f, set = 0, binding = 10) uniform writeonly image2D out_color;
layout(rgba8, set = 0, binding = 11) uniform writeonly image2D out_normal_roughness;
layout(rg16f, set = 0, binding = 12) uniform writeonly image2D out_velocity;
layout(rgba8, set = 0, binding = 13) uniform writeonly image2D out_albedo;

layout(push_constant, std430) uniform Params {
	uint material_bucket;
	uint max_tiles_per_bucket;
	uint visible_cluster_count;
	uint material_count;
} params;

uint read_tri_index(uint p_byte_offset) {
	uint word = packed_triangles.packed_bytes[p_byte_offset >> 2u];
	return (word >> ((p_byte_offset & 3u) * 8u)) & 0xFFu;
}

bool fetch_vis_payload(ivec2 p_pixel, out uint r_payload) {
#ifdef USE_INT64_ATOMIC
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

vec3 shade_pbr_surface(vec3 p_albedo, vec3 p_world_normal, vec3 p_world_pos, float p_roughness, float p_metallic) {
	vec3 n = normalize(p_world_normal);
	vec3 l = normalize(resolve_frame.sun_dir_intensity.xyz);
	vec3 v = normalize(resolve_frame.camera_pos_exposure.xyz - p_world_pos);
	vec3 h = normalize(l + v);

	float ndl = max(dot(n, l), 0.0);
	float ndh = max(dot(n, h), 0.0);
	float ndv = max(dot(n, v), 0.001);

	float alpha = max(p_roughness * p_roughness, 0.04);
	float spec_pow = max(2.0 / (alpha * alpha) - 2.0, 1.0);
	float spec = pow(ndh, spec_pow) * (spec_pow + 2.0) * 0.125;

	vec3 f0 = mix(vec3(0.04), p_albedo, p_metallic);
	vec3 fresnel = f0 + (1.0 - f0) * pow(1.0 - max(dot(h, v), 0.0), 5.0);
	vec3 diffuse = (1.0 - p_metallic) * p_albedo * (1.0 / 3.14159265);

	vec3 direct = (diffuse + fresnel * spec / max(4.0 * ndv, 0.05)) * resolve_frame.sun_color_ambient.rgb * (ndl * resolve_frame.sun_dir_intensity.w);
	vec3 ambient = p_albedo * resolve_frame.sun_color_ambient.a * (0.5 + 0.5 * n.y);
	return (direct + ambient) * resolve_frame.camera_pos_exposure.w;
}

void main() {
	uint tile_slot = params.material_bucket * params.max_tiles_per_bucket + gl_WorkGroupID.x;
	uint packed_tile = material_tile_list.packed_tiles[tile_slot];
	uvec2 tile_coord = uvec2(packed_tile & 0xFFFFu, packed_tile >> 16u);
	ivec2 pixel = ivec2(tile_coord * VGEO_VISBUF_TILE_SIZE + gl_LocalInvocationID.xy);

	ivec2 vp_size = ivec2(resolve_frame.viewport_params.xy);
	if (any(greaterThanEqual(pixel, vp_size))) {
		return;
	}

	uint payload = 0u;
	if (!fetch_vis_payload(pixel, payload)) {
		return;
	}

	uint cluster_slot = vgeo_unpack_cluster_id(payload);
	uint tri_id = vgeo_unpack_tri_id(payload);
	if (cluster_slot >= params.visible_cluster_count) {
		return;
	}

	VisbufClusterRef cref = visible_clusters.clusters[cluster_slot];
	MeshletDesc m = meshlet_descs.meshlets[cref.meshlet_index];
	if ((m.material_id & 63u) != params.material_bucket || tri_id >= m.triangle_count) {
		return;
	}

	MeshletInstanceDesc inst = instance_descs.instances[cref.instance_index];
	uint base = m.triangle_offset + tri_id * 3u;
	ResidentVertex v0 = resident_vertices.vertices[m.vertex_offset + read_tri_index(base + 0u)];
	ResidentVertex v1 = resident_vertices.vertices[m.vertex_offset + read_tri_index(base + 1u)];
	ResidentVertex v2 = resident_vertices.vertices[m.vertex_offset + read_tri_index(base + 2u)];

	vec3 wp0 = (inst.model_matrix * vec4(v0.position_u.xyz, 1.0)).xyz;
	vec3 wp1 = (inst.model_matrix * vec4(v1.position_u.xyz, 1.0)).xyz;
	vec3 wp2 = (inst.model_matrix * vec4(v2.position_u.xyz, 1.0)).xyz;

	vec4 c0 = resolve_frame.view_proj * vec4(wp0, 1.0);
	vec4 c1 = resolve_frame.view_proj * vec4(wp1, 1.0);
	vec4 c2 = resolve_frame.view_proj * vec4(wp2, 1.0);

	vec2 pixel_ndc = ((vec2(pixel) + 0.5) * resolve_frame.viewport_params.zw) * 2.0 - 1.0;
	VisbufBarycentrics bc = vgeo_compute_barycentrics(c0, c1, c2, pixel_ndc, resolve_frame.viewport_params.zw);
	if (!bc.valid) {
		return;
	}

	vec3 world_pos = wp0 * bc.bary.x + wp1 * bc.bary.y + wp2 * bc.bary.z;
	vec3 dpos_dx = wp0 * bc.dbary_dx.x + wp1 * bc.dbary_dx.y + wp2 * bc.dbary_dx.z;
	vec3 dpos_dy = wp0 * bc.dbary_dy.x + wp1 * bc.dbary_dy.y + wp2 * bc.dbary_dy.z;

	mat3 nrm_mat = mat3(inst.model_matrix);
	vec3 wn0 = normalize(nrm_mat * v0.normal_v.xyz);
	vec3 wn1 = normalize(nrm_mat * v1.normal_v.xyz);
	vec3 wn2 = normalize(nrm_mat * v2.normal_v.xyz);
	vec3 world_normal = normalize(wn0 * bc.bary.x + wn1 * bc.bary.y + wn2 * bc.bary.z);
	vec3 dnrm_dx = wn0 * bc.dbary_dx.x + wn1 * bc.dbary_dx.y + wn2 * bc.dbary_dx.z;
	vec3 dnrm_dy = wn0 * bc.dbary_dy.x + wn1 * bc.dbary_dy.y + wn2 * bc.dbary_dy.z;

	vec2 uv0 = vec2(v0.position_u.w, v0.normal_v.w);
	vec2 uv1 = vec2(v1.position_u.w, v1.normal_v.w);
	vec2 uv2 = vec2(v2.position_u.w, v2.normal_v.w);
	vec2 uv = uv0 * bc.bary.x + uv1 * bc.bary.y + uv2 * bc.bary.z;
	vec2 duv_dx = uv0 * bc.dbary_dx.x + uv1 * bc.dbary_dx.y + uv2 * bc.dbary_dx.z;
	vec2 duv_dy = uv0 * bc.dbary_dy.x + uv1 * bc.dbary_dy.y + uv2 * bc.dbary_dy.z;

	uint mat_idx = min(m.material_id, max(params.material_count, 1u) - 1u);
	VisbufMaterialDesc mat = material_table.materials[mat_idx];
	vec2 scaled_uv = uv * mat.uv_scale_offset.xy + mat.uv_scale_offset.zw;
	vec2 scaled_duv_dx = duv_dx * mat.uv_scale_offset.xy;
	vec2 scaled_duv_dy = duv_dy * mat.uv_scale_offset.xy;

	float normal_var = clamp(dot(dnrm_dx, dnrm_dx) + dot(dnrm_dy, dnrm_dy), 0.0, 1.0);
	float uv_footprint = max(length(scaled_duv_dx), length(scaled_duv_dy));
	float roughness = clamp(sqrt(mat.metallic_roughness_emissive.y * mat.metallic_roughness_emissive.y + normal_var * 0.25), 0.04, 1.0);
	float metallic = clamp(mat.metallic_roughness_emissive.x, 0.0, 1.0);

	float detail_fade = clamp(1.0 - uv_footprint * 4.0, 0.0, 1.0);
	float micro_var = 1.0 + detail_fade * 0.02 * sin(scaled_uv.x * 6.2831853) * sin(scaled_uv.y * 6.2831853);
	vec3 albedo = clamp(mat.base_color_factor.rgb * micro_var, vec3(0.0), vec3(1.0));
	vec3 shaded = shade_pbr_surface(albedo, world_normal, world_pos, roughness, metallic);

	vec4 prev_clip = resolve_frame.prev_view_proj * vec4(world_pos, 1.0);
	vec2 prev_ndc = prev_clip.xy / max(prev_clip.w, 1e-6);
	vec2 velocity = (pixel_ndc - prev_ndc) * 0.5;
	float geom_area = length(cross(dpos_dx, dpos_dy));
	vec3 final_color = shaded + vec3(0.0) * geom_area;

	vec2 oct_nrm = vgeo_oct_encode_normal(world_normal);
	imageStore(out_color, pixel, vec4(final_color, 1.0));
	imageStore(out_normal_roughness, pixel, vec4(oct_nrm, roughness, 1.0));
	imageStore(out_velocity, pixel, vec4(velocity, 0.0, 0.0));
	imageStore(out_albedo, pixel, vec4(albedo, metallic));
}
