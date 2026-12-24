#[compute]

#version 450

#VERSION_DEFINES

#include "../oct_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#define FLAG_HORIZONTAL (1 << 0)
#define FLAG_USE_BLUR_SECTION (1 << 1)
#define FLAG_USE_ORTHOGONAL_PROJECTION (1 << 2)
#define FLAG_DOF_NEAR_FIRST_TAP (1 << 3)
#define FLAG_GLOW_FIRST_PASS (1 << 4)
#define FLAG_FLIP_Y (1 << 5)
#define FLAG_FORCE_LUMINANCE (1 << 6)
#define FLAG_COPY_ALL_SOURCE (1 << 7)
#define FLAG_ALPHA_TO_ONE (1 << 8)
#define FLAG_SANITIZE_INF_NAN (1 << 9)

layout(push_constant, std430) uniform Params {
	ivec4 section;
	ivec2 target;
	uint flags;
	float luminance_multiplier;
	// Glow.
	float glow_strength;
	float glow_bloom;
	float glow_hdr_threshold;
	float glow_hdr_scale;

	float glow_exposure;
	float glow_white;
	float glow_luminance_cap;
	float glow_auto_exposure_scale;
	// DOF.
	float camera_z_far;
	float camera_z_near;
	// Octmap.
	vec2 octmap_border_size;

	vec4 set_color;
}
params;

#ifdef MODE_OCTMAP_ARRAY_TO_PANORAMA
layout(set = 0, binding = 0) uniform sampler2DArray source_color;
#elif defined(MODE_OCTMAP_TO_PANORAMA)
layout(set = 0, binding = 0) uniform sampler2D source_color;
#elif !defined(MODE_SET_COLOR)
layout(set = 0, binding = 0) uniform sampler2D source_color;
#endif

#ifdef GLOW_USE_AUTO_EXPOSURE
layout(set = 1, binding = 0) uniform sampler2D source_auto_exposure;
#endif

#if defined(MODE_LINEARIZE_DEPTH_COPY) || defined(MODE_SIMPLE_COPY_DEPTH)
layout(r32f, set = 3, binding = 0) uniform restrict writeonly image2D dest_buffer;
#elif defined(DST_IMAGE_8BIT)
layout(rgba8, set = 3, binding = 0) uniform restrict writeonly image2D dest_buffer;
#elif defined(MODE_MIPMAP_CHAIN)
layout(rgba16f, set = 3, binding = 0) uniform restrict writeonly image2D dest_levels[5];
#else
layout(rgba16f, set = 3, binding = 0) uniform restrict writeonly image2D dest_buffer;
#endif

#ifdef MODE_MIPMAP_CHAIN
shared vec4 level_cache[64];

vec4 mean_of_four(vec4 p_sum) {
	vec4 color = p_sum / 4.0;
	color = mix(color, vec4(100.0, 100.0, 100.0, 1.0), isinf(color));
	color = mix(color, vec4(100.0, 100.0, 100.0, 1.0), isnan(color));
	return vec4(unpackHalf2x16(packHalf2x16(color.rg)), unpackHalf2x16(packHalf2x16(color.ba)));
}

#define MAKE_LEVEL(m_level, m_step) \
	memoryBarrierShared(); \
	barrier(); \
	if (params.section.x >= m_level && ((gl_LocalInvocationID.x | gl_LocalInvocationID.y) & (2u * m_step - 1u)) == 0u) { \
		ivec2 level_pos = pos >> (m_level - 1); \
		bool inside = all(lessThan(level_pos, max(params.section.zw >> (m_level - 1), ivec2(1)))); \
		vec4 color = mean_of_four(level_cache[index] + level_cache[index + 8u * m_step] + level_cache[index + m_step] + level_cache[index + 9u * m_step]); \
		level_cache[index] = inside ? color : vec4(0.0); \
		if (inside) { \
			imageStore(dest_levels[m_level], level_pos, color); \
		} \
	}
