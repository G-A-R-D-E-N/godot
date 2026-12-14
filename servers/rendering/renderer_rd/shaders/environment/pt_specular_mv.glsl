#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform texture2D depth_tex;
layout(set = 0, binding = 1) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 2) uniform texture2D hit_distance_tex;
layout(set = 0, binding = 3) uniform sampler nearest_sampler;
layout(rg16f, set = 0, binding = 4) uniform restrict writeonly image2D out_specular_mv;

layout(set = 0, binding = 5, std140) uniform PtSpecularMvParams {
	mat4 inv_proj;
	mat4 inv_view;
	mat4 prev_view_proj;
	vec2 inv_size;
	uint width;
	uint height;
	uint has_hit_distance;
	uint pad0;
	uint pad1;
	uint pad2;
}
params;

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;
	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	if (depth <= 1e-6 || depth >= 1.0 - 1e-6) {
		imageStore(out_specular_mv, px, vec4(0.0));
		return;
	}

	vec4 clip_pos = vec4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
	vec4 view_h = params.inv_proj * clip_pos;
	if (abs(view_h.w) < 1e-6) {
		imageStore(out_specular_mv, px, vec4(0.0));
		return;
	}
	vec3 view_pos = view_h.xyz / view_h.w;
	vec3 world_pos = (params.inv_view * vec4(view_pos, 1.0)).xyz;
	vec3 cam_pos = params.inv_view[3].xyz;
	vec3 cam_fwd = normalize(-params.inv_view[2].xyz);
	vec3 to_hit = world_pos - cam_pos;
	float primary_dist = length(to_hit);
	bool is_ortho = abs(params.inv_proj[2][3]) < 1e-6;
	vec3 view_dir = is_ortho ? cam_fwd : (primary_dist > 1e-5 ? (to_hit / primary_dist) : cam_fwd);

	float hit_dist = 0.0;
	if (params.has_hit_distance != 0u) {
		float raw_hd = textureLod(sampler2D(hit_distance_tex, nearest_sampler), uv, 0.0).r;
		if (!isnan(raw_hd) && !isinf(raw_hd) && raw_hd > 0.0) {
			hit_dist = (raw_hd >= 0.996) ? 512.0 : min(2.0 * raw_hd / max(1.0 - raw_hd, 1e-4), 512.0);
		}
	}

	vec4 nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0);
	float roughness = nr.a;
	if (roughness > 0.5) {
		roughness = 1.0 - roughness;
	}
	roughness = clamp(roughness / (127.0 / 255.0), 0.0, 1.0);
	float virtual_weight = is_ortho ? 0.0 : clamp(1.0 - roughness * roughness, 0.0, 1.0);
	vec3 virtual_pos = world_pos + view_dir * (hit_dist * virtual_weight);

	vec4 prev_clip = params.prev_view_proj * vec4(virtual_pos, 1.0);
	if (prev_clip.w <= 1e-6) {
		imageStore(out_specular_mv, px, vec4(0.0));
		return;
	}
	vec2 prev_uv = (prev_clip.xy / prev_clip.w) * 0.5 + 0.5;
	vec2 mv = prev_uv - uv;
	if (any(isnan(mv)) || any(isinf(mv))) {
		mv = vec2(0.0);
	}
	mv = clamp(mv, vec2(-2.0), vec2(2.0));
	imageStore(out_specular_mv, px, vec4(mv, 0.0, 0.0));
}
