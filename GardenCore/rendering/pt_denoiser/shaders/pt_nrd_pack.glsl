#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0, std140) uniform Params {
	mat4 inv_view_to_clip;
	mat4 view_to_world;
	mat4 clip_to_prev_clip;
	vec2 inv_size;
	uint width;
	uint height;
	float z_near;
	float z_far;
	float hit_dist_a;
	float hit_dist_b;
	float hit_dist_c;
	uint use_matrices;
	float pad0;
	float pad1;
}
params;

layout(set = 0, binding = 1) uniform sampler nearest_sampler;
layout(set = 0, binding = 2) uniform texture2D raw_diffuse_tex;
layout(set = 0, binding = 3) uniform texture2D raw_specular_tex;
layout(set = 0, binding = 4) uniform texture2D normal_roughness_tex;
layout(set = 0, binding = 5) uniform texture2D depth_tex;
layout(set = 0, binding = 6) uniform texture2D primary_mv_tex;
layout(set = 0, binding = 7, rgba16f) uniform restrict writeonly image2D out_nrd_diff;
layout(set = 0, binding = 8, rgba16f) uniform restrict writeonly image2D out_nrd_spec;
layout(set = 0, binding = 9, rgb10_a2) uniform restrict writeonly image2D out_nrd_nr;
layout(set = 0, binding = 10, r32f) uniform restrict writeonly image2D out_nrd_viewz;
layout(set = 0, binding = 11, rg16f) uniform restrict writeonly image2D out_nrd_mv;

vec3 decode_normal(vec3 p_enc) {
	vec3 n = p_enc * 2.0 - 1.0;
	float len = length(n);
	return len > 1e-4 ? (n / len) : vec3(0.0, 0.0, 1.0);
}

float decode_roughness(float p_enc) {
	float r = p_enc > 0.5 ? (1.0 - p_enc) : p_enc;
	return clamp(r / (127.0 / 255.0), 0.0, 1.0);
}

vec3 linear_to_ycocg(vec3 p_c) {
	float y = dot(p_c, vec3(0.25, 0.5, 0.25));
	float co = dot(p_c, vec3(0.5, 0.0, -0.5));
	float cg = dot(p_c, vec3(-0.25, 0.5, -0.25));
	return vec3(y, co, cg);
}

vec4 encode_nrd_nr1010102(vec3 p_n, float p_roughness) {
	vec3 n = p_n / max(abs(p_n.x) + abs(p_n.y) + abs(p_n.z), 1e-6);
	vec3 r;
	r.y = n.y * 0.5 + 0.5;
	r.x = n.x * 0.5 + r.y;
	r.y -= n.x * 0.5;
	float rough = max(p_roughness, 1.5 / 512.0);
	float s = n.z < 0.0 ? -rough : rough;
	r.z = s * 0.5 + 0.5;
	return vec4(clamp(r, 0.0, 1.0), 0.0);
}

vec3 sanitize_rgb(vec3 p_c) {
	if (any(isnan(p_c)) || any(isinf(p_c))) {
		return vec3(0.0);
	}
	return clamp(p_c, vec3(0.0), vec3(65504.0));
}

float nrd_hit_dist_norm(float p_view_z, float p_roughness) {
	float f = 1.0 - exp2(-200.0 * p_roughness * p_roughness);
	float smc = f * sqrt(clamp(p_roughness, 0.0, 1.0));
	return max((params.hit_dist_a + abs(p_view_z) * params.hit_dist_b) * mix(params.hit_dist_c, 1.0, smc), 1e-3);
}

void main() {
	uvec2 gid = gl_GlobalInvocationID.xy;
	if (gid.x >= params.width || gid.y >= params.height) {
		return;
	}
	ivec2 px = ivec2(gid);
	vec2 uv = (vec2(gid) + 0.5) * params.inv_size;

	float depth = textureLod(sampler2D(depth_tex, nearest_sampler), uv, 0.0).r;
	bool depth_ok = !isnan(depth) && !isinf(depth);
	float view_z = 600000.0;
	if (depth_ok && depth > 1e-6) {
		if (params.use_matrices != 0u) {
			// Works for perspective and orthographic cameras alike in reverse-Z [0, 1] clip space.
			vec4 view_h = params.inv_view_to_clip * vec4(uv * 2.0 - 1.0, depth, 1.0);
			if (abs(view_h.w) > 1e-8) {
				view_z = max(-view_h.z / view_h.w, 1e-4);
			}
		} else {
			view_z = (params.z_near * params.z_far) / max(params.z_near + depth * (params.z_far - params.z_near), 1e-6);
		}
	}

	vec4 nr = textureLod(sampler2D(normal_roughness_tex, nearest_sampler), uv, 0.0);
	vec3 normal = decode_normal(nr.xyz);
	if (params.use_matrices != 0u) {
		// Forward+ stores view-space normals; NRD expects world space.
		normal = normalize(mat3(params.view_to_world) * normal);
	}
	float roughness = decode_roughness(nr.a);

	vec4 diff = textureLod(sampler2D(raw_diffuse_tex, nearest_sampler), uv, 0.0);
	vec4 spec = textureLod(sampler2D(raw_specular_tex, nearest_sampler), uv, 0.0);
	float diff_hit = clamp(diff.a / nrd_hit_dist_norm(view_z, 1.0), 0.0, 1.0);
	float spec_hit = clamp(spec.a / nrd_hit_dist_norm(view_z, roughness), 0.0, 1.0);

	vec2 mv = textureLod(sampler2D(primary_mv_tex, nearest_sampler), uv, 0.0).xy;
	if (params.use_matrices != 0u && depth_ok && mv == vec2(-1.0)) {
		// FSR2 leaves (-1, -1) on static geometry; rebuild camera motion from reverse-Z [0, 1] depth.
		vec4 prev_clip = params.clip_to_prev_clip * vec4(uv * 2.0 - 1.0, depth, 1.0);
		mv = abs(prev_clip.w) > 1e-8 ? ((prev_clip.xy / prev_clip.w) * 0.5 + 0.5 - uv) : vec2(0.0);
	}
	if (any(isnan(mv)) || any(isinf(mv))) {
		mv = vec2(0.0);
	}

	imageStore(out_nrd_diff, px, vec4(linear_to_ycocg(sanitize_rgb(diff.rgb)), diff_hit));
	imageStore(out_nrd_spec, px, vec4(linear_to_ycocg(sanitize_rgb(spec.rgb)), spec_hit));
	imageStore(out_nrd_nr, px, encode_nrd_nr1010102(normal, roughness));
	imageStore(out_nrd_viewz, px, vec4(view_z, 0.0, 0.0, 0.0));
	imageStore(out_nrd_mv, px, vec4(mv, 0.0, 0.0));
}
