#define DDGI_MAX_LEVELS 4
#define DDGI_IRRADIANCE_SIZE 6
#define DDGI_DISTANCE_SIZE 14

#define DDGI_STATE_NONE 0u
#define DDGI_STATE_ACTIVE 1u
#define DDGI_STATE_INSIDE 2u
#define DDGI_STATE_IDLE 3u

#define DDGI_LIST_HEADER 48
#define DDGI_NO_VIEW_LIMIT 1e6
#define DDGI_RADIANCE_SHARPEN 0.25
#define DDGI_MIN_WEIGHT 1e-5

#include "../../../../servers/rendering/renderer_rd/shaders/oct_inc.glsl"

struct DDGILevel {
	vec3 origin;
	float spacing;
	ivec3 g_min;
	ivec3 slot_offset;
};

layout(set = DDGI_SET, binding = DDGI_UBO_BINDING, std140) uniform DDGIData {
	DDGILevel levels[DDGI_MAX_LEVELS];

	ivec3 dims;
	uint level_count;

	vec2 irradiance_texel_size;
	vec2 distance_texel_size;

	float normal_bias;
	float view_bias;
	float energy;
	float hysteresis;

	mat4 ray_rotation;

	uint rays_per_probe;
	uint frame;
	float max_distance;
	uint probe_capacity;

	float change_threshold;
	uint specular_lobe;
}
ddgi;

vec3 ddgi_texel_direction(ivec2 p_texel, int p_size) {
	return oct_to_vec3((vec2(p_texel) + 0.5) / float(p_size) * 2.0 - 1.0);
}

vec3 ddgi_ray_direction(uint p_index) {
	const float golden_ratio = 1.6180339887;
	float n = float(ddgi.rays_per_probe);
	float z = 1.0 - (2.0 * float(p_index) + 1.0) / n;
	float r = sqrt(max(0.0, 1.0 - z * z));
	float phi = 6.2831853 * fract(float(p_index) / golden_ratio);
	return mat3(ddgi.ray_rotation) * vec3(r * cos(phi), r * sin(phi), z);
}

ivec3 ddgi_local_from_index(uint p_index) {
	uint dx = uint(ddgi.dims.x);
	uint dy = uint(ddgi.dims.y);
	uint q = p_index / dx;
	uint x = p_index - q * dx;
	uint z = q / dy;
	uint y = q - z * dy;
	return ivec3(int(x), int(y), int(z));
}

ivec3 ddgi_slot(uint p_level, ivec3 p_local) {
	return (p_local + ddgi.levels[p_level].slot_offset) % ddgi.dims;
}

ivec3 ddgi_probe_texel(uint p_level, ivec3 p_slot) {
	return ivec3(p_slot.x + p_slot.y * ddgi.dims.x, p_slot.z, int(p_level));
}

ivec2 ddgi_tile_origin(ivec3 p_slot, int p_size) {
	return ivec2(p_slot.x + p_slot.y * ddgi.dims.x, p_slot.z) * (p_size + 2);
}

ivec3 ddgi_stats_texel(uint p_level, ivec3 p_slot) {
	return ddgi_probe_texel(p_level + ddgi.level_count, p_slot);
}

#if defined(DDGI_MEDIUM_DIRECTIONAL) || defined(MODE_BLEND_IRRADIANCE)
ivec3 ddgi_moment_texel(uint p_level, ivec3 p_slot, uint p_channel) {
	return ddgi_probe_texel(p_level + p_channel * ddgi.level_count, p_slot);
}
#endif

uint ddgi_tag(uint p_level, ivec3 p_local) {
	uvec3 g = uvec3(ddgi.levels[p_level].g_min + p_local) & uvec3(0x3FFu);
	return g.x | (g.y << 10) | (g.z << 20);
}

uint ddgi_state(uvec4 p_data, uint p_level, ivec3 p_local) {
	if ((p_data.w & 0x3FFFFFFFu) != ddgi_tag(p_level, p_local)) {
		return DDGI_STATE_NONE;
	}
	return p_data.w >> 30;
}

