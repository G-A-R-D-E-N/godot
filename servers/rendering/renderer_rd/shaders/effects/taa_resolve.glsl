///////////////////////////////////////////////////////////////////////////////////
// Copyright(c) 2016-2022 Panos Karabelas
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and / or sell
// copies of the Software, and to permit persons to whom the Software is furnished
// to do so, subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
// FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE AUTHORS OR
// COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
// IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
// CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
///////////////////////////////////////////////////////////////////////////////////
// File changes (yyyy-mm-dd)
// 2025-11-05: Jakub Brzyski: Added dynamic variance, base variance value adjusted to reduce ghosting
// 2022-05-06: Panos Karabelas: first commit
// 2020-12-05: Joan Fons: convert to Vulkan and Godot
///////////////////////////////////////////////////////////////////////////////////

#[compute]

#version 450

#VERSION_DEFINES

#ifdef MODE_STORE_PICTURE_AND_HISTORY

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 0) uniform restrict readonly image2D resolved_buffer;
layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D picture_buffer;
layout(rgba16f, set = 0, binding = 2) uniform restrict writeonly image2D history_buffer;

layout(push_constant, std430) uniform Params {
	vec2 resolution;
	vec2 unused[7];
}
params;

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(vec2(pos), params.resolution))) {
		return;
	}
	vec4 resolved = imageLoad(resolved_buffer, pos);
	imageStore(picture_buffer, pos, vec4(resolved.rgb, 1.0));
	imageStore(history_buffer, pos, resolved);
}

#else

// Based on Spartan Engine's TAA implementation (without TAA upscale).
// <https://github.com/PanosK92/SpartanEngine/blob/a8338d0609b85dc32f3732a5c27fb4463816a3b9/Data/shaders/temporal_antialiasing.hlsl>

#define GROUP_SIZE 8
#define FLT_MIN 0.00000001
#define FLT_MAX 32767.0
#define RPC_9 0.11111111111
#define RPC_16 0.0625

#define DISOCCLUSION_SCALE 0.01 // Scale the weight of this pixel calculated as (change in velocity - threshold) * scale.

layout(local_size_x = GROUP_SIZE, local_size_y = GROUP_SIZE, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 0) uniform restrict readonly image2D color_buffer;
layout(set = 0, binding = 1) uniform sampler2D depth_buffer;
#ifdef TEMPORAL_METADATA
layout(rgba16f, set = 0, binding = 2) uniform restrict readonly image2D velocity_buffer;
layout(rgba16f, set = 0, binding = 3) uniform restrict readonly image2D last_velocity_buffer;
#else
layout(rg16f, set = 0, binding = 2) uniform restrict readonly image2D velocity_buffer;
layout(rg16f, set = 0, binding = 3) uniform restrict readonly image2D last_velocity_buffer;
#endif
layout(set = 0, binding = 4) uniform sampler2D history_buffer;
layout(rgba16f, set = 0, binding = 5) uniform restrict writeonly image2D output_buffer;
layout(set = 0, binding = 6) uniform sampler2D reactive_buffer;
#ifdef MODE_REJECTED_HISTORY
layout(rgba8, set = 0, binding = 7) uniform restrict writeonly image2D rejected_buffer;
#endif
layout(set = 0, binding = 8) uniform sampler2D water_reactivity;
layout(set = 0, binding = 9) uniform sampler2D average_luminance;

layout(push_constant, std430) uniform Params {
	vec2 resolution;
	float disocclusion_threshold; // 0.1 / max(params.resolution.x, params.resolution.y)
	float variance_dynamic;
	float exposure_scale;
	uint nearest_motion;
	float spread_memory;
	float step_ratio;
	float new_share;
	uint rounding_step;
	float share_per_pixel;
	float spread_loss_per_pixel;
	float time_ratio;
	uint sharp_history;
	float pad[2];
}
params;

const ivec2 kOffsets3x3[9] = {
	ivec2(-1, -1),
	ivec2(0, -1),
	ivec2(1, -1),
	ivec2(-1, 0),
	ivec2(0, 0),
	ivec2(1, 0),
	ivec2(-1, 1),
	ivec2(0, 1),
	ivec2(1, 1),
};

