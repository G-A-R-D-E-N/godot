#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#define M_PI 3.14159265359
#define MIRROR_ROUGHNESS 0.1
#define REDUCED_RATE_ROUGHNESS 0.35
#define MISS_DISTANCE 1000.0
#define REJECTED_CONFIDENCE -1.0
#define MAX_SAMPLE_WEIGHT 4.0
#define MAX_SAMPLE_LUMINANCE 32.0
#define REACTIVE_FRACTION 0.25
#define NEIGHBORHOOD_RADIUS 4
#define NEIGHBORHOOD_GAUSSIAN_K 3.0
#define NOISE_SIGMAS 4.0

layout(set = 0, binding = 0, std140) uniform SceneData {
	mat4 projection[2];
	mat4 inv_projection[2];
	mat4 reprojection[2];
	vec4 eye_offset[2];
	mat4 prev_inv_projection[2];
	mat4 cur_to_prev;
}
scene_data;

#ifdef MODE_TRACE

layout(set = 0, binding = 1) uniform sampler2D source_color;
layout(set = 0, binding = 2) uniform sampler2D source_hiz;
layout(set = 0, binding = 3) uniform sampler2D source_normal_roughness;
layout(rgba16f, set = 0, binding = 4) uniform restrict writeonly image2D ray_radiance;
layout(rgba16f, set = 0, binding = 5) uniform restrict writeonly image2D ray_hit;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	int mipmaps;
	int num_steps;
	float distance_fade;
	float curve_fade_in;
	float depth_tolerance;
	bool orthogonal;
	int view_index;
	uint frame;
	int rays;
	float roughness_cutoff;
	bool validate_source;
	float source_mip;
	int pad;
	int pad2;
}
params;

#include "screen_space_source_validation_inc.glsl"

#else

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	ivec2 trace_size;
	int rays;
	uint frame;
	float roughness_cutoff;
	bool temporal;
	bool history_valid;
	bool orthogonal;
	int view_index;
	float exposure;
	bool skip_rough_tiles;
	int pad;
	int pad2;
	int pad3;
}
params;

#ifdef MODE_RESOLVE

layout(set = 0, binding = 1) uniform sampler2D ray_radiance;
layout(set = 0, binding = 2) uniform sampler2D ray_hit;
layout(set = 0, binding = 3) uniform sampler2D source_hiz;
layout(set = 0, binding = 4) uniform sampler2D source_normal_roughness_trace;
layout(set = 0, binding = 5) uniform sampler2D source_depth;
layout(set = 0, binding = 6) uniform sampler2D source_normal_roughness;
layout(rgba16f, set = 0, binding = 7) uniform restrict writeonly image2D output_resolved;
layout(rgba16f, set = 0, binding = 8) uniform restrict writeonly image2D output_info;
layout(set = 0, binding = 9) uniform sampler2D source_exposure;
#ifdef WRITE_HIT_DISTANCE
layout(r16f, set = 0, binding = 10) uniform restrict writeonly image2D output_hit_distance;
#endif

#else

layout(set = 0, binding = 1) uniform sampler2D resolved;
layout(set = 0, binding = 2) uniform sampler2D resolved_info;
layout(set = 0, binding = 3) uniform sampler2D source_depth;
layout(set = 0, binding = 4) uniform sampler2D source_normal_roughness;
layout(set = 0, binding = 5) uniform sampler2D history;
layout(set = 0, binding = 6) uniform sampler2D history_length;
layout(set = 0, binding = 7) uniform sampler2D source_previous;
layout(rgba16f, set = 0, binding = 8) uniform restrict writeonly image2D output_color;
layout(r8, set = 0, binding = 9) uniform restrict writeonly image2D output_length;

#endif

#endif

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
	screen_pos.xyz *= (1.0 / screen_pos.w);
	screen_pos.xy = screen_pos.xy * 0.5 + 0.5;
	return screen_pos.xyz;
}

float decode_roughness(float p_encoded) {
	return min(p_encoded, 1.0 - p_encoded) * (255.0 / 127.0);
}

float interleaved_gradient_noise(vec2 p_pos) {
	return fract(52.9829189 * fract(dot(p_pos, vec2(0.06711056, 0.00583715))));
}

float ggx_d(float p_n_dot_h, float p_alpha) {
	float a2 = p_alpha * p_alpha;
	float d = p_n_dot_h * p_n_dot_h * (a2 - 1.0) + 1.0;
	return a2 / (M_PI * d * d);
}

float smith_lambda_a2(float p_n_dot_x, float p_a2) {
	float x2 = max(p_n_dot_x * p_n_dot_x, 1e-6);
	return 0.5 * (sqrt(1.0 + p_a2 * (1.0 - x2) / x2) - 1.0);
}

float smith_lambda(float p_n_dot_x, float p_alpha) {
	return smith_lambda_a2(p_n_dot_x, p_alpha * p_alpha);
}

float luminance(vec3 p_color) {
	return dot(p_color, vec3(0.2126, 0.7152, 0.0722));
}

#ifdef MODE_TRACE

vec2 compute_cell_count(int level) {
	int cell_count_x = max(1, params.screen_size.x >> level);
	int cell_count_y = max(1, params.screen_size.y >> level);
	return vec2(cell_count_x, cell_count_y);
}

float linearize_depth(float depth) {
	vec2 zw = scene_data.inv_projection[params.view_index][2].zw * depth + scene_data.inv_projection[params.view_index][3].zw;
	return zw.x / zw.y;
}

