/**************************************************************************/
/*  garden_baker_anim_json.cpp                                            */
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

#include "garden_baker_anim_json.h"

#include "garden_baker_json.h"

#include <cmath>
#include <limits>

namespace GardenBakerCApi {

namespace {

// Matches ANIM_LOOP_MAX in GardenCore/baker/baker_anim_gpak.cpp.
constexpr int64_t ANIM_CLIP_LOOP_MAX = 2;

bool is_json_number(const Variant &p_val) {
	return p_val.get_type() == Variant::INT || p_val.get_type() == Variant::FLOAT;
}

bool validate_number_array(const Variant &p_val, const char *p_field, int64_t p_stride, Array &r_src, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = std::string(p_field) + " must be a JSON array of numbers";
		return false;
	}
	r_src = p_val;
	if (r_src.size() % p_stride != 0) {
		r_err = std::string(p_field) + " length must be a multiple of " + std::to_string(p_stride);
		return false;
	}
	for (int64_t i = 0; i < r_src.size(); i++) {
		if (!is_json_number(r_src[i])) {
			r_err = std::string(p_field) + " elements must be numbers";
			return false;
		}
	}
	return true;
}

bool json_to_string_array(const Variant &p_val, PackedStringArray &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "track_paths must be a JSON array of strings";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (src[i].get_type() != Variant::STRING) {
			r_err = "track_paths elements must be strings";
			return false;
		}
		r_out.push_back(String(src[i]));
	}
	return true;
}

bool json_to_vec3_array(const Variant &p_val, const char *p_field, PackedVector3Array &r_out, std::string &r_err) {
	Array src;
	if (!validate_number_array(p_val, p_field, 3, src, r_err)) {
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i += 3) {
		Vector3 v;
		v.x = static_cast<real_t>(double(src[i + 0]));
		v.y = static_cast<real_t>(double(src[i + 1]));
		v.z = static_cast<real_t>(double(src[i + 2]));
		r_out.push_back(v);
	}
	return true;
}

bool json_to_vec4_array(const Variant &p_val, const char *p_field, PackedVector4Array &r_out, std::string &r_err) {
	Array src;
	if (!validate_number_array(p_val, p_field, 4, src, r_err)) {
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i += 4) {
		Vector4 v;
		v.x = static_cast<real_t>(double(src[i + 0]));
		v.y = static_cast<real_t>(double(src[i + 1]));
		v.z = static_cast<real_t>(double(src[i + 2]));
		v.w = static_cast<real_t>(double(src[i + 3]));
		r_out.push_back(v);
	}
	return true;
}

bool copy_length_field(const Dictionary &p_src, Dictionary &r_dst, std::string &r_err) {
	if (!p_src.has("length")) {
		return true;
	}
	const Variant val = p_src["length"];
	if (!is_json_number(val)) {
		r_err = "length must be a number";
		return false;
	}
	const double len = double(val);
	if (!std::isfinite(len) || len < 0.0 || len > static_cast<double>(std::numeric_limits<float>::max())) {
		r_err = "Animation clip length must be finite and within non-negative float range";
		return false;
	}
	r_dst["length"] = val;
	return true;
}

bool copy_bounded_int_field(const Dictionary &p_src, Dictionary &r_dst, const char *p_field, int64_t p_min, int64_t p_max, std::string &r_err) {
	if (!p_src.has(p_field)) {
		return true;
	}
	const Variant val = p_src[p_field];
	if (val.get_type() == Variant::INT) {
		const int64_t iv = int64_t(val);
		if (iv < p_min || iv > p_max) {
			r_err = std::string("Animation clip ") + p_field + " must be an integer in range";
			return false;
		}
		r_dst[p_field] = iv;
		return true;
	}
	if (val.get_type() == Variant::FLOAT) {
		const double dv = double(val);
		if (!std::isfinite(dv) || dv != std::floor(dv) || dv < static_cast<double>(p_min) || dv > static_cast<double>(p_max)) {
			r_err = std::string("Animation clip ") + p_field + " must be an integer in range";
			return false;
		}
		r_dst[p_field] = static_cast<int64_t>(dv);
		return true;
	}
	r_err = std::string(p_field) + " must be a number";
	return false;
}

bool json_to_float32_array(const Variant &p_val, const char *p_field, PackedFloat32Array &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		r_out = p_val;
		return true;
	}
	Array src;
	if (!validate_number_array(p_val, p_field, 1, src, r_err)) {
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		const double dv = double(src[i]);
		const float fv = static_cast<float>(dv);
		if (!std::isfinite(dv) || !std::isfinite(fv)) {
			r_err = std::string(p_field) + " elements must be finite floats";
			return false;
		}
		r_out.push_back(fv);
	}
	return true;
}