/*------------------------------------------------------------------------------
						THREAD GROUP SHARED MEMORY (LDS)
------------------------------------------------------------------------------*/

const int kBorderSize = 1;
const int kGroupSize = GROUP_SIZE;
const int kTileDimension = kGroupSize + kBorderSize * 2;
const int kTileDimension2 = kTileDimension * kTileDimension;

vec3 sanitize_hdr(vec3 c) {
	bvec3 bad = bvec3(isnan(c.x) || isinf(c.x), isnan(c.y) || isinf(c.y), isnan(c.z) || isinf(c.z));
	return mix(clamp(c, vec3(0.0), vec3(65504.0)), vec3(0.0), bad);
}

vec3 reinhard(vec3 hdr) {
	hdr = sanitize_hdr(hdr);
	return hdr / (hdr + 1.0);
}
vec3 reinhard_inverse(vec3 sdr) {
	bvec3 bad = bvec3(isnan(sdr.x) || isinf(sdr.x), isnan(sdr.y) || isinf(sdr.y), isnan(sdr.z) || isinf(sdr.z));
	sdr = mix(clamp(sdr, vec3(0.0), vec3(1.0)), vec3(0.0), bad);
	return min(sdr / max(1.0 - sdr, vec3(1e-5)), vec3(65504.0));
}

float picture_exposure = 1.0;
float spread_out = 0.0;

void set_picture_exposure(float average) {
	bool usable = params.exposure_scale > 0.0 && average > 0.0 && !isinf(average);
	picture_exposure = usable ? clamp(params.exposure_scale / average, 1e-4, 1e6) : 1.0;
}

vec3 expose(vec3 hdr) {
	hdr *= picture_exposure;
	float peak = max(hdr.r, max(hdr.g, hdr.b));
	float limit = params.exposure_scale > 0.0 ? FLT_MAX : 65504.0;
	return peak > limit ? hdr * (limit / peak) : hdr;
}

vec3 compress(vec3 hdr) {
	if (params.exposure_scale > 0.0) {
		return hdr / (1.0 + max(hdr.r, max(hdr.g, hdr.b)));
	}
	return reinhard(hdr);
}

vec3 expand(vec3 sdr) {
	if (params.exposure_scale > 0.0) {
		vec3 hdr = sdr / max(1.0 - max(sdr.r, max(sdr.g, sdr.b)), 1e-5);
		return sanitize_hdr(hdr / picture_exposure);
	}
	return sanitize_hdr(reinhard_inverse(sdr));
}

vec3 round_by_chance(vec3 color, vec2 pos) {
	float chance = fract(52.9829189 * fract(dot(pos + 5.588238 * float(params.rounding_step), vec2(0.06711056, 0.00583715))));
	vec3 smallest_step = uintBitsToFloat((floatBitsToUint(max(color, vec3(6.2e-5))) & 0x7F800000u) - (10u << 23u));
	return min(floor(color / smallest_step + chance) * smallest_step, vec3(65504.0));
}

float get_depth(ivec2 thread_id) {
	return texelFetch(depth_buffer, thread_id, 0).r;
}

shared vec3 tile_color[kTileDimension][kTileDimension];
shared float tile_depth[kTileDimension][kTileDimension];

vec3 load_color(uvec2 group_thread_id) {
	group_thread_id += kBorderSize;
	return tile_color[group_thread_id.y][group_thread_id.x];
}

void store_color(uvec2 group_thread_id, vec3 color) {
	tile_color[group_thread_id.y][group_thread_id.x] = color;
}

float load_depth(uvec2 group_thread_id) {
	group_thread_id += kBorderSize;
	return tile_depth[group_thread_id.y][group_thread_id.x];
}

void store_depth(uvec2 group_thread_id, float depth) {
	tile_depth[group_thread_id.y][group_thread_id.x] = depth;
}

