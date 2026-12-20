#[compute]

#version 450

#VERSION_DEFINES

#include "vgeo_visbuf_inc.glsl"

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer VisibleClustersBuffer {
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
	uint pad1;
	uint pad2;
} hw_draw_count;

layout(push_constant, std430) uniform Params {
	mat4 view_proj;
	vec4 viewport_and_thresh;
	vec4 camera_pos;
	uint visible_cluster_count;
	uint max_sw_clusters;
	uint max_hw_draws;
	uint flags;
} params;

bool vgeo_sphere_in_frustum(vec3 p_center, float p_radius) {
	vec4 r0 = vec4(params.view_proj[0][0], params.view_proj[1][0], params.view_proj[2][0], params.view_proj[3][0]);
	vec4 r1 = vec4(params.view_proj[0][1], params.view_proj[1][1], params.view_proj[2][1], params.view_proj[3][1]);
	vec4 r2 = vec4(params.view_proj[0][2], params.view_proj[1][2], params.view_proj[2][2], params.view_proj[3][2]);
	vec4 r3 = vec4(params.view_proj[0][3], params.view_proj[1][3], params.view_proj[2][3], params.view_proj[3][3]);
	vec4 planes[6];
	planes[0] = r3 + r0;
	planes[1] = r3 - r0;
	planes[2] = r3 + r1;
	planes[3] = r3 - r1;
	planes[4] = r2;
	planes[5] = r3 - r2;
	for (int i = 0; i < 6; i++) {
		float len = length(planes[i].xyz);
		if (len > 1e-6 && (dot(planes[i].xyz, p_center) + planes[i].w) < -p_radius * len) {
			return false;
		}
	}
	return true;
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

void main() {
	uint slot = gl_GlobalInvocationID.x;
	if (slot >= params.visible_cluster_count) {
		return;
	}

	VisbufClusterRef cref = visible_clusters.clusters[slot];
	MeshletDesc m = meshlet_descs.meshlets[cref.meshlet_index];
	if (m.triangle_count == 0u || m.vertex_count == 0u) {
		return;
	}

	MeshletInstanceDesc inst = instance_descs.instances[cref.instance_index];
	vec3 world_center = (inst.model_matrix * vec4(m.bound_sphere.xyz, 1.0)).xyz;
	float world_radius = m.bound_sphere.w * max(inst.scale_and_flags.x, 1e-4);
	if (!vgeo_sphere_in_frustum(world_center, world_radius)) {
		return;
	}

	bool sw_enabled = (params.flags & 1u) != 0u;
	bool double_sided = inst.scale_and_flags.y > 0.5;
	bool alpha_clip = inst.scale_and_flags.w > 0.5;
	if (!double_sided && m.normal_cone.w < 0.999) {
		mat3 m3 = mat3(inst.model_matrix);
		if (determinant(m3) > 0.0) {
			vec3 world_axis = normalize(m3 * m.normal_cone.xyz);
			vec3 to_center = world_center - params.camera_pos.xyz;
			float dist = length(to_center);
			if (dot(to_center, world_axis) >= m.normal_cone.w * dist + world_radius) {
				return;
			}
		}
	}
	bool fits_sw_limits = (m.vertex_count <= VGEO_VISBUF_MAX_VERTICES) && (m.triangle_count <= VGEO_VISBUF_MAX_TRIANGLES);
	float est_tri_px = vgeo_estimate_max_tri_px(m, inst, world_center, world_radius);

	if (sw_enabled && !alpha_clip && fits_sw_limits && est_tri_px <= params.viewport_and_thresh.z) {
		uint dst = atomicAdd(sw_dispatch.cmd.x, 1u);
		if (dst < params.max_sw_clusters) {
			sw_queue.cluster_slots[dst] = slot;
		}
		return;
	}

	uint hw_idx = atomicAdd(hw_draw_count.count, 1u);
	if (hw_idx < params.max_hw_draws) {
		HwIndirectDrawCmd draw_cmd;
		draw_cmd.vertex_count = m.triangle_count * (double_sided ? 6u : 3u);
		draw_cmd.instance_count = 1u;
		draw_cmd.first_vertex = 0u;
		draw_cmd.first_instance = slot;
		hw_draws.draws[hw_idx] = draw_cmd;
	}
}
