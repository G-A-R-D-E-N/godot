/**************************************************************************/
/*  baker_placed_transform.cpp                                            */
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

#include "baker_placed_transform.h"

#include "garden_texture_baker.h"

#include "core/variant/variant.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Constraint: no fused multiply-add; the managed reference rounds every multiply and add separately.
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

namespace GardenBaker {

namespace {

struct ShortestDigits {
	char digits[24];
	int count = 0;
	int exp10 = 0;
};

void mul3(const double *p_a, const double *p_b, double *r_out) {
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			r_out[i * 3 + j] = p_a[i * 3] * p_b[j] + p_a[i * 3 + 1] * p_b[3 + j] + p_a[i * 3 + 2] * p_b[6 + j];
		}
	}
}

bool shortest_digits(double p_abs, ShortestDigits &r_out) {
	char buf[64];
	int len = 0;
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
	const std::to_chars_result res = std::to_chars(buf, buf + sizeof(buf) - 1, p_abs, std::chars_format::scientific);
	if (res.ec != std::errc()) {
		return false;
	}
	len = static_cast<int>(res.ptr - buf);
#else
	for (int precision = 0; precision < 17; precision++) {
		len = std::snprintf(buf, sizeof(buf), "%.*e", precision, p_abs);
		if (len <= 0 || len >= static_cast<int>(sizeof(buf))) {
			return false;
		}
		if (std::strtod(buf, nullptr) == p_abs) {
			break;
		}
	}
#endif
	buf[len] = '\0';
	r_out.count = 0;
	int i = 0;
	while (i < len && buf[i] != 'e' && buf[i] != 'E') {
		if (buf[i] >= '0' && buf[i] <= '9' && r_out.count < static_cast<int>(sizeof(r_out.digits))) {
			r_out.digits[r_out.count++] = buf[i];
		}
		i++;
	}
	if (i >= len || r_out.count == 0) {
		return false;
	}
	r_out.exp10 = std::atoi(buf + i + 1);
	while (r_out.count > 1 && r_out.digits[r_out.count - 1] == '0') {
		r_out.count--;
	}
	return true;
}

Dictionary make_error(const char *p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = String(p_msg);
	return out;
}

bool read_floats(const Dictionary &p_spec, const char *p_key, PackedFloat32Array &r_out) {
	if (!p_spec.has(p_key) || p_spec.get(p_key, Variant()).get_type() != Variant::PACKED_FLOAT32_ARRAY) {
		return false;
	}
	r_out = p_spec.get(p_key, PackedFloat32Array());
	return true;
}

} // namespace

void placed_matrix_rows(double p_rx, double p_ry, double p_rz, float p_scale, double r_rows[9]) {
	const double cx = std::cos(-p_rx), sx = std::sin(-p_rx);
	const double cy = std::cos(-p_ry), sy = std::sin(-p_ry);
	const double cz = std::cos(-p_rz), sz = std::sin(-p_rz);
	const double rx[9] = { 1, 0, 0, 0, cx, -sx, 0, sx, cx };
	const double ry[9] = { cy, 0, sy, 0, 1, 0, -sy, 0, cy };
	const double rz[9] = { cz, -sz, 0, sz, cz, 0, 0, 0, 1 };
	double xy[9], fo4[9], swizzled[9], godot[9];
	mul3(rx, ry, xy);
	mul3(xy, rz, fo4);
	const double m[9] = { 1, 0, 0, 0, 0, 1, 0, -1, 0 };
	const double mt[9] = { m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8] };
	mul3(m, fo4, swizzled);
	mul3(swizzled, mt, godot);
	const double s = std::isfinite(p_scale) && p_scale > 0.0f ? static_cast<double>(p_scale) : 1.0;
	const double z = 0.0 * s;
	const double d[9] = { s, z, z, z, s, z, z, z, s };
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			r_rows[i * 3 + j] = d[j] * godot[i * 3] + d[3 + j] * godot[i * 3 + 1] + d[6 + j] * godot[i * 3 + 2];
		}
	}
}

void placed_reference_origin(const float p_position[3], float p_origin_x, float p_origin_y, double r_origin[3]) {
	const double k = static_cast<double>(PLACED_FO4_TO_GODOT);
	const float dx = p_position[0] - p_origin_x;
	const float dy = -(p_position[1] - p_origin_y);
	r_origin[0] = static_cast<double>(dx) * k;
	r_origin[1] = static_cast<double>(p_position[2]) * k;
	r_origin[2] = static_cast<double>(dy) * k;
}

void placed_member_origin(const float p_position[3], double r_origin[3]) {
	const double k = static_cast<double>(PLACED_FO4_TO_GODOT);
	r_origin[0] = static_cast<double>(p_position[0]) * k;
	r_origin[1] = static_cast<double>(p_position[2]) * k;
	r_origin[2] = -static_cast<double>(p_position[1]) * k;
}