void populate_group_shared_memory(uvec2 group_id, uint group_index, float average) {
	ivec2 group_top_left = ivec2(group_id) * kGroupSize - kBorderSize;
	ivec2 last_pos = ivec2(params.resolution) - ivec2(1, 1);
	uint second_index = group_index + uint(kGroupSize * kGroupSize);
	bool has_second = second_index < uint(kTileDimension2);
	uint first_row = (group_index * 205u) >> 11u;
	uint second_row = (second_index * 205u) >> 11u;
	ivec2 first_tile = ivec2(int(group_index - first_row * uint(kTileDimension)), int(first_row));
	ivec2 second_tile = ivec2(int(second_index - second_row * uint(kTileDimension)), int(second_row));

	ivec2 first_pos = clamp(group_top_left + first_tile, ivec2(0, 0), last_pos);
	vec3 first_color = imageLoad(color_buffer, first_pos).rgb;
	float first_depth = get_depth(first_pos);
	vec3 second_color = vec3(0.0);
	float second_depth = 0.0;
	if (has_second) {
		ivec2 second_pos = clamp(group_top_left + second_tile, ivec2(0, 0), last_pos);
		second_color = imageLoad(color_buffer, second_pos).rgb;
		second_depth = get_depth(second_pos);
	}

	set_picture_exposure(average);
	store_color(uvec2(first_tile), expose(sanitize_hdr(first_color)));
	store_depth(uvec2(first_tile), first_depth);
	if (has_second) {
		store_color(uvec2(second_tile), expose(sanitize_hdr(second_color)));
		store_depth(uvec2(second_tile), second_depth);
	}

	// Wait for group threads to load store data.
	groupMemoryBarrier();
	barrier();
}

/*------------------------------------------------------------------------------
								VELOCITY
------------------------------------------------------------------------------*/

void depth_test_max(uvec2 pos, inout float max_depth, inout uvec2 max_pos) {
	float depth = load_depth(pos);

	if (depth > max_depth) {
		max_depth = depth;
		max_pos = pos;
	}
}

// Returns velocity with closest depth (3x3 neighborhood)
void get_closest_pixel_velocity_3x3(in uvec2 group_pos, uvec2 group_top_left, out vec2 velocity) {
	float max_depth = 0.0;
	uvec2 max_pos = group_pos;

	depth_test_max(group_pos + kOffsets3x3[0], max_depth, max_pos);
	depth_test_max(group_pos + kOffsets3x3[1], max_depth, max_pos);
	depth_test_max(group_pos + kOffsets3x3[2], max_depth, max_pos);
	depth_test_max(group_pos + kOffsets3x3[3], max_depth, max_pos);
	depth_test_max(group_pos + kOffsets3x3[4], max_depth, max_pos);
	depth_test_max(group_pos + kOffsets3x3[5], max_depth, max_pos);
	depth_test_max(group_pos + kOffsets3x3[6], max_depth, max_pos);
	depth_test_max(group_pos + kOffsets3x3[7], max_depth, max_pos);
	depth_test_max(group_pos + kOffsets3x3[8], max_depth, max_pos);

	// Velocity out
	ivec2 vel_pos = clamp(ivec2(group_top_left + max_pos) + kBorderSize, ivec2(0), ivec2(params.resolution) - ivec2(1));
	velocity = imageLoad(velocity_buffer, vel_pos).xy;
}

#ifdef GARDEN_TAA
vec4 get_front_pixel_velocity_3x3(uvec2 group_pos, uvec2 group_top_left, ivec2 pos_screen, vec4 center_vel) {
	float max_depth = 0.0;
	uvec2 max_pos = group_pos;
	for (int i = 0; i < 9; i++) {
		uvec2 pos = group_pos + kOffsets3x3[i];
		float depth = load_depth(pos);
		if (depth > max_depth) {
			max_depth = depth;
			max_pos = pos;
		}
	}
	ivec2 vel_pos = clamp(ivec2(group_top_left + max_pos) + kBorderSize, ivec2(0), ivec2(params.resolution) - ivec2(1));
	return vel_pos == pos_screen ? center_vel : imageLoad(velocity_buffer, vel_pos);
}
#endif

/*------------------------------------------------------------------------------
							  HISTORY SAMPLING
------------------------------------------------------------------------------*/

