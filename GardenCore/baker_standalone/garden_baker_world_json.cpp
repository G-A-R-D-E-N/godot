/**************************************************************************/
/*  garden_baker_world_json.cpp                                           */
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

#include "garden_baker_world_json.h"

#include "garden_baker_json.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace GardenBakerWorldApi {

using GardenBakerCApi::base64_decode;
using GardenBakerCApi::make_error_json;
using GardenBakerCApi::parse_json_value;

bool is_json_number(const Variant &p_val) {
	return p_val.get_type() == Variant::INT || p_val.get_type() == Variant::FLOAT;
}

bool json_to_byte_array(const Variant &p_val, PackedByteArray &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::PACKED_BYTE_ARRAY) {
		r_out = p_val;
		return true;
	}
	if (p_val.get_type() == Variant::STRING) {
		return base64_decode(String(p_val).std_string(), r_out, r_err);
	}
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "Expected base64 string or array of byte values";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (!is_json_number(src[i])) {
			r_err = "Byte array element must be a number";
			return false;
		}
		const double dv = double(src[i]);
		if (!std::isfinite(dv) || dv != std::floor(dv) || dv < 0.0 || dv > 255.0) {
			r_err = "Byte array element must be an integer in [0, 255]";
			return false;
		}
		r_out.push_back(static_cast<uint8_t>(dv));
	}
	return true;
}

bool json_to_i32_array(const Variant &p_val, PackedInt32Array &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::PACKED_INT32_ARRAY) {
		r_out = p_val;
		return true;
	}
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "Expected JSON array of int32 values";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (!is_json_number(src[i])) {
			r_err = "Int32 array element must be a number";
			return false;
		}
		const double dv = double(src[i]);
		if (!std::isfinite(dv) || dv != std::floor(dv) ||
				dv < static_cast<double>(std::numeric_limits<int32_t>::min()) ||
				dv > static_cast<double>(std::numeric_limits<int32_t>::max())) {
			r_err = "Int32 array element out of range";
			return false;
		}
		r_out.push_back(static_cast<int32_t>(dv));
	}
	return true;
}

bool json_to_f32_array(const Variant &p_val, PackedFloat32Array &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		r_out = p_val;
		return true;
	}
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "Expected JSON array of float32 values";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (!is_json_number(src[i])) {
			r_err = "Float32 array element must be a number";
			return false;
		}
		const double dv = double(src[i]);
		const float fv = static_cast<float>(dv);
		if (!std::isfinite(dv) || !std::isfinite(fv)) {
			r_err = "Float32 array element must be finite";
			return false;
		}
		r_out.push_back(fv);
	}
	return true;
}

bool json_to_f64_array(const Variant &p_val, PackedFloat64Array &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::PACKED_FLOAT64_ARRAY) {
		r_out = p_val;
		return true;
	}
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "Expected JSON array of float64 values";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (!is_json_number(src[i])) {
			r_err = "Float64 array element must be a number";
			return false;
		}
		const double dv = double(src[i]);
		if (!std::isfinite(dv)) {
			r_err = "Float64 array element must be finite";
			return false;
		}
		r_out.push_back(dv);
	}
	return true;
}

bool json_to_vec3_array(const Variant &p_val, PackedVector3Array &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::PACKED_VECTOR3_ARRAY) {
		r_out = p_val;
		return true;
	}
	PackedFloat64Array flat;
	if (!json_to_f64_array(p_val, flat, r_err) || (flat.size() % 3) != 0) {
		if (r_err.empty()) {
			r_err = "Vector3 array length must be a multiple of 3";
		}
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < flat.size(); i += 3) {
		const Vector3 v(static_cast<real_t>(flat[i]), static_cast<real_t>(flat[i + 1]), static_cast<real_t>(flat[i + 2]));
		if (!v.is_finite()) {
			r_err = "Vector3 array element must be finite";
			return false;
		}
		r_out.push_back(v);
	}
	return true;
}

bool parse_request_object(const char *p_json, Dictionary &r_out, std::string &r_err) {
	if (p_json == nullptr || p_json[0] == '\0') {
		r_err = "Request JSON is null or empty";
		return false;
	}
	Variant root;
	if (!parse_json_value(p_json, root, r_err)) {
		return false;
	}
	if (root.get_type() != Variant::DICTIONARY) {
		r_err = "Request JSON must be an object";
		return false;
	}
	r_out = Dictionary(root);
	return true;
}

char *alloc_world_c_string(const std::string &p_str) {
	char *buf = static_cast<char *>(std::malloc(p_str.size() + 1));
	if (buf == nullptr) {
		return nullptr;
	}
	if (!p_str.empty()) {
		std::memcpy(buf, p_str.data(), p_str.size());
	}
	buf[p_str.size()] = '\0';
	return buf;
}

bool set_world_result_json(char **r_result_json, const std::string &p_json) {
	if (r_result_json == nullptr) {
		return true;
	}
	char *buf = alloc_world_c_string(p_json);
	*r_result_json = buf;
	return buf != nullptr;
}

void set_world_error_json_noexcept(char **r_result_json, const char *p_msg) noexcept {
	if (r_result_json == nullptr) {
		return;
	}
	*r_result_json = nullptr;
	try {
		const char *msg = (p_msg != nullptr) ? p_msg : "Unhandled exception";
		set_world_result_json(r_result_json, make_error_json(msg));
	} catch (...) {
		*r_result_json = nullptr;
	}
}

} // namespace GardenBakerWorldApi
