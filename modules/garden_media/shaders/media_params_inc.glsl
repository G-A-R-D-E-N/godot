#ifndef MEDIA_PARAMS_INC_GLSL
#define MEDIA_PARAMS_INC_GLSL

#define MEDIA_LAMP_SLOTS 8u
#define MEDIA_LAMP_STRIDE 16u
#define MEDIA_LAMP_NONE 0xFFFFFFFFu
#define MEDIA_LAMP_SPOT 0x80000000u

layout(set = 0, binding = 13, std140) uniform Params {
	mat4 inv_projection;
	mat4 view_to_world;
	vec2 pixel_size;
	uvec2 screen_size;
	uvec4 atlas_bricks;
	vec4 atlas_inv_size;
	uint cluster_shift;
	uint cluster_width;
	uint cluster_type_size;
	uint max_cluster_element_count_div_32;
	float z_near;
	float z_far;
	uint frame;
	uint flags;
	float vol_fog_inv_length;
	float vol_fog_detail_spread;
	float aerial_inv_distance;
	float aerial_exposure;
	vec4 fog_light_color;
	float fog_height;
	float fog_height_density;
	float fog_depth_curve;
	float fog_depth_begin;
	float fog_depth_end;
	float emissive_exposure;
	float step_scale;
	float shadow_steps;
	vec4 ambient_flat;
	vec4 camera_world;
	uint max_steps;
	uint directional_light_count;
	float sun_scale;
	float area_scale;
	vec4 ambient_sky;
	vec4 sky_basis[3];
	uint lamp_rays;
	uint lamp_ray_samples;
	uint lamp_ray_budget;
	uint lamp_ray_refresh;
	float lamp_ray_bias;
	uint omni_count;
	uint spot_count;
	uint ms_grid;
	vec4 multi_scatter;
	uvec4 march_low;
	float march_depth_sharpness;
	float march_edge_similarity;
	float lamp_cull;
	float surfel_range;
	float lamp_min_radius;
	uint lamp_segment_nodes;
	uint detail_config;
	float display_exposure;
}
params;

vec3 media_box_relative(MediaViewInstance p_vi, vec3 p_box) {
	vec4 b = vec4(p_box, 1.0);
	return vec3(dot(p_vi.box_to_relative_x, b), dot(p_vi.box_to_relative_y, b), dot(p_vi.box_to_relative_z, b));
}

uvec3 media_sub_coord(uint p_sub) {
	return uvec3(p_sub, p_sub >> 1u, p_sub >> 2u) & 1u;
}

#endif
