/**************************************************************************/
/*  variant.h                                                             */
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

#include "core/math/math_types.h"
#include "core/string/node_path.h"
#include "core/string/string_name.h"
#include "core/string/ustring.h"
#include "core/templates/vector.h"

#include <any>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

using PackedByteArray = Vector<uint8_t>;
using PackedInt32Array = Vector<int32_t>;
using PackedInt64Array = Vector<int64_t>;
using PackedFloat32Array = Vector<float>;
using PackedFloat64Array = Vector<double>;
using PackedStringArray = Vector<String>;
using PackedVector2Array = Vector<Vector2>;
using PackedVector3Array = Vector<Vector3>;
using PackedColorArray = Vector<Color>;
using PackedVector4Array = Vector<Vector4>;

class Variant;
class Array;
class Dictionary;
class Callable;

class Array {
	std::shared_ptr<std::vector<Variant>> impl;

	void ensure_init() {
		if (!impl) {
			impl = std::make_shared<std::vector<Variant>>();
		}
	}

public:
	Array();
	Array(const Array &) = default;
	Array(Array &&) noexcept = default;
	Array &operator=(const Array &) = default;
	Array &operator=(Array &&) noexcept = default;

	int64_t size() const;
	bool is_empty() const;
	void clear();
	void push_back(const Variant &p_val);
	void push_back(Variant &&p_val);

	Variant &operator[](int64_t p_idx);
	const Variant &operator[](int64_t p_idx) const;

	bool operator==(const Array &p_o) const;
	bool operator!=(const Array &p_o) const { return !(*this == p_o); }
};

class Dictionary {
	struct Impl;
	std::shared_ptr<Impl> impl;

	void ensure_init();

public:
	Dictionary();
	Dictionary(const Dictionary &) = default;
	Dictionary(Dictionary &&) noexcept = default;
	Dictionary &operator=(const Dictionary &) = default;
	Dictionary &operator=(Dictionary &&) noexcept = default;

	int64_t size() const;
	bool is_empty() const;
	void clear();
	bool has(const Variant &p_key) const;
	Variant get(const Variant &p_key, const Variant &p_default) const;
	Variant get(const Variant &p_key) const;
	Array keys() const;

	Variant &operator[](const Variant &p_key);
	Variant operator[](const Variant &p_key) const;

	bool operator==(const Dictionary &p_o) const;
	bool operator!=(const Dictionary &p_o) const { return !(*this == p_o); }
};

class Callable {
	std::shared_ptr<std::function<Variant(const std::vector<Variant> &)>> fn;

public:
	Callable() = default;
	explicit Callable(std::function<Variant(const std::vector<Variant> &)> p_fn) :
			fn(std::make_shared<std::function<Variant(const std::vector<Variant> &)>>(std::move(p_fn))) {}

	bool is_valid() const { return fn && static_cast<bool>(*fn); }

	template <typename... Args>
	Variant call(Args &&...p_args) const;

	bool operator==(const Callable &p_o) const { return fn == p_o.fn; }
};

class Variant {
public:
	enum Type {
		NIL,
		BOOL,
		INT,
		FLOAT,
		STRING,
		VECTOR2,
		VECTOR2I,
		RECT2,
		RECT2I,
		VECTOR3,
		VECTOR3I,
		TRANSFORM2D,
		VECTOR4,
		VECTOR4I,
		PLANE,
		QUATERNION,
		AABB,
		BASIS,
		TRANSFORM3D,
		PROJECTION,
		COLOR,
		STRING_NAME,
		NODE_PATH,
		RID,
		OBJECT,
		CALLABLE,
		SIGNAL,
		DICTIONARY,
		ARRAY,
		PACKED_BYTE_ARRAY,
		PACKED_INT32_ARRAY,
		PACKED_INT64_ARRAY,
		PACKED_FLOAT32_ARRAY,
		PACKED_FLOAT64_ARRAY,
		PACKED_STRING_ARRAY,
		PACKED_VECTOR2_ARRAY,
		PACKED_VECTOR3_ARRAY,
		PACKED_COLOR_ARRAY,
		PACKED_VECTOR4_ARRAY,
		VARIANT_MAX
	};

private:
	Type type = NIL;
	bool bool_val = false;
	int64_t int_val = 0;
	double float_val = 0.0;
	std::any payload;

public:
	Variant() = default;
	Variant(const Variant &) = default;
	Variant(Variant &&) noexcept = default;
	Variant &operator=(const Variant &) = default;
	Variant &operator=(Variant &&) noexcept = default;

