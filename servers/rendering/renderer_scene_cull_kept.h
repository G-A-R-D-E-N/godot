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

#include "core/templates/local_vector.h"

struct KeptCullBlocks {
	static constexpr uint32_t BLOCK_SIZE = 64;

	enum Skip {
		SKIP_NONE,
		SKIP_NEVER_CASTS,
		SKIP_SETTLED,
	};

	struct Block {
		uint64_t never_casts = 0;
		uint64_t settled = 0;
	};

	LocalVector<Block> blocks;

	void make_room(uint64_t p_objects) {
		const uint32_t needed = uint32_t((p_objects + BLOCK_SIZE - 1) / BLOCK_SIZE);
		if (needed > blocks.size()) {
			blocks.resize_initialized(needed);
		}
	}

	_FORCE_INLINE_ void forget(uint64_t p_index) {
		Block &block = blocks[p_index / BLOCK_SIZE];
		const uint64_t bit = uint64_t(1) << (p_index % BLOCK_SIZE);
		block.never_casts &= ~bit;
		block.settled &= ~bit;
	}

	_FORCE_INLINE_ void learn(uint64_t p_index, bool p_casts, bool p_dynamic) {
		Block &block = blocks[p_index / BLOCK_SIZE];
		const uint64_t bit = uint64_t(1) << (p_index % BLOCK_SIZE);
		if (!p_casts) {
			block.never_casts |= bit;
		}
		if (!p_casts || !p_dynamic) {
			block.settled |= bit;
		}
	}

	_FORCE_INLINE_ uint64_t next_to_visit(uint64_t p_from, uint64_t p_to, Skip p_skip) const {
		if (p_skip == SKIP_NONE) {
			return p_from;
		}
		while (p_from < p_to) {
			const Block &block = blocks[p_from / BLOCK_SIZE];
			const uint32_t offset = p_from % BLOCK_SIZE;
			const uint64_t skipped = (p_skip == SKIP_SETTLED ? block.settled : block.never_casts) >> offset;
			if ((skipped & 1) == 0) {
				return p_from;
			}
			p_from += skipped == (UINT64_MAX >> offset) ? BLOCK_SIZE - offset : 1;
		}
		return p_to;
	}
};
