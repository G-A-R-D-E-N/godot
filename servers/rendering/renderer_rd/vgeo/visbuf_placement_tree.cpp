/**************************************************************************/
/*  visbuf_placement_tree.cpp                                             */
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

#include "visbuf_placement_tree.h"

#include "core/math/math_funcs.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"

#include <cstring>

using namespace RendererRD;

static uint64_t _spread_bits(uint64_t p_value) {
	uint64_t x = p_value & 0x1fffffu;
	x = (x | (x << 32)) & 0x1f00000000ffffu;
	x = (x | (x << 16)) & 0x1f0000ff0000ffu;
	x = (x | (x << 8)) & 0x100f00f00f00f00fu;
	x = (x | (x << 4)) & 0x10c30c30c30c30c3u;
	x = (x | (x << 2)) & 0x1249249249249249u;
	return x;
}

static void _grow_box(VisbufPlacementTreeData::Box &r_box, const VisbufPlacementTreeData::Box &p_other) {
	for (int axis = 0; axis < 3; axis++) {
		r_box.low[axis] = MIN(r_box.low[axis], p_other.low[axis]);
		r_box.high[axis] = MAX(r_box.high[axis], p_other.high[axis]);
	}
	r_box.slack = MAX(r_box.slack, p_other.slack);
}

static float _get_longest_side(const VisbufPlacementTreeData::Box &p_box) {
	return MAX(p_box.high[0] - p_box.low[0], MAX(p_box.high[1] - p_box.low[1], p_box.high[2] - p_box.low[2]));
}

bool VisbufPlacementTreeData::make_copy(const float *p_placement, const float p_sphere[4], uint32_t p_slot, uint32_t p_placement_index, uint32_t p_serial, Copy &r_copy) {
	const float scale = Math::abs(p_placement[15]);
	float largest = (Math::abs(p_sphere[0]) + Math::abs(p_sphere[1]) + Math::abs(p_sphere[2])) * scale;
	bool is_finite = true;
	for (int axis = 0; axis < 3; axis++) {
		const float *row = p_placement + axis * 4;
		r_copy.center[axis] = row[0] * p_sphere[0] + row[1] * p_sphere[1] + row[2] * p_sphere[2] + row[3];
		largest = MAX(largest, Math::abs(row[3]));
		is_finite = is_finite && Math::is_finite(r_copy.center[axis]);
	}
	r_copy.radius = p_sphere[3] * scale;
	r_copy.margin = (largest + r_copy.radius) * 2e-6f + 1e-5f;
	r_copy.slot = p_slot;
	r_copy.placement = p_placement_index;
	r_copy.serial = p_serial;
	return is_finite && Math::is_finite(r_copy.margin) && r_copy.radius >= 0.0f;
}

VisbufPlacementTreeData::Box VisbufPlacementTreeData::make_box(const Copy &p_copy) {
	Box box;
	const float reach = p_copy.radius + p_copy.margin;
	for (int axis = 0; axis < 3; axis++) {
		box.low[axis] = p_copy.center[axis] - reach;
		box.high[axis] = p_copy.center[axis] + reach;
	}
	box.slack = p_copy.radius * 0.25f + 1.0f;
	return box;
}

uint64_t VisbufPlacementTreeData::_make_key(const Copy &p_copy) const {
	uint64_t key = 0;
	for (int axis = 0; axis < 3; axis++) {
		const float cell = CLAMP((p_copy.center[axis] - key_origin[axis]) * key_scale, 0.0f, 65535.0f);
		key |= _spread_bits(uint64_t(cell)) << axis;
	}
	const uint64_t size_class = p_copy.radius < 8.0f ? 0u : (p_copy.radius < 32.0f ? 1u : (p_copy.radius < 128.0f ? 2u : 3u));
	return key | (size_class << 48);
}

