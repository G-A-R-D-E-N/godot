#[compute]

#version 450

#VERSION_DEFINES

#extension GL_EXT_control_flow_attributes : enable

#define CORTAO_GLSL 1
#define CORTAO_PERSPECTIVE_PROJECTION 1
#define CORTAO_16_BIT 0
#define CORTAO_RAY_COUNT 16
#define CORTAO_OCCLUDER_LOOKUP_TABLE 1

#include "thirdparty/cortao/CORTAOMainPass.h"

layout(push_constant, std430) uniform Params {
	CORTAOMainPassParameters cortao;
	float final_power;
	uint apply_power;
	uint pad0;
	uint pad1;
}
params;

layout(set = 0, binding = 0) uniform usampler2D packed_data;
layout(rgba8, set = 0, binding = 1) uniform restrict readonly image2D source_normal;
layout(set = 0, binding = 2) uniform usampler3D occluder_table;

layout(r8, set = 1, binding = 0) uniform restrict writeonly image2D dest_ao;

uint cortao_samplePackedData(vec2 p_uv, float p_mip) {
	return textureLod(packed_data, p_uv, p_mip).r;
}

vec3 cortao_loadNormal(ivec2 p_pixel) {
	return normalize(imageLoad(source_normal, p_pixel).xyz * 2.0 - 1.0);
}

uint cortao_sampleOccluderLookupTable(vec3 p_uvw) {
	return textureLod(occluder_table, p_uvw, 0.0).r;
}

void store_ao(ivec2 p_pixel, float p_occlusion) {
	float ao = clamp(p_occlusion, 0.0, 1.0);
	if (params.apply_power != 0u) {
		ao = pow(ao, params.final_power);
	}
	imageStore(dest_ao, p_pixel, vec4(ao));
}

void cortao_writeResult(ivec2 p_pixel, float p_occlusion, vec3 p_bent_normal, mat3 p_tangent_space, uint p_ray_bits) {
	store_ao(p_pixel, p_occlusion);
}

uvec2 deinterleave(uint p_index) {
	uvec2 p = uvec2(p_index, p_index) >> uvec2(0, 1);
	p &= 0x5555u;
	p = (p ^ (p >> 1u)) & 0x3333u;
	p = (p ^ (p >> 2u)) & 0x0f0fu;
	p = (p ^ (p >> 4u)) & 0x00ffu;
	return p;
}

layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;

void main() {
	uvec2 pixel = gl_WorkGroupID.xy * gl_WorkGroupSize.xy + deinterleave(gl_LocalInvocationIndex);
	uvec2 resolution = uvec2(params.cortao.packedResolution & 0xFFFFu, params.cortao.packedResolution >> 16u);
	if (any(greaterThanEqual(pixel, resolution))) {
		return;
	}
	if (texelFetch(packed_data, ivec2(pixel), 0).r == 0u) {
		imageStore(dest_ao, ivec2(pixel), vec4(1.0));
		return;
	}
	cortao_mainPass(pixel, params.cortao);
}
