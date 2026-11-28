#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_control_flow_attributes : enable

#define CORTAO_GLSL 1
#define CORTAO_PERSPECTIVE_PROJECTION 1
#define CORTAO_16_BIT 0

#include "thirdparty/cortao/CORTAOFilterPass.h"

layout(push_constant, std430) uniform Params {
	CORTAOFilterPassParameters cortao;
	float final_power;
	uint pad0;
	uint pad1;
	uint pad2;
}
params;

layout(set = 0, binding = 0) uniform usampler2D packed_data;
layout(set = 0, binding = 1) uniform sampler2D source_ao;

layout(r8, set = 1, binding = 0) uniform restrict writeonly image2D dest_ao;

uvec4 cortao_gatherPackedData(vec2 p_uv, ivec2 p_offset) {
	return textureGatherOffset(packed_data, p_uv, p_offset);
}

vec4 cortao_gatherSSAO(vec2 p_uv, ivec2 p_offset) {
	return textureGatherOffset(source_ao, p_uv, p_offset);
}

void cortao_writeFilterOutput(ivec2 p_pixel, float p_ao) {
	imageStore(dest_ao, p_pixel, vec4(pow(clamp(p_ao, 0.0, 1.0), params.final_power)));
}

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

void main() {
	uvec2 resolution = uvec2(params.cortao.packedResolution & 0xFFFFu, params.cortao.packedResolution >> 16u);
	ivec2 base = ivec2(gl_GlobalInvocationID.xy) * 2;
	for (int i = 0; i < 4; i++) {
		ivec2 pixel = base + ivec2(i & 1, i >> 1);
		if (all(lessThan(uvec2(pixel), resolution)) && texelFetch(packed_data, pixel, 0).r == 0u) {
			imageStore(dest_ao, pixel, vec4(1.0));
		}
	}
	cortao_filterPass(gl_GlobalInvocationID.xy, params.cortao);
}
