/**************************************************************************/
/*  visbuf_geometry_pool_steps.cpp                                        */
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

#include "visbuf_geometry_pool.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_pass.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_tree_pack.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_globals.h"

using namespace RendererRD;

struct VisbufGeometryPool::StepChange {
	VisbufGeometryPool *pool = nullptr;
	const VisbufStepsPackEntry *saved = nullptr;
	uint32_t tree = 0;
	uint32_t step = 0;
	LocalVector<PackedSurface> surfaces;
	LocalVector<SurfaceRange> ranges;
	uint64_t uploaded_bytes = 0;
	bool is_read = false;
	bool read_unrecoverable = false;
	bool is_still_wanted = true;
	bool is_uploaded = false;
	WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
};

struct VisbufGeometryPool::StepChoice {
	VisbufStepChooser chooser;
	VisbufStepChooser::View view;
	LocalVector<VisbufStepChooser::Change> changes;
	LocalVector<VisbufStepChooser::Change> queue;
	uint32_t queue_at = 0;
	LocalVector<uint32_t> trees_without_room;
	bool collects_uses = false;
	uint64_t next_usec = 0;
	uint64_t printed_usec = 0;
	WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
};

VisbufStepChooser *VisbufGeometryPool::get_step_chooser() const {
	return step_choice ? &step_choice->chooser : nullptr;
}

bool VisbufGeometryPool::collects_step_uses() const {
	return step_choice && step_choice->collects_uses;
}

void VisbufGeometryPool::_choose_steps_worker(void *p_userdata) {
	StepChoice *choice = static_cast<StepChoice *>(p_userdata);
	choice->chooser.choose(choice->view, choice->changes);
}

void VisbufGeometryPool::choose_steps(const VisbufStepChooser::View &p_view) {
	static constexpr uint64_t CHOICE_USEC = 250000u;
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	StepChoice &choice = *step_choice;
	if (choice.task_id != WorkerThreadPool::INVALID_TASK_ID) {
		if (!wtp->is_task_completed(choice.task_id)) {
			return;
		}
		wtp->wait_for_task_completion(choice.task_id);
		choice.task_id = WorkerThreadPool::INVALID_TASK_ID;
		MutexLock lock(pool_mutex);
		_use_step_choice_locked();
	}
	const uint64_t now_usec = OS::get_singleton()->get_ticks_usec();
	if (!choice.collects_uses) {
		choice.collects_uses = now_usec >= choice.next_usec;
		return;
	}
	choice.collects_uses = false;
	choice.next_usec = now_usec + CHOICE_USEC;
	choice.view = p_view;
	choice.view.now_usec = now_usec;
	choice.view.most_bytes = _get_limit_bytes() / 10u * 9u;
	{
		MutexLock lock(pool_mutex);
		choice.view.used_bytes = get_used_bytes() + waiting_bytes;
	}
	choice.task_id = wtp->add_native_task(&_choose_steps_worker, step_choice, false, "VisbufStepChoice");
	wtp->move_task_to_front(choice.task_id);
}

VisbufGeometryPool::StepTree *VisbufGeometryPool::_find_step_tree_locked(const VisbufStepChooser::Change &p_change) {
	StepTree *tree = p_change.tree < step_trees.size() ? &step_trees[p_change.tree] : nullptr;
	return tree && tree->saved && tree->saved->front == p_change.front ? tree : nullptr;
}

void VisbufGeometryPool::_use_step_choice_locked() {
	StepChoice &choice = *step_choice;
	for (uint32_t tree : choice.trees_without_room) {
		step_trees[tree].lacks_room = false;
	}
	choice.trees_without_room.clear();
	choice.queue.clear();
	choice.queue_at = 0;
	for (StepChange *under_way : step_changes) {
		under_way->is_still_wanted = under_way->step > step_trees[under_way->tree].step;
	}
	const bool is_full = choice.view.used_bytes > choice.view.most_bytes;
	for (bool takes_coarser : { is_full, !is_full }) {
		for (const VisbufStepChooser::Change &change : choice.changes) {
			StepTree *tree = _find_step_tree_locked(change);
			if (tree && change.lacks_room && !tree->lacks_room) {
				tree->lacks_room = true;
				choice.trees_without_room.push_back(change.tree);
			}
			if (tree && tree->change && change.step <= tree->change->step) {
				tree->change->is_still_wanted = true;
			}
			if (tree && (change.step != tree->step || tree->is_mixed) && (change.step <= tree->step) == takes_coarser) {
				choice.queue.push_back(change);
			}
		}
	}
	for (const StepChange *under_way : step_changes) {
		StepTree &tree = step_trees[under_way->tree];
		if (tree.change == under_way && !under_way->is_still_wanted) {
			tree.change = nullptr;
		}
	}
}

