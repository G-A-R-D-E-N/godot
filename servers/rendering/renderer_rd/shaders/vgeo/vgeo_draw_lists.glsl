#[compute]

#version 450

#VERSION_DEFINES

#include "vgeo_visbuf_inc.glsl"

#ifdef STEP_OFFSETS
layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;
#else
layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;
#endif

layout(set = 0, binding = 0, std430) buffer DrawListsBuffer {
	uvec4 ends;
	HwIndirectDrawCmd draws[2 * VGEO_DRAW_LISTS];
} draw_lists;

#ifdef STEP_OFFSETS
layout(set = 0, binding = 1, std430) readonly buffer CountersBuffer {
	uint draws[4];
	uint slots;
} counters;

layout(set = 0, binding = 2, std430) writeonly buffer SortDispatchBuffer {
	uvec4 groups;
} sort_dispatch;
#else
layout(set = 0, binding = 1, std430) readonly buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 2, std430) writeonly buffer DrawSlotsBuffer {
	uint items[];
} draw_slots;
#endif

layout(push_constant, std430) uniform Params {
	uint look;
	uint max_clusters;
	uint pad0;
	uint pad1;
} params;

void main() {
	uint first = params.look == 0u ? 0u : draw_lists.ends[0];
#ifdef STEP_OFFSETS
	uint end = min(counters.slots, params.max_clusters);
	draw_lists.ends[params.look] = end;
	sort_dispatch.groups = uvec4((end - first + 63u) >> 6u, 1u, 1u, 0u);
	uint list_base = params.look * VGEO_DRAW_LISTS;
	for (uint i = list_base; i < list_base + VGEO_DRAW_LISTS; i++) {
		draw_lists.draws[i].first_instance = first;
		first += draw_lists.draws[i].instance_count;
		draw_lists.draws[i].instance_count = 0u;
	}
#else
	uint slot = first + gl_GlobalInvocationID.x;
	if (slot >= draw_lists.ends[params.look]) {
		return;
	}
	uint list = visible_clusters.clusters[slot].draw_flags >> 24u;
	if (list < VGEO_DRAW_LISTS) {
		uint draw = params.look * VGEO_DRAW_LISTS + list;
		draw_slots.items[draw_lists.draws[draw].first_instance + atomicAdd(draw_lists.draws[draw].instance_count, 1u)] = slot;
	}
#endif
}
