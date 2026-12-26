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
	bvec4 bad = bvec4(isnan(p_v.x) || isinf(p_v.x), isnan(p_v.y) || isinf(p_v.y), isnan(p_v.z) || isinf(p_v.z), isnan(p_v.w) || isinf(p_v.w));
	return mix(clamp(p_v, vec4(0.0), vec4(65000.0)), vec4(0.0), bad);
}

void add_sample(vec4 p_ssil_value, float p_edge_value, inout vec4 r_sum, inout float r_sum_weight) {
	float weight = p_edge_value;
	if (weight <= 0.0 || any(isnan(p_ssil_value)) || any(isinf(p_ssil_value))) {
		return;
	}

	r_sum += (weight * p_ssil_value);
	r_sum_weight += weight;
}

#ifdef MODE_WIDE
vec4 sample_blurred_wide(ivec2 p_pos, vec2 p_coord) {
	vec4 ssil_value = sanitize_ssil(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(0, 0)));

	ivec2 edges_max = imageSize(source_edges) - ivec2(1);
	vec4 edgesLRTB = unpack_edges(imageLoad(source_edges, clamp(p_pos, ivec2(0), edges_max)).r);

	float sum_weight = 0.8;
	vec4 sum = ssil_value * sum_weight;

	if (edgesLRTB.x > 0.0) {
		float w = edgesLRTB.x * unpack_edge_component(imageLoad(source_edges, clamp(p_pos + ivec2(-2, 0), ivec2(0), edges_max)).r, 4u);
		if (w > 0.0) {
			add_sample(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(-2, 0)), w, sum, sum_weight);
		}
	}
	if (edgesLRTB.y > 0.0) {
		float w = edgesLRTB.y * unpack_edge_component(imageLoad(source_edges, clamp(p_pos + ivec2(2, 0), ivec2(0), edges_max)).r, 6u);
		if (w > 0.0) {
			add_sample(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(2, 0)), w, sum, sum_weight);
		}
	}
	if (edgesLRTB.z > 0.0) {
		float w = edgesLRTB.z * unpack_edge_component(imageLoad(source_edges, clamp(p_pos + ivec2(0, -2), ivec2(0), edges_max)).r, 0u);
		if (w > 0.0) {
			add_sample(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(0, -2)), w, sum, sum_weight);
		}
	}
	if (edgesLRTB.w > 0.0) {
		float w = edgesLRTB.w * unpack_edge_component(imageLoad(source_edges, clamp(p_pos + ivec2(0, 2), ivec2(0), edges_max)).r, 2u);
		if (w > 0.0) {
			add_sample(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(0, 2)), w, sum, sum_weight);
		}
	}

	return sum * (1.0 / sum_weight);
}
#endif

#ifdef MODE_SMART
vec4 sample_blurred(ivec2 p_pos, vec2 p_coord) {
	vec4 vC = sanitize_ssil(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(0, 0)));

	float packed_edges = imageLoad(source_edges, p_pos).r;
	vec4 edgesLRTB = unpack_edges(packed_edges);

	float sum_weight = 0.5;
	vec4 sum = vC * sum_weight;

	if (edgesLRTB.x > 0.0) {
		add_sample(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(-1, 0)), edgesLRTB.x, sum, sum_weight);
	}
	if (edgesLRTB.y > 0.0) {
		add_sample(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(1, 0)), edgesLRTB.y, sum, sum_weight);
	}
	if (edgesLRTB.z > 0.0) {
		add_sample(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(0, -1)), edgesLRTB.z, sum, sum_weight);
	}
	if (edgesLRTB.w > 0.0) {
		add_sample(textureLodOffset(source_ssil, vec2(p_coord), 0.0, ivec2(0, 1)), edgesLRTB.w, sum, sum_weight);
	}

	return sum * (1.0 / sum_weight);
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