	Variant(bool p_v) :
			type(BOOL), bool_val(p_v) {}
	Variant(int32_t p_v) :
			type(INT), int_val(p_v) {}
	Variant(int64_t p_v) :
			type(INT), int_val(p_v) {}
	Variant(uint32_t p_v) :
			type(INT), int_val(static_cast<int64_t>(p_v)) {}
	Variant(uint64_t p_v) :
			type(INT), int_val(static_cast<int64_t>(p_v)) {}
	Variant(float p_v) :
			type(FLOAT), float_val(static_cast<double>(p_v)) {}
	Variant(double p_v) :
			type(FLOAT), float_val(p_v) {}
	Variant(const char *p_v) :
			type(STRING), payload(String(p_v)) {}
	Variant(const String &p_v) :
			type(STRING), payload(p_v) {}
	Variant(const StringName &p_v) :
			type(STRING_NAME), payload(p_v) {}
	Variant(const NodePath &p_v) :
			type(NODE_PATH), payload(p_v) {}
	Variant(const Vector2 &p_v) :
			type(VECTOR2), payload(p_v) {}
	Variant(const Vector2i &p_v) :
			type(VECTOR2I), payload(p_v) {}
	Variant(const Rect2 &p_v) :
			type(RECT2), payload(p_v) {}
	Variant(const Rect2i &p_v) :
			type(RECT2I), payload(p_v) {}
	Variant(const Vector3 &p_v) :
			type(VECTOR3), payload(p_v) {}
	Variant(const Vector3i &p_v) :
			type(VECTOR3I), payload(p_v) {}
	Variant(const Vector4 &p_v) :
			type(VECTOR4), payload(p_v) {}
	Variant(const Vector4i &p_v) :
			type(VECTOR4I), payload(p_v) {}
	Variant(const Color &p_v) :
			type(COLOR), payload(p_v) {}
	Variant(const Plane &p_v) :
			type(PLANE), payload(p_v) {}
	Variant(const Quaternion &p_v) :
			type(QUATERNION), payload(p_v) {}
	Variant(const ::AABB &p_v) :
			type(AABB), payload(p_v) {}
	Variant(const Transform2D &p_v) :
			type(TRANSFORM2D), payload(p_v) {}
	Variant(const Basis &p_v) :
			type(BASIS), payload(p_v) {}
	Variant(const Transform3D &p_v) :
			type(TRANSFORM3D), payload(p_v) {}
	Variant(const Projection &p_v) :
			type(PROJECTION), payload(p_v) {}
	Variant(const PackedByteArray &p_v) :
			type(PACKED_BYTE_ARRAY), payload(p_v) {}
	Variant(const PackedInt32Array &p_v) :
			type(PACKED_INT32_ARRAY), payload(p_v) {}
	Variant(const PackedInt64Array &p_v) :
			type(PACKED_INT64_ARRAY), payload(p_v) {}
	Variant(const PackedFloat32Array &p_v) :
			type(PACKED_FLOAT32_ARRAY), payload(p_v) {}
	Variant(const PackedFloat64Array &p_v) :
			type(PACKED_FLOAT64_ARRAY), payload(p_v) {}
	Variant(const PackedStringArray &p_v) :
			type(PACKED_STRING_ARRAY), payload(p_v) {}
	Variant(const PackedVector2Array &p_v) :
			type(PACKED_VECTOR2_ARRAY), payload(p_v) {}
	Variant(const PackedVector3Array &p_v) :
			type(PACKED_VECTOR3_ARRAY), payload(p_v) {}
	Variant(const PackedColorArray &p_v) :
			type(PACKED_COLOR_ARRAY), payload(p_v) {}
	Variant(const PackedVector4Array &p_v) :
			type(PACKED_VECTOR4_ARRAY), payload(p_v) {}
	Variant(const Array &p_v) :
			type(ARRAY), payload(p_v) {}
	Variant(const Dictionary &p_v) :
			type(DICTIONARY), payload(p_v) {}
	Variant(const Callable &p_v) :
			type(CALLABLE), payload(p_v) {}

