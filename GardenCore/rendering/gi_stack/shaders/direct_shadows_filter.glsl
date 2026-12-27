#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#include "direct_shadows_params_inc.glsl"

#define MAX_ENTRIES 8
#define CLAMP_RADIUS 2
#define NO_EVIDENCE_GAP 0.001

layout(set = 0, binding = 3, std430) restrict readonly buffer DirectLamps {
	DirectLamp data[];
}
direct_lamps;

layout(r16, set = 0, binding = 7) uniform restrict readonly image2DArray slot_image;
layout(rg32ui, set = 0, binding = 17) uniform restrict readonly uimage2D guide_image;

#ifdef MODE_CLAMP
layout(rg16f, set = 0, binding = 9) uniform restrict image2DArray accum_image;
layout(r32ui, set = 0, binding = 18) uniform restrict readonly uimage2D ray_image;
#endif

#ifdef MODE_FIRST
layout(rg16f, set = 0, binding = 9) uniform restrict readonly image2DArray accum_image;
layout(rgba16f, set = 0, binding = 10) uniform restrict readonly image2D rest_image;
layout(r16, set = 0, binding = 8) uniform restrict writeonly image2DArray out_image;
#endif

#ifdef MODE_SECOND
layout(rg16f, set = 0, binding = 9) uniform restrict readonly image2DArray accum_image;
layout(r16, set = 0, binding = 19) uniform restrict readonly image2DArray in_image;
layout(r16, set = 0, binding = 8) uniform restrict writeonly image2DArray out_image;
layout(rgba16f, set = 0, binding = 11) uniform restrict writeonly image2D debug_image;
#endif

#ifdef FIRST_FINAL
layout(rgba16f, set = 0, binding = 11) uniform restrict writeonly image2D debug_image;
#endif

uint read_slot(ivec2 p_pixel, uint p_layer) {
	return uint(round(imageLoad(slot_image, ivec3(p_pixel, int(p_layer))).r * 65535.0));
}

struct Guide {
	float depth;
	vec3 normal;
	vec3 position;
};

#ifdef QUARTER
Guide guide_from(uvec2 raw, ivec2 p_pixel) {
	Guide guide;
	guide.depth = direct_guide_depth(raw.x);
	guide.normal = direct_oct_decode(unpackSnorm2x16(raw.y));
	guide.position = direct_rebuild_position(direct_block_pixel(p_pixel, raw.x & 3u), guide.depth);
	return guide;
}
#else
Guide guide_from(uvec2 raw, ivec2 p_pixel) {
	Guide guide;
	guide.depth = uintBitsToFloat(raw.x);
	guide.normal = direct_oct_decode(unpackSnorm2x16(raw.y));
	vec2 uv = (vec2(p_pixel) + 0.5) * params.pixel_size * 2.0 - 1.0;
	vec2 at_unit = vec2(params.inv_projection[0][0], params.inv_projection[1][1]) * uv;
	guide.position = params.inv_projection[2][3] == 0.0 ? vec3(at_unit + params.inv_projection[3].xy, -guide.depth) : vec3(at_unit * guide.depth, -guide.depth);
	return guide;
}
#endif

Guide read_guide(ivec2 p_pixel) {
	return guide_from(imageLoad(guide_image, p_pixel).xy, p_pixel);
}

float geometry_weight(Guide p_center, Guide p_other, float p_inv_plane_scale) {
	if (p_other.depth <= 0.0) {
		return 0.0;
	}
	float facing = dot(p_center.normal, p_other.normal);
	if (facing <= 0.0) {
		return 0.0;
	}
	float plane = abs(dot(p_center.normal, p_other.position - p_center.position));
	float depth_weight = exp(-plane * p_inv_plane_scale);
	facing *= facing;
	facing *= facing;
	facing *= facing;
	return depth_weight * facing;
}

#ifdef MODE_CLAMP
void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel, params.size))) {
		return;
	}
	uvec2 center_raw = imageLoad(guide_image, pixel).xy;
#ifdef QUARTER
	if ((center_raw.x & ~3u) == 0u) {
		return;
	}
#else
	if (center_raw.x == 0u) {
		return;
	}
