#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D depth_buffer;
layout(r8, set = 0, binding = 1) uniform restrict writeonly image2D output_shadow;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	ivec2 light_offset;
	vec4 light_coordinate;
	float surface_thickness;
	float blur;
	float taa_frame_count;
	bool ray_confidence;
	bool plane_rejection;
	uint pad0;
	uint pad1;
	uint pad2;
}
params;

#define WAVE_SIZE 64
#ifndef READ_COUNT
#define READ_COUNT 2
#endif
#define SAMPLE_COUNT ((READ_COUNT - 1) * WAVE_SIZE - 1)
#define HARD_SHADOW_SAMPLES 4
#define FADE_OUT_SAMPLES 8

// Reverse-Z
#define DEPTH_NEAR 1.0
#define DEPTH_FAR 0.0
#define Z_SIGN -1.0

#define BILINEAR_THRESHOLD 0.02
#define PLANE_BIAS_RAMP_SAMPLES 32.0
#define PLANE_BIAS_RAMP_FLOOR 0.08

shared float DepthData[READ_COUNT * WAVE_SIZE];
shared float RawDepthData[READ_COUNT * WAVE_SIZE];
shared vec2 SampleCenterData[READ_COUNT * WAVE_SIZE];
shared int ScreenIndexFirst;
shared int ScreenIndexLast;
shared int RayIndexFirst;
shared int RayIndexLast;
shared uint AnyReceiver;

bool plane_valid = false;
bool plane_ready = false;
ivec2 plane_write_xy;
vec2 plane_inv_screen_size;
float plane_center_depth;
ivec2 plane_first_neighbor_offset;
float plane_first_neighbor_depth;
vec2 plane_gradient;
float plane_base;
float plane_bias;

float smaller_slope(float p_backward, float p_forward) {
	return abs(p_forward) <= abs(p_backward) ? p_forward : p_backward;
}

float occluder_delta_plane_if_closer(int p_index, int p_offset, float p_start_depth, float p_depth_scale, float p_bias_add, float p_cur_min) {
	float depth_delta = abs(p_start_depth - DepthData[p_index] * p_depth_scale) + p_bias_add;
	if (depth_delta >= p_cur_min) {
		return p_cur_min;
	}
	if (!plane_ready) {
		vec2 center_xy = vec2(plane_write_xy) + 0.5;
		vec2 uv = center_xy * plane_inv_screen_size;
		float left = plane_first_neighbor_offset == ivec2(-1, 0) ? plane_first_neighbor_depth : textureLod(depth_buffer, uv - vec2(plane_inv_screen_size.x, 0.0), 0.0).x;
		float right = plane_first_neighbor_offset == ivec2(1, 0) ? plane_first_neighbor_depth : textureLod(depth_buffer, uv + vec2(plane_inv_screen_size.x, 0.0), 0.0).x;
		float top = plane_first_neighbor_offset == ivec2(0, -1) ? plane_first_neighbor_depth : textureLod(depth_buffer, uv - vec2(0.0, plane_inv_screen_size.y), 0.0).x;
		float bottom = plane_first_neighbor_offset == ivec2(0, 1) ? plane_first_neighbor_depth : textureLod(depth_buffer, uv + vec2(0.0, plane_inv_screen_size.y), 0.0).x;
		plane_gradient = vec2(smaller_slope(plane_center_depth - left, right - plane_center_depth), smaller_slope(plane_center_depth - top, bottom - plane_center_depth));
		plane_base = plane_center_depth - dot(plane_gradient, center_xy);
		plane_bias = 0.25 * params.surface_thickness;
		plane_ready = true;
	}
	float raw_depth = RawDepthData[p_index];
	float depth_on_plane = plane_base + dot(plane_gradient, SampleCenterData[p_index]);
	float bias = plane_bias * depth_on_plane * clamp(float(p_offset) * (1.0 / PLANE_BIAS_RAMP_SAMPLES), PLANE_BIAS_RAMP_FLOOR, 1.0);
	if (raw_depth <= DEPTH_FAR || (depth_on_plane > DEPTH_FAR && raw_depth < depth_on_plane + bias)) {
		return p_cur_min;
	}
	return depth_delta;
}

