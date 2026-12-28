#[compute]

#version 450

#VERSION_DEFINES

#ifdef USE_SUBGROUPS
#extension GL_KHR_shader_subgroup_basic : enable
#extension GL_KHR_shader_subgroup_ballot : enable
#extension GL_KHR_shader_subgroup_arithmetic : enable
#endif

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

bool shadow_is_in_view(ShadowRound p_round, vec3 p_center, float p_radius) {
	float margin = p_radius * 1.05 + 0.1;
	for (int i = 0; i < 6; i++) {
		vec4 plane = p_round.frustum[i];
		if (dot(plane.xyz, p_center) + plane.w < -margin) {
			return false;
		}
	}
	return true;
}

bool shadow_lod_ok(vec3 p_delta, float p_r, float p_err, float p_pixel_scale, float p_err_px, float p_scale_over_err) {
	float d2 = dot(p_delta, p_delta);
	float min_d = p_r + 1e-4;
	if (!(d2 > min_d * min_d)) {
		return false;
	}
	if (p_err_px <= 0.0) {
		return (p_err * p_pixel_scale) <= p_err_px;
	}
	float req = p_r + p_err * p_scale_over_err;
	return req <= 0.0 || d2 >= req * req;
}

bool shadow_cluster_visible(ShadowRound p_round, VisbufPlacement p_placement, float p_scale, float p_tree_error, float p_scale_over_err, uint p_meshlet_index, out uint r_triangle_count) {
	float err_limit = max(p_round.shadow_error, p_tree_error);
	float parent_err = meshlets.items[p_meshlet_index].parent_error * p_scale;
	if (parent_err <= err_limit) {
		r_triangle_count = 0u;
		return false;
	}
	float lod_err = meshlets.items[p_meshlet_index].lod_error * p_scale;
	if (lod_err > err_limit) {
		if (lod_err >= 5e29) {
			r_triangle_count = 0u;
			return false;
		}
		vec4 lod_bounds = meshlets.items[p_meshlet_index].lod_bounds;
		if (!shadow_lod_ok(vgeo_place(p_placement, lod_bounds.xyz) - p_round.main_camera.xyz, lod_bounds.w * p_scale, lod_err, p_round.pixel_scale, p_round.picture_error_px, p_scale_over_err)) {
			r_triangle_count = 0u;
			return false;
		}
	}
	if (parent_err < 5e29) {
		vec4 parent_bounds = meshlets.items[p_meshlet_index].parent_lod_bounds;
		if (shadow_lod_ok(vgeo_place(p_placement, parent_bounds.xyz) - p_round.main_camera.xyz, parent_bounds.w * p_scale, parent_err, p_round.pixel_scale, p_round.picture_error_px, p_scale_over_err)) {
			r_triangle_count = 0u;
			return false;
		}
	}
#ifdef VGEO_COMPACT_GEOMETRY
	uint m_counts = meshlets.items[p_meshlet_index].counts;
	uint m_base_z = meshlets.items[p_meshlet_index].base_z_cone_sine;
	vec4 bound_sphere = vgeo_load_bound_sphere(meshlets.items, p_meshlet_index, m_counts, m_base_z);
	r_triangle_count = (m_counts >> 7u) & 127u;
#else
	vec4 bound_sphere = meshlets.items[p_meshlet_index].bound_sphere;
	r_triangle_count = meshlets.items[p_meshlet_index].triangle_count;
#endif
	return shadow_is_in_view(p_round, vgeo_place(p_placement, bound_sphere.xyz), bound_sphere.w * p_scale);
}

#ifdef STEP_PIECES
shared VisbufClusterRef s_piece_cref;
shared VisbufPlacement s_piece_placement;
shared float s_piece_scale;
shared float s_piece_tree_error;

