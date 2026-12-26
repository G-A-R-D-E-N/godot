#[compute]

#version 450

#VERSION_DEFINES

#include "vgeo_visbuf_inc.glsl"

#include "vgeo_shadow_inc.glsl"

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) writeonly buffer ClustersBuffer {
	VisbufClusterRef items[];
} clusters;

layout(set = 0, binding = 1, std430) readonly buffer MeshletDescBuffer {
	StoredMeshlet items[];
} meshlets;

layout(set = 0, binding = 2, std430) readonly buffer PlacementsBuffer {
	VisbufPlacement items[];
} placements;

layout(set = 0, binding = 3, std430) readonly buffer BatchesBuffer {
	VisbufSurfaceBatch items[];
} batches;

layout(set = 0, binding = 4, std430) writeonly buffer DrawsBuffer {
	HwIndirectDrawCmd items[];
} draws;

struct RoundCounters {
	uint opaque_draws;
	uint cut_out_draws;
	uint clusters;
	uint pieces;
};

layout(set = 0, binding = 5, std430) buffer CountersBuffer {
	RoundCounters items[];
} counters;

#ifdef STEP_OBJECTS
layout(set = 0, binding = 6, std430) buffer PiecesDispatchBuffer {
	uvec4 items[];
} pieces_dispatch;
#endif

layout(set = 0, binding = 7, std430) buffer PiecesBuffer {
	VisbufClusterRef items[];
} pieces;

layout(set = 0, binding = 8, std430) readonly buffer RoundsBuffer {
	ShadowRound items[];
} rounds;

layout(set = 0, binding = 9, std430) buffer StatsBuffer {
	uint objects;
	uint tested;
	uint drawn;
	uint triangles;
} stats;

layout(push_constant, std430) uniform Params {
	uint round_index;
	uint pad0;
	uint pad1;
	uint pad2;
} params;

#define INLINE_CLUSTERS 6u

bool shadow_collects_stats() {
	return (rounds.items[params.round_index].flags & VGEO_SHADOW_COLLECT_STATS) != 0u;
}

bool shadow_is_in_view(vec3 p_center, float p_radius) {
	float margin = p_radius * 1.05 + 0.1;
	for (int i = 0; i < 6; i++) {
		vec4 plane = rounds.items[params.round_index].frustum[i];
		if (dot(plane.xyz, p_center) + plane.w < -margin) {
			return false;
		}
	}
	return true;
}

bool shadow_is_fine_enough(vec3 p_center, float p_radius, float p_error, float p_tree_error) {
	if (p_error <= max(rounds.items[params.round_index].shadow_error, p_tree_error)) {
		return true;
	}
	if (p_error >= 5e29) {
		return false;
	}
	float dist = length(p_center - rounds.items[params.round_index].main_camera.xyz) - p_radius;
	return dist > 1e-4 && (p_error * rounds.items[params.round_index].pixel_scale) / dist <= rounds.items[params.round_index].picture_error_px;
}

void shadow_test_cluster(VisbufClusterRef p_cref) {
	if (shadow_collects_stats()) {
		atomicAdd(stats.tested, 1u);
	}
	MeshletDesc meshlet = vgeo_load_meshlet(meshlets.items[p_cref.meshlet_index]);
	VisbufPlacement placement = placements.items[p_cref.placement_index];
	float scale = vgeo_get_scale(placement);
	float tree_error = batches.items[p_cref.batch_index].tree_error * scale;
	if (!shadow_is_fine_enough(vgeo_place(placement, meshlet.lod_bounds.xyz), meshlet.lod_bounds.w * scale, meshlet.lod_error * scale, tree_error) ||
			shadow_is_fine_enough(vgeo_place(placement, meshlet.parent_lod_bounds.xyz), meshlet.parent_lod_bounds.w * scale, meshlet.parent_error * scale, tree_error)) {
		return;
	}
	if (!shadow_is_in_view(vgeo_place(placement, meshlet.bound_sphere.xyz), meshlet.bound_sphere.w * scale)) {
		return;
	}

	uint first = rounds.items[params.round_index].first_cluster;
	uint slot = first + atomicAdd(counters.items[params.round_index].clusters, 1u);
	clusters.items[slot] = p_cref;
	HwIndirectDrawCmd draw_cmd;
	draw_cmd.vertex_count = meshlet.triangle_count * ((p_cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) != 0u ? 6u : 3u);
	draw_cmd.instance_count = 1u;
	draw_cmd.first_vertex = 0u;
	draw_cmd.first_instance = slot;
	if ((p_cref.draw_flags & VGEO_DRAW_ALPHA_CLIP) != 0u) {
		draws.items[rounds.items[params.round_index].first_cut_out + atomicAdd(counters.items[params.round_index].cut_out_draws, 1u)] = draw_cmd;
	} else {
		draws.items[first + atomicAdd(counters.items[params.round_index].opaque_draws, 1u)] = draw_cmd;
	}
	if (shadow_collects_stats()) {
		atomicAdd(stats.drawn, 1u);
		atomicAdd(stats.triangles, meshlet.triangle_count);
	}
}

