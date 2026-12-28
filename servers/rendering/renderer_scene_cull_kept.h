/**************************************************************************/
/*  renderer_scene_cull_kept.h                                            */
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

#include "core/math/math_funcs.h"
#include "core/templates/local_vector.h"

#ifdef _MSC_VER
#include <intrin.h>
#endif

struct KeptCullBlocks {
	static constexpr uint32_t BLOCK_SIZE = 64;
	static constexpr real_t NO_END = 1e30;

	enum Skip {
		SKIP_NONE,
		SKIP_NEVER_CASTS,
		SKIP_SETTLED,
	};

	struct Block {
		uint64_t in_list = 0;
		uint64_t never_casts = 0;
		uint64_t settled = 0;
		uint64_t visit = 0;
	};

	struct Box {
		real_t bounds[6] = { NO_END, NO_END, NO_END, -NO_END, -NO_END, -NO_END };

		_FORCE_INLINE_ bool take_in(const real_t p_bounds[6]) {
			real_t sum = 0.0;
			for (int i = 0; i < 6; i++) {
				sum += p_bounds[i];
			}
			const bool has_end = Math::is_finite(sum);
			bool grew = false;
			for (int i = 0; i < 3; i++) {
				const real_t low = has_end ? p_bounds[i] : -NO_END;
				const real_t high = has_end ? p_bounds[i + 3] : NO_END;
				grew = grew || low < bounds[i] || high > bounds[i + 3];
				bounds[i] = MIN(bounds[i], low);
				bounds[i + 3] = MAX(bounds[i + 3], high);
			}
			return grew;
		}
	};

	LocalVector<Block> blocks;
	LocalVector<Box> boxes;
	LocalVector<uint8_t> box_is_loose;
	uint32_t next_box = 0;

	void make_room(uint64_t p_objects) {
		const uint32_t needed = uint32_t((p_objects + BLOCK_SIZE - 1) / BLOCK_SIZE);
		if (needed > blocks.size()) {
			blocks.resize_initialized(needed);
			boxes.resize_initialized(needed);
			box_is_loose.resize_initialized(needed);
		}
	}

	_FORCE_INLINE_ void forget(uint64_t p_index) {
		Block &block = blocks[p_index / BLOCK_SIZE];
		const uint64_t bit = uint64_t(1) << (p_index % BLOCK_SIZE);
		block.in_list &= ~bit;
		block.never_casts &= ~bit;
		block.settled &= ~bit;
	}

	_FORCE_INLINE_ void learn(uint64_t p_index, bool p_in_list, bool p_casts, bool p_still) {
		Block &block = blocks[p_index / BLOCK_SIZE];
		const uint64_t bit = uint64_t(1) << (p_index % BLOCK_SIZE);
		if (p_in_list) {
			block.in_list |= bit;
		}
		if (!p_casts) {
			block.never_casts |= bit;
		}
		if (!p_casts || p_still) {
			block.settled |= bit;
		}
	}

	void loosen(uint64_t p_index) {
		box_is_loose[p_index / BLOCK_SIZE] = true;
	}

	void take_bounds(uint64_t p_index, const real_t p_bounds[6]) {
		forget(p_index);
		if (boxes[p_index / BLOCK_SIZE].take_in(p_bounds)) {
			loosen(p_index);
		}
	}

	template <typename BoundsOf>
	void tighten(uint64_t p_objects, uint32_t p_most_boxes, BoundsOf &&p_bounds_of) {
		for (uint32_t left = boxes.size(); left > 0 && p_most_boxes > 0; left--) {
			const uint32_t index = next_box;
			next_box = next_box + 1 < boxes.size() ? next_box + 1 : 0;
			if (!box_is_loose[index]) {
				continue;
			}
			p_most_boxes--;
			box_is_loose[index] = false;
			Box box;
			const uint64_t from = uint64_t(index) * BLOCK_SIZE;
			const uint64_t to = MIN(from + BLOCK_SIZE, p_objects);
			for (uint64_t i = from; i < to; i++) {
				box.take_in(p_bounds_of(i));
			}
			boxes[index] = box;
		}
	}