vec3 compute_geometric_normal(ivec2 pixel_pos, float depth_c, vec3 view_c, float pixel_offset) {
	ivec2 last = params.screen_size - 1;
	vec4 H = vec4(
			texelFetch(source_hiz, clamp(pixel_pos + ivec2(-1, 0), ivec2(0), last), 0).x,
			texelFetch(source_hiz, clamp(pixel_pos + ivec2(-2, 0), ivec2(0), last), 0).x,
			texelFetch(source_hiz, clamp(pixel_pos + ivec2(1, 0), ivec2(0), last), 0).x,
			texelFetch(source_hiz, clamp(pixel_pos + ivec2(2, 0), ivec2(0), last), 0).x);

	vec4 V = vec4(
			texelFetch(source_hiz, clamp(pixel_pos + ivec2(0, -1), ivec2(0), last), 0).x,
			texelFetch(source_hiz, clamp(pixel_pos + ivec2(0, -2), ivec2(0), last), 0).x,
			texelFetch(source_hiz, clamp(pixel_pos + ivec2(0, 1), ivec2(0), last), 0).x,
			texelFetch(source_hiz, clamp(pixel_pos + ivec2(0, 2), ivec2(0), last), 0).x);

	vec2 he = abs((2.0 * H.xz - H.yw) - depth_c);
	vec2 ve = abs((2.0 * V.xz - V.yw) - depth_c);

	int h_sign = he.x < he.y ? -1 : 1;
	int v_sign = ve.x < ve.y ? -1 : 1;

	vec3 view_h = compute_view_pos(vec3((pixel_pos + vec2(h_sign, 0) + pixel_offset) / params.screen_size, H[1 + int(h_sign)]));
	vec3 view_v = compute_view_pos(vec3((pixel_pos + vec2(0, v_sign) + pixel_offset) / params.screen_size, V[1 + int(v_sign)]));

	vec3 h_der = h_sign * (view_h - view_c);
	vec3 v_der = v_sign * (view_v - view_c);

	return cross(v_der, h_der);
}

vec3 sample_ggx_vndf(vec3 p_view, float p_alpha, vec2 p_u) {
	vec3 vh = normalize(vec3(p_alpha * p_view.x, p_alpha * p_view.y, p_view.z));
	float lensq = vh.x * vh.x + vh.y * vh.y;
	vec3 t1 = lensq > 0.0 ? vec3(-vh.y, vh.x, 0.0) * inversesqrt(lensq) : vec3(1.0, 0.0, 0.0);
	vec3 t2 = cross(vh, t1);
	float r = sqrt(p_u.x);
	float phi = 2.0 * M_PI * p_u.y;
	float s1 = r * cos(phi);
	float s2 = r * sin(phi);
	float s = 0.5 * (1.0 + vh.z);
	float s1_sq = s1 * s1;
	s2 = (1.0 - s) * sqrt(1.0 - s1_sq) + s * s2;
	vec3 nh = s1 * t1 + s2 * t2 + sqrt(max(0.0, 1.0 - s1_sq - s2 * s2)) * vh;
	return normalize(vec3(p_alpha * nh.x, p_alpha * nh.y, max(0.0, nh.z)));
}

uint sequence_hash(uint p_value) {
	uint state = p_value * 747796405u + 2891336453u;
	uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}

vec2 sample_sequence_offset(ivec2 p_pixel) {
	uint hash = sequence_hash(uint(p_pixel.x) + sequence_hash(uint(p_pixel.y)));
	return vec2(uvec2(hash, hash >> 16u) & 0xffffu) * (1.0 / 65536.0);
}

vec2 sample_sequence_from_offset(vec2 p_offset, uint p_index) {
	return fract(p_offset + float(p_index + 1u) * vec2(0.7548776662466927, 0.5698402909980532));
}