void VisbufGeometryPool::_join_step_tree_locked(const VisbufStepsPackEntry &p_saved, const VisbufStepChooser::Steps &p_steps, uint32_t p_surface_count, SurfaceRange &r_range) {
	if (const uint32_t *known = step_trees_by_front.getptr(p_saved.front)) {
		r_range.tree = *known;
		if (step_trees[r_range.tree].step != 0u) {
			step_trees[r_range.tree].step = 0u;
			step_trees[r_range.tree].is_mixed = true;
			step_choice->chooser.set_step(r_range.tree, 0u, true);
			trees_with_new_error.push_back(r_range.tree);
		}
	} else {
		if (free_step_trees.is_empty()) {
			free_step_trees.push_back(step_trees.size());
			step_trees.push_back(StepTree());
		}
		r_range.tree = free_step_trees[free_step_trees.size() - 1u];
		free_step_trees.resize(free_step_trees.size() - 1u);
		StepTree &tree = step_trees[r_range.tree];
		tree.saved = &p_saved;
		tree.steps = p_steps;
		for (uint32_t i = 0; i < p_surface_count; i++) {
			tree.offsets.push_back(UINT32_MAX);
		}
		step_trees_by_front.insert(p_saved.front, r_range.tree);
		step_choice->chooser.add_tree(r_range.tree, p_saved.front, p_steps, 0u);
	}
	step_trees[r_range.tree].offsets[r_range.tree_surface] = r_range.meshlet_offset;
}

void VisbufGeometryPool::_leave_step_tree_locked(const SurfaceRange &p_range) {
	StepTree &tree = step_trees[p_range.tree];
	tree.offsets[p_range.tree_surface] = UINT32_MAX;
	for (uint32_t offset : tree.offsets) {
		if (offset != UINT32_MAX) {
			return;
		}
	}
	step_choice->chooser.remove_tree(p_range.tree);
	step_trees_by_front.erase(tree.saved->front);
	tree = StepTree();
	free_step_trees.push_back(p_range.tree);
}

bool VisbufGeometryPool::find_step_tree(uint32_t p_meshlet_offset, VisbufStepChooser::Copies &r_copies, bool &r_lacks_room) const {
	MutexLock lock(pool_mutex);
	const SurfaceRange *range = surface_ranges.getptr(p_meshlet_offset);
	if (range == nullptr || range->tree == VisbufStepChooser::NO_TREE) {
		return false;
	}
	r_copies.tree = range->tree;
	memcpy(r_copies.sphere, range->sphere, sizeof(range->sphere));
	r_lacks_room = step_trees[range->tree].lacks_room;
	return true;
}

float VisbufGeometryPool::add_step_user(uint32_t p_meshlet_offset, void *p_surface) {
	MutexLock lock(pool_mutex);
	const SurfaceRange *range = surface_ranges.getptr(p_meshlet_offset);
	if (range == nullptr || range->tree == VisbufStepChooser::NO_TREE) {
		return 0.0f;
	}
	StepTree &tree = step_trees[range->tree];
	tree.users.push_back({ p_surface, range->tree_surface });
	return tree.steps.errors[tree.step];
}

void VisbufGeometryPool::_read_steps_worker(void *p_userdata) {
	StepChange *change = static_cast<StepChange *>(p_userdata);
	VisbufGeometryPool *pool = change->pool;
	LocalVector<uint8_t> front;
	LocalVector<uint8_t> back;
	VisbufTreeSteps::View view;
	LocalVector<VisbufCompactGeometry::Packed> surfaces;
	if (pool->shutting_down.load(std::memory_order_acquire)) {
		return;
	}
	if (!pool->tree_pack->read_front(*change->saved, front, view) || !pool->tree_pack->read_back(*change->saved, view, change->step, back)) {
		return;
	}
	if (!VisbufTreeSteps::join_steps(view, front.ptr(), back.ptr(), change->step + 1u, surfaces)) {
		change->read_unrecoverable = true;
		return;
	}
	change->surfaces.resize(surfaces.size());
	for (uint32_t i = 0; i < surfaces.size(); i++) {
		change->surfaces[i].compact = std::move(surfaces[i]);
		change->surfaces[i].key = _get_step_key(*change->saved, i, change->step);
	}
	change->is_read = true;
}

