/**************************************************************************/
/*  visbuf_step_chooser.cpp                                               */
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

#include "visbuf_step_chooser.h"

#include "core/math/math_funcs.h"

#include <cfloat>
#include <cstring>

using namespace RendererRD;

void VisbufStepChooser::add_tree(uint32_t p_tree, uint64_t p_front, const Steps &p_steps, uint32_t p_step) {
	MutexLock lock(notes_mutex);
	notes.trees.push_back({ p_tree, p_step, p_front, p_steps, false });
}

void VisbufStepChooser::set_step(uint32_t p_tree, uint32_t p_step, bool p_is_mixed) {
	MutexLock lock(notes_mutex);
	notes.trees.push_back({ p_tree, p_step, 0u, Steps(), p_is_mixed });
}

void VisbufStepChooser::remove_tree(uint32_t p_tree) {
	set_step(p_tree, UINT32_MAX);
}

void VisbufStepChooser::note_placements(uint32_t p_from, const void *p_placements, uint32_t p_count) {
	MutexLock lock(notes_mutex);
	const uint32_t first = notes.placements.size();
	notes.placements.resize(first + p_count);
	memcpy(notes.placements.ptr() + first, p_placements, p_count * sizeof(Placement));
	notes.placement_notes.push_back({ p_from, p_count });
}

void VisbufStepChooser::keep(uint32_t p_slot, const Copies &p_copies) {
	MutexLock lock(notes_mutex);
	notes.slots.push_back({ p_slot, p_copies });
}

void VisbufStepChooser::see_once(const Copies &p_copies) {
	MutexLock lock(notes_mutex);
	notes.seen.push_back(p_copies);
}

void VisbufStepChooser::_use_notes(const Notes &p_notes) {
	for (const TreeNote &note : p_notes.trees) {
		if (note.steps.count > 0u) {
			if (trees.size() <= note.tree) {
				trees.resize_initialized(note.tree + 1u);
			}
			trees[note.tree] = Tree();
			trees[note.tree].steps = note.steps;
			trees[note.tree].front = note.front;
			trees[note.tree].step = note.step;
		} else if (note.step == UINT32_MAX) {
			trees[note.tree] = Tree();
		} else {
			trees[note.tree].step = note.step;
			trees[note.tree].is_mixed = note.is_mixed;
			trees[note.tree].coarser_since = 0;
		}
	}
	const Placement *from = p_notes.placements.ptr();
	for (const PlacementNote &note : p_notes.placement_notes) {
		if (placements.size() < note.from + note.count) {
			placements.resize_initialized(note.from + note.count);
		}
		memcpy(placements.ptr() + note.from, from, note.count * sizeof(Placement));
		from += note.count;
	}
	for (const SlotNote &note : p_notes.slots) {
		if (slots.size() <= note.slot) {
			slots.resize_initialized(note.slot + 1u);
		}
		slots[note.slot] = note.copies;
	}
}

float VisbufStepChooser::get_allowed_error(const Placement &p_placement, const float p_sphere[4], const View &p_view) {
	const float scale = MAX(Math::abs(p_placement.values[15]), 1e-4f);
	if (p_view.orthogonal) {
		return p_view.error_per_meter * SAFETY / scale;
	}
	float squared = 0.0f;
	for (int axis = 0; axis < 3; axis++) {
		const float *row = p_placement.values + axis * 4;
		const float away = row[0] * p_sphere[0] + row[1] * p_sphere[1] + row[2] * p_sphere[2] + row[3] - p_view.camera[axis];
		squared += away * away;
	}
	return MAX(Math::sqrt(squared) - p_sphere[3] * scale, 0.0f) * p_view.error_per_meter * SAFETY / scale;
}

void VisbufStepChooser::_look_at(const Copies &p_copies, const View &p_view) {
	if (p_copies.tree >= trees.size()) {
		return;
	}
	float &allowed_error = trees[p_copies.tree].allowed_error;
	if (allowed_error <= 0.0f) {
		return;
	}
	const uint32_t end = MIN(p_copies.from + p_copies.count, placements.size());
	const Placement *placement_ptr = placements.ptr();
	const float err_factor = p_view.error_per_meter * SAFETY;
	const bool has_err_factor = err_factor > 0.0f && p_copies.sphere[3] >= 0.0f;
	const float inv_err_factor = has_err_factor ? (1.0f / err_factor) : 0.0f;
	for (uint32_t i = p_copies.from; i < end; i++) {
		const Placement &placement = placement_ptr[i];
		const float scale = MAX(Math::abs(placement.values[15]), 1e-4f);
		float squared = 0.0f;
		for (int axis = 0; axis < 3; axis++) {
			const float *row = placement.values + axis * 4;
			const float away = row[0] * p_copies.sphere[0] + row[1] * p_copies.sphere[1] + row[2] * p_copies.sphere[2] + row[3] - p_view.camera[axis];
			squared += away * away;
		}
		if (has_err_factor && allowed_error < 1e15f) {
			const float limit = (allowed_error * inv_err_factor + p_copies.sphere[3]) * scale;
			if (limit > 0.0f && limit < 1e15f && squared > limit * limit * 1.0001f) {
				continue;
			}
		}
		const float error = MAX(Math::sqrt(squared) - p_copies.sphere[3] * scale, 0.0f) * p_view.error_per_meter * SAFETY / scale;
		if (error < allowed_error) {
			allowed_error = error;
			if (allowed_error <= 0.0f) {
				return;
			}
		}
	}
}

