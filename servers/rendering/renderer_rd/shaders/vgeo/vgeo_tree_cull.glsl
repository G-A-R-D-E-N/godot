#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

#define TREE_WIDTH 8u
#define TREE_MAX_LEVELS 8u
#define TREE_TEST_AGAIN 0x80000000u

#define COUNTER_HIDDEN_OBJECTS 7u
#define COUNTER_LISTED_OBJECTS 19u

#define FLAG_SECOND_LOOK 1u
#define FLAG_TOP_LEVEL 2u
#define FLAG_COLLECT_STATS 4u

#define STAT_NODES_OPENED 0u
#define STAT_NODES_TESTED 1u
#define STAT_NODES_HIDDEN 2u
#define STAT_COPIES_TESTED 3u
#define STAT_COPIES_HIDDEN 4u
#define STAT_COPIES_PASSED 5u
#define STAT_OUT_OF_VIEW 6u
#define STAT_TOO_SMALL 7u
#define STAT_COUNT 8u

struct TreeNode {
	vec4 origin_slack;
	vec4 step_mask;
	uint low[6];
	uint high[6];
};

struct TreeBox {
	vec3 center;
	vec3 extents;
};

layout(set = 0, binding = 0, std430) readonly buffer TreeNodesBuffer {
	TreeNode items[];
} nodes;

layout(set = 0, binding = 1, std430) readonly buffer TreeCopiesBuffer {
	uvec2 items[];
} copies;

layout(set = 0, binding = 2, std430) buffer TreeQueueBuffer {
	uint items[];
} queue;

layout(set = 0, binding = 3, std430) buffer TreeStateBuffer {
	uint counts[2u * TREE_MAX_LEVELS];
	uint stats[2u * STAT_COUNT];
} state;

layout(set = 0, binding = 4, std430) buffer CountersBuffer {
	uint values[];
} counters;

layout(set = 0, binding = 5, std430) writeonly buffer HiddenObjectsBuffer {
	uvec2 items[];
} hidden_objects;

layout(set = 0, binding = 6, std430) buffer PassedDispatchBuffer {
	uint x;
	uint y;
	uint z;
	uint pad0;
} passed_dispatch;

layout(set = 0, binding = 7, std430) buffer RefusedDispatchBuffer {
	uint x;
	uint y;
	uint z;
	uint pad0;
} refused_dispatch;

layout(set = 0, binding = 8, std140) uniform ClassifyViewUBO {
	mat4 view_proj;
	vec4 size_mips;
	vec4 frustum[6];
} hiz_ubo;

layout(set = 0, binding = 9) uniform sampler2D hiz_pyramid;

layout(push_constant, std430) uniform Params {
	mat4 view_proj;
	vec2 viewport_size;
	float proj_scale_y;
	uint flags;
	vec3 camera_pos;
	uint top_node_count;
	uint level;
	uint node_from;
	uint child_from;
	uint parent_from;
	uint queue_stride;
	uint max_copies;
	uint pad0;
	uint pad1;
} params;

TreeBox vgeo_get_child_box_loaded(TreeNode p_node, uint p_child) {
	uint shift = (p_child & 3u) << 3u;
	uvec3 low;
	uvec3 high;
	if (p_child < 4u) {
		low = uvec3(p_node.low[0], p_node.low[2], p_node.low[4]);
		high = uvec3(p_node.high[0], p_node.high[2], p_node.high[4]);
	} else {
		low = uvec3(p_node.low[1], p_node.low[3], p_node.low[5]);
		high = uvec3(p_node.high[1], p_node.high[3], p_node.high[5]);
	}
	vec3 origin = p_node.origin_slack.xyz;
	vec3 grid_step = p_node.step_mask.xyz;
	vec3 low_corner = origin + vec3((low >> shift) & 0xFFu) * grid_step;
	vec3 high_corner = origin + vec3((high >> shift) & 0xFFu) * grid_step;
	return TreeBox((low_corner + high_corner) * 0.5, (high_corner - low_corner) * 0.5);
}

TreeBox vgeo_get_child_box(uint p_node, uint p_child) {
	return vgeo_get_child_box_loaded(nodes.items[p_node], p_child);
}

bool vgeo_box_in_frustum(TreeBox p_box, float p_slack) {
	for (int i = 0; i < 6; i++) {
		if (dot(hiz_ubo.frustum[i].xyz, p_box.center) + hiz_ubo.frustum[i].w + dot(abs(hiz_ubo.frustum[i].xyz), p_box.extents) < -p_slack) {
			return false;
		}
	}
	return true;
}

