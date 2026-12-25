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
	StoredMeshlet meshlets[];
} meshlet_descs;

layout(set = 0, binding = 2, std430) readonly buffer PlacementsBuffer {
	VisbufPlacement items[];
} placements;

layout(set = 0, binding = 3, std430) readonly buffer ResidentVertexBuffer {
	StoredVertex vertices[];
} resident_vertices;

layout(set = 0, binding = 4, std430) readonly buffer PackedTrianglesBuffer {
	uint packed_bytes[];
} packed_triangles;

layout(set = 0, binding = 7, std430) readonly buffer MaterialTableBuffer {
	VisbufMaterialDesc materials[];
} material_table;

layout(set = 0, binding = 8, std140) uniform ClusterViewUBO {
	VisbufView data;
	uint cut_bits;
} cluster_view;

layout(set = 0, binding = 9, std430) readonly buffer DrawSlotsBuffer {
	uint items[];
} draw_slots;

layout(location = 0) flat out uint v_vis_payload;
#ifndef USE_HW_ROP_OPAQUE
#ifdef PACK_CUT_OUT
layout(location = 1) flat out uint v_cut_out;
layout(location = 2) out vec3 v_uv_alpha;
#else
layout(location = 1) flat out float v_fade_alpha;
layout(location = 2) flat out uint v_mat_id;
layout(location = 3) flat out uint v_alpha_clip;
layout(location = 4) out vec3 v_uv_alpha;
#endif
#endif

void main() {
	uint slot = draw_slots.items[gl_InstanceIndex];
	uint tri_id = uint(gl_VertexIndex) / 3u;
	uint corner = uint(gl_VertexIndex) % 3u;

	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = vgeo_load_meshlet(meshlet_descs.meshlets[cref.meshlet_index]);
	VisbufPlacement placement = placements.items[cref.placement_index];
	if (tri_id >= m.triangle_count) {
		gl_Position = vec4(-2.0, -2.0, 0.0, 1.0);
		v_vis_payload = 0u;
#ifndef USE_HW_ROP_OPAQUE
#ifdef PACK_CUT_OUT
		v_cut_out = 0u;
#else
		v_fade_alpha = 0.0;
		v_mat_id = 0u;
		v_alpha_clip = 0u;
#endif
		v_uv_alpha = vec3(0.0);
#endif
		return;
	}
	if (vgeo_is_mirrored(placement) && corner > 0u) {
		corner = 3u - corner;
	}

	uint local_vtx = vgeo_load_corner(packed_triangles.packed_bytes, m, tri_id, corner);
	uint vertex_place = vgeo_find_vertex(packed_triangles.packed_bytes, m, local_vtx);
	PackedVertex packed_vertex = vgeo_load_vertex(resident_vertices.vertices, vertex_place, m);

	float pull = 1.0;
	if ((cref.draw_flags & VGEO_DRAW_DEPTH_OFFSET) != 0u && cref.material_id != 0xFFFFFFFFu) {
		pull = vgeo_get_pull(material_table.materials[cref.material_id].flags >> 24u);
	}
	precise vec4 clip = vgeo_project_vertex(placement, cluster_view.data, vgeo_unpack_position(packed_vertex, m), pull);
	precise float clip_z = clip.z * vgeo_get_depth_rank(cluster_view.data, cref.placement_index, cref.material_id);
	gl_Position = vec4(clip.xy, clip_z, clip.w);
#ifdef USE_INT64_ATOMIC
	gl_Position = vgeo_snap_clip(gl_Position, params.half_viewport);
#endif
	v_vis_payload = vgeo_pack_payload32(slot, tri_id);
#ifndef USE_HW_ROP_OPAQUE
#ifdef PACK_CUT_OUT
	v_cut_out = vgeo_pack_cut_out(cref.draw_flags, cref.material_id);
#else
	v_fade_alpha = vgeo_get_fade(cref.draw_flags);
	v_mat_id = cref.material_id;
	v_alpha_clip = (cref.draw_flags & VGEO_DRAW_ALPHA_CLIP) | (vgeo_get_fade_step(cluster_view.data) << 8u) | cluster_view.cut_bits;
#endif
	v_uv_alpha = vec3(vgeo_unpack_uv(packed_vertex, m), vgeo_get_vertex_alpha(packed_vertex.color_rgba8));
#endif
}

#[fragment]

#version 450

#VERSION_DEFINES

#include "vgeo_hw_vis_frag_inc.glsl"
