/**************************************************************************/
/*  visbuf_step_chooser.h                                                 */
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

#include "core/os/mutex.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_tree_steps.h"

namespace RendererRD {

class VisbufStepChooser {
public:
	static constexpr uint32_t NO_TREE = UINT32_MAX;
	static constexpr float SAFETY = 0.7f;
	static constexpr float COARSER_DISTANCE = 1.3f;
	static constexpr uint64_t WAIT_USEC = 2000000u;

	struct Steps {
		uint32_t count = 0;
		float errors[VisbufTreeSteps::MOST_STEPS] = {};
		uint32_t total_bytes[VisbufTreeSteps::MOST_STEPS] = {};
	};

	struct Placement {
		float values[16];
	};

	struct Copies {
		uint32_t tree = NO_TREE;
		uint32_t from = 0;
		uint32_t count = 0;
		float sphere[4] = {};
	};

	struct View {
		float camera[3] = {};
		float error_per_meter = 0.0f;
		bool orthogonal = false;
		uint64_t now_usec = 0;
		uint64_t used_bytes = 0;
		uint64_t most_bytes = UINT64_MAX;
	};

	struct Change {
		uint32_t tree = NO_TREE;
		uint32_t step = 0;
		uint64_t front = 0;
		float allowed_error = 0.0f;
		bool lacks_room = false;

		bool operator<(const Change &p_other) const { return allowed_error < p_other.allowed_error; }
	};

private:
	struct Tree {
		Steps steps;
		uint64_t front = 0;
		uint32_t step = 0;
		bool is_mixed = false;
		float allowed_error = 0.0f;
		uint64_t coarser_since = 0;
		uint64_t lowered_until = 0;
	};

	struct TreeNote {
		uint32_t tree;
		uint32_t step;
		uint64_t front;
		Steps steps;
		bool is_mixed;
	};

	struct SlotNote {
		uint32_t slot;
		Copies copies;
	};

	struct PlacementNote {
		uint32_t from;
		uint32_t count;
	};

	struct Notes {
		LocalVector<TreeNote> trees;
		LocalVector<SlotNote> slots;
		LocalVector<PlacementNote> placement_notes;
		LocalVector<Placement> placements;
		LocalVector<Copies> seen;
	};

	Mutex notes_mutex;
	Notes notes;
	Notes taken_notes;
	LocalVector<Change> order_scratch;
	LocalVector<Tree> trees;
	LocalVector<Copies> slots;
	LocalVector<Placement> placements;

	void _use_notes(const Notes &p_notes);
	void _look_at(const Copies &p_copies, const View &p_view);

public:
	void add_tree(uint32_t p_tree, uint64_t p_front, const Steps &p_steps, uint32_t p_step);
	void set_step(uint32_t p_tree, uint32_t p_step, bool p_is_mixed = false);
	void remove_tree(uint32_t p_tree);
	void note_placements(uint32_t p_from, const void *p_placements, uint32_t p_count);
	void keep(uint32_t p_slot, const Copies &p_copies);
	void release(uint32_t p_slot) { keep(p_slot, Copies()); }
	void see_once(const Copies &p_copies);

	void choose(const View &p_view, LocalVector<Change> &r_changes);

	static float get_allowed_error(const Placement &p_placement, const float p_sphere[4], const View &p_view);
	static uint32_t pick_step(const Steps &p_steps, float p_allowed_error);
	static uint32_t pick_next_step(const Steps &p_steps, uint32_t p_step, float p_allowed_error, uint64_t p_now_usec, uint64_t &r_coarser_since);
};

} // namespace RendererRD
