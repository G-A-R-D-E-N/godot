/**************************************************************************/
/*  garden_baker_meshes_gaps_arrays.cpp                                   */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

#include "garden_baker_meshes_gaps_arrays.h"

#include "garden_baker_json.h"

#include <string>

namespace GardenBakerMeshesGaps {

namespace {

bool read_nested_vec2(const Array &p_a, PackedVector2Array &r_out, std::string &r_err) {
	r_out.resize(p_a.size());
	for (int64_t i = 0; i < p_a.size(); i++) {
		const Array pt = p_a[i];
		if (pt.size() != 2 || !all_nums(pt, 2)) {
			r_err = "nested Vector2 element must have 2 numbers";
			return false;
		}
		r_out.write[i] = Vector2(static_cast<real_t>(double(pt[0])), static_cast<real_t>(double(pt[1])));
	}
	return true;
}

bool read_nested_vec3(const Array &p_a, PackedVector3Array &r_out, std::string &r_err) {
	r_out.resize(p_a.size());
	for (int64_t i = 0; i < p_a.size(); i++) {
		const Array pt = p_a[i];
		if (pt.size() != 3 || !all_nums(pt, 3)) {
			r_err = "nested Vector3 element must have 3 numbers";
			return false;
		}
		r_out.write[i] = Vector3(static_cast<real_t>(double(pt[0])), static_cast<real_t>(double(pt[1])), static_cast<real_t>(double(pt[2])));
	}
	return true;
}

bool read_nested_color(const Array &p_a, PackedColorArray &r_out, std::string &r_err) {
	r_out.resize(p_a.size());
	for (int64_t i = 0; i < p_a.size(); i++) {
		const Array c = p_a[i];
		if ((c.size() != 3 && c.size() != 4) || !all_nums(c, 3)) {
			r_err = "nested Color element must have 3 or 4 numbers";
			return false;
		}
		const float al = (c.size() == 4 && is_num(c[3])) ? static_cast<float>(double(c[3])) : 1.0f;
		r_out.write[i] = Color(static_cast<float>(double(c[0])), static_cast<float>(double(c[1])), static_cast<float>(double(c[2])), al);
	}
	return true;
}

} // namespace

bool is_num(const Variant &p_v) {
	return p_v.get_type() == Variant::INT || p_v.get_type() == Variant::FLOAT;
}

bool all_nums(const Array &p_a, int64_t p_count) {
	if (p_a.size() < p_count) {
		return false;
	}
	for (int64_t i = 0; i < p_count; i++) {
		if (!is_num(p_a[i])) {
			return false;
		}
	}
	return true;
}

Dictionary clone_without(const Dictionary &p_src, const char *p_skip) {
	Dictionary dst;
	const Array keys = p_src.keys();
	for (int64_t i = 0; i < keys.size(); i++) {
		if (p_skip != nullptr && String(keys[i]) == p_skip) {
			continue;
		}
		dst[keys[i]] = p_src[keys[i]];
	}
	return dst;
}

bool decode_b64_key(const Dictionary &p_src, const char *p_b64, const char *p_dst, Dictionary &r_dst) {
	if (!p_src.has(p_b64)) {
		return true;
	}
	if (p_src[p_b64].get_type() != Variant::STRING) {
		r_dst["__err"] = String::utf8((std::string(p_b64) + " must be a base64 string").c_str());
		return false;
	}
	PackedByteArray bytes;
	std::string err;
	if (!GardenBakerCApi::base64_decode(String(p_src[p_b64]).std_string(), bytes, err)) {
		r_dst["__err"] = String::utf8(err.c_str());
		return false;
	}
	r_dst[p_dst] = bytes;
	return true;
}

bool read_i32_array(const Variant &p_v, PackedInt32Array &r_out, std::string &r_err) {
	if (p_v.get_type() == Variant::PACKED_INT32_ARRAY) {
		r_out = p_v;
		return true;
	}
	if (p_v.get_type() != Variant::ARRAY) {
		r_err = "expected integer array";
		return false;
	}
	const Array a = p_v;
	r_out.resize(a.size());
	for (int64_t i = 0; i < a.size(); i++) {
		if (!is_num(a[i])) {
			r_err = "integer array contains non-numeric element";
			return false;
		}
		r_out.write[i] = static_cast<int32_t>(int64_t(a[i]));
	}
	return true;
}

bool read_f32_array(const Variant &p_v, PackedFloat32Array &r_out, std::string &r_err) {
	if (p_v.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		r_out = p_v;
		return true;
	}
	if (p_v.get_type() != Variant::ARRAY) {
		r_err = "expected number array";
		return false;
	}
	const Array a = p_v;
	r_out.resize(a.size());
	for (int64_t i = 0; i < a.size(); i++) {
		if (!is_num(a[i])) {
			r_err = "number array contains non-numeric element";
			return false;
		}
		r_out.write[i] = static_cast<float>(double(a[i]));
	}
	return true;
}

bool read_byte_field(const Variant &p_v, PackedByteArray &r_out, std::string &r_err) {
	if (p_v.get_type() == Variant::PACKED_BYTE_ARRAY) {
		r_out = p_v;
		return true;
	}
	if (p_v.get_type() == Variant::STRING) {
		return GardenBakerCApi::base64_decode(String(p_v).std_string(), r_out, r_err);
	}
	if (p_v.get_type() != Variant::ARRAY) {
		r_err = "expected byte array or base64 string";
		return false;
	}
	const Array a = p_v;
	r_out.resize(a.size());
	for (int64_t i = 0; i < a.size(); i++) {
		if (!is_num(a[i])) {
			r_err = "byte array contains non-numeric element";
			return false;
		}
		const int64_t v = int64_t(a[i]);
		if (v < 0 || v > 255) {
			r_err = "byte value out of range [0, 255]";
			return false;
		}
		r_out.write[i] = static_cast<uint8_t>(v);
	}
	return true;
}

bool read_str_array(const Variant &p_v, PackedStringArray &r_out, std::string &r_err) {
	if (p_v.get_type() == Variant::PACKED_STRING_ARRAY) {
		r_out = p_v;
		return true;
	}
	if (p_v.get_type() != Variant::ARRAY) {
		r_err = "expected string array";
		return false;
	}
	const Array a = p_v;
	r_out.resize(a.size());
	for (int64_t i = 0; i < a.size(); i++) {
		if (a[i].get_type() != Variant::STRING && a[i].get_type() != Variant::STRING_NAME) {
			r_err = "string array contains non-string element";
			return false;
		}
		r_out.write[i] = String(a[i]);
	}
	return true;
}

bool read_vec2_array(const Variant &p_v, PackedVector2Array &r_out, std::string &r_err) {
	if (p_v.get_type() == Variant::PACKED_VECTOR2_ARRAY) {
		r_out = p_v;
		return true;
	}
	if (p_v.get_type() != Variant::ARRAY) {
		r_err = "expected Vector2 array";
		return false;
	}
	const Array a = p_v;
	if (a.is_empty()) {
		r_out.clear();
		return true;
	}
	if (a[0].get_type() == Variant::ARRAY) {
		return read_nested_vec2(a, r_out, r_err);
	}
	PackedFloat32Array flat;
	if (!read_f32_array(p_v, flat, r_err) || (flat.size() % 2) != 0) {
		if (r_err.empty()) {
			r_err = "flat Vector2 array length must be a multiple of 2";
		}
		return false;
	}
	r_out.resize(flat.size() / 2);
	for (int64_t i = 0; i < r_out.size(); i++) {
		r_out.write[i] = Vector2(flat[i * 2], flat[i * 2 + 1]);
	}
	return true;
}

bool read_vec3_array(const Variant &p_v, PackedVector3Array &r_out, std::string &r_err) {
	if (p_v.get_type() == Variant::PACKED_VECTOR3_ARRAY) {
		r_out = p_v;
		return true;
	}
	if (p_v.get_type() != Variant::ARRAY) {
		r_err = "expected Vector3 array";
		return false;
	}
	const Array a = p_v;
	if (a.is_empty()) {
		r_out.clear();
		return true;
	}
	if (a[0].get_type() == Variant::ARRAY) {
		return read_nested_vec3(a, r_out, r_err);
	}
	PackedFloat32Array flat;
	if (!read_f32_array(p_v, flat, r_err) || (flat.size() % 3) != 0) {
		if (r_err.empty()) {
			r_err = "flat Vector3 array length must be a multiple of 3";
		}
		return false;
	}
	r_out.resize(flat.size() / 3);
	for (int64_t i = 0; i < r_out.size(); i++) {
		r_out.write[i] = Vector3(flat[i * 3], flat[i * 3 + 1], flat[i * 3 + 2]);
	}
	return true;
}

bool read_color_array(const Variant &p_v, PackedColorArray &r_out, std::string &r_err) {
	if (p_v.get_type() == Variant::PACKED_COLOR_ARRAY) {
		r_out = p_v;
		return true;
	}
	if (p_v.get_type() != Variant::ARRAY) {
		r_err = "expected Color array";
		return false;
	}
	const Array a = p_v;
	if (a.is_empty()) {
		r_out.clear();
		return true;
	}
	if (a[0].get_type() == Variant::ARRAY) {
		return read_nested_color(a, r_out, r_err);
	}
	PackedFloat32Array flat;
	if (!read_f32_array(p_v, flat, r_err) || (flat.size() % 4) != 0) {
		if (r_err.empty()) {
			r_err = "flat Color array length must be a multiple of 4";
		}
		return false;
	}
	r_out.resize(flat.size() / 4);
	for (int64_t i = 0; i < r_out.size(); i++) {
		r_out.write[i] = Color(flat[i * 4], flat[i * 4 + 1], flat[i * 4 + 2], flat[i * 4 + 3]);
	}
	return true;
}

} // namespace GardenBakerMeshesGaps
