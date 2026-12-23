#[compute]

#version 450

#VERSION_DEFINES

#include "vgeo_visbuf_inc.glsl"

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 1, std430) readonly buffer MeshletDescBuffer {
	MeshletDesc meshlets[];
} meshlet_descs;

layout(set = 0, binding = 2, std430) readonly buffer InstanceDescBuffer {
	MeshletInstanceDesc instances[];
} instance_descs;

layout(set = 0, binding = 3, std430) writeonly buffer SwClusterQueueBuffer {
	uint cluster_slots[];
} sw_queue;

layout(set = 0, binding = 4, std430) buffer SwDispatchIndirectBuffer {
	SwDispatchIndirectCmd cmd;
} sw_dispatch;

layout(set = 0, binding = 5, std430) writeonly buffer HwIndirectDrawBuffer {
	HwIndirectDrawCmd draws[];
} hw_draws;

layout(set = 0, binding = 6, std430) buffer HwDrawCountBuffer {
	uint count;
	uint slot_count;
	uint alpha_count;
	uint second_count;
	uint stat_submitted;
	uint stat_dropped_lod;
	uint stat_dropped_frustum;
	uint stat_dropped_hiz;
	uint stat_drawn;
	uint stat_triangles_drawn;
	uint stat_draws_refused_full;
	uint stat_sw_cand_clusters_lt8px;
	uint stat_sw_cand_tris_lt1px;
	uint stat_sw_cand_clusters_tri_lt1px;
	uint second_alpha_count;
	uint recheck_count;
} hw_draw_count;

layout(set = 0, binding = 7) uniform sampler2D hiz_pyramid;

layout(set = 0, binding = 8, std140) uniform ClassifyHizUBO {
	mat4 view_proj;
	vec4 size_mips;
} hiz_ubo;

layout(set = 0, binding = 9, std430) readonly buffer LiveSurfacesBuffer {
	VisbufClusterRef surfaces[];
} live_surfaces;

layout(set = 0, binding = 10, std430) writeonly buffer HwAlphaIndirectDrawBuffer {
	HwIndirectDrawCmd draws[];
} hw_alpha_draws;

layout(set = 0, binding = 11, std430) buffer RecheckBuffer {
	VisbufClusterRef clusters[];
} recheck;

layout(set = 0, binding = 12, std430) buffer RecheckDispatchBuffer {
	uint x;
	uint y;
	uint z;
	uint pad0;
} recheck_dispatch;

layout(push_constant, std430) uniform Params {
	mat4 view_proj;
	vec4 viewport_and_thresh;
	vec4 camera_pos;
	uint surface_count;
	uint pad0;
	uint max_hw_draws;
	uint flags;
} params;

#define FLAG_SW_RASTER 1u
#define FLAG_SPLIT_ALPHA 4u
#define FLAG_COLLECT_STATS 8u
#define FLAG_SECOND_LOOK 16u

shared vec4 s_frustum_planes[6];
shared bool s_surface_in_view;
shared float s_min_parent_error;

void vgeo_init_frustum_planes() {
	if (gl_LocalInvocationID.x < 6u) {
		vec4 r0 = vec4(params.view_proj[0][0], params.view_proj[1][0], params.view_proj[2][0], params.view_proj[3][0]);
		vec4 r1 = vec4(params.view_proj[0][1], params.view_proj[1][1], params.view_proj[2][1], params.view_proj[3][1]);
		vec4 r2 = vec4(params.view_proj[0][2], params.view_proj[1][2], params.view_proj[2][2], params.view_proj[3][2]);
		vec4 r3 = vec4(params.view_proj[0][3], params.view_proj[1][3], params.view_proj[2][3], params.view_proj[3][3]);
		vec4 p;
		uint idx = gl_LocalInvocationID.x;
		if (idx == 0u) {
			p = r3 + r0;
		} else if (idx == 1u) {
			p = r3 - r0;
		} else if (idx == 2u) {
			p = r3 + r1;
		} else if (idx == 3u) {
			p = r3 - r1;
		} else if (idx == 4u) {
			p = r2;
		} else {
			p = r3 - r2;
		}
		float len = length(p.xyz);
		s_frustum_planes[idx] = (len > 1e-6) ? (p / len) : vec4(0.0, 0.0, 0.0, 1.0);
	}
	memoryBarrierShared();
	barrier();
}

