#[compute]

#version 450

#VERSION_DEFINES

#ifdef USE_SUBGROUPS
#extension GL_KHR_shader_subgroup_ballot : require
#endif

#include "vgeo_visbuf_inc.glsl"

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

layout(set = 0, binding = 0, std430) writeonly buffer VisibleClustersBuffer {
	VisbufClusterRef clusters[];
} visible_clusters;

layout(set = 0, binding = 1, std430) readonly buffer MeshletDescBuffer {
	StoredMeshlet meshlets[];
} meshlet_descs;

layout(set = 0, binding = 2, std430) readonly buffer PlacementsBuffer {
	VisbufPlacement items[];
} placements;

#ifdef USE_SW_QUEUE
layout(set = 0, binding = 3, std430) buffer SwClusterQueueBuffer {
	uint count;
	uint cluster_slots[];
} sw_queue;
#else
layout(set = 0, binding = 3, std430) writeonly buffer SwClusterQueueBuffer {
	uint cluster_slots[];
} sw_queue;
#endif

layout(set = 0, binding = 4, std430) buffer SwDispatchIndirectBuffer {
	SwDispatchIndirectCmd cmd;
} sw_dispatch;

layout(set = 0, binding = 5, std430) buffer DrawListsBuffer {
	uvec4 ends;
	HwIndirectDrawCmd draws[2 * VGEO_DRAW_LISTS];
} draw_lists;

layout(set = 0, binding = 6, std430) buffer CountersBuffer {
	uint draws[4];
	uint slots;
	uint pieces[2];
	uint hidden_objects;
	uint hidden_clusters;
	uint stat_objects;
	uint stat_objects_out_of_view;
	uint stat_objects_hidden;
	uint stat_clusters;
	uint stat_out_of_view;
	uint stat_hidden;
	uint stat_drawn;
	uint stat_triangles;
	uint stat_refused;
	uint stat_without_piece;
	uint listed_objects;
#ifdef VGEO_HAS_CONES
	uint stat_faces_away;
#endif
} counters;

layout(set = 0, binding = 7) uniform sampler2D hiz_pyramid;

layout(set = 0, binding = 8, std140) uniform ClassifyViewUBO {
	mat4 view_proj;
	vec4 size_mips;
	vec4 frustum[6];
} hiz_ubo;

#ifdef USE_MESH_LISTS
layout(set = 0, binding = 10, std430) buffer MeshDispatchesBuffer {
	SwDispatchIndirectCmd items[8];
} mesh_dispatches;

layout(set = 0, binding = 17, std430) writeonly buffer DrawSlotsBuffer {
	uint items[];
} draw_slots;
#endif

#ifndef STEP_CLUSTERS
layout(set = 0, binding = 9, std430) readonly buffer SurfaceBatchesBuffer {
	VisbufSurfaceBatch items[];
} batches;
#endif

#if defined(STEP_OBJECTS) && defined(USE_PACKED_BATCHES)
layout(set = 0, binding = 18, std430) readonly buffer BatchOrderBuffer {
	uint items[];
} batch_order;
#endif

#ifdef STEP_OBJECTS
layout(set = 0, binding = 12, std430) buffer PiecesDispatchBuffer {
	uint x;
	uint y;
	uint z;
	uint pad0;
} pieces_dispatch;

layout(set = 0, binding = 15, std430) buffer HiddenObjectsBuffer {
	uvec2 items[];
} hidden_objects;

layout(set = 0, binding = 16, std430) buffer HiddenObjectsDispatchBuffer {
	uint x;
	uint y;
	uint z;
	uint pad0;
} hidden_objects_dispatch;
#endif

layout(set = 0, binding = 11, std430) buffer HiddenClustersBuffer {
	VisbufClusterRef items[];
} hidden_clusters;

#ifndef STEP_CLUSTERS
layout(set = 0, binding = 13, std430) buffer HiddenClustersDispatchBuffer {
	uint x;
	uint y;
	uint z;
	uint pad0;
} hidden_clusters_dispatch;

