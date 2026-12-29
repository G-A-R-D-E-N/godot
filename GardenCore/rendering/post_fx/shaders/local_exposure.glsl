#[compute]

#version 450

#VERSION_DEFINES

#define GRID_DEPTH 64
#define LOG_MIN -20.0
#define LOG_MAX 16.0
#define LUMINANCE_FLOOR 9.5367431640625e-07
#define LUMINANCE_CEILING 65504.0
#define BLUR_RADIUS 4
#define MEDIAN_NONE 1.0e30
#define MEDIAN_BATCH 8

#ifdef TWO_CHANNEL_GRID
#define GRID_FORMAT rg16f
#define HISTORY_FORMAT rg32f
#else
#define GRID_FORMAT rgba16f
#define HISTORY_FORMAT rgba32f
#endif

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifdef MODE_DOWNSAMPLE
layout(set = 0, binding = 0) uniform sampler2D source_color;
layout(r32f, set = 1, binding = 0) uniform restrict writeonly image2D dest_log;
#endif

#ifdef MODE_BUILD
layout(set = 0, binding = 0) uniform sampler2D source_log;
layout(GRID_FORMAT, set = 1, binding = 0) uniform restrict writeonly image3D dest_grid;
#endif

#ifdef MODE_BLUR
layout(set = 0, binding = 0) uniform sampler3D source_grid;
layout(GRID_FORMAT, set = 1, binding = 0) uniform restrict writeonly image3D dest_grid;
#endif

#ifdef MODE_WIDE
layout(set = 0, binding = 0) uniform sampler3D source_grid;
layout(rgba16f, set = 1, binding = 0) uniform restrict writeonly image2D dest_wide;
#endif

#ifdef MODE_TEMPORAL
layout(set = 0, binding = 0) uniform sampler3D source_grid;
layout(set = 0, binding = 1) uniform sampler3D source_history;
layout(HISTORY_FORMAT, set = 1, binding = 0) uniform restrict writeonly image3D dest_grid;
#endif

#ifdef MODE_MEDIAN
layout(set = 0, binding = 0) uniform sampler3D source_grid;
layout(r32f, set = 1, binding = 0) uniform restrict writeonly image2D dest_median;

shared float bin_weight[GRID_DEPTH];
shared float bin_sum[GRID_DEPTH];
#endif

layout(push_constant, std430) uniform Params {
	ivec2 source_size;
	ivec2 dest_size;
	ivec3 axis;
	float sigma;
}
params;

void main() {
#ifdef MODE_DOWNSAMPLE
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pos, params.dest_size))) {
		return;
	}
	vec2 pixel = 1.0 / vec2(params.source_size);
	ivec2 origin = pos * 8;
	float sum = 0.0;
	float taps = 0.0;
	for (int j = 0; j < 4; j++) {
		int corner_y = origin.y + 2 * j + 1;
		if (corner_y > params.source_size.y) {
			break;
		}
		float uv_y = float(corner_y) * pixel.y;
		float rows = corner_y < params.source_size.y ? 1.0 : 0.5;
		for (int i = 0; i < 4; i++) {
			int corner_x = origin.x + 2 * i + 1;
			if (corner_x > params.source_size.x) {
				break;
			}
			vec3 rgb = textureLod(source_color, vec2(float(corner_x) * pixel.x, uv_y), 0.0).rgb;
			float y = dot(rgb, vec3(0.2126, 0.7152, 0.0722));
			y = y > LUMINANCE_FLOOR ? min(y, LUMINANCE_CEILING) : LUMINANCE_FLOOR;
			float covered = corner_x < params.source_size.x ? rows : 0.5 * rows;
			sum += covered * log2(y);
			taps += covered;
		}
	}
	imageStore(dest_log, pos, vec4(taps > 0.0 ? sum / taps : log2(LUMINANCE_FLOOR)));
#endif

#ifdef MODE_BUILD
	ivec2 cell = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(cell, params.dest_size))) {
		return;
	}
	vec2 scale = vec2(params.source_size) / vec2(params.dest_size);
	vec2 inv_scale = 1.0 / scale;
	const float inv_log_span = float(GRID_DEPTH) / (LOG_MAX - LOG_MIN);
	vec2 center = (vec2(cell) + 0.5) * scale - 0.5;
	ivec2 from = max(ivec2(floor(center - scale)), ivec2(0));
	ivec2 to = min(ivec2(ceil(center + scale)), params.source_size - 1);
	float sum[GRID_DEPTH];
	float weight[GRID_DEPTH];
	for (int z = 0; z < GRID_DEPTH; z++) {
		sum[z] = 0.0;
		weight[z] = 0.0;
	}
	vec2 cell_f = vec2(cell);
	for (int y = from.y; y <= to.y; y++) {
		float tent_y = max(0.0, 1.0 - abs((float(y) + 0.5) * inv_scale.y - 0.5 - cell_f.y));
		if (tent_y <= 0.0) {
			continue;
		}
		for (int x = from.x; x <= to.x; x++) {
			float tent_x = max(0.0, 1.0 - abs((float(x) + 0.5) * inv_scale.x - 0.5 - cell_f.x));
			float w = tent_x * tent_y;
			if (w <= 0.0) {
				continue;
			}
			float l = texelFetch(source_log, ivec2(x, y), 0).r;
			float p = clamp((l - LOG_MIN) * inv_log_span - 0.5, 0.0, float(GRID_DEPTH - 1));
			int low = int(p);
			int high = min(low + 1, GRID_DEPTH - 1);
			float f = p - float(low);
			float wf = w * f;
			float w1f = w - wf;
			sum[low] += w1f * l;
			weight[low] += w1f;
			sum[high] += wf * l;
			weight[high] += wf;
		}
	}
	for (int z = 0; z < GRID_DEPTH; z++) {
		imageStore(dest_grid, ivec3(cell, z), vec4(sum[z], weight[z], 0.0, 0.0));
	}