void accumulate_shadow_samples(int p_sample_index, float p_start_depth, float p_depth_scale, out float r_hard_shadow, out vec4 r_shadow_value) {
	r_shadow_value = vec4(1.0);
	r_hard_shadow = 1.0;
	const float fade_step = 0.75 / float(FADE_OUT_SAMPLES + 1);
	if (plane_valid) {
		for (int i = 0; i < HARD_SHADOW_SAMPLES; i++) {
			r_hard_shadow = occluder_delta_plane_if_closer(p_sample_index + i, i + 1, p_start_depth, p_depth_scale, 0.0, r_hard_shadow);
			if (r_hard_shadow <= 0.5) {
				break;
			}
		}
		if (r_hard_shadow > 0.5) {
			for (int i = HARD_SHADOW_SAMPLES; i < SAMPLE_COUNT - FADE_OUT_SAMPLES; i++) {
				int bucket = i & 3;
				float cur = r_shadow_value[bucket];
				if (cur > 0.5) {
					r_shadow_value[bucket] = occluder_delta_plane_if_closer(p_sample_index + i, i + 1, p_start_depth, p_depth_scale, 0.0, cur);
					if (all(lessThanEqual(r_shadow_value, vec4(0.5)))) {
						break;
					}
				}
			}
			if (!all(lessThanEqual(r_shadow_value, vec4(0.5)))) {
				for (int i = SAMPLE_COUNT - FADE_OUT_SAMPLES; i < SAMPLE_COUNT; i++) {
					int bucket = i & 3;
					float cur = r_shadow_value[bucket];
					if (cur > 0.5) {
						float fade_out = float(i + 1 - (SAMPLE_COUNT - FADE_OUT_SAMPLES)) * fade_step;
						r_shadow_value[bucket] = occluder_delta_plane_if_closer(p_sample_index + i, i + 1, p_start_depth, p_depth_scale, fade_out, cur);
					}
				}
			}
		}
	} else {
		for (int i = 0; i < HARD_SHADOW_SAMPLES; i++) {
			r_hard_shadow = min(r_hard_shadow, abs(p_start_depth - DepthData[p_sample_index + i] * p_depth_scale));
			if (r_hard_shadow <= 0.5) {
				break;
			}
		}
		if (r_hard_shadow > 0.5) {
			for (int i = HARD_SHADOW_SAMPLES; i < SAMPLE_COUNT - FADE_OUT_SAMPLES; i++) {
				int bucket = i & 3;
				float cur = r_shadow_value[bucket];
				if (cur > 0.5) {
					r_shadow_value[bucket] = min(cur, abs(p_start_depth - DepthData[p_sample_index + i] * p_depth_scale));
					if (all(lessThanEqual(r_shadow_value, vec4(0.5)))) {
						break;
					}
				}
			}
			if (!all(lessThanEqual(r_shadow_value, vec4(0.5)))) {
				for (int i = SAMPLE_COUNT - FADE_OUT_SAMPLES; i < SAMPLE_COUNT; i++) {
					int bucket = i & 3;
					float cur = r_shadow_value[bucket];
					if (cur > 0.5) {
						float fade_out = float(i + 1 - (SAMPLE_COUNT - FADE_OUT_SAMPLES)) * fade_step;
						r_shadow_value[bucket] = min(cur, abs(p_start_depth - DepthData[p_sample_index + i] * p_depth_scale) + fade_out);
					}
				}
			}
		}
	}
}
// https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare
float interleaved_gradient_noise(vec2 screen_pos) {
	const vec3 magic = vec3(0.06711056, 0.00583715, 52.9829189);
	return fract(magic.z * fract(dot(screen_pos, magic.xy)));
}

