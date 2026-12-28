#[compute]

#version 450

#VERSION_DEFINES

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
	uint spare_slots;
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
#define FLAG_HIDE_PULLED 2048u
#define FLAG_ORTHO 4096u
#define FLAG_LOOKS_AGAIN 8192u
#define FLAG_LISTED_COPIES 0x40000000u

#define SW_MAX_EXTENT_PX 120.0

#define INLINE_CLUSTERS 6u
#define SEARCH_READS 7u
#define SECOND_LOOK_ROOM 65536u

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
	if ((params.flags & FLAG_ORTHO) != 0u) {
		return p_world_error * p_proj_scale_y;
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

struct HiddenRect {
	vec2 uv_min;
	vec2 uv_max;
	float nearest_z;
	float mip;
	bool has_finer;
};

HiddenRect vgeo_get_hidden_rect(vec3 p_world_center, float p_world_radius) {
	HiddenRect rect = HiddenRect(vec2(0.0), vec2(0.0), 1.0, hiz_ubo.size_mips.w, false);
	if (hiz_ubo.size_mips.z < 0.5) {
		return rect;
	}
	vec2 uv_min = vec2(1e9);
	vec2 uv_max = vec2(-1e9);
	float nearest_z = 0.0;
	vec4 center = hiz_ubo.view_proj * vec4(p_world_center, 1.0);
	if ((params.flags & FLAG_EXACT_BOUNDS) != 0u) {
		float radius = vgeo_get_exact_radius(p_world_radius);
		vec3 row_w = vgeo_get_row(hiz_ubo.view_proj, 3);
		if (center.w - radius * length(row_w) <= 1e-4) {
			return rect;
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
				return rect;
			}
			vec3 ndc = corner.xyz / corner.w;
			uv_min = min(uv_min, ndc.xy * 0.5 + 0.5);
			uv_max = max(uv_max, ndc.xy * 0.5 + 0.5);
			nearest_z = max(nearest_z, ndc.z);
		}
	}
	if (nearest_z >= 1.0) {
		return rect;
	}
	uv_min = clamp(uv_min, vec2(0.0), vec2(1.0));
	uv_max = clamp(uv_max, vec2(0.0), vec2(1.0));
	vec2 rect_px = (uv_max - uv_min) * hiz_ubo.size_mips.xy;
	rect.uv_min = uv_min;
	rect.uv_max = uv_max;
	rect.nearest_z = nearest_z;
	rect.mip = clamp(ceil(log2(max(max(rect_px.x, rect_px.y), 1.0))), hiz_ubo.size_mips.w, hiz_ubo.size_mips.z - 1.0);
	rect.has_finer = (params.flags & FLAG_FINER_HIDDEN_TEST) != 0u && rect.mip - 1.0 >= hiz_ubo.size_mips.w && max(rect_px.x, rect_px.y) <= exp2(rect.mip);
	return rect;
}

float vgeo_get_farthest(HiddenRect p_rect) {
	return min(
			min(textureLod(hiz_pyramid, p_rect.uv_min, p_rect.mip).g, textureLod(hiz_pyramid, vec2(p_rect.uv_max.x, p_rect.uv_min.y), p_rect.mip).g),
			min(textureLod(hiz_pyramid, vec2(p_rect.uv_min.x, p_rect.uv_max.y), p_rect.mip).g, textureLod(hiz_pyramid, p_rect.uv_max, p_rect.mip).g));
}

float vgeo_get_farthest_finer(HiddenRect p_rect) {
	vec2 uv_step = (p_rect.uv_max - p_rect.uv_min) * 0.5;
	float mip = p_rect.mip - 1.0;
	vec3 seen[3];
	for (int row = 0; row < 3; row++) {
		vec2 uv0 = min(p_rect.uv_min + uv_step * vec2(0.0, float(row)), p_rect.uv_max);
		vec2 uv1 = min(p_rect.uv_min + uv_step * vec2(1.0, float(row)), p_rect.uv_max);
		vec2 uv2 = min(p_rect.uv_min + uv_step * vec2(2.0, float(row)), p_rect.uv_max);
		seen[row] = vec3(textureLod(hiz_pyramid, uv0, mip).g, textureLod(hiz_pyramid, uv1, mip).g, textureLod(hiz_pyramid, uv2, mip).g);
	}
	vec3 least = min(min(seen[0], seen[1]), seen[2]);
	return min(min(least.x, least.y), least.z);
}

