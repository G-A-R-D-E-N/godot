/**************************************************************************/
/*  garden_baker_world_extras_parse.cpp                                   */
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

#include "garden_baker_world_extras_parse.h"

#include "garden_baker_world_json.h"

namespace GardenBakerWorldExtras {

namespace {

Variant unwrap_envelope(const Variant &p_val) {
	if (p_val.get_type() != Variant::DICTIONARY) {
		return p_val;
	}
	const Dictionary d = p_val;
	if (!d.has("_type") || d["_type"].get_type() != Variant::STRING) {
		return p_val;
	}
	if (d.has("base64")) {
		return d["base64"];
	}
	if (d.has("values")) {
		return d["values"];
	}
	return p_val;
}

bool convert_texture_dict(const Variant &p_val, Dictionary &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::DICTIONARY) {
		r_err = "Texture slot must be a JSON object";
		return false;
	}
	const Dictionary src = p_val;
	r_out = src;
	if (src.has("rgba")) {
		PackedByteArray rgba;
		if (!read_bytes_field(src, "rgba", rgba, r_err)) {
			return false;
		}
		r_out["rgba"] = rgba;
	}
	return true;
}

bool convert_material_entry(const Dictionary &p_in, Dictionary &r_out, std::string &r_err) {
	static constexpr const char *kTexKeys[] = {
		"albedo", "normal", "smooth_spec", "overlay_palette", "emission_mask",
	};
	r_out = p_in;
	for (const char *key : kTexKeys) {
		if (!p_in.has(key) || p_in[key].get_type() == Variant::NIL) {
			continue;
		}
		Dictionary tex;
		if (!convert_texture_dict(p_in[key], tex, r_err)) {
			r_err = std::string(key) + ": " + r_err;
			return false;
		}
		r_out[key] = tex;
	}
	return read_dict_f64_opt(p_in, "emission", r_out, r_err) &&
			read_dict_f64_opt(p_in, "specular_from_diffuse", r_out, r_err);
}

bool convert_material_table(const Dictionary &p_in, Dictionary &r_out, std::string &r_err) {
	if (!p_in.has("material_table") || p_in["material_table"].get_type() == Variant::NIL) {
		return true;
	}
	if (p_in["material_table"].get_type() != Variant::ARRAY) {
		r_err = "material_table must be an array";
		return false;
	}
	const Array src = p_in["material_table"];
	Array dst;
	for (int64_t i = 0; i < src.size(); i++) {
		if (src[i].get_type() != Variant::DICTIONARY) {
			r_err = "material_table entries must be objects";
			return false;
		}
		Dictionary mat;
		if (!convert_material_entry(Dictionary(src[i]), mat, r_err)) {
			return false;
		}
		dst.push_back(mat);
	}
	r_out["material_table"] = dst;
	return true;
}

bool convert_source_arrays(const Dictionary &p_in, Dictionary &r_out, std::string &r_err) {
	return read_dict_f64_opt(p_in, "triangles", r_out, r_err) &&
			read_dict_f32_opt(p_in, "uvs", r_out, r_err) &&
			read_dict_f32_opt(p_in, "normals", r_out, r_err) &&
			read_dict_f32_opt(p_in, "tangents", r_out, r_err) &&
			read_dict_f32_opt(p_in, "colours", r_out, r_err) &&
			read_dict_i32_opt(p_in, "materials", r_out, r_err) &&
			read_dict_f32_opt(p_in, "srgb_to_linear", r_out, r_err) &&
			read_dict_bytes_opt(p_in, "occluder_alpha", r_out, r_err);
}

} // namespace

Dictionary make_extras_error(const std::string &p_msg) {
	Dictionary out;
	const String msg = String::utf8(p_msg.c_str());
	out["ok"] = false;
	out["error"] = msg;
	out["error_message"] = msg;
	return out;
}

