#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_control_flow_attributes : enable

#define CORTAO_GLSL 1
#define CORTAO_PERSPECTIVE_PROJECTION 1
#define CORTAO_16_BIT 0

#include "thirdparty/cortao/CORTAOPrepass.h"

layout(push_constant, std430) uniform Params {
	CORTAOPrepassParameters cortao;
}
params;

layout(set = 0, binding = 0) uniform sampler2D source_depth;
layout(rgba8, set = 0, binding = 1) uniform restrict readonly image2D source_normal;

layout(r32ui, set = 1, binding = 0) uniform restrict writeonly uimage2D dest_packed0;
layout(r32ui, set = 1, binding = 1) uniform restrict writeonly uimage2D dest_packed1;
layout(r32ui, set = 1, binding = 2) uniform restrict writeonly uimage2D dest_packed2;
layout(r32ui, set = 1, binding = 3) uniform restrict writeonly uimage2D dest_packed3;
layout(r32ui, set = 1, binding = 4) uniform restrict writeonly uimage2D dest_packed4;
layout(r32ui, set = 1, binding = 5) uniform restrict writeonly uimage2D dest_packed5;
layout(r32ui, set = 1, binding = 6) uniform restrict writeonly uimage2D dest_packed6;
layout(r32ui, set = 1, binding = 7) uniform restrict writeonly uimage2D dest_packed7;

float cortao_loadDepth(ivec2 p_pixel) {
	return texelFetch(source_depth, p_pixel, 0).r;
}

vec3 cortao_loadNormal(ivec2 p_pixel) {
	return normalize(imageLoad(source_normal, p_pixel).xyz * 2.0 - 1.0);
}

void cortao_writePackedData(ivec2 p_pixel, int p_mip, uint p_data) {
	switch (p_mip) {
		case 0:
			imageStore(dest_packed0, p_pixel, uvec4(p_data));
			break;
		case 1:
			imageStore(dest_packed1, p_pixel, uvec4(p_data));
			break;
		case 2:
			imageStore(dest_packed2, p_pixel, uvec4(p_data));
			break;
		case 3:
			imageStore(dest_packed3, p_pixel, uvec4(p_data));
			break;
		case 4:
			imageStore(dest_packed4, p_pixel, uvec4(p_data));
			break;
		case 5:
			imageStore(dest_packed5, p_pixel, uvec4(p_data));
			break;
		case 6:
			imageStore(dest_packed6, p_pixel, uvec4(p_data));
			break;
		default:
			imageStore(dest_packed7, p_pixel, uvec4(p_data));
			break;
	}
}

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

void main() {
	cortao_prepass(gl_GlobalInvocationID.xy, params.cortao);
}