vec3 sample_catmull_rom_9(sampler2D stex, vec2 uv, vec2 resolution, vec2 inv_resolution) {
	vec2 sample_pos = uv * resolution;
	vec2 texPos1 = floor(sample_pos - 0.5f) + 0.5f;

	vec2 f = sample_pos - texPos1;
	vec2 f2 = f * f;

	vec2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
	vec2 w1 = 1.0f + f2 * (-2.5f + 1.5f * f);
	vec2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
	vec2 w3 = f2 * (-0.5f + 0.5f * f);

	vec2 w12 = w1 + w2;
	vec2 offset12 = w2 / w12;

	vec2 texPos0 = (texPos1 - 1.0f) * inv_resolution;
	vec2 texPos3 = (texPos1 + 2.0f) * inv_resolution;
	vec2 texPos12 = (texPos1 + offset12) * inv_resolution;

	vec3 row0 = textureLod(stex, vec2(texPos0.x, texPos0.y), 0.0).xyz * w0.x +
			textureLod(stex, vec2(texPos12.x, texPos0.y), 0.0).xyz * w12.x +
			textureLod(stex, vec2(texPos3.x, texPos0.y), 0.0).xyz * w3.x;
	vec3 row1 = textureLod(stex, vec2(texPos0.x, texPos12.y), 0.0).xyz * w0.x +
			textureLod(stex, vec2(texPos12.x, texPos12.y), 0.0).xyz * w12.x +
			textureLod(stex, vec2(texPos3.x, texPos12.y), 0.0).xyz * w3.x;
	vec3 row2 = textureLod(stex, vec2(texPos0.x, texPos3.y), 0.0).xyz * w0.x +
			textureLod(stex, vec2(texPos12.x, texPos3.y), 0.0).xyz * w12.x +
			textureLod(stex, vec2(texPos3.x, texPos3.y), 0.0).xyz * w3.x;

	return max(row0 * w0.y + row1 * w12.y + row2 * w3.y, 0.0f);
}

vec3 sample_wide_13(sampler2D stex, vec2 uv, vec2 resolution, vec2 inv_resolution) {
	vec2 sample_pos = uv * resolution;
	vec2 texel = floor(sample_pos - 0.5) + 0.5;
	vec2 f = sample_pos - texel;
	vec2 g = 1.0 - f;
	vec2 fg = f * g;

	vec2 w0 = fg * (0.160511 + f * (-0.091676 + f * (-0.199423 + f * 0.142508)));
	vec2 w1 = fg * (-0.727435 + f * (0.256969 + f * (0.561192 - f * 0.311618)));
	vec2 w2 = g + fg * (0.895870 + f * (-0.645254 + f * (-0.895558 + f * 0.524970)));
	vec2 w3 = f + fg * (0.895870 + g * (-0.645254 + g * (-0.895558 + g * 0.524970)));
	vec2 w4 = fg * (-0.727435 + g * (0.256969 + g * (0.561192 - g * 0.311618)));
	vec2 w5 = fg * (0.160511 + g * (-0.091676 + g * (-0.199423 + g * 0.142508)));
	vec2 w23 = w2 + w3;

	vec2 p0 = (texel - 2.0) * inv_resolution;
	vec2 p1 = (texel - 1.0) * inv_resolution;
	vec2 p23 = (texel + w3 / w23) * inv_resolution;
	vec2 p4 = (texel + 2.0) * inv_resolution;
	vec2 p5 = (texel + 3.0) * inv_resolution;

	vec2 near = w1 + w4;
	vec2 far = w0 + w5;
	vec2 arm = mix(w23, vec2(1.0), 0.25);
	vec2 corner = 0.8 * vec2(w1.y, w4.y);

	vec3 sum = textureLod(stex, p23, 0.0).rgb * (1.0 - dot(near, w23.yx) - dot(far, arm.yx) - near.x * (corner.x + corner.y));
	sum += (textureLod(stex, vec2(p1.x, p23.y), 0.0).rgb * w1.x + textureLod(stex, vec2(p4.x, p23.y), 0.0).rgb * w4.x) * w23.y;
	sum += (textureLod(stex, vec2(p23.x, p1.y), 0.0).rgb * w1.y + textureLod(stex, vec2(p23.x, p4.y), 0.0).rgb * w4.y) * w23.x;
	sum += (textureLod(stex, vec2(p0.x, p23.y), 0.0).rgb * w0.x + textureLod(stex, vec2(p5.x, p23.y), 0.0).rgb * w5.x) * arm.y;
	sum += (textureLod(stex, vec2(p23.x, p0.y), 0.0).rgb * w0.y + textureLod(stex, vec2(p23.x, p5.y), 0.0).rgb * w5.y) * arm.x;
	sum += (textureLod(stex, p1, 0.0).rgb * w1.x + textureLod(stex, vec2(p4.x, p1.y), 0.0).rgb * w4.x) * corner.x;
	sum += (textureLod(stex, vec2(p1.x, p4.y), 0.0).rgb * w1.x + textureLod(stex, p4, 0.0).rgb * w4.x) * corner.y;
	return max(sum, vec3(0.0));
}