layout(set = 0, binding = 14, std430) buffer PiecesBuffer {
	VisbufClusterRef items[];
} pieces;
#endif

layout(push_constant, std430) uniform Params {
	mat4 view_proj;
	vec4 viewport_and_thresh;
	vec4 camera_pos;
	uint batch_count;
	uint max_pieces;
	uint max_clusters;
	uint flags;
	uint first_batch;
	uint copy_bits;
	float smallest_object_px;
	float strongest_pull;
} params;

#define FLAG_SW_RASTER 1u
#define FLAG_SPLIT_ALPHA 4u
#define FLAG_COLLECT_STATS 8u
#define FLAG_SECOND_LOOK 16u
#define FLAG_NEAR_FIRST 32u
#define FLAG_TEST_CONES 64u
#define FLAG_MESH_LISTS 128u
#define FLAG_EXACT_BOUNDS 256u
#define FLAG_FINER_HIDDEN_TEST 512u
#define FLAG_COUNT_TOGETHER 1024u
#define FLAG_HIDE_PULLED 2048u
#define FLAG_LISTED_COPIES 0x40000000u

#define SW_MAX_EXTENT_PX 120.0

#define INLINE_CLUSTERS 6u

#ifdef USE_SUBGROUPS
#define VGEO_TAKE_PLACE(m_counter, r_place) \
	if ((params.flags & FLAG_COUNT_TOGETHER) != 0u) { \
		uvec4 together = subgroupBallot(true); \
		uint first_place = 0u; \
		if (subgroupElect()) { \
			first_place = atomicAdd(m_counter, subgroupBallotBitCount(together)); \
		} \
		r_place = subgroupBroadcastFirst(first_place) + subgroupBallotExclusiveBitCount(together); \
	} else { \
		r_place = atomicAdd(m_counter, 1u); \
	}
#else
#define VGEO_TAKE_PLACE(m_counter, r_place) r_place = atomicAdd(m_counter, 1u);
#endif

bool vgeo_collects_stats() {
	return (params.flags & FLAG_COLLECT_STATS) != 0u;
}

uint vgeo_get_look() {
	return (params.flags & FLAG_SECOND_LOOK) != 0u ? 1u : 0u;
}

float vgeo_get_exact_radius(float p_radius) {
	return p_radius * 1.01 + 0.02;
}

bool vgeo_sphere_in_frustum(vec3 p_center, float p_radius, uint p_draw_flags) {
	float radius = (params.flags & FLAG_EXACT_BOUNDS) != 0u && (p_draw_flags & VGEO_DRAW_DEPTH_OFFSET) == 0u ? vgeo_get_exact_radius(p_radius) : p_radius * 1.25 + 1.0;
	for (int i = 0; i < 6; i++) {
		if (dot(hiz_ubo.frustum[i].xyz, p_center) + hiz_ubo.frustum[i].w < -radius) {
			return false;
		}
	}
	return true;
}

float vgeo_project_lod_error(vec3 p_world_center, float p_world_radius, float p_world_error, vec3 p_cam_pos, float p_proj_scale_y) {
	if (p_world_error <= 0.0) {
		return 0.0;
	}
	if (p_world_error >= 5e29) {
		return 1e30;
	}
	float dist = length(p_world_center - p_cam_pos) - p_world_radius;
	if (dist <= 1e-4) {
		return 1e30;
	}
	return (p_world_error * p_proj_scale_y) / dist;
}

vec3 vgeo_get_row(mat4 p_matrix, int p_row) {
	return vec3(p_matrix[0][p_row], p_matrix[1][p_row], p_matrix[2][p_row]);
}