// Constraint: matches .NET Core double.ToString("R", InvariantCulture): shortest round-trip digits, E+XX/E-XX past max(17, digits) left or 4 zeros right.
void append_dotnet_double(std::string &r_out, double p_value) {
	if (std::isnan(p_value)) {
		r_out += "NaN";
		return;
	}
	if (std::isinf(p_value)) {
		r_out += p_value < 0.0 ? "-Infinity" : "Infinity";
		return;
	}
	const bool negative = std::signbit(p_value);
	if (p_value == 0.0) {
		r_out += negative ? "-0" : "0";
		return;
	}
	ShortestDigits s;
	if (!shortest_digits(std::fabs(p_value), s)) {
		char fallback[40];
		std::snprintf(fallback, sizeof(fallback), "%.17g", p_value);
		r_out += fallback;
		return;
	}
	if (negative) {
		r_out += '-';
	}
	const int scale = s.exp10 + 1;
	const int max_digits = s.count > 17 ? s.count : 17;
	if (scale > max_digits || scale < -3) {
		r_out += s.digits[0];
		if (s.count > 1) {
			r_out += '.';
			r_out.append(s.digits + 1, static_cast<size_t>(s.count - 1));
		}
		const int e = scale - 1;
		r_out += 'E';
		r_out += e < 0 ? '-' : '+';
		const int abs_e = e < 0 ? -e : e;
		if (abs_e < 10) {
			r_out += '0';
		}
		r_out += std::to_string(abs_e);
	} else if (scale <= 0) {
		r_out += "0.";
		r_out.append(static_cast<size_t>(-scale), '0');
		r_out.append(s.digits, static_cast<size_t>(s.count));
	} else if (scale >= s.count) {
		r_out.append(s.digits, static_cast<size_t>(s.count));
		r_out.append(static_cast<size_t>(scale - s.count), '0');
	} else {
		r_out.append(s.digits, static_cast<size_t>(scale));
		r_out += '.';
		r_out.append(s.digits + scale, static_cast<size_t>(s.count - scale));
	}
}

void append_placed_transform(std::string &r_out, const double p_rows[9], const double p_origin[3]) {
	r_out += "Transform3D(";
	for (int i = 0; i < 9; i++) {
		append_dotnet_double(r_out, p_rows[i]);
		r_out += ", ";
	}
	for (int i = 0; i < 3; i++) {
		append_dotnet_double(r_out, p_origin[i]);
		if (i < 2) {
			r_out += ", ";
		}
	}
	r_out += ')';
}

Dictionary format_placed_transforms_v1(const Dictionary &p_spec) {
	const int mode = static_cast<int>(p_spec.get("mode", PLACED_MODE_REFERENCE));
	if (mode != PLACED_MODE_REFERENCE && mode != PLACED_MODE_MEMBER) {
		return make_error("mode must be 0 (reference) or 1 (member)");
	}
	PackedFloat32Array position, rotation, scale;
	if (!read_floats(p_spec, "position", position) || !read_floats(p_spec, "rotation", rotation) || !read_floats(p_spec, "scale", scale)) {
		return make_error("position, rotation and scale must be PackedFloat32Array");
	}
	const int64_t count = scale.size();
	if (position.size() != count * 3 || rotation.size() != count * 3) {
		return make_error("position and rotation need three floats per scale entry");
	}
	const float origin_x = static_cast<float>(static_cast<double>(p_spec.get("origin_x", 0.0)));
	const float origin_y = static_cast<float>(static_cast<double>(p_spec.get("origin_y", 0.0)));
	PackedStringArray transforms;
	transforms.resize(count);
	String *out = transforms.ptrw();
	const float *pos = position.ptr();
	const float *rot = rotation.ptr();
	const float *scl = scale.ptr();
	std::string text;
	for (int64_t i = 0; i < count; i++) {
		double rows[9];
		double origin[3];
		placed_matrix_rows(rot[i * 3], rot[i * 3 + 1], rot[i * 3 + 2], scl[i], rows);
		if (mode == PLACED_MODE_REFERENCE) {
			placed_reference_origin(pos + i * 3, origin_x, origin_y, origin);
		} else {
			placed_member_origin(pos + i * 3, origin);
		}
		text.clear();
		append_placed_transform(text, rows, origin);
		out[i] = String::utf8(text.c_str(), static_cast<int>(text.size()));
	}
	Dictionary result;
	result["ok"] = true;
	result["version"] = PLACED_TRANSFORM_VERSION;
	result["count"] = count;
	result["transforms"] = transforms;
	return result;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::format_placed_transforms_v1(const Dictionary &p_spec) {
	return GardenBaker::format_placed_transforms_v1(p_spec);
}