/*------------------------------------------------------------------------------
							  HISTORY CLIPPING
------------------------------------------------------------------------------*/

// Based on "Temporal Reprojection Anti-Aliasing" - https://github.com/playdeadgames/temporal
vec3 clip_aabb(vec3 aabb_min, vec3 aabb_max, vec3 p, vec3 q) {
	vec3 r = q - p;
	vec3 rmax = (aabb_max - p.xyz);
	vec3 rmin = (aabb_min - p.xyz);

	if (r.x > rmax.x + FLT_MIN) {
		r *= (rmax.x / r.x);
	}
	if (r.y > rmax.y + FLT_MIN) {
		r *= (rmax.y / r.y);
	}
	if (r.z > rmax.z + FLT_MIN) {
		r *= (rmax.z / r.z);
	}

	if (r.x < rmin.x - FLT_MIN) {
		r *= (rmin.x / r.x);
	}
	if (r.y < rmin.y - FLT_MIN) {
		r *= (rmin.y / r.y);
	}
	if (r.z < rmin.z - FLT_MIN) {
		r *= (rmin.z / r.z);
	}

	return p + r;
}

// Clip history to the neighbourhood of the current sample
vec3 clip_history_3x3(uvec2 group_pos, vec3 color_history, vec2 velocity_closest, float remembered_spread, float spread_share) {
	// Sample a 3x3 neighbourhood
	vec3 s1 = load_color(group_pos + kOffsets3x3[0]);
	vec3 s2 = load_color(group_pos + kOffsets3x3[1]);
	vec3 s3 = load_color(group_pos + kOffsets3x3[2]);
	vec3 s4 = load_color(group_pos + kOffsets3x3[3]);
	vec3 s5 = load_color(group_pos + kOffsets3x3[4]);
	vec3 s6 = load_color(group_pos + kOffsets3x3[5]);
	vec3 s7 = load_color(group_pos + kOffsets3x3[6]);
	vec3 s8 = load_color(group_pos + kOffsets3x3[7]);
	vec3 s9 = load_color(group_pos + kOffsets3x3[8]);

	// Compute min and max (with an adaptive box size, which greatly reduces ghosting)
	vec3 color_avg = (s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8 + s9) * RPC_9;
	vec3 color_avg2 = ((s1 * s1) + (s2 * s2) + (s3 * s3) + (s4 * s4) + (s5 * s5) + (s6 * s6) + (s7 * s7) + (s8 * s8) + (s9 * s9)) * RPC_9;
	// Use variance clipping as described in https://developer.download.nvidia.com/gameworks/events/GDC2016/msalvi_temporal_supersampling.pdf
	float box_size = mix(0.0f, params.variance_dynamic, smoothstep(0.02f, 0.0f, length(velocity_closest)));
	vec3 spread = sqrt(abs(color_avg2 - (color_avg * color_avg)));
	vec3 dev = spread;
	if (params.spread_memory > 0.0) {
		spread_out = mix(dot(spread, vec3(0.299, 0.587, 0.114)) * spread_share, remembered_spread, params.spread_memory);
		dev = max(spread, vec3(min(spread_out, dot(color_avg, vec3(0.299, 0.587, 0.114)))));
	}
	dev *= box_size;
	vec3 color_min = color_avg - dev;
	vec3 color_max = color_avg + dev;

	vec3 color = clip_aabb(color_min, color_max, color_avg, color_history);

	// Clamp to prevent NaNs
	color = clamp(color, FLT_MIN, FLT_MAX);

	return color;
}