bool read_bytes_field(const Dictionary &p_dict, const char *p_key, PackedByteArray &r_out, std::string &r_err) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() == Variant::NIL) {
		r_out.clear();
		return true;
	}
	if (!GardenBakerWorldApi::json_to_byte_array(unwrap_envelope(p_dict[p_key]), r_out, r_err)) {
		r_err = std::string(p_key) + ": " + r_err;
		return false;
	}
	return true;
}

bool read_i32_field(const Dictionary &p_dict, const char *p_key, PackedInt32Array &r_out, std::string &r_err) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() == Variant::NIL) {
		r_out.clear();
		return true;
	}
	if (!GardenBakerWorldApi::json_to_i32_array(unwrap_envelope(p_dict[p_key]), r_out, r_err)) {
		r_err = std::string(p_key) + ": " + r_err;
		return false;
	}
	return true;
}

bool read_f32_field(const Dictionary &p_dict, const char *p_key, PackedFloat32Array &r_out, std::string &r_err) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() == Variant::NIL) {
		r_out.clear();
		return true;
	}
	if (!GardenBakerWorldApi::json_to_f32_array(unwrap_envelope(p_dict[p_key]), r_out, r_err)) {
		r_err = std::string(p_key) + ": " + r_err;
		return false;
	}
	return true;
}

bool read_f64_field(const Dictionary &p_dict, const char *p_key, PackedFloat64Array &r_out, std::string &r_err) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() == Variant::NIL) {
		r_out.clear();
		return true;
	}
	if (!GardenBakerWorldApi::json_to_f64_array(unwrap_envelope(p_dict[p_key]), r_out, r_err)) {
		r_err = std::string(p_key) + ": " + r_err;
		return false;
	}
	return true;
}

bool read_vec3_array_field(const Dictionary &p_dict, const char *p_key, PackedVector3Array &r_out, std::string &r_err) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() == Variant::NIL) {
		r_out.clear();
		return true;
	}
	if (!GardenBakerWorldApi::json_to_vec3_array(unwrap_envelope(p_dict[p_key]), r_out, r_err)) {
		r_err = std::string(p_key) + ": " + r_err;
		return false;
	}
	return true;
}

bool read_string_array_field(const Dictionary &p_dict, const char *p_key, PackedStringArray &r_out, std::string &r_err) {
	r_out.clear();
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() == Variant::NIL) {
		return true;
	}
	const Variant val = unwrap_envelope(p_dict[p_key]);
	if (val.get_type() == Variant::PACKED_STRING_ARRAY) {
		r_out = val;
		return true;
	}
	if (val.get_type() != Variant::ARRAY) {
		r_err = std::string(p_key) + ": expected JSON array of strings";
		return false;
	}
	const Array arr = val;
	for (int64_t i = 0; i < arr.size(); i++) {
		if (arr[i].get_type() != Variant::STRING) {
			r_err = std::string(p_key) + ": element must be a string";
			return false;
		}
		r_out.push_back(String(arr[i]));
	}
	return true;
}

bool read_dict_bytes_opt(const Dictionary &p_src, const char *p_key, Dictionary &r_dst, std::string &r_err) {
	if (!p_src.has(p_key) || p_src[p_key].get_type() == Variant::NIL) {
		return true;
	}
	PackedByteArray val;
	if (!read_bytes_field(p_src, p_key, val, r_err)) {
		return false;
	}
	r_dst[p_key] = val;
	return true;
}

bool read_dict_i32_opt(const Dictionary &p_src, const char *p_key, Dictionary &r_dst, std::string &r_err) {
	if (!p_src.has(p_key) || p_src[p_key].get_type() == Variant::NIL) {
		return true;
	}
	PackedInt32Array val;
	if (!read_i32_field(p_src, p_key, val, r_err)) {
		return false;
	}
	r_dst[p_key] = val;
	return true;
}

bool read_dict_f32_opt(const Dictionary &p_src, const char *p_key, Dictionary &r_dst, std::string &r_err) {
	if (!p_src.has(p_key) || p_src[p_key].get_type() == Variant::NIL) {
		return true;
	}
	PackedFloat32Array val;
	if (!read_f32_field(p_src, p_key, val, r_err)) {
		return false;
	}
	r_dst[p_key] = val;
	return true;
}

