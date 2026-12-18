#[mesh]

#version 460
#extension GL_EXT_mesh_shader : require

#VERSION_DEFINES

#include "meshlet_common_inc.glsl"

layout(local_size_x = VGEO_MESH_GROUP_SIZE, local_size_y = 1, local_size_z = 1) in;
layout(triangles, max_vertices = VGEO_MAX_MESHLET_VERTICES, max_primitives = VGEO_MAX_MESHLET_TRIANGLES) out;

layout(set = 0, binding = 2, std430) readonly buffer MeshletsBuffer {
	MeshletDesc meshlets[];
};

layout(set = 0, binding = 3, std430) readonly buffer InstancesBuffer {
	MeshletInstanceDesc instances[];
};

layout(set = 0, binding = 5, std430) readonly buffer ResidentVertexBuffer {
	ResidentVertex vertices[];
};

layout(set = 0, binding = 6, std430) readonly buffer ResidentIndexBuffer {
	uint packed_indices[];
};

taskPayloadSharedEXT MeshletTaskPayload payload;

layout(location = 0) out vec3 out_world_normal[];
layout(location = 1) out vec2 out_uv[];
layout(location = 2) flat out uint out_meshlet_id[];

uvec3 unpack_meshlet_triangle(uint p_base_byte_offset, uint p_tri_index) {
	uint byte_pos = p_base_byte_offset + p_tri_index * 3u;
	uint word0 = packed_indices[byte_pos >> 2u];
	uint shift0 = (byte_pos & 3u) * 8u;
	uint i0 = (word0 >> shift0) & 0xffu;

	uint byte1 = byte_pos + 1u;
	uint word1 = packed_indices[byte1 >> 2u];
	uint i1 = (word1 >> ((byte1 & 3u) * 8u)) & 0xffu;

	uint byte2 = byte_pos + 2u;
	uint word2 = packed_indices[byte2 >> 2u];
	uint i2 = (word2 >> ((byte2 & 3u) * 8u)) & 0xffu;

	return uvec3(i0, i1, i2);
}

void main() {
	uint meshlet_idx = payload.meshlet_indices[gl_WorkGroupID.x];
	MeshletDesc m = meshlets[meshlet_idx];
	MeshletInstanceDesc inst = instances[payload.instance_index];

	uint vert_count = min(m.vertex_count, VGEO_MAX_MESHLET_VERTICES);
	uint tri_count = min(m.triangle_count, VGEO_MAX_MESHLET_TRIANGLES);
	SetMeshOutputsEXT(vert_count, tri_count);

	mat3 normal_mat = mat3(inst.model_matrix);

	for (uint v = gl_LocalInvocationID.x; v < vert_count; v += VGEO_MESH_GROUP_SIZE) {
		ResidentVertex rv = vertices[m.vertex_offset + v];
		vec4 world_pos = inst.model_matrix * vec4(rv.position_u.xyz, 1.0);
		gl_MeshVerticesEXT[v].gl_Position = vgeo_frame.view_proj * world_pos;
		out_world_normal[v] = normalize(normal_mat * rv.normal_v.xyz);
		out_uv[v] = vec2(rv.position_u.w, rv.normal_v.w);
		out_meshlet_id[v] = meshlet_idx;
	}

	for (uint p = gl_LocalInvocationID.x; p < tri_count; p += VGEO_MESH_GROUP_SIZE) {
		gl_PrimitiveTriangleIndicesEXT[p] = unpack_meshlet_triangle(m.triangle_offset, p);
	}
}

#[fragment]

#version 460

#VERSION_DEFINES

#include "meshlet_common_inc.glsl"

layout(location = 0) in vec3 in_world_normal;
layout(location = 1) in vec2 in_uv;
layout(location = 2) flat in uint in_meshlet_id;

layout(location = 0) out vec4 frag_color;

vec3 hash_meshlet_color(uint p_id) {
	uint h = p_id * 747796405u + 2891336453u;
	h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
	h = (h >> 22u) ^ h;
	return vec3(float(h & 0xffu), float((h >> 8u) & 0xffu), float((h >> 16u) & 0xffu)) / 255.0;
}

void main() {
	vec3 n = normalize(in_world_normal);
	float ndotl = max(dot(n, normalize(vec3(0.4, 0.8, 0.3))), 0.15);
	vec3 base_color = ((vgeo_frame.flags & VGEO_FLAG_DEBUG_MESHLETS) != 0u) ? hash_meshlet_color(in_meshlet_id) : (n * 0.5 + 0.5);
	frag_color = vec4(base_color * ndotl, 1.0);
}
