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
	uint pad0;
	uint alpha_count;
	uint pad2;
} hw_draw_count;

layout(set = 0, binding = 7) uniform sampler2D hiz_pyramid;

layout(set = 0, binding = 8, std140) uniform ClassifyHizUBO {
	mat4 prev_view_proj;
	vec4 hiz_size_mips;
} hiz_ubo;

layout(set = 0, binding = 9, std430) readonly buffer LiveSurfacesBuffer {
	VisbufClusterRef surfaces[];
} live_surfaces;

layout(set = 0, binding = 10, std430) writeonly buffer HwAlphaIndirectDrawBuffer {
	HwIndirectDrawCmd draws[];
} hw_alpha_draws;

layout(push_constant, std430) uniform Params {
	mat4 view_proj;
	vec4 viewport_and_thresh;
	vec4 camera_pos;
	uint visible_cluster_count;
	uint max_sw_clusters;
	uint max_hw_draws;
	uint flags;
} params;

shared vec4 s_frustum_planes[6];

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
		float len_sq = dot(p.xyz, p.xyz);
		s_frustum_planes[idx] = (len_sq > 1e-12) ? (p * inversesqrt(len_sq)) : vec4(0.0, 0.0, 0.0, 1.0);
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

float vgeo_estimate_max_tri_px(MeshletDesc p_meshlet, vec3 p_world_center, float p_world_radius) {
	float clip_w = params.view_proj[0][3] * p_world_center.x + params.view_proj[1][3] * p_world_center.y + params.view_proj[2][3] * p_world_center.z + params.view_proj[3][3];
	if (clip_w <= p_world_radius + 1e-4) {
		return params.viewport_and_thresh.z + 1024.0;
	}

	float cluster_diameter_px = (2.0 * p_world_radius * params.viewport_and_thresh.w) / clip_w;
	return cluster_diameter_px * min(2.0 * inversesqrt(max(float(p_meshlet.triangle_count), 1.0)), 1.0);
}