vec3 ddgi_offset(uvec4 p_data) {
	return uintBitsToFloat(p_data.xyz);
}

vec3 ddgi_probe_position(uint p_level, ivec3 p_local, vec3 p_offset) {
	return ddgi.levels[p_level].origin + (vec3(p_local) + p_offset) * ddgi.levels[p_level].spacing;
}

#ifdef DDGI_SAMPLING

vec3 ddgi_sample_level(uint p_level, vec3 p_position, vec3 p_normal, vec3 p_view, vec3 p_direction, float p_sharpen, float p_view_limit, out float r_weight) {
	float spacing = ddgi.levels[p_level].spacing;
	vec3 biased = p_position + p_normal * ddgi.normal_bias * spacing + p_view * min(ddgi.view_bias * spacing, p_view_limit);
	vec3 grid = (biased - ddgi.levels[p_level].origin) / spacing;
	ivec3 base = ivec3(floor(grid));
	vec3 alpha = grid - vec3(base);
	vec2 dir_oct = vec3_to_oct(p_direction) * float(DDGI_IRRADIANCE_SIZE);
	vec2 opp_oct = p_sharpen > 0.0 ? vec3_to_oct(-p_direction) * float(DDGI_IRRADIANCE_SIZE) : vec2(0.0);
	ivec3 dims_m1 = ddgi.dims - 1;
	ivec3 local0 = clamp(base, ivec3(0), dims_m1);
	ivec3 local1 = clamp(base + 1, ivec3(0), dims_m1);
	ivec3 slot0 = ddgi_slot(p_level, local0);
	ivec3 slot1 = ddgi_slot(p_level, local1);
	int sy0 = slot0.y * ddgi.dims.x;
	int sy1 = slot1.y * ddgi.dims.x;
	ivec3 g_min = ddgi.levels[p_level].g_min;
	uvec3 tag0 = uvec3(g_min + local0) & uvec3(0x3FFu);
	uvec3 tag1 = uvec3(g_min + local1) & uvec3(0x3FFu);
	tag0.yz <<= uvec2(10u, 20u);
	tag1.yz <<= uvec2(10u, 20u);
	vec3 inv_alpha = 1.0 - alpha;
	float level_f = float(p_level);
	float sharpen_p1 = 1.0 + p_sharpen;

	vec3 irradiance = vec3(0.0);
	float weight_sum = 0.0;
	for (int i = 0; i < 8; i++) {
		bvec3 c_hi = bvec3((i & 1) != 0, (i & 2) != 0, (i & 4) != 0);
		vec3 trilinear = mix(inv_alpha, alpha, c_hi);
		float trilinear_weight = trilinear.x * trilinear.y * trilinear.z;
		if (trilinear_weight <= 0.0) {
			continue;
		}
		ivec2 probe_xy = ivec2((c_hi.x ? slot1.x : slot0.x) + (c_hi.y ? sy1 : sy0), c_hi.z ? slot1.z : slot0.z);
		uvec4 data = texelFetch(ddgi_probe_texture, ivec3(probe_xy, int(p_level)), 0);
		uint tag = (c_hi.x ? tag1.x : tag0.x) | (c_hi.y ? tag1.y : tag0.y) | (c_hi.z ? tag1.z : tag0.z);
		if ((data.w & 0x3FFFFFFFu) != tag) {
			continue;
		}
		uint state = data.w >> 30u;
		if (state == DDGI_STATE_NONE || state == DDGI_STATE_INSIDE) {
			continue;
		}
		ivec3 local = ivec3(c_hi.x ? local1.x : local0.x, c_hi.y ? local1.y : local0.y, c_hi.z ? local1.z : local0.z);

		vec3 probe_position = ddgi_probe_position(p_level, local, ddgi_offset(data));
		vec3 probe_delta = probe_position - p_position;
		vec3 to_probe = probe_delta * inversesqrt(max(dot(probe_delta, probe_delta), 1e-8));
		float wrap = (dot(to_probe, p_normal) + 1.0) * 0.5;
		float weight = wrap * wrap + 0.2;

		vec3 probe_to_biased = biased - probe_position;
		float dist_sq = dot(probe_to_biased, probe_to_biased);
		float inv_dist = inversesqrt(max(dist_sq, 1e-8));
		float distance_to_biased = dist_sq * inv_dist;
		vec2 distance_uv = (vec2(probe_xy * (DDGI_DISTANCE_SIZE + 2)) + 1.0 + vec3_to_oct(probe_to_biased * inv_dist) * float(DDGI_DISTANCE_SIZE)) * ddgi.distance_texel_size;
		vec2 moments = textureLod(sampler2DArray(ddgi_distance_texture, ddgi_linear_sampler), vec3(distance_uv, level_f), 0.0).xy;
		if (distance_to_biased > moments.x) {
			float variance = abs(moments.y - moments.x * moments.x);
			float delta = distance_to_biased - moments.x;
			float chebyshev = variance / (variance + delta * delta);
			weight *= chebyshev * chebyshev * chebyshev;
			if (weight < 0.5) {
				float w2 = weight * weight;
				float w4 = w2 * w2;
				weight *= w4 * w2 * weight * 128.0;
			}
		}

		weight = max(0.0, weight);
		if (weight < 0.2) {
			weight *= weight * weight * 25.0;
		}

		weight *= trilinear_weight;
		if (weight <= 0.0) {
			continue;
		}

		vec2 tile = vec2(probe_xy * (DDGI_IRRADIANCE_SIZE + 2)) + 1.0;
		vec2 irradiance_uv = (tile + dir_oct) * ddgi.irradiance_texel_size;
		vec3 probe_irradiance = textureLod(sampler2DArray(ddgi_irradiance_texture, ddgi_linear_sampler), vec3(irradiance_uv, level_f), 0.0).rgb;
		if (p_sharpen > 0.0) {
			vec2 opposite_uv = (tile + opp_oct) * ddgi.irradiance_texel_size;
			probe_irradiance = probe_irradiance * sharpen_p1 - textureLod(sampler2DArray(ddgi_irradiance_texture, ddgi_linear_sampler), vec3(opposite_uv, level_f), 0.0).rgb * p_sharpen;
		}
		irradiance += weight * probe_irradiance;
		weight_sum += weight;
	}

	r_weight = weight_sum;
	return weight_sum > 0.0 ? irradiance / weight_sum : vec3(0.0);
}