void VisbufPlacementTreeData::_put(uint32_t p_place, const Copy &p_copy) {
	copies[p_place] = { p_copy.slot, p_copy.placement };
	copy_boxes[p_place] = make_box(p_copy);
	if (slot_places.size() <= p_copy.slot) {
		slot_places.resize_initialized(p_copy.slot + 1u);
		slot_serials.resize_initialized(p_copy.slot + 1u);
	}
	next_places[p_place] = slot_places[p_copy.slot];
	slot_places[p_copy.slot] = p_place + 1u;
	slot_serials[p_copy.slot] = p_copy.serial;
	NodeGpu &leaf = nodes[p_place / WIDTH];
	leaf.mask = float(_get_mask(leaf) | (1u << (p_place % WIDTH)));
	copy_count++;
}

void VisbufPlacementTreeData::_fit(uint32_t p_node, uint32_t p_level) {
	NodeGpu &node = nodes[p_node];
	uint32_t first = (p_node - level_from[p_level]) * WIDTH;
	const Box *boxes = copy_boxes.ptr();
	uint32_t mask = _get_mask(node);
	if (p_level > 0u) {
		first += level_from[p_level - 1u];
		boxes = node_boxes.ptr();
		mask = 0;
		for (uint32_t child = 0; child < WIDTH && first + child < level_from[p_level]; child++) {
			mask |= _get_mask(nodes[first + child]) != 0u ? 1u << child : 0u;
		}
		node.mask = float(mask);
	}
	if (mask == 0u) {
		return;
	}
	Box whole = {};
	bool has_box = false;
	for (uint32_t child = 0; child < WIDTH; child++) {
		if ((mask & (1u << child)) == 0u) {
			continue;
		}
		if (has_box) {
			_grow_box(whole, boxes[first + child]);
		} else {
			whole = boxes[first + child];
			has_box = true;
		}
	}
	node_boxes[p_node] = whole;
	node.slack = whole.slack;
	for (int axis = 0; axis < 3; axis++) {
		const float origin = whole.low[axis];
		const float extent = whole.high[axis] - origin;
		float step = 0.0f;
		if (extent > 0.0f) {
			float rounding = MAX(Math::abs(origin), Math::abs(whole.high[axis])) * 2.4e-7f + extent * 1e-6f;
			step = (extent + rounding) / 255.0f;
			while (origin + 255.0f * step < whole.high[axis]) {
				rounding *= 2.0f;
				step = (extent + rounding) / 255.0f;
			}
		}
		node.origin[axis] = origin;
		node.step[axis] = step;
		for (uint32_t child = 0; child < WIDTH; child++) {
			int low = 0;
			int high = 0;
			if ((mask & (1u << child)) != 0u && step > 0.0f) {
				const Box &box = boxes[first + child];
				low = int(CLAMP(Math::floor((box.low[axis] - origin) / step), 0.0f, 255.0f));
				while (low > 0 && origin + float(low) * step > box.low[axis]) {
					low--;
				}
				high = int(CLAMP(Math::ceil((box.high[axis] - origin) / step), 0.0f, 255.0f));
				while (high < 255 && origin + float(high) * step < box.high[axis]) {
					high++;
				}
			}
			node.low[axis][child] = uint8_t(low);
			node.high[axis][child] = uint8_t(high);
		}
	}
}