vec2 vgeo_get_sphere_range(vec3 p_row, vec3 p_row_w, float p_place, float p_place_w, float p_radius) {
	float radius_squared = p_radius * p_radius;
	vec3 side = p_row * p_place_w - p_row_w * p_place;
	vec3 turn = cross(p_row, p_row_w);
	float middle = p_place * p_place_w - radius_squared * dot(p_row, p_row_w);
	float reach = p_radius * sqrt(max(dot(side, side) - radius_squared * dot(turn, turn), 0.0));
	float reach_w = p_radius * length(p_row_w);
	return vec2(middle - reach, middle + reach) / ((p_place_w - reach_w) * (p_place_w + reach_w));
}

bool vgeo_is_hidden(vec3 p_world_center, float p_world_radius) {
	if (hiz_ubo.size_mips.z < 0.5) {
		return false;
	}
	vec2 uv_min = vec2(1e9);
	vec2 uv_max = vec2(-1e9);
	float nearest_z = 0.0;
	vec4 center = hiz_ubo.view_proj * vec4(p_world_center, 1.0);
	if ((params.flags & FLAG_EXACT_BOUNDS) != 0u) {
		float radius = vgeo_get_exact_radius(p_world_radius);
		vec3 row_w = vgeo_get_row(hiz_ubo.view_proj, 3);
		if (center.w - radius * length(row_w) <= 1e-4) {
			return false;
		}
		vec2 range_x = vgeo_get_sphere_range(vgeo_get_row(hiz_ubo.view_proj, 0), row_w, center.x, center.w, radius);
		vec2 range_y = vgeo_get_sphere_range(vgeo_get_row(hiz_ubo.view_proj, 1), row_w, center.y, center.w, radius);
		vec2 range_z = vgeo_get_sphere_range(vgeo_get_row(hiz_ubo.view_proj, 2), row_w, center.z, center.w, radius);
		uv_min = vec2(range_x.x, range_y.x) * 0.5 + 0.5;
		uv_max = vec2(range_x.y, range_y.y) * 0.5 + 0.5;
		nearest_z = range_z.y;
	} else {
		vec4 dx = hiz_ubo.view_proj[0] * p_world_radius;
		vec4 dy = hiz_ubo.view_proj[1] * p_world_radius;
		vec4 dz = hiz_ubo.view_proj[2] * p_world_radius;
		for (int i = 0; i < 8; i++) {
			vec4 corner = center + (((i & 1) != 0) ? dx : -dx) + (((i & 2) != 0) ? dy : -dy) + (((i & 4) != 0) ? dz : -dz);
			if (corner.w <= 1e-4) {
				return false;
			}
			vec3 ndc = corner.xyz / corner.w;
			uv_min = min(uv_min, ndc.xy * 0.5 + 0.5);
			uv_max = max(uv_max, ndc.xy * 0.5 + 0.5);
			nearest_z = max(nearest_z, ndc.z);
		}
	}
	if (nearest_z >= 1.0) {
		return false;
	}
	uv_min = clamp(uv_min, vec2(0.0), vec2(1.0));
	uv_max = clamp(uv_max, vec2(0.0), vec2(1.0));
	vec2 rect_px = (uv_max - uv_min) * hiz_ubo.size_mips.xy;
	float mip = clamp(ceil(log2(max(max(rect_px.x, rect_px.y), 1.0))), hiz_ubo.size_mips.w, hiz_ubo.size_mips.z - 1.0);
	float farthest = min(
			min(textureLod(hiz_pyramid, uv_min, mip).g, textureLod(hiz_pyramid, vec2(uv_max.x, uv_min.y), mip).g),
			min(textureLod(hiz_pyramid, vec2(uv_min.x, uv_max.y), mip).g, textureLod(hiz_pyramid, uv_max, mip).g));
	if (nearest_z < farthest * 0.9999) {
		return true;
	}
	float finer_mip = mip - 1.0;
	if ((params.flags & FLAG_FINER_HIDDEN_TEST) == 0u || finer_mip < hiz_ubo.size_mips.w || max(rect_px.x, rect_px.y) > exp2(mip)) {
		return false;
	}
	vec2 uv_step = (uv_max - uv_min) * 0.5;
	for (int i = 0; i < 9; i++) {
		vec2 uv = min(uv_min + uv_step * vec2(i % 3, i / 3), uv_max);
		if (!(nearest_z < textureLod(hiz_pyramid, uv, finer_mip).g * 0.9999)) {
			return false;
		}
	}
	return true;
}