bool trace_ray(vec3 p_pos, vec3 p_screen_pos, vec3 p_ray_dir, out vec3 r_hit_screen_pos, out float r_screen_length) {
	vec3 end_pos = p_pos + p_ray_dir;
	if (end_pos.z > 0.0) {
		end_pos -= p_ray_dir / p_ray_dir.z * (end_pos.z + 0.00001);
	}

	vec3 screen_end_pos = compute_screen_pos(end_pos);
	vec3 screen_ray_dir = screen_end_pos - p_screen_pos;
	screen_ray_dir *= (1.0 / abs(screen_ray_dir.z));

	bool facing_camera = screen_ray_dir.z >= 0.0;

	vec2 inv_screen_ray_dir = 1.0 / screen_ray_dir.xy;
	vec2 t0 = (vec2(0.0) - p_screen_pos.xy) * inv_screen_ray_dir;
	vec2 t1 = (vec2(1.0) - p_screen_pos.xy) * inv_screen_ray_dir;
	vec2 t2 = max(t0, t1);
	float t_max = min(t2.x, t2.y);

	vec2 cell_step = vec2(screen_ray_dir.x < 0.0 ? -1.0 : 1.0, screen_ray_dir.y < 0.0 ? -1.0 : 1.0);
	vec2 cell_offset = clamp(cell_step, vec2(0.0), vec2(1.0));
	vec2 cell_eps = cell_step * 0.000001;

	int cur_level = 0;
	int cur_iteration = params.num_steps;

	float t;
	{
		vec2 cell_index = floor(p_screen_pos.xy * params.screen_size);
		vec2 new_cell_index = cell_index + cell_offset;
		vec2 new_cell_pos = (new_cell_index / params.screen_size) + cell_eps;
		vec2 pos_t = (new_cell_pos - p_screen_pos.xy) * inv_screen_ray_dir;
		t = min(pos_t.x, pos_t.y);
	}

	while (cur_level >= 0 && cur_iteration > 0 && t < t_max) {
		vec3 cur_screen_pos = p_screen_pos + screen_ray_dir * t;

		vec2 cell_count = compute_cell_count(cur_level);
		vec2 cell_index = floor(cur_screen_pos.xy * cell_count);
		float cell_depth = texelFetch(source_hiz, ivec2(cell_index), cur_level).x;
		float depth_t = (cell_depth - p_screen_pos.z) * screen_ray_dir.z;

		vec2 new_cell_index = cell_index + cell_offset;
		vec2 new_cell_pos = (new_cell_index / cell_count) + cell_eps;
		vec2 pos_t = (new_cell_pos - p_screen_pos.xy) * inv_screen_ray_dir;
		float edge_t = min(pos_t.x, pos_t.y);

		bool hit = facing_camera ? (t <= depth_t) : (depth_t <= edge_t);
		int mip_offset = hit ? -1 : +1;

		if (cur_level == 0) {
			float z0 = linearize_depth(cell_depth);
			float z1 = linearize_depth(cur_screen_pos.z);
			if ((z0 - z1) > params.depth_tolerance) {
				hit = false;
				mip_offset = 0;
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

	r_hit_screen_pos = p_screen_pos + screen_ray_dir * t;
	r_screen_length = length(screen_ray_dir.xy * t);
	return t < t_max && cur_level < 0;
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);

	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	vec2 inv_screen_size = 1.0 / vec2(params.screen_size);
	vec3 screen_pos;
	screen_pos.xy = (vec2(pixel_pos) + 0.5) * inv_screen_size;
	screen_pos.z = texelFetch(source_hiz, pixel_pos, 0).x;

	vec4 normal_roughness = vec4(0.0);
	float roughness = 1.0;
	if (screen_pos.z != 0.0) {
		normal_roughness = texelFetch(source_normal_roughness, pixel_pos, 0);
		roughness = decode_roughness(normal_roughness.w);
	}

	bool mirror = roughness < MIRROR_ROUGHNESS;
	bool traced = screen_pos.z != 0.0 && roughness < params.roughness_cutoff;
	if (traced && !mirror && roughness >= REDUCED_RATE_ROUGHNESS) {
		traced = ((pixel_pos.x + pixel_pos.y + int(params.frame)) & 1) == 0;
	}

	if (!traced) {
		for (int r = 0; r < params.rays; r++) {
			imageStore(ray_radiance, ivec2(pixel_pos.x + r * params.screen_size.x, pixel_pos.y), vec4(0.0));
			imageStore(ray_hit, ivec2(pixel_pos.x + r * params.screen_size.x, pixel_pos.y), vec4(0.0));
		}
		return;
	}

	vec3 origin = compute_view_pos(screen_pos);
	vec3 normal = normalize(normal_roughness.xyz * 2.0 - 1.0);

	vec3 geom_normal_raw = compute_geometric_normal(pixel_pos, screen_pos.z, origin, 0.5);
	vec3 geom_normal = dot(geom_normal_raw, geom_normal_raw) > 1e-12 ? normalize(geom_normal_raw) : normal;
	float view_depth = params.orthogonal ? 1.0 : max(-origin.z, 1e-3);
	float ndg = clamp(dot(normal, geom_normal), 0.0, 1.0);
	float ndg2 = ndg * ndg;
	float ndg4 = ndg2 * ndg2;
	float normal_bias = max(view_depth * 0.002, 0.005) * (1.0 + 4.0 * (1.0 - ndg4 * ndg4));
	if (!params.orthogonal) {
		normal_bias = min(normal_bias, view_depth * 0.25);
	}
	vec3 pos = origin + geom_normal * normal_bias;
	vec3 ray_screen_pos = compute_screen_pos(pos);
	vec3 view_dir = params.orthogonal ? vec3(0.0, 0.0, -1.0) : normalize(pos - scene_data.eye_offset[params.view_index].xyz);
	float alpha = max(roughness * roughness, 1e-4);
	vec3 tangent = vec3(0.0);
	vec3 bitangent = vec3(0.0);
	vec3 local_view = vec3(0.0);
	float vndf_denom = 1.0;
	vec2 seq_offset = vec2(0.0);
	vec3 mirror_ray_dir = vec3(0.0);
	uint seq_base = params.frame * uint(params.rays);
	if (!mirror) {
		float n_dot_v = max(dot(normal, -view_dir), 1e-4);
		tangent = normalize(abs(normal.z) < 0.999 ? vec3(-normal.y, normal.x, 0.0) : vec3(0.0, -normal.z, normal.y));
		bitangent = cross(normal, tangent);
		local_view = vec3(dot(-view_dir, tangent), dot(-view_dir, bitangent), n_dot_v);
		vndf_denom = (1.0 + smith_lambda(n_dot_v, alpha)) * 4.0 * n_dot_v;
		seq_offset = sample_sequence_offset(pixel_pos);
	} else {
		mirror_ray_dir = normalize(reflect(view_dir, normal));
	}
	vec2 border_size = 0.05 * vec2(float(params.screen_size.y) * inv_screen_size.x, 1.0);
	vec2 color_tex_size = (params.validate_source && !params.orthogonal) ? vec2(textureSize(source_color, 0)) : vec2(0.0);

	for (int r = 0; r < params.rays; r++) {
		vec3 ray_dir;
		float inv_pdf;
		if (mirror) {
			ray_dir = mirror_ray_dir;
			inv_pdf = -1.0;
		} else {
			vec3 local_half = sample_ggx_vndf(local_view, alpha, sample_sequence_from_offset(seq_offset, seq_base + uint(r)));
			vec3 half_vector = normalize(tangent * local_half.x + bitangent * local_half.y + normal * local_half.z);
			ray_dir = normalize(reflect(view_dir, half_vector));
			float pdf = ggx_d(max(local_half.z, 0.0), alpha) / vndf_denom;
			inv_pdf = 1.0 / max(pdf, 1e-4);
		}

		if (dot(ray_dir, normal) <= 0.0 || dot(ray_dir, geom_normal) <= 0.0) {
			imageStore(ray_radiance, ivec2(pixel_pos.x + r * params.screen_size.x, pixel_pos.y), vec4(0.0));
			imageStore(ray_hit, ivec2(pixel_pos.x + r * params.screen_size.x, pixel_pos.y), vec4(0.0));
			continue;
		}

		vec3 cur_screen_pos;
		float screen_length;
		bool found = trace_ray(pos, ray_screen_pos, ray_dir, cur_screen_pos, screen_length);

		float hit_depth = 0.0;
		float confidence = 0.0;
		vec3 hit_pos = vec3(0.0);
		if (found && all(greaterThanEqual(cur_screen_pos.xy, vec2(0.0))) && all(lessThanEqual(cur_screen_pos.xy, vec2(1.0))) && !all(lessThan(abs(cur_screen_pos.xy - screen_pos.xy) * params.screen_size, vec2(2.0)))) {
			ivec2 hit_pixel = ivec2(cur_screen_pos.xy * params.screen_size);
			hit_depth = texelFetch(source_hiz, hit_pixel, 0).x;
			if (hit_depth != 0.0) {
				vec3 hit_normal = normalize(texelFetch(source_normal_roughness, hit_pixel, 0).xyz * 2.0 - 1.0);
				confidence = smoothstep(0.0, 0.15, dot(hit_normal, -ray_dir));
				if (confidence > 0.0) {
					vec3 cur_pos = compute_view_pos(cur_screen_pos);
					hit_pos = compute_view_pos(vec3(cur_screen_pos.xy, hit_depth));
					float thickness = 1.0 - smoothstep(0.0, params.depth_tolerance, length(cur_pos - hit_pos));
					confidence *= thickness * thickness;
					if (confidence > 0.0) {
						vec2 border = smoothstep(vec2(0.0), border_size, cur_screen_pos.xy) * (1.0 - smoothstep(vec2(1.0) - border_size, vec2(1.0), cur_screen_pos.xy));
						confidence *= border.x * border.y;
					}
					if (confidence > 0.0) {
						float fade_in = params.curve_fade_in == 0.0 ? 1.0 : pow(clamp(screen_length, 0.0, 1.0), params.curve_fade_in);
						float fade_out = params.distance_fade == 0.0 ? 1.0 : pow(clamp(1.0 - screen_length, 0.0, 1.0), params.distance_fade);
						confidence *= fade_in * fade_out;
					}
				}
			}
		}

		vec4 radiance = vec4(0.0);
		vec3 hit_vector = ray_dir * MISS_DISTANCE;
		if (confidence > 0.0) {
			hit_vector = hit_pos - origin;
			vec4 hit_reprojected = scene_data.reprojection[params.view_index] * vec4(cur_screen_pos.xy * 2.0 - 1.0, hit_depth, 1.0);
			vec2 previous_uv = hit_reprojected.w > 0.0 ? (hit_reprojected.xy * (0.5 / hit_reprojected.w) + 0.5) : vec2(-1.0);
			bool valid = hit_reprojected.w > 0.0 && all(greaterThanEqual(previous_uv, vec2(0.0))) && all(lessThanEqual(previous_uv, vec2(1.0)));
			if (valid && params.validate_source && !params.orthogonal) {
				valid = source_sample_valid(source_color, hit_reprojected, -hit_pos.z, color_tex_size);
			}
			if (!valid) {
				radiance = vec4(0.0, 0.0, 0.0, REJECTED_CONFIDENCE);
			} else {
				radiance = vec4(textureLod(source_color, previous_uv, params.source_mip).rgb, confidence);
			}
		}

		imageStore(ray_radiance, ivec2(pixel_pos.x + r * params.screen_size.x, pixel_pos.y), radiance);
		imageStore(ray_hit, ivec2(pixel_pos.x + r * params.screen_size.x, pixel_pos.y), vec4(hit_vector, inv_pdf));
	}
}

#elif defined(MODE_RESOLVE)

const vec2 RING[8] = vec2[](
		vec2(0.3535534, 0.0),
		vec2(-0.4330127, 0.4330127),
		vec2(0.0, -0.7071068),
		vec2(0.5590170, 0.5590170),
		vec2(-0.8660254, 0.0),
		vec2(0.4677072, -0.7180700),
		vec2(-0.2213320, 0.9184020),
		vec2(-0.6614378, -0.6614378));

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);

	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	float depth = texelFetch(source_depth, pixel_pos, 0).x;
	vec4 normal_roughness = vec4(0.0);
	float roughness = 1.0;
	float fade = 0.0;
	if (depth != 0.0) {
		normal_roughness = texelFetch(source_normal_roughness, pixel_pos, 0);
		roughness = decode_roughness(normal_roughness.w);
		fade = 1.0 - smoothstep(params.roughness_cutoff - 0.1, params.roughness_cutoff, roughness);
	}

	vec4 current = vec4(0.0);
	float hit_distance = 0.0;
	float reactive = 0.0;
	vec2 noise = vec2(0.0);

	if (depth != 0.0 && fade > 0.0) {
		vec2 inv_screen_size = 1.0 / vec2(params.screen_size);
		vec2 inv_trace_size = 1.0 / vec2(params.trace_size);
		vec2 uv = (vec2(pixel_pos) + 0.5) * inv_screen_size;
		vec3 pos = compute_view_pos(vec3(uv, depth));
		vec3 normal = normalize(normal_roughness.xyz * 2.0 - 1.0);
		vec3 view = params.orthogonal ? vec3(0.0, 0.0, 1.0) : normalize(scene_data.eye_offset[params.view_index].xyz - pos);
		float alpha = max(roughness * roughness, 1e-4);
		float a2 = alpha * alpha;
		float a2_m1 = a2 - 1.0;
		bool mirror = roughness < MIRROR_ROUGHNESS;
		float raw_ndv = 0.0;
		float a2_inv_4pi_ndv = 0.0;
		float one_plus_lambda_v = 1.0;
		if (!mirror) {
			raw_ndv = dot(normal, view);
			float n_dot_v = max(raw_ndv, 1e-4);
			a2_inv_4pi_ndv = (a2 * (0.25 / M_PI)) / n_dot_v;
			one_plus_lambda_v = 1.0 + smith_lambda_a2(n_dot_v, a2);
		}
		float inv_view_depth = 1.0 / max(-pos.z, 1e-3);
		float plane_d = dot(normal, pos);
		float exposure_scale = params.exposure / max(texelFetch(source_exposure, ivec2(0, 0), 0).r, 1e-6);
		float max_raw_luma = exposure_scale > 0.0 ? (MAX_SAMPLE_LUMINANCE / exposure_scale) : 3.4e38;

		vec2 trace_pos = (vec2(pixel_pos) + 0.5) * vec2(params.trace_size) * inv_screen_size - 0.5;
		ivec2 base = ivec2(floor(trace_pos));
		vec2 bilinear = trace_pos - vec2(base);
		mat2 rot_radius = mat2(0.0);
		if (!mirror) {
			float radius = 2.0 + 2.0 * clamp((roughness - MIRROR_ROUGHNESS) / 0.5, 0.0, 1.0);
			float angle = 2.0 * M_PI * interleaved_gradient_noise(vec2(pixel_pos) + 5.588238 * float(params.frame & 63u));
			float ca = cos(angle) * radius;
			float sa = sin(angle) * radius;
			rot_radius = mat2(ca, sa, -sa, ca);
		}

		float weight_sum = 0.0;
		float confidence_sum = 0.0;
		float rejected_sum = 0.0;
		float hit_weight_sum = 0.0;
		vec3 radiance_sum = vec3(0.0);
		float distance_sum = 0.0;
		float weight_square_sum = 0.0;
		vec2 sample_sum = vec2(0.0);
		vec2 sample_square_sum = vec2(0.0);

		int sample_count = mirror ? 4 : 12;
		for (int s = 0; s < sample_count; s++) {
			ivec2 trace_pixel;
			float kernel;
			if (s < 4) {
				ivec2 offset = ivec2(s & 1, s >> 1);
				trace_pixel = base + offset;
				kernel = (offset.x == 1 ? bilinear.x : 1.0 - bilinear.x) * (offset.y == 1 ? bilinear.y : 1.0 - bilinear.y);
				kernel = mirror ? kernel : 0.25 + kernel;
			} else {
				trace_pixel = ivec2(floor(trace_pos + 0.5 + rot_radius * RING[s - 4]));
				kernel = 0.5;
			}
			if (uint(trace_pixel.x) >= uint(params.trace_size.x) || uint(trace_pixel.y) >= uint(params.trace_size.y)) {
				continue;
			}

			float trace_depth = texelFetch(source_hiz, trace_pixel, 0).x;
			if (trace_depth == 0.0) {
				continue;
			}
			vec3 trace_origin = compute_view_pos(vec3((vec2(trace_pixel) + 0.5) * inv_trace_size, trace_depth));
			float plane_distance = abs(dot(normal, trace_origin) - plane_d) * inv_view_depth;
			if (plane_distance >= 0.03) {
				continue;
			}
			vec3 trace_normal = normalize(texelFetch(source_normal_roughness_trace, trace_pixel, 0).xyz * 2.0 - 1.0);
			float n_align = clamp(dot(normal, trace_normal), 0.0, 1.0);
			float n_align2 = n_align * n_align;
			float n_align4 = n_align2 * n_align2;
			float geometry = (1.0 - smoothstep(0.005, 0.03, plane_distance)) * (n_align4 * n_align4);
			if (geometry <= 0.0) {
				continue;
			}

			for (int r = 0; r < params.rays; r++) {
				ivec2 ray_coord = ivec2(trace_pixel.x + r * params.trace_size.x, trace_pixel.y);
				vec4 hit = texelFetch(ray_hit, ray_coord, 0);
				if (hit.w == 0.0 || (!mirror && hit.w < 0.0)) {
					continue;
				}
				vec3 to_hit = trace_origin + hit.xyz - pos;
				float n_dot_to_hit = 0.0;
				if (!mirror) {
					n_dot_to_hit = dot(normal, to_hit);
					if (n_dot_to_hit <= 0.0) {
						continue;
					}
				}
				float hit_dist_sq = dot(to_hit, to_hit);
				float inv_hit_dist = inversesqrt(hit_dist_sq);

				float weight = kernel * geometry;
				if (!mirror) {
					vec3 light = to_hit * inv_hit_dist;
					float n_dot_l = n_dot_to_hit * inv_hit_dist;
					vec3 h_sum = view + light;
					float n_dot_h = clamp((raw_ndv + n_dot_l) * inversesqrt(dot(h_sum, h_sum)), 0.0, 1.0);
					float d = n_dot_h * n_dot_h * a2_m1 + 1.0;
					float denom = (d * d) * (one_plus_lambda_v + smith_lambda_a2(n_dot_l, a2));
					weight *= min((a2_inv_4pi_ndv * hit.w) / denom, MAX_SAMPLE_WEIGHT);
				}
				if (weight <= 0.0) {
					continue;
				}
				vec4 radiance = texelFetch(ray_radiance, ray_coord, 0);

				float confidence = max(radiance.a, 0.0);
				float w_conf = weight * confidence;
				weight_sum += weight;
				confidence_sum += w_conf;
				rejected_sum += radiance.a < 0.0 ? weight : 0.0;
				float rad_luma = 0.0;
				if (confidence > 0.0) {
					float raw_luma = luminance(radiance.rgb);
					if (raw_luma > max_raw_luma) {
						float clamp_scale = max_raw_luma / raw_luma;
						radiance.rgb *= clamp_scale;
						rad_luma = max_raw_luma;
					} else {
						rad_luma = raw_luma;
					}
					hit_weight_sum += w_conf;
					radiance_sum += w_conf * radiance.rgb;
					distance_sum += w_conf * (hit_dist_sq > 0.0 ? (hit_dist_sq * inv_hit_dist) : 0.0);
				}
				vec2 sample_value = vec2(confidence > 0.0 ? confidence * rad_luma : 0.0, confidence);
				vec2 w_sv = weight * sample_value;
				weight_square_sum += weight * weight;
				sample_sum += w_sv;
				sample_square_sum += w_sv * sample_value;
			}
		}

		if (weight_sum > 0.0) {
			float inv_weight_sum = 1.0 / weight_sum;
			float confidence = confidence_sum * inv_weight_sum;
			vec3 radiance = hit_weight_sum > 0.0 ? radiance_sum * (1.0 / hit_weight_sum) : vec3(0.0);
			current = vec4(radiance * confidence, confidence) * fade;
			hit_distance = confidence_sum > 0.0 ? distance_sum / confidence_sum : 0.0;
			reactive = rejected_sum * inv_weight_sum;
			vec2 sample_mean = sample_sum * inv_weight_sum;
			noise = sqrt(max(sample_square_sum * inv_weight_sum - sample_mean * sample_mean, vec2(0.0)) * weight_square_sum) * (inv_weight_sum * fade);
		}
	}

	imageStore(output_resolved, pixel_pos, current);
	imageStore(output_info, pixel_pos, vec4(reactive > REACTIVE_FRACTION ? -1.0 - hit_distance : hit_distance, noise, 0.0));
#ifdef WRITE_HIT_DISTANCE
	imageStore(output_hit_distance, pixel_pos, vec4(hit_distance / (hit_distance + 2.0)));
#endif
}

