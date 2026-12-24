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
	MeshletDesc meshlets[];
} meshlet_descs;

layout(set = 0, binding = 3, std430) readonly buffer PlacementsBuffer {
	VisbufPlacement items[];
} placements;

layout(set = 0, binding = 4, std430) readonly buffer ResidentVertexBuffer {
	PackedVertex vertices[];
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

uint read_tri_index(uint p_byte_offset) {
	uint word = packed_triangles.packed_bytes[p_byte_offset >> 2u];
	return (word >> ((p_byte_offset & 3u) * 8u)) & 0xFFu;
}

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

void rasterize_triangle(uvec3 p_idx, uint p_visible_cluster_id, uint p_tri_id, bool p_double_sided, float p_fade_alpha) {
	if ((s_vert_valid[p_idx.x] & s_vert_valid[p_idx.y] & s_vert_valid[p_idx.z]) == 0u) {
		return;
	}

	ivec2 fp0 = s_fixed_xy[p_idx.x];
	ivec2 fp1 = s_fixed_xy[p_idx.y];
	ivec2 fp2 = s_fixed_xy[p_idx.z];
	float z0 = s_depth[p_idx.x];
	float z1 = s_depth[p_idx.y];
	float z2 = s_depth[p_idx.z];

	int area2 = get_edge(fp1 - fp0, fp0, fp2);
	if (area2 < 0 && p_double_sided) {
		ivec2 tfp = fp1;
		fp1 = fp2;
		fp2 = tfp;
		float tz = z1;
		z1 = z2;
		z2 = tz;
		area2 = -area2;
	}
	if (area2 <= 0) {
		return;
	}

	ivec2 min_fp = min(min(fp0, fp1), fp2);
	ivec2 max_fp = max(max(fp0, fp1), fp2);
	ivec2 vp_max = ivec2(params.viewport_params.xy) - ivec2(1);

	ivec2 min_px = max((min_fp + 127) >> VGEO_VISBUF_SUBPIXEL_BITS, ivec2(0));
	ivec2 max_px = min((max_fp - 128) >> VGEO_VISBUF_SUBPIXEL_BITS, vp_max);
	if (min_px.x > max_px.x || min_px.y > max_px.y) {
		return;
	}

	precise float inv_area2 = 1.0 / float(area2);
	precise float dz1 = (z1 - z0) * inv_area2;
	precise float dz2 = (z2 - z0) * inv_area2;

	ivec2 d0 = fp2 - fp1;
	ivec2 d1 = fp0 - fp2;
	ivec2 d2 = fp1 - fp0;
	int b0 = is_top_left_edge(d0) ? 0 : 1;
	int b1 = is_top_left_edge(d1) ? 0 : 1;
	int b2 = is_top_left_edge(d2) ? 0 : 1;

	ivec2 p_start = (min_px << VGEO_VISBUF_SUBPIXEL_BITS) + ivec2(128);
	int row_w0 = get_edge(d0, fp1, p_start);
	int row_w1 = get_edge(d1, fp2, p_start);
	int row_w2 = get_edge(d2, fp0, p_start);
	bool no_fade = p_fade_alpha >= 0.999;

	for (int py = min_px.y; py <= max_px.y; py++) {
		int w0 = row_w0;
		int w1 = row_w1;
		int w2 = row_w2;
		for (int px = min_px.x; px <= max_px.x; px++) {
			if (w0 >= b0 && w1 >= b1 && w2 >= b2) {
				precise float depth = z0 + (float(w1) * dz1 + float(w2) * dz2);
				if (depth > 0.0 && depth <= 1.0) {
					if (no_fade) {
						write_visbuf_pixel(ivec2(px, py), depth, p_visible_cluster_id, p_tri_id);
					} else {
						const float bayer[16] = float[16](
								0.0 / 16.0, 8.0 / 16.0, 2.0 / 16.0, 10.0 / 16.0,
								12.0 / 16.0, 4.0 / 16.0, 14.0 / 16.0, 6.0 / 16.0,
								3.0 / 16.0, 11.0 / 16.0, 1.0 / 16.0, 9.0 / 16.0,
								15.0 / 16.0, 7.0 / 16.0, 13.0 / 16.0, 5.0 / 16.0);
						if (bayer[((py & 3) << 2) | (px & 3)] < p_fade_alpha) {
							write_visbuf_pixel(ivec2(px, py), depth, p_visible_cluster_id, p_tri_id);
						}
					}
				}
			}
			w0 -= d0.y << VGEO_VISBUF_SUBPIXEL_BITS;
			w1 -= d1.y << VGEO_VISBUF_SUBPIXEL_BITS;
			w2 -= d2.y << VGEO_VISBUF_SUBPIXEL_BITS;
		}
		row_w0 += d0.x << VGEO_VISBUF_SUBPIXEL_BITS;
		row_w1 += d1.x << VGEO_VISBUF_SUBPIXEL_BITS;
		row_w2 += d2.x << VGEO_VISBUF_SUBPIXEL_BITS;
	}
}

void main() {
	uint queue_idx = gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	if (queue_idx >= sw_queue.count) {
		return;
	}

	uint tid = gl_LocalInvocationID.x;
	uint slot = sw_queue.cluster_slots[queue_idx];
	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = meshlet_descs.meshlets[cref.meshlet_index];
	VisbufPlacement placement = placements.items[cref.placement_index];

	if (tid < m.vertex_count) {
		vec4 clip = vgeo_project_vertex(placement, cluster_view.data, vgeo_unpack_position(resident_vertices.vertices[m.vertex_offset + tid], m), 1.0);
		clip.z += clip.z * float(cref.material_id & VGEO_DEPTH_RANK_MASK) * cluster_view.data.camera_low.w;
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
	for (uint tri = tid; tri < m.triangle_count; tri += 64u) {
		uint base = m.triangle_offset + tri * 3u;
		uvec3 idx = uvec3(
				read_tri_index(base + 0u),
				read_tri_index(base + 1u),
				read_tri_index(base + 2u));
		if (mirrored) {
			idx = idx.xzy;
		}
		rasterize_triangle(idx, slot, tri, double_sided, fade_alpha);
	}
}
