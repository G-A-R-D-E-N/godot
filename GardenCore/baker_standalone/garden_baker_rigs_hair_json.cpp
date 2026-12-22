/**************************************************************************/
/*  garden_baker_rigs_hair_json.cpp                                       */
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

#include "garden_baker_rigs_hair_json.h"

#include "garden_baker_json.h"

#include <cmath>
#include <cstring>

namespace GardenBakerCApi {

namespace {

bool fail_field(const FieldErr &p_err, const char *p_reason) {
	if (p_err.msg != nullptr) {
		*p_err.msg = std::string(p_err.name) + " " + p_reason;
	}
	return false;
}

bool read_exact_int(const Variant &p_val, int32_t &r_out, const FieldErr &p_err) {
	if (p_val.get_type() == Variant::INT) {
		const int64_t iv = int64_t(p_val);
		if (iv < -2147483648LL || iv > 2147483647LL) {
			return fail_field(p_err, "is out of int32 range");
		}
		r_out = static_cast<int32_t>(iv);
		return true;
	}
	if (p_val.get_type() == Variant::FLOAT) {
		const double dv = double(p_val);
		if (!std::isfinite(dv) || dv != std::floor(dv) || dv < -2147483648.0 || dv > 2147483647.0) {
			return fail_field(p_err, "must be a finite int32");
		}
		r_out = static_cast<int32_t>(dv);
		return true;
	}
	return fail_field(p_err, "must be an integer");
}

bool copy_opt_number(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err) {
	if (!p_src.has(p_key)) {
		return true;
	}
	const Variant val = p_src[p_key];
	if (!is_json_num(val) || !std::isfinite(double(val))) {
		r_err = std::string(p_key) + " must be a finite number";
		return false;
	}
	r_dst[p_key] = val;
	return true;
}

bool copy_opt_int(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err) {
	if (!p_src.has(p_key)) {
		return true;
	}
	int32_t iv = 0;
	if (!read_exact_int(p_src[p_key], iv, { p_key, &r_err })) {
		return false;
	}
	r_dst[p_key] = iv;
	return true;
}

bool copy_opt_f32(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err) {
	if (!p_src.has(p_key)) {
		return true;
	}
	PackedFloat32Array arr;
	if (!read_f32_array(p_src[p_key], 1, arr, { p_key, &r_err })) {
		return false;
	}
	r_dst[p_key] = arr;
	return true;
}

bool copy_opt_i32(const Dictionary &p_src, Dictionary &r_dst, const char *p_key, std::string &r_err) {
	if (!p_src.has(p_key)) {
		return true;
	}
	PackedInt32Array arr;
	if (!read_i32_array(p_src[p_key], arr, { p_key, &r_err })) {
		return false;
	}
	r_dst[p_key] = arr;
	return true;
}

void append_b64_bytes_field(std::string &r_out, const char *p_key, const void *p_data, size_t p_bytes) {
	r_out.push_back(',');
	append_json_string(r_out, p_key);
	r_out.push_back(':');
	append_json_string(r_out, base64_encode(static_cast<const uint8_t *>(p_data), p_bytes));
}

void append_int_field(std::string &r_out, const char *p_key, int64_t p_val) {
	r_out.push_back(',');
	append_json_string(r_out, p_key);
	r_out.push_back(':');
	r_out.append(std::to_string(p_val));
}

void append_hair_scalars(std::string &r_out, const Dictionary &p_res) {
	r_out.append(",\"outcome\":");
	append_json_string(r_out, String(p_res.get("outcome", String())).std_string());
	append_int_field(r_out, "cards", int64_t(p_res.get("cards", 0)));
	append_int_field(r_out, "kept", int64_t(p_res.get("kept", 0)));
	append_int_field(r_out, "too_big", int64_t(p_res.get("too_big", 0)));
	append_int_field(r_out, "no_hair", int64_t(p_res.get("no_hair", 0)));
	append_int_field(r_out, "short", int64_t(p_res.get("short", 0)));
	append_int_field(r_out, "guides", int64_t(p_res.get("guides", 0)));
	append_int_field(r_out, "snapped", int64_t(p_res.get("snapped", 0)));
	append_int_field(r_out, "drawn", int64_t(p_res.get("drawn", 0)));
	append_int_field(r_out, "natural", int64_t(p_res.get("natural", 0)));
	r_out.append(",\"mean_color\":");
	append_variant_json(r_out, p_res.get("mean_color", Vector3(1, 1, 1)));
	r_out.append(",\"guide_roots\":");
	append_variant_json(r_out, p_res.get("guide_roots", PackedVector3Array()));
}

void append_hair_buffers(std::string &r_out, const Dictionary &p_res) {
	const PackedFloat32Array strand_rest = p_res.get("strand_rest", PackedFloat32Array());
	const PackedFloat32Array guide_rest = p_res.get("guide_rest", PackedFloat32Array());
	const PackedFloat32Array guide_frames = p_res.get("guide_frames", PackedFloat32Array());
	const PackedByteArray stiffness = p_res.get("stiffness", PackedByteArray());
	const PackedByteArray roots = p_res.get("roots", PackedByteArray());
	const PackedFloat32Array point_attr = p_res.get("point_attributes", PackedFloat32Array());
	const PackedInt32Array strand_tri = p_res.get("strand_triangle", PackedInt32Array());
	const PackedFloat32Array strand_bary = p_res.get("strand_bary", PackedFloat32Array());
	const PackedInt32Array guide_tri = p_res.get("guide_triangle", PackedInt32Array());
	const PackedFloat32Array guide_bary = p_res.get("guide_bary", PackedFloat32Array());

	append_b64_bytes_field(r_out, "strand_rest_base64", strand_rest.ptr(), static_cast<size_t>(strand_rest.size()) * sizeof(float));
	append_b64_bytes_field(r_out, "guide_rest_base64", guide_rest.ptr(), static_cast<size_t>(guide_rest.size()) * sizeof(float));
	append_b64_bytes_field(r_out, "guide_frames_base64", guide_frames.ptr(), static_cast<size_t>(guide_frames.size()) * sizeof(float));
	append_b64_bytes_field(r_out, "stiffness_base64", stiffness.ptr(), static_cast<size_t>(stiffness.size()));
	append_b64_bytes_field(r_out, "roots_base64", roots.ptr(), static_cast<size_t>(roots.size()));
	append_b64_bytes_field(r_out, "point_attributes_base64", point_attr.ptr(), static_cast<size_t>(point_attr.size()) * sizeof(float));
	append_b64_bytes_field(r_out, "strand_triangle_base64", strand_tri.ptr(), static_cast<size_t>(strand_tri.size()) * sizeof(int32_t));
	append_b64_bytes_field(r_out, "strand_bary_base64", strand_bary.ptr(), static_cast<size_t>(strand_bary.size()) * sizeof(float));
	append_b64_bytes_field(r_out, "guide_triangle_base64", guide_tri.ptr(), static_cast<size_t>(guide_tri.size()) * sizeof(int32_t));
	append_b64_bytes_field(r_out, "guide_bary_base64", guide_bary.ptr(), static_cast<size_t>(guide_bary.size()) * sizeof(float));
}

bool parse_hair_required_surface(const Dictionary &p_src, Dictionary &r_spec, std::string &r_err) {
	if (!p_src.has("positions") || !p_src.has("texels") || !p_src.has("rgba_base64")) {
		r_err = "Hair request requires positions, texels, and rgba_base64";
		return false;
	}
	if (!p_src.has("width") || !p_src.has("height")) {
		r_err = "Hair request requires width and height";
		return false;
	}
	PackedFloat32Array pos, tex;
	PackedByteArray rgba;
	int32_t width = 0, height = 0;
	if (!read_f32_array(p_src["positions"], 3, pos, { "positions", &r_err }) ||
			!read_f32_array(p_src["texels"], 2, tex, { "texels", &r_err }) ||
			!read_b64_bytes(p_src["rgba_base64"], rgba, { "rgba_base64", &r_err }) ||
			!read_exact_int(p_src["width"], width, { "width", &r_err }) ||
			!read_exact_int(p_src["height"], height, { "height", &r_err })) {
		return false;
	}
	r_spec["positions"] = pos;
	r_spec["texels"] = tex;
	r_spec["rgba"] = rgba;
	r_spec["width"] = width;
	r_spec["height"] = height;
	return true;
}

bool parse_hair_optional_arrays(const Dictionary &p_src, Dictionary &r_spec, std::string &r_err) {
	return copy_opt_f32(p_src, r_spec, "normals", r_err) &&
			copy_opt_f32(p_src, r_spec, "tangents", r_err) &&
			copy_opt_f32(p_src, r_spec, "tangent_sign", r_err) &&
			copy_opt_f32(p_src, r_spec, "uvs", r_err) &&
			copy_opt_f32(p_src, r_spec, "c0", r_err) &&
			copy_opt_f32(p_src, r_spec, "vertex_alpha", r_err) &&
			copy_opt_i32(p_src, r_spec, "indices", r_err) &&
			copy_opt_f32(p_src, r_spec, "skin_positions", r_err) &&
			copy_opt_i32(p_src, r_spec, "skin_indices", r_err);
}

bool parse_hair_optional_scalars(const Dictionary &p_src, Dictionary &r_spec, std::string &r_err) {
	static const char *const k_double_keys[] = {
		"coverage", "guide_spacing", "alpha_cut", "min_length", "lift",
		"root_width", "tip_width", "snap_max", "snap_fade", "snap_lift",
		"bind_cell", "bind_reach", "guide_root_radius", "guide_tip_radius",
	};
	static const char *const k_int_keys[] = {
		"budget", "guide_points", "strand_points", "max_guides", "seed",
		"stiff_segments", "stiff_strength", "soft_strength",
	};
	for (const char *key : k_double_keys) {
		if (!copy_opt_number(p_src, r_spec, key, r_err)) {
			return false;
		}
	}
	for (const char *key : k_int_keys) {
		if (!copy_opt_int(p_src, r_spec, key, r_err)) {
			return false;
		}
	}
	return true;
}

} // namespace

bool is_json_num(const Variant &p_val) {
	return p_val.get_type() == Variant::INT || p_val.get_type() == Variant::FLOAT;
}

bool read_f32_array(const Variant &p_val, int64_t p_stride, PackedFloat32Array &r_out, const FieldErr &p_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		return fail_field(p_err, "must be a JSON array of numbers");
	}
	const Array src = p_val;
	if (src.size() % p_stride != 0) {
		return fail_field(p_err, "length is not aligned to expected stride");
	}
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (!is_json_num(src[i])) {
			return fail_field(p_err, "elements must be numbers");
		}
		const double dv = double(src[i]);
		const float fv = static_cast<float>(dv);
		if (!std::isfinite(dv) || !std::isfinite(fv)) {
			return fail_field(p_err, "elements must be finite floats");
		}
		r_out.push_back(fv);
	}
	return true;
}

