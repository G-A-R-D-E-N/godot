/**************************************************************************/
/*  ref_counted.h                                                         */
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

#include <memory>
#include <utility>

#ifndef GDCLASS
#define GDCLASS(m_class, m_inherits)
#endif

class RefCounted {
public:
	virtual ~RefCounted() = default;
};

template <typename T>
class Ref {
	std::shared_ptr<T> ref;

public:
	Ref() = default;
	explicit Ref(std::shared_ptr<T> p_ptr) :
			ref(std::move(p_ptr)) {}

	template <typename... Args>
	void instantiate(Args &&...p_args) {
		ref = std::make_shared<T>(std::forward<Args>(p_args)...);
	}

	bool is_valid() const { return ref != nullptr; }
	bool is_null() const { return ref == nullptr; }
	void unref() { ref.reset(); }
	T *ptr() const { return ref.get(); }
	T *operator->() const { return ref.get(); }
	T &operator*() const { return *ref; }
};
