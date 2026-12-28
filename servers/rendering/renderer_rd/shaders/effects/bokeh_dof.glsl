#[compute]

#version 450

#VERSION_DEFINES

#define BLOCK_SIZE 8

layout(local_size_x = BLOCK_SIZE, local_size_y = BLOCK_SIZE, local_size_z = 1) in;

#ifdef MODE_GEN_BLUR_SIZE
layout(rgba16f, set = 0, binding = 0) uniform restrict image2D color_image;
layout(set = 1, binding = 0) uniform sampler2D source_depth;
#endif

#if defined(MODE_BOKEH_BOX) || defined(MODE_BOKEH_HEXAGONAL) || defined(MODE_BOKEH_CIRCULAR)
layout(set = 1, binding = 0) uniform sampler2D color_texture;
layout(rgba16f, set = 0, binding = 0) uniform restrict writeonly image2D bokeh_image;
#endif

#ifdef MODE_COMPOSITE_BOKEH
layout(rgba16f, set = 0, binding = 0) uniform restrict image2D color_image;
layout(set = 1, binding = 0) uniform sampler2D source_bokeh;
#endif

// based on https://www.shadertoy.com/view/Xd3GDl

#include "bokeh_dof_inc.glsl"

#ifndef MODE_GEN_BLUR_SIZE

layout(set = 2, binding = 0) uniform sampler2D source_auto_exposure;

float highlight_scale() {
	return params.highlight_exposure > 0.0 ? params.highlight_exposure / max(texelFetch(source_auto_exposure, ivec2(0), 0).r, 1e-6) : 0.0;
}

vec3 compress_highlights(vec3 color) {
	float scale = highlight_scale();
	if (scale <= 0.0) {
		return color;
	}
	color = min(color, vec3(65504.0));
	return color / (1.0 + scale * max(color.r, max(color.g, color.b)));
}

vec3 expand_highlights(vec3 color) {
	return color / max(1.0 - highlight_scale() * max(color.r, max(color.g, color.b)), 1e-3);
}

#endif

#if defined(MODE_BOKEH_BOX) || defined(MODE_BOKEH_HEXAGONAL) || defined(MODE_BOKEH_CIRCULAR)

vec4 sample_source(vec2 uv) {
	vec4 color = texture(color_texture, uv);
	if (!params.second_pass) {
		color.rgb = compress_highlights(color.rgb);
	}
	return color;
}

#endif

#ifdef MODE_GEN_BLUR_SIZE

float get_depth_at_pos(vec2 uv) {
	float depth = textureLod(source_depth, uv, 0.0).x * 2.0 - 1.0;
	if (params.orthogonal) {
		depth = -(depth * (params.z_far - params.z_near) - (params.z_far + params.z_near)) / 2.0;
	} else {
		depth = 2.0 * params.z_near * params.z_far / (params.z_far + params.z_near + depth * (params.z_far - params.z_near));
	}
	return depth;
}

float get_blur_size(float depth) {
	if (params.blur_near_active && depth < params.blur_near_begin) {
		if (params.use_physical_near) {
			// Physically-based.
			float d = abs(params.blur_near_begin - depth);
			return -(d / (params.blur_near_begin - d)) * params.blur_size_near - DEPTH_GAP; // Near blur is negative.
		} else {
			// Non-physically-based.
			return -(1.0 - smoothstep(params.blur_near_end, params.blur_near_begin, depth)) * params.blur_size - DEPTH_GAP; // Near blur is negative.
		}
	}

	if (params.blur_far_active && depth > params.blur_far_begin) {
		if (params.use_physical_far) {
			// Physically-based.
			float d = abs(params.blur_far_begin - depth);
			return (d / max(params.blur_far_begin + d, 1e-4)) * params.blur_size_far + DEPTH_GAP;
		} else {
			// Non-physically-based.
			return smoothstep(params.blur_far_begin, params.blur_far_end, depth) * params.blur_size + DEPTH_GAP;
		}
	}

	return 0.0;
}

#endif

#if defined(MODE_BOKEH_BOX) || defined(MODE_BOKEH_HEXAGONAL)

vec3 compress_by(vec3 color, float scale) {
	color = min(color, vec3(65504.0));
	return color / (1.0 + scale * max(color.r, max(color.g, color.b)));
}

