/**************************************************************************/
/*  garden_baker_world_coerce.cpp                                         */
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

#include <cmath>

namespace GardenBakerWorldApi {

namespace {

bool key_in(const std::string &p_key, const char *const *p_list, size_t p_count) {
	for (size_t i = 0; i < p_count; i++) {
		if (p_key == p_list[i]) {
			return true;
		}
	}
	return false;
}

bool is_byte_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"attribute_data", "colour_cell_angles", "colour_cell_rgb", "colors",
		"detail_normals_dds_bytes", "has_record", "index_data", "lod_blocks_data",
		"lod_layer_dds_bytes", "materials_cull_back", "noise_dds_bytes",
		"occluder_flags", "occluder_opacity", "resident_flags", "rgba8",
		"source_alpha", "surface_cell_data", "tri_alpha", "triangle_flags",
		"triangle_opacity", "vertex_alpha", "vertex_data",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool is_i32_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"candidate_rooms", "children_indices", "children_offsets", "colour_cell_coords",
		"height_cell_coords", "indices", "leaf_indices", "levels", "object_room_offsets",
		"object_rooms", "parents", "pinned_indices", "portal_ends", "portal_gate_rooms",
		"roots", "surface_cell_coords", "surface_flags", "surface_objects",
		"triangle_surfaces", "twins", "xs", "ys",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool is_f32_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"atlas_uvs", "candidate_points", "canonical", "colour_default_rgb", "colours",
		"elevation", "ground_heights", "height_cell_data", "heights", "match_texels",
		"pixels", "portal_boxes", "raise_values", "ray_directions", "rgbaf",
		"room_boxes", "source_corners", "source_light", "source_texels", "source_uvs",
		"texels", "triangle_vertices", "vertices",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool is_f64_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"areas", "level_ranges", "match_areas", "source_triangles",
		"split_ranges", "target_normals", "target_positions",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool is_vec3_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"bounds_max", "bounds_min", "node_max", "node_min",
		"occluder_corners", "subtree_max", "subtree_min",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool json_to_i64_array(const Variant &p_val, PackedInt64Array &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "Expected JSON array of integers";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		if (!is_json_number(src[i])) {
			r_err = "Expected integer element";
			return false;
		}
		if (src[i].get_type() == Variant::INT) {
			r_out.push_back(int64_t(src[i]));
			continue;
		}
		const double dv = double(src[i]);
		if (!std::isfinite(dv) || dv != std::floor(dv)) {
			r_err = "Expected exact integer element";
			return false;
		}
		r_out.push_back(static_cast<int64_t>(dv));
	}
	return true;
}

bool json_to_vec2_array(const Variant &p_val, PackedVector2Array &r_out, std::string &r_err) {
	PackedFloat32Array flat;
	if (!json_to_f32_array(p_val, flat, r_err) || (flat.size() % 2) != 0) {
		if (r_err.empty()) {
			r_err = "Vector2 array length must be a multiple of 2";
		}
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < flat.size(); i += 2) {
		r_out.push_back(Vector2(static_cast<real_t>(flat[i]), static_cast<real_t>(flat[i + 1])));
	}
	return true;
}

bool json_to_color_array(const Variant &p_val, PackedColorArray &r_out, std::string &r_err) {
	PackedFloat32Array flat;
	if (!json_to_f32_array(p_val, flat, r_err) || (flat.size() % 4) != 0) {
		if (r_err.empty()) {
			r_err = "Color array length must be a multiple of 4";
		}
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < flat.size(); i += 4) {
		r_out.push_back(Color(flat[i], flat[i + 1], flat[i + 2], flat[i + 3]));
	}
	return true;
}

bool coerce_typed_values(const std::string &p_tag, const Variant &p_vals, Variant &r_out, std::string &r_err) {
	if (p_tag == "i32") {
		PackedInt32Array out;
		const bool ok = json_to_i32_array(p_vals, out, r_err);
		r_out = out;
		return ok;
	}
	if (p_tag == "i64") {
		PackedInt64Array out;
		const bool ok = json_to_i64_array(p_vals, out, r_err);
		r_out = out;
		return ok;
	}
	if (p_tag == "f32") {
		PackedFloat32Array out;
		const bool ok = json_to_f32_array(p_vals, out, r_err);
		r_out = out;
		return ok;
	}
	if (p_tag == "f64") {
		PackedFloat64Array out;
		const bool ok = json_to_f64_array(p_vals, out, r_err);
		r_out = out;
		return ok;
	}
	if (p_tag == "vec2") {
		PackedVector2Array out;
		const bool ok = json_to_vec2_array(p_vals, out, r_err);
		r_out = out;
		return ok;
	}
	if (p_tag == "vec3") {
		PackedVector3Array out;
		const bool ok = json_to_vec3_array(p_vals, out, r_err);
		r_out = out;
		return ok;
	}
	if (p_tag == "color") {
		PackedColorArray out;
		const bool ok = json_to_color_array(p_vals, out, r_err);
		r_out = out;
		return ok;
	}
	r_err = "Unsupported typed envelope: " + p_tag;
	return false;
}

bool try_coerce_envelope(const Dictionary &p_dict, bool &r_matched, Variant &r_out, std::string &r_err) {
	r_matched = false;
	if (!p_dict.has("_type") || p_dict["_type"].get_type() != Variant::STRING) {
		return true;
	}
	const std::string tag = String(p_dict["_type"]).std_string();
	if (tag == "bytes") {
		PackedByteArray bytes;
		const Variant src = p_dict.has("base64") ? p_dict["base64"] : p_dict.get("values", Variant());
		r_matched = true;
		const bool ok = json_to_byte_array(src, bytes, r_err);
		r_out = bytes;
		return ok;
	}
	if (tag != "i32" && tag != "i64" && tag != "f32" && tag != "f64" && tag != "vec2" && tag != "vec3" && tag != "color") {
		return true;
	}
	if (!p_dict.has("values")) {
		r_err = "Typed envelope missing 'values' field";
		return false;
	}
	r_matched = true;
	return coerce_typed_values(tag, p_dict["values"], r_out, r_err);
}

bool coerce_rgba_levels(const Variant &p_val, Array &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "rgba_levels must be a JSON array";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		PackedByteArray bytes;
		if (!json_to_byte_array(src[i], bytes, r_err)) {
			return false;
		}
		r_out.push_back(bytes);
	}
	return true;
}