#endif

#ifdef MODE_BLUR
	ivec3 cell = ivec3(gl_GlobalInvocationID);
	ivec3 size = ivec3(params.dest_size, GRID_DEPTH);
	if (any(greaterThanEqual(cell, size))) {
		return;
	}
	float sigma = max(params.sigma, 0.05);
	float e1 = exp(-0.5 / (sigma * sigma));
	float e2 = e1 * e1;
	float w2 = e2 * e2;
	float w3 = w2 * w2 * e1;
	float w4 = w2 * w2;
	w4 *= w4;
	float weights[BLUR_RADIUS] = float[BLUR_RADIUS](e1, w2, w3, w4);
	vec2 total = texelFetch(source_grid, cell, 0).rg;
	float norm = 1.0 + 2.0 * (e1 + w2 + w3 + w4);
	for (int i = 1; i <= BLUR_RADIUS; i++) {
		float w = weights[i - 1];
		ivec3 step_v = params.axis * i;
		ivec3 at_neg = cell - step_v;
		if (all(lessThan(uvec3(at_neg), uvec3(size)))) {
			total += w * texelFetch(source_grid, at_neg, 0).rg;
		}
		ivec3 at_pos = cell + step_v;
		if (all(lessThan(uvec3(at_pos), uvec3(size)))) {
			total += w * texelFetch(source_grid, at_pos, 0).rg;
		}
	}
	imageStore(dest_grid, cell, vec4(total * (1.0 / norm), 0.0, 0.0));
#endif

#ifdef MODE_WIDE
	ivec2 cell = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(cell, params.dest_size))) {
		return;
	}
	vec2 total = vec2(0.0);
	for (int z = 0; z < GRID_DEPTH; z++) {
		total += texelFetch(source_grid, ivec3(cell, z), 0).rg;
	}
	imageStore(dest_wide, cell, vec4(total.g > 1e-5 ? total.r / total.g : log2(LUMINANCE_FLOOR)));
#endif

#ifdef MODE_TEMPORAL
	ivec3 cell = ivec3(gl_GlobalInvocationID);
	ivec3 size = ivec3(params.dest_size, GRID_DEPTH);
	if (any(greaterThanEqual(cell, size))) {
		return;
	}
	vec2 now = texelFetch(source_grid, cell, 0).rg;
	if (params.sigma < 1.0) {
		now = mix(texelFetch(source_history, cell, 0).rg, now, params.sigma);
	}
	imageStore(dest_grid, cell, vec4(now, 0.0, 0.0));
#endif

#ifdef MODE_MEDIAN
	int z = int(gl_LocalInvocationIndex);
	precise vec2 total = vec2(0.0);
	int batched = params.dest_size.x - params.dest_size.x % MEDIAN_BATCH;
	for (int y = 0; y < params.dest_size.y; y++) {
		int x = 0;
		for (; x < batched; x += MEDIAN_BATCH) {
			vec2 c0 = texelFetch(source_grid, ivec3(x, y, z), 0).rg;
			vec2 c1 = texelFetch(source_grid, ivec3(x + 1, y, z), 0).rg;
			vec2 c2 = texelFetch(source_grid, ivec3(x + 2, y, z), 0).rg;
			vec2 c3 = texelFetch(source_grid, ivec3(x + 3, y, z), 0).rg;
			vec2 c4 = texelFetch(source_grid, ivec3(x + 4, y, z), 0).rg;
			vec2 c5 = texelFetch(source_grid, ivec3(x + 5, y, z), 0).rg;
			vec2 c6 = texelFetch(source_grid, ivec3(x + 6, y, z), 0).rg;
			vec2 c7 = texelFetch(source_grid, ivec3(x + 7, y, z), 0).rg;
			total += c0;
			total += c1;
			total += c2;
			total += c3;
			total += c4;
			total += c5;
			total += c6;
			total += c7;
		}
		for (; x < params.dest_size.x; x++) {
			total += texelFetch(source_grid, ivec3(x, y, z), 0).rg;
		}
	}
	bin_sum[z] = total.r;
	bin_weight[z] = total.g;
	barrier();
	if (z == 0) {
		float all = 0.0;
		for (int i = 0; i < GRID_DEPTH; i++) {
			all += bin_weight[i];
		}
		float median = MEDIAN_NONE;
		if (all > 1e-5) {
			float half_weight = 0.5 * all;
			float running = 0.0;
			float previous_middle = 0.0;
			float previous_mean = 0.0;
			bool has_previous = false;
			for (int i = 0; i < GRID_DEPTH; i++) {
				if (!(bin_weight[i] > 0.0)) {
					continue;
				}
				float mean = bin_sum[i] / bin_weight[i];
				float middle = running + 0.5 * bin_weight[i];
				running += bin_weight[i];
				if (middle >= half_weight) {
					float span = middle - previous_middle;
					median = (!has_previous || !(span > 1e-12)) ? mean : previous_mean + clamp((half_weight - previous_middle) / span, 0.0, 1.0) * (mean - previous_mean);
					break;
				}
				previous_middle = middle;
				previous_mean = mean;
				has_previous = true;
				median = mean;
			}
		}
		imageStore(dest_median, ivec2(0), vec4(median));
	}
#endif
}