void VisbufPlacementTreeData::build(const LocalVector<Copy> &p_copies) {
	clear();
	const uint32_t count = p_copies.size();
	if (count == 0u) {
		return;
	}
	float highest[3];
	for (int axis = 0; axis < 3; axis++) {
		key_origin[axis] = p_copies[0].center[axis];
		highest[axis] = p_copies[0].center[axis];
	}
	for (const Copy &copy : p_copies) {
		for (int axis = 0; axis < 3; axis++) {
			key_origin[axis] = MIN(key_origin[axis], copy.center[axis]);
			highest[axis] = MAX(highest[axis], copy.center[axis]);
		}
	}
	const float extent = MAX(highest[0] - key_origin[0], MAX(highest[1] - key_origin[1], highest[2] - key_origin[2]));
	key_scale = 65535.0f / MAX(extent, 1.0f);

	struct Entry {
		uint64_t key;
		uint32_t index;
		bool operator<(const Entry &p_other) const { return key != p_other.key ? key < p_other.key : index < p_other.index; }
	};
	LocalVector<Entry> order;
	order.resize(count);
	for (uint32_t i = 0; i < count; i++) {
		order[i] = { _make_key(p_copies[i]), i };
	}
	order.sort();

	const uint32_t leaf_count = (count + WIDTH - 1u) / WIDTH;
	uint32_t level_size = leaf_count;
	while (true) {
		level_from[level_count + 1u] = level_from[level_count] + level_size;
		level_count++;
		if (level_size <= TOP_NODES || level_count == MAX_LEVELS) {
			break;
		}
		level_size = (level_size + WIDTH - 1u) / WIDTH;
	}
	nodes.resize_initialized(level_from[level_count]);
	node_boxes.resize_initialized(level_from[level_count]);
	copies.resize_initialized(leaf_count * WIDTH);
	copy_boxes.resize_initialized(leaf_count * WIDTH);
	next_places.resize_initialized(leaf_count * WIDTH);
	leaf_keys.resize(leaf_count);
	for (uint32_t i = 0; i < count; i++) {
		if (i % WIDTH == 0u) {
			leaf_keys[i / WIDTH] = order[i].key;
		}
		_put(i, p_copies[order[i].index]);
	}
	for (uint32_t level = 0; level < level_count; level++) {
		for (uint32_t node = level_from[level]; node < level_from[level + 1u]; node++) {
			_fit(node, level);
		}
	}
	built_count = count;
}

uint32_t VisbufPlacementTreeData::_find_place(const Copy &p_copy) const {
	const uint64_t key = _make_key(p_copy);
	uint32_t low = 0;
	uint32_t high = leaf_keys.size();
	while (low < high) {
		const uint32_t middle = (low + high) / 2u;
		if (leaf_keys[middle] <= key) {
			low = middle + 1u;
		} else {
			high = middle;
		}
	}
	const int64_t nearest = low > 0u ? int64_t(low) - 1 : 0;
	const Box box = make_box(p_copy);
	for (const int64_t offset : { 0, 1, -1, 2, -2 }) {
		const int64_t leaf = nearest + offset;
		if (leaf < 0 || leaf >= int64_t(leaf_keys.size())) {
			continue;
		}
		const uint32_t mask = _get_mask(nodes[uint32_t(leaf)]);
		if (mask == 0xFFu) {
			continue;
		}
		if (mask != 0u) {
			Box grown = node_boxes[uint32_t(leaf)];
			const float limit = 2.0f * (_get_longest_side(grown) + _get_longest_side(box));
			_grow_box(grown, box);
			if (_get_longest_side(grown) > limit) {
				continue;
			}
		}
		for (uint32_t child = 0; child < WIDTH; child++) {
			if ((mask & (1u << child)) == 0u) {
				return uint32_t(leaf) * WIDTH + child;
			}
		}
	}
	return UINT32_MAX;
}

bool VisbufPlacementTreeData::insert(const Copy *p_copies, uint32_t p_count) {
	if (nodes.is_empty() || p_count == 0u || has(p_copies[0].slot)) {
		return false;
	}
	for (uint32_t i = 0; i < p_count; i++) {
		const uint32_t place = _find_place(p_copies[i]);
		if (place == UINT32_MAX) {
			remove(p_copies[0].slot);
			return false;
		}
		_put(place, p_copies[i]);
		changed_copies.push_back(place);
		uint32_t node = place / WIDTH;
		for (uint32_t level = 0; level < level_count; level++) {
			_fit(node, level);
			changed_nodes.push_back(node);
			if (level + 1u < level_count) {
				node = _get_parent(node, level);
			}
		}
	}
	return true;
}