bool read_dict_f64_opt(const Dictionary &p_src, const char *p_key, Dictionary &r_dst, std::string &r_err) {
	if (!p_src.has(p_key) || p_src[p_key].get_type() == Variant::NIL) {
		return true;
	}
	PackedFloat64Array val;
	if (!read_f64_field(p_src, p_key, val, r_err)) {
		return false;
	}
	r_dst[p_key] = val;
	return true;
}

bool convert_tree_dict(const Dictionary &p_in, Dictionary &r_out, std::string &r_err) {
	r_out = Dictionary();
	return read_dict_bytes_opt(p_in, "nodes", r_out, r_err) &&
			read_dict_f64_opt(p_in, "triangles", r_out, r_err) &&
			read_dict_i32_opt(p_in, "ids", r_out, r_err);
}

bool convert_proxy_source(const Dictionary &p_in, Dictionary &r_out, std::string &r_err) {
	r_out = p_in;
	if (!convert_source_arrays(p_in, r_out, r_err) || !convert_material_table(p_in, r_out, r_err)) {
		return false;
	}
	if (!p_in.has("surface") || p_in["surface"].get_type() != Variant::DICTIONARY) {
		r_err = "surface must be a JSON object";
		return false;
	}
	Dictionary surface;
	if (!convert_tree_dict(Dictionary(p_in["surface"]), surface, r_err)) {
		r_err = "surface: " + r_err;
		return false;
	}
	r_out["surface"] = surface;
	if (!p_in.has("occluders") || p_in["occluders"].get_type() == Variant::NIL) {
		return true;
	}
	if (p_in["occluders"].get_type() != Variant::DICTIONARY) {
		r_err = "occluders must be a JSON object";
		return false;
	}
	Dictionary occluders;
	if (!convert_tree_dict(Dictionary(p_in["occluders"]), occluders, r_err)) {
		r_err = "occluders: " + r_err;
		return false;
	}
	r_out["occluders"] = occluders;
	return true;
}

bool convert_proxy_mesh(const Dictionary &p_in, Dictionary &r_out, std::string &r_err) {
	r_out = p_in;
	return read_dict_f32_opt(p_in, "positions", r_out, r_err) &&
			read_dict_f32_opt(p_in, "normals", r_out, r_err) &&
			read_dict_f32_opt(p_in, "tangents", r_out, r_err) &&
			read_dict_f32_opt(p_in, "uvs", r_out, r_err) &&
			read_dict_i32_opt(p_in, "indices", r_out, r_err) &&
			read_dict_f32_opt(p_in, "cover_normals", r_out, r_err);
}

bool convert_impostor_views(const Array &p_in, Array &r_out, std::string &r_err) {
	r_out.clear();
	for (int64_t i = 0; i < p_in.size(); i++) {
		if (p_in[i].get_type() != Variant::DICTIONARY) {
			r_err = "views entries must be objects";
			return false;
		}
		const Dictionary src = p_in[i];
		Dictionary dst = src;
		if (!read_dict_f64_opt(src, "basis", dst, r_err) || !read_dict_f64_opt(src, "jitter", dst, r_err)) {
			return false;
		}
		r_out.push_back(dst);
	}
	return true;
}

bool convert_ao_points(const Dictionary &p_in, Dictionary &r_out, std::string &r_err) {
	r_out = Dictionary();
	return read_dict_f64_opt(p_in, "positions", r_out, r_err) &&
			read_dict_f64_opt(p_in, "normals", r_out, r_err) &&
			read_dict_i32_opt(p_in, "receiver_objects", r_out, r_err) &&
			read_dict_bytes_opt(p_in, "receiver_alpha", r_out, r_err) &&
			read_dict_bytes_opt(p_in, "skyward", r_out, r_err);
}

} // namespace GardenBakerWorldExtras
