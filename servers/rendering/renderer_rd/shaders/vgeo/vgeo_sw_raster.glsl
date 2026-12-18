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

shared vec3 s_screen_pos[VGEO_VISBUF_MAX_VERTICES];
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
#else
	uint depth_bits = floatBitsToUint(clamp(p_depth, 0.0, 1.0));
	uint prev_depth = imageAtomicMax(visbuf_depth_u32, p_pixel, depth_bits);
	if (depth_bits > prev_depth) {
		memoryBarrierImage();
		if (imageLoad(visbuf_depth_u32, p_pixel).r == depth_bits) {
			uint payload = vgeo_pack_payload32(p_visible_cluster_id, p_tri_id);
			imageStore(visbuf_payload_u32, p_pixel, uvec4(payload, 0u, 0u, 0u));
		}
	}
#endif
}

bool is_top_left_edge(ivec2 p_a, ivec2 p_b) {
	ivec2 d = p_b - p_a;
	return (d.y < 0) || (d.y == 0 && d.x > 0);
}

void rasterize_triangle(uvec3 p_idx, uint p_visible_cluster_id, uint p_tri_id) {
	if ((s_vert_valid[p_idx.x] & s_vert_valid[p_idx.y] & s_vert_valid[p_idx.z]) == 0u) {
		return;
	}

	ivec2 fp0 = s_fixed_xy[p_idx.x];
	ivec2 fp1 = s_fixed_xy[p_idx.y];
	ivec2 fp2 = s_fixed_xy[p_idx.z];

	ivec2 e01 = fp1 - fp0;
	ivec2 e02 = fp2 - fp0;
	float area2 = float(e01.x) * float(e02.y) - float(e01.y) * float(e02.x);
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

	max_px = min(max_px, min_px + ivec2(256));

	float inv_area2 = 1.0 / area2;
	float z0 = s_screen_pos[p_idx.x].z;
	float z1 = s_screen_pos[p_idx.y].z;
	float z2 = s_screen_pos[p_idx.z].z;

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

	for (int py = min_px.y; py <= max_px.y; py++) {
		float w0 = row_w0;
		float w1 = row_w1;
		float w2 = row_w2;
		for (int px = min_px.x; px <= max_px.x; px++) {
			if (w0 >= 0.0 && w1 >= 0.0 && w2 >= 0.0) {
				float u = (w0 - float(b0)) * inv_area2;
				float v = (w1 - float(b1)) * inv_area2;
				float w = 1.0 - u - v;
				float depth = z0 * u + z1 * v + z2 * w;
				if (depth > 0.0 && depth <= 1.0) {
					write_visbuf_pixel(ivec2(px, py), depth, p_visible_cluster_id, p_tri_id);
				}
			}
			w0 += step_x0;
			w1 += step_x1;
			w2 += step_x2;
		}
		row_w0 += step_y0;
		row_w1 += step_y1;
		row_w2 += step_y2;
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
		vec4 world_pos = inst.model_matrix * vec4(rv.position_u.xyz, 1.0);
		vec4 clip = params.view_proj * world_pos;
		if (clip.w > 1e-5) {
			vec3 ndc = clip.xyz / clip.w;
			vec2 screen_xy = (ndc.xy * 0.5 + 0.5) * params.viewport_params.xy;
			s_screen_pos[tid] = vec3(screen_xy, clamp(ndc.z, 0.0, 1.0));
			s_fixed_xy[tid] = ivec2(round(screen_xy * VGEO_VISBUF_SUBPIXEL_SCALE));
			s_vert_valid[tid] = 1u;
		} else {
			s_screen_pos[tid] = vec3(0.0);
			s_fixed_xy[tid] = ivec2(0);
			s_vert_valid[tid] = 0u;
		}
	}

	barrier();

	for (uint tri = tid; tri < m.triangle_count; tri += 64u) {
		uint base = m.triangle_offset + tri * 3u;
		uvec3 idx = uvec3(
				read_tri_index(base + 0u),
				read_tri_index(base + 1u),
				read_tri_index(base + 2u));
		rasterize_triangle(idx, cref.visible_cluster_id, tri);
	}
}