void organise_groups(vec4 light, in float converging, int group_id, ivec2 group_offset, int thread_id, out bool x_major_axis, out vec2 group_start, out vec2 group_end, out vec2 group_delta, out float pixel_distance, out vec2 pixel_pos) {
	vec2 light_xy = floor(light.xy) + 0.5;
	vec2 light_xy_fraction = light.xy - light_xy;

	ivec2 xy = group_offset * WAVE_SIZE + params.light_offset;
	ivec2 sign_xy = ivec2(sign(vec2(xy)));

	// Determine group orientation and direction
	bool horizontal = abs(xy.y) > abs(xy.x) || xy.x == xy.y;
	ivec2 axis = horizontal ? ivec2(-sign_xy.y, 0.0) : ivec2(0.0, sign_xy.x);

	xy += axis * group_id;
	vec2 xy_f = vec2(xy);

	x_major_axis = abs(xy_f.x) > abs(xy_f.y);
	float main_axis = x_major_axis ? xy_f.x : xy_f.y;

	float ma_light_frac = x_major_axis ? light_xy_fraction.x : light_xy_fraction.y;
	ma_light_frac = main_axis > 0.0 ? -ma_light_frac : ma_light_frac;

	float main_axis_start = abs(main_axis) + ma_light_frac;
	float main_axis_end = max(main_axis_start - float(WAVE_SIZE), 0.0);

	group_start = xy_f + light_xy;
	group_end = main_axis_start > 1e-6 ? mix(light.xy, group_start, main_axis_end / main_axis_start) : group_start;

	// Bake direction into delta so caller can use: pixel_pos += out_delta (same as custom version)
	float thread_step = float(thread_id ^ (converging > 0.0 ? (WAVE_SIZE - 1) : 0));

	pixel_pos = mix(group_start, group_end, thread_step * (1.0 / float(WAVE_SIZE)));
	pixel_distance = main_axis_start - thread_step;
	group_delta = converging * (group_start - group_end);
}

void organise_groups_orthogonal(vec4 light, int group_id, ivec2 group_offset, int thread_id, out bool x_major_axis, out vec2 group_start, out vec2 group_end, out vec2 group_delta, out float pixel_distance, out vec2 pixel_pos) {
	ivec2 xy = group_offset * WAVE_SIZE + params.light_offset;

	// Determine group orientation and direction
	bool horizontal = abs(light.x) > abs(light.y);
	ivec2 axis = horizontal ? ivec2(0.0, 1.0) : ivec2(1.0, 0.0);
	x_major_axis = horizontal;

	// Offset groups
	xy += axis * group_id;
	vec2 xy_f = vec2(xy);

	group_start = xy_f;
	group_end = group_start + WAVE_SIZE * light.xy;

	// Bake direction into delta so caller can use: pixel_pos += out_delta (same as custom version)
	pixel_pos = mix(group_start, group_end, float(thread_id) * (1.0 / float(WAVE_SIZE)));
	pixel_distance = thread_id;
	group_delta = group_end - group_start;
}