void main() {
	uint index = gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	if (index >= counters.items[params.round_index].pieces) {
		return;
	}
	ShadowRound round = rounds.items[params.round_index];
	bool collect_stats = (round.flags & VGEO_SHADOW_COLLECT_STATS) != 0u;
	if (gl_LocalInvocationIndex == 0u) {
		VisbufClusterRef pcref = pieces.items[round.first_piece + index];
		s_piece_cref = pcref;
		VisbufPlacement ppl = placements.items[pcref.placement_index];
		s_piece_placement = ppl;
		float psc = vgeo_get_scale(ppl);
		s_piece_scale = psc;
		s_piece_tree_error = batches.items[pcref.batch_index].tree_error * psc;
	}
	memoryBarrierShared();
	barrier();

	VisbufClusterRef cref = s_piece_cref;
	uint count = cref.draw_flags >> 24u;
	cref.draw_flags &= 0xFFFFFFu;
	bool lane_active = gl_LocalInvocationID.x < count;
	VisbufPlacement placement = s_piece_placement;
	float scale = s_piece_scale;
	float tree_error = s_piece_tree_error;
	bool is_cut_out = (cref.draw_flags & VGEO_DRAW_ALPHA_CLIP) != 0u;
	uint tri_mul = (cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) != 0u ? 6u : 3u;

	bool emit = false;
	uint tri_count = 0u;
	if (lane_active) {
		float scale_over_err = round.picture_error_px > 0.0 ? (round.pixel_scale / round.picture_error_px) : 0.0;
		cref.meshlet_index += gl_LocalInvocationID.x;
		emit = shadow_cluster_visible(round, placement, scale, tree_error, scale_over_err, cref.meshlet_index, tri_count);
	}

#ifdef USE_SUBGROUPS
	uvec4 emit_ballot = subgroupBallot(emit);
	uint emit_total = subgroupBallotBitCount(emit_ballot);
	uint emit_off = subgroupBallotExclusiveBitCount(emit_ballot);
	uint base_cluster = 0u;
	uint base_draw = 0u;
	if (emit_total > 0u) {
		if (subgroupElect()) {
			base_cluster = round.first_cluster + atomicAdd(counters.items[params.round_index].clusters, emit_total);
			if (is_cut_out) {
				base_draw = round.first_cut_out + atomicAdd(counters.items[params.round_index].cut_out_draws, emit_total);
			} else {
				base_draw = round.first_cluster + atomicAdd(counters.items[params.round_index].opaque_draws, emit_total);
			}
		}
		base_cluster = subgroupBroadcastFirst(base_cluster);
		base_draw = subgroupBroadcastFirst(base_draw);
	}
	if (emit) {
		uint slot = base_cluster + emit_off;
		clusters.items[slot] = cref;
		HwIndirectDrawCmd draw_cmd;
		draw_cmd.vertex_count = tri_count * tri_mul;
		draw_cmd.instance_count = 1u;
		draw_cmd.first_vertex = 0u;
		draw_cmd.first_instance = slot;
		draws.items[base_draw + emit_off] = draw_cmd;
	}
	if (collect_stats) {
		uint tested_total = subgroupBallotBitCount(subgroupBallot(lane_active));
		uint tris_total = subgroupAdd(emit ? tri_count : 0u);
		if (subgroupElect()) {
			if (tested_total > 0u) {
				atomicAdd(stats.tested, tested_total);
			}
			if (emit_total > 0u) {
				atomicAdd(stats.drawn, emit_total);
				atomicAdd(stats.triangles, tris_total);
			}
		}
	}
#else
	if (!lane_active) {
		return;
	}
	if (collect_stats) {
		atomicAdd(stats.tested, 1u);
	}
	if (!emit) {
		return;
	}
	uint slot = round.first_cluster + atomicAdd(counters.items[params.round_index].clusters, 1u);
	clusters.items[slot] = cref;
	HwIndirectDrawCmd draw_cmd;
	draw_cmd.vertex_count = tri_count * tri_mul;
	draw_cmd.instance_count = 1u;
	draw_cmd.first_vertex = 0u;
	draw_cmd.first_instance = slot;
	if (is_cut_out) {
		draws.items[round.first_cut_out + atomicAdd(counters.items[params.round_index].cut_out_draws, 1u)] = draw_cmd;
	} else {
		draws.items[round.first_cluster + atomicAdd(counters.items[params.round_index].opaque_draws, 1u)] = draw_cmd;
	}
	if (collect_stats) {
		atomicAdd(stats.drawn, 1u);
		atomicAdd(stats.triangles, tri_count);
	}
#endif
}
#else
void shadow_emit_cluster(ShadowRound p_round, VisbufClusterRef p_cref, uint p_tri_count, bool p_collect_stats) {
	uint slot = p_round.first_cluster + atomicAdd(counters.items[params.round_index].clusters, 1u);
	clusters.items[slot] = p_cref;
	HwIndirectDrawCmd draw_cmd;
	draw_cmd.vertex_count = p_tri_count * ((p_cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) != 0u ? 6u : 3u);
	draw_cmd.instance_count = 1u;
	draw_cmd.first_vertex = 0u;
	draw_cmd.first_instance = slot;
	if ((p_cref.draw_flags & VGEO_DRAW_ALPHA_CLIP) != 0u) {
		draws.items[p_round.first_cut_out + atomicAdd(counters.items[params.round_index].cut_out_draws, 1u)] = draw_cmd;
	} else {
		draws.items[p_round.first_cluster + atomicAdd(counters.items[params.round_index].opaque_draws, 1u)] = draw_cmd;
	}
	if (p_collect_stats) {
		atomicAdd(stats.drawn, 1u);
		atomicAdd(stats.triangles, p_tri_count);
	}
}

