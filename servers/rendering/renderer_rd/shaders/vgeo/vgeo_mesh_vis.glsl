#[mesh]

#version 450

#VERSION_DEFINES

#extension GL_EXT_mesh_shader : require
#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#endif

#include "vgeo_visbuf_inc.glsl"

#include "vgeo_subpixel_inc.glsl"

layout(local_size_x = MESH_GROUP_SIZE, local_size_y = 1, local_size_z = 1) in;
layout(triangles, max_vertices = 64, max_primitives = 128) out;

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

layout(set = 0, binding = 10, std430) readonly buffer DrawListsBuffer {
	uvec4 ends;
	HwIndirectDrawCmd draws[2 * VGEO_DRAW_LISTS];
} draw_lists;

layout(push_constant, std430) uniform Params {
	vec2 half_viewport;
	uint first_list;
	uint follows_first_look;
} params;

layout(location = 0) perprimitiveEXT flat out uint v_vis_payload[];
#ifndef USE_HW_ROP_OPAQUE
#ifdef PACK_CUT_OUT
layout(location = 1) flat out uint v_cut_out[];
layout(location = 2) out vec3 v_uv_alpha[];
#else
layout(location = 1) flat out float v_fade_alpha[];
layout(location = 2) flat out uint v_mat_id[];
layout(location = 3) flat out uint v_alpha_clip[];
layout(location = 4) out vec3 v_uv_alpha[];
#endif
#endif

#define GROUP_SIZE uint(MESH_GROUP_SIZE)

shared vec4 s_clip[VGEO_VISBUF_MAX_VERTICES];
shared vec2 s_pixel[VGEO_VISBUF_MAX_VERTICES];
shared uint s_drawn[4];

uvec3 read_triangle(MeshletDesc p_meshlet, uint p_tri, bool p_mirrored) {
	uvec3 idx = uvec3(
			vgeo_load_corner(packed_triangles.packed_bytes, p_meshlet, p_tri, 0u),
			vgeo_load_corner(packed_triangles.packed_bytes, p_meshlet, p_tri, 1u),
			vgeo_load_corner(packed_triangles.packed_bytes, p_meshlet, p_tri, 2u));
	return p_mirrored ? idx.xzy : idx;
}

bool can_be_seen(uvec3 p_idx, bool p_double_sided) {
	vec4 a = s_clip[p_idx.x];
	vec4 b = s_clip[p_idx.y];
	vec4 c = s_clip[p_idx.z];
	vec3 x = vec3(a.x, b.x, c.x);
	vec3 y = vec3(a.y, b.y, c.y);
	vec3 z = vec3(a.z, b.z, c.z);
	vec3 w = vec3(a.w, b.w, c.w);
	if (all(lessThan(x, -w)) || all(greaterThan(x, w)) || all(lessThan(y, -w)) || all(greaterThan(y, w)) || all(lessThan(z, vec3(0.0))) || all(greaterThan(z, w))) {
		return false;
	}
	if (!all(greaterThan(w, vec3(0.0)))) {
		return true;
	}

	vec2 pa = s_pixel[p_idx.x];
	vec2 pb = s_pixel[p_idx.y];
	vec2 pc = s_pixel[p_idx.z];
	vec2 low = min(min(pa, pb), pc);
	vec2 high = max(max(pa, pb), pc);
	vec2 largest = max(abs(low), abs(high));
	if (!all(lessThan(largest, vec2(1048576.0)))) {
		return true;
	}
	vec2 slack = vec2(1.0 / VGEO_VISBUF_SUBPIXEL_SCALE) + largest * 1e-6;
	if (any(greaterThan(ceil(low - slack - 0.5), floor(high + slack - 0.5)))) {
		return false;
	}
	if (p_double_sided) {
		return true;
	}
	vec2 e1 = pb - pa;
	vec2 e2 = pc - pa;
	float area = e1.x * e2.y - e1.y * e2.x;
	float reach = max(slack.x, slack.y);
	float doubt = 2.0 * reach * (abs(e1.x) + abs(e1.y) + abs(e2.x) + abs(e2.y)) + 8.0 * reach * reach;
	return !(area < -doubt);
}

uint count_drawn_before(uint p_tri) {
	uint word = p_tri >> 5u;
	uint count = bitCount(s_drawn[word] & ((1u << (p_tri & 31u)) - 1u));
	for (uint i = 0u; i < word; i++) {
		count += bitCount(s_drawn[i]);
	}
	return count;
}