void process_cluster(VisbufClusterRef cref, MeshletInstanceDesc inst, bool p_write_out) {
	MeshletDesc m = meshlet_descs.meshlets[cref.meshlet_index];
	if (m.triangle_count == 0u || m.vertex_count == 0u) {
		return;
	}

	float inst_scale = max(inst.scale_and_flags.x, 1e-4);
	float lod_error_px = params.camera_pos.w;
	if (lod_error_px <= 0.0) {
		if (m.lod_error > 0.0) {
			return;
		}
	} else {
		if (m.lod_error > 0.0) {
			vec3 self_wcenter = (inst.model_matrix * vec4(m.lod_bounds.xyz, 1.0)).xyz;
			float self_px = vgeo_project_lod_error(self_wcenter, m.lod_bounds.w * inst_scale, m.lod_error * inst_scale, params.camera_pos.xyz, params.viewport_and_thresh.w);
			if (self_px > lod_error_px) {
				return;
			}
		}
		float parent_world_error = m.parent_error * inst_scale;
		if (parent_world_error < 5e29) {
			vec3 parent_wcenter = (inst.model_matrix * vec4(m.parent_lod_bounds.xyz, 1.0)).xyz;
			float parent_px = vgeo_project_lod_error(parent_wcenter, m.parent_lod_bounds.w * inst_scale, parent_world_error, params.camera_pos.xyz, params.viewport_and_thresh.w);
			if (parent_px <= lod_error_px) {
				return;
			}
		}
	}

	vec3 world_center = (inst.model_matrix * vec4(m.bound_sphere.xyz, 1.0)).xyz;
	float world_radius = m.bound_sphere.w * inst_scale;
	if (!vgeo_sphere_in_frustum(world_center, world_radius)) {
		return;
	}

	bool double_sided = inst.scale_and_flags.y > 0.5;
	if (!double_sided && m.normal_cone.w < 0.999) {
		mat3 m3 = mat3(inst.model_matrix);
		vec3 c0 = cross(m3[1], m3[2]);
		if (dot(m3[0], c0) > 0.0) {
			vec3 c1 = cross(m3[2], m3[0]);
			vec3 c2 = cross(m3[0], m3[1]);
			vec3 world_axis = normalize(c0 * m.normal_cone.x + c1 * m.normal_cone.y + c2 * m.normal_cone.z);
			vec3 to_center = world_center - params.camera_pos.xyz;
			float dist = length(to_center);
			if (dot(to_center, world_axis) >= m.normal_cone.w * dist + world_radius) {
				return;
			}
		}
	}

	if (hiz_ubo.hiz_size_mips.z > 0.5) {
		vec2 ndc_min = vec2(1e9);
		vec2 ndc_max = vec2(-1e9);
		float max_z = 0.0;
		bool all_front = true;
		vec4 c0 = hiz_ubo.prev_view_proj * vec4(world_center, 1.0);
		vec4 dx = hiz_ubo.prev_view_proj[0] * world_radius;
		vec4 dy = hiz_ubo.prev_view_proj[1] * world_radius;
		vec4 dz = hiz_ubo.prev_view_proj[2] * world_radius;
		for (int cx = -1; cx <= 1; cx += 2) {
			vec4 px = c0 + float(cx) * dx;
			for (int cy = -1; cy <= 1; cy += 2) {
				vec4 pxy = px + float(cy) * dy;
				for (int cz = -1; cz <= 1; cz += 2) {
					vec4 pc = pxy + float(cz) * dz;
					if (pc.w <= 1e-4) {
						all_front = false;
						break;
					}
					float inv_w = 1.0 / pc.w;
					vec2 ndc_xy = pc.xy * inv_w;
					ndc_min = min(ndc_min, ndc_xy);
					ndc_max = max(ndc_max, ndc_xy);
					max_z = max(max_z, pc.z * inv_w);
				}
				if (!all_front) {
					break;
				}
			}
			if (!all_front) {
				break;
			}
		}
		vec2 uv_min = ndc_min * 0.5 + 0.5;
		vec2 uv_max = ndc_max * 0.5 + 0.5;
		if (all_front && uv_min.x > 0.01 && uv_min.y > 0.01 && uv_max.x < 0.99 && uv_max.y < 0.99 && max_z < 1.0) {
			vec2 rect_px = (uv_max - uv_min) * hiz_ubo.hiz_size_mips.xy;
			float mip = clamp(ceil(log2(max(max(rect_px.x, rect_px.y), 1.0))), 0.0, hiz_ubo.hiz_size_mips.z - 1.0);
			float z00 = textureLod(hiz_pyramid, vec2(uv_min.x, uv_min.y), mip).g;
			float z10 = textureLod(hiz_pyramid, vec2(uv_max.x, uv_min.y), mip).g;
			float z01 = textureLod(hiz_pyramid, vec2(uv_min.x, uv_max.y), mip).g;
			float z11 = textureLod(hiz_pyramid, vec2(uv_max.x, uv_max.y), mip).g;
			float occ_z = min(min(z00, z10), min(z01, z11));
			if (max_z < occ_z - 1e-4) {
				return;
			}
		}
	}

	bool sw_enabled = (params.flags & 1u) != 0u;
	bool split_earlyz = (params.flags & 4u) != 0u;
	bool needs_discard = (inst.scale_and_flags.z < 0.999) || ((uint(inst.scale_and_flags.w + 0.5) & 1u) != 0u);
	if (!sw_enabled && p_write_out) {
		if (split_earlyz && needs_discard) {
			uint aidx = atomicAdd(hw_draw_count.alpha_count, 1u);
			if (aidx < params.max_hw_draws) {
				uint out_slot = params.max_hw_draws - 1u - aidx;
				cref.visible_cluster_id = out_slot;
				visible_clusters.clusters[out_slot] = cref;
				HwIndirectDrawCmd draw_cmd;
				draw_cmd.vertex_count = m.triangle_count * (double_sided ? 6u : 3u);
				draw_cmd.instance_count = 1u;
				draw_cmd.first_vertex = 0u;
				draw_cmd.first_instance = out_slot;
				hw_alpha_draws.draws[aidx] = draw_cmd;
			}
		} else {
			uint hw_idx = atomicAdd(hw_draw_count.count, 1u);
			if (hw_idx < params.max_hw_draws) {
				cref.visible_cluster_id = hw_idx;
				visible_clusters.clusters[hw_idx] = cref;
				HwIndirectDrawCmd draw_cmd;
				draw_cmd.vertex_count = m.triangle_count * (double_sided ? 6u : 3u);
				draw_cmd.instance_count = 1u;
				draw_cmd.first_vertex = 0u;
				draw_cmd.first_instance = hw_idx;
				hw_draws.draws[hw_idx] = draw_cmd;
			}
		}
		return;
	}

	uint out_slot = cref.visible_cluster_id;
	if (p_write_out) {
		out_slot = atomicAdd(hw_draw_count.pad0, 1u);
		if (out_slot >= params.max_hw_draws) {
			return;
		}
		cref.visible_cluster_id = out_slot;
		visible_clusters.clusters[out_slot] = cref;
	}

	bool force_hw = (uint(inst.scale_and_flags.w + 0.5) & 3u) != 0u;
	bool fits_sw_limits = (m.vertex_count <= VGEO_VISBUF_MAX_VERTICES) && (m.triangle_count <= VGEO_VISBUF_MAX_TRIANGLES);
	if (sw_enabled && !force_hw && fits_sw_limits) {
		float est_tri_px = vgeo_estimate_max_tri_px(m, world_center, world_radius);
		if (est_tri_px <= params.viewport_and_thresh.z) {
			uint dst = atomicAdd(sw_dispatch.cmd.x, 1u);
			if (dst < params.max_sw_clusters) {
				sw_queue.cluster_slots[dst] = out_slot;
			}
			return;
		}
	}

	if (split_earlyz && needs_discard) {
		uint aidx = atomicAdd(hw_draw_count.alpha_count, 1u);
		if (aidx < params.max_hw_draws) {
			HwIndirectDrawCmd draw_cmd;
			draw_cmd.vertex_count = m.triangle_count * (double_sided ? 6u : 3u);
			draw_cmd.instance_count = 1u;
			draw_cmd.first_vertex = 0u;
			draw_cmd.first_instance = out_slot;
			hw_alpha_draws.draws[aidx] = draw_cmd;
		}
		return;
	}

	uint hw_idx = atomicAdd(hw_draw_count.count, 1u);
	if (hw_idx < params.max_hw_draws) {
		HwIndirectDrawCmd draw_cmd;
		draw_cmd.vertex_count = m.triangle_count * (double_sided ? 6u : 3u);
		draw_cmd.instance_count = 1u;
		draw_cmd.first_vertex = 0u;
		draw_cmd.first_instance = out_slot;
		hw_draws.draws[hw_idx] = draw_cmd;
	}
}

void main() {
	vgeo_init_frustum_planes();
	if ((params.flags & 2u) != 0u) {
		uint surf_idx = gl_WorkGroupID.x;
		if (surf_idx >= params.visible_cluster_count) {
			return;
		}
		VisbufClusterRef s = live_surfaces.surfaces[surf_idx];
		MeshletInstanceDesc inst = instance_descs.instances[s.instance_index];
		uint m_cnt = s.visible_cluster_id;
		for (uint m = gl_LocalInvocationID.x; m < m_cnt; m += 64u) {
			VisbufClusterRef cref;
			cref.meshlet_index = s.meshlet_index + m;
			cref.instance_index = s.instance_index;
			cref.visible_cluster_id = 0u;
			cref.material_id = s.material_id;
			process_cluster(cref, inst, true);
		}
		return;
	}

	uint slot = gl_GlobalInvocationID.x;
	if (slot >= params.visible_cluster_count) {
		return;
	}
	VisbufClusterRef cref = visible_clusters.clusters[slot];
	process_cluster(cref, instance_descs.instances[cref.instance_index], false);
}
