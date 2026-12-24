/**************************************************************************/
/*  local_vector.h                                                        */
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

#include "core/typedefs.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <type_traits>
#include <utility>
#include <vector>

template <typename T>
class LocalVector {
	using Stored = std::conditional_t<std::is_same_v<T, bool>, uint8_t, T>;
	std::vector<Stored> items;

public:
	LocalVector() = default;
	LocalVector(std::initializer_list<T> p_items) :
			items(p_items.begin(), p_items.end()) {}

	uint32_t size() const { return static_cast<uint32_t>(items.size()); }
	bool is_empty() const { return items.empty(); }
	void resize(uint32_t p_size) { items.resize(p_size); }
	void resize_initialized(uint32_t p_size) { items.resize(p_size); }
	void reserve(uint32_t p_size) { items.reserve(p_size); }
	void clear() { items.clear(); }
	void reset() { std::vector<Stored>().swap(items); }
	void push_back(T p_item) { items.push_back(std::move(p_item)); }
	void sort() { std::sort(items.begin(), items.end()); }

	T *ptr() { return reinterpret_cast<T *>(items.data()); }
	const T *ptr() const { return reinterpret_cast<const T *>(items.data()); }
	T &operator[](size_t p_index) { return ptr()[p_index]; }
	const T &operator[](size_t p_index) const { return ptr()[p_index]; }

	T *begin() { return ptr(); }
	T *end() { return ptr() + items.size(); }
	const T *begin() const { return ptr(); }
	const T *end() const { return ptr() + items.size(); }
};
