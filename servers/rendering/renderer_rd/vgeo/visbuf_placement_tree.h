/**************************************************************************/
/*  visbuf_placement_tree.h                                               */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "core/object/worker_thread_pool.h"
#include "core/string/ustring.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "servers/rendering/renderer_rd/shaders/vgeo/vgeo_tree_cull.glsl.gen.h"

namespace RendererRD {

class VisbufPlacementTreeData {
public:
	static constexpr uint32_t WIDTH = 8u;
	static constexpr uint32_t MAX_LEVELS = 8u;
	static constexpr uint32_t TOP_NODES = 512u;
	static constexpr uint32_t PLACEMENT_FLOATS = 16u;

	struct Copy {
		float center[3];
		float radius;
		float margin;
		uint32_t slot;
		uint32_t placement;
		uint32_t serial;
	};

	struct Box {
		float low[3];
		float high[3];
		float slack;
	};

	struct NodeGpu {
		float origin[3];
		float slack;
		float step[3];
		float mask;
		uint8_t low[3][WIDTH];
		uint8_t high[3][WIDTH];
	};

	struct CopyGpu {
		uint32_t slot;
		uint32_t placement;
	};

private:
	LocalVector<NodeGpu> nodes;
	LocalVector<Box> node_boxes;
	LocalVector<CopyGpu> copies;
	LocalVector<Box> copy_boxes;
	LocalVector<uint32_t> next_places;
	LocalVector<uint64_t> leaf_keys;
	LocalVector<uint32_t> slot_places;
	LocalVector<uint32_t> slot_serials;
	uint32_t level_from[MAX_LEVELS + 1] = {};
	uint32_t level_count = 0;
	uint32_t copy_count = 0;
	uint32_t built_count = 0;
	float key_origin[3] = {};
	float key_scale = 0.0f;

	static uint32_t _get_mask(const NodeGpu &p_node) { return uint32_t(p_node.mask); }
	uint32_t _get_parent(uint32_t p_node, uint32_t p_level) const { return level_from[p_level + 1] + (p_node - level_from[p_level]) / WIDTH; }
	uint64_t _make_key(const Copy &p_copy) const;
	void _put(uint32_t p_place, const Copy &p_copy);
	void _fit(uint32_t p_node, uint32_t p_level);
	uint32_t _find_place(const Copy &p_copy) const;

public:
	LocalVector<uint32_t> changed_nodes;
	LocalVector<uint32_t> changed_copies;

	static bool make_copy(const float *p_placement, const float p_sphere[4], uint32_t p_slot, uint32_t p_placement_index, uint32_t p_serial, Copy &r_copy);
	static Box make_box(const Copy &p_copy);

	void build(const LocalVector<Copy> &p_copies);
	bool insert(const Copy *p_copies, uint32_t p_count);
	bool remove(uint32_t p_slot);
	void clear();

	bool has(uint32_t p_slot) const { return p_slot < slot_places.size() && slot_places[p_slot] != 0u; }
	uint32_t get_serial(uint32_t p_slot) const { return slot_serials[p_slot]; }
	bool is_empty() const { return copy_count == 0u; }
	uint32_t get_copy_count() const { return copy_count; }
	uint32_t get_built_count() const { return built_count; }
	uint32_t get_level_count() const { return level_count; }
	uint32_t get_level_from(uint32_t p_level) const { return level_from[p_level]; }
	uint32_t get_level_size(uint32_t p_level) const { return level_from[p_level + 1] - level_from[p_level]; }
	const LocalVector<NodeGpu> &get_nodes() const { return nodes; }
	const LocalVector<CopyGpu> &get_copies() const { return copies; }
	bool has_child(uint32_t p_node, uint32_t p_child) const { return (_get_mask(nodes[p_node]) & (1u << p_child)) != 0u; }
	Box get_child_box(uint32_t p_node, uint32_t p_child) const;
};

static_assert(sizeof(VisbufPlacementTreeData::NodeGpu) == 80, "VisbufPlacementTreeData::NodeGpu must be 80 bytes for std430.");
static_assert(sizeof(VisbufPlacementTreeData::CopyGpu) == 8, "VisbufPlacementTreeData::CopyGpu must be 8 bytes for std430.");

class VisbufPlacementTreeState {
public:
	using Copy = VisbufPlacementTreeData::Copy;

	static constexpr uint32_t MAX_INSERTS = 256u;

	struct Change {
		uint32_t slot;
		uint32_t serial;
		uint32_t first_copy;
		uint32_t copy_count;
	};

	struct Job {
		LocalVector<Change> changes;
		LocalVector<Copy> copies;
		LocalVector<Copy> all_copies;
		LocalVector<uint32_t> slot_serials;
		VisbufPlacementTreeData tree;
		uint64_t build_usec = 0;

		void run();
	};

private:
	struct Placement {
		float values[VisbufPlacementTreeData::PLACEMENT_FLOATS];
	};

	struct Slot {
		uint32_t serial = 0;
		uint32_t outside_at = UINT32_MAX;
		bool is_live = false;
		bool fits = false;
	};

