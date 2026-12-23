#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 9, local_size_y = 9, local_size_z = 9) in;

#include "media_bricks_inc.glsl"
#include "medium_contract_inc.glsl"

layout(set = 0, binding = 0, std430) restrict readonly buffer Instances {
	MediaInstance data[];
}
instances;

layout(set = 0, binding = 1, std430) restrict readonly buffer Pages {
	uint data[];
}
pages;

layout(set = 0, binding = 2, std430) restrict readonly buffer Accum {
	uint data[];
}
accum;

layout(set = 0, binding = 3, std430) restrict readonly buffer Jobs {
	uvec2 data[];
}
jobs;

layout(set = 0, binding = 4, std430) restrict writeonly buffer Occupancy {
	uvec2 data[];
}
occupancy;

layout(rg16f, set = 0, binding = 5) uniform restrict writeonly image3D atlas;

layout(push_constant, std430) uniform Params {
	uvec4 atlas_bricks;
}
params;

shared uint group_max;
shared uint group_quarters;
shared uint s_index;
shared uint s_slot;
shared uvec3 s_brick;
shared uvec3 s_slot_base;

float shape_falloff(uint p_index, uvec3 p_lattice) {
	vec3 p = vec3(p_lattice) * instances.data[p_index].origin_voxel.w;
	vec3 size = instances.data[p_index].size_step.xyz;
	float edge = instances.data[p_index].shape.y;
	float falloff;
	if (instances.data[p_index].info.x == MEDIA_SOURCE_ELLIPSOID) {
		vec3 half_size = size * 0.5;
		vec3 d = (p - half_size) / max(half_size, vec3(1.0e-4));
		float r2 = dot(d, d);
		if (r2 >= 1.0) {
			return 0.0;
		}
		if (edge <= 0.0) {
			return 1.0;
		}
		float e = clamp(edge / max(min(half_size.x, min(half_size.y, half_size.z)), 1.0e-4), 0.0, 1.0);
		falloff = e > 0.0 ? (1.0 - smoothstep(1.0 - e, 1.0, sqrt(r2))) : 1.0;
	} else {
		vec3 inside = min(p, size - p);
		float dist = min(inside.x, min(inside.y, inside.z));
		falloff = edge > 0.0 ? smoothstep(0.0, edge, dist) : (dist >= 0.0 ? 1.0 : 0.0);
	}
	return falloff;
}

float shape_noise(uint p_index, uvec3 p_lattice) {
	float amount = instances.data[p_index].shape.w;
	if (amount <= 0.0) {
		return 1.0;
	}
	vec3 p = vec3(p_lattice) * instances.data[p_index].origin_voxel.w;
	vec3 q = (p + instances.data[p_index].noise_offset.xyz) * instances.data[p_index].shape.z;
	q.y /= uintBitsToFloat(instances.data[p_index].info.w);
	float half_width = 0.2 / uintBitsToFloat(instances.data[p_index].info.z);
	return mix(1.0, smoothstep(0.5 - half_width, 0.5 + half_width, media_fbm(q)), amount);
}

void main() {
	uint job_index = gl_WorkGroupID.y * 65535u + gl_WorkGroupID.x;
	if (job_index >= params.atlas_bricks.w) {
		return;
	}
	if (gl_LocalInvocationIndex == 0u) {
		group_max = 0u;
		group_quarters = 0u;
		uvec2 job = jobs.data[job_index];
		s_index = job.x;
		uvec4 bricks = instances.data[job.x].bricks;
		s_brick = media_unlinear(job.y, bricks.xyz);
		uint slot = pages.data[bricks.w + job.y];
		s_slot = slot;
		s_slot_base = slot != MEDIA_EMPTY_SLOT ? media_slot_coord(slot, params.atlas_bricks.xyz) * MEDIA_BRICK_SAMPLES : uvec3(0u);
	}
	memoryBarrierShared();
	barrier();

	uint index = s_index;
	uvec3 lattice_dims = instances.data[index].lattice.xyz;
	uvec3 brick = s_brick;
	uint slot = s_slot;
	uvec3 l = gl_LocalInvocationID;
	uvec3 g = min(brick * MEDIA_BRICK_CELLS + l, lattice_dims - 1u);

	float density;
	float heat;
	uint accum_offset = instances.data[index].lattice.w;
	if (instances.data[index].info.x == MEDIA_SOURCE_SPLAT) {
		uint point = media_linear(g, lattice_dims);
		uint heat_offset = instances.data[index].info.y;
		density = accum_offset == MEDIA_NO_ACCUM ? 0.0 : float(accum.data[accum_offset + point]) * (1.0 / MEDIA_SPLAT_SCALE);
		heat = heat_offset == MEDIA_NO_ACCUM ? 0.0 : float(accum.data[heat_offset + point]) * (1.0 / MEDIA_SPLAT_SCALE);
	} else {
		density = shape_falloff(index, g);
		heat = density * instances.data[index].noise_offset.w;
	}
	if (density > 0.0) {
		float noise = shape_noise(index, g);
		density *= noise;
		heat *= noise;
	}
	float scale = instances.data[index].shape.x;
	density = max(density * scale, 0.0);
	heat = max(heat * scale, 0.0);

	if (slot != MEDIA_EMPTY_SLOT) {
		imageStore(atlas, ivec3(s_slot_base + l), vec4(density, heat, 0.0, 0.0));
	}

	if (density > 0.0) {
		atomicMax(group_max, floatBitsToUint(density));
		uint xm = (l.x <= 4u ? 1u : 0u) | (l.x >= 4u ? 2u : 0u);
		uint xym = (l.y <= 4u ? xm : 0u) | (l.y >= 4u ? (xm << 2u) : 0u);
		uint bits = (l.z <= 4u ? xym : 0u) | (l.z >= 4u ? (xym << 4u) : 0u);
		atomicOr(group_quarters, bits);
	}
	barrier();

	if (gl_LocalInvocationIndex == 0u && slot != MEDIA_EMPTY_SLOT) {
		occupancy.data[slot] = uvec2(group_max > 0u ? group_quarters : 0u, group_max);
	}
}
