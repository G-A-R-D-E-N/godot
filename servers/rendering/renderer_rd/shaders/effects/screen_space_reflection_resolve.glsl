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

void get_sample(float depth, vec3 normal, float roughness, ivec2 pixel_pos, ivec2 half_max, vec2 inv_half_size, float inv_exposure, out vec4 color, out float weight) {
	ivec2 clamped_pos = clamp(pixel_pos, ivec2(0), half_max);
	float sample_depth = texelFetch(source_depth_half, clamped_pos, 0).x;
	vec4 sample_normal_roughness = texelFetch(source_normal_roughness_half, clamped_pos, 0);
	vec3 sample_normal_raw = sample_normal_roughness.xyz * 2.0 - 1.0;
	float sample_normal_len_sq = dot(sample_normal_raw, sample_normal_raw);
	vec3 sample_normal = sample_normal_len_sq > 1e-8 ? sample_normal_raw * inversesqrt(sample_normal_len_sq) : vec3(0.0, 0.0, 1.0);
	float sample_roughness = min(sample_normal_roughness.w, 1.0 - sample_normal_roughness.w) * (255.0 / 127.0);

	const float DEPTH_FACTOR = 2048.0;
	const float NORMAL_FACTOR = 32.0;
	const float ROUGHNESS_FACTOR = 16.0;

	float depth_diff = abs(depth - sample_depth);
	float normal_diff = clamp(1.0 - dot(normal, sample_normal), 0.0, 1.0);
	float roughness_diff = abs(roughness - sample_roughness);
	float exponent = depth_diff * DEPTH_FACTOR + normal_diff * NORMAL_FACTOR + roughness_diff * ROUGHNESS_FACTOR;
	if (exponent >= 88.7) {
		color = vec4(0.0);
		weight = 0.0;
		return;
	}

	vec2 uv = (vec2(clamped_pos) + 0.5) * inv_half_size;

	float mip_level = texelFetch(source_mip_level, clamped_pos, 0).x * 14.0;
	color = textureLod(source_color, uv, mip_level);
	if (any(isnan(color)) || any(isinf(color))) {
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
	weight = exp(-exponent);
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);

	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	float depth = texelFetch(source_depth, pixel_pos, 0).x;
	if (depth <= 0.0) {
		imageStore(output_color, pixel_pos, vec4(0.0));
		return;
	}
	vec4 normal_roughness = texelFetch(source_normal_roughness, pixel_pos, 0);
	vec3 normal_raw = normal_roughness.xyz * 2.0 - 1.0;
	float normal_len_sq = dot(normal_raw, normal_raw);
	vec3 normal = normal_len_sq > 1e-8 ? normal_raw * inversesqrt(normal_len_sq) : vec3(0.0, 0.0, 1.0);
	float roughness = min(normal_roughness.w, 1.0 - normal_roughness.w) * (255.0 / 127.0);

	ivec2 half_size = max(textureSize(source_depth_half, 0), ivec2(1));
	ivec2 half_max = half_size - ivec2(1);
	vec2 inv_half_size = 1.0 / vec2(half_size);
	ivec2 half_base = (pixel_pos - 1) / 2;

	vec4 half_roughness = textureGather(source_normal_roughness_half, vec2(half_base + 1) * inv_half_size, 3);
	half_roughness = min(half_roughness, vec4(1.0) - half_roughness) * (255.0 / 127.0);
	if (all(greaterThanEqual(half_roughness, vec4(0.7)))) {
		imageStore(output_color, pixel_pos, vec4(0.0));
		return;
	}

	float inv_exposure = max(texelFetch(source_exposure, ivec2(0, 0), 0).r, 1e-6) / max(params.exposure, 1e-6);

	vec2 half_tex_coord = (pixel_pos + 0.5) * 0.5;
	vec2 bilinear_weights = fract(half_tex_coord);

	vec4 color0, color1, color2, color3;
	float weight0, weight1, weight2, weight3;

	get_sample(depth, normal, roughness, half_base + ivec2(0, 0), half_max, inv_half_size, inv_exposure, color0, weight0);
	get_sample(depth, normal, roughness, half_base + ivec2(1, 0), half_max, inv_half_size, inv_exposure, color1, weight1);
	get_sample(depth, normal, roughness, half_base + ivec2(0, 1), half_max, inv_half_size, inv_exposure, color2, weight2);
	get_sample(depth, normal, roughness, half_base + ivec2(1, 1), half_max, inv_half_size, inv_exposure, color3, weight3);

	weight0 *= bilinear_weights.x * bilinear_weights.y;
	weight1 *= (1.0 - bilinear_weights.x) * bilinear_weights.y;
	weight2 *= bilinear_weights.x * (1.0 - bilinear_weights.y);
	weight3 *= (1.0 - bilinear_weights.x) * (1.0 - bilinear_weights.y);

	vec4 result_color = color0 * weight0 + color1 * weight1 + color2 * weight2 + color3 * weight3;
	float result_weight = weight0 + weight1 + weight2 + weight3;
	if (result_weight > 0.0) {
		result_color /= result_weight;
	} else {
		result_color = vec4(0.0);
	}
	if (any(isnan(result_color)) || any(isinf(result_color))) {
		result_color = vec4(0.0);
	} else {
		result_color.rgb = clamp(result_color.rgb, vec3(0.0), vec3(65000.0));
		result_color.a = clamp(result_color.a, 0.0, 1.0);
	}

	imageStore(output_color, pixel_pos, result_color);
}
