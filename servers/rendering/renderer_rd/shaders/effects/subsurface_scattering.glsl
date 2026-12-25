#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifdef USE_25_SAMPLES
const int kernel_size = 13;

const vec2 kernel[kernel_size] = vec2[](
		vec2(0.530605, 0.0),
		vec2(0.0211412, 0.0208333),
		vec2(0.0402784, 0.0833333),
		vec2(0.0493588, 0.1875),
		vec2(0.0410172, 0.333333),
		vec2(0.0263642, 0.520833),
		vec2(0.017924, 0.75),
		vec2(0.0128496, 1.02083),
		vec2(0.0094389, 1.33333),
		vec2(0.00700976, 1.6875),
		vec2(0.00500364, 2.08333),
		vec2(0.00333804, 2.52083),
		vec2(0.000973794, 3.0));

const vec4 skin_kernel[kernel_size] = vec4[](
		vec4(0.530605, 0.613514, 0.739601, 0),
		vec4(0.0211412, 0.0459286, 0.0378196, 0.0208333),
		vec4(0.0402784, 0.0657244, 0.04631, 0.0833333),
		vec4(0.0493588, 0.0367726, 0.0219485, 0.1875),
		vec4(0.0410172, 0.0199899, 0.0118481, 0.333333),
		vec4(0.0263642, 0.0119715, 0.00684598, 0.520833),
		vec4(0.017924, 0.00711691, 0.00347194, 0.75),
		vec4(0.0128496, 0.00356329, 0.00132016, 1.02083),
		vec4(0.0094389, 0.00139119, 0.000416598, 1.33333),
		vec4(0.00700976, 0.00049366, 0.000151938, 1.6875),
		vec4(0.00500364, 0.00020094, 5.28848e-005, 2.08333),
		vec4(0.00333804, 7.85443e-005, 1.2945e-005, 2.52083),
		vec4(0.000973794, 1.11862e-005, 9.43437e-007, 3));

#endif //USE_25_SAMPLES

#ifdef USE_17_SAMPLES
const int kernel_size = 9;
const vec2 kernel[kernel_size] = vec2[](
		vec2(0.536343, 0.0),
		vec2(0.0324462, 0.03125),
		vec2(0.0582416, 0.125),
		vec2(0.0571056, 0.28125),
		vec2(0.0347317, 0.5),
		vec2(0.0216301, 0.78125),
		vec2(0.0144609, 1.125),
		vec2(0.0100386, 1.53125),
		vec2(0.00317394, 2.0));

const vec4 skin_kernel[kernel_size] = vec4[](
		vec4(0.536343, 0.624624, 0.748867, 0),
		vec4(0.0324462, 0.0656718, 0.0532821, 0.03125),
		vec4(0.0582416, 0.0659959, 0.0411329, 0.125),
		vec4(0.0571056, 0.0287432, 0.0172844, 0.28125),
		vec4(0.0347317, 0.0151085, 0.00871983, 0.5),
		vec4(0.0216301, 0.00794618, 0.00376991, 0.78125),
		vec4(0.0144609, 0.00317269, 0.00106399, 1.125),
		vec4(0.0100386, 0.000914679, 0.000275702, 1.53125),
		vec4(0.00317394, 0.000134823, 3.77269e-005, 2));
#endif //USE_17_SAMPLES

#ifdef USE_11_SAMPLES
const int kernel_size = 6;
const vec2 kernel[kernel_size] = vec2[](
		vec2(0.560479, 0.0),
		vec2(0.0771802, 0.08),
		vec2(0.0821904, 0.32),
		vec2(0.03639, 0.72),
		vec2(0.0192831, 1.28),
		vec2(0.00471691, 2.0));

const vec4 skin_kernel[kernel_size] = vec4[](

		vec4(0.560479, 0.669086, 0.784728, 0),
		vec4(0.0771802, 0.113491, 0.0793803, 0.08),
		vec4(0.0821904, 0.0358608, 0.0209261, 0.32),
		vec4(0.03639, 0.0130999, 0.00643685, 0.72),
		vec4(0.0192831, 0.00282018, 0.00084214, 1.28),
		vec4(0.00471691, 0.000184771, 5.07565e-005, 2));

