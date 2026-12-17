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

float shape_falloff(uint p_index, uvec3 p_lattice) {
	vec3 p = vec3(p_lattice) * instances.data[p_index].origin_voxel.w;
	vec3 size = instances.data[p_index].size_step.xyz;
	float edge = instances.data[p_index].shape.y;
	float falloff;
	if (instances.data[p_index].info.x == MEDIA_SOURCE_ELLIPSOID) {
		vec3 half_size = size * 0.5;
		float r = length((p - half_size) / max(half_size, vec3(1.0e-4)));
		float e = clamp(edge / max(min(half_size.x, min(half_size.y, half_size.z)), 1.0e-4), 0.0, 1.0);
		falloff = e > 0.0 ? (1.0 - smoothstep(1.0 - e, 1.0, r)) : (r < 1.0 ? 1.0 : 0.0);
		if (r >= 1.0) {
			falloff = 0.0;
		}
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
	}
	barrier();

	uvec2 job = jobs.data[job_index];
	uint index = job.x;
	uvec3 bricks = instances.data[index].bricks.xyz;
	uvec3 lattice_dims = instances.data[index].lattice.xyz;
	uvec3 brick = media_unlinear(job.y, bricks);
	uint slot = pages.data[instances.data[index].bricks.w + job.y];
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
	density = max(density * instances.data[index].shape.x, 0.0);
	heat = max(heat * instances.data[index].shape.x, 0.0);

	if (slot != MEDIA_EMPTY_SLOT) {
		uvec3 base = media_slot_coord(slot, params.atlas_bricks.xyz) * MEDIA_BRICK_SAMPLES;
		imageStore(atlas, ivec3(base + l), vec4(density, heat, 0.0, 0.0));
	}

	if (density > 0.0) {
		atomicMax(group_max, floatBitsToUint(density));
		uvec3 lo = uvec3(lessThanEqual(l, uvec3(4u)));
		uvec3 hi = uvec3(greaterThanEqual(l, uvec3(4u)));
		uint bits = 0u;
		for (uint q = 0u; q < 8u; q++) {
			uvec3 side = uvec3(q & 1u, (q >> 1u) & 1u, (q >> 2u) & 1u);
			uvec3 ok = mix(lo, hi, bvec3(side));
			if (ok.x * ok.y * ok.z != 0u) {
				bits |= 1u << q;
			}
		}
		atomicOr(group_quarters, bits);
	}
	barrier();

	if (gl_LocalInvocationIndex == 0u && slot != MEDIA_EMPTY_SLOT) {
		occupancy.data[slot] = uvec2(group_max > 0u ? group_quarters : 0u, group_max);
	}
}
