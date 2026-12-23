#[vertex]

#version 450

#VERSION_DEFINES

#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#endif

#include "vgeo_visbuf_inc.glsl"

layout(set = 0, binding = 0, std430) readonly buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 1, std430) readonly buffer MeshletDescBuffer {
	MeshletDesc meshlets[];
} meshlet_descs;

layout(set = 0, binding = 2, std430) readonly buffer InstanceDescBuffer {
	MeshletInstanceDesc instances[];
} instance_descs;

layout(set = 0, binding = 3, std430) readonly buffer ResidentVertexBuffer {
	ResidentVertex vertices[];
} resident_vertices;

layout(set = 0, binding = 4, std430) readonly buffer PackedTrianglesBuffer {
	uint packed_bytes[];
} packed_triangles;

layout(set = 0, binding = 7, std430) readonly buffer MaterialTableBuffer {
	VisbufMaterialDesc materials[];
} material_table;

layout(push_constant, std430) uniform Params {
	mat4 view_proj;
	vec4 camera_pos;
} params;

layout(location = 0) flat out uint v_vis_payload;
#ifndef USE_HW_ROP_OPAQUE
layout(location = 1) flat out float v_fade_alpha;
layout(location = 2) flat out uint v_mat_id;
layout(location = 3) flat out uint v_alpha_clip;
layout(location = 4) out vec2 v_uv;
#endif

uint read_tri_index(uint p_byte_offset) {
	uint word = packed_triangles.packed_bytes[p_byte_offset >> 2u];
	return (word >> ((p_byte_offset & 3u) * 8u)) & 0xFFu;
}

void main() {
	uint slot = uint(gl_InstanceIndex);
	uint raw_tri = uint(gl_VertexIndex) / 3u;
	uint corner = uint(gl_VertexIndex) % 3u;

	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = meshlet_descs.meshlets[cref.meshlet_index];
	MeshletInstanceDesc inst = instance_descs.instances[cref.instance_index];
	bool back_copy = raw_tri >= m.triangle_count;
	uint tri_id = back_copy ? (raw_tri - m.triangle_count) : raw_tri;
	bool flip_winding = back_copy != (determinant(mat3(inst.model_matrix)) < 0.0);
	if (flip_winding && corner > 0u) {
		corner = 3u - corner;
	}

	uint local_vtx = read_tri_index(m.triangle_offset + tri_id * 3u + corner);
	ResidentVertex rv = resident_vertices.vertices[m.vertex_offset + local_vtx];

	vec4 world_pos = inst.model_matrix * vec4(rv.px, rv.py, rv.pz, 1.0);
	uint hw_flags = uint(inst.scale_and_flags.w + 0.5);
	if ((hw_flags & 2u) != 0u && cref.material_id != 0xFFFFFFFFu) {
		float depth_off = float(material_table.materials[cref.material_id].flags >> 24u) * 0.0001;
		world_pos.xyz = mix(world_pos.xyz, params.camera_pos.xyz, depth_off);
	}
	gl_Position = params.view_proj * world_pos;
	v_vis_payload = vgeo_pack_payload32(cref.visible_cluster_id, tri_id);
#ifndef USE_HW_ROP_OPAQUE
	v_fade_alpha = inst.scale_and_flags.z;
	v_mat_id = cref.material_id;
	v_alpha_clip = hw_flags & 1u;
	v_uv = vec2(rv.u, rv.v);
#endif
}

#[fragment]

#version 450

#VERSION_DEFINES

#ifdef USE_HW_ROP_OPAQUE
layout(early_fragment_tests) in;

layout(location = 0) flat in uint v_vis_payload;
layout(location = 0) out uint out_payload;

void main() {
	out_payload = v_vis_payload + 1u;
}
#else
#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_int64 : require
#endif
#extension GL_EXT_nonuniform_qualifier : require

#include "vgeo_visbuf_inc.glsl"

layout(location = 0) flat in uint v_vis_payload;
layout(location = 1) flat in float v_fade_alpha;
layout(location = 2) flat in uint v_mat_id;
layout(location = 3) flat in uint v_alpha_clip;
layout(location = 4) in vec2 v_uv;

#ifdef USE_HW_ROP
layout(location = 0) out uint out_payload;
#elif defined(USE_INT64_ATOMIC)
layout(r64ui, set = 0, binding = 5) uniform u64image2D visbuf_u64;
#else
layout(r32ui, set = 0, binding = 5) uniform uimage2D visbuf_depth_u32;
layout(r32ui, set = 0, binding = 6) uniform uimage2D visbuf_payload_u32;
#endif

layout(set = 0, binding = 7, std430) readonly buffer MaterialTableBuffer {
	VisbufMaterialDesc materials[];
} material_table;

layout(set = 1, binding = 0) uniform sampler linear_repeat_sampler;
layout(set = 1, binding = 1) uniform texture2D bindless_textures[8192];

void main() {
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	if (v_fade_alpha < 0.999) {
		const float bayer[16] = float[16](
				0.0 / 16.0, 8.0 / 16.0, 2.0 / 16.0, 10.0 / 16.0,
				12.0 / 16.0, 4.0 / 16.0, 14.0 / 16.0, 6.0 / 16.0,
				3.0 / 16.0, 11.0 / 16.0, 1.0 / 16.0, 9.0 / 16.0,
				15.0 / 16.0, 7.0 / 16.0, 13.0 / 16.0, 5.0 / 16.0);
		if (bayer[((pixel.y & 3) << 2) | (pixel.x & 3)] >= v_fade_alpha) {
			discard;
		}
	}
	if (v_alpha_clip != 0u) {
		VisbufMaterialDesc mat = material_table.materials[v_mat_id];
		float a = float((mat.flags >> 16u) & 0xFFu) * (1.0 / 255.0);
		if ((mat.flags & 1u) != 0u && mat.albedo_tex_index < 8192u) {
			vec2 suv = v_uv * mat.uv_scale_offset.xy + mat.uv_scale_offset.zw;
			if ((mat.extra_flags & 16u) != 0u) {
				vec2 tex_size = vec2(textureSize(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_tex_index)], linear_repeat_sampler), 0));
				vec2 suv_dx = dFdx(suv) * tex_size;
				vec2 suv_dy = dFdy(suv) * tex_size;
				float alpha_lod = 0.5 * log2(max(max(dot(suv_dx, suv_dx), dot(suv_dy, suv_dy)), 1e-8));
				a *= textureLod(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_tex_index)], linear_repeat_sampler), suv, alpha_lod).a;
			} else {
				a *= texture(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_tex_index)], linear_repeat_sampler), suv).a;
			}
		}
		float thresh = float((mat.flags >> 8u) & 0xFFu) * (1.0 / 255.0);
		if (a < thresh) {
			discard;
		}
	}
#ifdef USE_HW_ROP
	out_payload = v_vis_payload + 1u;
#elif defined(USE_INT64_ATOMIC)
	float depth = clamp(gl_FragCoord.z, 0.0, 1.0);
	if (depth <= 0.0) {
		return;
	}
	uint64_t packed = (uint64_t(floatBitsToUint(depth)) << 32ul) | uint64_t(v_vis_payload);
	imageAtomicMax(visbuf_u64, pixel, packed);
#endif
}
#endif