#endif

#if defined(DDGI_SAMPLING) || defined(DDGI_MEDIUM_SAMPLING)

float ddgi_level_coverage(uint p_level, vec3 p_position) {
	vec3 grid = (p_position - ddgi.levels[p_level].origin) / ddgi.levels[p_level].spacing;
	vec3 edge = min(grid, vec3(ddgi.dims - 1) - grid);
	return clamp(min(edge.x, min(edge.y, edge.z)) * 0.5, 0.0, 1.0);
}

#endif

#ifdef DDGI_MEDIUM_SAMPLING

vec3 ddgi_medium_level(uint p_level, vec3 p_position, out float r_weight, out float r_confidence
#ifdef DDGI_MEDIUM_DIRECTIONAL
		,
		out vec3 r_moment[3]
#endif
) {
	float spacing = ddgi.levels[p_level].spacing;
	vec3 grid = (p_position - ddgi.levels[p_level].origin) / spacing;
	ivec3 base = ivec3(floor(grid));
	vec3 alpha = grid - vec3(base);

	ivec3 dims_m1 = ddgi.dims - 1;
	ivec3 local0 = clamp(base, ivec3(0), dims_m1);
	ivec3 local1 = clamp(base + 1, ivec3(0), dims_m1);
	ivec3 slot0 = ddgi_slot(p_level, local0);
	ivec3 slot1 = ddgi_slot(p_level, local1);
	int sy0 = slot0.y * ddgi.dims.x;
	int sy1 = slot1.y * ddgi.dims.x;
	ivec3 g_min = ddgi.levels[p_level].g_min;
	uvec3 tag0 = uvec3(g_min + local0) & uvec3(0x3FFu);
	uvec3 tag1 = uvec3(g_min + local1) & uvec3(0x3FFu);
	tag0.yz <<= uvec2(10u, 20u);
	tag1.yz <<= uvec2(10u, 20u);
	vec3 inv_alpha = 1.0 - alpha;
#ifdef DDGI_MEDIUM_VISIBILITY
	float level_f = float(p_level);
#endif

	vec3 mean = vec3(0.0);
#ifdef DDGI_MEDIUM_DIRECTIONAL
	vec3 moment[3] = vec3[3](vec3(0.0), vec3(0.0), vec3(0.0));
#endif
	float weight_sum = 0.0;
	float trilinear_sum = 0.0;
	for (int i = 0; i < 8; i++) {
		bvec3 c_hi = bvec3((i & 1) != 0, (i & 2) != 0, (i & 4) != 0);
		vec3 trilinear = mix(inv_alpha, alpha, c_hi);
		float trilinear_weight = trilinear.x * trilinear.y * trilinear.z;
		if (trilinear_weight <= 0.0) {
			continue;
		}
		ivec2 probe_xy = ivec2((c_hi.x ? slot1.x : slot0.x) + (c_hi.y ? sy1 : sy0), c_hi.z ? slot1.z : slot0.z);
		ivec3 probe_texel = ivec3(probe_xy, int(p_level));
		uvec4 data = texelFetch(ddgi_probe_texture, probe_texel, 0);
		uint tag = (c_hi.x ? tag1.x : tag0.x) | (c_hi.y ? tag1.y : tag0.y) | (c_hi.z ? tag1.z : tag0.z);
		if ((data.w & 0x3FFFFFFFu) != tag) {
			continue;
		}
		uint state = data.w >> 30u;
		if (state == DDGI_STATE_NONE || state == DDGI_STATE_INSIDE) {
			continue;
		}

		float weight = 1.0;
#ifdef DDGI_MEDIUM_VISIBILITY
		ivec3 local = ivec3(c_hi.x ? local1.x : local0.x, c_hi.y ? local1.y : local0.y, c_hi.z ? local1.z : local0.z);
		vec3 probe_position = ddgi_probe_position(p_level, local, ddgi_offset(data));
		vec3 probe_to_point = p_position - probe_position;
		float distance_to_point = length(probe_to_point);
		vec2 distance_uv = (vec2(probe_xy * (DDGI_DISTANCE_SIZE + 2)) + 1.0 + vec3_to_oct(distance_to_point > 1e-4 ? probe_to_point / distance_to_point : vec3(0.0, 1.0, 0.0)) * float(DDGI_DISTANCE_SIZE)) * ddgi.distance_texel_size;
		vec2 moments = textureLod(sampler2DArray(ddgi_distance_texture, ddgi_linear_sampler), vec3(distance_uv, level_f), 0.0).xy;
		if (distance_to_point > moments.x) {
			float variance = abs(moments.y - moments.x * moments.x);
			float delta = distance_to_point - moments.x;
			float chebyshev = variance / (variance + delta * delta);
			weight *= chebyshev * chebyshev * chebyshev;
			if (weight < 0.5) {
				float w2 = weight * weight;
				float w4 = w2 * w2;
				weight *= w4 * w2 * weight * 128.0;
			}
		}

		weight = max(1e-6, weight);
		if (weight < 0.2) {
			weight *= weight * weight * 25.0;
		}
#endif
		weight *= trilinear_weight;

		mean += weight * texelFetch(ddgi_mean_texture, probe_texel, 0).rgb;
#ifdef DDGI_MEDIUM_DIRECTIONAL
		for (uint c = 0u; c < 3u; c++) {
			moment[c] += weight * texelFetch(ddgi_moment_texture, ivec3(probe_xy, int(p_level + c * ddgi.level_count)), 0).xyz;
		}
#endif
		weight_sum += weight;
		trilinear_sum += trilinear_weight;
	}

	r_weight = weight_sum;
	r_confidence = trilinear_sum > 0.0 ? clamp(weight_sum / trilinear_sum, 0.0, 1.0) : 0.0;
#ifdef DDGI_MEDIUM_DIRECTIONAL
	for (uint c = 0u; c < 3u; c++) {
		r_moment[c] = weight_sum > 0.0 ? moment[c] / weight_sum : vec3(0.0);
	}
#endif
	return weight_sum > 0.0 ? mean / weight_sum : vec3(0.0);
}

