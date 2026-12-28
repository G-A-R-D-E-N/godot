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
	float ao = clamp(p_ao, 0.0, 1.0);
	imageStore(dest_ao, p_pixel, vec4(params.final_power == 1.0 ? ao : pow(ao, params.final_power)));
}

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

void main() {
	uvec2 resolution = cortao_getResolution(params.cortao.packedResolution);
	uvec2 pixel_coords = (gl_GlobalInvocationID.xy << 1u) | 1u;
	if (pixel_coords.x > resolution.x || pixel_coords.y > resolution.y) {
		return;
	}
	uvec4 center = textureGather(packed_data, vec2(pixel_coords) / vec2(resolution));
	ivec2 base = ivec2(pixel_coords - 1u);
	if (center.w == 0u) {
		imageStore(dest_ao, base, vec4(1.0));
	}
	if (center.z == 0u && pixel_coords.x < resolution.x) {
		imageStore(dest_ao, base + ivec2(1, 0), vec4(1.0));
	}
	if (center.x == 0u && pixel_coords.y < resolution.y) {
		imageStore(dest_ao, base + ivec2(0, 1), vec4(1.0));
	}
	if (center.y == 0u && pixel_coords.x < resolution.x && pixel_coords.y < resolution.y) {
		imageStore(dest_ao, base + ivec2(1, 1), vec4(1.0));
	}
	if ((center.x | center.y | center.z | center.w) == 0u) {
		return;
	}
	cortao_filterPass(gl_GlobalInvocationID.xy, params.cortao);
}
