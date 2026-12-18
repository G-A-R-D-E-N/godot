#define VGEO_TASK_GROUP_SIZE 32u
#define VGEO_MESH_GROUP_SIZE 32u
#define VGEO_MAX_MESHLET_VERTICES 64u
#define VGEO_MAX_MESHLET_TRIANGLES 128u

#define VGEO_FLAG_ENABLE_FRUSTUM_CULL (1u << 0)
#define VGEO_FLAG_ENABLE_CONE_CULL (1u << 1)
#define VGEO_FLAG_ENABLE_HIZ_CULL (1u << 2)
#define VGEO_FLAG_ENABLE_DAG_CUT (1u << 3)
#define VGEO_FLAG_REVERSE_Z (1u << 4)
#define VGEO_FLAG_DEBUG_MESHLETS (1u << 5)

struct MeshletGroupDesc {
	vec4 bound_sphere;
	uint first_meshlet;
	uint meshlet_count;
	uint instance_index;
	uint pad0;
};

struct MeshletDesc {
	vec4 bound_sphere;
	vec4 normal_cone;
	vec4 cone_apex_error;
	uint vertex_offset;
	uint triangle_offset;
	uint vertex_count;
	uint triangle_count;
	float parent_error;
	uint material_id;
	uint page_id;
	uint pad0;
};

struct MeshletInstanceDesc {
	mat4 model_matrix;
	vec4 scale_and_flags;
};

struct ResidentVertex {
	vec4 position_u;
	vec4 normal_v;
};

struct MeshletTaskPayload {
	uint instance_index;
	uint meshlet_count;
	uint meshlet_indices[VGEO_TASK_GROUP_SIZE];
};

layout(set = 0, binding = 0, std140) uniform VgeoFrameUniforms {
	mat4 view_proj;
	vec4 frustum_planes[6];
	vec4 camera_pos_proj_scale;
	vec4 hiz_params;
	uint flags;
	uint group_count;
	uint pad0;
	uint pad1;
} vgeo_frame;

bool vgeo_sphere_in_frustum(vec3 p_center, float p_radius) {
	for (int i = 0; i < 6; i++) {
		vec4 plane = vgeo_frame.frustum_planes[i];
		if (dot(plane.xyz, p_center) + plane.w < -p_radius) {
			return false;
		}
	}
	return true;
}

bool vgeo_cone_backface_culled(vec3 p_world_center, float p_world_radius, vec3 p_world_axis, float p_cone_cutoff) {
	if (p_cone_cutoff >= 1.0) {
		return false;
	}
	vec3 view_vec = p_world_center - vgeo_frame.camera_pos_proj_scale.xyz;
	float dist = length(view_vec);
	if (dist <= p_world_radius) {
		return false;
	}
	return dot(view_vec, p_world_axis) >= p_cone_cutoff * dist + p_world_radius;
}

float vgeo_project_error_px(vec3 p_world_center, float p_world_error) {
	float dist = max(length(p_world_center - vgeo_frame.camera_pos_proj_scale.xyz), 0.001);
	return (p_world_error * vgeo_frame.camera_pos_proj_scale.w) / dist;
}

bool vgeo_dag_cut_visible(vec3 p_world_center, float p_self_error, float p_parent_error, float p_threshold_px) {
	float self_px = vgeo_project_error_px(p_world_center, p_self_error);
	float parent_px = vgeo_project_error_px(p_world_center, p_parent_error);
	return (self_px <= p_threshold_px) && (parent_px > p_threshold_px);
}

bool vgeo_hiz_sphere_occluded(vec3 p_world_center, float p_world_radius, sampler2D p_hiz_tex) {
	vec4 clip = vgeo_frame.view_proj * vec4(p_world_center, 1.0);
	if (clip.w <= p_world_radius) {
		return false;
	}

	vec3 ndc = clip.xyz / clip.w;
	vec2 uv = ndc.xy * 0.5 + 0.5;
	if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
		return false;
	}

	float screen_radius_px = (p_world_radius * vgeo_frame.camera_pos_proj_scale.w) / max(clip.w, 0.001);
	float mip = clamp(ceil(log2(max(screen_radius_px * 2.0, 1.0))), 0.0, vgeo_frame.hiz_params.z);
	float hiz_depth = textureLod(p_hiz_tex, uv, mip).r;

	float sphere_near_w = max(clip.w - p_world_radius, 0.001);
	float sphere_near_z = clamp(clip.z / sphere_near_w, 0.0, 1.0);

	if ((vgeo_frame.flags & VGEO_FLAG_REVERSE_Z) != 0u) {
		return sphere_near_z < hiz_depth;
	}
	return sphere_near_z > hiz_depth;
}