#else

vec4 clip_to_box(vec4 p_box_min, vec4 p_box_max, vec4 p_value) {
	vec4 center = 0.5 * (p_box_max + p_box_min);
	vec4 extent = 0.5 * (p_box_max - p_box_min) + 0.001;
	vec4 offset = p_value - center;
	vec4 units = abs(offset / extent);
	float largest = max(max(units.x, units.y), max(units.z, units.w));
	return largest > 1.0 ? center + offset * (1.0 / largest) : p_value;
}

const float NEIGHBORHOOD_WEIGHTS[5] = float[5](1.0, 0.88692044, 0.61878339, 0.33959553, 0.14660696);
const float MOMENT_W = NEIGHBORHOOD_WEIGHTS[0] + 2.0 * (NEIGHBORHOOD_WEIGHTS[1] + NEIGHBORHOOD_WEIGHTS[2] + NEIGHBORHOOD_WEIGHTS[3] + NEIGHBORHOOD_WEIGHTS[4]);
const float INV_MOMENT_W2 = 1.0 / (MOMENT_W * MOMENT_W);

shared uvec2 s_buf[640];
shared uint tile_active;

vec4 load_neighborhood(int p_row, int p_col) {
	uvec2 p = s_buf[p_row * 16 + p_col];
	return vec4(unpackHalf2x16(p.x), unpackHalf2x16(p.y));
}

