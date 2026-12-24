#[vertex]

#version 450

#VERSION_DEFINES

#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#endif

#include "vgeo_visbuf_inc.glsl"

#ifdef USE_INT64_ATOMIC
#include "vgeo_subpixel_inc.glsl"

layout(push_constant, std430) uniform Params {
	vec2 half_viewport;
	uint first_list;
	uint pad0;
} params;
#endif

layout(set = 0, binding = 0, std430) readonly buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 1, std430) readonly buffer MeshletDescBuffer {
	MeshletDesc meshlets[];
} meshlet_descs;

layout(set = 0, binding = 2, std430) readonly buffer PlacementsBuffer {
	VisbufPlacement items[];
} placements;

layout(set = 0, binding = 3, std430) readonly buffer ResidentVertexBuffer {
	PackedVertex vertices[];
} resident_vertices;

layout(set = 0, binding = 4, std430) readonly buffer PackedTrianglesBuffer {
	uint packed_bytes[];
} packed_triangles;

layout(set = 0, binding = 7, std430) readonly buffer MaterialTableBuffer {
	VisbufMaterialDesc materials[];
} material_table;

layout(set = 0, binding = 8, std140) uniform ClusterViewUBO {
	VisbufView data;
} cluster_view;

layout(set = 0, binding = 9, std430) readonly buffer DrawSlotsBuffer {
	uint items[];
} draw_slots;

layout(location = 0) flat out uint v_vis_payload;
#ifndef USE_HW_ROP_OPAQUE
layout(location = 1) flat out float v_fade_alpha;
layout(location = 2) flat out uint v_mat_id;
layout(location = 3) flat out uint v_alpha_clip;
layout(location = 4) out vec3 v_uv_alpha;
#endif

uint read_tri_index(uint p_byte_offset) {
	uint word = packed_triangles.packed_bytes[p_byte_offset >> 2u];
	return (word >> ((p_byte_offset & 3u) * 8u)) & 0xFFu;
}

void main() {
	uint slot = draw_slots.items[gl_InstanceIndex];
	uint tri_id = uint(gl_VertexIndex) / 3u;
	uint corner = uint(gl_VertexIndex) % 3u;

	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = meshlet_descs.meshlets[cref.meshlet_index];
	VisbufPlacement placement = placements.items[cref.placement_index];
	if (tri_id >= m.triangle_count) {
		gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
		v_vis_payload = 0u;
#ifndef USE_HW_ROP_OPAQUE
		v_fade_alpha = 0.0;
		v_mat_id = 0u;
		v_alpha_clip = 0u;
		v_uv_alpha = vec3(0.0);
#endif
		return;
	}
	if (vgeo_is_mirrored(placement) && corner > 0u) {
		corner = 3u - corner;
	}

	uint local_vtx = read_tri_index(m.triangle_offset + tri_id * 3u + corner);
	PackedVertex packed_vertex = resident_vertices.vertices[m.vertex_offset + local_vtx];

	float pull = 1.0;
	if ((cref.draw_flags & VGEO_DRAW_DEPTH_OFFSET) != 0u && cref.material_id != 0xFFFFFFFFu) {
		pull -= float(material_table.materials[cref.material_id].flags >> 24u) * 0.0001;
	}
	gl_Position = vgeo_project_vertex(placement, cluster_view.data, vgeo_unpack_position(packed_vertex, m), pull);
	gl_Position.z += gl_Position.z * float(cref.material_id & VGEO_DEPTH_RANK_MASK) * cluster_view.data.camera_low.w;
#ifdef USE_INT64_ATOMIC
	gl_Position = vgeo_snap_clip(gl_Position, params.half_viewport);
#endif
	v_vis_payload = vgeo_pack_payload32(slot, tri_id);
#ifndef USE_HW_ROP_OPAQUE
	v_fade_alpha = vgeo_get_fade(cref.draw_flags);
	v_mat_id = cref.material_id;
	v_alpha_clip = cref.draw_flags & VGEO_DRAW_ALPHA_CLIP;
	v_uv_alpha = vec3(vgeo_unpack_uv(packed_vertex, m), vgeo_get_vertex_alpha(packed_vertex.color_rgba8));
#endif
}

#[fragment]

#version 450

#VERSION_DEFINES

#include "vgeo_hw_vis_frag_inc.glsl"