bool normalize_clip_meta(const Variant &p_raw_meta, Dictionary &r_meta, std::string &r_err) {
	if (p_raw_meta.get_type() != Variant::DICTIONARY) {
		r_err = "Animation clip meta must be a JSON object";
		return false;
	}
	const Dictionary src = p_raw_meta;
	const Array keys = src.keys();
	r_meta.clear();
	for (int64_t i = 0; i < keys.size(); i++) {
		const Variant key = keys[i];
		const Variant val = src[key];
		if (key.get_type() == Variant::STRING && String(key) == "root_motion_deltas") {
			PackedFloat32Array deltas;
			if (!json_to_float32_array(val, "meta.root_motion_deltas", deltas, r_err)) {
				return false;
			}
			r_meta[key] = deltas;
		} else {
			r_meta[key] = val;
		}
	}
	return true;
}

bool normalize_clip_dict(const Dictionary &p_src, Dictionary &r_dst, std::string &r_err) {
	if (!copy_length_field(p_src, r_dst, r_err) ||
			!copy_bounded_int_field(p_src, r_dst, "key_count", 1, std::numeric_limits<int32_t>::max(), r_err) ||
			!copy_bounded_int_field(p_src, r_dst, "loop_mode", 0, ANIM_CLIP_LOOP_MAX, r_err)) {
		return false;
	}
	if (p_src.has("meta")) {
		Dictionary meta;
		if (!normalize_clip_meta(p_src["meta"], meta, r_err)) {
			return false;
		}
		r_dst["meta"] = meta;
	}
	if (p_src.has("track_paths")) {
		PackedStringArray tracks;
		if (!json_to_string_array(p_src["track_paths"], tracks, r_err)) {
			return false;
		}
		r_dst["track_paths"] = tracks;
	}
	if (p_src.has("translations")) {
		PackedVector3Array arr;
		if (!json_to_vec3_array(p_src["translations"], "translations", arr, r_err)) {
			return false;
		}
		r_dst["translations"] = arr;
	}
	if (p_src.has("rotations")) {
		PackedVector4Array arr;
		if (!json_to_vec4_array(p_src["rotations"], "rotations", arr, r_err)) {
			return false;
		}
		r_dst["rotations"] = arr;
	}
	if (p_src.has("scales")) {
		PackedVector3Array arr;
		if (!json_to_vec3_array(p_src["scales"], "scales", arr, r_err)) {
			return false;
		}
		r_dst["scales"] = arr;
	}
	return true;
}

bool convert_animation_entry(const Dictionary &p_src, Dictionary &r_dst, std::string &r_err) {
	if (p_src.has("path")) {
		r_dst["path"] = p_src["path"];
	}
	if (p_src.has("compress")) {
		r_dst["compress"] = p_src["compress"];
	}
	const bool has_b64 = p_src.has("bytes_base64");
	const bool has_clip = p_src.has("clip");
	if (has_b64 && has_clip) {
		r_err = "Entry cannot specify both 'bytes_base64' and 'clip'";
		return false;
	}
	if (has_b64) {
		if (p_src["bytes_base64"].get_type() != Variant::STRING) {
			r_err = "Entry 'bytes_base64' must be a string";
			return false;
		}
		PackedByteArray decoded;
		if (!base64_decode(String(p_src["bytes_base64"]).std_string(), decoded, r_err)) {
			return false;
		}
		r_dst["bytes"] = decoded;
		return true;
	}
	if (has_clip) {
		if (p_src["clip"].get_type() != Variant::DICTIONARY) {
			r_err = "Entry 'clip' must be a JSON object";
			return false;
		}
		Dictionary clip;
		if (!normalize_clip_dict(Dictionary(p_src["clip"]), clip, r_err)) {
			return false;
		}
		r_dst["clip"] = clip;
		return true;
	}
	return normalize_clip_dict(p_src, r_dst, r_err);
}

} // namespace

bool parse_animation_entries_json(const char *p_json, Array &r_entries, std::string &r_err) {
	Variant root;
	if (!parse_json_value(p_json, root, r_err)) {
		return false;
	}
	if (root.get_type() != Variant::ARRAY) {
		r_err = "entries_json must be a JSON array";
		return false;
	}
	const Array src = root;
	r_entries.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (src[i].get_type() != Variant::DICTIONARY) {
			r_err = "Each animation entry must be a JSON object";
			return false;
		}
		Dictionary d;
		if (!convert_animation_entry(Dictionary(src[i]), d, r_err)) {
			return false;
		}
		r_entries.push_back(d);
	}
	return true;
}

} // namespace GardenBakerCApi