bool vgeo_sphere_in_frustum(vec3 p_center, float p_radius) {
	for (int i = 0; i < 6; i++) {
		vec4 p = s_frustum_planes[i];
		if ((dot(p.xyz, p_center) + p.w) < -p_radius) {
			return false;
		}
	}
	return true;
}

float vgeo_project_lod_error(vec3 p_world_center, float p_world_radius, float p_world_error, vec3 p_cam_pos, float p_proj_scale_y) {
	if (p_world_error <= 0.0) {
		return 0.0;
	}
	if (p_world_error >= 5e29) {
		return 1e30;
	}
	float dist = length(p_world_center - p_cam_pos) - p_world_radius;
	if (dist <= 1e-4) {
		return 1e30;
	}
	return (p_world_error * p_proj_scale_y) / dist;
}

float vgeo_estimate_max_tri_px(MeshletDesc p_meshlet, MeshletInstanceDesc p_inst, vec3 p_world_center, float p_world_radius) {
	vec4 clip = params.view_proj * vec4(p_world_center, 1.0);
	if (clip.w <= p_world_radius + 1e-4) {
		return params.viewport_and_thresh.z + 1024.0;
	}

	float cluster_diameter_px = (2.0 * p_world_radius * params.viewport_and_thresh.w) / clip.w;
	float tri_sqrt = sqrt(max(float(p_meshlet.triangle_count), 1.0));
	return cluster_diameter_px / max(tri_sqrt * 0.5, 1.0);
}

void vgeo_record_drawn_stats(MeshletDesc p_meshlet, vec3 p_world_center, float p_world_radius, bool p_collect_stats) {
	if (!p_collect_stats) {
		return;
	}
	atomicAdd(hw_draw_count.stat_drawn, 1u);
	atomicAdd(hw_draw_count.stat_triangles_drawn, p_meshlet.triangle_count);
	vec4 clip = params.view_proj * vec4(p_world_center, 1.0);
	if (clip.w > p_world_radius + 1e-4) {
		float cluster_diameter_px = (2.0 * p_world_radius * params.viewport_and_thresh.w) / clip.w;
		if (cluster_diameter_px < 8.0) {
			atomicAdd(hw_draw_count.stat_sw_cand_clusters_lt8px, 1u);
		}
		float tri_sqrt = sqrt(max(float(p_meshlet.triangle_count), 1.0));
		float est_tri_px = cluster_diameter_px / max(tri_sqrt * 0.5, 1.0);
		if (est_tri_px < 1.0) {
			atomicAdd(hw_draw_count.stat_sw_cand_tris_lt1px, p_meshlet.triangle_count);
			atomicAdd(hw_draw_count.stat_sw_cand_clusters_tri_lt1px, 1u);
		}
	}
}

bool vgeo_is_hidden(vec3 p_world_center, float p_world_radius) {
	if (hiz_ubo.size_mips.z < 0.5) {
		return false;
	}
	vec2 uv_min = vec2(1e9);
	vec2 uv_max = vec2(-1e9);
	float nearest_z = 0.0;
	vec4 center = hiz_ubo.view_proj * vec4(p_world_center, 1.0);
	vec4 dx = hiz_ubo.view_proj[0] * p_world_radius;
	vec4 dy = hiz_ubo.view_proj[1] * p_world_radius;
	vec4 dz = hiz_ubo.view_proj[2] * p_world_radius;
	for (int i = 0; i < 8; i++) {
		vec4 corner = center + (((i & 1) != 0) ? dx : -dx) + (((i & 2) != 0) ? dy : -dy) + (((i & 4) != 0) ? dz : -dz);
		if (corner.w <= 1e-4) {
			return false;
		}
		vec3 ndc = corner.xyz / corner.w;
		uv_min = min(uv_min, ndc.xy * 0.5 + 0.5);
		uv_max = max(uv_max, ndc.xy * 0.5 + 0.5);
		nearest_z = max(nearest_z, ndc.z);
	}
	if (nearest_z >= 1.0) {
		return false;
	}
	uv_min = clamp(uv_min, vec2(0.0), vec2(1.0));
	uv_max = clamp(uv_max, vec2(0.0), vec2(1.0));
	vec2 rect_px = (uv_max - uv_min) * hiz_ubo.size_mips.xy;
	float mip = clamp(ceil(log2(max(max(rect_px.x, rect_px.y), 1.0))), 0.0, hiz_ubo.size_mips.z - 1.0);
	float farthest = min(
			min(textureLod(hiz_pyramid, uv_min, mip).g, textureLod(hiz_pyramid, vec2(uv_max.x, uv_min.y), mip).g),
			min(textureLod(hiz_pyramid, vec2(uv_min.x, uv_max.y), mip).g, textureLod(hiz_pyramid, uv_max, mip).g));
	return nearest_z < farthest * 0.9999;
}

