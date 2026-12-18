#[task]

#version 460
#extension GL_EXT_mesh_shader : require

#VERSION_DEFINES

#include "meshlet_common_inc.glsl"

layout(local_size_x = VGEO_TASK_GROUP_SIZE, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 1, std430) readonly buffer MeshletGroupsBuffer {
	MeshletGroupDesc groups[];
};

layout(set = 0, binding = 2, std430) readonly buffer MeshletsBuffer {
	MeshletDesc meshlets[];
};

layout(set = 0, binding = 3, std430) readonly buffer InstancesBuffer {
	MeshletInstanceDesc instances[];
};

layout(set = 0, binding = 4) uniform sampler2D hiz_pyramid;

layout(push_constant, std430) uniform PushConstants {
	uint base_group_offset;
	uint max_groups;
	uint pad0;
	uint pad1;
} pc;

taskPayloadSharedEXT MeshletTaskPayload payload;
shared uint s_surviving_count;

void main() {
	uint group_idx = pc.base_group_offset + gl_WorkGroupID.x;
	uint lane_idx = gl_LocalInvocationID.x;

	if (lane_idx == 0u) {
		s_surviving_count = 0u;
	}
	barrier();

	if (group_idx >= pc.max_groups) {
		if (lane_idx == 0u) {
			EmitMeshTasksEXT(0u, 1u, 1u);
		}
		return;
	}

	MeshletGroupDesc grp = groups[group_idx];
	MeshletInstanceDesc inst = instances[grp.instance_index];
	float world_scale = max(inst.scale_and_flags.x, 0.0001);

	bool visible = false;
	uint meshlet_idx = grp.first_meshlet + lane_idx;

	if (lane_idx < grp.meshlet_count) {
		MeshletDesc m = meshlets[meshlet_idx];
		vec3 world_center = (inst.model_matrix * vec4(m.bound_sphere.xyz, 1.0)).xyz;
		float world_radius = m.bound_sphere.w * world_scale;

		visible = true;

		if ((vgeo_frame.flags & VGEO_FLAG_ENABLE_DAG_CUT) != 0u) {
			float self_err = m.cone_apex_error.w * world_scale;
			float parent_err = m.parent_error * world_scale;
			visible = visible && vgeo_dag_cut_visible(world_center, self_err, parent_err, vgeo_frame.hiz_params.w);
		}

		if (visible && (vgeo_frame.flags & VGEO_FLAG_ENABLE_FRUSTUM_CULL) != 0u) {
			visible = vgeo_sphere_in_frustum(world_center, world_radius);
		}

		if (visible && (vgeo_frame.flags & VGEO_FLAG_ENABLE_CONE_CULL) != 0u) {
			vec3 world_axis = normalize(mat3(inst.model_matrix) * m.normal_cone.xyz);
			visible = !vgeo_cone_backface_culled(world_center, world_radius, world_axis, m.normal_cone.w);
		}

		if (visible && (vgeo_frame.flags & VGEO_FLAG_ENABLE_HIZ_CULL) != 0u) {
			visible = !vgeo_hiz_sphere_occluded(world_center, world_radius, hiz_pyramid);
		}
	}

	if (visible) {
		uint out_slot = atomicAdd(s_surviving_count, 1u);
		payload.meshlet_indices[out_slot] = meshlet_idx;
	}
	barrier();

	if (lane_idx == 0u) {
		payload.instance_index = grp.instance_index;
		payload.meshlet_count = s_surviving_count;
	}
	barrier();
	EmitMeshTasksEXT(s_surviving_count, 1u, 1u);
}