/*------------------------------------------------------------------------------
									TAA
------------------------------------------------------------------------------*/

const vec3 lumCoeff = vec3(0.299f, 0.587f, 0.114f);

float luminance(vec3 color) {
	return max(dot(color, lumCoeff), 0.0001f);
}

ivec2 clamp_reprojected_coord(vec2 uv_reprojected) {
	vec2 safe_uv = (any(isnan(uv_reprojected)) || any(isinf(uv_reprojected))) ? vec2(0.0) : clamp(uv_reprojected, vec2(0.0), vec2(1.0));
	return clamp(ivec2(safe_uv * params.resolution), ivec2(0), max(ivec2(params.resolution) - ivec2(1), ivec2(0)));
}

// This is "velocity disocclusion" as described by https://www.elopezr.com/temporal-aa-and-the-quest-for-the-holy-trail/.
// We use texel space, so our scale and threshold differ.
float get_factor_disocclusion(vec2 uv_reprojected, vec2 velocity, vec2 vel_px, vec2 velocity_previous) {
	if (any(isnan(uv_reprojected)) || any(isinf(uv_reprojected)) || any(isnan(velocity)) || any(isinf(velocity)) || any(isnan(velocity_previous)) || any(isinf(velocity_previous))) {
		return 1.0;
	}
	vec2 prev_velocity_texels = velocity_previous * params.resolution * params.step_ratio;
	float disocclusion = length(prev_velocity_texels - vel_px) - params.disocclusion_threshold;
	return clamp(disocclusion * DISOCCLUSION_SCALE, 0.0, 1.0);
}

#ifdef GARDEN_TAA
float get_factor_garden_disocclusion(vec2 uv_reprojected, vec2 velocity, float mask, float id, vec4 prev_vel_id) {
	if (any(isnan(uv_reprojected)) || any(isinf(uv_reprojected))) {
		return 1.0;
	}
	if (id > 0.5 && prev_vel_id.w > 0.5 && abs(id - prev_vel_id.w) > 0.5) {
		return 1.0;
	}
	if (any(isnan(velocity)) || any(isinf(velocity)) || any(isnan(prev_vel_id.xy)) || any(isinf(prev_vel_id.xy))) {
		return 1.0 - mask;
	}
	float disocclusion = length((prev_vel_id.xy * params.step_ratio - velocity) * params.resolution) - params.disocclusion_threshold;
	return clamp(disocclusion * DISOCCLUSION_SCALE, 0.0, 1.0) * (1.0 - mask);
}
#endif

#ifdef MODE_REJECTED_HISTORY
void store_rejected_history(uvec2 pos_screen, vec2 uv_reprojected, float factor_screen, float factor_disocclusion, float reactive, vec3 color_input, vec3 history, vec3 history_clipped) {
#ifdef GARDEN_TAA
	float id = imageLoad(velocity_buffer, ivec2(pos_screen)).w;
	float id_previous = imageLoad(last_velocity_buffer, clamp_reprojected_coord(uv_reprojected)).w;
	bool id_mismatch = id > 0.5 && id_previous > 0.5 && abs(id - id_previous) > 0.5;
#else
	bool id_mismatch = false;
#endif
	float clamped = max(smoothstep(0.02, 0.2, length(reinhard(history) - reinhard(history_clipped))), reactive);
	vec3 color = vec3(0.25 * luminance(reinhard(color_input))) + vec3(factor_disocclusion, clamped * (1.0 - factor_disocclusion), 0.0);
	if (factor_screen > 0.0) {
		color = vec3(0.0, 0.0, 1.0);
	} else if (id_mismatch) {
		color = vec3(1.0, 0.0, 1.0);
	}
	imageStore(rejected_buffer, ivec2(pos_screen), vec4(min(color, vec3(1.0)), 1.0));
}
#endif