bool VisbufPlacementTreeData::remove(uint32_t p_slot) {
	if (!has(p_slot)) {
		return false;
	}
	for (uint32_t next = slot_places[p_slot]; next != 0u; next = next_places[next - 1u]) {
		uint32_t node = (next - 1u) / WIDTH;
		uint32_t child = (next - 1u) % WIDTH;
		for (uint32_t level = 0; level < level_count; level++) {
			const uint32_t mask = _get_mask(nodes[node]) & ~(1u << child);
			nodes[node].mask = float(mask);
			changed_nodes.push_back(node);
			if (mask != 0u || level + 1u == level_count) {
				break;
			}
			child = (node - level_from[level]) % WIDTH;
			node = _get_parent(node, level);
		}
		copy_count--;
	}
	slot_places[p_slot] = 0u;
	return true;
}

void VisbufPlacementTreeData::clear() {
	nodes.clear();
	node_boxes.clear();
	copies.clear();
	copy_boxes.clear();
	next_places.clear();
	leaf_keys.clear();
	slot_places.clear();
	slot_serials.clear();
	changed_nodes.clear();
	changed_copies.clear();
	memset(level_from, 0, sizeof(level_from));
	level_count = 0;
	copy_count = 0;
	built_count = 0;
}

VisbufPlacementTreeData::Box VisbufPlacementTreeData::get_child_box(uint32_t p_node, uint32_t p_child) const {
	const NodeGpu &node = nodes[p_node];
	Box box;
	for (int axis = 0; axis < 3; axis++) {
		box.low[axis] = node.origin[axis] + float(node.low[axis][p_child]) * node.step[axis];
		box.high[axis] = node.origin[axis] + float(node.high[axis][p_child]) * node.step[axis];
	}
	box.slack = node.slack;
	return box;
}

void VisbufPlacementTreeState::Job::run() {
	const uint64_t start_usec = OS::get_singleton()->get_ticks_usec();
	for (const Change &change : changes) {
		if (slot_serials.size() <= change.slot) {
			slot_serials.resize_initialized(change.slot + 1u);
		}
		slot_serials[change.slot] = change.serial;
	}
	for (const Copy &copy : copies) {
		all_copies.push_back(copy);
	}
	uint32_t kept = 0;
	for (uint32_t i = 0; i < all_copies.size(); i++) {
		if (slot_serials[all_copies[i].slot] == all_copies[i].serial) {
			all_copies[kept++] = all_copies[i];
		}
	}
	all_copies.resize(kept);
	changes.clear();
	copies.clear();
	tree.build(all_copies);
	build_usec = OS::get_singleton()->get_ticks_usec() - start_usec;
}

void VisbufPlacementTreeState::note_placements(uint32_t p_from, const void *p_placements, uint32_t p_count) {
	if (placements.size() < p_from + p_count) {
		placements.resize_initialized(p_from + p_count);
	}
	memcpy(placements.ptr() + p_from, p_placements, p_count * sizeof(Placement));
}

void VisbufPlacementTreeState::_add_outside(uint32_t p_slot) {
	Slot &slot = slots[p_slot];
	if (slot.outside_at != UINT32_MAX) {
		return;
	}
	slot.outside_at = outside.size();
	outside.push_back(p_slot);
	waiting_count += slot.fits ? 1u : 0u;
	outside_changed = true;
}

void VisbufPlacementTreeState::_remove_outside(uint32_t p_slot) {
	Slot &slot = slots[p_slot];
	if (slot.outside_at == UINT32_MAX) {
		return;
	}
	const uint32_t last = outside[outside.size() - 1u];
	outside[slot.outside_at] = last;
	slots[last].outside_at = slot.outside_at;
	outside.resize(outside.size() - 1u);
	slot.outside_at = UINT32_MAX;
	waiting_count -= slot.fits ? 1u : 0u;
	outside_changed = true;
}