void VisbufGeometryPool::_start_step_changes_locked() {
	static constexpr uint32_t MOST_CHANGES = 16u;
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	StepChoice &choice = *step_choice;
	if (step_changes.size() >= MOST_CHANGES || choice.queue_at >= choice.queue.size()) {
		return;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	const bool before_pipelines = GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_trees_before_pipelines");
	while (step_changes.size() < MOST_CHANGES && choice.queue_at < choice.queue.size()) {
		const VisbufStepChooser::Change &wanted = choice.queue[choice.queue_at++];
		StepTree *tree = _find_step_tree_locked(wanted);
		if (!tree || tree->change || tree->read_permanently_failed || (tree->step == wanted.step && !tree->is_mixed) || frame < tree->next_retry_frame) {
			continue;
		}
		StepChange *change = memnew(StepChange);
		change->pool = this;
		change->saved = tree->saved;
		change->tree = wanted.tree;
		change->step = wanted.step;
		tree->change = change;
		step_changes.push_back(change);
		change->task_id = pool->add_native_task(&_read_steps_worker, change, false, "VisbufStepRead");
		if (before_pipelines) {
			pool->move_task_to_front(change->task_id);
		}
	}
}

bool VisbufGeometryPool::_take_step_ranges_locked(StepChange &r_change) {
	const StepTree &tree = step_trees[r_change.tree];
	r_change.ranges.resize_initialized(tree.offsets.size());
	uint32_t vertex_end = 0;
	uint32_t triangle_end = 0;
	uint32_t meshlet_end = 0;
	for (uint32_t i = 0; i < tree.offsets.size(); i++) {
		if (tree.offsets[i] == UINT32_MAX || surface_ranges[tree.offsets[i]].step == r_change.step) {
			continue;
		}
		SurfaceRange range;
		if (!_take_range_locked(r_change.surfaces[i], range)) {
			return false;
		}
		range.tree = r_change.tree;
		range.tree_surface = i;
		range.step = r_change.step;
		r_change.ranges[i] = range;
		vertex_end = MAX(vertex_end, range.vertex_offset + range.vertex_count);
		triangle_end = MAX(triangle_end, range.triangle_offset + range.triangle_bytes);
		meshlet_end = MAX(meshlet_end, range.meshlet_offset + range.meshlet_count);
	}
	return _make_buffer_room_locked(vertex_end, triangle_end, meshlet_end);
}

uint64_t VisbufGeometryPool::_upload_step_locked(StepChange &r_change, uint64_t p_budget) {
	struct Part {
		RID buffer;
		uint64_t offset;
		uint64_t size;
		const void *data;
	};
	RD *rd = RD::get_singleton();
	uint64_t part_start = 0;
	uint64_t sent_bytes = 0;
	for (uint32_t i = 0; i < r_change.ranges.size(); i++) {
		const SurfaceRange &range = r_change.ranges[i];
		if (range.meshlet_count == 0u) {
			continue;
		}
		const VisbufCompactGeometry::Packed &data = r_change.surfaces[i].compact;
		const Part parts[3] = {
			{ vertex_buffer, uint64_t(range.vertex_offset) * vertex_size, uint64_t(range.vertex_count) * vertex_size, data.vertex_words.ptr() },
			{ triangle_buffer, range.triangle_offset, range.triangle_bytes, data.triangle_words.ptr() },
			{ meshlet_buffer, uint64_t(range.meshlet_offset) * meshlet_size, uint64_t(range.meshlet_count) * meshlet_size, data.meshlets.ptr() },
		};
		for (const Part &part : parts) {
			if (sent_bytes < p_budget && r_change.uploaded_bytes < part_start + part.size) {
				const uint64_t from = r_change.uploaded_bytes - part_start;
				const uint64_t count = MIN(part.size - from, p_budget - sent_bytes);
				rd->buffer_update(part.buffer, uint32_t(part.offset + from), uint32_t(count), static_cast<const uint8_t *>(part.data) + from);
				r_change.uploaded_bytes += count;
				sent_bytes += count;
			}
			part_start += part.size;
		}
	}
	r_change.is_uploaded = r_change.uploaded_bytes == part_start;
	return sent_bytes;
}

void VisbufGeometryPool::_drop_step_change_locked(uint32_t p_index) {
	StepChange *change = step_changes[p_index];
	for (const SurfaceRange &range : change->ranges) {
		if (range.meshlet_count > 0u) {
			_give_back_locked(range);
		}
	}
	if (step_trees[change->tree].change == change) {
		step_trees[change->tree].change = nullptr;
	}
	if (spreads_new_trees()) {
		leftovers.steps.push_back(std::move(change->surfaces));
	}
	memdelete(change);
	step_changes.remove_at(p_index);
}

bool VisbufGeometryPool::prepare_steps() {
	static constexpr uint64_t UPLOAD_BYTES = 4194304u;
	static constexpr uint64_t UPLOAD_BYTES_SPREAD = 1048576u;
	static constexpr uint64_t MIN_UPLOAD_BYTES = 262144u;
	if (!step_choice || !flush_uploads()) {
		return false;
	}
	MutexLock lock(pool_mutex);
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	const uint32_t frame_delay = RD::get_singleton()->get_frame_delay();
	uint32_t still_used = 0;
	for (uint32_t i = 0; i < retired_ranges.size(); i++) {
		if (frame > retired_ranges[i].frame + frame_delay) {
			_give_back_locked(retired_ranges[i].range);
		} else {
			retired_ranges[still_used++] = retired_ranges[i];
		}
	}
	retired_ranges.resize(still_used);

	_start_step_changes_locked();
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	uint64_t budget = UPLOAD_BYTES;
	if (spreads_new_trees()) {
		budget = MAX(UPLOAD_BYTES_SPREAD - MIN(flushed_bytes, UPLOAD_BYTES_SPREAD), MIN_UPLOAD_BYTES);
	}
	flushed_bytes = 0;
	bool any_uploaded = false;
	for (uint32_t i = 0; i < step_changes.size();) {
		StepChange &change = *step_changes[i];
		if (change.task_id != WorkerThreadPool::INVALID_TASK_ID && !wtp->is_task_completed(change.task_id)) {
			i++;
			continue;
		}
		StepTree &tree = step_trees[change.tree];
		bool is_wanted = tree.change == &change;
		if (change.task_id != WorkerThreadPool::INVALID_TASK_ID) {
			wtp->wait_for_task_completion(change.task_id);
			change.task_id = WorkerThreadPool::INVALID_TASK_ID;
			if (is_wanted && !change.is_read) {
				if (!shutting_down.load(std::memory_order_acquire)) {
					static constexpr uint32_t MAX_READ_FAILURES = 4u;
					static constexpr uint64_t RETRY_BASE_FRAMES = 30u;
					tree.read_failures++;
					if (change.read_unrecoverable || tree.read_failures >= MAX_READ_FAILURES) {
						tree.read_permanently_failed = true;
						step_choice->chooser.remove_tree(change.tree);
					} else {
						tree.next_retry_frame = frame + (RETRY_BASE_FRAMES << (tree.read_failures - 1u));
					}
				}
				is_wanted = false;
			} else if (is_wanted) {
				tree.read_failures = 0;
				tree.next_retry_frame = 0;
				if (!_take_step_ranges_locked(change)) {
					if (!tree.lacks_room) {
						tree.lacks_room = true;
						step_choice->trees_without_room.push_back(change.tree);
					}
					is_wanted = false;
				}
			}
		}
		if (!is_wanted) {
			_drop_step_change_locked(i);
			continue;
		}
		budget -= _upload_step_locked(change, budget);
		any_uploaded = any_uploaded || change.is_uploaded;
		i++;
	}
	if (unlikely(VisbufPass::is_stats_enabled())) {
		_print_steps_locked();
	}
	return any_uploaded;
}

void VisbufGeometryPool::_set_tree_clusters_locked(const StepTree &p_tree, uint32_t p_surface, uint32_t p_old_offset, SetClusters p_set_clusters) {
	const SurfaceRange &range = surface_ranges[p_tree.offsets[p_surface]];
	const float tree_error = p_tree.steps.errors[p_tree.step];
	for (const StepUser &user : p_tree.users) {
		if (user.tree_surface == p_surface) {
			p_set_clusters(user.surface, range.meshlet_offset, range.meshlet_count, tree_error);
		}
	}
	VisbufPass::change_kept_clusters(p_old_offset, range.meshlet_offset, range.meshlet_count, tree_error);
}

void VisbufGeometryPool::even_tree_errors(SetClusters p_set_clusters) {
	MutexLock lock(pool_mutex);
	for (uint32_t index : trees_with_new_error) {
		const StepTree &tree = step_trees[index];
		for (uint32_t s = 0; s < tree.offsets.size(); s++) {
			if (tree.offsets[s] != UINT32_MAX) {
				_set_tree_clusters_locked(tree, s, tree.offsets[s], p_set_clusters);
			}
		}
	}
	trees_with_new_error.clear();
}

void VisbufGeometryPool::apply_steps(SetClusters p_set_clusters) {
	MutexLock lock(pool_mutex);
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	for (uint32_t i = 0; i < step_changes.size();) {
		StepChange &change = *step_changes[i];
		if (!change.is_uploaded) {
			i++;
			continue;
		}
		StepTree &tree = step_trees[change.tree];
		if (tree.change == &change) {
			tree.step = change.step;
			tree.is_mixed = false;
			for (uint32_t s = 0; s < tree.offsets.size(); s++) {
				if (tree.offsets[s] != UINT32_MAX && change.ranges[s].meshlet_count == 0u) {
					const uint32_t left_step = surface_ranges[tree.offsets[s]].step;
					tree.step = MIN(tree.step, left_step);
					tree.is_mixed = tree.is_mixed || left_step != change.step;
				}
			}
			for (uint32_t s = 0; s < tree.offsets.size(); s++) {
				const uint32_t old_offset = tree.offsets[s];
				SurfaceRange &range = change.ranges[s];
				if (old_offset == UINT32_MAX) {
					continue;
				}
				if (range.meshlet_count == 0u) {
					_set_tree_clusters_locked(tree, s, old_offset, p_set_clusters);
					continue;
				}
				const SurfaceRange old_range = surface_ranges[old_offset];
				range.users = old_range.users;
				surface_ranges.erase(old_offset);
				ranges_by_content.erase(old_range.key);
				surface_ranges.insert(range.meshlet_offset, range);
				ranges_by_content.insert(range.key, range.meshlet_offset);
				retired_ranges.push_back({ old_range, frame });
				tree.offsets[s] = range.meshlet_offset;
				_set_tree_clusters_locked(tree, s, old_offset, p_set_clusters);
				range = SurfaceRange();
			}
			step_choice->chooser.set_step(change.tree, tree.step, tree.is_mixed);
		}
		_drop_step_change_locked(i);
	}
}

void VisbufGeometryPool::_print_steps_locked() {
	static constexpr uint64_t PRINT_USEC = 10000000u;
	StepChoice &choice = *step_choice;
	const uint64_t now_usec = OS::get_singleton()->get_ticks_usec();
	if (now_usec - choice.printed_usec < PRINT_USEC) {
		return;
	}
	choice.printed_usec = now_usec;
	uint32_t trees_at[VisbufTreeSteps::MOST_STEPS] = {};
	uint32_t whole_trees = 0;
	for (const StepTree &tree : step_trees) {
		if (tree.saved && tree.step + 1u == tree.steps.count) {
			whole_trees++;
		} else if (tree.saved) {
			trees_at[tree.step]++;
		}
	}
	String text = vformat("[GARDEN_VGEO_STEPS] trees=%d whole=%d", step_trees_by_front.size(), whole_trees);
	for (uint32_t i = 0; i + 1u < VisbufTreeSteps::MOST_STEPS; i++) {
		text += vformat(" step%d=%d", i, trees_at[i]);
	}
	text += vformat(" surfaces=%d card_mb=%.1f limit_mb=%.1f waiting=%d reading=%d without_room=%d", surface_ranges.size(), get_used_bytes() / 1048576.0, _get_limit_bytes() / 1048576.0,
			choice.queue.size() - choice.queue_at, step_changes.size(), choice.trees_without_room.size());
	print_line(text);
}

void VisbufGeometryPool::_open_steps() {
	if (tree_pack && tree_pack->has_steps()) {
		step_choice = memnew(StepChoice);
	}
}

void VisbufGeometryPool::_clear_steps() {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	for (StepChange *change : step_changes) {
		if (wtp && change->task_id != WorkerThreadPool::INVALID_TASK_ID) {
			wtp->wait_for_task_completion(change->task_id);
		}
		memdelete(change);
	}
	step_changes.clear();
	if (step_choice) {
		if (wtp && step_choice->task_id != WorkerThreadPool::INVALID_TASK_ID) {
			wtp->wait_for_task_completion(step_choice->task_id);
		}
		memdelete(step_choice);
		step_choice = nullptr;
	}
	MutexLock lock(pool_mutex);
	step_trees.clear();
	free_step_trees.clear();
	step_trees_by_front.clear();
	retired_ranges.clear();
	trees_with_new_error.clear();
}