vec3 temporal_antialiasing(uvec2 pos_group_top_left, uvec2 pos_group, uvec2 pos_screen, vec2 uv, vec2 inv_res, sampler2D tex_history, vec4 velocity_here, float reactive_raw, float water_react_raw) {
	// Get the velocity of the current pixel
#ifdef GARDEN_TAA
	vec4 velocity_mask_id = velocity_here;
	vec4 velocity_front = get_front_pixel_velocity_3x3(pos_group, pos_group_top_left, ivec2(pos_screen), velocity_mask_id);
	float mask_raw = max(velocity_mask_id.z, velocity_front.z);
	float mask = (isnan(mask_raw) || isinf(mask_raw)) ? 0.0 : clamp(mask_raw, 0.0, 1.0);
	vec2 velocity = mix(velocity_mask_id.xy, velocity_front.xy, mask);
#else
	vec2 velocity = velocity_here.xy;
#endif
	vec2 velocity_own = velocity;
	vec2 velocity_closest = vec2(0.0);
#ifdef GARDEN_TAA
	velocity_closest = velocity_front.xy;
#else
	get_closest_pixel_velocity_3x3(pos_group, pos_group_top_left, velocity_closest);
#endif
	if (any(isnan(velocity_closest)) || any(isinf(velocity_closest))) {
		velocity_closest = vec2(0.0);
	} else if (params.nearest_motion != 0u) {
		velocity = velocity_closest;
	}
	bool vel_ok = !(any(isnan(velocity)) || any(isinf(velocity)));
	if (!vel_ok) {
		velocity = vec2(0.0);
	}
	if (params.nearest_motion == 0u) {
		velocity_own = velocity;
	}

	// Get reprojected uv
	vec2 uv_reprojected = uv + velocity;

	bool in_screen = vel_ok && all(greaterThanEqual(uv_reprojected, vec2(0.0))) && all(lessThanEqual(uv_reprojected, vec2(1.0)));

	float reactive = (isnan(reactive_raw) || isinf(reactive_raw)) ? 1.0 : clamp(reactive_raw, 0.0, 1.0);
	bool use_history = vel_ok;
#ifndef MODE_REJECTED_HISTORY
	if (reactive >= 1.0 && params.spread_memory <= 0.0) {
		return expand(compress(load_color(pos_group)));
	}
	use_history = use_history && reactive < 1.0;
#endif

	ivec2 last_pos = clamp_reprojected_coord(uv_reprojected);
	vec4 last_velocity = imageLoad(last_velocity_buffer, last_pos);
	float kept = 1.0;
	if (params.spread_memory > 0.0) {
		kept = texelFetch(tex_history, last_pos, 0).a;
	}
	vec3 history_here = vec3(0.0);
	if (use_history) {
		if (params.sharp_history != 0u) {
			history_here = sample_wide_13(tex_history, uv_reprojected, params.resolution, inv_res);
		} else {
			history_here = sample_catmull_rom_9(tex_history, uv_reprojected, params.resolution, inv_res);
		}
	}

	vec2 vel_own_px = velocity_own * params.resolution;
#ifdef GARDEN_TAA
	float factor_disocclusion = get_factor_garden_disocclusion(uv_reprojected, velocity_own, mask, velocity_mask_id.w, last_velocity);
#else
	float factor_disocclusion = get_factor_disocclusion(uv_reprojected, velocity_own, vel_own_px, last_velocity.xy);
#endif
	float remembered_spread = 0.0;
	float spread_share = 1.0;
	if (params.spread_memory > 0.0 && in_screen) {
		float slip = length(last_velocity.xy * (params.time_ratio * params.resolution) - vel_own_px);
		slip = max(slip - length(vel_own_px), length((velocity_closest - velocity_own) * params.resolution));
		spread_share = 1.0 - smoothstep(0.25, 1.0, slip * params.spread_loss_per_pixel);
		if (isnan(spread_share)) {
			spread_share = 0.0;
		}
		remembered_spread = (1.0 / clamp(kept, 0.5, 1.0) - 1.0) * (1.0 - factor_disocclusion) * spread_share;
		remembered_spread *= 1.0 - smoothstep(0.5, 2.0, length((velocity - velocity_own) * params.resolution));
#ifdef GARDEN_TAA
		remembered_spread *= 1.0 - mask;
#endif
		if (isnan(remembered_spread)) {
			remembered_spread = 0.0;
		}
	}

	// Get input color
	vec3 color_input = load_color(pos_group);

	vec3 color_history = use_history ? expose(sanitize_hdr(history_here)) : color_input;
#ifdef MODE_REJECTED_HISTORY
	vec3 history_unclipped = color_history;
#endif

	// Clip history to the neighbourhood of the current sample (fixes a lot of the ghosting).
	color_history = clip_history_3x3(pos_group, color_history, velocity_closest, remembered_spread, spread_share);

	// Compute blend factor
	float new_share = max(params.new_share, min(RPC_16, length(velocity * params.resolution) * params.share_per_pixel));
	float blend_factor = new_share;
	{
		// If re-projected UV is out of screen, converge to current color immediately.
		float factor_screen = in_screen ? 0.0 : 1.0;

		// Increase blend factor when there is disocclusion (fixes a lot of the remaining ghosting).
		blend_factor = clamp(blend_factor + factor_screen + factor_disocclusion, 0.0, 1.0);
#ifdef MODE_REJECTED_HISTORY
		store_rejected_history(pos_screen, uv_reprojected, factor_screen, factor_disocclusion, reactive, color_input, history_unclipped, color_history);
#endif
	}
	blend_factor = max(blend_factor, reactive);

	// Resolve
	vec3 color_resolved = vec3(0.0);
	{
		// Tonemap
		color_history = compress(color_history);
		color_input = compress(color_input);

		// Reduce flickering
		float lum_color = luminance(color_input);
		float lum_history = luminance(color_history);
		float diff = abs(lum_color - lum_history) / max(lum_color, max(lum_history, 1.001));
		diff = 1.0 - diff;
		diff = diff * diff;
#ifdef GARDEN_TAA
		diff = mix(diff, 1.0, mask);
#endif
		diff = mix(diff, 1.0, reactive);
		blend_factor = mix(0.0, blend_factor, diff);
		if (params.exposure_scale > 0.0) {
			blend_factor = max(blend_factor, new_share * 0.25);
		}

		float water_react = (isnan(water_react_raw) || isinf(water_react_raw)) ? 1.0 : clamp(water_react_raw, 0.0, 1.0);
		blend_factor = max(blend_factor, water_react);

		// Lerp/blend
		color_resolved = mix(color_history, color_input, blend_factor);

		// Inverse tonemap
		color_resolved = expand(color_resolved);
	}

	return color_resolved;
}