void vgeo_draw_cluster(VisbufClusterRef p_cref, MeshletDesc p_meshlet, MeshletInstanceDesc p_inst, vec3 p_world_center, float p_world_radius) {
	bool collect_stats = (params.flags & FLAG_COLLECT_STATS) != 0u;
	bool second_look = (params.flags & FLAG_SECOND_LOOK) != 0u;
	uint slot = atomicAdd(hw_draw_count.slot_count, 1u);
	if (slot >= params.max_hw_draws) {
		if (collect_stats) {
			atomicAdd(hw_draw_count.stat_draws_refused_full, 1u);
		}
		return;
	}
	p_cref.visible_cluster_id = slot;
	visible_clusters.clusters[slot] = p_cref;
	vgeo_record_drawn_stats(p_meshlet, p_world_center, p_world_radius, collect_stats);

	uint hw_flags = uint(p_inst.scale_and_flags.w + 0.5);
	if ((params.flags & FLAG_SW_RASTER) != 0u && (hw_flags & 3u) == 0u && vgeo_estimate_max_tri_px(p_meshlet, p_inst, p_world_center, p_world_radius) <= params.viewport_and_thresh.z) {
		uint dst = atomicAdd(sw_dispatch.cmd.x, 1u);
		sw_queue.cluster_slots[dst] = slot;
		return;
	}

	bool double_sided = p_inst.scale_and_flags.y > 0.5;
	HwIndirectDrawCmd draw_cmd;
	draw_cmd.vertex_count = p_meshlet.triangle_count * (double_sided ? 6u : 3u);
	draw_cmd.instance_count = 1u;
	draw_cmd.first_vertex = 0u;
	draw_cmd.first_instance = slot;
	bool needs_discard = p_inst.scale_and_flags.z < 0.999 || (hw_flags & 1u) != 0u;
	uint first_draw = second_look ? params.max_hw_draws : 0u;
	if ((params.flags & FLAG_SPLIT_ALPHA) != 0u && needs_discard) {
		uint idx = second_look ? atomicAdd(hw_draw_count.second_alpha_count, 1u) : atomicAdd(hw_draw_count.alpha_count, 1u);
		hw_alpha_draws.draws[first_draw + idx] = draw_cmd;
	} else {
		uint idx = second_look ? atomicAdd(hw_draw_count.second_count, 1u) : atomicAdd(hw_draw_count.count, 1u);
		hw_draws.draws[first_draw + idx] = draw_cmd;
	}
}

void vgeo_look_again(VisbufClusterRef p_cref) {
	MeshletDesc m = meshlet_descs.meshlets[p_cref.meshlet_index];
	MeshletInstanceDesc inst = instance_descs.instances[p_cref.instance_index];
	vec3 world_center = (inst.model_matrix * vec4(m.bound_sphere.xyz, 1.0)).xyz;
	float world_radius = m.bound_sphere.w * max(inst.scale_and_flags.x, 1e-4);
	if (vgeo_is_hidden(world_center, world_radius)) {
		if ((params.flags & FLAG_COLLECT_STATS) != 0u) {
			atomicAdd(hw_draw_count.stat_dropped_hiz, 1u);
		}
		return;
	}
	vgeo_draw_cluster(p_cref, m, inst, world_center, world_radius);
}