#endif

#ifdef MODE_GAUSSIAN_BLUR
shared vec4 local_cache[256];
shared vec4 temp_cache[128];
#endif

void main() {
	// Pixel being shaded
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);

#if !defined(MODE_GAUSSIAN_BLUR) && !defined(MODE_MIPMAP_CHAIN)
	if (any(greaterThanEqual(pos, params.section.zw))) { //too large, do nothing
		return;
	}
#endif

#ifdef MODE_MIPMAP

	ivec2 base_pos = (pos + params.section.xy) << 1;
	vec4 color = texelFetch(source_color, base_pos, 0);
	color += texelFetch(source_color, base_pos + ivec2(0, 1), 0);
	color += texelFetch(source_color, base_pos + ivec2(1, 0), 0);
	color += texelFetch(source_color, base_pos + ivec2(1, 1), 0);
	color /= 4.0;
	color = mix(color, vec4(100.0, 100.0, 100.0, 1.0), isinf(color));
	color = mix(color, vec4(100.0, 100.0, 100.0, 1.0), isnan(color));

	imageStore(dest_buffer, pos + params.target, color);
#endif

#ifdef MODE_MIPMAP_CHAIN

	ivec2 base_pos = pos << 1;
	const ivec2 offsets[4] = ivec2[4](ivec2(0, 0), ivec2(0, 1), ivec2(1, 0), ivec2(1, 1));
	vec4 sum = vec4(0.0);
	for (int i = 0; i < 4; i++) {
		ivec2 from = base_pos + offsets[i];
		vec4 texel = texelFetch(source_color, from, 0);
		if (all(lessThan(from, params.target))) {
			imageStore(dest_levels[0], from, texel);
		}
		sum += texel;
	}
	uint index = gl_LocalInvocationIndex;
	bool inside_first = all(lessThan(pos, params.section.zw));
	vec4 first = mean_of_four(sum);
	level_cache[index] = inside_first ? first : vec4(0.0);
	if (inside_first) {
		imageStore(dest_levels[1], pos, first);
	}
	MAKE_LEVEL(2, 1u)
	MAKE_LEVEL(3, 2u)
	MAKE_LEVEL(4, 4u)
#endif

#ifdef MODE_GAUSSIAN_BLUR

	// First pass copy texture into 16x16 local memory for every 8x8 thread block
	vec2 inv_section = 1.0 / params.section.zw;
	vec2 quad_center_uv = clamp(vec2(params.section.xy + gl_GlobalInvocationID.xy + gl_LocalInvocationID.xy - 3.5) * inv_section, 0.5 * inv_section, 1.0 - 1.5 * inv_section);
	uint dest_index = gl_LocalInvocationID.x * 2 + gl_LocalInvocationID.y * 2 * 16;

	vec4 taps[4];
	taps[0] = textureLod(source_color, quad_center_uv, 0);
	taps[1] = textureLod(source_color, quad_center_uv + vec2(inv_section.x, 0.0), 0);
	taps[2] = textureLod(source_color, quad_center_uv + vec2(0.0, inv_section.y), 0);
	taps[3] = textureLod(source_color, quad_center_uv + inv_section, 0);

