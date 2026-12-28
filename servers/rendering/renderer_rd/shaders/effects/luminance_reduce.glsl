#[compute]

#version 450

#VERSION_DEFINES

#define BLOCK_SIZE 8

layout(local_size_x = BLOCK_SIZE, local_size_y = BLOCK_SIZE, local_size_z = 1) in;

#ifdef SKIP_NEAR
#define SUM_TYPE vec3
#define SUM_FORMAT rgba32f
#define NEAR_SHARE_LOW 0.2
#define NEAR_SHARE_HIGH 0.4
#else
#define SUM_TYPE float
#define SUM_FORMAT r32f
#endif

#if defined(SKIP_NEAR) && !defined(WRITE_LUMINANCE) && !defined(LAST_LEVEL)
#define DEST_FORMAT rgba32f
#else
#define DEST_FORMAT r32f
#endif

shared SUM_TYPE tmp_data[BLOCK_SIZE * BLOCK_SIZE];
#ifdef READ_TEXTURE
shared float s_highlight_cap;
#endif

#ifdef READ_TEXTURE

//use for main texture
layout(set = 0, binding = 0) uniform sampler2D source_texture;
#ifdef SKIP_NEAR
layout(set = 0, binding = 1) uniform sampler2D source_depth;
#endif

#else

//use for intermediate textures
layout(SUM_FORMAT, set = 0, binding = 0) uniform restrict readonly image2D source_luminance;

#endif

layout(DEST_FORMAT, set = 1, binding = 0) uniform restrict writeonly image2D dest_luminance;

#if defined(READ_TEXTURE) || defined(WRITE_LUMINANCE)
layout(set = 2, binding = 0) uniform sampler2D prev_luminance;
#endif

layout(push_constant, std430) uniform Params {
	ivec2 source_size;
	float max_luminance;
	float min_luminance;
	float exposure_adjust;
	float block_scale;
	float highlight_limit;
	float adaptation;
	float adaptation_pivot;
	uint final_level;
	float light_limit;
	uint hold;
	float near_depth;
	uint pad0;
	uint pad1;
	uint pad2;
}
params;

#include "luminance_adaptation_inc.glsl"

void main() {
	uint t = (gl_LocalInvocationID.y << 3u) | gl_LocalInvocationID.x;
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);

#ifdef READ_TEXTURE
	if (params.highlight_limit > 0.0) {
		if (t == 0u) {
			float prev_avg = texelFetch(prev_luminance, ivec2(0, 0), 0).r;
			s_highlight_cap = (prev_avg > 0.0 && (floatBitsToUint(prev_avg) & 0x7F800000u) != 0x7F800000u) ? (luminance_unadapt(prev_avg, params.adaptation, params.adaptation_pivot) * params.highlight_limit) : -1.0;
		}
		memoryBarrierShared();
		barrier();
	}
#endif

	if (all(lessThan(pos, params.source_size))) {
#ifdef READ_TEXTURE
		vec3 v = texelFetch(source_texture, pos, 0).rgb;
		float lum = 0.0;
		uvec3 vb = floatBitsToUint(v) & 0x7FFFFFFFu;
		if (max(vb.r, max(vb.g, vb.b)) <= 0x7F800000u) {
			lum = max(v.r, max(v.g, v.b));
			lum = floatBitsToUint(lum) == 0x7F800000u ? params.max_luminance : max(lum, 0.0);
		}
		if (params.highlight_limit > 0.0 && s_highlight_cap >= 0.0) {
			lum = min(lum, s_highlight_cap);
		}
#ifdef SKIP_NEAR
		tmp_data[t] = texelFetch(source_depth, pos, 0).r > params.near_depth ? vec3(0.0, lum, 1.0) : vec3(lum, 0.0, 0.0);
#else
		tmp_data[t] = lum;
#endif
#else
#ifdef SKIP_NEAR
		vec3 sums = imageLoad(source_luminance, pos).rgb;
		tmp_data[t] = mix(max(sums, vec3(0.0)), vec3(0.0), equal(floatBitsToUint(sums) & uvec3(0x7F800000u), uvec3(0x7F800000u)));
#else
		float lum = imageLoad(source_luminance, pos).r;
		tmp_data[t] = (floatBitsToUint(lum) & 0x7F800000u) == 0x7F800000u ? 0.0 : max(lum, 0.0);
#endif
#endif
	} else {
		tmp_data[t] = SUM_TYPE(0.0);
	}

	memoryBarrierShared();
	barrier();

	uint size = (BLOCK_SIZE * BLOCK_SIZE) >> 1;

	while (size > 1u) {
		if (t < size) {
			tmp_data[t] += tmp_data[t + size];
		}
		memoryBarrierShared();
		barrier();

		size >>= 1;
	}

	if (t == 0u) {
		SUM_TYPE total = tmp_data[0] + tmp_data[1];
#ifdef SKIP_NEAR
		vec3 sums = total * params.block_scale;
#if defined(WRITE_LUMINANCE) || defined(LAST_LEVEL)
		float avg = mix(sums.x / max(1.0 - sums.z, 0.01), sums.x + sums.y, smoothstep(NEAR_SHARE_LOW, NEAR_SHARE_HIGH, sums.z));
#else
		imageStore(dest_luminance, ivec2(gl_WorkGroupID.xy), vec4(sums, 0.0));
		return;
#endif
#else
		float avg = total * params.block_scale;
#endif
#if !defined(SKIP_NEAR) || defined(WRITE_LUMINANCE) || defined(LAST_LEVEL)
		if (params.final_level != 0u) {
			avg = luminance_adapt(avg, params.adaptation, params.adaptation_pivot);
			avg = (floatBitsToUint(avg) & 0x7F800000u) == 0x7F800000u ? params.min_luminance : clamp(avg, params.min_luminance, params.max_luminance);
		} else if ((floatBitsToUint(avg) & 0x7F800000u) == 0x7F800000u) {
			avg = 0.0;
		}
#ifdef WRITE_LUMINANCE
		float prev_lum = texelFetch(prev_luminance, ivec2(0, 0), 0).r; //1 pixel previous exposure
		bool prev_valid = prev_lum > 0.0 && (floatBitsToUint(prev_lum) & 0x7F800000u) != 0x7F800000u;
		if (prev_valid) {
			if (params.hold != 0u) {
				avg = prev_lum;
			} else {
				avg = clamp(prev_lum + (avg - prev_lum) * clamp(params.exposure_adjust, 0.0, 1.0), params.min_luminance, params.max_luminance);
				if (params.light_limit > 0.0) {
					avg = max(min(avg, prev_lum * params.light_limit), params.min_luminance);
				}
			}
		}
#endif
		imageStore(dest_luminance, ivec2(gl_WorkGroupID.xy), vec4(avg));
#endif
	}
}
