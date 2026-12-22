///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2016, Intel Corporation
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
// documentation files (the "Software"), to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
// permit persons to whom the Software is furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of
// the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
// THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
// TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// File changes (yyyy-mm-dd)
// 2016-09-07: filip.strugar@intel.com: first commit
// 2020-12-05: clayjohn: convert to Vulkan and Godot
// 2021-05-27: clayjohn: convert SSAO to SSIL
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifdef GENERATE_MAP
layout(set = 0, binding = 0) uniform sampler2DArray source_texture;
#else
layout(set = 0, binding = 0) uniform sampler2D source_importance;
#endif
layout(r8, set = 1, binding = 0) uniform restrict writeonly image2D dest_image;

#ifdef PROCESS_MAPB
layout(set = 2, binding = 0, std430) buffer Counter {
	uint sum;
}
counter;
shared uint local_sum;
#endif

layout(push_constant, std430) uniform Params {
	vec2 half_screen_pixel_size;
	float intensity;
	float pad;
}
params;

void main() {
	ivec2 ssC = ivec2(gl_GlobalInvocationID.xy);
#ifdef PROCESS_MAPB
	if (gl_LocalInvocationIndex == 0u) {
		local_sum = 0u;
	}
	memoryBarrierShared();
	barrier();

	if (all(lessThan(ssC, imageSize(dest_image)))) {
		vec2 uv = (vec2(ssC) + 0.5f) * params.half_screen_pixel_size * 2.0;
		vec2 half_pixel = params.half_screen_pixel_size;

		vec4 vals;
		vals.x = textureLod(source_importance, uv + vec2(-half_pixel.x, -half_pixel.y * 3), 0.0).x;
		vals.y = textureLod(source_importance, uv + vec2(+half_pixel.x * 3, -half_pixel.y), 0.0).x;
		vals.z = textureLod(source_importance, uv + vec2(+half_pixel.x, +half_pixel.y * 3), 0.0).x;
		vals.w = textureLod(source_importance, uv + vec2(-half_pixel.x * 3, +half_pixel.y), 0.0).x;

		float avg = dot(vals, vec4(0.25, 0.25, 0.25, 0.25));
		imageStore(dest_image, ssC, vec4(avg));

		uint sum = uint(clamp(avg, 0.0, 1.0) * 255.0 + 0.5);
		if (sum > 0u && ((ssC.x % 3) + (ssC.y % 3)) == 0) {
			atomicAdd(local_sum, sum);
		}
	}
	memoryBarrierShared();
	barrier();
	if (gl_LocalInvocationIndex == 0u && local_sum > 0u) {
		atomicAdd(counter.sum, local_sum);
	}
#else
	if (any(greaterThanEqual(ssC, imageSize(dest_image)))) {
		return;
	}

#ifdef GENERATE_MAP
	// importance map stuff
	uvec2 base_position = ssC * 2;

	vec3 luma_w = vec3(0.2125, 0.7154, 0.0721) * params.intensity;
	float minV = 1.0;
	float maxV = 0.0;
	for (int i = 0; i < 4; i++) {
		float a = dot(texelFetch(source_texture, ivec3(base_position, i), 0).rgb, luma_w);
		float b = dot(texelFetch(source_texture, ivec3(base_position, i) + ivec3(0, 1, 0), 0).rgb, luma_w);
		float c = dot(texelFetch(source_texture, ivec3(base_position, i) + ivec3(1, 0, 0), 0).rgb, luma_w);
		float d = dot(texelFetch(source_texture, ivec3(base_position, i) + ivec3(1, 1, 0), 0).rgb, luma_w);

		maxV = max(maxV, max(max(a, b), max(c, d)));
		minV = min(minV, min(min(a, b), min(c, d)));
	}

	float min_max_diff = maxV - minV;

	imageStore(dest_image, ssC, vec4(pow(clamp(min_max_diff * 2.0, 0.0, 1.0), 0.6)));
#endif

#ifdef PROCESS_MAPA
	vec2 uv = (vec2(ssC) + 0.5) * params.half_screen_pixel_size * 2.0;

	vec2 half_pixel = params.half_screen_pixel_size;

	vec4 vals;
	vals.x = textureLod(source_importance, uv + vec2(-half_pixel.x * 3, -half_pixel.y), 0.0).x;
	vals.y = textureLod(source_importance, uv + vec2(+half_pixel.x, -half_pixel.y * 3), 0.0).x;
	vals.z = textureLod(source_importance, uv + vec2(+half_pixel.x * 3, +half_pixel.y), 0.0).x;
	vals.w = textureLod(source_importance, uv + vec2(-half_pixel.x, +half_pixel.y * 3), 0.0).x;

	float avg = dot(vals, vec4(0.25, 0.25, 0.25, 0.25));

	imageStore(dest_image, ssC, vec4(avg));
#endif

#endif
#endif
}