uint32_t VisbufStepChooser::pick_step(const Steps &p_steps, float p_allowed_error) {
	uint32_t step = 0;
	while (step + 1u < p_steps.count && p_steps.errors[step] > p_allowed_error) {
		step++;
	}
	return step;
}

uint32_t VisbufStepChooser::pick_next_step(const Steps &p_steps, uint32_t p_step, float p_allowed_error, uint64_t p_now_usec, uint64_t &r_coarser_since) {
	const uint32_t wanted = pick_step(p_steps, p_allowed_error);
	if (wanted >= p_step) {
		r_coarser_since = 0;
		return wanted;
	}
	const uint32_t coarser = pick_step(p_steps, p_allowed_error / COARSER_DISTANCE);
	if (coarser >= p_step) {
		r_coarser_since = 0;
		return p_step;
	}
	if (r_coarser_since == 0) {
		r_coarser_since = p_now_usec;
	}
	return p_now_usec - r_coarser_since >= WAIT_USEC ? coarser : p_step;
}

void VisbufStepChooser::choose(const View &p_view, LocalVector<Change> &r_changes) {
	r_changes.clear();
	taken_notes.trees.clear();
	taken_notes.slots.clear();
	taken_notes.placement_notes.clear();
	taken_notes.placements.clear();
	taken_notes.seen.clear();
	{
		MutexLock lock(notes_mutex);
		SWAP(notes, taken_notes);
	}
	_use_notes(taken_notes);

	for (Tree &tree : trees) {
		tree.allowed_error = FLT_MAX;
	}
	for (const Copies &copies : slots) {
		_look_at(copies, p_view);
	}
	for (const Copies &copies : taken_notes.seen) {
		_look_at(copies, p_view);
	}

	LocalVector<Change> &order = order_scratch;
	order.clear();
	uint64_t tree_bytes = 0;
	uint64_t next_bytes = 0;
	for (uint32_t i = 0; i < trees.size(); i++) {
		Tree &tree = trees[i];
		if (tree.steps.count == 0u) {
			continue;
		}
		Change change = { i, tree.step, tree.front, tree.allowed_error, false };
		if (tree.allowed_error < FLT_MAX) {
			change.step = pick_next_step(tree.steps, tree.step, tree.allowed_error, p_view.now_usec, tree.coarser_since);
		}
		if (change.step > tree.step && !tree.is_mixed && p_view.now_usec < tree.lowered_until) {
			change.step = tree.step;
			change.lacks_room = true;
		}
		tree_bytes += tree.steps.total_bytes[tree.step];
		next_bytes += tree.steps.total_bytes[change.step];
		order.push_back(change);
	}
	order.sort();

	next_bytes += p_view.used_bytes > tree_bytes ? p_view.used_bytes - tree_bytes : 0u;
	for (float more = 1.5f; next_bytes > p_view.most_bytes && more < 1e6f; more *= 1.5f) {
		for (uint32_t i = order.size(); i > 0u && next_bytes > p_view.most_bytes; i--) {
			Change &change = order[i - 1u];
			Tree &tree = trees[change.tree];
			while (change.step > 0u && next_bytes > p_view.most_bytes && tree.steps.errors[change.step - 1u] <= MAX(change.allowed_error, 1e-4f) * more) {
				next_bytes -= tree.steps.total_bytes[change.step] - tree.steps.total_bytes[change.step - 1u];
				change.step--;
				change.lacks_room = true;
				tree.lowered_until = p_view.now_usec + WAIT_USEC;
			}
		}
	}
	for (const Change &change : order) {
		if (change.lacks_room || change.step != trees[change.tree].step || trees[change.tree].is_mixed) {
			r_changes.push_back(change);
		}
	}
}