void main() {
	int group_id = int(gl_WorkGroupID.x);
	int thread_id = int(gl_LocalInvocationID.x);
	ivec2 group_offset = ivec2(gl_WorkGroupID.yz);
	vec4 light = params.light_coordinate;

	float converging = -(light.w); // 1 converging rays, -1 diverging rays, 0 parrella rays (orthogonal)
	vec2 group_start, group_end;
	vec2 pixel_pos;
	vec2 group_delta;
	float pixel_distance;
	bool x_major_axis;
	if (converging != 0) {
		organise_groups(light, converging, group_id, group_offset, thread_id, x_major_axis, group_start, group_end, group_delta, pixel_distance, pixel_pos);
	} else {
		organise_groups_orthogonal(light, group_id, group_offset, thread_id, x_major_axis, group_start, group_end, group_delta, pixel_distance, pixel_pos);
	}

	bvec2 group_below_zero = lessThan(max(group_start, group_end), vec2(0.0));
	bvec2 group_above_screen = greaterThan(min(group_start, group_end), params.screen_size);

	// Groups entirely offscreen can exit early
	if (any(group_below_zero) || any(group_above_screen)) {
		return;
	}

	vec2 span_end_offset = float(READ_COUNT - 1) * group_delta;
	vec2 base_min = min(group_start, group_end);
	vec2 base_max = max(group_start, group_end);
	vec2 span_min = min(base_min, base_min + span_end_offset);
	vec2 span_max = max(base_max, base_max + span_end_offset);
	bool need_ray_confidence = params.ray_confidence && !(all(greaterThanEqual(span_min, vec2(1.0))) && all(lessThan(span_max, vec2(params.screen_size) - vec2(1.0))));

	if (thread_id == 0) {
		AnyReceiver = 0u;
		if (need_ray_confidence) {
			ScreenIndexFirst = READ_COUNT * WAVE_SIZE;
			ScreenIndexLast = -1;
			RayIndexFirst = READ_COUNT * WAVE_SIZE;
			RayIndexLast = -1;
		}
	}
	memoryBarrierShared();
	barrier();

	float sampling_depth[READ_COUNT];
	float shadowing_depth[READ_COUNT];
	float sample_distance[READ_COUNT];
	float depth_thickness_scale[READ_COUNT];

	ivec2 write_xy = ivec2(pixel_pos);
	vec2 inv_screen_size = 1.0 / vec2(params.screen_size);
	ivec2 first_neighbor_offset = ivec2(0);
	float first_neighbor_depth = 0.0;
	for (int i = 0; i < READ_COUNT; i++) {
		vec2 read_xy = floor(pixel_pos);
		float minor_axis = x_major_axis ? pixel_pos.y : pixel_pos.x;
		float bilinear = fract(minor_axis) - 0.5;
		int neighbor_bias = bilinear > 0 ? 1 : -1;
		ivec2 neighbor_offset = x_major_axis ? ivec2(0, neighbor_bias) : ivec2(neighbor_bias, 0);

		vec2 depths;
		vec2 uv = (read_xy + 0.5) * inv_screen_size;
		depths.x = textureLod(depth_buffer, uv, 0.0).x;

		sampling_depth[i] = depths.x;
		if (depths.x <= DEPTH_FAR) {
			depth_thickness_scale[i] = 0.0;
			shadowing_depth[i] = depths.x;
		} else {
			vec2 uv_neighbor = (vec2(ivec2(read_xy) + neighbor_offset) + 0.5) * inv_screen_size;
			depths.y = textureLod(depth_buffer, uv_neighbor, 0.0).x;
			if (i == 0 && ivec2(read_xy) == write_xy) {
				first_neighbor_offset = neighbor_offset;
				first_neighbor_depth = depths.y;
			}

			depth_thickness_scale[i] = abs(DEPTH_FAR - depths.x);
			bool use_point_filter = abs(depths.x - depths.y) > depth_thickness_scale[i] * BILINEAR_THRESHOLD;
			float shadow_depth = depths.x + abs(depths.x - depths.y) * Z_SIGN;
			shadowing_depth[i] = use_point_filter ? depths.x : shadow_depth;
		}

		float stored_depth;
		if (converging != 0) {
			sample_distance[i] = pixel_distance + (WAVE_SIZE * i) * converging;
			stored_depth = sample_distance[i] > 1e-5 ? (shadowing_depth[i] - light.z) / sample_distance[i] : 1e10;
		} else {
			sample_distance[i] = pixel_distance + (WAVE_SIZE * i);
			stored_depth = shadowing_depth[i] - light.z * sample_distance[i];
			if (i != 0 && sample_distance[i] <= 0.0) {
				stored_depth = 1e10;
			}
		}

		int idx = (i * WAVE_SIZE) + thread_id;
		DepthData[idx] = stored_depth;
		if (params.plane_rejection) {
			RawDepthData[idx] = depths.x;
			SampleCenterData[idx] = read_xy + 0.5;
		}
		if (need_ray_confidence) {
			if (all(greaterThanEqual(read_xy, vec2(0.0))) && all(lessThan(read_xy, vec2(params.screen_size)))) {
				atomicMin(ScreenIndexFirst, idx);
				atomicMax(ScreenIndexLast, idx);
			}
			if (sample_distance[i] > (converging != 0 ? 1e-5 : 0.0)) {
				atomicMin(RayIndexFirst, idx);
				atomicMax(RayIndexLast, idx);
			}
		}
		pixel_pos += group_delta;
		if (i == 0) {
			if (sampling_depth[0] > DEPTH_FAR && all(greaterThanEqual(write_xy, ivec2(0))) && all(lessThan(write_xy, params.screen_size))) {
				if (AnyReceiver == 0u) {
					atomicOr(AnyReceiver, 1u);
				}
			}
			memoryBarrierShared();
			barrier();
			if (AnyReceiver == 0u) {
				return;
			}
		}
	}

	memoryBarrierShared();
	barrier();

	if (any(lessThan(write_xy, ivec2(0))) || any(greaterThanEqual(write_xy, params.screen_size)) || sampling_depth[0] <= DEPTH_FAR) {
		return;
	}

	if (converging != 0 && sample_distance[0] <= 1e-5) {
		imageStore(output_shadow, write_xy, vec4(1.0, 0.0, 0.0, 0.0));
		return;
	}

	float safe_thickness = max(params.surface_thickness, 1e-6);
	float safe_thickness_scale = max(depth_thickness_scale[0], 1e-6);
	float depth_scale;
	float start_depth = sampling_depth[0];
	if (converging != 0) {
		depth_scale = (1.0 / safe_thickness) * sample_distance[0] / safe_thickness_scale;
		start_depth = (start_depth - light.z) / sample_distance[0];
		start_depth = start_depth * depth_scale - Z_SIGN;
	} else {
		// In orthogonal case it no longer makes sense to use sample distance in depth_scaling
		// 10x is used because it looked best visually
		depth_scale = (10.0 / safe_thickness) / safe_thickness_scale;
		start_depth = (start_depth - light.z * sample_distance[0]) * depth_scale - Z_SIGN;
	}

	start_depth += params.blur * interleaved_gradient_noise(vec2(write_xy) + vec2(params.taa_frame_count * 5.588238));

	if (params.plane_rejection) {
		plane_write_xy = write_xy;
		plane_inv_screen_size = inv_screen_size;
		plane_center_depth = sampling_depth[0];
		plane_first_neighbor_offset = first_neighbor_offset;
		plane_first_neighbor_depth = first_neighbor_depth;
		plane_valid = true;
	}

	int sample_index = thread_id + 1;
	vec4 shadow_value;
	float hard_shadow;
	accumulate_shadow_samples(sample_index, start_depth, depth_scale, hard_shadow, shadow_value);

	// Increase base shadow contrast
	shadow_value = clamp(shadow_value * 2.0 - 1, 0.0, 1.0);
	hard_shadow = clamp(hard_shadow * 2.0 - 1, 0.0, 1.0);

	// Average the 4 buckets, then take the harder of hard_shadow and averaged result
	float shadow = min(hard_shadow, dot(shadow_value, vec4(0.25)));
	float ray_weight = 1.0;
	if (need_ray_confidence) {
		int intended_first = max(sample_index, RayIndexFirst);
		int intended_last = min(sample_index + SAMPLE_COUNT - 1, RayIndexLast);
		int intended = intended_last - intended_first + 1;
		int tested = min(intended_last, ScreenIndexLast) - max(intended_first, ScreenIndexFirst) + 1;
		if (intended > 0) {
			ray_weight = smoothstep(0.2, 0.9, float(max(tested, 0)) / float(intended));
		}
	}
	shadow = mix(1.0, shadow, ray_weight);
	imageStore(output_shadow, write_xy, vec4(shadow, 0.0, 0.0, 0.0));
}
