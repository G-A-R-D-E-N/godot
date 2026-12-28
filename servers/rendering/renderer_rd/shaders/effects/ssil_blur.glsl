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

layout(set = 0, binding = 0) uniform sampler2D source_ssil;

layout(rgba16f, set = 1, binding = 0) uniform restrict writeonly image2D dest_image;

layout(r8, set = 2, binding = 0) uniform restrict readonly image2D source_edges;

layout(push_constant, std430) uniform Params {
	float edge_sharpness;
	float pad;
	vec2 half_screen_pixel_size;
}
params;

vec4 unpack_edges(float p_packed_val) {
	uint packed_val = uint(p_packed_val * 255.5);
	vec4 edgesLRTB = vec4(
			float((packed_val >> 6u) & 0x03u),
			float((packed_val >> 4u) & 0x03u),
			float((packed_val >> 2u) & 0x03u),
			float(packed_val & 0x03u)) * (1.0 / 3.0);

	return clamp(edgesLRTB + params.edge_sharpness, 0.0, 1.0);
}

float unpack_edge_component(float p_packed_val, uint p_shift) {
	uint packed_val = uint(p_packed_val * 255.5);
	return clamp(float((packed_val >> p_shift) & 0x03u) * (1.0 / 3.0) + params.edge_sharpness, 0.0, 1.0);
}

vec4 sanitize_ssil(vec4 p_v) {
	bvec4 bad = equal(floatBitsToUint(p_v) & uvec4(0x7F800000u), uvec4(0x7F800000u));
	return mix(clamp(p_v, vec4(0.0), vec4(65000.0)), vec4(0.0), bad);
}

vec4 weighted(vec4 p_value, float p_weight) {
	bool usable = p_weight > 0.0 && !any(equal(floatBitsToUint(p_value) & uvec4(0x7F800000u), uvec4(0x7F800000u)));
	return usable ? p_weight * p_value : vec4(0.0);
}

float counted(vec4 p_value, float p_weight) {
	bool usable = p_weight > 0.0 && !any(equal(floatBitsToUint(p_value) & uvec4(0x7F800000u), uvec4(0x7F800000u)));
	return usable ? p_weight : 0.0;
}

vec4 blend_neighbours(vec4 p_centre, float p_centre_weight, vec4 p_left, vec4 p_right, vec4 p_top, vec4 p_bottom, vec4 p_weights) {
	vec4 sum = p_centre * p_centre_weight;
	sum += weighted(p_left, p_weights.x);
	sum += weighted(p_right, p_weights.y);
	sum += weighted(p_top, p_weights.z);
	sum += weighted(p_bottom, p_weights.w);
	float sum_weight = p_centre_weight;
	sum_weight += counted(p_left, p_weights.x);
	sum_weight += counted(p_right, p_weights.y);
	sum_weight += counted(p_top, p_weights.z);
	sum_weight += counted(p_bottom, p_weights.w);
	return sum * (1.0 / sum_weight);
}

#ifdef MODE_WIDE
vec4 sample_blurred_wide(ivec2 p_pos, vec2 p_coord) {
	ivec2 edges_max = imageSize(source_edges) - ivec2(1);
	float edges_here = imageLoad(source_edges, clamp(p_pos, ivec2(0), edges_max)).r;
	float edges_left = imageLoad(source_edges, clamp(p_pos + ivec2(-2, 0), ivec2(0), edges_max)).r;
	float edges_right = imageLoad(source_edges, clamp(p_pos + ivec2(2, 0), ivec2(0), edges_max)).r;
	float edges_top = imageLoad(source_edges, clamp(p_pos + ivec2(0, -2), ivec2(0), edges_max)).r;
	float edges_bottom = imageLoad(source_edges, clamp(p_pos + ivec2(0, 2), ivec2(0), edges_max)).r;
	vec4 centre = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(0, 0));
	vec4 left = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(-2, 0));
	vec4 right = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(2, 0));
	vec4 top = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(0, -2));
	vec4 bottom = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(0, 2));

	vec4 weights = unpack_edges(edges_here);
	weights *= vec4(unpack_edge_component(edges_left, 4u), unpack_edge_component(edges_right, 6u), unpack_edge_component(edges_top, 0u), unpack_edge_component(edges_bottom, 2u));
	return blend_neighbours(sanitize_ssil(centre), 0.8, left, right, top, bottom, weights);
}
#endif

#ifdef MODE_SMART
vec4 sample_blurred(ivec2 p_pos, vec2 p_coord) {
	float edges_here = imageLoad(source_edges, p_pos).r;
	vec4 centre = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(0, 0));
	vec4 left = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(-1, 0));
	vec4 right = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(1, 0));
	vec4 top = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(0, -1));
	vec4 bottom = textureLodOffset(source_ssil, p_coord, 0.0, ivec2(0, 1));
	return blend_neighbours(sanitize_ssil(centre), 0.5, left, right, top, bottom, unpack_edges(edges_here));
}
#endif

void main() {
	// Pixel being shaded
	ivec2 ssC = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(ssC, imageSize(dest_image)))) {
		return;
	}

#ifdef MODE_NON_SMART

	vec2 half_pixel = params.half_screen_pixel_size * 0.5;

	vec2 uv = (vec2(gl_GlobalInvocationID.xy) + vec2(0.5, 0.5)) * params.half_screen_pixel_size;

	vec4 value = sanitize_ssil(textureLod(source_ssil, uv, 0.0));
	value += sanitize_ssil(textureLod(source_ssil, vec2(uv + vec2(-half_pixel.x * 3, -half_pixel.y)), 0.0));
	value += sanitize_ssil(textureLod(source_ssil, vec2(uv + vec2(+half_pixel.x, -half_pixel.y * 3)), 0.0));
	value += sanitize_ssil(textureLod(source_ssil, vec2(uv + vec2(-half_pixel.x, +half_pixel.y * 3)), 0.0));
	value += sanitize_ssil(textureLod(source_ssil, vec2(uv + vec2(+half_pixel.x * 3, +half_pixel.y)), 0.0));

	vec4 sampled = sanitize_ssil(value * 0.2);

#else
#ifdef MODE_SMART
	vec4 sampled = sample_blurred(ssC, (vec2(gl_GlobalInvocationID.xy) + vec2(0.5, 0.5)) * params.half_screen_pixel_size);
#else // MODE_WIDE
	vec4 sampled = sample_blurred_wide(ssC, (vec2(gl_GlobalInvocationID.xy) + vec2(0.5, 0.5)) * params.half_screen_pixel_size);
#endif
#endif // MODE_NON_SMART
	imageStore(dest_image, ssC, sampled);
}
