/**************************************************************************/
/*  hash_set.h                                                            */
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

#include <cstddef>
#include <functional>
#include <unordered_set>

template <typename T, typename Hasher = std::hash<T>>
class HashSet {
	std::unordered_set<T, Hasher> set;

public:
	bool has(const T &p_val) const { return set.find(p_val) != set.end(); }
	bool contains(const T &p_val) const { return has(p_val); }

	bool insert(const T &p_val) { return set.insert(p_val).second; }
	bool insert(T &&p_val) { return set.insert(std::move(p_val)).second; }

	bool erase(const T &p_val) { return set.erase(p_val) > 0; }
	void clear() { set.clear(); }
	void reserve(size_t p_count) { set.reserve(p_count); }

	size_t size() const { return set.size(); }
	bool is_empty() const { return set.empty(); }

	auto begin() { return set.begin(); }
	auto end() { return set.end(); }
	auto begin() const { return set.begin(); }
	auto end() const { return set.end(); }
};