vec4 ddgi_sample_medium(vec3 p_position
#ifdef DDGI_MEDIUM_DIRECTIONAL
		,
		out vec3 r_moment[3]
#endif
) {
	vec4 result = vec4(0.0);
	float occluded_coverage = 0.0;
	const float min_confidence = 1e-5;
#ifdef DDGI_MEDIUM_DIRECTIONAL
	r_moment = vec3[3](vec3(0.0), vec3(0.0), vec3(0.0));
#endif
	for (uint level = 0; level < ddgi.level_count && result.a < 0.999; level++) {
		float coverage = ddgi_level_coverage(level, p_position);
		if (coverage <= 0.0) {
			continue;
		}
		float weight_sum;
		float confidence;
#ifdef DDGI_MEDIUM_DIRECTIONAL
		vec3 level_moment[3];
		vec3 mean = ddgi_medium_level(level, p_position, weight_sum, confidence, level_moment);
#else
		vec3 mean = ddgi_medium_level(level, p_position, weight_sum, confidence);
#endif
		if (weight_sum <= 0.0) {
			continue;
		}
		if (confidence <= min_confidence) {
			occluded_coverage = max(occluded_coverage, coverage);
			continue;
		}
		float share = coverage * (1.0 - result.a);
		result.rgb += mean * share;
#ifdef DDGI_MEDIUM_DIRECTIONAL
		for (uint c = 0u; c < 3u; c++) {
			r_moment[c] += level_moment[c] * share;
		}
#endif
		result.a += share;
	}
	if (result.a > 0.0) {
		result.rgb /= result.a;
#ifdef DDGI_MEDIUM_DIRECTIONAL
		for (uint c = 0u; c < 3u; c++) {
			r_moment[c] /= result.a;
		}
#endif
		result.a = max(result.a, occluded_coverage);
	} else if (occluded_coverage > 0.0) {
		result.a = occluded_coverage;
	}
	return result;
}

