#[compute]

#version 450

#VERSION_DEFINES

#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_int64 : require
#endif

#include "vgeo_visbuf_inc.glsl"

#include "vgeo_subpixel_inc.glsl"

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SwClusterQueueBuffer {
	uint count;
	uint cluster_slots[];
} sw_queue;

layout(set = 0, binding = 1, std430) readonly buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 2, std430) readonly buffer MeshletDescBuffer {
	StoredMeshlet meshlets[];
} meshlet_descs;

layout(set = 0, binding = 3, std430) readonly buffer PlacementsBuffer {
	VisbufPlacement items[];
} placements;

layout(set = 0, binding = 4, std430) readonly buffer ResidentVertexBuffer {
	StoredVertex vertices[];
} resident_vertices;

layout(set = 0, binding = 5, std430) readonly buffer PackedTrianglesBuffer {
	uint packed_bytes[];
} packed_triangles;

#ifdef USE_INT64_ATOMIC
layout(r64ui, set = 0, binding = 6) uniform u64image2D visbuf_u64;
#else
layout(r32ui, set = 0, binding = 6) uniform uimage2D visbuf_depth_u32;
layout(r32ui, set = 0, binding = 7) uniform uimage2D visbuf_payload_u32;
#endif

layout(set = 0, binding = 8, std140) uniform ClusterViewUBO {
	VisbufView data;
} cluster_view;

layout(push_constant, std430) uniform Params {
	vec4 viewport_params;
} params;

shared float s_depth[VGEO_VISBUF_MAX_VERTICES];
shared ivec2 s_fixed_xy[VGEO_VISBUF_MAX_VERTICES];
shared uint s_vert_valid[VGEO_VISBUF_MAX_VERTICES];

void write_visbuf_pixel(ivec2 p_pixel, float p_depth, uint p_visible_cluster_id, uint p_tri_id) {
#ifdef USE_INT64_ATOMIC
	uint64_t packed = vgeo_pack_vis64(p_depth, p_visible_cluster_id, p_tri_id);
	imageAtomicMax(visbuf_u64, p_pixel, packed);
#endif
}

bool is_top_left_edge(ivec2 p_d) {
	return (p_d.y < 0) || (p_d.y == 0 && p_d.x > 0);
}

int get_edge(ivec2 p_d, ivec2 p_from, ivec2 p_point) {
	ivec2 q = p_point - p_from;
	return p_d.x * q.y - p_d.y * q.x;
}

void rasterize_triangle(uvec3 p_idx, uint p_visible_cluster_id, uint p_tri_id, bool p_double_sided, float p_fade_alpha, bool p_no_fade, uint p_fade_step, ivec2 p_vp_max) {
	if ((s_vert_valid[p_idx.x] & s_vert_valid[p_idx.y] & s_vert_valid[p_idx.z]) == 0u) {
		return;
	}

	ivec2 fp0 = s_fixed_xy[p_idx.x];
	ivec2 fp1 = s_fixed_xy[p_idx.y];
	ivec2 fp2 = s_fixed_xy[p_idx.z];
	float z0 = s_depth[p_idx.x];
	float z1 = s_depth[p_idx.y];
	float z2 = s_depth[p_idx.z];

	ivec2 d2 = fp1 - fp0;
	int area2 = get_edge(d2, fp0, fp2);
	if (area2 < 0 && p_double_sided) {
		ivec2 tfp = fp1;
		fp1 = fp2;
		fp2 = tfp;
		float tz = z1;
		z1 = z2;
		z2 = tz;
		area2 = -area2;
		d2 = fp1 - fp0;
	}
	if (area2 <= 0) {
		return;
	}

	ivec2 min_fp = min(min(fp0, fp1), fp2);
	ivec2 max_fp = max(max(fp0, fp1), fp2);

	ivec2 min_px = max((min_fp + 127) >> VGEO_VISBUF_SUBPIXEL_BITS, ivec2(0));
	ivec2 max_px = min((max_fp - 128) >> VGEO_VISBUF_SUBPIXEL_BITS, p_vp_max);
	if (min_px.x > max_px.x || min_px.y > max_px.y) {
		return;
	}

	precise float inv_area2 = 1.0 / float(area2);
	precise float dz1 = (z1 - z0) * inv_area2;
	precise float dz2 = (z2 - z0) * inv_area2;

	ivec2 d0 = fp2 - fp1;
	ivec2 d1 = fp0 - fp2;
	int b0 = is_top_left_edge(d0) ? 0 : 1;
	int b1 = is_top_left_edge(d1) ? 0 : 1;
	int b2 = is_top_left_edge(d2) ? 0 : 1;

	ivec2 p_start = (min_px << VGEO_VISBUF_SUBPIXEL_BITS) + ivec2(128);
	int row_w0 = get_edge(d0, fp1, p_start);
	int row_w1 = get_edge(d1, fp2, p_start);
	int row_w2 = get_edge(d2, fp0, p_start);

	int step_x0 = d0.y << VGEO_VISBUF_SUBPIXEL_BITS;
	int step_x1 = d1.y << VGEO_VISBUF_SUBPIXEL_BITS;
	int step_x2 = d2.y << VGEO_VISBUF_SUBPIXEL_BITS;
	int step_y0 = d0.x << VGEO_VISBUF_SUBPIXEL_BITS;
	int step_y1 = d1.x << VGEO_VISBUF_SUBPIXEL_BITS;
	int step_y2 = d2.x << VGEO_VISBUF_SUBPIXEL_BITS;

	for (int py = min_px.y; py <= max_px.y; py++) {
		int w0 = row_w0;
		int w1 = row_w1;
		int w2 = row_w2;
		for (int px = min_px.x; px <= max_px.x; px++) {
			if (w0 >= b0 && w1 >= b1 && w2 >= b2) {
				precise float depth = z0 + (float(w1) * dz1 + float(w2) * dz2);
				if (depth > 0.0 && depth <= 1.0) {
					if (p_no_fade || !vgeo_is_faded_away(ivec2(px, py), p_fade_alpha, p_fade_step)) {
						write_visbuf_pixel(ivec2(px, py), depth, p_visible_cluster_id, p_tri_id);
					}
				}
			}
			w0 -= step_x0;
			w1 -= step_x1;
			w2 -= step_x2;
		}
		row_w0 += step_y0;
		row_w1 += step_y1;
		row_w2 += step_y2;
	}
}

