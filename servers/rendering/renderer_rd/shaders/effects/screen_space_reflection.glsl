#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_last_frame;
layout(set = 0, binding = 1) uniform sampler2D source_hiz;
layout(set = 0, binding = 2) uniform sampler2D source_normal_roughness;
layout(rgba16f, set = 0, binding = 3) uniform restrict writeonly image2D output_color;
layout(r8, set = 0, binding = 4) uniform restrict writeonly image2D output_mip_level;

layout(set = 0, binding = 5, std140) uniform SceneData {
	mat4 projection[2];
	mat4 inv_projection[2];
	mat4 reprojection[2];
	vec4 eye_offset[2];
}
scene_data;

layout(set = 0, binding = 6) uniform sampler2D source_exposure;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	int mipmaps;
	int num_steps;
	float distance_fade;
	float curve_fade_in;
	float depth_tolerance;
	bool orthogonal;
	int view_index;
	float exposure;
	int pad2;
	int pad3;
}
params;

#ifdef VALIDATE_SOURCE
layout(set = 0, binding = 7) uniform sampler2D source_depth_previous;

#include "screen_space_source_validation_inc.glsl"
#endif

vec2 compute_cell_count(int level) {
	int cell_count_x = max(1, params.screen_size.x >> level);
	int cell_count_y = max(1, params.screen_size.y >> level);
	return vec2(cell_count_x, cell_count_y);
}

float linearize_depth(float depth) {
	mat4 inv_proj = scene_data.inv_projection[params.view_index];
	float z = inv_proj[2][2] * depth + inv_proj[3][2];
	float w = inv_proj[2][3] * depth + inv_proj[3][3];
	return z / w;
}

vec3 compute_view_pos(vec3 screen_pos) {
	vec4 pos;
	pos.xy = screen_pos.xy * 2.0 - 1.0;
	pos.z = screen_pos.z;
	pos.w = 1.0;
	pos = scene_data.inv_projection[params.view_index] * pos;
	return pos.xyz * (1.0 / pos.w);
}

vec3 compute_screen_pos(vec3 pos) {
	vec4 screen_pos = scene_data.projection[params.view_index] * vec4(pos, 1.0);
	screen_pos.xyz *= 1.0 / screen_pos.w;
	screen_pos.xy = screen_pos.xy * 0.5 + 0.5;
	return screen_pos.xyz;
}

// https://habr.com/ru/articles/744336/
vec3 compute_geometric_normal(ivec2 pixel_pos, vec2 inv_screen_size, float depth_c, vec3 view_c, float pixel_offset) {
	vec4 H = vec4(
			texelFetch(source_hiz, pixel_pos + ivec2(-1, 0), 0).x,
			texelFetch(source_hiz, pixel_pos + ivec2(-2, 0), 0).x,
			texelFetch(source_hiz, pixel_pos + ivec2(1, 0), 0).x,
			texelFetch(source_hiz, pixel_pos + ivec2(2, 0), 0).x);

	vec4 V = vec4(
			texelFetch(source_hiz, pixel_pos + ivec2(0, -1), 0).x,
			texelFetch(source_hiz, pixel_pos + ivec2(0, -2), 0).x,
			texelFetch(source_hiz, pixel_pos + ivec2(0, 1), 0).x,
			texelFetch(source_hiz, pixel_pos + ivec2(0, 2), 0).x);

	vec2 he = abs((2.0 * H.xz - H.yw) - depth_c);
	vec2 ve = abs((2.0 * V.xz - V.yw) - depth_c);

	int h_sign = he.x < he.y ? -1 : 1;
	int v_sign = ve.x < ve.y ? -1 : 1;

	vec3 view_h = compute_view_pos(vec3((pixel_pos + vec2(h_sign, 0) + pixel_offset) * inv_screen_size, H[1 + int(h_sign)]));
	vec3 view_v = compute_view_pos(vec3((pixel_pos + vec2(0, v_sign) + pixel_offset) * inv_screen_size, V[1 + int(v_sign)]));

	vec3 h_der = h_sign * (view_h - view_c);
	vec3 v_der = v_sign * (view_v - view_c);

	return cross(v_der, h_der);
}

