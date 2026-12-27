#[compute]

#version 450

#VERSION_DEFINES

#include "vgeo_visbuf_inc.glsl"

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) readonly buffer CountersBuffer {
	uint draws[4];
	uint slots;
} counters;

#if defined(STEP_PREPARE) || defined(STEP_OFFSETS)
layout(set = 0, binding = 1, std430) buffer BinDispatchBuffer {
	uint x;
	uint y;
	uint z;
	uint total;
} bin_dispatch;
#endif

layout(set = 0, binding = 2, std430) buffer BinDrawsBuffer {
	HwIndirectDrawCmd items[];
} bin_draws;

#if defined(STEP_COUNT) || defined(STEP_SORT)
layout(set = 0, binding = 3, std430) readonly buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 4, std430) readonly buffer MeshletDescBuffer {
	StoredMeshlet meshlets[];
} meshlet_descs;

layout(set = 0, binding = 5, std430) readonly buffer SurfaceBatchesBuffer {
	VisbufSurfaceBatch items[];
} batches;
#endif

#ifdef STEP_SORT
layout(set = 0, binding = 6, std430) writeonly buffer SortedClustersBuffer {
	VisbufSortedCluster items[];
} sorted_clusters;

layout(set = 0, binding = 7, std430) readonly buffer MaterialTableBuffer {
	VisbufMaterialDesc materials[];
} material_table;
#endif

layout(push_constant, std430) uniform Params {
	uint max_clusters;
	uint draw_count;
	uint pad0;
	uint pad1;
} params;

#ifdef STEP_PREPARE
void main() {
	if (gl_GlobalInvocationID.x == 0u) {
		bin_dispatch.x = (min(counters.slots, params.max_clusters) + 63u) >> 6u;
		bin_dispatch.y = 1u;
		bin_dispatch.z = 1u;
		bin_dispatch.total = 0u;
	}
}
#endif

#ifdef STEP_OFFSETS
void main() {
	uint index = gl_GlobalInvocationID.x;
	if (index < params.draw_count) {
		uint count = bin_draws.items[index].instance_count;
		bin_draws.items[index].first_instance = count > 0u ? atomicAdd(bin_dispatch.total, count) : 0u;
		bin_draws.items[index].instance_count = 0u;
	}
}
#endif

#if defined(STEP_COUNT) || defined(STEP_SORT)
void main() {
	uint slot = gl_GlobalInvocationID.x;
	if (slot >= min(counters.slots, params.max_clusters)) {
		return;
	}
	VisbufClusterRef cref = visible_clusters.clusters[slot];
	uint batch_bin = batches.items[cref.batch_index].bin;
	uint size_class = min((max(vgeo_get_triangle_count(meshlet_descs.meshlets[cref.meshlet_index]), 1u) - 1u) / VGEO_BIN_TRIANGLE_STEP, VGEO_BIN_SIZE_CLASSES - 1u);
	uint draw = batch_bin * VGEO_BIN_SIZE_CLASSES + size_class;
	if (draw >= params.draw_count) {
		return;
	}
	uint index = atomicAdd(bin_draws.items[draw].instance_count, 1u);
#ifdef STEP_SORT
	uint instance_row = batches.items[cref.batch_index].instance_row;
	uint depth_offset = (cref.draw_flags & VGEO_DRAW_DEPTH_OFFSET) != 0u && cref.material_id != 0xFFFFFFFFu ? material_table.materials[cref.material_id].flags >> 24u : 0u;
	sorted_clusters.items[bin_draws.items[draw].first_instance + index] = VisbufSortedCluster(cref.meshlet_index, cref.placement_index, instance_row, (cref.draw_flags & 0xFFFFFFu) | (depth_offset << 24u));
#endif
}
#endif