int steps_in_reach(float own_size, float blur_scale) {
	return params.blur_near_active ? params.blur_steps : min(params.blur_steps, int((own_size - DEPTH_GAP + 0.5) / max(blur_scale, 1e-6)));
}

vec2 pair_weights(vec2 sizes, float own_size, float radius) {
	vec2 t = clamp(abs(min(sizes, vec2(own_size))) - DEPTH_GAP - radius + 0.5, 0.0, 1.0);
	return t * t * (3.0 - 2.0 * t);
}

vec4 filter_one_dir(vec2 dir, vec2 uv, vec2 pixel_size, vec4 color, float scale) {
	dir *= pixel_size;
	float blur_scale = params.blur_size / max(float(params.blur_steps), 1.0);

	if (params.use_jitter) {
		uv += dir * (hash12n(uv + params.jitter_seed) - 0.5);
	}

	int steps = steps_in_reach(color.a, blur_scale);
	vec4 accum = vec4(0.0);
	float mixed = 0.0;

	for (int i = 1; i <= steps; i++) {
		float radius = float(i) * blur_scale;
		vec2 uv_a = uv + dir * radius;
		vec2 uv_b = uv - dir * radius;
		vec4 sample_a = textureLod(color_texture, uv_a, 0.0);
		vec4 sample_b = textureLod(color_texture, uv_b, 0.0);
		if (scale > 0.0) {
			sample_a.rgb = compress_by(sample_a.rgb, scale);
			sample_b.rgb = compress_by(sample_b.rgb, scale);
		}

		vec2 m = pair_weights(vec2(sample_a.a, sample_b.a), color.a, radius);
		accum += sample_a * m.x + sample_b * m.y;
		mixed += m.x + m.y;
	}

	float total = float(2 * params.blur_steps + 1);
	return (accum + color * (total - mixed)) / total;
}

vec4 filter_two_dirs(vec2 dir_1, vec2 dir_2, vec2 uv, vec2 pixel_size, vec4 color) {
	dir_1 *= pixel_size;
	dir_2 *= pixel_size;
	float blur_scale = params.blur_size / max(float(params.blur_steps), 1.0);

	vec2 uv_1 = uv;
	vec2 uv_2 = uv;
	if (params.use_jitter) {
		float shift = hash12n(uv + params.jitter_seed) - 0.5;
		uv_1 += dir_1 * shift;
		uv_2 += dir_2 * shift;
	}

	int steps = steps_in_reach(color.a, blur_scale);
	vec4 accum_1 = vec4(0.0);
	vec4 accum_2 = vec4(0.0);
	vec2 mixed = vec2(0.0);

	for (int i = 1; i <= steps; i++) {
		float radius = float(i) * blur_scale;
		vec2 uv_a = uv_1 + dir_1 * radius;
		vec2 uv_b = uv_1 - dir_1 * radius;
		vec2 uv_c = uv_2 + dir_2 * radius;
		vec2 uv_d = uv_2 - dir_2 * radius;
		vec4 sample_a = textureLod(color_texture, uv_a, 0.0);
		vec4 sample_b = textureLod(color_texture, uv_b, 0.0);
		vec4 sample_c = textureLod(color_texture, uv_c, 0.0);
		vec4 sample_d = textureLod(color_texture, uv_d, 0.0);

		vec2 m_1 = pair_weights(vec2(sample_a.a, sample_b.a), color.a, radius);
		vec2 m_2 = pair_weights(vec2(sample_c.a, sample_d.a), color.a, radius);
		accum_1 += sample_a * m_1.x + sample_b * m_1.y;
		accum_2 += sample_c * m_2.x + sample_d * m_2.y;
		mixed += vec2(m_1.x + m_1.y, m_2.x + m_2.y);
	}

	float total = float(2 * params.blur_steps + 1);
	vec4 color_1 = (accum_1 + color * (total - mixed.x)) / total;
	vec4 color_2 = (accum_2 + color * (total - mixed.y)) / total;
	return vec4(min(color_1.rgb, color_2.rgb), (color_1.a + color_2.a) * 0.5);
}

#endif

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);

	if (any(greaterThanEqual(pos, params.size))) { //too large, do nothing
		return;
	}

	vec2 pixel_size = 1.0 / vec2(params.size);
	vec2 uv = vec2(pos) * pixel_size;