bool vgeo_project_box(mat4 p_view_proj, TreeBox p_box, out vec2 r_min, out vec2 r_max, out float r_nearest_z) {
	r_min = vec2(1e9);
	r_max = vec2(-1e9);
	r_nearest_z = 0.0;
	vec4 center = p_view_proj * vec4(p_box.center, 1.0);
	vec4 dx = p_view_proj[0] * p_box.extents.x;
	vec4 dy = p_view_proj[1] * p_box.extents.y;
	vec4 dz = p_view_proj[2] * p_box.extents.z;
	vec4 mx = center - dx;
	vec4 px = center + dx;
	vec4 xy[4] = vec4[4](mx - dy, px - dy, mx + dy, px + dy);
	for (int i = 0; i < 4; i++) {
		vec4 c0 = xy[i] - dz;
		if (c0.w <= 1e-4) {
			return false;
		}
		vec3 ndc0 = c0.xyz * (1.0 / c0.w);
		r_min = min(r_min, ndc0.xy);
		r_max = max(r_max, ndc0.xy);
		r_nearest_z = max(r_nearest_z, ndc0.z);

		vec4 c1 = xy[i] + dz;
		if (c1.w <= 1e-4) {
			return false;
		}
		vec3 ndc1 = c1.xyz * (1.0 / c1.w);
		r_min = min(r_min, ndc1.xy);
		r_max = max(r_max, ndc1.xy);
		r_nearest_z = max(r_nearest_z, ndc1.z);
	}
	r_min = r_min * 0.5 + 0.5;
	r_max = r_max * 0.5 + 0.5;
	return true;
}

bool vgeo_box_misses_all_pixels(TreeBox p_box) {
	const float LARGEST_PIXELS = 1.5;
	const float MARGIN_PIXELS = 0.0625;
	float size = length(p_box.extents);
	float nearest = length(p_box.center - params.camera_pos) - size;
	if (nearest <= 0.0 || 2.0 * size * params.proj_scale_y > nearest * LARGEST_PIXELS) {
		return false;
	}
	vec2 uv_min;
	vec2 uv_max;
	float nearest_z;
	if (!vgeo_project_box(params.view_proj, p_box, uv_min, uv_max, nearest_z)) {
		return false;
	}
	vec2 first = ceil(uv_min * params.viewport_size - 0.5 - MARGIN_PIXELS);
	vec2 last = uv_max * params.viewport_size - 0.5 + MARGIN_PIXELS;
	return any(greaterThan(first, last));
}

bool vgeo_box_is_hidden(TreeBox p_box) {
	if (hiz_ubo.size_mips.z < 0.5) {
		return false;
	}
	vec2 uv_min;
	vec2 uv_max;
	float nearest_z;
	if (!vgeo_project_box(hiz_ubo.view_proj, p_box, uv_min, uv_max, nearest_z) || nearest_z >= 1.0) {
		return false;
	}
	uv_min = clamp(uv_min, vec2(0.0), vec2(1.0));
	uv_max = clamp(uv_max, vec2(0.0), vec2(1.0));
	vec2 rect_px = (uv_max - uv_min) * hiz_ubo.size_mips.xy;
	float mip = max(ceil(log2(max(max(rect_px.x, rect_px.y), 1.0))), hiz_ubo.size_mips.w);
	if (mip > hiz_ubo.size_mips.z - 1.0) {
		return false;
	}
	float farthest = min(
			min(textureLod(hiz_pyramid, uv_min, mip).g, textureLod(hiz_pyramid, vec2(uv_max.x, uv_min.y), mip).g),
			min(textureLod(hiz_pyramid, vec2(uv_min.x, uv_max.y), mip).g, textureLod(hiz_pyramid, uv_max, mip).g));
	return nearest_z < farthest * 0.9999;
}

void vgeo_count_dispatch_range(uint p_first, uint p_end, bool p_refused) {
	if (p_end <= p_first) {
		return;
	}
	uint groups = ((p_end + 63u) >> 6u) - ((p_first + 63u) >> 6u);
	if (groups == 0u) {
		return;
	}
	if (p_refused) {
		atomicAdd(refused_dispatch.x, groups);
	} else {
		atomicAdd(passed_dispatch.x, groups);
	}
}

void vgeo_queue_nodes(uint p_look, uint p_child_base, uint p_mask, uint p_count, bool p_refused) {
	if (p_count == 0u) {
		return;
	}
	uint queue_look = p_refused ? 1u : p_look;
	uint base = atomicAdd(state.counts[(queue_look << 3u) + params.level - 1u], p_count);
	vgeo_count_dispatch_range(base, base + p_count, p_refused);
	uint dst_base = queue_look * params.queue_stride + params.child_from + base;
	uint tag = p_refused ? TREE_TEST_AGAIN : 0u;
	uint m = p_mask;
	uint off = 0u;
	while (m != 0u) {
		uint c = uint(findLSB(m));
		m &= m - 1u;
		queue.items[dst_base + off] = (p_child_base + c) | tag;
		off++;
	}
}