void vgeo_process_cluster(VisbufClusterRef p_cref, MeshletDesc m, MeshletInstanceDesc inst) {
	if (m.triangle_count == 0u) {
		return;
	}
	bool collect_stats = (params.flags & FLAG_COLLECT_STATS) != 0u;
	if (collect_stats) {
		atomicAdd(hw_draw_count.stat_submitted, 1u);
	}

	float inst_scale = max(inst.scale_and_flags.x, 1e-4);
	float lod_error_px = params.camera_pos.w;
	bool chosen;
	if (lod_error_px <= 0.0) {
		chosen = m.lod_error <= 0.0;
	} else {
		vec3 self_center = (inst.model_matrix * vec4(m.lod_bounds.xyz, 1.0)).xyz;
		vec3 parent_center = (inst.model_matrix * vec4(m.parent_lod_bounds.xyz, 1.0)).xyz;
		chosen = vgeo_project_lod_error(self_center, m.lod_bounds.w * inst_scale, m.lod_error * inst_scale, params.camera_pos.xyz, params.viewport_and_thresh.w) <= lod_error_px &&
				vgeo_project_lod_error(parent_center, m.parent_lod_bounds.w * inst_scale, m.parent_error * inst_scale, params.camera_pos.xyz, params.viewport_and_thresh.w) > lod_error_px;
	}
	if (!chosen) {
		if (collect_stats) {
			atomicAdd(hw_draw_count.stat_dropped_lod, 1u);
		}
		return;
	}

	vec3 world_center = (inst.model_matrix * vec4(m.bound_sphere.xyz, 1.0)).xyz;
	float world_radius = m.bound_sphere.w * inst_scale;
	if (!vgeo_sphere_in_frustum(world_center, world_radius * 1.25 + 1.0)) {
		if (collect_stats) {
			atomicAdd(hw_draw_count.stat_dropped_frustum, 1u);
		}
		return;
	}

	if (vgeo_is_hidden(world_center, world_radius)) {
		uint idx = atomicAdd(hw_draw_count.recheck_count, 1u);
		if (idx < params.max_hw_draws) {
			recheck.clusters[idx] = p_cref;
			if ((idx & 63u) == 0u) {
				atomicAdd(recheck_dispatch.x, 1u);
			}
			return;
		}
	}
	vgeo_draw_cluster(p_cref, m, inst, world_center, world_radius);
}

void vgeo_init_surface(VisbufClusterRef p_surface) {
	if (gl_LocalInvocationID.x == 0u) {
		vec4 sphere = meshlet_descs.meshlets[p_surface.meshlet_index].surface_sphere;
		MeshletInstanceDesc inst = instance_descs.instances[p_surface.instance_index];
		float inst_scale = max(inst.scale_and_flags.x, 1e-4);
		vec3 center = (inst.model_matrix * vec4(sphere.xyz, 1.0)).xyz;
		float radius = sphere.w * inst_scale;
		s_surface_in_view = vgeo_sphere_in_frustum(center, radius * 1.25 + 1.0);
		float nearest = length(center - params.camera_pos.xyz) - radius;
		s_min_parent_error = max(params.camera_pos.w * nearest * 0.999 / (params.viewport_and_thresh.w * inst_scale), 0.0);
	}
	memoryBarrierShared();
	barrier();
}

void main() {
	if ((params.flags & FLAG_SECOND_LOOK) != 0u) {
		uint idx = gl_GlobalInvocationID.x;
		if (idx < min(hw_draw_count.recheck_count, params.max_hw_draws)) {
			vgeo_look_again(recheck.clusters[idx]);
		}
		return;
	}

	vgeo_init_frustum_planes();
	uint surf_idx = min(gl_WorkGroupID.x, params.surface_count - 1u);
	VisbufClusterRef s = live_surfaces.surfaces[surf_idx];
	vgeo_init_surface(s);
	if (!s_surface_in_view) {
		return;
	}
	uint m_cnt = s.visible_cluster_id;
	MeshletInstanceDesc inst = instance_descs.instances[s.instance_index];
	for (uint m = gl_LocalInvocationID.x; m < m_cnt; m += 64u) {
		VisbufClusterRef cref;
		cref.meshlet_index = s.meshlet_index + m;
		cref.instance_index = s.instance_index;
		cref.visible_cluster_id = 0u;
		cref.material_id = s.material_id;
		MeshletDesc desc = meshlet_descs.meshlets[cref.meshlet_index];
		if (desc.parent_error < s_min_parent_error) {
			break;
		}
		vgeo_process_cluster(cref, desc, inst);
	}
}