	Type get_type() const { return type; }

	operator bool() const {
		switch (type) {
			case BOOL:
				return bool_val;
			case INT:
				return int_val != 0;
			case FLOAT:
				return float_val != 0.0;
			case STRING:
				return !std::any_cast<const String &>(payload).is_empty();
			default:
				return false;
		}
	}

	operator int() const {
		switch (type) {
			case INT:
				return static_cast<int>(int_val);
			case FLOAT:
				return static_cast<int>(float_val);
			case BOOL:
				return bool_val ? 1 : 0;
			default:
				return 0;
		}
	}

	operator int64_t() const {
		switch (type) {
			case INT:
				return int_val;
			case FLOAT:
				return static_cast<int64_t>(float_val);
			case BOOL:
				return bool_val ? 1 : 0;
			default:
				return 0;
		}
	}

	operator float() const {
		switch (type) {
			case FLOAT:
				return static_cast<float>(float_val);
			case INT:
				return static_cast<float>(int_val);
			case BOOL:
				return bool_val ? 1.0f : 0.0f;
			default:
				return 0.0f;
		}
	}

	operator double() const {
		switch (type) {
			case FLOAT:
				return float_val;
			case INT:
				return static_cast<double>(int_val);
			case BOOL:
				return bool_val ? 1.0 : 0.0;
			default:
				return 0.0;
		}
	}

	operator String() const {
		if (type == STRING) {
			return std::any_cast<const String &>(payload);
		}
		if (type == STRING_NAME) {
			return std::any_cast<const StringName &>(payload).as_string();
		}
		return String();
	}

	operator StringName() const {
		if (type == STRING_NAME) {
			return std::any_cast<const StringName &>(payload);
		}
		if (type == STRING) {
			return StringName(std::any_cast<const String &>(payload));
		}
		return StringName();
	}

	operator NodePath() const {
		return (type == NODE_PATH) ? std::any_cast<const NodePath &>(payload) : NodePath();
	}

	operator Vector2() const { return (type == VECTOR2) ? std::any_cast<const Vector2 &>(payload) : Vector2(); }
	operator Vector2i() const { return (type == VECTOR2I) ? std::any_cast<const Vector2i &>(payload) : Vector2i(); }
	operator Rect2() const { return (type == RECT2) ? std::any_cast<const Rect2 &>(payload) : Rect2(); }
	operator Rect2i() const { return (type == RECT2I) ? std::any_cast<const Rect2i &>(payload) : Rect2i(); }
	operator Vector3() const { return (type == VECTOR3) ? std::any_cast<const Vector3 &>(payload) : Vector3(); }
	operator Vector3i() const { return (type == VECTOR3I) ? std::any_cast<const Vector3i &>(payload) : Vector3i(); }
	operator Vector4() const { return (type == VECTOR4) ? std::any_cast<const Vector4 &>(payload) : Vector4(); }
	operator Vector4i() const { return (type == VECTOR4I) ? std::any_cast<const Vector4i &>(payload) : Vector4i(); }
	operator Color() const { return (type == COLOR) ? std::any_cast<const Color &>(payload) : Color(); }
	operator Plane() const { return (type == PLANE) ? std::any_cast<const Plane &>(payload) : Plane(); }
	operator Quaternion() const { return (type == QUATERNION) ? std::any_cast<const Quaternion &>(payload) : Quaternion(); }
	operator ::AABB() const { return (type == AABB) ? std::any_cast<const ::AABB &>(payload) : ::AABB(); }
	operator Transform2D() const { return (type == TRANSFORM2D) ? std::any_cast<const Transform2D &>(payload) : Transform2D(); }
	operator Basis() const { return (type == BASIS) ? std::any_cast<const Basis &>(payload) : Basis(); }
	operator Transform3D() const { return (type == TRANSFORM3D) ? std::any_cast<const Transform3D &>(payload) : Transform3D(); }
	operator Projection() const { return (type == PROJECTION) ? std::any_cast<const Projection &>(payload) : Projection(); }