bool VisbufPlacementTreeState::_insert(const Change &p_change) {
	if (p_change.copy_count == 0u || p_change.copy_count > inserts_left) {
		return false;
	}
	inserts_left -= p_change.copy_count;
	return tree.insert(copies.ptr() + p_change.first_copy, p_change.copy_count);
}

void VisbufPlacementTreeState::keep(uint32_t p_slot, const float *p_sphere, uint32_t p_placement_from, uint32_t p_placement_count) {
	if (slots.size() <= p_slot) {
		slots.resize(p_slot + 1u);
	}
	Slot &slot = slots[p_slot];
	slot.serial = ++last_serial;
	slot.is_live = true;
	slot.fits = p_sphere != nullptr;
	KeptChange change = { p_slot, slot.serial, p_placement_from, p_placement_count, {} };
	if (p_sphere) {
		memcpy(change.sphere, p_sphere, sizeof(change.sphere));
	}
	kept_changes.push_back(change);
}

void VisbufPlacementTreeState::release(uint32_t p_slot) {
	ERR_FAIL_UNSIGNED_INDEX(p_slot, slots.size());
	_remove_outside(p_slot);
	tree.remove(p_slot);
	Slot &slot = slots[p_slot];
	slot.serial = ++last_serial;
	slot.is_live = false;
	slot.fits = false;
	kept_changes.push_back({ p_slot, slot.serial, 0u, 0u, {} });
}

void VisbufPlacementTreeState::resolve_changes() {
	inserts_left = MAX_INSERTS;
	for (const KeptChange &kept : kept_changes) {
		Slot &slot = slots[kept.slot];
		if (slot.serial != kept.serial) {
			continue;
		}
		Change change = { kept.slot, kept.serial, copies.size(), 0u };
		slot.fits = slot.fits && kept.placement_from + kept.placement_count <= placements.size();
		for (uint32_t i = 0; i < kept.placement_count && slot.fits; i++) {
			Copy copy;
			slot.fits = VisbufPlacementTreeData::make_copy(placements[kept.placement_from + i].values, kept.sphere, kept.slot, kept.placement_from + i, kept.serial, copy);
			copies.push_back(copy);
		}
		if (slot.fits) {
			change.copy_count = kept.placement_count;
		} else {
			copies.resize(change.first_copy);
		}
		changes.push_back(change);
		if (slot.is_live && !_insert(change)) {
			_add_outside(kept.slot);
		}
	}
	kept_changes.clear();
	if (tree.is_empty()) {
		tree.clear();
	}
}

void VisbufPlacementTreeState::start_job(Job &r_job) {
	r_job.changes = std::move(changes);
	r_job.copies = std::move(copies);
}

void VisbufPlacementTreeState::finish_job(Job &r_job) {
	resolve_changes();
	tree = std::move(r_job.tree);
	r_job.tree.clear();
	for (uint32_t i = outside.size(); i > 0u; i--) {
		const uint32_t slot = outside[i - 1u];
		if (tree.has(slot) && tree.get_serial(slot) == slots[slot].serial) {
			_remove_outside(slot);
		}
	}
	inserts_left = MAX_INSERTS;
	for (const Change &change : changes) {
		const Slot &slot = slots[change.slot];
		if (tree.has(change.slot) && tree.get_serial(change.slot) != slot.serial) {
			tree.remove(change.slot);
		}
		if (!slot.is_live || slot.serial != change.serial) {
			continue;
		}
		if (_insert(change)) {
			_remove_outside(change.slot);
		} else {
			_add_outside(change.slot);
		}
	}
}

