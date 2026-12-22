#[compute]

#version 450

#VERSION_DEFINES

#ifdef USE_INT64_ATOMIC
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_shader_image_int64 : require
#endif

#include "vgeo_visbuf_inc.glsl"

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer SwClusterQueueBuffer {
	uint cluster_slots[];
} sw_queue;

layout(set = 0, binding = 1, std430) readonly buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 2, std430) readonly buffer MeshletDescBuffer {
	MeshletDesc meshlets[];
} meshlet_descs;

layout(set = 0, binding = 3, std430) readonly buffer InstanceDescBuffer {
	MeshletInstanceDesc instances[];
} instance_descs;

layout(set = 0, binding = 4, std430) readonly buffer ResidentVertexBuffer {
	ResidentVertex vertices[];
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

layout(push_constant, std430) uniform Params {
	mat4 view_proj;
	vec4 viewport_params;
	uint sw_cluster_count;
	uint pad0;
	uint pad1;
	uint pad2;
} params;

const float VGEO_BAYER[16] = float[16](
		0.0 / 16.0, 8.0 / 16.0, 2.0 / 16.0, 10.0 / 16.0,
		12.0 / 16.0, 4.0 / 16.0, 14.0 / 16.0, 6.0 / 16.0,
		3.0 / 16.0, 11.0 / 16.0, 1.0 / 16.0, 9.0 / 16.0,
		15.0 / 16.0, 7.0 / 16.0, 13.0 / 16.0, 5.0 / 16.0);

shared float s_screen_z[VGEO_VISBUF_MAX_VERTICES];
shared ivec2 s_fixed_xy[VGEO_VISBUF_MAX_VERTICES];
shared uint s_vert_valid[VGEO_VISBUF_MAX_VERTICES];

uvec3 read_tri_indices(uint p_base) {
	uint w0 = packed_triangles.packed_bytes[p_base >> 2u];
	uint rem = p_base & 3u;
	if (rem == 0u) {
		return uvec3(w0 & 0xFFu, (w0 >> 8u) & 0xFFu, (w0 >> 16u) & 0xFFu);
	}
	if (rem == 1u) {
		return uvec3((w0 >> 8u) & 0xFFu, (w0 >> 16u) & 0xFFu, (w0 >> 24u) & 0xFFu);
	}
	uint w1 = packed_triangles.packed_bytes[(p_base >> 2u) + 1u];
	if (rem == 2u) {
		return uvec3((w0 >> 16u) & 0xFFu, (w0 >> 24u) & 0xFFu, w1 & 0xFFu);
	}
	return uvec3((w0 >> 24u) & 0xFFu, w1 & 0xFFu, (w1 >> 8u) & 0xFFu);
}

void write_visbuf_pixel(ivec2 p_pixel, float p_depth, uint p_visible_cluster_id, uint p_tri_id) {
#ifdef USE_INT64_ATOMIC
	uint64_t packed = vgeo_pack_vis64(p_depth, p_visible_cluster_id, p_tri_id);
	imageAtomicMax(visbuf_u64, p_pixel, packed);
#endif
}

bool is_top_left_edge(ivec2 p_a, ivec2 p_b) {
	ivec2 d = p_b - p_a;
	return (d.y < 0) || (d.y == 0 && d.x > 0);
}

void rasterize_triangle(uvec3 p_idx, uint p_visible_cluster_id, uint p_tri_id, bool p_double_sided, float p_fade_alpha) {
	if ((s_vert_valid[p_idx.x] & s_vert_valid[p_idx.y] & s_vert_valid[p_idx.z]) == 0u) {
		return;
	}

	ivec2 fp0 = s_fixed_xy[p_idx.x];
	ivec2 fp1 = s_fixed_xy[p_idx.y];
	ivec2 fp2 = s_fixed_xy[p_idx.z];
	float z0 = s_screen_z[p_idx.x];
	float z1 = s_screen_z[p_idx.y];
	float z2 = s_screen_z[p_idx.z];

	ivec2 e01 = fp1 - fp0;
	ivec2 e02 = fp2 - fp0;
	float area2 = float(e01.x) * float(e02.y) - float(e01.y) * float(e02.x);
	if (area2 < 0.0 && p_double_sided) {
		ivec2 tfp = fp1;
		fp1 = fp2;
		fp2 = tfp;
		float tz = z1;
		z1 = z2;
		z2 = tz;
		area2 = -area2;
	}
	if (area2 <= 0.0) {
		return;
	}

	ivec2 min_fp = min(min(fp0, fp1), fp2);
	ivec2 max_fp = max(max(fp0, fp1), fp2);
	ivec2 vp_max = ivec2(params.viewport_params.xy) - ivec2(1);

	ivec2 min_px = clamp((min_fp + 127) >> VGEO_VISBUF_SUBPIXEL_BITS, ivec2(0), vp_max);
	ivec2 max_px = clamp((max_fp - 128) >> VGEO_VISBUF_SUBPIXEL_BITS, ivec2(0), vp_max);
	if (min_px.x > max_px.x || min_px.y > max_px.y) {
		return;
	}

	float inv_area2 = 1.0 / area2;
	float dz0 = (z0 - z2) * inv_area2;
	float dz1 = (z1 - z2) * inv_area2;

	int b0 = is_top_left_edge(fp1, fp2) ? 0 : -1;
	int b1 = is_top_left_edge(fp2, fp0) ? 0 : -1;
	int b2 = is_top_left_edge(fp0, fp1) ? 0 : -1;

	ivec2 d0 = fp2 - fp1;
	ivec2 d1 = fp0 - fp2;
	ivec2 d2 = fp1 - fp0;

	ivec2 p_start = (min_px << VGEO_VISBUF_SUBPIXEL_BITS) + ivec2(128);
	float row_w0 = float(d0.x) * float(p_start.y - fp1.y) - float(d0.y) * float(p_start.x - fp1.x) + float(b0);
	float row_w1 = float(d1.x) * float(p_start.y - fp2.y) - float(d1.y) * float(p_start.x - fp2.x) + float(b1);
	float row_w2 = float(d2.x) * float(p_start.y - fp0.y) - float(d2.y) * float(p_start.x - fp0.x) + float(b2);

	float step_x0 = -float(d0.y) * VGEO_VISBUF_SUBPIXEL_SCALE;
	float step_x1 = -float(d1.y) * VGEO_VISBUF_SUBPIXEL_SCALE;
	float step_x2 = -float(d2.y) * VGEO_VISBUF_SUBPIXEL_SCALE;
	float step_y0 = float(d0.x) * VGEO_VISBUF_SUBPIXEL_SCALE;
	float step_y1 = float(d1.x) * VGEO_VISBUF_SUBPIXEL_SCALE;
	float step_y2 = float(d2.x) * VGEO_VISBUF_SUBPIXEL_SCALE;

	float row_z = z2 + (row_w0 - float(b0)) * dz0 + (row_w1 - float(b1)) * dz1;
	float dz_dx = step_x0 * dz0 + step_x1 * dz1;
	float dz_dy = step_y0 * dz0 + step_y1 * dz1;
	bool no_fade = p_fade_alpha >= 0.999;

	for (int py = min_px.y; py <= max_px.y; py++) {
		float w0 = row_w0;
		float w1 = row_w1;
		float w2 = row_w2;
		float depth = row_z;
		for (int px = min_px.x; px <= max_px.x; px++) {
			if (w0 >= 0.0 && w1 >= 0.0 && w2 >= 0.0) {
				if (depth > 0.0 && depth <= 1.0) {
					if (no_fade) {
						write_visbuf_pixel(ivec2(px, py), depth, p_visible_cluster_id, p_tri_id);
					} else if (VGEO_BAYER[((py & 3) << 2) | (px & 3)] < p_fade_alpha) {
						write_visbuf_pixel(ivec2(px, py), depth, p_visible_cluster_id, p_tri_id);
					}
				}
			}
			w0 += step_x0;
			w1 += step_x1;
			w2 += step_x2;
			depth += dz_dx;
		}
		row_w0 += step_y0;
		row_w1 += step_y1;
		row_w2 += step_y2;
		row_z += dz_dy;
	}
}

void main() {
	uint queue_idx = gl_WorkGroupID.x;
	if (queue_idx >= params.sw_cluster_count) {
		return;
	}

	uint tid = gl_LocalInvocationID.x;
	uint slot = sw_queue.cluster_slots[queue_idx];
	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = meshlet_descs.meshlets[cref.meshlet_index];
	MeshletInstanceDesc inst = instance_descs.instances[cref.instance_index];

	if (tid < m.vertex_count) {
		ResidentVertex rv = resident_vertices.vertices[m.vertex_offset + tid];
		vec4 world_pos = inst.model_matrix * vec4(rv.px, rv.py, rv.pz, 1.0);
		vec4 clip = params.view_proj * world_pos;
		if (clip.w > 1e-5) {
			vec3 ndc = clip.xyz * (1.0 / clip.w);
			vec2 screen_xy = (ndc.xy * 0.5 + 0.5) * params.viewport_params.xy;
			s_screen_z[tid] = clamp(ndc.z, 0.0, 1.0);
			s_fixed_xy[tid] = ivec2(round(screen_xy * VGEO_VISBUF_SUBPIXEL_SCALE));
			s_vert_valid[tid] = 1u;
		} else {
			s_screen_z[tid] = 0.0;
			s_fixed_xy[tid] = ivec2(0);
			s_vert_valid[tid] = 0u;
		}
	}

	memoryBarrierShared();
	barrier();

	bool double_sided = inst.scale_and_flags.y > 0.5;
	float fade_alpha = inst.scale_and_flags.z;
	for (uint tri = tid; tri < m.triangle_count; tri += 64u) {
		uint base = m.triangle_offset + tri * 3u;
		uvec3 idx = read_tri_indices(base);
		rasterize_triangle(idx, cref.visible_cluster_id, tri, double_sided, fade_alpha);
	}
}
