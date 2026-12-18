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

layout(push_constant, std430) uniform Params {
	mat4 view_proj;
} params;

layout(location = 0) flat out uint v_vis_payload;

uint read_tri_index(uint p_byte_offset) {
	uint word = packed_triangles.packed_bytes[p_byte_offset >> 2u];
	return (word >> ((p_byte_offset & 3u) * 8u)) & 0xFFu;
}

void main() {
	uint slot = uint(gl_InstanceIndex);
	uint tri_id = uint(gl_VertexIndex) / 3u;
	uint corner = uint(gl_VertexIndex) % 3u;

	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = meshlet_descs.meshlets[cref.meshlet_index];
	MeshletInstanceDesc inst = instance_descs.instances[cref.instance_index];

	uint local_vtx = read_tri_index(m.triangle_offset + tri_id * 3u + corner);
	ResidentVertex rv = resident_vertices.vertices[m.vertex_offset + local_vtx];

	vec4 world_pos = inst.model_matrix * vec4(rv.position_u.xyz, 1.0);
	gl_Position = params.view_proj * world_pos;
	v_vis_payload = vgeo_pack_payload32(cref.visible_cluster_id, tri_id);
}

#[fragment]

#version 450

#VERSION_DEFINES

#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_int64 : require
#endif

#include "vgeo_visbuf_inc.glsl"

layout(location = 0) flat in uint v_vis_payload;

#ifdef USE_INT64_ATOMIC
layout(r64ui, set = 0, binding = 5) uniform u64image2D visbuf_u64;
#else
layout(r32ui, set = 0, binding = 5) uniform uimage2D visbuf_depth_u32;
layout(r32ui, set = 0, binding = 6) uniform uimage2D visbuf_payload_u32;
#endif

void main() {
	ivec2 pixel = ivec2(gl_FragCoord.xy);
	float depth = clamp(gl_FragCoord.z, 0.0, 1.0);
	if (depth <= 0.0) {
		return;
	}

#ifdef USE_INT64_ATOMIC
	uint64_t packed = (uint64_t(floatBitsToUint(depth)) << 32ul) | uint64_t(v_vis_payload);
	imageAtomicMax(visbuf_u64, pixel, packed);
#else
	uint depth_bits = floatBitsToUint(depth);
	uint prev_depth = imageAtomicMax(visbuf_depth_u32, pixel, depth_bits);
	if (depth_bits > prev_depth) {
		memoryBarrierImage();
		if (imageLoad(visbuf_depth_u32, pixel).r == depth_bits) {
			imageStore(visbuf_payload_u32, pixel, uvec4(v_vis_payload, 0u, 0u, 0u));
		}
	}
#endif
}