#ifdef STEP_PIECES
void main() {
	uint index = gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	if (index >= counters.items[params.round_index].pieces) {
		return;
	}
	VisbufClusterRef cref = pieces.items[rounds.items[params.round_index].first_piece + index];
	uint count = cref.draw_flags >> 24u;
	if (gl_LocalInvocationID.x >= count) {
		return;
	}
	cref.draw_flags &= 0xFFFFFFu;
	cref.meshlet_index += gl_LocalInvocationID.x;
	shadow_test_cluster(cref);
}
#else
uint shadow_count_near_enough(VisbufSurfaceBatch p_batch, float p_min_parent_error) {
	uint low = 0u;
	uint high = p_batch.meshlet_count;
	while (low < high) {
		uint middle = (low + high) / 2u;
		if (meshlets.items[p_batch.meshlet_offset + middle].parent_error < p_min_parent_error) {
			high = middle;
		} else {
			low = middle + 1u;
		}
	}
	return low;
}

void main() {
	uint batch_index = gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	if (batch_index >= rounds.items[params.round_index].batch_count) {
		return;
	}
	batch_index += rounds.items[params.round_index].first_batch;
	VisbufSurfaceBatch batch = batches.items[batch_index];
	if (gl_LocalInvocationID.x >= batch.placement_count) {
		return;
	}
	if (shadow_collects_stats()) {
		atomicAdd(stats.objects, 1u);
	}
	uint placement_index = batch.placement_offset + gl_LocalInvocationID.x;
	VisbufPlacement placement = placements.items[placement_index];
	float scale = max(vgeo_get_scale(placement), 1e-6);
	vec4 sphere = meshlets.items[batch.meshlet_offset].surface_sphere;
	vec3 center = vgeo_place(placement, sphere.xyz);
	float radius = sphere.w * scale;
	if (!shadow_is_in_view(center, radius)) {
		return;
	}

	float nearest = max(length(center - rounds.items[params.round_index].main_camera.xyz) - radius, 0.0);
	float picture_error = rounds.items[params.round_index].picture_error_px * nearest / rounds.items[params.round_index].pixel_scale;
	float min_parent_error = max(picture_error, rounds.items[params.round_index].shadow_error) * 0.999 / scale;
	uint cluster_count = min_parent_error > 0.0 ? shadow_count_near_enough(batch, min_parent_error) : batch.meshlet_count;
	VisbufClusterRef cref = VisbufClusterRef(batch.meshlet_offset, placement_index, batch.draw_flags, batch.material_id, batch_index);
	if (cluster_count <= INLINE_CLUSTERS) {
		for (uint i = 0u; i < cluster_count; i++) {
			cref.meshlet_index = batch.meshlet_offset + i;
			shadow_test_cluster(cref);
		}
		return;
	}
	uint piece_count = (cluster_count + 63u) / 64u;
	uint first = atomicAdd(counters.items[params.round_index].pieces, piece_count);
	for (uint i = 0u; i < piece_count; i++) {
		cref.meshlet_index = batch.meshlet_offset + i * 64u;
		cref.draw_flags = batch.draw_flags | (min(cluster_count - i * 64u, 64u) << 24u);
		pieces.items[rounds.items[params.round_index].first_piece + first + i] = cref;
	}
	uint rows = (first + piece_count + 63u) / 64u - (first + 63u) / 64u;
	if (rows > 0u) {
		atomicAdd(pieces_dispatch.items[params.round_index].y, rows);
	}
}
#endif