	operator PackedByteArray() const {
		return (type == PACKED_BYTE_ARRAY) ? std::any_cast<const PackedByteArray &>(payload) : PackedByteArray();
	}
	operator PackedInt32Array() const {
		return (type == PACKED_INT32_ARRAY) ? std::any_cast<const PackedInt32Array &>(payload) : PackedInt32Array();
	}
	operator PackedInt64Array() const {
		return (type == PACKED_INT64_ARRAY) ? std::any_cast<const PackedInt64Array &>(payload) : PackedInt64Array();
	}
	operator PackedFloat32Array() const {
		return (type == PACKED_FLOAT32_ARRAY) ? std::any_cast<const PackedFloat32Array &>(payload) : PackedFloat32Array();
	}
	operator PackedFloat64Array() const {
		return (type == PACKED_FLOAT64_ARRAY) ? std::any_cast<const PackedFloat64Array &>(payload) : PackedFloat64Array();
	}
	operator PackedStringArray() const {
		return (type == PACKED_STRING_ARRAY) ? std::any_cast<const PackedStringArray &>(payload) : PackedStringArray();
	}
	operator PackedVector2Array() const {
		return (type == PACKED_VECTOR2_ARRAY) ? std::any_cast<const PackedVector2Array &>(payload) : PackedVector2Array();
	}
	operator PackedVector3Array() const {
		return (type == PACKED_VECTOR3_ARRAY) ? std::any_cast<const PackedVector3Array &>(payload) : PackedVector3Array();
	}
	operator PackedColorArray() const {
		return (type == PACKED_COLOR_ARRAY) ? std::any_cast<const PackedColorArray &>(payload) : PackedColorArray();
	}
	operator PackedVector4Array() const {
		return (type == PACKED_VECTOR4_ARRAY) ? std::any_cast<const PackedVector4Array &>(payload) : PackedVector4Array();
	}
	operator Array() const { return (type == ARRAY) ? std::any_cast<const Array &>(payload) : Array(); }
	operator Dictionary() const { return (type == DICTIONARY) ? std::any_cast<const Dictionary &>(payload) : Dictionary(); }
	operator Callable() const { return (type == CALLABLE) ? std::any_cast<const Callable &>(payload) : Callable(); }

	bool operator==(const Variant &p_o) const;
	bool operator!=(const Variant &p_o) const { return !(*this == p_o); }
};

inline Array::Array() :
		impl(std::make_shared<std::vector<Variant>>()) {}
inline int64_t Array::size() const {
	return impl ? static_cast<int64_t>(impl->size()) : 0;
}
inline bool Array::is_empty() const {
	return !impl || impl->empty();
}
inline void Array::clear() {
	ensure_init();
	impl->clear();
}
inline void Array::push_back(const Variant &p_val) {
	ensure_init();
	impl->push_back(p_val);
}
inline void Array::push_back(Variant &&p_val) {
	ensure_init();
	impl->push_back(std::move(p_val));
}
inline Variant &Array::operator[](int64_t p_idx) {
	ensure_init();
	return (*impl)[static_cast<size_t>(p_idx)];
}
inline const Variant &Array::operator[](int64_t p_idx) const {
	return (*impl)[static_cast<size_t>(p_idx)];
}
inline bool Array::operator==(const Array &p_o) const {
	if (impl == p_o.impl) {
		return true;
	}
	const int64_t n = size();
	if (n != p_o.size()) {
		return false;
	}
	for (int64_t i = 0; i < n; i++) {
		if ((*this)[i] != p_o[i]) {
			return false;
		}
	}
	return true;
}