bool read_i32_array(const Variant &p_val, PackedInt32Array &r_out, const FieldErr &p_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		return fail_field(p_err, "must be a JSON array of integers");
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		int32_t iv = 0;
		if (!read_exact_int(src[i], iv, p_err)) {
			return false;
		}
		r_out.push_back(iv);
	}
	return true;
}

bool read_b64_bytes(const Variant &p_val, PackedByteArray &r_out, const FieldErr &p_err) {
	if (p_val.get_type() != Variant::STRING) {
		return fail_field(p_err, "must be a base64 string");
	}
	std::string dec_err;
	if (!base64_decode(String(p_val).std_string(), r_out, dec_err)) {
		if (p_err.msg != nullptr) {
			*p_err.msg = std::string(p_err.name) + ": " + dec_err;
		}
		return false;
	}
	return true;
}

bool read_vec2_array(const Variant &p_val, PackedVector2Array &r_out, const FieldErr &p_err) {
	PackedFloat32Array f;
	if (!read_f32_array(p_val, 2, f, p_err)) {
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < f.size(); i += 2) {
		r_out.push_back(Vector2(f[i], f[i + 1]));
	}
	return true;
}

bool read_vec3_array(const Variant &p_val, PackedVector3Array &r_out, const FieldErr &p_err) {
	PackedFloat32Array f;
	if (!read_f32_array(p_val, 3, f, p_err)) {
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < f.size(); i += 3) {
		r_out.push_back(Vector3(f[i], f[i + 1], f[i + 2]));
	}
	return true;
}