#endif
	uint own_limit = params.head_entries;
	uint slots[MAX_ENTRIES];
	float rays[MAX_ENTRIES];
	float hits[MAX_ENTRIES];
	bool wanted = false;
	for (uint i = 0u; i < own_limit; i++) {
		slots[i] = read_slot(pixel, i);
		if (slots[i] != 0u && direct_lamps.data[slots[i]].dynamic == 0u) {
			slots[i] = 0u;
		}
		wanted = wanted || slots[i] != 0u;
		rays[i] = 0.0;
		hits[i] = 0.0;
	}
	if (!wanted) {
		return;
	}
	Guide center = guide_from(center_raw, pixel);
	float inv_plane_scale = 1.0 / max(0.01 * center.depth, 1e-4);
	for (int dy = -CLAMP_RADIUS; dy <= CLAMP_RADIUS; dy++) {
		for (int dx = -CLAMP_RADIUS; dx <= CLAMP_RADIUS; dx++) {
			ivec2 at = pixel + ivec2(dx, dy);
			if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, params.size))) {
				continue;
			}
			uint ray = imageLoad(ray_image, at).x;
			uint slot = ray >> 16u;
			if (slot == 0u) {
				continue;
			}
			int match = -1;
			for (uint i = 0u; i < own_limit; i++) {
				if (slots[i] == slot) {
					match = int(i);
					break;
				}
			}
			if (match < 0) {
				continue;
			}
			if ((dx != 0 || dy != 0) && geometry_weight(center, read_guide(at), inv_plane_scale) < 0.5) {
				continue;
			}
			rays[match] += 1.0;
			hits[match] += float(ray & 1u);
		}
	}
	for (uint i = 0u; i < own_limit; i++) {
		if (slots[i] == 0u || rays[i] < params.clamp_min_rays) {
			continue;
		}
		vec2 accum = imageLoad(accum_image, ivec3(pixel, int(i))).rg;
		if (accum.y <= 0.0) {
			continue;
		}
		float mean = hits[i] / rays[i];
		float spread = params.clamp_sigmas * sqrt(mean * (1.0 - mean) / rays[i] + 1.0 / (rays[i] * rays[i]));
		float current = accum.x / accum.y;
		float clamped = clamp(current, mean - spread, mean + spread);
		if (clamped != current) {
			imageStore(accum_image, ivec3(pixel, int(i)), vec4(clamped * accum.y, accum.y, 0.0, 0.0));
		}
	}
}
#else

#ifdef MODE_FIRST
#define HALO 1
#else
#define HALO 2
#endif
#define TILE (8 + 2 * HALO)
#define TILE_SLOT_WORDS (MAX_ENTRIES / 2)

shared uvec2 tile_guide[TILE * TILE];
shared uint tile_slots[TILE * TILE * TILE_SLOT_WORDS];

uint tile_slot(uint p_texel, uint p_layer) {
	return (tile_slots[p_texel * TILE_SLOT_WORDS + (p_layer >> 1u)] >> ((p_layer & 1u) * 16u)) & 0xFFFFu;
}

void load_tile(ivec2 p_origin, uint p_layers) {
	for (uint k = gl_LocalInvocationIndex; k < uint(TILE * TILE); k += 64u) {
		ivec2 at = p_origin + ivec2(int(k % uint(TILE)), int(k / uint(TILE)));
		if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, params.size))) {
			continue;
		}
		uvec2 raw = imageLoad(guide_image, at).xy;
		tile_guide[k] = raw;
#ifdef QUARTER
		if ((raw.x & ~3u) == 0u) {
			continue;
		}
#else
		if (uintBitsToFloat(raw.x) <= 0.0) {
			continue;
		}
#endif
		for (uint j = 0u; j < p_layers; j += 2u) {
			uint low = read_slot(at, j);
			uint high = j + 1u < p_layers ? read_slot(at, j + 1u) : 0u;
			tile_slots[k * TILE_SLOT_WORDS + (j >> 1u)] = low | (high << 16u);
		}
	}
	memoryBarrierShared();
	barrier();
}

const float INV_NO_EVIDENCE_SCALE = 1.0 / (1.0 - NO_EVIDENCE_GAP);