#ifdef MODE_GEN_BLUR_SIZE
	uv += pixel_size * 0.5;
	//precompute size in alpha channel
	float depth = get_depth_at_pos(uv);
	float size = get_blur_size(depth);

	vec4 color = imageLoad(color_image, pos);
	color.a = size;
	imageStore(color_image, pos, color);
#endif

#ifdef MODE_BOKEH_BOX

	//pixel_size*=0.5; //resolution is doubled
	if (params.second_pass || !params.half_size) {
		uv += pixel_size * 0.5; //half pixel to read centers
	} else {
		uv += pixel_size * 0.25; //half pixel to read centers from full res
	}

	vec2 dir = (params.second_pass ? vec2(0.0, 1.0) : vec2(1.0, 0.0));

	float scale = params.second_pass ? 0.0 : highlight_scale();
	vec4 color = sample_source(uv);
	if (!(params.keep_sharp && color.a == 0.0)) {
		color = filter_one_dir(dir, uv, pixel_size, color, scale);
	}
	if (params.second_pass && !params.half_size) {
		color.rgb = expand_highlights(color.rgb);
	}

	imageStore(bokeh_image, pos, color);

#endif

#ifdef MODE_BOKEH_HEXAGONAL

	//pixel_size*=0.5; //resolution is doubled
	if (params.second_pass || !params.half_size) {
		uv += pixel_size * 0.5; //half pixel to read centers
	} else {
		uv += pixel_size * 0.25; //half pixel to read centers from full res
	}

	vec4 color = sample_source(uv);
	if (!(params.keep_sharp && color.a == 0.0)) {
		if (params.second_pass) {
			color = filter_two_dirs(vec2(0.8660254037844386, 0.5), vec2(-0.8660254037844386, 0.5), uv, pixel_size, color);
		} else {
			color = filter_one_dir(vec2(0.0, 1.0), uv, pixel_size, color, highlight_scale());
		}
	}
	if (params.second_pass && !params.half_size) {
		color.rgb = expand_highlights(color.rgb);
	}

	imageStore(bokeh_image, pos, color);

#endif

#ifdef MODE_BOKEH_CIRCULAR

	if (params.half_size) {
		pixel_size *= 0.5; //resolution is doubled
	}

	uv += pixel_size * 0.5; //half pixel to read centers

	vec4 color = sample_source(uv);
	float initial_blur = color.a;
	float max_initial_blur = abs(initial_blur) * 2.0;
	float accum = 1.0;
	float safe_scale = max(params.blur_scale, 1e-4);
	float radius = safe_scale;
	const float cos_ga = cos(GOLDEN_ANGLE);
	const float sin_ga = sin(GOLDEN_ANGLE);
	const mat2 rot_ga = mat2(cos_ga, sin_ga, -sin_ga, cos_ga);
	vec2 spiral_dir = vec2(1.0, 0.0);

	for (; radius < params.blur_size; spiral_dir = rot_ga * spiral_dir) {
		vec2 suv = uv + spiral_dir * pixel_size * radius;
		vec4 sample_color = sample_source(suv);
		float sample_size = abs(sample_color.a);
		if (sample_color.a > initial_blur) {
			sample_size = clamp(sample_size, 0.0, max_initial_blur);
		}

		float m = smoothstep(radius - 0.5, radius + 0.5, sample_size);
		color += mix(color * (1.0 / accum), sample_color, m);
		accum += 1.0;
		radius += safe_scale / max(radius, 1e-4);
	}

	color /= accum;

	imageStore(bokeh_image, pos, color);
#endif

#ifdef MODE_COMPOSITE_BOKEH

	uv += pixel_size * 0.5;
	vec4 color = imageLoad(color_image, pos);
	if (params.keep_sharp && color.a == 0.0) {
		return;
	}
	vec4 bokeh = texture(source_bokeh, uv);
	bokeh.rgb = expand_highlights(bokeh.rgb);

	float mix_amount;
	if (bokeh.a < color.a) {
		mix_amount = min(1.0, max(0.0, max(abs(color.a), abs(bokeh.a)) - DEPTH_GAP));
	} else {
		mix_amount = min(1.0, max(0.0, abs(color.a) - DEPTH_GAP));
	}

	color.rgb = mix(color.rgb, bokeh.rgb, mix_amount); //blend between hires and lowres

	color.a = 0; //reset alpha
	imageStore(color_image, pos, color);
#endif
}
