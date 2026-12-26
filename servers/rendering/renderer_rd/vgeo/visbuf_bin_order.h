/**************************************************************************/
/*  visbuf_bin_order.h                                                    */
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

#include "core/math/aabb.h"
#include "core/templates/local_vector.h"

namespace RendererRD {

class VisbufBinOrder {
	LocalVector<uint64_t> used;
	LocalVector<uint64_t> last_used;
	LocalVector<uint64_t> sorted;

public:
	void clear() { used.clear(); }
	void add(uint32_t p_key, uint32_t p_bin) { used.push_back((uint64_t(p_key) << 32) | p_bin); }
	uint32_t size() const { return used.size(); }
	const LocalVector<uint64_t> &get_sorted() const { return sorted; }

	bool update() {
		if (used.span() == last_used.span()) {
			return false;
		}
		last_used = used;
		sorted = used;
		sorted.sort();
		return true;
	}
};

class VisbufBinBoxes {
	static constexpr real_t SMALLEST_SQUARE = 4.0;

	struct Square {
		int32_t x = 0;
		int32_t z = 0;
		uint32_t users = 0;
		AABB box;
	};
	LocalVector<Square> squares;
	uint32_t doublings = 0;

	Square _get_square(const AABB &p_box) const {
		const Vector3 center = p_box.get_center();
		return { int32_t(Math::floor(center.x / SMALLEST_SQUARE)) >> doublings, int32_t(Math::floor(center.z / SMALLEST_SQUARE)) >> doublings, 1, p_box };
	}

	uint32_t _find(const Square &p_square, uint32_t p_count) const {
		uint32_t i = 0;
		while (i < p_count && (squares[i].x != p_square.x || squares[i].z != p_square.z)) {
			i++;
		}
		return i;
	}

	uint32_t _join(const Square &p_square, uint32_t p_count) {
		const uint32_t i = _find(p_square, p_count);
		if (i == p_count) {
			squares[i] = p_square;
			return p_count + 1;
		}
		squares[i].users += p_square.users;
		squares[i].box.merge_with(p_square.box);
		return p_count;
	}

	void _double_squares() {
		doublings++;
		uint32_t count = 0;
		for (uint32_t i = 0; i < squares.size(); i++) {
			Square square = squares[i];
			square.x >>= 1;
			square.z >>= 1;
			count = _join(square, count);
		}
		squares.resize(count);
	}

public:
	static constexpr uint32_t MAX_SQUARES = 16u;

	uint32_t size() const { return squares.size(); }

	void add(const AABB &p_box) {
		while (squares.size() == MAX_SQUARES && _find(_get_square(p_box), MAX_SQUARES) == MAX_SQUARES) {
			_double_squares();
		}
		const uint32_t count = squares.size();
		squares.resize(count + 1);
		squares.resize(_join(_get_square(p_box), count));
	}

	void remove(const AABB &p_box) {
		const uint32_t i = _find(_get_square(p_box), squares.size());
		ERR_FAIL_COND(i == squares.size());
		if (--squares[i].users == 0) {
			squares.remove_at_unordered(i);
		}
		if (squares.is_empty()) {
			doublings = 0;
		}
	}

	template <typename F>
	bool has_any(F p_is_wanted) {
		for (uint32_t i = 0; i < squares.size(); i++) {
			if (p_is_wanted(squares[i].box)) {
				SWAP(squares[0], squares[i]);
				return true;
			}
		}
		return false;
	}
};

} // namespace RendererRD
