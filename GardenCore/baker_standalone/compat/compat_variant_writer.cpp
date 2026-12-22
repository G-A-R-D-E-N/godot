/**************************************************************************/
/*  compat_variant_writer.cpp                                             */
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

#include "core/variant/variant_parser.h"

#include <cmath>
#include <iomanip>
#include <locale>
#include <sstream>
#include <string>

namespace {

void append_num(std::string &r_out, double p_v) {
	if (std::isnan(p_v)) {
		r_out.append("nan");
		return;
	}
	if (std::isinf(p_v)) {
		r_out.append(p_v < 0.0 ? "-inf" : "inf");
		return;
	}
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << std::setprecision(9) << p_v;
	std::string s = oss.str();
	if (s.find('.') == std::string::npos && s.find('e') == std::string::npos && s.find('E') == std::string::npos) {
		s.append(".0");
	}
	r_out.append(s);
}

void append_quoted(std::string &r_out, const String &p_s) {
	r_out.push_back('"');
	r_out.append(p_s.c_escape().std_string());
	r_out.push_back('"');
}

void write_variant_text(const Variant &p_v, std::string &r_out);

void append_vec_bytes(const PackedByteArray &p_arr, std::string &r_out) {
	r_out.append("PackedByteArray(");
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.append(", ");
		}
		r_out.append(std::to_string(static_cast<unsigned int>(p_arr[i])));
	}
	r_out.push_back(')');
}

template <typename IntVec>
void append_vec_ints(const char *p_type, const IntVec &p_arr, std::string &r_out) {
	r_out.append(p_type);
	r_out.push_back('(');
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.append(", ");
		}
		r_out.append(std::to_string(static_cast<int64_t>(p_arr[i])));
	}
	r_out.push_back(')');
}

template <typename FloatVec>
void append_vec_floats(const char *p_type, const FloatVec &p_arr, std::string &r_out) {
	r_out.append(p_type);
	r_out.push_back('(');
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.append(", ");
		}
		append_num(r_out, static_cast<double>(p_arr[i]));
	}
	r_out.push_back(')');
}

void append_packed_strings(const PackedStringArray &p_arr, std::string &r_out) {
	r_out.append("PackedStringArray(");
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.append(", ");
		}
		append_quoted(r_out, p_arr[i]);
	}
	r_out.push_back(')');
}

void append_packed_vec2(const PackedVector2Array &p_arr, std::string &r_out) {
	r_out.append("PackedVector2Array(");
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.append(", ");
		}
		append_num(r_out, p_arr[i].x);
		r_out.append(", ");
		append_num(r_out, p_arr[i].y);
	}
	r_out.push_back(')');
}

void append_packed_vec3(const PackedVector3Array &p_arr, std::string &r_out) {
	r_out.append("PackedVector3Array(");
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.append(", ");
		}
		append_num(r_out, p_arr[i].x);
		r_out.append(", ");
		append_num(r_out, p_arr[i].y);
		r_out.append(", ");
		append_num(r_out, p_arr[i].z);
	}
	r_out.push_back(')');
}

void append_packed_vec4(const PackedVector4Array &p_arr, std::string &r_out) {
	r_out.append("PackedVector4Array(");
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.append(", ");
		}
		append_num(r_out, p_arr[i].x);
		r_out.append(", ");
		append_num(r_out, p_arr[i].y);
		r_out.append(", ");
		append_num(r_out, p_arr[i].z);
		r_out.append(", ");
		append_num(r_out, p_arr[i].w);
	}
	r_out.push_back(')');
}

void append_packed_colors(const PackedColorArray &p_arr, std::string &r_out) {
	r_out.append("PackedColorArray(");
	for (int64_t i = 0; i < p_arr.size(); i++) {
		if (i > 0) {
			r_out.append(", ");
		}
		append_num(r_out, p_arr[i].r);
		r_out.append(", ");
		append_num(r_out, p_arr[i].g);
		r_out.append(", ");
		append_num(r_out, p_arr[i].b);
		r_out.append(", ");
		append_num(r_out, p_arr[i].a);
	}
	r_out.push_back(')');
}