VisbufPlacementTree::VisbufPlacementTree() {
	RD *rd = RD::get_singleton();
	Vector<String> modes;
	modes.push_back("\n");
	shader.initialize(modes);
	shader_version = shader.version_create();
	pipeline = rd->compute_pipeline_create(shader.version_get_shader(shader_version, 0));
	state_buffer = rd->storage_buffer_create(STATE_COUNT * sizeof(uint32_t));
	const uint32_t dispatch_size = 4u * sizeof(uint32_t);
	for (int look = 0; look < 2; look++) {
		for (RID &buffer : level_dispatch_buffers[look]) {
			buffer = rd->storage_buffer_create(dispatch_size, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
		}
	}
	listed_dispatch_buffer = rd->storage_buffer_create(dispatch_size, {}, RD::STORAGE_BUFFER_USAGE_DISPATCH_INDIRECT);
}

VisbufPlacementTree::~VisbufPlacementTree() {
	if (job_task != WorkerThreadPool::INVALID_TASK_ID) {
		WorkerThreadPool::get_singleton()->wait_for_task_completion(job_task);
	}
	RD *rd = RD::get_singleton();
	if (!rd) {
		return;
	}
	for (int look = 0; look < 2; look++) {
		for (const RID &buffer : level_dispatch_buffers[look]) {
			rd->free_rid(buffer);
		}
	}
	for (const RID &buffer : { listed_dispatch_buffer, state_buffer, queue_buffer, buffers[0].nodes, buffers[0].copies, buffers[1].nodes, buffers[1].copies }) {
		if (buffer.is_valid()) {
			rd->free_rid(buffer);
		}
	}
	shader.version_free(shader_version);
}

void VisbufPlacementTree::_run_job(void *p_job) {
	static_cast<VisbufPlacementTreeState::Job *>(p_job)->run();
}

bool VisbufPlacementTree::take_outside_changed() {
	const bool changed = state.outside_changed;
	state.outside_changed = false;
	return changed;
}

bool VisbufPlacementTree::_upload_part() {
	const LocalVector<VisbufPlacementTreeData::NodeGpu> &nodes = job.tree.get_nodes();
	const LocalVector<VisbufPlacementTreeData::CopyGpu> &copies = job.tree.get_copies();
	constexpr uint32_t node_size = sizeof(VisbufPlacementTreeData::NodeGpu);
	constexpr uint32_t copy_size = sizeof(VisbufPlacementTreeData::CopyGpu);
	TreeBuffers &back = buffers[front ^ 1u];
	if (!VisbufGeometryPool::ensure_gpu_buffer(back.nodes, back.node_capacity, nodes.size(), node_size, 32768u) ||
			!VisbufGeometryPool::ensure_gpu_buffer(back.copies, back.copy_capacity, copies.size(), copy_size, 262144u) ||
			!VisbufGeometryPool::ensure_gpu_buffer(queue_buffer, queue_capacity, nodes.size() * 2u, sizeof(uint32_t), 65536u)) {
		return false;
	}
	RD *rd = RD::get_singleton();
	const uint32_t node_part = MIN(nodes.size() - uploaded_nodes, UPLOAD_BYTES / node_size);
	if (node_part > 0u) {
		rd->buffer_update(back.nodes, uploaded_nodes * node_size, node_part * node_size, nodes.ptr() + uploaded_nodes);
		uploaded_nodes += node_part;
	}
	const uint32_t copy_part = MIN(copies.size() - uploaded_copies, (UPLOAD_BYTES - node_part * node_size) / copy_size);
	if (copy_part > 0u) {
		rd->buffer_update(back.copies, uploaded_copies * copy_size, copy_part * copy_size, copies.ptr() + uploaded_copies);
		uploaded_copies += copy_part;
	}
	return uploaded_nodes == nodes.size() && uploaded_copies == copies.size();
}

template <typename T>
static void _upload_ranges(RID p_buffer, const LocalVector<T> &p_items, LocalVector<uint32_t> &r_changed) {
	r_changed.sort();
	for (uint32_t i = 0; i < r_changed.size();) {
		const uint32_t from = r_changed[i];
		uint32_t to = from;
		while (i < r_changed.size() && r_changed[i] <= to + 16u) {
			to = r_changed[i++];
		}
		RD::get_singleton()->buffer_update(p_buffer, from * uint32_t(sizeof(T)), (to - from + 1u) * uint32_t(sizeof(T)), p_items.ptr() + from);
	}
	r_changed.clear();
}

bool VisbufPlacementTree::_upload_changes() {
	VisbufPlacementTreeData &tree = state.get_tree();
	if (tree.is_empty()) {
		return false;
	}
	_upload_ranges(buffers[front].nodes, tree.get_nodes(), tree.changed_nodes);
	_upload_ranges(buffers[front].copies, tree.get_copies(), tree.changed_copies);
	return true;
}

void VisbufPlacementTree::_start_job_when_needed() {
	if (job_task != WorkerThreadPool::INVALID_TASK_ID || is_uploading) {
		return;
	}
	const VisbufPlacementTreeData &tree = state.get_tree();
	const uint32_t waiting = state.get_waiting_count();
	const bool is_thin = tree.get_copy_count() < tree.get_built_count() / 4u * 3u;
	const bool is_urgent = waiting >= MANY_WAITING || state.get_change_count() >= MANY_CHANGES || (tree.is_empty() && waiting > 0u);
	if (!is_urgent && !is_thin && waiting == 0u) {
		return;
	}
	const uint64_t now_usec = OS::get_singleton()->get_ticks_usec();
	if (job_started_usec != 0u && now_usec - job_started_usec < (is_urgent ? SHORT_WAIT_USEC : LONG_WAIT_USEC)) {
		return;
	}
	job_started_usec = now_usec;
	state.start_job(job);
	job_task = WorkerThreadPool::get_singleton()->add_native_task(&_run_job, &job, false, "VisbufPlacementTreeBuild");
}

bool VisbufPlacementTree::prepare() {
	state.resolve_changes();
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (job_task != WorkerThreadPool::INVALID_TASK_ID && pool->is_task_completed(job_task)) {
		pool->wait_for_task_completion(job_task);
		job_task = WorkerThreadPool::INVALID_TASK_ID;
		is_uploading = true;
		uploaded_nodes = 0;
		uploaded_copies = 0;
		last_build_usec = job.build_usec;
		builds++;
	}
	if (is_uploading && _upload_part()) {
		is_uploading = false;
		state.finish_job(job);
		front ^= 1u;
	}
	const bool is_usable = _upload_changes() && state.get_outside().size() <= MAX_OUTSIDE;
	_start_job_when_needed();
	return is_usable;
}

void VisbufPlacementTree::cull(const CullInputs &p_inputs, bool p_second_look) {
	RD *rd = RD::get_singleton();
	const VisbufPlacementTreeData &tree = state.get_tree();
	const uint32_t top = tree.get_level_count() - 1u;
	if (!p_second_look) {
		const uint32_t no_groups[4] = { 0u, 1u, 1u, 0u };
		for (int look = 0; look < 2; look++) {
			for (uint32_t level = 0; level < top; level++) {
				rd->buffer_update(level_dispatch_buffers[look][level], 0, sizeof(no_groups), no_groups);
			}
		}
		rd->buffer_update(listed_dispatch_buffer, 0, sizeof(no_groups), no_groups);
		rd->buffer_clear(state_buffer, 0, STATE_COUNT * sizeof(uint32_t));
		if (p_inputs.collects_stats) {
			collected_state = _describe_state();
		}
	}

	PushConstant push_constant = {};
	memcpy(push_constant.view_proj, p_inputs.view_proj, sizeof(push_constant.view_proj));
	memcpy(push_constant.viewport_size, p_inputs.viewport_size, sizeof(push_constant.viewport_size));
	memcpy(push_constant.camera_pos, p_inputs.camera_pos, sizeof(push_constant.camera_pos));
	push_constant.proj_scale_y = p_inputs.proj_scale_y;
	push_constant.queue_stride = tree.get_nodes().size();
	push_constant.max_copies = p_inputs.max_copies;

	const RID shader_rid = shader.version_get_shader(shader_version, 0);
	for (uint32_t levels_left = p_second_look ? top : top + 1u; levels_left > 0u; levels_left--) {
		const uint32_t level = levels_left - 1u;
		const bool is_top = level == top;
		push_constant.flags = (p_second_look ? 1u : 0u) | (is_top ? 2u : 0u) | (p_inputs.collects_stats ? 4u : 0u);
		push_constant.top_node_count = is_top ? tree.get_level_size(level) : 0u;
		push_constant.level = level;
		push_constant.node_from = tree.get_level_from(level);
		push_constant.child_from = level > 0u ? tree.get_level_from(level - 1u) : 0u;
		push_constant.parent_from = is_top ? 0u : tree.get_level_from(level + 1u);

		RID passed_dispatch = p_second_look ? p_inputs.hidden_objects_dispatch_buffer : listed_dispatch_buffer;
		RID refused_dispatch = p_inputs.hidden_objects_dispatch_buffer;
		if (level > 0u) {
			passed_dispatch = level_dispatch_buffers[p_second_look ? 1 : 0][level - 1u];
			refused_dispatch = level_dispatch_buffers[1][level - 1u];
		}
		const RID uniform_set = UniformSetCacheRD::get_singleton()->get_cache(shader_rid, 0,
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, buffers[front].nodes),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, buffers[front].copies),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, queue_buffer),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, state_buffer),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, p_inputs.counters_buffer),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_inputs.hidden_objects_buffer),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, passed_dispatch),
				RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, refused_dispatch),
				RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, p_inputs.view_ubo),
				RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, p_inputs.pyramid_sampler, p_inputs.pyramid));
		const RD::ComputeListID list = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(list, pipeline);
		rd->compute_list_bind_uniform_set(list, uniform_set, 0);
		rd->compute_list_set_push_constant(list, &push_constant, sizeof(push_constant));
		if (is_top) {
			rd->compute_list_dispatch(list, (push_constant.top_node_count + 63u) / 64u, 1u, 1u);
		} else {
			rd->compute_list_dispatch_indirect(list, level_dispatch_buffers[p_second_look ? 1 : 0][level], 0);
		}
		rd->compute_list_end();
	}
}