vec2 load_neighborhood_noise(int p_row, int p_col) {
	return unpackHalf2x16(s_buf[256 + p_row * 16 + p_col].x);
}

vec4 load_row_moment1(int p_row, int p_col) {
	int p = (p_row * 8 + p_col) * 2;
	return vec4(uintBitsToFloat(s_buf[p]), uintBitsToFloat(s_buf[p + 1]));
}

vec4 load_row_moment2(int p_row, int p_col) {
	int p = 256 + (p_row * 8 + p_col) * 2;
	return vec4(uintBitsToFloat(s_buf[p]), uintBitsToFloat(s_buf[p + 1]));
}

vec2 load_row_noise(int p_row, int p_col) {
	return uintBitsToFloat(s_buf[512 + p_row * 8 + p_col]);
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	ivec2 local_pos = ivec2(gl_LocalInvocationID.xy);
	bool in_bounds = all(lessThan(pixel_pos, params.screen_size));
	ivec2 pixel = min(pixel_pos, params.screen_size - 1);
	float depth = texelFetch(source_depth, pixel, 0).x;

	if (!params.temporal || !params.history_valid) {
		if (in_bounds) {
			imageStore(output_color, pixel_pos, texelFetch(resolved, pixel_pos, 0));
			imageStore(output_length, pixel_pos, vec4(depth == 0.0 ? 0.0 : 1.0 / 255.0));
		}
		return;
	}

	vec2 inv_screen_size = 1.0 / vec2(params.screen_size);
	ivec2 tile_origin = ivec2(gl_WorkGroupID.xy) * 8 - NEIGHBORHOOD_RADIUS;
	vec4 normal_roughness = depth != 0.0 ? texelFetch(source_normal_roughness, pixel, 0) : vec4(0.0);
	float roughness = depth != 0.0 ? decode_roughness(normal_roughness.w) : 1.0;
	if (params.skip_rough_tiles) {
		if (gl_LocalInvocationIndex == 0u) {
			tile_active = 0u;
		}
		memoryBarrierShared();
		barrier();

		bool glossy = depth != 0.0 && roughness < params.roughness_cutoff;
		if (glossy || any(notEqual(textureGather(resolved, (vec2(tile_origin + local_pos * 2) + 1.0) * inv_screen_size, 3), vec4(0.0)))) {
			atomicOr(tile_active, 1u);
		}
		memoryBarrierShared();
		barrier();

		if (tile_active == 0u) {
			if (in_bounds) {
				imageStore(output_color, pixel_pos, vec4(0.0));
				imageStore(output_length, pixel_pos, vec4(depth == 0.0 ? 0.0 : 1.0 / 255.0));
			}
			return;
		}
	}

	for (int i = 0; i < 4; i++) {
		ivec2 tile_pos = local_pos + ivec2(i & 1, i >> 1) * 8;
		ivec2 tile_pixel = clamp(tile_origin + tile_pos, ivec2(0), params.screen_size - 1);
		int tidx = tile_pos.y * 16 + tile_pos.x;
		vec4 res_tap = texelFetch(resolved, tile_pixel, 0);
		s_buf[tidx] = uvec2(packHalf2x16(res_tap.rg), packHalf2x16(res_tap.ba));
		vec3 info_tap = texelFetch(resolved_info, tile_pixel, 0).xyz;
		s_buf[256 + tidx] = uvec2(packHalf2x16(info_tap.yz), floatBitsToUint(info_tap.x));
	}
	memoryBarrierShared();
	barrier();

	int cx = local_pos.x + NEIGHBORHOOD_RADIUS;
	int cy = local_pos.y + NEIGHBORHOOD_RADIUS;
	vec4 current = load_neighborhood(cy, cx);
	float info_x = uintBitsToFloat(s_buf[256 + cy * 16 + cx].y);

	vec4 sum1_0, sum2_0, sum1_1, sum2_1;
	vec2 noise_0, noise_1;
	{
		int row = local_pos.y;
		vec4 center_val = load_neighborhood(row, cx);
		sum1_0 = center_val * NEIGHBORHOOD_WEIGHTS[0];
		sum2_0 = center_val * center_val * NEIGHBORHOOD_WEIGHTS[0];
		noise_0 = load_neighborhood_noise(row, cx) * NEIGHBORHOOD_WEIGHTS[0];
		for (int x = 1; x <= NEIGHBORHOOD_RADIUS; x++) {
			float wx = NEIGHBORHOOD_WEIGHTS[x];
			vec4 n_l = load_neighborhood(row, cx - x);
			vec4 n_r = load_neighborhood(row, cx + x);
			sum1_0 += (n_l + n_r) * wx;
			sum2_0 += (n_l * n_l + n_r * n_r) * wx;
			noise_0 += (load_neighborhood_noise(row, cx - x) + load_neighborhood_noise(row, cx + x)) * wx;
		}
	}
	{
		int row = local_pos.y + 8;
		vec4 center_val = load_neighborhood(row, cx);
		sum1_1 = center_val * NEIGHBORHOOD_WEIGHTS[0];
		sum2_1 = center_val * center_val * NEIGHBORHOOD_WEIGHTS[0];
		noise_1 = load_neighborhood_noise(row, cx) * NEIGHBORHOOD_WEIGHTS[0];
		for (int x = 1; x <= NEIGHBORHOOD_RADIUS; x++) {
			float wx = NEIGHBORHOOD_WEIGHTS[x];
			vec4 n_l = load_neighborhood(row, cx - x);
			vec4 n_r = load_neighborhood(row, cx + x);
			sum1_1 += (n_l + n_r) * wx;
			sum2_1 += (n_l * n_l + n_r * n_r) * wx;
			noise_1 += (load_neighborhood_noise(row, cx - x) + load_neighborhood_noise(row, cx + x)) * wx;
		}
	}
	memoryBarrierShared();
	barrier();

	{
		int p0 = (local_pos.y * 8 + local_pos.x) * 2;
		s_buf[p0] = floatBitsToUint(sum1_0.xy);
		s_buf[p0 + 1] = floatBitsToUint(sum1_0.zw);
		s_buf[256 + p0] = floatBitsToUint(sum2_0.xy);
		s_buf[256 + p0 + 1] = floatBitsToUint(sum2_0.zw);
		s_buf[512 + local_pos.y * 8 + local_pos.x] = floatBitsToUint(noise_0);

		int r1 = local_pos.y + 8;
		int p1 = (r1 * 8 + local_pos.x) * 2;
		s_buf[p1] = floatBitsToUint(sum1_1.xy);
		s_buf[p1 + 1] = floatBitsToUint(sum1_1.zw);
		s_buf[256 + p1] = floatBitsToUint(sum2_1.xy);
		s_buf[256 + p1 + 1] = floatBitsToUint(sum2_1.zw);
		s_buf[512 + r1 * 8 + local_pos.x] = floatBitsToUint(noise_1);
	}
	memoryBarrierShared();
	barrier();

	if (!in_bounds) {
		return;
	}

	if (depth == 0.0) {
		imageStore(output_color, pixel_pos, current);
		imageStore(output_length, pixel_pos, vec4(0.0));
		return;
	}

	bool reactive = info_x < 0.0;
	if (reactive) {
		imageStore(output_color, pixel_pos, current);
		imageStore(output_length, pixel_pos, vec4(1.0 / 255.0));
		return;
	}

	vec3 normal = normalize(normal_roughness.xyz * 2.0 - 1.0);
	vec2 uv = (vec2(pixel_pos) + 0.5) * inv_screen_size;
	vec3 pos = compute_view_pos(vec3(uv, depth));
	float hit_distance = info_x;

	vec4 surface_reprojected = scene_data.reprojection[params.view_index] * vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec2 history_uv = surface_reprojected.xy * (0.5 / surface_reprojected.w) + 0.5;
	if (hit_distance > 0.0 && !params.orthogonal) {
		vec3 view = normalize(scene_data.eye_offset[params.view_index].xyz - pos);
		vec3 virtual_pos = pos - view * hit_distance;
		vec4 virtual_reprojected = scene_data.reprojection[params.view_index] * vec4(uv * 2.0 - 1.0, compute_screen_pos(virtual_pos).z, 1.0);
		vec2 virtual_uv = virtual_reprojected.xy * (0.5 / virtual_reprojected.w) + 0.5;
		history_uv = mix(virtual_uv, history_uv, smoothstep(0.2, 0.6, roughness));
	}

	bool history_found = all(greaterThanEqual(history_uv, vec2(0.0))) && all(lessThanEqual(history_uv, vec2(1.0)));
	if (history_found) {
		vec2 previous_size = vec2(textureSize(source_previous, 0));
		vec2 inv_previous_size = 1.0 / previous_size;
		vec2 gather_uv = (floor(history_uv * previous_size - 0.5) + 1.0) * inv_previous_size;
		vec4 previous_depths = textureGather(source_previous, gather_uv, 3);
		vec3 previous_normal = normalize(mat3(scene_data.cur_to_prev) * normal);
		vec3 previous_pos = (scene_data.cur_to_prev * vec4(pos, 1.0)).xyz;
		history_found = false;
		for (int i = 0; i < 4; i++) {
			if (previous_depths[i] <= 0.0) {
				continue;
			}
			vec2 texel_uv = gather_uv + (vec2(i == 0 || i == 3 ? -0.5 : 0.5, i < 2 ? 0.5 : -0.5)) * inv_previous_size;
			vec4 ray = scene_data.prev_inv_projection[params.view_index] * vec4(texel_uv * 2.0 - 1.0, 0.5, 1.0);
			vec3 ray_dir = ray.xyz * (1.0 / ray.w);
			vec3 previous_point = ray_dir * (previous_depths[i] / max(-ray_dir.z, 1e-6));
			if (abs(dot(previous_normal, previous_point - previous_pos)) <= 0.02 * previous_depths[i] + 0.01) {
				history_found = true;
				break;
			}
		}
	}

	vec4 result = current;
	float length_out = 1.0;
	if (history_found) {
		vec4 moment1 = load_row_moment1(cy, local_pos.x) * NEIGHBORHOOD_WEIGHTS[0];
		vec4 moment2 = load_row_moment2(cy, local_pos.x) * NEIGHBORHOOD_WEIGHTS[0];
		vec2 noise = load_row_noise(cy, local_pos.x) * NEIGHBORHOOD_WEIGHTS[0];
		for (int y = 1; y <= NEIGHBORHOOD_RADIUS; y++) {
			float wy = NEIGHBORHOOD_WEIGHTS[y];
			moment1 += (load_row_moment1(cy - y, local_pos.x) + load_row_moment1(cy + y, local_pos.x)) * wy;
			moment2 += (load_row_moment2(cy - y, local_pos.x) + load_row_moment2(cy + y, local_pos.x)) * wy;
			noise += (load_row_noise(cy - y, local_pos.x) + load_row_noise(cy + y, local_pos.x)) * wy;
		}
		moment1 *= INV_MOMENT_W2;
		moment2 *= INV_MOMENT_W2;
		noise *= INV_MOMENT_W2;

		vec4 previous = textureLod(history, history_uv, 0.0);
		float previous_length = floor(texelFetch(history_length, min(ivec2(history_uv * vec2(params.screen_size)), params.screen_size - 1), 0).r * 255.0 + 0.5);
		vec4 extent = max((1.0 + roughness) * sqrt(max(moment2 - moment1 * moment1, vec4(0.0))), NOISE_SIGMAS * noise.xxxy);
		previous = clip_to_box(max(moment1 - extent, vec4(0.0)), min(moment1 + extent, vec4(vec3(65504.0), 1.0)), previous);
		float blend = max(1.0 / (previous_length + 1.0), roughness < MIRROR_ROUGHNESS ? 0.2 : 0.04);
		result = mix(previous, current, blend);
		length_out = min(previous_length + 1.0, 255.0);
	}

	imageStore(output_color, pixel_pos, result);
	imageStore(output_length, pixel_pos, vec4(length_out / 255.0));
}


#endif