void append_math_variant(const Variant &p_v, std::string &r_out) {
	switch (p_v.get_type()) {
		case Variant::VECTOR2: {
			const Vector2 v = p_v;
			r_out.append("Vector2(");
			append_num(r_out, v.x);
			r_out.append(", ");
			append_num(r_out, v.y);
			r_out.push_back(')');
			return;
		}
		case Variant::VECTOR3: {
			const Vector3 v = p_v;
			r_out.append("Vector3(");
			append_num(r_out, v.x);
			r_out.append(", ");
			append_num(r_out, v.y);
			r_out.append(", ");
			append_num(r_out, v.z);
			r_out.push_back(')');
			return;
		}
		case Variant::VECTOR4: {
			const Vector4 v = p_v;
			r_out.append("Vector4(");
			append_num(r_out, v.x);
			r_out.append(", ");
			append_num(r_out, v.y);
			r_out.append(", ");
			append_num(r_out, v.z);
			r_out.append(", ");
			append_num(r_out, v.w);
			r_out.push_back(')');
			return;
		}
		case Variant::COLOR: {
			const Color c = p_v;
			r_out.append("Color(");
			append_num(r_out, c.r);
			r_out.append(", ");
			append_num(r_out, c.g);
			r_out.append(", ");
			append_num(r_out, c.b);
			r_out.append(", ");
			append_num(r_out, c.a);
			r_out.push_back(')');
			return;
		}
		case Variant::QUATERNION: {
			const Quaternion q = p_v;
			r_out.append("Quaternion(");
			append_num(r_out, q.x);
			r_out.append(", ");
			append_num(r_out, q.y);
			r_out.append(", ");
			append_num(r_out, q.z);
			r_out.append(", ");
			append_num(r_out, q.w);
			r_out.push_back(')');
			return;
		}
		case Variant::AABB: {
			const AABB a = p_v;
			r_out.append("AABB(");
			append_num(r_out, a.position.x);
			r_out.append(", ");
			append_num(r_out, a.position.y);
			r_out.append(", ");
			append_num(r_out, a.position.z);
			r_out.append(", ");
			append_num(r_out, a.size.x);
			r_out.append(", ");
			append_num(r_out, a.size.y);
			r_out.append(", ");
			append_num(r_out, a.size.z);
			r_out.push_back(')');
			return;
		}
		case Variant::TRANSFORM3D: {
			const Transform3D t = p_v;
			r_out.append("Transform3D(");
			for (int r = 0; r < 3; r++) {
				append_num(r_out, t.basis.rows[r][0]);
				r_out.append(", ");
				append_num(r_out, t.basis.rows[r][1]);
				r_out.append(", ");
				append_num(r_out, t.basis.rows[r][2]);
				r_out.append(", ");
			}
			append_num(r_out, t.origin.x);
			r_out.append(", ");
			append_num(r_out, t.origin.y);
			r_out.append(", ");
			append_num(r_out, t.origin.z);
			r_out.push_back(')');
			return;
		}
		case Variant::BASIS: {
			const Basis b = p_v;
			r_out.append("Basis(");
			for (int r = 0; r < 3; r++) {
				if (r > 0) {
					r_out.append(", ");
				}
				append_num(r_out, b.rows[r][0]);
				r_out.append(", ");
				append_num(r_out, b.rows[r][1]);
				r_out.append(", ");
				append_num(r_out, b.rows[r][2]);
			}
			r_out.push_back(')');
			return;
		}
		default:
			r_out.append("null");
			return;
	}
}