String VisbufPlacementTree::_describe_state() {
	const VisbufPlacementTreeData &tree = state.get_tree();
	return vformat("copies=%d nodes=%d levels=%d outside=%d waiting=%d builds=%d build_ms=%.2f",
			tree.get_copy_count(), tree.get_nodes().size(), tree.get_level_count(), state.get_outside().size(), state.get_waiting_count(), builds, last_build_usec / 1000.0);
}

void VisbufPlacementTree::print_stats() {
	if (collected_state.is_empty()) {
		print_line("[GARDEN_VGEO_PLACEMENT_TREE] used=0 " + _describe_state());
		return;
	}
	const String described = collected_state;
	collected_state = String();
	const Vector<uint8_t> raw = RD::get_singleton()->buffer_get_data(state_buffer, 0, STATE_COUNT * sizeof(uint32_t));
	if (raw.size() < int(STATE_COUNT * sizeof(uint32_t))) {
		return;
	}
	const uint32_t *first = reinterpret_cast<const uint32_t *>(raw.ptr()) + 2u * VisbufPlacementTreeData::MAX_LEVELS;
	const uint32_t *second = first + STAT_COUNT;
	print_line(vformat("[GARDEN_VGEO_PLACEMENT_TREE] used=1 %s nodes_opened=%d+%d nodes_tested=%d+%d nodes_hidden=%d+%d copies_tested=%d+%d copies_hidden=%d+%d copies_passed=%d+%d out_of_view=%d+%d too_small=%d+%d",
			described,
			first[0], second[0], first[1], second[1], first[2], second[2], first[3], second[3], first[4], second[4], first[5], second[5], first[6], second[6], first[7], second[7]));
}