void vgeo_list_copies(uint p_look, uint p_place_base, uint p_mask, uint p_count, bool p_refused) {
	if (p_count == 0u) {
		return;
	}
	bool is_first_list = p_look == 0u && !p_refused;
	uint base = atomicAdd(counters.values[is_first_list ? COUNTER_LISTED_OBJECTS : COUNTER_HIDDEN_OBJECTS], p_count);
	uint write_end = min(base + p_count, params.max_copies);
	if (base >= write_end) {
		return;
	}
	vgeo_count_dispatch_range(base, write_end, p_refused);
	uint dst_base = (is_first_list ? params.max_copies : 0u) + base;
	uint m = p_mask;
	uint off = 0u;
	while (m != 0u && base + off < write_end) {
		uint c = uint(findLSB(m));
		m &= m - 1u;
		hidden_objects.items[dst_base + off] = copies.items[p_place_base + c];
		off++;
	}
}

void vgeo_add_stat(uint p_look, uint p_stat, uint p_count) {
	if (p_count > 0u) {
		atomicAdd(state.stats[(p_look << 3u) + p_stat], p_count);
	}
}

void main() {
	uint index = gl_GlobalInvocationID.x;
	uint look = (params.flags & FLAG_SECOND_LOOK) != 0u ? 1u : 0u;
	bool collects_stats = (params.flags & FLAG_COLLECT_STATS) != 0u;
	uint node;
	if ((params.flags & FLAG_TOP_LEVEL) != 0u) {
		if (index >= params.top_node_count) {
			return;
		}
		node = params.node_from + index;
	} else {
		if (index >= state.counts[(look << 3u) + params.level]) {
			return;
		}
		uint queued = queue.items[look * params.queue_stride + params.node_from + index];
		node = queued & ~TREE_TEST_AGAIN;
		if ((queued & TREE_TEST_AGAIN) != 0u) {
			uint place = node - params.node_from;
			bool still_hidden = vgeo_box_is_hidden(vgeo_get_child_box(params.parent_from + (place >> 3u), place & 7u));
			if (collects_stats) {
				vgeo_add_stat(look, STAT_NODES_TESTED, 1u);
				vgeo_add_stat(look, STAT_NODES_HIDDEN, still_hidden ? 1u : 0u);
			}
			if (still_hidden) {
				return;
			}
		}
	}

	bool holds_copies = params.level == 0u;
	TreeNode cur_node = nodes.items[node];
	uint mask = uint(cur_node.step_mask.w) & ((1u << TREE_WIDTH) - 1u);
	float slack = cur_node.origin_slack.w;
	uint first_child = (node - params.node_from) << 3u;
	uint tested = 0u;
	uint out_of_view = 0u;
	uint too_small = 0u;
	uint hidden = 0u;
	uint hidden_queued = 0u;
	uint passed = 0u;
	uint passed_mask = 0u;
	uint hidden_mask = 0u;
	uint rem = mask;
	while (rem != 0u) {
		uint child = uint(findLSB(rem));
		rem &= rem - 1u;
		tested++;
		TreeBox box = vgeo_get_child_box_loaded(cur_node, child);
		if (!vgeo_box_in_frustum(box, slack)) {
			out_of_view++;
			continue;
		}
		if (vgeo_box_misses_all_pixels(box)) {
			too_small++;
			continue;
		}
		bool is_hidden = vgeo_box_is_hidden(box);
		if (is_hidden) {
			hidden++;
			if (look == 1u) {
				continue;
			}
			hidden_queued++;
			hidden_mask |= 1u << child;
		} else {
			passed++;
			passed_mask |= 1u << child;
		}
	}
	if (holds_copies) {
		vgeo_list_copies(look, first_child, passed_mask, passed, false);
		vgeo_list_copies(look, first_child, hidden_mask, hidden_queued, true);
	} else {
		vgeo_queue_nodes(look, params.child_from + first_child, passed_mask, passed, false);
		vgeo_queue_nodes(look, params.child_from + first_child, hidden_mask, hidden_queued, true);
	}

	if (collects_stats) {
		vgeo_add_stat(look, STAT_NODES_OPENED, 1u);
		vgeo_add_stat(look, holds_copies ? STAT_COPIES_TESTED : STAT_NODES_TESTED, tested);
		vgeo_add_stat(look, holds_copies ? STAT_COPIES_HIDDEN : STAT_NODES_HIDDEN, hidden);
		vgeo_add_stat(look, STAT_COPIES_PASSED, holds_copies ? passed : 0u);
		vgeo_add_stat(look, STAT_OUT_OF_VIEW, out_of_view);
		vgeo_add_stat(look, STAT_TOO_SMALL, too_small);
	}
}