bool read_color_array(const Variant &p_val, PackedColorArray &r_out, const FieldErr &p_err) {
	PackedFloat32Array f;
	if (!read_f32_array(p_val, 4, f, p_err)) {
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < f.size(); i += 4) {
		r_out.push_back(Color(f[i], f[i + 1], f[i + 2], f[i + 3]));
	}
	return true;
}

bool read_string_array(const Variant &p_val, PackedStringArray &r_out, const FieldErr &p_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		return fail_field(p_err, "must be a JSON array of strings");
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (src[i].get_type() != Variant::STRING) {
			return fail_field(p_err, "elements must be strings");
		}
		r_out.push_back(String(src[i]));
	}
	return true;
}

bool read_transform3d(const Variant &p_val, Transform3D &r_out, const FieldErr &p_err) {
	PackedFloat32Array f;
	if (!read_f32_array(p_val, 12, f, p_err) || f.size() != 12) {
		return fail_field(p_err, "must be a 12-number array");
	}
	const Basis b(f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8]);
	r_out = Transform3D(b, Vector3(f[9], f[10], f[11]));
	return true;
}

bool parse_hair_request_json(const char *p_json, Dictionary &r_spec, std::string &r_err) {
	Variant root;
	if (!parse_json_value(p_json, root, r_err)) {
		return false;
	}
	if (root.get_type() != Variant::DICTIONARY) {
		r_err = "Hair request JSON must be an object";
		return false;
	}
	const Dictionary src = root;
	r_spec.clear();
	return parse_hair_required_surface(src, r_spec, r_err) &&
			parse_hair_optional_arrays(src, r_spec, r_err) &&
			parse_hair_optional_scalars(src, r_spec, r_err);
}

std::string build_hair_result_json(const Dictionary &p_res) {
	std::string out = "{\"ok\":";
	out.append(bool(p_res.get("ok", false)) ? "true" : "false");
	out.append(",\"error\":");
	append_json_string(out, String(p_res.get("error", String())).std_string());
	append_hair_scalars(out, p_res);
	if (bool(p_res.get("ok", false))) {
		append_hair_buffers(out, p_res);
	}
	out.push_back('}');
	return out;
}

} // namespace GardenBakerCApi