uint shadow_count_near_enough(VisbufSurfaceBatch p_batch, float p_min_parent_error) {
	uint low = 0u;
	uint high = p_batch.meshlet_count;
	while (low < high) {
		uint middle = (low + high) >> 1u;
		if (meshlets.items[p_batch.meshlet_offset + middle].parent_error < p_min_parent_error) {
			high = middle;
		} else {
			low = middle + 1u;
		}
	}
	return low;
}

void main() {
	ShadowRound round = rounds.items[params.round_index];
	uint batch_index = gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	if (batch_index >= round.batch_count) {
		return;
	}
	bool collect_stats = (round.flags & VGEO_SHADOW_COLLECT_STATS) != 0u;
	batch_index += round.first_batch;
	VisbufSurfaceBatch batch = batches.items[batch_index];
	bool lane_active = gl_LocalInvocationID.x < batch.placement_count;
	uint piece_count = 0u;
	uint cluster_count = 0u;
	VisbufClusterRef cref = VisbufClusterRef(0u, 0u, 0u, 0u, 0u);
#ifdef USE_SUBGROUPS
	uint emit_mask = 0u;
	uint emit_count = 0u;
	uint emit_tris = 0u;
	uint tested_count = 0u;
	uint packed_tris0 = 0u;
	uint packed_tris1 = 0u;
#endif
	if (lane_active) {
		uint placement_index = batch.placement_offset + gl_LocalInvocationID.x;
		VisbufPlacement placement = placements.items[placement_index];
		float raw_scale = vgeo_get_scale(placement);
		float scale = max(raw_scale, 1e-6);
		vec4 sphere = meshlets.items[batch.meshlet_offset].surface_sphere;
		vec3 center = vgeo_place(placement, sphere.xyz);
		float radius = sphere.w * scale;
		if (shadow_is_in_view(round, center, radius)) {
			float nearest = max(length(center - round.main_camera.xyz) - radius, 0.0);
			float picture_error = round.picture_error_px * nearest / round.pixel_scale;
			float min_parent_error = max(picture_error, round.shadow_error) * 0.999 / scale;
			cluster_count = min_parent_error > 0.0 ? shadow_count_near_enough(batch, min_parent_error) : batch.meshlet_count;
			cref = VisbufClusterRef(batch.meshlet_offset, placement_index, batch.draw_flags, batch.material_id, batch_index);
			if (cluster_count <= INLINE_CLUSTERS) {
				float tree_error = batch.tree_error * raw_scale;
				float scale_over_err = round.picture_error_px > 0.0 ? (round.pixel_scale / round.picture_error_px) : 0.0;
#ifdef USE_SUBGROUPS
				tested_count = cluster_count;
				for (uint i = 0u; i < cluster_count; i++) {
					uint tri_count = 0u;
					if (shadow_cluster_visible(round, placement, raw_scale, tree_error, scale_over_err, batch.meshlet_offset + i, tri_count)) {
						emit_mask |= 1u << i;
						emit_count++;
						emit_tris += tri_count;
						if (i < 4u) {
							packed_tris0 |= (tri_count & 0xFFu) << (i * 8u);
						} else {
							packed_tris1 |= (tri_count & 0xFFu) << ((i - 4u) * 8u);
						}
					}
				}
#else
				if (collect_stats && cluster_count > 0u) {
					atomicAdd(stats.tested, cluster_count);
				}
				for (uint i = 0u; i < cluster_count; i++) {
					cref.meshlet_index = batch.meshlet_offset + i;
					uint tri_count = 0u;
					if (shadow_cluster_visible(round, placement, raw_scale, tree_error, scale_over_err, cref.meshlet_index, tri_count)) {
						shadow_emit_cluster(round, cref, tri_count, collect_stats);
					}
				}
#endif
			} else {
				piece_count = (cluster_count + 63u) >> 6u;
			}
		}
	}

#ifdef USE_SUBGROUPS
	uint total_emit = subgroupAdd(emit_count);
	uint emit_off = subgroupExclusiveAdd(emit_count);
	uint base_cluster = 0u;
	uint base_draw = 0u;
	bool is_cut_out = (batch.draw_flags & VGEO_DRAW_ALPHA_CLIP) != 0u;
	if (total_emit > 0u) {
		if (subgroupElect()) {
			base_cluster = round.first_cluster + atomicAdd(counters.items[params.round_index].clusters, total_emit);
			if (is_cut_out) {
				base_draw = round.first_cut_out + atomicAdd(counters.items[params.round_index].cut_out_draws, total_emit);
			} else {
				base_draw = round.first_cluster + atomicAdd(counters.items[params.round_index].opaque_draws, total_emit);
			}
		}
		base_cluster = subgroupBroadcastFirst(base_cluster);
		base_draw = subgroupBroadcastFirst(base_draw);
	}
	if (emit_mask != 0u) {
		uint tri_mul = (batch.draw_flags & VGEO_DRAW_DOUBLE_SIDED) != 0u ? 6u : 3u;
		uint out_idx = 0u;
		while (emit_mask != 0u) {
			uint i = uint(findLSB(emit_mask));
			emit_mask &= emit_mask - 1u;
			uint tc = (i < 4u) ? ((packed_tris0 >> (i * 8u)) & 0xFFu) : ((packed_tris1 >> ((i - 4u) * 8u)) & 0xFFu);
			uint slot = base_cluster + emit_off + out_idx;
			cref.meshlet_index = batch.meshlet_offset + i;
			clusters.items[slot] = cref;
			HwIndirectDrawCmd draw_cmd;
			draw_cmd.vertex_count = tc * tri_mul;
			draw_cmd.instance_count = 1u;
			draw_cmd.first_vertex = 0u;
			draw_cmd.first_instance = slot;
			draws.items[base_draw + emit_off + out_idx] = draw_cmd;
			out_idx++;
		}
	}
	if (collect_stats) {
		uint objs = subgroupBallotBitCount(subgroupBallot(lane_active));
		uint tested_total = subgroupAdd(tested_count);
		uint tris_total = subgroupAdd(emit_tris);
		if (subgroupElect()) {
			if (objs > 0u) {
				atomicAdd(stats.objects, objs);
			}
			if (tested_total > 0u) {
				atomicAdd(stats.tested, tested_total);
			}
			if (total_emit > 0u) {
				atomicAdd(stats.drawn, total_emit);
				atomicAdd(stats.triangles, tris_total);
			}
		}
	}
	uint total_pieces = subgroupAdd(piece_count);
	uint piece_off = subgroupExclusiveAdd(piece_count);
	uint base_first = 0u;
	if (total_pieces > 0u) {
		if (subgroupElect()) {
			base_first = atomicAdd(counters.items[params.round_index].pieces, total_pieces);
			uint rows = ((base_first + total_pieces + 63u) >> 6u) - ((base_first + 63u) >> 6u);
			if (rows > 0u) {
				atomicAdd(pieces_dispatch.items[params.round_index].y, rows);
			}
		}
		base_first = subgroupBroadcastFirst(base_first);
	}
	if (piece_count > 0u) {
		uint first = base_first + piece_off;
		for (uint i = 0u; i < piece_count; i++) {
			cref.meshlet_index = batch.meshlet_offset + (i << 6u);
			cref.draw_flags = batch.draw_flags | (min(cluster_count - (i << 6u), 64u) << 24u);
			pieces.items[round.first_piece + first + i] = cref;
		}
	}
#else
	if (!lane_active) {
		return;
	}
	if (collect_stats) {
		atomicAdd(stats.objects, 1u);
	}
	if (piece_count > 0u) {
		uint first = atomicAdd(counters.items[params.round_index].pieces, piece_count);
		for (uint i = 0u; i < piece_count; i++) {
			cref.meshlet_index = batch.meshlet_offset + (i << 6u);
			cref.draw_flags = batch.draw_flags | (min(cluster_count - (i << 6u), 64u) << 24u);
			pieces.items[round.first_piece + first + i] = cref;
		}
		uint rows = ((first + piece_count + 63u) >> 6u) - ((first + 63u) >> 6u);
		if (rows > 0u) {
			atomicAdd(pieces_dispatch.items[params.round_index].y, rows);
		}
	}
#endif
}
#endif