void append_container_variant(const Variant &p_v, std::string &r_out) {
	if (p_v.get_type() == Variant::ARRAY) {
		const Array arr = p_v;
		r_out.push_back('[');
		for (int64_t i = 0; i < arr.size(); i++) {
			if (i > 0) {
				r_out.append(", ");
			}
			write_variant_text(arr[i], r_out);
		}
		r_out.push_back(']');
		return;
	}
	const Dictionary dict = p_v;
	const Array keys = dict.keys();
	r_out.push_back('{');
	for (int64_t i = 0; i < keys.size(); i++) {
		if (i > 0) {
			r_out.append(", ");
		}
		write_variant_text(keys[i], r_out);
		r_out.append(": ");
		write_variant_text(dict[keys[i]], r_out);
	}
	r_out.push_back('}');
}

bool append_packed_variant(const Variant &p_v, std::string &r_out) {
	switch (p_v.get_type()) {
		case Variant::PACKED_BYTE_ARRAY:
			append_vec_bytes(PackedByteArray(p_v), r_out);
			return true;
		case Variant::PACKED_INT32_ARRAY:
			append_vec_ints("PackedInt32Array", PackedInt32Array(p_v), r_out);
			return true;
		case Variant::PACKED_INT64_ARRAY:
			append_vec_ints("PackedInt64Array", PackedInt64Array(p_v), r_out);
			return true;
		case Variant::PACKED_FLOAT32_ARRAY:
			append_vec_floats("PackedFloat32Array", PackedFloat32Array(p_v), r_out);
			return true;
		case Variant::PACKED_FLOAT64_ARRAY:
			append_vec_floats("PackedFloat64Array", PackedFloat64Array(p_v), r_out);
			return true;
		case Variant::PACKED_STRING_ARRAY:
			append_packed_strings(PackedStringArray(p_v), r_out);
			return true;
		case Variant::PACKED_VECTOR2_ARRAY:
			append_packed_vec2(PackedVector2Array(p_v), r_out);
			return true;
		case Variant::PACKED_VECTOR3_ARRAY:
			append_packed_vec3(PackedVector3Array(p_v), r_out);
			return true;
		case Variant::PACKED_VECTOR4_ARRAY:
			append_packed_vec4(PackedVector4Array(p_v), r_out);
			return true;
		case Variant::PACKED_COLOR_ARRAY:
			append_packed_colors(PackedColorArray(p_v), r_out);
			return true;
		default:
			return false;
	}
}

void write_variant_text(const Variant &p_v, std::string &r_out) {
	if (append_packed_variant(p_v, r_out)) {
		return;
	}
	switch (p_v.get_type()) {
		case Variant::NIL:
			r_out.append("null");
			return;
		case Variant::BOOL:
			r_out.append(bool(p_v) ? "true" : "false");
			return;
		case Variant::INT:
			r_out.append(std::to_string(int64_t(p_v)));
			return;
		case Variant::FLOAT:
			append_num(r_out, double(p_v));
			return;
		case Variant::STRING:
			append_quoted(r_out, String(p_v));
			return;
		case Variant::STRING_NAME:
			r_out.push_back('&');
			append_quoted(r_out, String(p_v));
			return;
		case Variant::NODE_PATH: {
			const NodePath np = p_v;
			std::string path_str = np.is_absolute() ? "/" : "";
			for (int i = 0; i < np.get_name_count(); i++) {
				if (i > 0) {
					path_str.push_back('/');
				}
				path_str.append(np.get_name(i).as_string().std_string());
			}
			for (int i = 0; i < np.get_subname_count(); i++) {
				path_str.push_back(':');
				path_str.append(np.get_subname(i).as_string().std_string());
			}
			r_out.append("NodePath(");
			append_quoted(r_out, String(path_str));
			r_out.push_back(')');
			return;
		}
		case Variant::ARRAY:
		case Variant::DICTIONARY:
			append_container_variant(p_v, r_out);
			return;
		default:
			append_math_variant(p_v, r_out);
			return;
	}
}

} // namespace

Error VariantWriter::write_to_string(const Variant &p_variant, String &r_string, bool /*p_full_objects*/) {
	std::string out;
	write_variant_text(p_variant, out);
	r_string = String(std::move(out));
	return OK;
}