void main() {
	uint last_list = params.first_list + VGEO_DRAW_KIND_LISTS - 1u;
	uint item = draw_lists.draws[params.first_list].first_instance + gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	uint item_end = draw_lists.draws[last_list].first_instance + draw_lists.draws[last_list].instance_count;
#ifdef USE_MESH_LISTS
	if (params.follows_first_look != 0u) {
		uint first_look_count = draw_lists.draws[last_list - VGEO_DRAW_LISTS].instance_count;
		item += first_look_count;
		item_end += first_look_count;
	}
#endif
	if (item >= item_end) {
		SetMeshOutputsEXT(0u, 0u);
		return;
	}

	uint slot = draw_slots.items[item];
	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = vgeo_load_meshlet(meshlet_descs.meshlets[cref.meshlet_index]);
	VisbufPlacement placement = placements.items[cref.placement_index];
	bool mirrored = vgeo_is_mirrored(placement);
	bool double_sided = (cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) != 0u;
	uint vertex_count = min(m.vertex_count, VGEO_VISBUF_MAX_VERTICES);
	uint triangle_count = min(m.triangle_count, VGEO_VISBUF_MAX_TRIANGLES);

	float pull = 1.0;
	if ((cref.draw_flags & VGEO_DRAW_DEPTH_OFFSET) != 0u && cref.material_id != 0xFFFFFFFFu) {
		pull = vgeo_get_pull(material_table.materials[cref.material_id].flags >> 24u);
	}

	float depth_rank = vgeo_get_depth_rank(cluster_view.data, cref.placement_index, cref.material_id);
	uint tid = gl_LocalInvocationIndex;
	if (tid == 0u) {
		for (uint i = 0u; i < 4u; i++) {
			s_drawn[i] = 0u;
		}
	}
	for (uint v = tid; v < vertex_count; v += GROUP_SIZE) {
		uint vertex_place = vgeo_find_vertex(packed_triangles.packed_bytes, m, v);
		PackedVertex packed_vertex = vgeo_load_vertex(resident_vertices.vertices, vertex_place, m);
		precise vec4 clip = vgeo_project_vertex(placement, cluster_view.data, vgeo_unpack_position(packed_vertex, m), pull);
		precise float clip_z = clip.z * depth_rank;
		clip = vec4(clip.xy, clip_z, clip.w);
#ifdef USE_INT64_ATOMIC
		clip = vgeo_snap_clip(clip, params.half_viewport);
#endif
		s_clip[v] = clip;
		s_pixel[v] = clip.w > 0.0 ? clip.xy / clip.w * params.half_viewport + params.half_viewport : vec2(0.0);
	}

	memoryBarrierShared();
	barrier();

	for (uint tri = tid; tri < triangle_count; tri += GROUP_SIZE) {
		if (can_be_seen(read_triangle(m, tri, mirrored), double_sided)) {
			atomicOr(s_drawn[tri >> 5u], 1u << (tri & 31u));
		}
	}

	memoryBarrierShared();
	barrier();

	uint primitive_count = bitCount(s_drawn[0]) + bitCount(s_drawn[1]) + bitCount(s_drawn[2]) + bitCount(s_drawn[3]);
	SetMeshOutputsEXT(primitive_count > 0u ? vertex_count : 0u, primitive_count);
	if (primitive_count == 0u) {
		return;
	}

	for (uint v = tid; v < vertex_count; v += GROUP_SIZE) {
		gl_MeshVerticesEXT[v].gl_Position = s_clip[v];
#ifndef USE_HW_ROP_OPAQUE
#ifdef PACK_CUT_OUT
		v_cut_out[v] = vgeo_pack_cut_out(cref.draw_flags, cref.material_id);
#else
		v_fade_alpha[v] = vgeo_get_fade(cref.draw_flags);
		v_mat_id[v] = cref.material_id;
		v_alpha_clip[v] = (cref.draw_flags & VGEO_DRAW_ALPHA_CLIP) | (vgeo_get_fade_step(cluster_view.data) << 8u) | cluster_view.cut_bits;
#endif
		uint vertex_place = vgeo_find_vertex(packed_triangles.packed_bytes, m, v);
		PackedVertex packed_vertex = vgeo_load_vertex(resident_vertices.vertices, vertex_place, m);
		v_uv_alpha[v] = vec3(vgeo_unpack_uv(packed_vertex, m), vgeo_get_vertex_alpha(packed_vertex.color_rgba8));
#endif
	}

	for (uint tri = tid; tri < triangle_count; tri += GROUP_SIZE) {
		if ((s_drawn[tri >> 5u] & (1u << (tri & 31u))) == 0u) {
			continue;
		}
		uint primitive = count_drawn_before(tri);
		gl_PrimitiveTriangleIndicesEXT[primitive] = read_triangle(m, tri, mirrored);
		v_vis_payload[primitive] = vgeo_pack_payload32(slot, tri);
	}
}

#[fragment]

#version 450

#VERSION_DEFINES

#extension GL_EXT_mesh_shader : require

#define VGEO_TRIANGLE_IN perprimitiveEXT flat in

#include "vgeo_hw_vis_frag_inc.glsl"