	struct KeptChange {
		uint32_t slot;
		uint32_t serial;
		uint32_t placement_from;
		uint32_t placement_count;
		float sphere[4];
	};

	LocalVector<Placement> placements;
	LocalVector<Slot> slots;
	LocalVector<KeptChange> kept_changes;
	LocalVector<Change> changes;
	LocalVector<Copy> copies;
	LocalVector<uint32_t> outside;
	uint32_t waiting_count = 0;
	uint32_t last_serial = 0;
	uint32_t inserts_left = 0;
	VisbufPlacementTreeData tree;

	void _add_outside(uint32_t p_slot);
	void _remove_outside(uint32_t p_slot);
	bool _insert(const Change &p_change);

public:
	bool outside_changed = false;

	void note_placements(uint32_t p_from, const void *p_placements, uint32_t p_count);
	void keep(uint32_t p_slot, const float *p_sphere, uint32_t p_placement_from, uint32_t p_placement_count);
	void release(uint32_t p_slot);
	void resolve_changes();
	void start_job(Job &r_job);
	void finish_job(Job &r_job);

	VisbufPlacementTreeData &get_tree() { return tree; }
	const LocalVector<uint32_t> &get_outside() const { return outside; }
	uint32_t get_waiting_count() const { return waiting_count; }
	uint32_t get_change_count() const { return changes.size(); }
};

class VisbufPlacementTree {
public:
	struct CullInputs {
		RID view_ubo;
		RID pyramid;
		RID pyramid_sampler;
		RID counters_buffer;
		RID hidden_objects_buffer;
		RID hidden_objects_dispatch_buffer;
		const float *view_proj = nullptr;
		float viewport_size[2] = {};
		float proj_scale_y = 1.0f;
		float camera_pos[3] = {};
		uint32_t max_copies = 0;
		bool collects_stats = false;
	};

private:
	static constexpr uint32_t MAX_OUTSIDE = 16384u;
	static constexpr uint32_t MANY_WAITING = 1024u;
	static constexpr uint32_t MANY_CHANGES = 4096u;
	static constexpr uint64_t SHORT_WAIT_USEC = 100000u;
	static constexpr uint64_t LONG_WAIT_USEC = 1000000u;
	static constexpr uint32_t UPLOAD_BYTES = 1048576u;
	static constexpr uint32_t STAT_COUNT = 8u;
	static constexpr uint32_t STATE_COUNT = 2u * VisbufPlacementTreeData::MAX_LEVELS + 2u * STAT_COUNT;

	struct PushConstant {
		float view_proj[16];
		float viewport_size[2];
		float proj_scale_y;
		uint32_t flags;
		float camera_pos[3];
		uint32_t top_node_count;
		uint32_t level;
		uint32_t node_from;
		uint32_t child_from;
		uint32_t parent_from;
		uint32_t queue_stride;
		uint32_t max_copies;
		uint32_t pad0;
		uint32_t pad1;
	};
	static_assert(sizeof(PushConstant) == 128, "The push constant must fit 128 bytes.");

	struct TreeBuffers {
		RID nodes;
		RID copies;
		uint32_t node_capacity = 0;
		uint32_t copy_capacity = 0;
	};

	VisbufPlacementTreeState state;
	VisbufPlacementTreeState::Job job;
	WorkerThreadPool::TaskID job_task = WorkerThreadPool::INVALID_TASK_ID;
	uint64_t job_started_usec = 0;
	uint32_t builds = 0;
	uint64_t last_build_usec = 0;
	bool is_uploading = false;
	uint32_t uploaded_nodes = 0;
	uint32_t uploaded_copies = 0;
	String collected_state;

	VgeoTreeCullShaderRD shader;
	RID shader_version;
	RID pipeline;
	TreeBuffers buffers[2];
	uint32_t front = 0;
	RID queue_buffer;
	uint32_t queue_capacity = 0;
	RID state_buffer;
	RID level_dispatch_buffers[2][VisbufPlacementTreeData::MAX_LEVELS];
	RID listed_dispatch_buffer;

	static void _run_job(void *p_job);
	bool _upload_part();
	bool _upload_changes();
	void _start_job_when_needed();
	String _describe_state();

public:
	VisbufPlacementTree();
	~VisbufPlacementTree();

	void note_placements(uint32_t p_from, const void *p_placements, uint32_t p_count) { state.note_placements(p_from, p_placements, p_count); }
	void keep(uint32_t p_slot, const float *p_sphere, uint32_t p_placement_from, uint32_t p_placement_count) { state.keep(p_slot, p_sphere, p_placement_from, p_placement_count); }
	void release(uint32_t p_slot) { state.release(p_slot); }
	const LocalVector<uint32_t> &get_outside() const { return state.get_outside(); }
	bool take_outside_changed();
	RID get_listed_dispatch_buffer() const { return listed_dispatch_buffer; }

	bool prepare();
	void cull(const CullInputs &p_inputs, bool p_second_look);
	void print_stats();
};

} // namespace RendererRD