#endif //USE_11_SAMPLES

layout(push_constant, std430) uniform Params {
	ivec2 screen_size;
	float camera_z_far;
	float camera_z_near;

	bool vertical;
	bool orthogonal;
	float unit_size;
	float scale;

	float depth_scale;
	float unit_uv_x;
	float unit_uv_y;
	uint frame;

	ivec2 region_from;
	ivec2 region_to;

	float every_pixel_reach;
	bool add_specular;
	uint pad[2];
}
params;

layout(set = 0, binding = 0) uniform sampler2D source_image;
layout(rgba16f, set = 1, binding = 0) uniform restrict writeonly image2D dest_image;
layout(set = 2, binding = 0) uniform sampler2D source_depth;
layout(set = 3, binding = 0) uniform sampler2D source_radius;

#ifdef USE_TILES
const uint TILE_ROW_GROUPS = 32768;

layout(set = 4, binding = 0, std430) restrict readonly buffer Tiles {
	uint count;
	uint data[];
}
tiles;

layout(set = 4, binding = 1) uniform sampler2D source_specular;
#endif

const int RADIUS_TAPS_MIN = 4;
#ifdef USE_25_SAMPLES
const int RADIUS_TAPS_MAX = 32;
#endif
#ifdef USE_17_SAMPLES
const int RADIUS_TAPS_MAX = 24;
#endif
#ifdef USE_11_SAMPLES
const int RADIUS_TAPS_MAX = 16;
#endif
const float RADIUS_REACH = 3.0;
const float RADIUS_START_PX = 0.5;
const float RADIUS_GROWTH = 1.2;

