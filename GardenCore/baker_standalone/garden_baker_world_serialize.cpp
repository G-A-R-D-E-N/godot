/**************************************************************************/
/*  garden_baker_world_serialize.cpp                                      */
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
#include <iomanip>
#include <locale>
#include <sstream>

namespace GardenBakerWorldApi {

namespace {

void append_double(std::string &r_out, double p_val) {
	if (!std::isfinite(p_val)) {
		r_out.append("null");
		return;
	}
	const double norm = (p_val == 0.0) ? 0.0 : p_val;
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << std::setprecision(17) << norm;
	r_out.append(oss.str());
}

template <typename T>
void append_int_vector(std::string &r_out, const Vector<T> &p_arr) {
	r_out.push_back('[');
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.push_back(',');
		}
		r_out.append(std::to_string(static_cast<int64_t>(p_arr[i])));
	}
	r_out.push_back(']');
}

template <typename T>
void append_float_vector(std::string &r_out, const Vector<T> &p_arr) {
	r_out.push_back('[');
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.push_back(',');
		}
		append_double(r_out, static_cast<double>(p_arr[i]));
	}
	r_out.push_back(']');
}

void append_vec2_vector(std::string &r_out, const PackedVector2Array &p_arr) {
	r_out.push_back('[');
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.push_back(',');
		}
		append_double(r_out, static_cast<double>(p_arr[i].x));
		r_out.push_back(',');
		append_double(r_out, static_cast<double>(p_arr[i].y));
	}
	r_out.push_back(']');
}

void append_vec3_vector(std::string &r_out, const PackedVector3Array &p_arr) {
	r_out.push_back('[');
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.push_back(',');
		}
		append_double(r_out, static_cast<double>(p_arr[i].x));
		r_out.push_back(',');
		append_double(r_out, static_cast<double>(p_arr[i].y));
		r_out.push_back(',');
		append_double(r_out, static_cast<double>(p_arr[i].z));
	}
	r_out.push_back(']');
}

void append_color_vector(std::string &r_out, const PackedColorArray &p_arr) {
	r_out.push_back('[');
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.push_back(',');
		}
		append_double(r_out, static_cast<double>(p_arr[i].r));
		r_out.push_back(',');
		append_double(r_out, static_cast<double>(p_arr[i].g));
		r_out.push_back(',');
		append_double(r_out, static_cast<double>(p_arr[i].b));
		r_out.push_back(',');
		append_double(r_out, static_cast<double>(p_arr[i].a));
	}
	r_out.push_back(']');
}

void append_string_vector(std::string &r_out, const PackedStringArray &p_arr) {
	r_out.push_back('[');
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.push_back(',');
		}
		GardenBakerCApi::append_json_string(r_out, p_arr[i].std_string());
	}
	r_out.push_back(']');
}

void append_aabb(std::string &r_out, const AABB &p_box) {
	r_out.push_back('[');
	append_double(r_out, static_cast<double>(p_box.position.x));
	r_out.push_back(',');
	append_double(r_out, static_cast<double>(p_box.position.y));
	r_out.push_back(',');
	append_double(r_out, static_cast<double>(p_box.position.z));
	r_out.push_back(',');
	append_double(r_out, static_cast<double>(p_box.size.x));
	r_out.push_back(',');
	append_double(r_out, static_cast<double>(p_box.size.y));
	r_out.push_back(',');
	append_double(r_out, static_cast<double>(p_box.size.z));
	r_out.push_back(']');
}

} // namespace

void append_world_variant_json(std::string &r_out, const Variant &p_val) {
	switch (p_val.get_type()) {
		case Variant::NIL:
			r_out.append("null");
			break;
		case Variant::BOOL:
			r_out.append(bool(p_val) ? "true" : "false");
			break;
		case Variant::INT:
			r_out.append(std::to_string(static_cast<int64_t>(p_val)));
			break;
		case Variant::FLOAT:
			append_double(r_out, static_cast<double>(p_val));
			break;
		case Variant::STRING:
		case Variant::STRING_NAME:
			GardenBakerCApi::append_json_string(r_out, String(p_val).std_string());
			break;
		case Variant::PACKED_BYTE_ARRAY: {
			const PackedByteArray b = p_val;
			GardenBakerCApi::append_json_string(r_out, GardenBakerCApi::base64_encode(b.ptr(), static_cast<size_t>(b.size())));
			break;
		}
		case Variant::PACKED_INT32_ARRAY:
			append_int_vector(r_out, PackedInt32Array(p_val));
			break;
		case Variant::PACKED_INT64_ARRAY:
			append_int_vector(r_out, PackedInt64Array(p_val));
			break;
		case Variant::PACKED_FLOAT32_ARRAY:
			append_float_vector(r_out, PackedFloat32Array(p_val));
			break;
		case Variant::PACKED_FLOAT64_ARRAY:
			append_float_vector(r_out, PackedFloat64Array(p_val));
			break;
		case Variant::PACKED_VECTOR2_ARRAY:
			append_vec2_vector(r_out, PackedVector2Array(p_val));
			break;
		case Variant::PACKED_VECTOR3_ARRAY:
			append_vec3_vector(r_out, PackedVector3Array(p_val));
			break;
		case Variant::PACKED_COLOR_ARRAY:
			append_color_vector(r_out, PackedColorArray(p_val));
			break;
		case Variant::PACKED_STRING_ARRAY:
			append_string_vector(r_out, PackedStringArray(p_val));
			break;
		case Variant::VECTOR2: {
			const Vector2 v = p_val;
			r_out.push_back('[');
			append_double(r_out, static_cast<double>(v.x));
			r_out.push_back(',');
			append_double(r_out, static_cast<double>(v.y));
			r_out.push_back(']');
			break;
		}
		case Variant::VECTOR3: {
			const Vector3 v = p_val;
			r_out.push_back('[');
			append_double(r_out, static_cast<double>(v.x));
			r_out.push_back(',');
			append_double(r_out, static_cast<double>(v.y));
			r_out.push_back(',');
			append_double(r_out, static_cast<double>(v.z));
			r_out.push_back(']');
			break;
		}
		case Variant::COLOR: {
			const Color c = p_val;
			r_out.push_back('[');
			append_double(r_out, static_cast<double>(c.r));
			r_out.push_back(',');
			append_double(r_out, static_cast<double>(c.g));
			r_out.push_back(',');
			append_double(r_out, static_cast<double>(c.b));
			r_out.push_back(',');
			append_double(r_out, static_cast<double>(c.a));
			r_out.push_back(']');
			break;
		}
		case Variant::AABB:
			append_aabb(r_out, AABB(p_val));
			break;
		case Variant::ARRAY: {
			const Array arr = p_val;
			r_out.push_back('[');
			for (int64_t i = 0; i < arr.size(); i++) {
				if (i > 0) {
					r_out.push_back(',');
				}
				append_world_variant_json(r_out, arr[i]);
			}
			r_out.push_back(']');
			break;
		}
		case Variant::DICTIONARY:
			append_world_dict_json(r_out, Dictionary(p_val));
			break;
		default:
			r_out.append("null");
			break;
	}
}

void append_world_dict_json(std::string &r_out, const Dictionary &p_dict) {
	r_out.push_back('{');
	const Array keys = p_dict.keys();
	for (int64_t i = 0; i < keys.size(); i++) {
		if (i > 0) {
			r_out.push_back(',');
		}
		GardenBakerCApi::append_json_string(r_out, String(keys[i]).std_string());
		r_out.push_back(':');
		append_world_variant_json(r_out, p_dict[keys[i]]);
	}
	r_out.push_back('}');
}

} // namespace GardenBakerWorldApi