#define M_PI 3.14159265359

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);

	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	vec4 color = vec4(0.0);
	float mip_level = 0.0;

	vec2 inv_screen_size = 1.0 / vec2(params.screen_size);
	vec3 screen_pos;
	screen_pos.xy = vec2(pixel_pos + 0.5) * inv_screen_size;
	screen_pos.z = texelFetch(source_hiz, pixel_pos, 0).x;

	bool should_trace = screen_pos.z != 0.0;
	if (should_trace) {
		vec4 normal_roughness = texelFetch(source_normal_roughness, pixel_pos, 0);
		float roughness = normal_roughness.w;
		if (roughness > 0.5) {
			roughness = 1.0 - roughness;
		}
		roughness *= (255.0 / 127.0);

		// Do not compute SSR for rough materials to improve
		// performance at the cost of subtle artifacting.
		if (roughness >= 0.7) {
			imageStore(output_color, pixel_pos, vec4(0.0));
			imageStore(output_mip_level, pixel_pos, vec4(0.0));
			return;
		}

		vec3 pos = compute_view_pos(screen_pos);
		vec3 normal = normalize(normal_roughness.xyz * 2.0 - 1.0);

		vec3 geom_normal_raw = compute_geometric_normal(pixel_pos, inv_screen_size, screen_pos.z, pos, 0.5);
		vec3 geom_normal = dot(geom_normal_raw, geom_normal_raw) > 1e-12 ? normalize(geom_normal_raw) : normal;

		// Add a small bias towards the geometry normal to prevent self intersections.
		float view_depth = params.orthogonal ? 1.0 : max(-pos.z, 1e-3);
		float ndg = clamp(dot(normal, geom_normal), 0.0, 1.0);
		float ndg2 = ndg * ndg;
		float ndg4 = ndg2 * ndg2;
		float normal_bias = max(view_depth * 0.002, 0.005) * (1.0 + 4.0 * (1.0 - ndg4 * ndg4));
		if (!params.orthogonal) {
			normal_bias = min(normal_bias, view_depth * 0.25);
		}
		pos += geom_normal * normal_bias;
		screen_pos = compute_screen_pos(pos);

		vec3 view_dir = params.orthogonal ? vec3(0.0, 0.0, -1.0) : normalize(pos - scene_data.eye_offset[params.view_index].xyz);
		vec3 ray_dir = normalize(reflect(view_dir, normal));

		// Check if the ray is immediately intersecting with itself. If so, bounce!
		if (dot(ray_dir, geom_normal) < 0.0) {
			ray_dir = normalize(reflect(ray_dir, geom_normal));
		}

		vec3 end_pos = pos + ray_dir;

		// Clip to near plane. Add a small bias so we don't go to infinity.
		if (end_pos.z > 0.0) {
			end_pos -= ray_dir / ray_dir.z * (end_pos.z + 0.00001);
		}

		vec3 screen_end_pos = compute_screen_pos(end_pos);

		// Normalize Z to -1.0 or +1.0 and do parametric T tracing as suggested here:
		// https://hacksoflife.blogspot.com/2020/10/a-tip-for-hiz-ssr-parametric-t-tracing.html
		vec3 screen_ray_dir = screen_end_pos - screen_pos;
		screen_ray_dir /= abs(screen_ray_dir.z);

		bool facing_camera = screen_ray_dir.z >= 0.0;
		vec2 inv_ray_xy = 1.0 / screen_ray_dir.xy;

		// Find the screen edge point where we will stop tracing.
		vec2 t0 = -screen_pos.xy * inv_ray_xy;
		vec2 t1 = (vec2(1.0) - screen_pos.xy) * inv_ray_xy;
		vec2 t2 = max(t0, t1);
		float t_max = min(t2.x, t2.y);

		vec2 cell_step = vec2(screen_ray_dir.x < 0.0 ? -1.0 : 1.0, screen_ray_dir.y < 0.0 ? -1.0 : 1.0);
		vec2 cell_step_bias = clamp(cell_step, vec2(0.0), vec2(1.0));
		vec2 cell_eps = cell_step * 0.000001;

		int cur_level = 0;
		int cur_iteration = params.num_steps;

		// Advance the start point to the closest next cell to prevent immediate self intersection.
		float t;
		{
			vec2 cell_index = floor(screen_pos.xy * params.screen_size);
			vec2 new_cell_index = cell_index + cell_step_bias;
			vec2 new_cell_pos = (new_cell_index * inv_screen_size) + cell_eps;
			vec2 pos_t = (new_cell_pos - screen_pos.xy) * inv_ray_xy;
			float edge_t = min(pos_t.x, pos_t.y);

			t = edge_t;
		}

		while (cur_level >= 0 && cur_iteration > 0 && t < t_max) {
			vec3 cur_screen_pos = screen_pos + screen_ray_dir * t;

			vec2 cell_count = compute_cell_count(cur_level);
			vec2 cell_index = floor(cur_screen_pos.xy * cell_count);
			float cell_depth = texelFetch(source_hiz, ivec2(cell_index), cur_level).x;
			float depth_t = (cell_depth - screen_pos.z) * screen_ray_dir.z; // Z is either -1.0 or 1.0 so we don't need to do a divide.

			vec2 new_cell_index = cell_index + cell_step_bias;
			vec2 new_cell_pos = (cur_level == 0 ? new_cell_index * inv_screen_size : new_cell_index / cell_count) + cell_eps;
			vec2 pos_t = (new_cell_pos - screen_pos.xy) * inv_ray_xy;
			float edge_t = min(pos_t.x, pos_t.y);

			bool hit = facing_camera ? (t <= depth_t) : (depth_t <= edge_t);
			int mip_offset = hit ? -1 : +1;

			if (cur_level == 0) {
				float z0 = linearize_depth(cell_depth);
				float z1 = linearize_depth(cur_screen_pos.z);

				if ((z0 - z1) > params.depth_tolerance) {
					hit = false;
					mip_offset = 0; // Keep the mip index the same to prevent it from decreasing and increasing in repeat.
				}
			}

			if (hit) {
				if (!facing_camera) {
					t = max(t, depth_t);
				}
			} else {
				t = edge_t;
			}

			cur_level = min(cur_level + mip_offset, params.mipmaps - 1);
			--cur_iteration;
		}

		vec3 cur_screen_pos = screen_pos + screen_ray_dir * t;

		vec4 reprojected_pos;
		reprojected_pos.xy = cur_screen_pos.xy * 2.0 - 1.0;
		reprojected_pos.z = cur_screen_pos.z;
		reprojected_pos.w = 1.0;
		reprojected_pos = scene_data.reprojection[params.view_index] * reprojected_pos;
		bool reprojected_valid = reprojected_pos.w > 0.0;
		reprojected_pos.xy = reprojected_valid ? (reprojected_pos.xy / reprojected_pos.w * 0.5 + 0.5) : vec2(-1.0);
		reprojected_valid = reprojected_valid && all(greaterThanEqual(reprojected_pos.xy, vec2(0.0))) && all(lessThanEqual(reprojected_pos.xy, vec2(1.0)));

		// Instead of hard rejecting samples, write sample validity to the alpha channel.
		// This allows invalid samples to write mip levels to let valid samples have smoother roughness transitions.
		float ray_len = length(screen_ray_dir.xy * t);
		float validity = (reprojected_valid && t < t_max) ? 1.0 : 0.0;

		// Hit validation logic is referenced from here:
		// https://github.com/GPUOpen-Effects/FidelityFX-SSSR/blob/master/ffx-sssr/ffx_sssr.h

		float hit_depth = 0.0;
		vec3 hit_pos = vec3(0.0);
		if (validity > 0.0) {
			ivec2 cur_pixel_pos = ivec2(cur_screen_pos.xy * params.screen_size);
			hit_depth = texelFetch(source_hiz, cur_pixel_pos, 0).x;
			if (hit_depth == 0.0) {
				validity = 0.0;
			} else if (all(lessThan(abs(screen_ray_dir.xy * t), 2.0 * inv_screen_size))) {
				vec3 hit_normal = texelFetch(source_normal_roughness, cur_pixel_pos, 0).xyz * 2.0 - 1.0;
				if (dot(ray_dir, hit_normal) >= 0.0) {
					validity = 0.0;
				}
			}
		}

		if (validity > 0.0) {
			vec3 cur_pos = compute_view_pos(cur_screen_pos);
			hit_pos = compute_view_pos(vec3(cur_screen_pos.xy, hit_depth));

			float delta = length(cur_pos - hit_pos);
			float confidence = 1.0 - smoothstep(0.0, params.depth_tolerance, delta);
			validity *= clamp(confidence * confidence, 0.0, 1.0);

			float margin_blend = 1.0;
			vec2 reprojected_pixel_pos = reprojected_pos.xy * params.screen_size;

			vec2 margin = vec2((params.screen_size.x + params.screen_size.y) * 0.05);
			{
				// Blend fading out towards inner margin.
				// 0.5 = midpoint of reflection
				vec2 margin_grad = mix(params.screen_size - reprojected_pixel_pos, reprojected_pixel_pos, lessThan(reprojected_pixel_pos, params.screen_size * 0.5));
				margin_blend = smoothstep(0.0, margin.x * margin.y, margin_grad.x * margin_grad.y);
			}

			// Fade In / Fade Out
			float grad = ray_len;
			float fade_in = params.curve_fade_in == 0.0 ? 1.0 : pow(clamp(grad, 0.0, 1.0), params.curve_fade_in);
			float fade_out = params.distance_fade == 0.0 ? 1.0 : pow(clamp(1.0 - grad, 0.0, 1.0), params.distance_fade);
			float fade = fade_in * fade_out;

			// Ensure that precision errors do not introduce any fade. Even if it is just slightly below 1.0,
			// strong specular light can leak through the reflection.
			if (fade > 0.999) {
				fade = 1.0;
			}

			validity *= fade * margin_blend;
		}

#ifdef VALIDATE_SOURCE
		if (validity > 0.0 && !params.orthogonal) {
			vec4 hit_reprojected = scene_data.reprojection[params.view_index] * vec4(cur_screen_pos.xy * 2.0 - 1.0, hit_depth, 1.0);
			if (!source_sample_valid(source_depth_previous, hit_reprojected, -hit_pos.z, vec2(textureSize(source_depth_previous, 0)))) {
				validity = 0.0;
			}
		}
#endif

		if (validity > 0.0) {
			color = vec4(max(textureLod(source_last_frame, reprojected_pos.xy, 0).xyz, vec3(0.0)), 1.0) * validity;
			color.rgb *= params.exposure / max(texelFetch(source_exposure, ivec2(0, 0), 0).r, 1e-6);

			// Tone map the SSR color to have smoother roughness filtering across samples with varying luminance.
			const vec3 rec709_luminance_weights = vec3(0.2126, 0.7152, 0.0722);
			color.rgb /= max(1.0 + dot(color.rgb, rec709_luminance_weights), 1e-4);
		}

		if (roughness > 0.001) {
			float cone_angle = min(roughness, 0.999) * M_PI * 0.5;
			float cone_len = ray_len;
			float op_len = 2.0 * tan(cone_angle) * cone_len; // Opposite side of iso triangle.
			float blur_radius;
			{
				// Fit to sphere inside cone (sphere ends at end of cone), something like this:
				// ___
				// \O/
				//  V
				//
				// as it avoids bleeding from beyond the reflection as much as possible. As a plus
				// it also makes the rough reflection more elongated.
				float a = op_len;
				float h = cone_len;
				float a2 = a * a;
				float fh2 = 4.0 * h * h;
				blur_radius = (a * (sqrt(a2 + fh2) - a)) / (4.0 * h);
			}

			// We approximate the integration in world space with a blur in screen space,
			// and use a mip bias, `log2(/* screen_space_blur_radius */ + 1.0)`, to approximate the screen space blur.
			// This + 1.0 is needed because mip level is logarithmic to the diameter (in pixels) of sampling region,
			// which is 1 pixel when no blur is applied (log2(1) = 0).
			mip_level = clamp(log2(blur_radius * max(params.screen_size.x, params.screen_size.y) * (1.0 / 16.0) + 1.0), 0, params.mipmaps - 1);
		}

		// Because we still write mip level for invalid pixels to allow for smooth roughness transitions,
		// this sometimes ends up creating a pyramid-like shape at very rough levels.
		// We can fade the mip level near the end to make it significantly less visible.
		mip_level *= pow(clamp(1.25 - ray_len, 0.0, 1.0), 0.2);
	}

	imageStore(output_color, pixel_pos, color);
	imageStore(output_mip_level, pixel_pos, vec4(mip_level * (1.0 / 14.0), 0.0, 0.0, 0.0));
}