#ifdef MODE_GLOW
	vec3 tonemap_col = vec3(0.0);
	bool is_first_pass = bool(params.flags & FLAG_GLOW_FIRST_PASS);
	if (is_first_pass) {
		float exposure_gain = params.glow_exposure;
#ifdef GLOW_USE_AUTO_EXPOSURE
		float auto_exposure = texelFetch(source_auto_exposure, ivec2(0, 0), 0).r;
		float exposure_denom = auto_exposure / max(params.glow_auto_exposure_scale, 1e-6);
		exposure_gain /= (isnan(exposure_denom) || isinf(exposure_denom)) ? 1.0 : max(exposure_denom, 1e-6);
#endif
		tonemap_col = vec3(0.299, 0.587, 0.114) / max(params.glow_luminance_cap, 6.0);
		for (int t = 0; t < 4; t++) {
			vec4 sample_val = taps[t];
			bvec3 bad = bvec3(isnan(sample_val.r) || isinf(sample_val.r), isnan(sample_val.g) || isinf(sample_val.g), isnan(sample_val.b) || isinf(sample_val.b));
			sample_val.rgb = mix(clamp(sample_val.rgb, vec3(0.0), vec3(65504.0)), vec3(0.0), bad);
			sample_val.rgb = clamp(sample_val.rgb * exposure_gain, vec3(0.0), vec3(65504.0));
			taps[t] = sample_val / (1.0 + dot(sample_val.rgb, tonemap_col));
		}
	}
	const float kernel[5] = { 0.2026, 0.1790, 0.1240, 0.0672, 0.0285 };
#else
	const float kernel[4] = { 0.214607, 0.189879, 0.131514, 0.071303 };
#endif
	local_cache[dest_index] = taps[0];
	local_cache[dest_index + 1] = taps[1];
	local_cache[dest_index + 16] = taps[2];
	local_cache[dest_index + 16 + 1] = taps[3];
	memoryBarrierShared();
	barrier();

	uint read_index = gl_LocalInvocationID.x + gl_LocalInvocationID.y * 32 + 4;
	vec4 color_top = local_cache[read_index] * kernel[0] +
			(local_cache[read_index + 1] + local_cache[read_index - 1]) * kernel[1] +
			(local_cache[read_index + 2] + local_cache[read_index - 2]) * kernel[2] +
			(local_cache[read_index + 3] + local_cache[read_index - 3]) * kernel[3];
#ifdef MODE_GLOW
	color_top += (local_cache[read_index + 4] + local_cache[read_index - 4]) * kernel[4];
#endif // MODE_GLOW

	uint read_bottom = read_index + 16;
	vec4 color_bottom = local_cache[read_bottom] * kernel[0] +
			(local_cache[read_bottom + 1] + local_cache[read_bottom - 1]) * kernel[1] +
			(local_cache[read_bottom + 2] + local_cache[read_bottom - 2]) * kernel[2] +
			(local_cache[read_bottom + 3] + local_cache[read_bottom - 3]) * kernel[3];
#ifdef MODE_GLOW
	color_bottom += (local_cache[read_bottom + 4] + local_cache[read_bottom - 4]) * kernel[4];
#endif // MODE_GLOW

	uint write_index = gl_LocalInvocationID.y * 2 + gl_LocalInvocationID.x * 16;

	temp_cache[write_index] = color_top;
	temp_cache[write_index + 1] = color_bottom;

	memoryBarrierShared();
	barrier();

	if (any(greaterThanEqual(pos, params.section.zw))) {
		return;
	}

	uint index = gl_LocalInvocationID.y + gl_LocalInvocationID.x * 16 + 4;
	vec4 color = temp_cache[index] * kernel[0] +
			(temp_cache[index + 1] + temp_cache[index - 1]) * kernel[1] +
			(temp_cache[index + 2] + temp_cache[index - 2]) * kernel[2] +
			(temp_cache[index + 3] + temp_cache[index - 3]) * kernel[3];
#ifdef MODE_GLOW
	color += (temp_cache[index + 4] + temp_cache[index - 4]) * kernel[4];

	if (is_first_pass) {
		color.rgb = max(color.rgb, vec3(0.0));
		color /= max(1.0 - dot(color.rgb, tonemap_col), 1e-5);
		color *= params.glow_strength;
		float max_value = max(color.r, max(color.g, color.b));
		float feedback = max(smoothstep(params.glow_hdr_threshold, params.glow_hdr_threshold + max(params.glow_hdr_scale, 1e-5), max_value), params.glow_bloom);
		color = min(max(color * feedback, vec4(0.0)), vec4(params.glow_luminance_cap));
	} else {
		color *= params.glow_strength;
	}