bool coerce_splat_array(const Variant &p_val, Array &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = "splat_weights must be a JSON array";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		PackedFloat32Array f32;
		if (!json_to_f32_array(src[i], f32, r_err)) {
			return false;
		}
		r_out.push_back(f32);
	}
	return true;
}

struct FieldCtx {
	const std::string &key;
	CoerceMode mode;
};

bool coerce_by_key(const FieldCtx &p_ctx, const Variant &p_val, Variant &r_out, std::string &r_err) {
	const std::string &p_key = p_ctx.key;
	const CoerceMode p_mode = p_ctx.mode;
	const bool is_geom = (p_key == "corners" || p_key == "positions" || p_key == "normals");
	if (is_geom && p_mode == CoerceMode::VEC3_GEOM) {
		PackedVector3Array out;
		const bool ok = json_to_vec3_array(p_val, out, r_err);
		r_out = out;
		return ok;
	}
	if (is_geom && p_mode == CoerceMode::F32_GEOM) {
		PackedFloat32Array out;
		const bool ok = json_to_f32_array(p_val, out, r_err);
		r_out = out;
		return ok;
	}
	if (is_byte_key(p_key)) {
		PackedByteArray out;
		const bool ok = json_to_byte_array(p_val, out, r_err);
		r_out = out;
		return ok;
	}
	if (is_i32_key(p_key)) {
		PackedInt32Array out;
		const bool ok = json_to_i32_array(p_val, out, r_err);
		r_out = out;
		return ok;
	}
	if (is_f32_key(p_key)) {
		PackedFloat32Array out;
		const bool ok = json_to_f32_array(p_val, out, r_err);
		r_out = out;
		return ok;
	}
	if (is_f64_key(p_key)) {
		PackedFloat64Array out;
		const bool ok = json_to_f64_array(p_val, out, r_err);
		r_out = out;
		return ok;
	}
	if (is_vec3_key(p_key)) {
		PackedVector3Array out;
		const bool ok = json_to_vec3_array(p_val, out, r_err);
		r_out = out;
		return ok;
	}
	return false;
}

