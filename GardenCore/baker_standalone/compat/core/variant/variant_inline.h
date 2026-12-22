/**************************************************************************/
/*  variant_inline.h                                                      */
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

// Inline implementations for Array, Dictionary, Callable, and Variant::operator==.
// Included at the bottom of core/variant/variant.h after class declarations.

inline Array::Array() :
		impl(std::make_shared<std::vector<Variant>>()) {}
inline int64_t Array::size() const {
	return impl ? static_cast<int64_t>(impl->size()) : 0;
}
inline bool Array::is_empty() const {
	return !impl || impl->empty();
}
inline Error Array::resize(int64_t p_new_size) {
	if (p_new_size < 0) {
		return ERR_INVALID_PARAMETER;
	}
	ensure_init();
	try {
		impl->resize(static_cast<size_t>(p_new_size));
	} catch (const std::bad_alloc &) {
		return ERR_OUT_OF_MEMORY;
	}
	return OK;
}
inline void Array::clear() {
	ensure_init();
	impl->clear();
}
inline Error Array::resize(int64_t p_new_size) {
	if (p_new_size < 0) {
		return ERR_INVALID_PARAMETER;
	}
	ensure_init();
	try {
		impl->resize(static_cast<size_t>(p_new_size));
	} catch (const std::bad_alloc &) {
		return ERR_OUT_OF_MEMORY;
	}
	return OK;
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
	std::vector<KeyValue<Variant, Variant>> items;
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
		if (kv.key == p_key) {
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
		if (kv.key == p_key) {
			return kv.value;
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
		out.push_back(kv.key);
	}
	return out;
}
inline Variant &Dictionary::operator[](const Variant &p_key) {
	ensure_init();
	for (auto &kv : impl->items) {
		if (kv.key == p_key) {
			return kv.value;
		}
	}
	impl->items.emplace_back(p_key, Variant());
	return impl->items.back().value;
}
inline Variant Dictionary::operator[](const Variant &p_key) const {
	return get(p_key, Variant());
}
inline const KeyValue<Variant, Variant> *Dictionary::begin() const {
	return (impl && !impl->items.empty()) ? impl->items.data() : nullptr;
}
inline const KeyValue<Variant, Variant> *Dictionary::end() const {
	return (impl && !impl->items.empty()) ? (impl->items.data() + impl->items.size()) : nullptr;
}
inline bool Dictionary::operator==(const Dictionary &p_o) const {
	if (impl == p_o.impl) {
		return true;
	}
	if (size() != p_o.size()) {
		return false;
	}
	for (const auto &kv : impl->items) {
		if (!p_o.has(kv.key) || p_o.get(kv.key) != kv.value) {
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
