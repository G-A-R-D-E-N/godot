#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_depth;
layout(set = 0, binding = 1) uniform sampler2D source_normal_roughness;
layout(set = 0, binding = 2) uniform sampler2D source_depth_half;
layout(set = 0, binding = 3) uniform sampler2D source_normal_roughness_half;
layout(set = 0, binding = 4) uniform sampler2D source_color;
layout(set = 0, binding = 5) uniform sampler2D source_mip_level;
layout(rgba16f, set = 0, binding = 6) uniform restrict writeonly image2D output_color;
layout(set = 0, binding = 7) uniform sampler2D source_exposure;

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	float exposure;
	int pad;
}
params;

shared float s_half_depth[6][6];
shared vec4 s_half_nr[6][6];
shared float s_inv_exposure;
shared ivec2 s_half_max;
shared vec2 s_inv_half_size;
shared uint s_tile_any_glossy;

void get_sample(float depth, vec3 normal, float roughness, ivec2 pixel_pos, ivec2 tile_origin, ivec2 half_max, vec2 inv_half_size, float inv_exposure, out vec4 color, out float weight) {
	ivec2 local_half = pixel_pos - tile_origin;
	float sample_depth = s_half_depth[local_half.y][local_half.x];

	const float DEPTH_FACTOR = 2048.0;
	const float NORMAL_FACTOR = 32.0;
	const float ROUGHNESS_FACTOR = 16.0;

	float depth_diff = abs(depth - sample_depth);
	float depth_term = depth_diff * DEPTH_FACTOR;
	if (depth_term >= 88.7) {
		color = vec4(0.0);
		weight = 0.0;
		return;
	}

	vec4 sample_normal_roughness = s_half_nr[local_half.y][local_half.x];
	vec3 sample_normal = sample_normal_roughness.xyz;
	float sample_roughness = sample_normal_roughness.w;

	float normal_diff = clamp(1.0 - dot(normal, sample_normal), 0.0, 1.0);
	float roughness_diff = abs(roughness - sample_roughness);
	float exponent = depth_term + normal_diff * NORMAL_FACTOR + roughness_diff * ROUGHNESS_FACTOR;
	if (exponent >= 88.7) {
		color = vec4(0.0);
		weight = 0.0;
		return;
	}

	ivec2 clamped_pos = clamp(pixel_pos, ivec2(0), half_max);
	vec2 uv = (vec2(clamped_pos) + 0.5) * inv_half_size;

	float mip_level = texelFetch(source_mip_level, clamped_pos, 0).x * 14.0;
	color = textureLod(source_color, uv, mip_level);
	if (any(equal(floatBitsToUint(color) & uvec4(0x7f800000u), uvec4(0x7f800000u)))) {
		color = vec4(0.0);
		weight = 0.0;
		return;
	}

	const vec3 rec709_luminance_weights = vec3(0.2126, 0.7152, 0.0722);
	if (any(notEqual(color.rgb, vec3(0.0)))) {
		color.rgb *= inv_exposure / max(1.0 - dot(color.rgb, rec709_luminance_weights), 1e-4);
		color.rgb = clamp(color.rgb, vec3(0.0), vec3(65000.0));
	}
	color.a = clamp(color.a, 0.0, 1.0);
	weight = exp2(-exponent * 1.4426950408889634);
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	uint lid = gl_LocalInvocationIndex;

	ivec2 tile_origin = ivec2(gl_WorkGroupID.xy) * 4 - ivec2(1);

	if (lid == 0u) {
		ivec2 hs = max(textureSize(source_depth_half, 0), ivec2(1));
		s_half_max = hs - ivec2(1);
		s_inv_half_size = 1.0 / vec2(hs);
		s_inv_exposure = max(texelFetch(source_exposure, ivec2(0, 0), 0).r, 1e-6) / max(params.exposure, 1e-6);
		s_tile_any_glossy = 0u;
	}
	memoryBarrierShared();
	barrier();

	ivec2 half_max = s_half_max;
	ivec2 preload_hp = ivec2(0);
	int preload_tx = 0;
	int preload_ty = 0;
	vec3 preload_nr_xyz = vec3(0.0);
	float preload_r = 1.0;
	if (lid < 36u) {
		preload_ty = int((lid * 43u) >> 8u);
		preload_tx = int(lid - uint(preload_ty) * 6u);
		preload_hp = clamp(tile_origin + ivec2(preload_tx, preload_ty), ivec2(0), half_max);
		vec4 nr = texelFetch(source_normal_roughness_half, preload_hp, 0);
		preload_nr_xyz = nr.xyz;
		preload_r = min(nr.w, 1.0 - nr.w) * (255.0 / 127.0);
		if (preload_r < 0.7) {
			atomicOr(s_tile_any_glossy, 1u);
		}
	}
	memoryBarrierShared();
	barrier();

	if (s_tile_any_glossy == 0u) {
		if (all(lessThan(pixel_pos, params.screen_size))) {
			imageStore(output_color, pixel_pos, vec4(0.0));
		}
		return;
	}

	if (lid < 36u) {
		vec3 nr_raw = preload_nr_xyz * 2.0 - 1.0;
		float nr_len_sq = dot(nr_raw, nr_raw);
		vec3 nr_normal = nr_len_sq > 1e-8 ? nr_raw * inversesqrt(nr_len_sq) : vec3(0.0, 0.0, 1.0);
		s_half_nr[preload_ty][preload_tx] = vec4(nr_normal, preload_r);
		s_half_depth[preload_ty][preload_tx] = texelFetch(source_depth_half, preload_hp, 0).x;
	}
	memoryBarrierShared();
	barrier();

	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	float depth = texelFetch(source_depth, pixel_pos, 0).x;
	if (depth <= 0.0) {
		imageStore(output_color, pixel_pos, vec4(0.0));
		return;
	}

	ivec2 half_base = (pixel_pos - 1) / 2;
	ivec2 lb = half_base - tile_origin;
	vec4 half_roughness = vec4(
			s_half_nr[lb.y][lb.x].w,
			s_half_nr[lb.y][lb.x + 1].w,
			s_half_nr[lb.y + 1][lb.x].w,
			s_half_nr[lb.y + 1][lb.x + 1].w);
	if (all(greaterThanEqual(half_roughness, vec4(0.7)))) {
		imageStore(output_color, pixel_pos, vec4(0.0));
		return;
	}

	vec2 inv_half_size = s_inv_half_size;

	vec4 normal_roughness = texelFetch(source_normal_roughness, pixel_pos, 0);
	vec3 normal_raw = normal_roughness.xyz * 2.0 - 1.0;
	float normal_len_sq = dot(normal_raw, normal_raw);
	vec3 normal = normal_len_sq > 1e-8 ? normal_raw * inversesqrt(normal_len_sq) : vec3(0.0, 0.0, 1.0);
	float roughness = min(normal_roughness.w, 1.0 - normal_roughness.w) * (255.0 / 127.0);

	float inv_exposure = s_inv_exposure;

	vec2 half_tex_coord = (pixel_pos + 0.5) * 0.5;
	vec2 bilinear_weights = fract(half_tex_coord);

	vec4 color0, color1, color2, color3;
	float weight0, weight1, weight2, weight3;

	get_sample(depth, normal, roughness, half_base + ivec2(0, 0), tile_origin, half_max, inv_half_size, inv_exposure, color0, weight0);
	get_sample(depth, normal, roughness, half_base + ivec2(1, 0), tile_origin, half_max, inv_half_size, inv_exposure, color1, weight1);
	get_sample(depth, normal, roughness, half_base + ivec2(0, 1), tile_origin, half_max, inv_half_size, inv_exposure, color2, weight2);
	get_sample(depth, normal, roughness, half_base + ivec2(1, 1), tile_origin, half_max, inv_half_size, inv_exposure, color3, weight3);

	vec2 inv_bw = vec2(1.0) - bilinear_weights;
	weight0 *= bilinear_weights.x * bilinear_weights.y;
	weight1 *= inv_bw.x * bilinear_weights.y;
	weight2 *= bilinear_weights.x * inv_bw.y;
	weight3 *= inv_bw.x * inv_bw.y;

	vec4 result_color = color0 * weight0 + color1 * weight1 + color2 * weight2 + color3 * weight3;
	float result_weight = weight0 + weight1 + weight2 + weight3;
	if (result_weight > 0.0) {
		result_color /= result_weight;
	} else {
		result_color = vec4(0.0);
	}
	if (any(equal(floatBitsToUint(result_color) & uvec4(0x7f800000u), uvec4(0x7f800000u)))) {
		result_color = vec4(0.0);
	} else {
		result_color.rgb = clamp(result_color.rgb, vec3(0.0), vec3(65000.0));
		result_color.a = clamp(result_color.a, 0.0, 1.0);
	}

	imageStore(output_color, pixel_pos, result_color);
}