float sampling_noise(vec2 p_accum) {
	float count = max(min(p_accum.y, params.history_cap), 1e-3);
	float inv_count = 1.0 / count;
	float raw = (p_accum.y > 0.0 && !isinf(p_accum.y)) ? p_accum.x / p_accum.y : 0.5;
	float mean = (!isnan(raw) && !isinf(raw)) ? clamp(raw, 0.0, 1.0) : 0.5;
	return (mean * (1.0 - mean) + inv_count) * inv_count;
}

float tail_noise(float p_value, float p_count) {
	float count = max(min(p_count, max(params.history_cap, 1.0)), 1e-3);
	float inv_count = 1.0 / count;
	float v = clamp(p_value, 0.0, 1.0);
	return (max(v * (1.0 - v), 0.125) + inv_count) * inv_count;
}

float range_weight(float p_own, float p_other, float p_noise) {
	float gap = p_own - p_other;
	return exp(-gap * gap * params.range_scale / max(p_noise, 1e-6));
}

void main() {
	ivec2 pixel = ivec2(gl_GlobalInvocationID.xy);
#if defined(MODE_SECOND) && !defined(EXTERNAL_ENTRIES)
	uint own_limit = params.entries - 1u;
	uint rest_layer = own_limit;
#else
	uint own_limit = params.head_entries;
	uint rest_layer = params.entries - 1u;
#endif
	uint layers = rest_layer + 3u;
	ivec2 tile_origin = ivec2(gl_WorkGroupID.xy) * 8 - HALO;
	load_tile(tile_origin, rest_layer + 1u);
	if (any(greaterThanEqual(pixel, params.size))) {
		return;
	}
	ivec2 center_at = pixel - tile_origin;
	uint center_texel = uint(center_at.y * TILE + center_at.x);
	Guide center = guide_from(tile_guide[center_texel], pixel);
	if (center.depth <= 0.0) {
		for (uint i = 0u; i < layers; i++) {
			imageStore(out_image, ivec3(pixel, int(i)), vec4(1.0));
		}
		return;
	}
	uint slots[MAX_ENTRIES];
	float inv_two_sigma[MAX_ENTRIES];
	float own_value[MAX_ENTRIES];
	float own_noise[MAX_ENTRIES];
	float sum[MAX_ENTRIES + 2];
	float total[MAX_ENTRIES + 2];
	for (uint i = 0u; i < own_limit; i++) {
		slots[i] = tile_slot(center_texel, i);
		float sigma = params.kernel_floor;
		if (slots[i] != 0u) {
			float reach = params.inv_projection[2][3] == 0.0 ? 1.0 : center.depth;
			sigma = max(sigma, params.kernel_scale * direct_lamps.data[slots[i]].size / max(reach * params.world_per_pixel, 1e-6));
		}
		sigma = max(sigma, 1e-3);
		inv_two_sigma[i] = 1.0 / (2.0 * sigma * sigma);
		vec2 own_accum = imageLoad(accum_image, ivec3(pixel, int(i))).rg;
		own_noise[i] = sampling_noise(own_accum);
		own_value[i] = own_accum.y > 0.0 ? own_accum.x / own_accum.y : 0.5;
#ifdef MODE_SECOND
		float own_seen = imageLoad(in_image, ivec3(pixel, int(i))).r;
		if (own_seen > 0.0) {
			own_value[i] = (own_seen - NO_EVIDENCE_GAP) * INV_NO_EVIDENCE_SCALE;
		}
#endif
	}
	uint tail_end = rest_layer - ((params.pad0 & 1u) != 0u && rest_layer > own_limit ? 1u : 0u);
	bool filter_tail = own_limit < tail_end && params.tail_visibility == 0u;
#ifndef MODE_FIRST
	float pass2_count = min(max(params.history_cap, 1.0), 16.0);
#endif
	if (filter_tail) {
#ifdef MODE_FIRST
		float center_rest_a = imageLoad(rest_image, pixel).a;
		bool center_rest_valid = center_rest_a > 0.0 && !isinf(center_rest_a);
		for (uint i = own_limit; i < tail_end; i++) {
			vec2 own_tail = imageLoad(accum_image, ivec3(pixel, int(i))).rg;
			bool valid = own_tail.y > 0.0 && !isinf(own_tail.y);
#ifdef QUARTER
			valid = valid && tile_slot(center_texel, i) != 0u;
#endif
			float raw = valid ? own_tail.x / own_tail.y : 0.5;
			valid = valid && !isnan(raw) && !isinf(raw);
			own_value[i] = valid ? clamp(raw, 0.0, 1.0) : 0.5;
			own_noise[i] = (valid && center_rest_valid) ? tail_noise(own_value[i], center_rest_a) : 1e6;
		}
#else
		for (uint i = own_limit; i < tail_end; i++) {
			float own_seen = imageLoad(in_image, ivec3(pixel, int(i))).r;
			bool valid = own_seen > 0.0;
#ifdef QUARTER
			valid = valid && tile_slot(center_texel, i) != 0u;
#endif
			if (valid) {
				own_value[i] = clamp((own_seen - NO_EVIDENCE_GAP) * INV_NO_EVIDENCE_SCALE, 0.0, 1.0);
				own_noise[i] = tail_noise(own_value[i], pass2_count);
			} else {
				own_value[i] = 0.5;
				own_noise[i] = 1e6;
			}
		}
#endif
	}
	for (uint i = 0u; i < layers; i++) {
		sum[i] = 0.0;
		total[i] = 0.0;
	}
	uint rest_key = tile_slot(center_texel, rest_layer);
#ifdef MODE_FIRST
	const int step_size = 1;
#else
	const int step_size = 2;
#endif
	const float kernel[3] = float[3](0.25, 0.5, 0.25);
	const float inv_plane_scale = 1.0 / max(0.01 * center.depth, 1e-4);
	float ring_weight[MAX_ENTRIES * 3];
	for (uint i = 0u; i < own_limit; i++) {
		if (slots[i] == 0u) {
			continue;
		}
		float r1 = exp(-float(step_size * step_size) * inv_two_sigma[i]);
		ring_weight[i * 3u + 0u] = 1.0;
		ring_weight[i * 3u + 1u] = r1;
		ring_weight[i * 3u + 2u] = r1 * r1;
	}
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			ivec2 at = pixel + ivec2(dx, dy) * step_size;
			if (any(lessThan(at, ivec2(0))) || any(greaterThanEqual(at, params.size))) {
				continue;
			}
			ivec2 tile_at = at - tile_origin;
			uint texel = uint(tile_at.y * TILE + tile_at.x);
			float base = kernel[dx + 1] * kernel[dy + 1];
			if (dx != 0 || dy != 0) {
				base *= geometry_weight(center, guide_from(tile_guide[texel], at), inv_plane_scale);
				if (base <= 0.0) {
					continue;
				}
			}
			uint ring = uint(dx * dx + dy * dy);
			for (uint j = 0u; j < own_limit; j++) {
				uint slot = tile_slot(texel, j);
				if (slot == 0u) {
					continue;
				}
				for (uint i = 0u; i < own_limit; i++) {
					if (slots[i] != slot) {
						continue;
					}
					float weight = base * ring_weight[i * 3u + ring];
#ifdef MODE_FIRST
					vec2 accum = imageLoad(accum_image, ivec3(at, int(j))).rg;
					if (accum.y > 0.0) {
						float value = accum.x / accum.y;
						float rw = (dx == 0 && dy == 0) ? 1.0 : range_weight(own_value[i], value, own_noise[i] + sampling_noise(accum));
						float evidence = weight * min(accum.y, params.history_cap) * rw;
						sum[i] += evidence * value;
						total[i] += evidence;
					}
#else
					float seen = imageLoad(in_image, ivec3(at, int(j))).r;
					if (seen > 0.0) {
						float value = (seen - NO_EVIDENCE_GAP) * INV_NO_EVIDENCE_SCALE;
						float rw = (dx == 0 && dy == 0) ? 1.0 : range_weight(own_value[i], value, own_noise[i] + sampling_noise(imageLoad(accum_image, ivec3(at, int(j))).rg));
						float kept = weight * rw;
						sum[i] += kept * value;
						total[i] += kept;
					}
#endif
					break;
				}
			}
			if (rest_key != 0u && tile_slot(texel, rest_layer) == rest_key) {
#ifdef MODE_FIRST
				vec4 rest = imageLoad(rest_image, at);
				if (rest.a > 0.0 && !isinf(rest.a)) {
					float rest_count = min(rest.a, max(params.history_cap, 1.0));
					float evidence = base * rest_count;
					for (uint c = 0u; c < 3u; c++) {
						float rc = rest[c] / rest.a;
						if (!isnan(rc) && !isinf(rc)) {
							sum[rest_layer + c] += evidence * clamp(rc, 0.0, 1.0);
							total[rest_layer + c] += evidence;
						}
					}
					if (filter_tail) {
						for (uint i = own_limit; i < tail_end; i++) {
#ifdef QUARTER
							if (tile_slot(center_texel, i) == 0u || tile_slot(texel, i) == 0u) {
								continue;
							}
#endif
							vec2 tail = imageLoad(accum_image, ivec3(at, int(i))).rg;
							if (tail.y > 0.0 && !isinf(tail.y)) {
								float raw = tail.x / tail.y;
								if (!isnan(raw) && !isinf(raw)) {
									float value = clamp(raw, 0.0, 1.0);
									float kept = evidence * range_weight(own_value[i], value, own_noise[i] + tail_noise(value, rest_count));
									sum[i] += kept * value;
									total[i] += kept;
								}
							}
						}
					}
				}
#else
				for (uint c = 0u; c < 3u; c++) {
					float seen = imageLoad(in_image, ivec3(at, int(rest_layer + c))).r;
					if (seen > 0.0) {
						sum[rest_layer + c] += base * clamp((seen - NO_EVIDENCE_GAP) * INV_NO_EVIDENCE_SCALE, 0.0, 1.0);
						total[rest_layer + c] += base;
					}
				}
				if (filter_tail) {
					for (uint i = own_limit; i < tail_end; i++) {
#ifdef QUARTER
						if (tile_slot(center_texel, i) == 0u || tile_slot(texel, i) == 0u) {
							continue;
						}
#endif
						float seen = imageLoad(in_image, ivec3(at, int(i))).r;
						if (seen > 0.0) {
							float value = clamp((seen - NO_EVIDENCE_GAP) * INV_NO_EVIDENCE_SCALE, 0.0, 1.0);
							float rw = (dx == 0 && dy == 0) ? 1.0 : range_weight(own_value[i], value, own_noise[i] + tail_noise(value, pass2_count));
							float kept = base * rw;
							sum[i] += kept * value;
							total[i] += kept;
						}
					}
				}
#endif
			}
		}
	}
	for (uint i = 0u; i < layers; i++) {
		float value = total[i] > 0.0 ? clamp(sum[i] / total[i], 0.0, 1.0) : 1.0;
#if defined(MODE_FIRST) && !defined(FIRST_FINAL)
		value = total[i] > 0.0 ? NO_EVIDENCE_GAP + (1.0 - NO_EVIDENCE_GAP) * value : 0.0;
#endif
#if defined(MODE_SECOND) || defined(FIRST_FINAL)
#ifdef EXTERNAL_ENTRIES
		if (i >= own_limit && i < rest_layer) {
			if (i >= tail_end) {
				value = 1.0;
			} else if (!filter_tail || total[i] <= 0.0) {
				vec2 tail = imageLoad(accum_image, ivec3(pixel, int(i))).rg;
				bool valid = tail.y > 0.0 && !isinf(tail.y);
				float raw = valid ? tail.x / tail.y : 1.0;
				value = valid && !isnan(raw) && !isinf(raw) ? clamp(raw, 0.0, 1.0) : 1.0;
			}
		}
		if (params.force_one != 0u && !(params.tail_visibility == 2u && i >= own_limit && i < rest_layer)) {
			value = 1.0;
		}
#ifdef QUARTER
		if (!(i >= own_limit && i < rest_layer)) {
			value = direct_pack_known(value, total[i] > 0.0 || params.force_one != 0u);
		}
#endif
#else
		if (params.force_one != 0u) {
			value = 1.0;
		}
#endif
#endif
		imageStore(out_image, ivec3(pixel, int(i)), vec4(value));
	}
#if defined(MODE_SECOND) || defined(FIRST_FINAL)
	if (params.debug_view == 6u) {
		imageStore(debug_image, pixel, vec4(vec3(total[0] > 0.0 ? sum[0] / total[0] : 1.0), 1.0));
	}
#endif
}
#endif