struct Dictionary::Impl {
	std::vector<std::pair<Variant, Variant>> items;
};

inline Dictionary::Dictionary() :
		impl(std::make_shared<Impl>()) {}
inline void Dictionary::ensure_init() {
	if (!impl) {
		impl = std::make_shared<Impl>();
	}
}
inline int64_t Dictionary::size() const {
	return impl ? static_cast<int64_t>(impl->items.size()) : 0;
}
inline bool Dictionary::is_empty() const {
	return !impl || impl->items.empty();
}
inline void Dictionary::clear() {
	ensure_init();
	impl->items.clear();
}
inline bool Dictionary::has(const Variant &p_key) const {
	if (!impl) {
		return false;
	}
	for (const auto &kv : impl->items) {
		if (kv.first == p_key) {
			return true;
		}
	}
	return false;
}
inline Variant Dictionary::get(const Variant &p_key, const Variant &p_default) const {
	if (!impl) {
		return p_default;
	}
	for (const auto &kv : impl->items) {
		if (kv.first == p_key) {
			return kv.second;
		}
	}
	return p_default;
}
inline Variant Dictionary::get(const Variant &p_key) const {
	return get(p_key, Variant());
}
inline Array Dictionary::keys() const {
	Array out;
	if (!impl) {
		return out;
	}
	for (const auto &kv : impl->items) {
		out.push_back(kv.first);
	}
	return out;
}
inline Variant &Dictionary::operator[](const Variant &p_key) {
	ensure_init();
	for (auto &kv : impl->items) {
		if (kv.first == p_key) {
			return kv.second;
		}
	}
	impl->items.emplace_back(p_key, Variant());
	return impl->items.back().second;
}
inline Variant Dictionary::operator[](const Variant &p_key) const {
	return get(p_key, Variant());
}
inline bool Dictionary::operator==(const Dictionary &p_o) const {
	if (impl == p_o.impl) {
		return true;
	}
	if (size() != p_o.size()) {
		return false;
	}
	for (const auto &kv : impl->items) {
		if (!p_o.has(kv.first) || p_o.get(kv.first) != kv.second) {
			return false;
		}
	}
	return true;
}

template <typename... Args>
inline Variant Callable::call(Args &&...p_args) const {
	if (!is_valid()) {
		return Variant();
	}
	std::vector<Variant> args;
	args.reserve(sizeof...(Args));
	(args.emplace_back(std::forward<Args>(p_args)), ...);
	return (*fn)(args);
}

