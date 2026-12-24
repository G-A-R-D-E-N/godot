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
layout(triangles, max_vertices = 64, max_primitives = 256) out;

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

layout(set = 0, binding = 9, std430) readonly buffer HwIndirectDrawBuffer {
	HwIndirectDrawCmd draws[];
} hw_draws;

layout(set = 0, binding = 10, std430) readonly buffer CountersBuffer {
	uint draws[4];
} counters;

layout(push_constant, std430) uniform Params {
	vec2 half_viewport;
	uint first_draw;
	uint list;
} params;

layout(location = 0) perprimitiveEXT flat out uint v_vis_payload[];
#ifndef USE_HW_ROP_OPAQUE
layout(location = 1) flat out float v_fade_alpha[];
layout(location = 2) flat out uint v_mat_id[];
layout(location = 3) flat out uint v_alpha_clip[];
layout(location = 4) out vec2 v_uv[];
#endif

#define GROUP_SIZE uint(MESH_GROUP_SIZE)

#define TRIANGLE_DROPPED 0u
#define TRIANGLE_FRONT_COPY 1u
#define TRIANGLE_BACK_COPY 2u

shared vec4 s_clip[VGEO_VISBUF_MAX_VERTICES];
shared vec2 s_pixel[VGEO_VISBUF_MAX_VERTICES];
shared uint s_front[4];
shared uint s_back[4];

uint read_tri_index(uint p_byte_offset) {
	uint word = packed_triangles.packed_bytes[p_byte_offset >> 2u];
	return (word >> ((p_byte_offset & 3u) * 8u)) & 0xFFu;
}

uvec3 read_triangle(MeshletDesc p_meshlet, uint p_tri, bool p_mirrored) {
	uint base = p_meshlet.triangle_offset + p_tri * 3u;
	uvec3 idx = uvec3(read_tri_index(base), read_tri_index(base + 1u), read_tri_index(base + 2u));
	return p_mirrored ? idx.xzy : idx;
}

uint test_triangle(uvec3 p_idx, bool p_double_sided) {
	vec4 a = s_clip[p_idx.x];
	vec4 b = s_clip[p_idx.y];
	vec4 c = s_clip[p_idx.z];
	vec3 x = vec3(a.x, b.x, c.x);
	vec3 y = vec3(a.y, b.y, c.y);
	vec3 z = vec3(a.z, b.z, c.z);
	vec3 w = vec3(a.w, b.w, c.w);
	if (all(lessThan(x, -w)) || all(greaterThan(x, w)) || all(lessThan(y, -w)) || all(greaterThan(y, w)) || all(lessThan(z, vec3(0.0))) || all(greaterThan(z, w))) {
		return TRIANGLE_DROPPED;
	}

	uint copies = p_double_sided ? (TRIANGLE_FRONT_COPY | TRIANGLE_BACK_COPY) : TRIANGLE_FRONT_COPY;
	if (all(greaterThan(w, vec3(0.0)))) {
		vec2 pa = s_pixel[p_idx.x];
		vec2 pb = s_pixel[p_idx.y];
		vec2 pc = s_pixel[p_idx.z];
		vec2 low = min(min(pa, pb), pc);
		vec2 high = max(max(pa, pb), pc);
		vec2 largest = max(abs(low), abs(high));
		if (all(lessThan(largest, vec2(1048576.0)))) {
			vec2 slack = vec2(1.0 / VGEO_VISBUF_SUBPIXEL_SCALE) + largest * 1e-6;
			if (any(greaterThan(ceil(low - slack - 0.5), floor(high + slack - 0.5)))) {
				return TRIANGLE_DROPPED;
			}
			vec2 e1 = pb - pa;
			vec2 e2 = pc - pa;
			float area = e1.x * e2.y - e1.y * e2.x;
			float reach = max(slack.x, slack.y);
			float doubt = 2.0 * reach * (abs(e1.x) + abs(e1.y) + abs(e2.x) + abs(e2.y)) + 8.0 * reach * reach;
			if (abs(area) > doubt) {
				copies &= area > 0.0 ? TRIANGLE_FRONT_COPY : TRIANGLE_BACK_COPY;
			}
		}
	}
	return copies;
}

uint count_front_before(uint p_tri) {
	uint word = p_tri >> 5u;
	uint count = bitCount(s_front[word] & ((1u << (p_tri & 31u)) - 1u));
	for (uint i = 0u; i < word; i++) {
		count += bitCount(s_front[i]);
	}
	return count;
}

uint count_back_before(uint p_tri) {
	uint word = p_tri >> 5u;
	uint count = bitCount(s_back[word] & ((1u << (p_tri & 31u)) - 1u));
	for (uint i = 0u; i < word; i++) {
		count += bitCount(s_back[i]);
	}
	return count;
}