float interleaved_gradient_noise(vec2 p) {
	return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

vec3 sss_sanitize_rgb(vec3 p_v) {
	bvec3 bad = bvec3(isnan(p_v.x) || isinf(p_v.x), isnan(p_v.y) || isinf(p_v.y), isnan(p_v.z) || isinf(p_v.z));
	return mix(clamp(p_v, vec3(0.0), vec3(65000.0)), vec3(0.0), bad);
}

bool is_outside_region(vec2 p_uv) {
	vec2 at = p_uv * vec2(params.screen_size);
	bvec2 before = lessThan(at, vec2(params.region_from + 1));
	bvec2 after = greaterThan(at, vec2(params.region_to - 1));
	bvec2 starts_inside = greaterThan(params.region_from, ivec2(0));
	bvec2 ends_inside = lessThan(params.region_to, params.screen_size);
	return (before.x && starts_inside.x) || (before.y && starts_inside.y) || (after.x && ends_inside.x) || (after.y && ends_inside.y);
}

void do_filter_radius(inout vec3 color_accum, inout vec3 divisor, vec2 uv, vec2 px_step, vec3 inv_two_sigma2_log2e, float growth, float log_growth, int taps, float jitter, vec2 gather_shift) {
	float x = RADIUS_START_PX * exp(log_growth * jitter);
	for (int i = 0; i < taps; i++, x *= growth) {
		vec2 at = uv + x * px_step;
		if (is_outside_region(at)) {
			break;
		}

		vec4 footprint = textureGather(source_image, at + gather_shift, 3);
		if (any(lessThan(abs(params.vertical ? footprint.xw : footprint.zw), vec2(0.001)))) {
			break;
		}

		vec4 color = textureLod(source_image, at, 0.0);
		if (any(isnan(color.rgb)) || any(isinf(color.rgb))) {
			continue;
		}
		vec3 w = exp2(-x * x * inv_two_sigma2_log2e) * (x * log_growth);
		color_accum += color.rgb * w;
		divisor += w;
	}
}

void do_filter_radius_pixels(inout vec3 color_accum, inout vec3 divisor, vec3 near_color, ivec2 at, ivec2 side, vec3 inv_two_sigma2_log2e, int reach) {
	vec3 from = exp2(-0.25 * inv_two_sigma2_log2e);
	vec3 half_step = from * from;
	vec3 ratio = from * half_step;
	vec3 quarter = exp2(-0.5625 * inv_two_sigma2_log2e);
	vec3 to = from * ratio;
	ratio *= half_step;
	vec3 near_weight = (0.5 * from + quarter) * (1.0 / 12.0);
	vec3 far_weight = (0.5 * from + 3.0 * quarter + to) * (1.0 / 12.0);

	bool near_good = true;
	for (int i = 0; i < reach; i++) {
		at += side;
		ivec2 pixel = clamp(at, ivec2(0), params.screen_size - 1);
		if (any(lessThan(pixel, params.region_from)) || any(greaterThanEqual(pixel, params.region_to))) {
			break;
		}
		vec4 far_color = texelFetch(source_image, pixel, 0);
		if (abs(far_color.a) < 0.001) {
			break;
		}
		bool far_good = !any(isnan(far_color.rgb)) && !any(isinf(far_color.rgb));
		if (near_good && far_good) {
			color_accum += near_color * near_weight + far_color.rgb * far_weight;
			divisor += near_weight + far_weight;
		}
		near_color = far_color.rgb;
		near_good = far_good;

		from = to;
		vec3 middle = from * ratio;
		ratio *= half_step;
		to = middle * ratio;
		ratio *= half_step;
		near_weight = (from + 2.0 * middle) * (1.0 / 6.0);
		far_weight = (2.0 * middle + to) * (1.0 / 6.0);
	}
}

void write_color(ivec2 p_pixel, vec4 p_color) {
#ifdef USE_TILES
	if (params.add_specular) {
		vec4 specular = texelFetch(source_specular, p_pixel, 0);
		if (any(isnan(specular.rgb)) || any(isinf(specular.rgb))) {
			specular.rgb = vec3(0.0);
		}
		p_color = vec4(p_color.rgb + specular.rgb, specular.a);
	}
#endif
	imageStore(dest_image, p_pixel, p_color);
}

void do_filter(inout vec3 color_accum, inout vec3 divisor, vec2 uv, vec2 step, bool p_skin) {
	for (int i = 1; i < kernel_size; i++) {
		vec2 offset = uv + kernel[i].y * step;
		if (is_outside_region(offset)) {
			break;
		}
		vec4 color = texture(source_image, offset);

		if (abs(color.a) < 0.001) {
			break;
		}
		if (any(isnan(color.rgb)) || any(isinf(color.rgb))) {
			continue;
		}

		vec3 w;
		if (p_skin) {
			//skin
			w = skin_kernel[i].rgb;
		} else {
			w = vec3(kernel[i].x);
		}

		color_accum += color.rgb * w;
		divisor += w;
	}
}

void main() {
	// Pixel being shaded
#ifdef USE_TILES
	uint tile_index = gl_WorkGroupID.y * TILE_ROW_GROUPS + gl_WorkGroupID.x;
	if (tile_index >= tiles.count) {
		return;
	}
	uint tile = tiles.data[tile_index];
	ivec2 ssC = ivec2(tile & 0xFFFF, tile >> 16) * 8 + ivec2(gl_LocalInvocationID.xy);
#else
	ivec2 ssC = params.region_from + ivec2(gl_GlobalInvocationID.xy);
#endif

	if (any(greaterThanEqual(ssC, params.region_to))) {
		return;
	}

	vec4 base_color = texelFetch(source_image, ssC, 0);
	base_color.rgb = sss_sanitize_rgb(base_color.rgb);
	float strength = abs(base_color.a);

	if (strength > 0.0) {
		vec2 inv_screen_size = 1.0 / vec2(params.screen_size);
		vec2 uv = (vec2(ssC) + 0.5) * inv_screen_size;
		vec2 dir = params.vertical ? vec2(0.0, 1.0) : vec2(1.0, 0.0);

		float depth = texelFetch(source_depth, ssC, 0).r * 2.0 - 1.0;
		float depth_scale;

		if (params.orthogonal) {
			depth = -(depth * (params.camera_z_far - params.camera_z_near) - (params.camera_z_far + params.camera_z_near)) * 0.5;
			depth_scale = params.unit_size;
		} else {
			float depth_denom = max(params.camera_z_far + params.camera_z_near + depth * (params.camera_z_far - params.camera_z_near), 1e-6);
			depth = max(2.0 * params.camera_z_near * params.camera_z_far / depth_denom, max(params.camera_z_near, 1e-4));
			depth_scale = params.unit_size / depth;
		}

		float scale = mix(params.scale, depth_scale, params.depth_scale);

		vec3 radius = textureLod(source_radius, uv, 0.0).rgb;
		float radius_max = max(radius.r, max(radius.g, radius.b));
		if (radius_max > 0.0) {
			float unit_uv = (params.vertical ? params.unit_uv_y : params.unit_uv_x) / (params.orthogonal ? 1.0 : depth);
			float screen_dim = params.vertical ? float(params.screen_size.y) : float(params.screen_size.x);
			float px_per_unit = unit_uv * screen_dim;
			float reach_px = min(RADIUS_REACH * radius_max * px_per_unit, screen_dim);
			if (reach_px > RADIUS_START_PX) {
				vec3 sigma_px = max(radius * px_per_unit, vec3(1e-5));
				vec3 inv_two_sigma2_log2e = (0.5 * 1.44269504) / (sigma_px * sigma_px);
				vec3 radius_divisor = vec3(1.0);
				vec3 radius_color = base_color.rgb;
				if (reach_px <= params.every_pixel_reach) {
					ivec2 side = ivec2(dir);
					int reach = int(ceil(reach_px));
					do_filter_radius_pixels(radius_color, radius_divisor, base_color.rgb, ssC, side, inv_two_sigma2_log2e, reach);
					do_filter_radius_pixels(radius_color, radius_divisor, base_color.rgb, ssC, -side, inv_two_sigma2_log2e, reach);
				} else {
					float span = log(reach_px * (1.0 / RADIUS_START_PX));
					int taps = clamp(int(ceil(span * (1.0 / log(RADIUS_GROWTH)))), RADIUS_TAPS_MIN, RADIUS_TAPS_MAX);
					float log_growth = span / float(taps);
					float growth = exp(log_growth);
					vec2 px_step = dir * inv_screen_size;
					vec2 gather_shift = params.vertical ? vec2(0.25 * inv_screen_size.x, 0.0) : vec2(0.0, 0.25 * inv_screen_size.y);
					vec2 noise_pos = (params.vertical ? vec2(ssC.yx) + 17.0 : vec2(ssC)) + 5.588238 * float(params.frame);
					float jitter = interleaved_gradient_noise(noise_pos);
					do_filter_radius(radius_color, radius_divisor, uv, px_step, inv_two_sigma2_log2e, growth, log_growth, taps, jitter, gather_shift);
					do_filter_radius(radius_color, radius_divisor, uv, -px_step, inv_two_sigma2_log2e, growth, log_growth, taps, fract(jitter + 0.5), gather_shift);
				}
				base_color.rgb = sss_sanitize_rgb(mix(base_color.rgb, radius_color / radius_divisor, strength));
			}
			write_color(ssC, base_color);
			return;
		}

		// Calculate the final step to fetch the surrounding pixels:
		vec2 step = scale * dir;
		step *= strength;
		step /= 3.0;
		// Accumulate the center sample:

		vec3 divisor;
		bool skin = bool(base_color.a < 0.0);

		if (skin) {
			//skin
			divisor = skin_kernel[0].rgb;
		} else {
			divisor = vec3(kernel[0].x);
		}

		vec3 color = base_color.rgb * divisor;

		do_filter(color, divisor, uv, step, skin);
		do_filter(color, divisor, uv, -step, skin);

		base_color.rgb = sss_sanitize_rgb(color / divisor);
	}

	write_color(ssC, base_color);
}