void main() {
	const vec2 inv_res = 1.0 / params.resolution;
	const vec2 uv = (vec2(gl_GlobalInvocationID.xy) + 0.5f) * inv_res;
	const ivec2 pos_inside = min(ivec2(gl_GlobalInvocationID.xy), ivec2(params.resolution) - ivec2(1));

	float average = texelFetch(average_luminance, ivec2(0), 0).r;
	vec4 velocity_here = imageLoad(velocity_buffer, pos_inside);
	float reactive_raw = texelFetch(reactive_buffer, pos_inside, 0).r;
	float water_react_raw = textureLod(water_reactivity, uv, 0.0).r;
	populate_group_shared_memory(gl_WorkGroupID.xy, gl_LocalInvocationIndex, average);

	// Out of bounds check
	if (any(greaterThanEqual(vec2(gl_GlobalInvocationID.xy), params.resolution))) {
		return;
	}

	const uvec2 pos_group = gl_LocalInvocationID.xy;
	const uvec2 pos_group_top_left = gl_WorkGroupID.xy * kGroupSize - kBorderSize;
	const uvec2 pos_screen = gl_GlobalInvocationID.xy;

	vec3 result = temporal_antialiasing(pos_group_top_left, pos_group, pos_screen, uv, inv_res, history_buffer, velocity_here, reactive_raw, water_react_raw);
	if (params.rounding_step > 0u) {
		result = round_by_chance(result, vec2(pos_screen));
	}
	imageStore(output_buffer, ivec2(gl_GlobalInvocationID.xy), vec4(result, params.spread_memory > 0.0 ? 1.0 / (1.0 + spread_out) : 1.0));
}

#endif