#endif

#ifdef DDGI_SAMPLING

vec4 ddgi_sample_direction(vec3 p_position, vec3 p_normal, vec3 p_view, vec3 p_direction, float p_sharpen, float p_view_limit) {
	vec4 result = vec4(0.0);
	for (uint level = 0; level < ddgi.level_count && result.a < 0.999; level++) {
		float coverage = ddgi_level_coverage(level, p_position);
		if (coverage <= 0.0) {
			continue;
		}
		float weight_sum;
		vec3 irradiance = ddgi_sample_level(level, p_position, p_normal, p_view, p_direction, p_sharpen, p_view_limit, weight_sum);
		if (weight_sum <= DDGI_MIN_WEIGHT) {
			continue;
		}
		float share = coverage * (1.0 - result.a);
		result.rgb += irradiance * share;
		result.a += share;
	}
	if (result.a > 0.0) {
		result.rgb /= result.a;
	}
	return result;
}

vec4 ddgi_sample(vec3 p_position, vec3 p_normal, vec3 p_view) {
	return ddgi_sample_direction(p_position, p_normal, p_view, p_normal, 0.0, DDGI_NO_VIEW_LIMIT);
}

vec4 ddgi_sample_radiance(vec3 p_position, vec3 p_normal, vec3 p_view, vec3 p_direction, float p_view_limit) {
	return ddgi_sample_direction(p_position, p_normal, p_view, p_direction, DDGI_RADIANCE_SHARPEN, p_view_limit);
}

#endif