bool vgeo_is_hidden(vec3 p_world_center, float p_world_radius) {
	HiddenRect rect = vgeo_get_hidden_rect(p_world_center, p_world_radius);
	if (rect.nearest_z >= 1.0) {
		return false;
	}
	if (rect.nearest_z < vgeo_get_farthest(rect) * 0.9999) {
		return true;
	}
	return rect.has_finer && rect.nearest_z < vgeo_get_farthest_finer(rect) * 0.9999;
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

uint vgeo_get_slot_limit() {
	return (params.flags & FLAG_LOOKS_AGAIN) != 0u ? params.max_clusters - SECOND_LOOK_ROOM : params.max_clusters;
}

#ifndef STEP_CLUSTERS
bool vgeo_look_again(VisbufClusterRef p_cref) {
	uint index = atomicAdd(counters.hidden_clusters, 1u);
	if (index >= params.max_clusters) {
		return false;
	}
	hidden_clusters.items[index] = p_cref;
	if ((index & 63u) == 0u) {
		atomicAdd(hidden_clusters_dispatch.x, 1u);
	}
	return true;
}
#endif

void vgeo_draw_cluster(VisbufClusterRef p_cref, MeshletDesc p_meshlet, vec3 p_center, float p_radius, bool p_was_hidden) {
	uint slot = atomicAdd(counters.slots, 1u);
	if (slot >= vgeo_get_slot_limit()) {
		uint spare = SECOND_LOOK_ROOM;
#ifndef STEP_CLUSTERS
		if ((params.flags & FLAG_LOOKS_AGAIN) != 0u) {
			bool waits = vgeo_look_again(p_cref);
			if (!waits && !p_was_hidden) {
				spare = atomicAdd(counters.spare_slots, 1u);
			}
			if (spare >= SECOND_LOOK_ROOM) {
				atomicAdd(counters.slots, 0xFFFFFFFFu);
			}
			if (waits) {
				return;
			}
		}
#endif
		if (spare >= SECOND_LOOK_ROOM) {
			if (vgeo_collects_stats()) {
				atomicAdd(counters.stat_refused, 1u);
			}
			return;
		}
		slot = vgeo_get_slot_limit() + spare;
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
		uint item = atomicAdd(draw_lists.draws[look * VGEO_DRAW_LISTS + counted].instance_count, 1u);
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
	vgeo_draw_cluster(cref, meshlet, center, radius, false);
}
#else
void vgeo_test_cluster(VisbufClusterRef p_cref) {
	MeshletDesc meshlet = vgeo_load_meshlet(meshlet_descs.meshlets[p_cref.meshlet_index]);
	VisbufPlacement placement = placements.items[p_cref.placement_index];
	float tree_error = batches.items[p_cref.batch_index].tree_error;
	if (vgeo_collects_stats()) {
		atomicAdd(counters.stat_clusters, 1u);
	}
	float max_error_px = params.camera_pos.w;
	if (max_error_px <= 0.0) {
		if (meshlet.lod_error > tree_error || (tree_error > 0.0 && meshlet.parent_error <= tree_error)) {
			return;
		}
	} else {
		if (meshlet.parent_error <= tree_error) {
			return;
		}
		float scale = vgeo_get_scale(placement);
		float error_px = vgeo_project_lod_error(vgeo_place(placement, meshlet.lod_bounds.xyz), meshlet.lod_bounds.w * scale, meshlet.lod_error * scale, params.camera_pos.xyz, params.viewport_and_thresh.w);
		float parent_error_px = vgeo_project_lod_error(vgeo_place(placement, meshlet.parent_lod_bounds.xyz), meshlet.parent_lod_bounds.w * scale, meshlet.parent_error * scale, params.camera_pos.xyz, params.viewport_and_thresh.w);
		if ((error_px > max_error_px && meshlet.lod_error > tree_error) || parent_error_px <= max_error_px) {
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
	bool was_hidden = vgeo_is_drawn_hidden(center, radius, p_cref.draw_flags);
	if (was_hidden) {
		if (vgeo_get_look() == 1u) {
			if (vgeo_collects_stats()) {
				atomicAdd(counters.stat_hidden, 1u);
			}
			return;
		}
		if (vgeo_look_again(p_cref)) {
			return;
		}
	}
	vgeo_draw_cluster(p_cref, meshlet, center, radius, was_hidden);
}
#endif

#ifdef STEP_PIECES
void main() {
	uint look = vgeo_get_look();
	uint index = gl_WorkGroupID.y * 64u + gl_WorkGroupID.x;
	uint piece_total = counters.pieces[look];
	VisbufClusterRef cref = pieces.items[look * params.max_pieces + min(index, params.max_pieces - 1u)];
	uint count = cref.draw_flags >> 24u;
	if (index >= min(piece_total, params.max_pieces) || gl_LocalInvocationID.x >= count) {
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
		uint step_size = (high - low + SEARCH_READS) / (SEARCH_READS + 1u);
		float errors[SEARCH_READS];
		for (uint i = 0u; i < SEARCH_READS; i++) {
			errors[i] = meshlet_descs.meshlets[p_batch.meshlet_offset + min(low + step_size * (i + 1u), high) - 1u].parent_error;
		}
		uint near_enough = 0u;
		for (uint i = 0u; i < SEARCH_READS; i++) {
			near_enough += errors[i] < p_min_parent_error ? 0u : 1u;
		}
		uint first = low;
		low = min(first + step_size * near_enough, high);
		high = near_enough < SEARCH_READS ? min(first + step_size * (near_enough + 1u), high) - 1u : high;
		high = max(high, low);
	}
	return low;
}

#if defined(USE_MESH_LISTS) && !defined(USE_SW_QUEUE)
#define TEST_FEW_TOGETHER

uint vgeo_count_rows(uint p_first, uint p_count) {
	return (p_first + p_count + 63u) / 64u - (p_first + 63u) / 64u;
}

void vgeo_test_few_clusters(VisbufClusterRef p_cref, uint p_count, VisbufPlacement p_placement, float p_tree_error) {
	float scale = vgeo_get_scale(p_placement);
	float max_error_px = params.camera_pos.w;
	uint first_meshlet = p_cref.meshlet_index;
	MeshletDesc meshlets[INLINE_CLUSTERS];
	for (uint i = 0u; i < INLINE_CLUSTERS; i++) {
		meshlets[i] = vgeo_load_meshlet(meshlet_descs.meshlets[first_meshlet + min(i, p_count - 1u)]);
	}

	uint seen = 0u;
	uint out_of_view = 0u;
	HiddenRect rects[INLINE_CLUSTERS];
	bool can_hide = (p_cref.draw_flags & VGEO_DRAW_DEPTH_OFFSET) == 0u;
	bool hides_pulled = !can_hide && (params.flags & FLAG_HIDE_PULLED) != 0u;
	for (uint i = 0u; i < INLINE_CLUSTERS; i++) {
		MeshletDesc meshlet = meshlets[i];
		bool right_size;
		if (max_error_px <= 0.0) {
			right_size = !(meshlet.lod_error > p_tree_error || (p_tree_error > 0.0 && meshlet.parent_error <= p_tree_error));
		} else {
			float error_px = vgeo_project_lod_error(vgeo_place(p_placement, meshlet.lod_bounds.xyz), meshlet.lod_bounds.w * scale, meshlet.lod_error * scale, params.camera_pos.xyz, params.viewport_and_thresh.w);
			float parent_error_px = vgeo_project_lod_error(vgeo_place(p_placement, meshlet.parent_lod_bounds.xyz), meshlet.parent_lod_bounds.w * scale, meshlet.parent_error * scale, params.camera_pos.xyz, params.viewport_and_thresh.w);
			right_size = !(meshlet.parent_error <= p_tree_error) && !((error_px > max_error_px && meshlet.lod_error > p_tree_error) || parent_error_px <= max_error_px);
		}
		vec3 center = vgeo_place(p_placement, meshlet.bound_sphere.xyz);
		float radius = meshlet.bound_sphere.w * scale;
		bool wanted = i < p_count && right_size;
		bool in_view = vgeo_sphere_in_frustum(center, radius, p_cref.draw_flags);
		out_of_view += wanted && !in_view ? 1u : 0u;
		wanted = wanted && in_view;
#ifdef VGEO_HAS_CONES
		if (wanted && (params.flags & FLAG_TEST_CONES) != 0u && (p_cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) == 0u && vgeo_faces_away(meshlet, p_placement, params.camera_pos.xyz)) {
			wanted = false;
			if (vgeo_collects_stats()) {
				atomicAdd(counters.stat_faces_away, 1u);
			}
		}
#endif
		seen |= wanted ? 1u << i : 0u;
		rects[i] = hides_pulled ? vgeo_get_hidden_rect(mix(params.camera_pos.xyz, center, params.strongest_pull), radius * params.strongest_pull) : vgeo_get_hidden_rect(center, radius);
		rects[i].nearest_z = wanted && (can_hide || hides_pulled) ? rects[i].nearest_z : 1.0;
	}
	if (vgeo_collects_stats()) {
		atomicAdd(counters.stat_clusters, p_count);
		atomicAdd(counters.stat_out_of_view, out_of_view);
	}
	if (seen == 0u) {
		return;
	}

	float farthest[INLINE_CLUSTERS];
	for (uint i = 0u; i < INLINE_CLUSTERS; i++) {
		farthest[i] = vgeo_get_farthest(rects[i]);
	}
	uint hidden = 0u;
	uint unsure = 0u;
	for (uint i = 0u; i < INLINE_CLUSTERS; i++) {
		bool is_hidden = rects[i].nearest_z < 1.0 && rects[i].nearest_z < farthest[i] * 0.9999;
		hidden |= is_hidden ? 1u << i : 0u;
		unsure |= !is_hidden && rects[i].has_finer && rects[i].nearest_z < 1.0 ? 1u << i : 0u;
	}
	if (unsure != 0u) {
		for (uint i = 0u; i < INLINE_CLUSTERS; i++) {
			rects[i].mip = max(rects[i].mip, hiz_ubo.size_mips.w + 1.0);
			farthest[i] = vgeo_get_farthest_finer(rects[i]);
		}
		for (uint i = 0u; i < INLINE_CLUSTERS; i++) {
			hidden |= (unsure & (1u << i)) != 0u && rects[i].nearest_z < farthest[i] * 0.9999 ? 1u << i : 0u;
		}
	}

	uint look = vgeo_get_look();
	hidden &= seen;
	uint drawn = seen & ~hidden;
	uint unqueued = 0u;
	if (hidden != 0u && look == 1u) {
		if (vgeo_collects_stats()) {
			atomicAdd(counters.stat_hidden, uint(bitCount(hidden)));
		}
	} else if (hidden != 0u) {
		uint count = uint(bitCount(hidden));
		uint first = atomicAdd(counters.hidden_clusters, count);
		uint fits = min(count, params.max_clusters - min(first, params.max_clusters));
		uint rows = vgeo_count_rows(first, fits);
		if (rows > 0u) {
			atomicAdd(hidden_clusters_dispatch.x, rows);
		}
		for (uint k = 0u; k < count; k++) {
			uint i = uint(findLSB(hidden));
			hidden &= hidden - 1u;
			if (k < fits) {
				p_cref.meshlet_index = first_meshlet + i;
				hidden_clusters.items[first + k] = p_cref;
			} else {
				unqueued |= 1u << i;
			}
		}
		drawn |= unqueued;
	}
	if (drawn == 0u) {
		return;
	}

	uint count = uint(bitCount(drawn));
	uint first_slot = atomicAdd(counters.slots, count);
	uint limit = vgeo_get_slot_limit();
	uint fits = min(count, limit - min(first_slot, limit));
	uint refused = count - fits;
	uint first_spare = 0u;
	uint spares = 0u;
	if (refused > 0u && (params.flags & FLAG_LOOKS_AGAIN) != 0u) {
		uint unplaced = 0u;
		for (uint k = refused; k > 0u; k--) {
			uint i = uint(findMSB(drawn));
			drawn ^= 1u << i;
			p_cref.meshlet_index = first_meshlet + i;
			unplaced |= vgeo_look_again(p_cref) ? 0u : 1u << i;
		}
		uint seen_unplaced = unplaced & ~unqueued;
		uint wanted = uint(bitCount(seen_unplaced));
		if (wanted > 0u) {
			first_spare = atomicAdd(counters.spare_slots, wanted);
			spares = min(wanted, SECOND_LOOK_ROOM - min(first_spare, SECOND_LOOK_ROOM));
		}
		atomicAdd(counters.slots, 0u - (refused - spares));
		refused = uint(bitCount(unplaced)) - spares;
		drawn |= seen_unplaced;
	}
	uint placed = fits + spares;
	uint needs_discard = (p_cref.draw_flags & VGEO_DRAW_ALPHA_CLIP) != 0u || vgeo_get_fade(p_cref.draw_flags) < 0.999 ? 1u : 0u;
	if (vgeo_collects_stats()) {
		atomicAdd(counters.stat_refused, refused);
		atomicAdd(counters.stat_drawn, placed);
		atomicAdd(counters.draws[needs_discard * 2u + look], placed);
	}
	if (placed == 0u) {
		return;
	}
	uint kind = (p_cref.draw_flags & VGEO_DRAW_DOUBLE_SIDED) + ((params.flags & FLAG_SPLIT_ALPHA) != 0u ? needs_discard * 2u : 2u);
	uint counted = kind * VGEO_DRAW_KIND_LISTS + VGEO_DRAW_KIND_LISTS - 1u;
	uint item = atomicAdd(draw_lists.draws[look * VGEO_DRAW_LISTS + counted].instance_count, placed);
	uint first = kind * params.max_clusters + (look == 1u ? draw_lists.draws[counted].instance_count : 0u) + item;
	uint rows = vgeo_count_rows(item, placed);
	if (rows > 0u) {
		atomicAdd(mesh_dispatches.items[look * 4u + kind].y, rows);
	}
	for (uint k = 0u; k < placed; k++) {
		uint i = uint(findLSB(drawn));
		drawn &= drawn - 1u;
		p_cref.meshlet_index = first_meshlet + i;
		uint slot = k < fits ? first_slot + k : limit + first_spare + k - fits;
		draw_slots.items[first + k] = slot;
		visible_clusters.clusters[slot] = p_cref;
		if (vgeo_collects_stats()) {
			atomicAdd(counters.stat_triangles, vgeo_load_meshlet(meshlet_descs.meshlets[p_cref.meshlet_index]).triangle_count);
		}
	}
}
#endif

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
	bool too_small = 2.0 * radius * params.viewport_and_thresh.w < params.smallest_object_px * ((params.flags & FLAG_ORTHO) != 0u ? 1.0 : distance(center, params.camera_pos.xyz));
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
		uint index = atomicAdd(counters.hidden_objects, 1u);
		if (index < params.max_clusters) {
			hidden_objects.items[index] = uvec2(p_batch, p_placement);
			if ((index & 63u) == 0u) {
				atomicAdd(hidden_objects_dispatch.x, 1u);
			}
			return;
		}
	}

	float nearest = (params.flags & FLAG_ORTHO) != 0u ? 1.0 : (length(center - params.camera_pos.xyz) - radius);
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
#ifdef TEST_FEW_TOGETHER
	if (cluster_count <= INLINE_CLUSTERS && (params.flags & FLAG_MESH_LISTS) != 0u) {
		if (cluster_count > 0u) {
			vgeo_test_few_clusters(cref, cluster_count, placement, batch.tree_error);
		}
		return;
	}
#endif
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