#endif // MODE_GLOW
	imageStore(dest_buffer, pos + params.target, color);

#endif // MODE_GAUSSIAN_BLUR

#ifdef MODE_SIMPLE_COPY

	vec4 color;
	if (bool(params.flags & FLAG_COPY_ALL_SOURCE)) {
		vec2 uv = vec2(pos) / vec2(params.section.zw);
		if (bool(params.flags & FLAG_FLIP_Y)) {
			uv.y = 1.0 - uv.y;
		}
		color = textureLod(source_color, uv, 0.0);

	} else {
		color = texelFetch(source_color, pos + params.section.xy, 0);

		if (bool(params.flags & FLAG_FLIP_Y)) {
			pos.y = params.section.w - pos.y - 1;
		}
	}

	if (bool(params.flags & FLAG_FORCE_LUMINANCE)) {
		color.rgb = vec3(max(max(color.r, color.g), color.b));
	}

	if (bool(params.flags & FLAG_ALPHA_TO_ONE)) {
		color.a = 1.0;
	}

	if (bool(params.flags & FLAG_SANITIZE_INF_NAN)) {
		color = mix(color, vec4(100.0, 100.0, 100.0, 1.0), isinf(color));
		color = mix(color, vec4(100.0, 100.0, 100.0, 1.0), isnan(color));
	}

	imageStore(dest_buffer, pos + params.target, color);

#endif // MODE_SIMPLE_COPY

#ifdef MODE_SIMPLE_COPY_DEPTH

	vec4 color = texelFetch(source_color, pos + params.section.xy, 0);

	if (bool(params.flags & FLAG_FLIP_Y)) {
		pos.y = params.section.w - pos.y - 1;
	}

	imageStore(dest_buffer, pos + params.target, vec4(color.r));

#endif // MODE_SIMPLE_COPY_DEPTH

#ifdef MODE_LINEARIZE_DEPTH_COPY

	float depth = texelFetch(source_color, pos + params.section.xy, 0).r;
	depth = depth * 2.0 - 1.0;
	depth = 2.0 * params.camera_z_near * params.camera_z_far / (params.camera_z_far + params.camera_z_near - depth * (params.camera_z_far - params.camera_z_near));
	vec4 color = vec4(depth / params.camera_z_far);

	if (bool(params.flags & FLAG_FLIP_Y)) {
		pos.y = params.section.w - pos.y - 1;
	}

	imageStore(dest_buffer, pos + params.target, color);
#endif // MODE_LINEARIZE_DEPTH_COPY

#if defined(MODE_OCTMAP_TO_PANORAMA) || defined(MODE_OCTMAP_ARRAY_TO_PANORAMA)

	const float PI = 3.14159265359;
	vec2 uv = vec2(pos) / vec2(params.section.zw);
	if (bool(params.flags & FLAG_FLIP_Y)) {
		uv.y = 1.0 - uv.y;
	}
	float phi = uv.x * 2.0 * PI;
	float theta = uv.y * PI;

	vec3 normal;
	normal.x = sin(phi) * sin(theta) * -1.0;
	normal.y = cos(theta);
	normal.z = cos(phi) * sin(theta) * -1.0;

#ifdef MODE_OCTMAP_TO_PANORAMA
	vec4 color = textureLod(source_color, vec3_to_oct_with_border(normal, params.octmap_border_size), params.camera_z_far); //the biggest the lod the least the acne
#else
	vec4 color = textureLod(source_color, vec3(vec3_to_oct_with_border(normal, params.octmap_border_size), params.camera_z_far), 0.0); //the biggest the lod the least the acne
#endif
	imageStore(dest_buffer, pos + params.target, color * params.luminance_multiplier);
#endif // defined(MODE_OCTMAP_TO_PANORAMA) || defined(MODE_OCTMAP_ARRAY_TO_PANORAMA)

#ifdef MODE_SET_COLOR
	imageStore(dest_buffer, pos + params.target, params.set_color);
#endif
}