bool vgeo_is_drawn_hidden(vec3 p_center, float p_radius, uint p_draw_flags) {
	if ((p_draw_flags & VGEO_DRAW_DEPTH_OFFSET) == 0u) {
		return vgeo_is_hidden(p_center, p_radius);
	}
	if ((params.flags & FLAG_HIDE_PULLED) == 0u) {
		return false;
	}
	return vgeo_is_hidden(mix(params.camera_pos.xyz, p_center, params.strongest_pull), p_radius * params.strongest_pull);
}

bool vgeo_is_small_enough_for_compute(MeshletDesc p_meshlet, vec3 p_center, float p_radius) {
	vec4 clip = params.view_proj * vec4(p_center, 1.0);
	vec3 row_x = vec3(params.view_proj[0].x, params.view_proj[1].x, params.view_proj[2].x);
	vec3 row_y = vec3(params.view_proj[0].y, params.view_proj[1].y, params.view_proj[2].y);
	vec3 row_w = vec3(params.view_proj[0].w, params.view_proj[1].w, params.view_proj[2].w);
	float w_reach = p_radius * length(row_w);
	float nearest_w = clip.w - w_reach;
	if (nearest_w <= clip.w * 0.01) {
		return false;
	}
	vec2 reach = p_radius * vec2(length(row_x), length(row_y)) + abs(clip.xy / clip.w) * w_reach;
	vec2 extent_px = reach / nearest_w * params.viewport_and_thresh.xy;
	float diameter_px = max(extent_px.x, extent_px.y);
	return diameter_px <= SW_MAX_EXTENT_PX && diameter_px / max(sqrt(float(p_meshlet.triangle_count)) * 0.5, 1.0) <= params.viewport_and_thresh.z;
}