inline bool Variant::operator==(const Variant &p_o) const {
	if (type != p_o.type) {
		if ((type == STRING && p_o.type == STRING_NAME) || (type == STRING_NAME && p_o.type == STRING)) {
			return String(*this) == String(p_o);
		}
		return false;
	}
	switch (type) {
		case NIL:
			return true;
		case BOOL:
			return bool_val == p_o.bool_val;
		case INT:
			return int_val == p_o.int_val;
		case FLOAT:
			return float_val == p_o.float_val;
		case STRING:
			return std::any_cast<const String &>(payload) == std::any_cast<const String &>(p_o.payload);
		case STRING_NAME:
			return std::any_cast<const StringName &>(payload) == std::any_cast<const StringName &>(p_o.payload);
		case NODE_PATH:
			return std::any_cast<const NodePath &>(payload) == std::any_cast<const NodePath &>(p_o.payload);
		case VECTOR2:
			return std::any_cast<const Vector2 &>(payload) == std::any_cast<const Vector2 &>(p_o.payload);
		case VECTOR2I:
			return std::any_cast<const Vector2i &>(payload) == std::any_cast<const Vector2i &>(p_o.payload);
		case RECT2:
			return std::any_cast<const Rect2 &>(payload) == std::any_cast<const Rect2 &>(p_o.payload);
		case RECT2I:
			return std::any_cast<const Rect2i &>(payload) == std::any_cast<const Rect2i &>(p_o.payload);
		case VECTOR3:
			return std::any_cast<const Vector3 &>(payload) == std::any_cast<const Vector3 &>(p_o.payload);
		case VECTOR3I:
			return std::any_cast<const Vector3i &>(payload) == std::any_cast<const Vector3i &>(p_o.payload);
		case VECTOR4:
			return std::any_cast<const Vector4 &>(payload) == std::any_cast<const Vector4 &>(p_o.payload);
		case VECTOR4I:
			return std::any_cast<const Vector4i &>(payload) == std::any_cast<const Vector4i &>(p_o.payload);
		case COLOR:
			return std::any_cast<const Color &>(payload) == std::any_cast<const Color &>(p_o.payload);
		case PLANE:
			return std::any_cast<const Plane &>(payload) == std::any_cast<const Plane &>(p_o.payload);
		case QUATERNION:
			return std::any_cast<const Quaternion &>(payload) == std::any_cast<const Quaternion &>(p_o.payload);
		case AABB:
			return std::any_cast<const ::AABB &>(payload) == std::any_cast<const ::AABB &>(p_o.payload);
		case TRANSFORM2D:
			return std::any_cast<const Transform2D &>(payload) == std::any_cast<const Transform2D &>(p_o.payload);
		case BASIS:
			return std::any_cast<const Basis &>(payload) == std::any_cast<const Basis &>(p_o.payload);
		case TRANSFORM3D:
			return std::any_cast<const Transform3D &>(payload) == std::any_cast<const Transform3D &>(p_o.payload);
		case PROJECTION:
			return std::any_cast<const Projection &>(payload) == std::any_cast<const Projection &>(p_o.payload);
		case ARRAY:
			return std::any_cast<const Array &>(payload) == std::any_cast<const Array &>(p_o.payload);
		case DICTIONARY:
			return std::any_cast<const Dictionary &>(payload) == std::any_cast<const Dictionary &>(p_o.payload);
		case CALLABLE:
			return std::any_cast<const Callable &>(payload) == std::any_cast<const Callable &>(p_o.payload);
		case PACKED_BYTE_ARRAY:
			return std::any_cast<const PackedByteArray &>(payload) == std::any_cast<const PackedByteArray &>(p_o.payload);
		case PACKED_INT32_ARRAY:
			return std::any_cast<const PackedInt32Array &>(payload) == std::any_cast<const PackedInt32Array &>(p_o.payload);
		case PACKED_INT64_ARRAY:
			return std::any_cast<const PackedInt64Array &>(payload) == std::any_cast<const PackedInt64Array &>(p_o.payload);
		case PACKED_FLOAT32_ARRAY:
			return std::any_cast<const PackedFloat32Array &>(payload) == std::any_cast<const PackedFloat32Array &>(p_o.payload);
		case PACKED_FLOAT64_ARRAY:
			return std::any_cast<const PackedFloat64Array &>(payload) == std::any_cast<const PackedFloat64Array &>(p_o.payload);
		case PACKED_STRING_ARRAY:
			return std::any_cast<const PackedStringArray &>(payload) == std::any_cast<const PackedStringArray &>(p_o.payload);
		case PACKED_VECTOR2_ARRAY:
			return std::any_cast<const PackedVector2Array &>(payload) == std::any_cast<const PackedVector2Array &>(p_o.payload);
		case PACKED_VECTOR3_ARRAY:
			return std::any_cast<const PackedVector3Array &>(payload) == std::any_cast<const PackedVector3Array &>(p_o.payload);
		case PACKED_COLOR_ARRAY:
			return std::any_cast<const PackedColorArray &>(payload) == std::any_cast<const PackedColorArray &>(p_o.payload);
		case PACKED_VECTOR4_ARRAY:
			return std::any_cast<const PackedVector4Array &>(payload) == std::any_cast<const PackedVector4Array &>(p_o.payload);
		default:
			return false;
	}
}
