/**************************************************************************/
/*  vector.h                                                              */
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

#include <cstdint>
#include <new>
#include <utility>
#include <vector>

template <typename T>
class Vector {
	std::vector<T> data;

public:
	struct WriteProxy {
		Vector *owner = nullptr;
		T &operator[](int64_t p_idx) const { return owner->data[static_cast<size_t>(p_idx)]; }
	};
	WriteProxy write{ this };

	Vector() = default;
	Vector(const Vector &p_o) :
			data(p_o.data), write{ this } {}
	Vector(Vector &&p_o) noexcept :
			data(std::move(p_o.data)), write{ this } {}
	Vector &operator=(const Vector &p_o) {
		if (this != &p_o) {
			data = p_o.data;
		}
		return *this;
	}
	Vector &operator=(Vector &&p_o) noexcept {
		if (this != &p_o) {
			data = std::move(p_o.data);
		}
		return *this;
	}

	int64_t size() const { return static_cast<int64_t>(data.size()); }
	bool is_empty() const { return data.empty(); }

	Error resize(int64_t p_size) {
		if (p_size < 0) {
			return ERR_INVALID_PARAMETER;
		}
		try {
			data.resize(static_cast<size_t>(p_size));
		} catch (const std::bad_alloc &) {
			return ERR_OUT_OF_MEMORY;
		}
		return OK;
	}

	void fill(const T &p_val) {
		for (T &elem : data) {
			elem = p_val;
		}
	}

	void set(int64_t p_idx, const T &p_val) {
		if (p_idx >= 0 && p_idx < size()) {
			data[static_cast<size_t>(p_idx)] = p_val;
		}
	}

	Vector duplicate() const { return *this; }

	void clear() { data.clear(); }
	void shrink_to_fit() { data.shrink_to_fit(); }
	void push_back(const T &p_val) { data.push_back(p_val); }
	void push_back(T &&p_val) { data.push_back(std::move(p_val)); }

	const T *ptr() const { return data.empty() ? nullptr : data.data(); }
	T *ptrw() { return data.empty() ? nullptr : data.data(); }

	const T *begin() const { return data.data(); }
	const T *end() const { return data.data() + data.size(); }
	T *begin() { return data.data(); }
	T *end() { return data.data() + data.size(); }

	const T &operator[](int64_t p_idx) const { return data[static_cast<size_t>(p_idx)]; }
	T &operator[](int64_t p_idx) { return data[static_cast<size_t>(p_idx)]; }

	bool operator==(const Vector &p_o) const { return data == p_o.data; }
	bool operator!=(const Vector &p_o) const { return data != p_o.data; }
};
