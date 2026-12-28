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
///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_ssao;

layout(rg8, set = 1, binding = 0) uniform restrict writeonly image2D dest_image;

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

void add_sample(float p_ssao_value, float p_edge_value, inout float r_sum, inout float r_sum_weight) {
	float weight = p_edge_value;

	r_sum += (weight * p_ssao_value);
	r_sum_weight += weight;
}

#ifdef MODE_WIDE
shared vec2 ssao_tile[12][12];

vec2 sample_blurred_wide(ivec2 p_local) {
	int lx = p_local.x + 2;
	int ly = p_local.y + 2;
	vec2 vC = ssao_tile[ly][lx];

	float packed_edges = vC.y;
	vec4 edgesLRTB = unpack_edges(packed_edges);

	float sum_weight = 0.8f;
	float sum = vC.x * sum_weight;

	if (edgesLRTB.x > 0.0) {
		vec2 vL = ssao_tile[ly][lx - 2];
		add_sample(vL.x, edgesLRTB.x * unpack_edge_component(vL.y, 4u), sum, sum_weight);
	}
	if (edgesLRTB.y > 0.0) {
		vec2 vR = ssao_tile[ly][lx + 2];
		add_sample(vR.x, edgesLRTB.y * unpack_edge_component(vR.y, 6u), sum, sum_weight);
	}
	if (edgesLRTB.z > 0.0) {
		vec2 vT = ssao_tile[ly - 2][lx];
		add_sample(vT.x, edgesLRTB.z * unpack_edge_component(vT.y, 0u), sum, sum_weight);
	}
	if (edgesLRTB.w > 0.0) {
		vec2 vB = ssao_tile[ly + 2][lx];
		add_sample(vB.x, edgesLRTB.w * unpack_edge_component(vB.y, 2u), sum, sum_weight);
	}

	return vec2(sum / sum_weight, packed_edges);
}
#endif

#ifdef MODE_SMART
shared vec2 ssao_tile[10][10];

vec2 sample_blurred(ivec2 p_local) {
	int lx = p_local.x + 1;
	int ly = p_local.y + 1;
	vec2 center = ssao_tile[ly][lx];
	float packed_edges = center.y;
	vec4 edgesLRTB = unpack_edges(packed_edges);

	float ssao_value = center.x;
	float ssao_valueL = ssao_tile[ly][lx - 1].x;
	float ssao_valueT = ssao_tile[ly - 1][lx].x;
	float ssao_valueR = ssao_tile[ly][lx + 1].x;
	float ssao_valueB = ssao_tile[ly + 1][lx].x;

	float sum_weight = 0.5;
	float sum = ssao_value * sum_weight;

	add_sample(ssao_valueL, edgesLRTB.x, sum, sum_weight);
	add_sample(ssao_valueR, edgesLRTB.y, sum, sum_weight);

	add_sample(ssao_valueT, edgesLRTB.z, sum, sum_weight);
	add_sample(ssao_valueB, edgesLRTB.w, sum, sum_weight);

	float ssao_avg = sum / sum_weight;

	ssao_value = ssao_avg;

	return vec2(ssao_value, packed_edges);
}
#endif

void main() {
	// Pixel being shaded
	ivec2 ssC = ivec2(gl_GlobalInvocationID.xy);
	ivec2 dest_size = imageSize(dest_image);

#ifdef MODE_NON_SMART
	if (any(greaterThanEqual(ssC, dest_size))) {
		return;
	}

	vec2 half_pixel = params.half_screen_pixel_size * 0.5;

	vec2 uv = (vec2(gl_GlobalInvocationID.xy) + vec2(0.5, 0.5)) * params.half_screen_pixel_size;

	vec2 center = textureLod(source_ssao, vec2(uv), 0.0).xy;

	vec4 vals;
	vals.x = textureLod(source_ssao, vec2(uv + vec2(-half_pixel.x * 3, -half_pixel.y)), 0.0).x;
	vals.y = textureLod(source_ssao, vec2(uv + vec2(+half_pixel.x, -half_pixel.y * 3)), 0.0).x;
	vals.z = textureLod(source_ssao, vec2(uv + vec2(-half_pixel.x, +half_pixel.y * 3)), 0.0).x;
	vals.w = textureLod(source_ssao, vec2(uv + vec2(+half_pixel.x * 3, +half_pixel.y)), 0.0).x;

	vec2 sampled = vec2(dot(vals, vec4(0.2)) + center.x * 0.2, center.y);

#else
#ifdef MODE_SMART
	ivec2 tile_origin = ivec2(gl_WorkGroupID.xy) * 8 - ivec2(1);
	for (uint idx = gl_LocalInvocationIndex; idx < 100u; idx += 64u) {
		uint tx = idx % 10u;
		uint ty = idx / 10u;
		ivec2 coord = tile_origin + ivec2(int(tx), int(ty));
		ssao_tile[ty][tx] = textureLod(source_ssao, (vec2(coord) + vec2(0.5, 0.5)) * params.half_screen_pixel_size, 0.0).xy;
	}
	memoryBarrierShared();
	barrier();
	if (any(greaterThanEqual(ssC, dest_size))) {
		return;
	}
	vec2 sampled = sample_blurred(ivec2(gl_LocalInvocationID.xy));
#else // MODE_WIDE
	ivec2 tile_origin = ivec2(gl_WorkGroupID.xy) * 8 - ivec2(2);
	for (uint idx = gl_LocalInvocationIndex; idx < 144u; idx += 64u) {
		uint tx = idx % 12u;
		uint ty = idx / 12u;
		ivec2 coord = tile_origin + ivec2(int(tx), int(ty));
		ssao_tile[ty][tx] = textureLod(source_ssao, (vec2(coord) + vec2(0.5, 0.5)) * params.half_screen_pixel_size, 0.0).xy;
	}
	memoryBarrierShared();
	barrier();
	if (any(greaterThanEqual(ssC, dest_size))) {
		return;
	}
	vec2 sampled = sample_blurred_wide(ivec2(gl_LocalInvocationID.xy));
#endif

#endif
	imageStore(dest_image, ivec2(ssC), vec4(sampled, 0.0, 0.0));
}