	template <typename OutOfCamera, typename OutOfSun>
	uint64_t choose(uint64_t p_objects, Skip p_skip, bool p_skips_list, OutOfCamera &&p_out_of_camera, OutOfSun &&p_out_of_sun) {
		uint64_t chosen = 0;
		for (uint64_t from = 0; from < p_objects; from += BLOCK_SIZE) {
			const uint32_t index = uint32_t(from / BLOCK_SIZE);
			Block &block = blocks[index];
			const uint64_t used = p_objects - from >= BLOCK_SIZE ? UINT64_MAX : (uint64_t(1) << (p_objects - from)) - 1;
			uint64_t passed = 0;
			if (p_skip != SKIP_NONE) {
				uint64_t done_for_sun = p_skip == SKIP_SETTLED ? block.settled : block.never_casts;
				if (((block.settled & ~done_for_sun) & used) != 0 && p_out_of_sun(boxes[index].bounds)) {
					done_for_sun = block.settled;
				}
				uint64_t done_for_camera = p_skips_list ? block.in_list : 0;
				if (((done_for_sun & ~done_for_camera) & used) != 0 && p_out_of_camera(boxes[index].bounds)) {
					done_for_camera = UINT64_MAX;
				}
				passed = done_for_sun & done_for_camera;
			}
			block.visit = used & ~passed;
			chosen += count_bits(block.visit);
		}
		return chosen;
	}

	_FORCE_INLINE_ uint64_t next_chosen(uint64_t p_from, uint64_t p_to) const {
		while (p_from < p_to) {
			const uint64_t left = blocks[p_from / BLOCK_SIZE].visit >> (p_from % BLOCK_SIZE);
			if (left != 0) {
				return MIN(p_to, p_from + first_bit(left));
			}
			p_from = (p_from / BLOCK_SIZE + 1) * BLOCK_SIZE;
		}
		return p_to;
	}

	void split_chosen(uint64_t p_objects, uint64_t p_chosen, uint32_t p_parts, LocalVector<uint32_t> &r_starts) const {
		r_starts.clear();
		r_starts.push_back(0);
		uint64_t passed = 0;
		for (uint64_t from = 0; from < p_objects && r_starts.size() < p_parts; from += BLOCK_SIZE) {
			while (r_starts.size() < p_parts && passed * p_parts >= p_chosen * r_starts.size() && from > r_starts[r_starts.size() - 1]) {
				r_starts.push_back(uint32_t(from));
			}
			passed += count_bits(blocks[from / BLOCK_SIZE].visit);
		}
		while (r_starts.size() <= p_parts) {
			r_starts.push_back(uint32_t(p_objects));
		}
	}

	static _FORCE_INLINE_ uint32_t count_bits(uint64_t p_bits) {
#if defined(_MSC_VER) && defined(_M_X64) && !defined(__clang__)
		return uint32_t(__popcnt64(p_bits));
#elif defined(_MSC_VER) && defined(_M_ARM64) && !defined(__clang__)
		return uint32_t(_CountOneBits64(p_bits));
#elif defined(__GNUC__) || defined(__clang__)
		return uint32_t(__builtin_popcountll(p_bits));
#else
		p_bits = p_bits - ((p_bits >> 1) & 0x5555555555555555ull);
		p_bits = (p_bits & 0x3333333333333333ull) + ((p_bits >> 2) & 0x3333333333333333ull);
		return uint32_t((((p_bits + (p_bits >> 4)) & 0x0F0F0F0F0F0F0F0Full) * 0x0101010101010101ull) >> 56);
#endif
	}

	static _FORCE_INLINE_ uint32_t first_bit(uint64_t p_bits) {
#if defined(_MSC_VER) && defined(_WIN64) && !defined(__clang__)
		unsigned long index = 0;
		_BitScanForward64(&index, p_bits);
		return uint32_t(index);
#elif defined(__GNUC__) || defined(__clang__)
		return uint32_t(__builtin_ctzll(p_bits));
#else
		return count_bits((p_bits & (~p_bits + 1)) - 1);
#endif
	}
};
