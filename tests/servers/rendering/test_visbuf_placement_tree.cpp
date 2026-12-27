/**************************************************************************/
/*  test_visbuf_placement_tree.cpp                                        */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_visbuf_placement_tree)

#ifdef RD_ENABLED

#include "core/math/random_pcg.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_placement_tree.h"

namespace TestVisbufPlacementTree {

using Tree = RendererRD::VisbufPlacementTreeData;
using State = RendererRD::VisbufPlacementTreeState;

static constexpr float UNIT_SPHERE[4] = { 0.0f, 0.0f, 0.0f, 1.0f };

struct Placement {
	float values[Tree::PLACEMENT_FLOATS] = {};
};

struct Reached {
	uint32_t slot;
	uint32_t placement;
	Tree::Box box;
};

static Placement _place(float p_x, float p_y, float p_z, float p_scale) {
	Placement placement;
	placement.values[0] = p_scale;
	placement.values[5] = p_scale;
	placement.values[10] = p_scale;
	placement.values[3] = p_x;
	placement.values[7] = p_y;
	placement.values[11] = p_z;
	placement.values[15] = p_scale;
	return placement;
}

static Tree::Copy _make_copy(const Placement &p_placement, uint32_t p_slot, uint32_t p_placement_index, uint32_t p_serial) {
	Tree::Copy copy;
	CHECK(Tree::make_copy(p_placement.values, UNIT_SPHERE, p_slot, p_placement_index, p_serial, copy));
	return copy;
}

static LocalVector<Tree::Copy> _scatter(uint32_t p_count, uint64_t p_seed) {
	RandomPCG random(p_seed);
	LocalVector<Tree::Copy> copies;
	for (uint32_t i = 0; i < p_count; i++) {
		const float scale = (i % 97u) == 0u ? random.random(40.0f, 400.0f) : random.random(0.05f, 6.0f);
		copies.push_back(_make_copy(_place(random.random(-40000.0f, 40000.0f), random.random(-200.0f, 900.0f), random.random(-40000.0f, 40000.0f), scale), i / 3u, i, 1u));
	}
	return copies;
}

static bool _holds(const Tree::Box &p_outer, const Tree::Box &p_inner) {
	for (int axis = 0; axis < 3; axis++) {
		if (p_outer.low[axis] > p_inner.low[axis] || p_outer.high[axis] < p_inner.high[axis]) {
			return false;
		}
	}
	return p_outer.slack >= p_inner.slack;
}

template <typename Descend, typename Reach>
static void _walk(const Tree &p_tree, uint32_t p_node, uint32_t p_level, const Descend &p_descend, const Reach &p_reach) {
	for (uint32_t child = 0; child < Tree::WIDTH; child++) {
		if (!p_tree.has_child(p_node, child)) {
			continue;
		}
		const Tree::Box box = p_tree.get_child_box(p_node, child);
		const uint32_t index = (p_node - p_tree.get_level_from(p_level)) * Tree::WIDTH + child;
		if (!p_descend(p_node, p_level, child, box)) {
			continue;
		}
		if (p_level == 0u) {
			const Tree::CopyGpu &copy = p_tree.get_copies()[index];
			p_reach(Reached{ copy.slot, copy.placement, box });
		} else {
			_walk(p_tree, p_tree.get_level_from(p_level - 1u) + index, p_level - 1u, p_descend, p_reach);
		}
	}
}

template <typename Descend, typename Reach>
static void _walk_all(const Tree &p_tree, const Descend &p_descend, const Reach &p_reach) {
	if (p_tree.get_level_count() == 0u) {
		return;
	}
	const uint32_t top = p_tree.get_level_count() - 1u;
	for (uint32_t i = 0; i < p_tree.get_level_size(top); i++) {
		_walk(p_tree, p_tree.get_level_from(top) + i, top, p_descend, p_reach);
	}
}

static LocalVector<uint32_t> _count_placements(const Tree &p_tree, uint32_t p_placement_count) {
	LocalVector<uint32_t> times;
	times.resize_initialized(p_placement_count);
	_walk_all(p_tree, [](uint32_t, uint32_t, uint32_t, const Tree::Box &) { return true; }, [&](const Reached &p_reached) { times[p_reached.placement]++; });
	return times;
}

static uint32_t _count_loose_boxes(const Tree &p_tree, const LocalVector<Tree::Copy> &p_copies) {
	uint32_t loose = 0;
	for (uint32_t level = 0; level < p_tree.get_level_count(); level++) {
		for (uint32_t i = 0; i < p_tree.get_level_size(level); i++) {
			const uint32_t node = p_tree.get_level_from(level) + i;
			for (uint32_t child = 0; child < Tree::WIDTH; child++) {
				if (!p_tree.has_child(node, child)) {
					continue;
				}
				const Tree::Box outer = p_tree.get_child_box(node, child);
				const auto descend = [](uint32_t, uint32_t, uint32_t, const Tree::Box &) { return true; };
				const auto reach = [&](const Reached &p_reached) {
					loose += _holds(outer, Tree::make_box(p_copies[p_reached.placement])) ? 0u : 1u;
				};
				if (level == 0u) {
					const Tree::CopyGpu &copy = p_tree.get_copies()[i * Tree::WIDTH + child];
					reach(Reached{ copy.slot, copy.placement, outer });
				} else {
					_walk(p_tree, p_tree.get_level_from(level - 1u) + i * Tree::WIDTH + child, level - 1u, descend, reach);
				}
			}
		}
	}
	return loose;
}

static uint32_t _count_drawn(const State &p_state, const Tree &p_tree, uint32_t p_slot) {
	uint32_t times = 0;
	_walk_all(p_tree, [](uint32_t, uint32_t, uint32_t, const Tree::Box &) { return true; }, [&](const Reached &p_reached) { times += p_reached.slot == p_slot ? 1u : 0u; });
	for (const uint32_t slot : p_state.get_outside()) {
		times += slot == p_slot ? 1u : 0u;
	}
	return times;
}

TEST_CASE("[VisbufPlacementTree] Every copy is reached once and every box holds what is below it") {
	for (const uint32_t count : { 1u, 8u, 9u, 4096u, 4097u, 40000u }) {
		const LocalVector<Tree::Copy> copies = _scatter(count, count);
		Tree tree;
		tree.build(copies);
		CHECK(tree.get_copy_count() == count);
		CHECK(tree.get_level_size(tree.get_level_count() - 1u) <= Tree::TOP_NODES);
		uint32_t wrong = 0;
		for (const uint32_t times : _count_placements(tree, count)) {
			wrong += times == 1u ? 0u : 1u;
		}
		CHECK(wrong == 0u);
		CHECK(_count_loose_boxes(tree, copies) == 0u);
	}
}

TEST_CASE("[VisbufPlacementTree] An empty list and copies in one spot are handled") {
	Tree tree;
	tree.build(LocalVector<Tree::Copy>());
	CHECK(tree.is_empty());
	CHECK(tree.get_level_count() == 0u);

	LocalVector<Tree::Copy> copies;
	for (uint32_t i = 0; i < 100u; i++) {
		copies.push_back(_make_copy(_place(5.0f, 6.0f, 7.0f, 1.0f), i, i, 1u));
	}
	tree.build(copies);
	CHECK(tree.get_copy_count() == 100u);
	CHECK(_count_loose_boxes(tree, copies) == 0u);

	Tree::Copy broken;
	CHECK_FALSE(Tree::make_copy(_place(Math::NaN, 0.0f, 0.0f, 1.0f).values, UNIT_SPHERE, 0u, 0u, 1u, broken));
}

TEST_CASE("[VisbufPlacementTree] Removed batches leave and fit back into the holes") {
	const uint32_t count = 12000u;
	const LocalVector<Tree::Copy> copies = _scatter(count, 7u);
	Tree tree;
	tree.build(copies);
	const uint32_t slot_count = count / 3u;
	for (uint32_t slot = 0; slot < slot_count; slot += 2u) {
		CHECK(tree.remove(slot));
	}
	CHECK_FALSE(tree.remove(0u));
	CHECK(tree.get_copy_count() == count / 2u);
	CHECK_FALSE(tree.changed_nodes.is_empty());
	LocalVector<uint32_t> times = _count_placements(tree, count);
	uint32_t wrong = 0;
	for (uint32_t i = 0; i < count; i++) {
		wrong += times[i] == ((i / 3u) % 2u) ? 0u : 1u;
	}
	CHECK(wrong == 0u);

	uint32_t inserted = 0;
	for (uint32_t slot = 0; slot < slot_count; slot += 2u) {
		inserted += tree.insert(copies.ptr() + slot * 3u, 3u) ? 1u : 0u;
	}
	CHECK(inserted > 0u);
	CHECK_FALSE(tree.changed_copies.is_empty());
	CHECK(tree.get_copy_count() == count / 2u + inserted * 3u);
	times = _count_placements(tree, count);
	wrong = 0;
	for (uint32_t i = 0; i < count; i++) {
		wrong += times[i] == (tree.has(i / 3u) ? 1u : 0u) ? 0u : 1u;
	}
	CHECK(wrong == 0u);
	CHECK(_count_loose_boxes(tree, copies) == 0u);
}

TEST_CASE("[VisbufPlacementTree] A branch without copies is not entered") {
	const LocalVector<Tree::Copy> copies = _scatter(6000u, 11u);
	Tree tree;
	tree.build(copies);
	for (uint32_t slot = 0; slot < 2000u; slot++) {
		tree.remove(slot);
	}
	CHECK(tree.is_empty());
	uint32_t children = 0;
	for (uint32_t node = 0; node < tree.get_nodes().size(); node++) {
		for (uint32_t child = 0; child < Tree::WIDTH; child++) {
			children += tree.has_child(node, child) ? 1u : 0u;
		}
	}
	CHECK(children == 0u);
}

TEST_CASE("[VisbufPlacementTree] The view test keeps every copy that the test per copy keeps") {
	const uint32_t count = 20000u;
	const LocalVector<Tree::Copy> copies = _scatter(count, 21u);
	Tree tree;
	tree.build(copies);
	RandomPCG random(5u);
	uint32_t lost = 0;
	uint32_t skipped = 0;
	for (uint32_t round = 0; round < 40u; round++) {
		Vector3 normal(random.random(-1.0f, 1.0f), random.random(-1.0f, 1.0f), random.random(-1.0f, 1.0f));
		normal = normal.length() > 0.01 ? normal.normalized() : Vector3(1, 0, 0);
		const float plane[4] = { float(normal.x), float(normal.y), float(normal.z), random.random(-30000.0f, 30000.0f) };
		LocalVector<uint32_t> reached;
		reached.resize_initialized(count);
		_walk_all(
				tree,
				[&](uint32_t, uint32_t, uint32_t, const Tree::Box &p_box) {
					float distance = plane[3];
					for (int axis = 0; axis < 3; axis++) {
						distance += plane[axis] * (p_box.low[axis] + p_box.high[axis]) * 0.5f + Math::abs(plane[axis]) * (p_box.high[axis] - p_box.low[axis]) * 0.5f;
					}
					return distance >= -p_box.slack;
				},
				[&](const Reached &p_reached) { reached[p_reached.placement] = 1u; });
		for (uint32_t i = 0; i < count; i++) {
			const Tree::Copy &copy = copies[i];
			const float distance = plane[0] * copy.center[0] + plane[1] * copy.center[1] + plane[2] * copy.center[2] + plane[3];
			const bool is_kept = distance >= -(copy.radius * 1.25f + 1.0f);
			lost += is_kept && reached[i] == 0u ? 1u : 0u;
			skipped += reached[i] == 0u ? 1u : 0u;
		}
	}
	CHECK(lost == 0u);
	CHECK(skipped > 0u);
}

TEST_CASE("[VisbufPlacementTree] The second look gets exactly what the first look refused") {
	const uint32_t count = 30000u;
	const LocalVector<Tree::Copy> copies = _scatter(count, 33u);
	Tree tree;
	tree.build(copies);
	const auto is_refused = [](uint32_t p_node, uint32_t p_child) { return ((p_node * 2654435761u + p_child * 40503u) >> 7u) % 3u == 0u; };

	struct Refused {
		uint32_t node;
		uint32_t level;
	};
	LocalVector<Refused> refused_nodes;
	LocalVector<uint32_t> times;
	times.resize_initialized(count);
	uint32_t refused_copies = 0;
	_walk_all(
			tree,
			[&](uint32_t p_node, uint32_t p_level, uint32_t p_child, const Tree::Box &) {
				if (!is_refused(p_node, p_child)) {
					return true;
				}
				const uint32_t index = (p_node - tree.get_level_from(p_level)) * Tree::WIDTH + p_child;
				if (p_level == 0u) {
					times[tree.get_copies()[index].placement]++;
					refused_copies++;
				} else {
					refused_nodes.push_back({ tree.get_level_from(p_level - 1u) + index, p_level - 1u });
				}
				return false;
			},
			[&](const Reached &p_reached) { times[p_reached.placement]++; });
	CHECK(refused_copies > 0u);
	CHECK_FALSE(refused_nodes.is_empty());
	for (const Refused &refused : refused_nodes) {
		_walk(tree, refused.node, refused.level, [](uint32_t, uint32_t, uint32_t, const Tree::Box &) { return true; }, [&](const Reached &p_reached) { times[p_reached.placement]++; });
	}
	uint32_t wrong = 0;
	for (const uint32_t reached : times) {
		wrong += reached == 1u ? 0u : 1u;
	}
	CHECK(wrong == 0u);
}

TEST_CASE("[VisbufPlacementTree] Batches changed during a build are drawn once and never stale") {
	State state;
	State::Job job;
	LocalVector<Placement> placements;
	const uint32_t slot_count = 600u;
	for (uint32_t i = 0; i < slot_count; i++) {
		placements.push_back(_place(float(i % 30u) * 20.0f, 0.0f, float(i / 30u) * 20.0f, 1.0f));
	}
	state.note_placements(0u, placements.ptr(), placements.size());
	for (uint32_t slot = 0; slot < slot_count; slot++) {
		state.keep(slot, slot == 5u ? nullptr : UNIT_SPHERE, slot, 1u);
	}
	state.resolve_changes();
	CHECK(state.get_outside().size() == slot_count);
	CHECK(state.get_waiting_count() == slot_count - 1u);

	state.start_job(job);
	state.release(10u);
	state.release(11u);
	state.keep(11u, UNIT_SPHERE, 11u, 1u);
	state.release(12u);
	state.keep(12u, nullptr, 12u, 1u);
	state.resolve_changes();
	job.run();
	state.finish_job(job);

	Tree &tree = state.get_tree();
	CHECK_FALSE(tree.has(5u));
	CHECK_FALSE(tree.has(10u));
	CHECK_FALSE(tree.has(12u));
	uint32_t wrong = 0;
	for (uint32_t slot = 0; slot < slot_count; slot++) {
		wrong += _count_drawn(state, tree, slot) == (slot == 10u ? 0u : 1u) ? 0u : 1u;
	}
	CHECK(wrong == 0u);

	state.start_job(job);
	job.run();
	state.finish_job(job);
	wrong = 0;
	for (uint32_t slot = 0; slot < slot_count; slot++) {
		wrong += _count_drawn(state, state.get_tree(), slot) == (slot == 10u ? 0u : 1u) ? 0u : 1u;
	}
	CHECK(wrong == 0u);
	CHECK(state.get_waiting_count() == 0u);
	CHECK(state.get_outside().size() == 2u);
	CHECK(state.get_tree().get_copy_count() == slot_count - 3u);

	for (uint32_t slot = 0; slot < slot_count; slot++) {
		if (slot != 10u) {
			state.release(slot);
		}
	}
	state.resolve_changes();
	CHECK(state.get_tree().is_empty());
	CHECK(state.get_outside().is_empty());
	CHECK(state.get_waiting_count() == 0u);
}

} // namespace TestVisbufPlacementTree

#endif