void vgeo_draw_cluster(VisbufClusterRef p_cref, MeshletDesc p_meshlet, vec3 p_center, float p_radius) {
	uint slot;
	VGEO_TAKE_PLACE(counters.slots, slot)
	if (slot >= params.max_clusters) {
		if (vgeo_collects_stats()) {
			atomicAdd(counters.stat_refused, 1u);
		}
		return;
	}
	uint look = vgeo_get_look();
	uint needs_discard = (p_cref.draw_flags & VGEO_DRAW_ALPHA_CLIP) != 0u || vgeo_get_fade(p_cref.draw_flags) < 0.999 ? 1u : 0u;
	if (vgeo_collects_stats()) {
		atomicAdd(counters.stat_drawn, 1u);
		atomicAdd(counters.stat_triangles, p_meshlet.triangle_count);
		atomicAdd(counters.draws[needs_discard * 2u + look], 1u);
	}

#ifdef USE_SW_QUEUE
	if ((params.flags & FLAG_SW_RASTER) != 0u && (p_cref.draw_flags & (VGEO_DRAW_ALPHA_CLIP | VGEO_DRAW_DEPTH_OFFSET)) == 0u && vgeo_is_small_enough_for_compute(p_meshlet, p_center, p_radius)) {
		uint dst = atomicAdd(sw_queue.count, 1u);
		sw_queue.cluster_slots[dst] = slot;
		if ((dst & 63u) == 0u) {
			atomicAdd(sw_dispatch.cmd.y, 1u);
		}
		p_cref.draw_flags |= 0xFF000000u;
		visible_clusters.clusters[slot] = p_cref;
		return;
	}
#endif

	uint kind = (p_cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) + ((params.flags & FLAG_SPLIT_ALPHA) != 0u ? needs_discard * 2u : 2u);
#ifdef USE_MESH_LISTS
	if ((params.flags & FLAG_MESH_LISTS) != 0u) {
		uint counted = kind * VGEO_DRAW_KIND_LISTS + VGEO_DRAW_KIND_LISTS - 1u;
		uint item = 0u;
		for (uint i = 0u; i < 4u; i++) {
			if (i == kind) {
				VGEO_TAKE_PLACE(draw_lists.draws[look * VGEO_DRAW_LISTS + i * VGEO_DRAW_KIND_LISTS + VGEO_DRAW_KIND_LISTS - 1u].instance_count, item)
			}
		}
		uint first = kind * params.max_clusters + (look == 1u ? draw_lists.draws[counted].instance_count : 0u);
		draw_slots.items[first + item] = slot;
		if ((item & 63u) == 0u) {
			atomicAdd(mesh_dispatches.items[look * 4u + kind].y, 1u);
		}
		visible_clusters.clusters[slot] = p_cref;
		return;
	}
#endif
	uint distance_step = 0u;
	if ((params.flags & FLAG_NEAR_FIRST) != 0u) {
		float nearest = max(length(p_center - params.camera_pos.xyz) - p_radius, 1.0);
		distance_step = uint(clamp(log2(nearest) - 1.0, 0.0, float(VGEO_DRAW_DISTANCE_STEPS - 1u)));
	}
	uint list = (kind * VGEO_DRAW_DISTANCE_STEPS + distance_step) * VGEO_DRAW_SIZE_CLASSES + min((max(p_meshlet.triangle_count, 1u) - 1u) / VGEO_DRAW_TRIANGLE_STEP, VGEO_DRAW_SIZE_CLASSES - 1u);
	atomicAdd(draw_lists.draws[look * VGEO_DRAW_LISTS + list].instance_count, 1u);
	p_cref.draw_flags |= list << 24u;
	visible_clusters.clusters[slot] = p_cref;
}