bool key_needs_typed_coerce(const std::string &p_key, CoerceMode p_mode) {
	const bool is_geom = (p_key == "corners" || p_key == "positions" || p_key == "normals");
	if (is_geom && (p_mode == CoerceMode::VEC3_GEOM || p_mode == CoerceMode::F32_GEOM)) {
		return true;
	}
	return is_byte_key(p_key) || is_i32_key(p_key) || is_f32_key(p_key) || is_f64_key(p_key) || is_vec3_key(p_key);
}

bool coerce_field(const FieldCtx &p_ctx, const Variant &p_val, Variant &r_out, std::string &r_err) {
	const std::string &p_key = p_ctx.key;
	const CoerceMode p_mode = p_ctx.mode;
	if (p_val.get_type() == Variant::DICTIONARY) {
		bool matched = false;
		if (!try_coerce_envelope(Dictionary(p_val), matched, r_out, r_err)) {
			return false;
		}
		if (matched) {
			return true;
		}
		Dictionary sub;
		const bool ok = coerce_world_dict(Dictionary(p_val), p_mode, sub, r_err);
		r_out = sub;
		return ok;
	}
	if (p_key == "rgba_levels") {
		Array levels;
		const bool ok = coerce_rgba_levels(p_val, levels, r_err);
		r_out = levels;
		return ok;
	}
	if (p_key == "splat_weights") {
		Array splats;
		const bool ok = coerce_splat_array(p_val, splats, r_err);
		r_out = splats;
		return ok;
	}
	if (key_needs_typed_coerce(p_key, p_mode)) {
		return coerce_by_key(p_ctx, p_val, r_out, r_err);
	}
	if (p_val.get_type() == Variant::ARRAY) {
		Array out;
		const bool ok = coerce_world_array(Array(p_val), p_mode, out, r_err);
		r_out = out;
		return ok;
	}
	r_out = p_val;
	return true;
}

} // namespace

bool coerce_world_array(const Array &p_in, CoerceMode p_mode, Array &r_out, std::string &r_err) {
	r_out.clear();
	for (int64_t i = 0; i < p_in.size(); i++) {
		const Variant item = p_in[i];
		if (item.get_type() == Variant::DICTIONARY) {
			bool matched = false;
			Variant coerced;
			if (!try_coerce_envelope(Dictionary(item), matched, coerced, r_err)) {
				return false;
			}
			if (!matched) {
				Dictionary sub;
				if (!coerce_world_dict(Dictionary(item), p_mode, sub, r_err)) {
					return false;
				}
				coerced = sub;
			}
			r_out.push_back(coerced);
			continue;
		}
		if (item.get_type() == Variant::ARRAY) {
			Array sub;
			if (!coerce_world_array(Array(item), p_mode, sub, r_err)) {
				return false;
			}
			r_out.push_back(sub);
			continue;
		}
		r_out.push_back(item);
	}
	return true;
}

bool coerce_world_dict(const Dictionary &p_in, CoerceMode p_mode, Dictionary &r_out, std::string &r_err) {
	r_out.clear();
	const Array keys = p_in.keys();
	for (int64_t i = 0; i < keys.size(); i++) {
		const String key = String(keys[i]);
		const std::string key_str = key.std_string();
		const FieldCtx ctx{ key_str, p_mode };
		Variant coerced;
		if (!coerce_field(ctx, p_in[keys[i]], coerced, r_err)) {
			r_err = key_str + ": " + r_err;
			return false;
		}
		r_out[key] = coerced;
	}
	return true;
}

} // namespace GardenBakerWorldApi