void main() {
	uint queue_idx = (gl_WorkGroupID.y << 6u) + gl_WorkGroupID.x;
	if (queue_idx >= sw_queue.count) {
		return;
	}

	uint tid = gl_LocalInvocationID.x;
	uint slot = sw_queue.cluster_slots[queue_idx];
	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = vgeo_load_meshlet(meshlet_descs.meshlets[cref.meshlet_index]);
	VisbufPlacement placement = placements.items[cref.placement_index];

	if (tid < m.vertex_count) {
		uint vertex_place = vgeo_find_vertex(packed_triangles.packed_bytes, m, tid);
		vec4 clip = vgeo_project_vertex(placement, cluster_view.data, vgeo_unpack_position(vgeo_load_vertex(resident_vertices.vertices, vertex_place, m), m), 1.0);
		clip.z *= vgeo_get_depth_rank(cluster_view.data, cref.placement_index, cref.material_id);
		bool valid = clip.w > 0.0;
		vec2 subpixels = valid ? vgeo_get_subpixels(clip, params.viewport_params.xy * 0.5) : vec2(0.0);
		valid = valid && all(lessThan(abs(subpixels), vec2(VGEO_SUBPIXEL_LIMIT)));
		s_depth[tid] = valid ? clip.z / clip.w : 0.0;
		s_fixed_xy[tid] = valid ? ivec2(subpixels) : ivec2(0);
		s_vert_valid[tid] = valid ? 1u : 0u;
	}

	memoryBarrierShared();
	barrier();

	bool double_sided = (cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) != 0u;
	bool mirrored = vgeo_is_mirrored(placement);
	float fade_alpha = vgeo_get_fade(cref.draw_flags);
	bool no_fade = fade_alpha >= 0.999;
	uint fade_step = no_fade ? 0u : vgeo_get_fade_step(cluster_view.data);
	ivec2 vp_max = ivec2(params.viewport_params.xy) - ivec2(1);
	for (uint tri = tid; tri < m.triangle_count; tri += 64u) {
#ifdef VGEO_COMPACT_GEOMETRY
		uint first_bit = tri * 18u;
		uint first_shift = first_bit & 31u;
		uint word_idx = m.triangle_offset + (first_bit >> 5u);
		uint corners = packed_triangles.packed_bytes[word_idx] >> first_shift;
		if (first_shift > 14u) {
			corners |= (packed_triangles.packed_bytes[word_idx + 1u] << 1u) << (31u - first_shift);
		}
		uvec3 idx = uvec3(corners & 63u, (corners >> 6u) & 63u, (corners >> 12u) & 63u);
#else
		uvec3 idx = uvec3(
				vgeo_load_corner(packed_triangles.packed_bytes, m, tri, 0u),
				vgeo_load_corner(packed_triangles.packed_bytes, m, tri, 1u),
				vgeo_load_corner(packed_triangles.packed_bytes, m, tri, 2u));
#endif
		if (mirrored) {
			idx = idx.xzy;
		}
		rasterize_triangle(idx, slot, tri, double_sided, fade_alpha, no_fade, fade_step, vp_max);
	}
}