#ifdef STEP_CLUSTERS
void main() {
	uint index = gl_GlobalInvocationID.x;
	if (index >= min(counters.hidden_clusters, params.max_clusters)) {
		return;
	}
	VisbufClusterRef cref = hidden_clusters.items[index];
	MeshletDesc meshlet = vgeo_load_meshlet(meshlet_descs.meshlets[cref.meshlet_index]);
	VisbufPlacement placement = placements.items[cref.placement_index];
	vec3 center = vgeo_place(placement, meshlet.bound_sphere.xyz);
	float radius = meshlet.bound_sphere.w * vgeo_get_scale(placement);
	if (vgeo_is_drawn_hidden(center, radius, cref.draw_flags)) {
		if (vgeo_collects_stats()) {
			atomicAdd(counters.stat_hidden, 1u);
		}
		return;
	}
	vgeo_draw_cluster(cref, meshlet, center, radius);
}
#else
void vgeo_test_cluster(VisbufClusterRef p_cref) {
	MeshletDesc meshlet = vgeo_load_meshlet(meshlet_descs.meshlets[p_cref.meshlet_index]);
	if (vgeo_collects_stats()) {
		atomicAdd(counters.stat_clusters, 1u);
	}
	VisbufPlacement placement = placements.items[p_cref.placement_index];
	float max_error_px = params.camera_pos.w;
	float tree_error = batches.items[p_cref.batch_index].tree_error;
	if (max_error_px <= 0.0) {
		if (meshlet.lod_error > tree_error || (tree_error > 0.0 && meshlet.parent_error <= tree_error)) {
			return;
		}
	} else {
		float scale = vgeo_get_scale(placement);
		float error_px = vgeo_project_lod_error(vgeo_place(placement, meshlet.lod_bounds.xyz), meshlet.lod_bounds.w * scale, meshlet.lod_error * scale, params.camera_pos.xyz, params.viewport_and_thresh.w);
		float parent_error_px = vgeo_project_lod_error(vgeo_place(placement, meshlet.parent_lod_bounds.xyz), meshlet.parent_lod_bounds.w * scale, meshlet.parent_error * scale, params.camera_pos.xyz, params.viewport_and_thresh.w);
		if ((error_px > max_error_px && meshlet.lod_error > tree_error) || parent_error_px <= max_error_px || meshlet.parent_error <= tree_error) {
			return;
		}
	}

	vec3 center = vgeo_place(placement, meshlet.bound_sphere.xyz);
	float radius = meshlet.bound_sphere.w * vgeo_get_scale(placement);
	if (!vgeo_sphere_in_frustum(center, radius, p_cref.draw_flags)) {
		if (vgeo_collects_stats()) {
			atomicAdd(counters.stat_out_of_view, 1u);
		}
		return;
	}
#ifdef VGEO_HAS_CONES
	if ((params.flags & FLAG_TEST_CONES) != 0u && (p_cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) == 0u && vgeo_faces_away(meshlet, placement, params.camera_pos.xyz)) {
		if (vgeo_collects_stats()) {
			atomicAdd(counters.stat_faces_away, 1u);
		}
		return;
	}
#endif
	if (vgeo_is_drawn_hidden(center, radius, p_cref.draw_flags)) {
		if (vgeo_get_look() == 1u) {
			if (vgeo_collects_stats()) {
				atomicAdd(counters.stat_hidden, 1u);
			}
			return;
		}
		uint index;
		VGEO_TAKE_PLACE(counters.hidden_clusters, index)
		if (index < params.max_clusters) {
			hidden_clusters.items[index] = p_cref;
			if ((index & 63u) == 0u) {
				atomicAdd(hidden_clusters_dispatch.x, 1u);
			}
			return;
		}
	}
	vgeo_draw_cluster(p_cref, meshlet, center, radius);
}
#endif

#ifdef STEP_PIECES
void main() {
	uint look = vgeo_get_look();
	uint index = gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	if (index >= min(counters.pieces[look], params.max_pieces)) {
		return;
	}
	VisbufClusterRef cref = pieces.items[look * params.max_pieces + index];
	uint count = cref.draw_flags >> 24u;
	if (gl_LocalInvocationID.x >= count) {
		return;
	}
	cref.draw_flags &= 0xFFFFFFu;
	cref.meshlet_index += gl_LocalInvocationID.x;
	vgeo_test_cluster(cref);
}
#endif

#ifdef STEP_OBJECTS
uint vgeo_count_near_enough(VisbufSurfaceBatch p_batch, float p_min_parent_error) {
	uint low = 0u;
	uint high = p_batch.meshlet_count;
	while (low < high) {
		uint middle = (low + high) / 2u;
		if (meshlet_descs.meshlets[p_batch.meshlet_offset + middle].parent_error < p_min_parent_error) {
			high = middle;
		} else {
			low = middle + 1u;
		}
	}
	return low;
}