void main() {
	uint index = gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	if (index >= counters.draws[params.list]) {
		SetMeshOutputsEXT(0u, 0u);
		return;
	}

	uint slot = hw_draws.draws[params.first_draw + index].first_instance;
	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = meshlet_descs.meshlets[cref.meshlet_index];
	VisbufPlacement placement = placements.items[cref.placement_index];
	bool mirrored = vgeo_is_mirrored(placement);
	bool double_sided = (cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) != 0u;
	uint vertex_count = min(m.vertex_count, 64u);
	uint triangle_count = min(m.triangle_count, 128u);

	float pull = 1.0;
	if ((cref.draw_flags & VGEO_DRAW_DEPTH_OFFSET) != 0u && cref.material_id != 0xFFFFFFFFu) {
		pull -= float(material_table.materials[cref.material_id].flags >> 24u) * 0.0001;
	}

	uint tid = gl_LocalInvocationIndex;
	if (tid == 0u) {
		for (uint i = 0u; i < 4u; i++) {
			s_front[i] = 0u;
			s_back[i] = 0u;
		}
	}
	for (uint v = tid; v < vertex_count; v += GROUP_SIZE) {
		PackedVertex packed_vertex = resident_vertices.vertices[m.vertex_offset + v];
		vec4 clip = vgeo_project_vertex(placement, cluster_view.data, vgeo_unpack_position(packed_vertex, m), pull);
		clip.z += clip.z * float(cref.material_id & VGEO_DEPTH_RANK_MASK) * cluster_view.data.camera_low.w;
#ifdef USE_INT64_ATOMIC
		clip = vgeo_snap_clip(clip, params.half_viewport);
#endif
		s_clip[v] = clip;
		s_pixel[v] = clip.w > 0.0 ? clip.xy / clip.w * params.half_viewport + params.half_viewport : vec2(0.0);
	}

	memoryBarrierShared();
	barrier();

	for (uint tri = tid; tri < triangle_count; tri += GROUP_SIZE) {
		uint copies = test_triangle(read_triangle(m, tri, mirrored), double_sided);
		uint word = tri >> 5u;
		uint bit = 1u << (tri & 31u);
		if ((copies & TRIANGLE_FRONT_COPY) != 0u) {
			atomicOr(s_front[word], bit);
		}
		if ((copies & TRIANGLE_BACK_COPY) != 0u) {
			atomicOr(s_back[word], bit);
		}
	}

	memoryBarrierShared();
	barrier();

	uint front_count = bitCount(s_front[0]) + bitCount(s_front[1]) + bitCount(s_front[2]) + bitCount(s_front[3]);
	uint back_count = bitCount(s_back[0]) + bitCount(s_back[1]) + bitCount(s_back[2]) + bitCount(s_back[3]);
	uint primitive_count = front_count + back_count;
	SetMeshOutputsEXT(primitive_count > 0u ? vertex_count : 0u, primitive_count);
	if (primitive_count == 0u) {
		return;
	}

	for (uint v = tid; v < vertex_count; v += GROUP_SIZE) {
		gl_MeshVerticesEXT[v].gl_Position = s_clip[v];
#ifndef USE_HW_ROP_OPAQUE
		v_fade_alpha[v] = vgeo_get_fade(cref.draw_flags);
		v_mat_id[v] = cref.material_id;
		v_alpha_clip[v] = cref.draw_flags & VGEO_DRAW_ALPHA_CLIP;
		v_uv[v] = vgeo_unpack_uv(resident_vertices.vertices[m.vertex_offset + v], m);
#endif
	}

	for (uint tri = tid; tri < triangle_count; tri += GROUP_SIZE) {
		uint word = tri >> 5u;
		uint bit = 1u << (tri & 31u);
		bool front_copy = (s_front[word] & bit) != 0u;
		bool back_copy = (s_back[word] & bit) != 0u;
		if (!front_copy && !back_copy) {
			continue;
		}
		uvec3 idx = read_triangle(m, tri, mirrored);
		uint payload = vgeo_pack_payload32(slot, tri);
		if (front_copy) {
			uint primitive = count_front_before(tri);
			gl_PrimitiveTriangleIndicesEXT[primitive] = idx;
			v_vis_payload[primitive] = payload;
		}
		if (back_copy) {
			uint primitive = front_count + count_back_before(tri);
			gl_PrimitiveTriangleIndicesEXT[primitive] = idx.xzy;
			v_vis_payload[primitive] = payload;
		}
	}
}

#[fragment]

#version 450

#VERSION_DEFINES

#extension GL_EXT_mesh_shader : require

#define VGEO_TRIANGLE_IN perprimitiveEXT flat in

#include "vgeo_hw_vis_frag_inc.glsl"