void vgeo_test_object(uint p_batch, uint p_placement) {
	VisbufSurfaceBatch batch = batches.items[p_batch];
	VisbufPlacement placement = placements.items[p_placement];
	uint look = vgeo_get_look();
	vec4 sphere = meshlet_descs.meshlets[batch.meshlet_offset].surface_sphere;
	vec3 center = vgeo_place(placement, sphere.xyz);
	float radius = sphere.w * vgeo_get_scale(placement);
	if (look == 0u) {
		if (vgeo_collects_stats()) {
			atomicAdd(counters.stat_objects, 1u);
		}
	}
	bool too_small = 2.0 * radius * params.viewport_and_thresh.w < params.smallest_object_px * distance(center, params.camera_pos.xyz);
	if (too_small || (look == 0u && !vgeo_sphere_in_frustum(center, radius, batch.draw_flags))) {
		if (vgeo_collects_stats()) {
			atomicAdd(counters.stat_objects_out_of_view, 1u);
		}
		return;
	}
	if (vgeo_is_drawn_hidden(center, radius, batch.draw_flags)) {
		if (look == 1u) {
			if (vgeo_collects_stats()) {
				atomicAdd(counters.stat_objects_hidden, 1u);
			}
			return;
		}
		uint index;
		VGEO_TAKE_PLACE(counters.hidden_objects, index)
		if (index < params.max_clusters) {
			hidden_objects.items[index] = uvec2(p_batch, p_placement);
			if ((index & 63u) == 0u) {
				atomicAdd(hidden_objects_dispatch.x, 1u);
			}
			return;
		}
	}

	float nearest = length(center - params.camera_pos.xyz) - radius;
	float min_parent_error = max(params.camera_pos.w * nearest * 0.999 / (params.viewport_and_thresh.w * max(vgeo_get_scale(placement), 1e-6)), 0.0);
	uint cluster_count = min_parent_error > 0.0 ? vgeo_count_near_enough(batch, min_parent_error) : batch.meshlet_count;
	VisbufClusterRef cref = VisbufClusterRef(batch.meshlet_offset, p_placement, batch.draw_flags, batch.material_id, p_batch);
	if (cluster_count > INLINE_CLUSTERS) {
		uint piece_count = (cluster_count + 63u) / 64u;
		uint first = atomicAdd(counters.pieces[look], piece_count);
		bool fits = first + piece_count <= params.max_pieces;
		for (uint i = 0u; i < piece_count && first + i < params.max_pieces; i++) {
			uint count = fits ? min(cluster_count - i * 64u, 64u) : 0u;
			pieces.items[look * params.max_pieces + first + i] = VisbufClusterRef(batch.meshlet_offset + i * 64u, p_placement, batch.draw_flags | (count << 24u), batch.material_id, p_batch);
		}
		if (fits) {
			uint rows = (first + piece_count + 63u) / 64u - (first + 63u) / 64u;
			if (rows > 0u) {
				atomicAdd(pieces_dispatch.y, rows);
			}
			return;
		}
		if (vgeo_collects_stats()) {
			atomicAdd(counters.stat_without_piece, 1u);
		}
	}
	for (uint i = 0u; i < cluster_count; i++) {
		cref.meshlet_index = batch.meshlet_offset + i;
		vgeo_test_cluster(cref);
	}
}

void main() {
	if (vgeo_get_look() == 1u) {
		uint index = gl_GlobalInvocationID.x;
		if (index < min(counters.hidden_objects, params.max_clusters)) {
			uvec2 object = hidden_objects.items[index];
			vgeo_test_object(object.x, object.y);
		}
		return;
	}
	if ((params.flags & FLAG_LISTED_COPIES) != 0u) {
		uint index = gl_GlobalInvocationID.x;
		if (index < min(counters.listed_objects, params.max_clusters)) {
			uvec2 object = hidden_objects.items[params.max_clusters + index];
			vgeo_test_object(object.x, object.y);
		}
		return;
	}
#ifdef USE_PACKED_BATCHES
	uint row = gl_GlobalInvocationID.x >> params.copy_bits;
	uint copy_index = gl_GlobalInvocationID.x & ((1u << params.copy_bits) - 1u);
	if (row >= params.batch_count) {
		return;
	}
	uint batch = batch_order.items[params.first_batch + row];
	if (copy_index < batches.items[batch].placement_count) {
		vgeo_test_object(batch, batches.items[batch].placement_offset + copy_index);
	}
#else
	uint row = gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	uint batch = params.first_batch + row;
	if (row < params.batch_count && gl_LocalInvocationID.x < batches.items[batch].placement_count) {
		vgeo_test_object(batch, batches.items[batch].placement_offset + gl_LocalInvocationID.x);
	}
#endif
}
#endif
