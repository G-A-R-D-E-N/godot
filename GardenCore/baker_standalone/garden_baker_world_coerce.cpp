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

struct FieldCtx {
	const std::string &key;
	CoerceMode mode;
};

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
		"dds_bytes", "detail_normals_dds_bytes", "flags", "has_record", "index_data",
		"lod_blocks_data", "lod_layer_dds_bytes", "materials_cull_back",
		"new_flags", "new_opacity", "noise_dds_bytes", "occluder_flags",
		"occluder_opacity", "opacity", "resident_flags", "rgba", "rgba8",
		"source_alpha", "surface_cell_data", "test_dither", "tri_alpha", "triangle_flags",
		"triangle_opacity", "vertex_alpha", "vertex_data",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool is_i32_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"candidate_rooms", "children_indices", "children_offsets", "colour_cell_coords",
		"height_cell_coords", "indices", "leaf_indices", "levels", "mask_channels", "mask_size",
		"new_mesh_ids", "new_mesh_tris", "object_room_offsets", "object_rooms", "parents",
		"pinned_indices", "placement_meshes", "portal_ends", "portal_gate_rooms",
		"roots", "surface_cell_coords", "surface_flags", "surface_objects",
		"test_channel", "test_mask", "tri_test", "triangle_surfaces", "twins", "xs", "ys",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool is_f32_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"aabb_position", "aabb_size", "alphas", "atlas_uvs", "candidate_points", "canonical",
		"colour_default_rgb", "colours", "data", "elevation", "ground_heights",
		"height_cell_data", "heights", "match_texels", "new_corners", "origin",
		"page_origin", "pixels", "portal_boxes", "position", "raise_values",
		"ray_directions", "rgbaf", "room_boxes", "rotation", "scale",
		"source_corners", "source_light", "source_texels", "source_uvs", "test_threshold",
		"texels", "triangle_vertices", "uvs", "vertices",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool is_f64_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"areas", "level_ranges", "match_areas", "placement_matrices",
		"source_triangles", "split_ranges", "target_normals", "target_positions",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool is_vec3_array_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"bounds_max", "bounds_min", "node_max", "node_min",
		"occluder_corners", "subtree_max", "subtree_min",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool is_single_vec3_key(const std::string &p_key) {
	static constexpr const char *kKeys[] = {
		"bbox_max", "bbox_min", "camera", "max", "min", "view_forward",
	};
	return key_in(p_key, kKeys, sizeof(kKeys) / sizeof(kKeys[0]));
}

bool json_to_single_vec3(const Variant &p_val, Vector3 &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::VECTOR3) {
		r_out = p_val;
		return true;
	}
	PackedFloat64Array arr;
	if (!json_to_f64_array(p_val, arr, r_err) || arr.size() != 3) {
		if (r_err.empty()) {
			r_err = "Vector3 field must contain 3 finite numbers";
		}
		return false;
	}
	const Vector3 v(static_cast<real_t>(arr[0]), static_cast<real_t>(arr[1]), static_cast<real_t>(arr[2]));
	if (!v.is_finite()) {
		r_err = "Vector3 field must contain 3 finite numbers";
		return false;
	}
	r_out = v;
	return true;
}

bool json_to_aabb(const Variant &p_val, AABB &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::AABB) {
		r_out = p_val;
		return true;
	}
	PackedFloat64Array arr;
	if (!json_to_f64_array(p_val, arr, r_err) || arr.size() != 6) {
		if (r_err.empty()) {
			r_err = "AABB field must contain 6 finite numbers [px,py,pz,sx,sy,sz]";
		}
		return false;
	}
	const Vector3 pos(static_cast<real_t>(arr[0]), static_cast<real_t>(arr[1]), static_cast<real_t>(arr[2]));
	const Vector3 size(static_cast<real_t>(arr[3]), static_cast<real_t>(arr[4]), static_cast<real_t>(arr[5]));
	if (!pos.is_finite() || !size.is_finite()) {
		r_err = "AABB field must contain 6 finite numbers [px,py,pz,sx,sy,sz]";
		return false;
	}
	r_out = AABB(pos, size);
	return true;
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
		if (!std::isfinite(dv) || dv != std::floor(dv) || dv < -9223372036854775808.0 || dv >= 9223372036854775808.0) {
			r_err = "Expected exact int64 element";
			return false;
		}
		r_out.push_back(static_cast<int64_t>(dv));
	}
	return true;
}

bool json_to_vec2_array(const Variant &p_val, PackedVector2Array &r_out, std::string &r_err) {
	PackedFloat64Array flat;
	if (!json_to_f64_array(p_val, flat, r_err) || (flat.size() % 2) != 0) {
		if (r_err.empty()) {
			r_err = "Vector2 array length must be a multiple of 2";
		}
		return false;
	}
	r_out.clear();
	for (int64_t i = 0; i < flat.size(); i += 2) {
		const Vector2 v(static_cast<real_t>(flat[i]), static_cast<real_t>(flat[i + 1]));
		if (!v.is_finite()) {
			r_err = "Vector2 array element must be finite";
			return false;
		}
		r_out.push_back(v);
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

template <typename T, typename Fn>
bool coerce_as(Fn p_fn, const Variant &p_val, Variant &r_out, std::string &r_err) {
	T out{};
	const bool ok = p_fn(p_val, out, r_err);
	r_out = out;
	return ok;
}

bool coerce_typed_values(const std::string &p_tag, const Variant &p_vals, Variant &r_out, std::string &r_err) {
	if (p_tag == "i32") return coerce_as<PackedInt32Array>(json_to_i32_array, p_vals, r_out, r_err);
	if (p_tag == "i64") return coerce_as<PackedInt64Array>(json_to_i64_array, p_vals, r_out, r_err);
	if (p_tag == "f32") return coerce_as<PackedFloat32Array>(json_to_f32_array, p_vals, r_out, r_err);
	if (p_tag == "f64") return coerce_as<PackedFloat64Array>(json_to_f64_array, p_vals, r_out, r_err);
	if (p_tag == "vec2") return coerce_as<PackedVector2Array>(json_to_vec2_array, p_vals, r_out, r_err);
	if (p_tag == "vec3") return coerce_as<PackedVector3Array>(json_to_vec3_array, p_vals, r_out, r_err);
	if (p_tag == "point3") return coerce_as<Vector3>(json_to_single_vec3, p_vals, r_out, r_err);
	if (p_tag == "aabb") return coerce_as<AABB>(json_to_aabb, p_vals, r_out, r_err);
	if (p_tag == "color") return coerce_as<PackedColorArray>(json_to_color_array, p_vals, r_out, r_err);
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
	static constexpr const char *kTags[] = {
		"i32", "i64", "f32", "f64", "vec2", "vec3", "point3", "aabb", "color",
	};
	if (!key_in(tag, kTags, sizeof(kTags) / sizeof(kTags[0]))) {
		return true;
	}
	if (!p_dict.has("values")) {
		r_err = "Typed envelope missing 'values' field";
		return false;
	}
	r_matched = true;
	return coerce_typed_values(tag, p_dict["values"], r_out, r_err);
}

bool is_nested_list_key(const std::string &p_key) {
	return p_key == "rgba_levels" || p_key == "masks" || p_key == "float_levels" || p_key == "splat_weights" ||
			p_key == "simplified_groups" || p_key == "dag_simplified_groups";
}

template <typename T, typename Fn>
bool coerce_packed_array_list(const Variant &p_val, const char *p_key, Fn p_fn, Array &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::ARRAY) {
		r_err = std::string(p_key) + " must be a JSON array";
		return false;
	}
	const Array src = p_val;
	r_out.clear();
	for (int64_t i = 0; i < src.size(); i++) {
		T item{};
		if (!p_fn(src[i], item, r_err)) {
			return false;
		}
		r_out.push_back(item);
	}
	return true;
}

bool json_to_float_level(const Variant &p_val, Variant &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::STRING) {
		return coerce_as<PackedByteArray>(json_to_byte_array, p_val, r_out, r_err);
	}
	return coerce_as<PackedFloat32Array>(json_to_f32_array, p_val, r_out, r_err);
}

bool json_to_i32_group(const Variant &p_val, PackedInt32Array &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::DICTIONARY) {
		bool matched = false;
		Variant coerced;
		if (!try_coerce_envelope(Dictionary(p_val), matched, coerced, r_err)) {
			return false;
		}
		if (!matched || coerced.get_type() != Variant::PACKED_INT32_ARRAY) {
			r_err = "Expected int32 array or i32 envelope";
			return false;
		}
		r_out = coerced;
		return true;
	}
	return json_to_i32_array(p_val, r_out, r_err);
}

bool coerce_list_by_key(const std::string &p_key, const Variant &p_val, Array &r_out, std::string &r_err) {
	if (p_key == "rgba_levels" || p_key == "masks") {
		return coerce_packed_array_list<PackedByteArray>(p_val, p_key.c_str(), json_to_byte_array, r_out, r_err);
	}
	if (p_key == "float_levels") {
		return coerce_packed_array_list<Variant>(p_val, "float_levels", json_to_float_level, r_out, r_err);
	}
	if (p_key == "splat_weights") {
		return coerce_packed_array_list<PackedFloat32Array>(p_val, "splat_weights", json_to_f32_array, r_out, r_err);
	}
	return coerce_packed_array_list<PackedInt32Array>(p_val, p_key.c_str(), json_to_i32_group, r_out, r_err);
}

bool allows_scalar_passthrough(const std::string &p_key) {
	return p_key == "scale" || p_key == "flags" || p_key == "opacity";
}

Variant::Type expected_field_type(const FieldCtx &p_ctx) {
	const std::string &k = p_ctx.key;
	const bool is_geom = (k == "corners" || k == "positions" || k == "normals");
	if (is_geom && p_ctx.mode == CoerceMode::VEC3_GEOM) return Variant::PACKED_VECTOR3_ARRAY;
	if (is_geom && p_ctx.mode == CoerceMode::F32_GEOM) return Variant::PACKED_FLOAT32_ARRAY;
	if (is_single_vec3_key(k)) return Variant::VECTOR3;
	if (k == "aabb") return Variant::AABB;
	if (is_vec3_array_key(k)) return Variant::PACKED_VECTOR3_ARRAY;
	if (is_byte_key(k)) return Variant::PACKED_BYTE_ARRAY;
	if (is_i32_key(k)) return Variant::PACKED_INT32_ARRAY;
	if (is_f32_key(k)) return Variant::PACKED_FLOAT32_ARRAY;
	if (is_f64_key(k)) return Variant::PACKED_FLOAT64_ARRAY;
	return Variant::NIL;
}

bool envelope_type_matches(const FieldCtx &p_ctx, const Variant &p_val) {
	if (is_nested_list_key(p_ctx.key)) return false;
	const Variant::Type want = expected_field_type(p_ctx);
	return want == Variant::NIL || p_val.get_type() == want;
}

bool is_strict_typed_object_key(const FieldCtx &p_ctx) {
	return is_nested_list_key(p_ctx.key) || expected_field_type(p_ctx) != Variant::NIL;
}

bool coerce_by_key(const FieldCtx &p_ctx, const Variant &p_val, Variant &r_out, std::string &r_err) {
	const std::string &k = p_ctx.key;
	const bool is_geom = (k == "corners" || k == "positions" || k == "normals");
	if (is_geom && p_ctx.mode == CoerceMode::VEC3_GEOM) {
		return coerce_as<PackedVector3Array>(json_to_vec3_array, p_val, r_out, r_err);
	}
	if (is_geom && p_ctx.mode == CoerceMode::F32_GEOM) {
		return coerce_as<PackedFloat32Array>(json_to_f32_array, p_val, r_out, r_err);
	}
	if (is_single_vec3_key(k)) {
		return coerce_as<Vector3>(json_to_single_vec3, p_val, r_out, r_err);
	}
	if (k == "aabb") {
		return coerce_as<AABB>(json_to_aabb, p_val, r_out, r_err);
	}
	if (is_vec3_array_key(k)) {
		return coerce_as<PackedVector3Array>(json_to_vec3_array, p_val, r_out, r_err);
	}
	if (allows_scalar_passthrough(k) && (is_json_number(p_val) || p_val.get_type() == Variant::BOOL)) {
		r_out = p_val;
		return true;
	}
	if (is_byte_key(k)) {
		return coerce_as<PackedByteArray>(json_to_byte_array, p_val, r_out, r_err);
	}
	if (is_i32_key(k)) {
		return coerce_as<PackedInt32Array>(json_to_i32_array, p_val, r_out, r_err);
	}
	if (is_f32_key(k)) {
		return coerce_as<PackedFloat32Array>(json_to_f32_array, p_val, r_out, r_err);
	}
	if (is_f64_key(k)) {
		return coerce_as<PackedFloat64Array>(json_to_f64_array, p_val, r_out, r_err);
	}
	return false;
}

bool key_needs_typed_coerce(const std::string &p_key, CoerceMode p_mode) {
	const bool is_geom = (p_key == "corners" || p_key == "positions" || p_key == "normals");
	if (is_geom && (p_mode == CoerceMode::VEC3_GEOM || p_mode == CoerceMode::F32_GEOM)) {
		return true;
	}
	return is_single_vec3_key(p_key) || p_key == "aabb" || is_byte_key(p_key) || is_i32_key(p_key) ||
			is_f32_key(p_key) || is_f64_key(p_key) || is_vec3_array_key(p_key);
}

bool coerce_field(const FieldCtx &p_ctx, const Variant &p_val, Variant &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::DICTIONARY) {
		bool matched = false;
		if (!try_coerce_envelope(Dictionary(p_val), matched, r_out, r_err)) {
			return false;
		}
		if (matched) {
			if (!envelope_type_matches(p_ctx, r_out)) {
				r_err = "Incompatible typed envelope for field";
				return false;
			}
			return true;
		}
		if (is_strict_typed_object_key(p_ctx)) {
			r_err = "Expected array or compatible typed envelope, got object";
			return false;
		}
		Dictionary sub;
		const bool ok = coerce_world_dict(Dictionary(p_val), p_ctx.mode, sub, r_err);
		r_out = sub;
		return ok;
	}
	if (is_nested_list_key(p_ctx.key)) {
		Array levels;
		const bool ok = coerce_list_by_key(p_ctx.key, p_val, levels, r_err);
		r_out = levels;
		return ok;
	}
	if (key_needs_typed_coerce(p_ctx.key, p_ctx.mode)) {
		return coerce_by_key(p_ctx, p_val, r_out, r_err);
	}
	if (p_val.get_type() == Variant::ARRAY) {
		Array out;
		const bool ok = coerce_world_array(Array(p_val), p_ctx.mode, out, r_err);
		r_out = out;
		return ok;
	}
	r_out = p_val;
	return true;
}

} // namespace

bool coerce_world_array(const Array &p_in, CoerceMode p_mode, Array &r_out, std::string &r_err) {
	Array tmp;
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
			tmp.push_back(coerced);
			continue;
		}
		if (item.get_type() == Variant::ARRAY) {
			Array sub;
			if (!coerce_world_array(Array(item), p_mode, sub, r_err)) {
				return false;
			}
			tmp.push_back(sub);
			continue;
		}
		tmp.push_back(item);
	}
	r_out = tmp;
	return true;
}

bool coerce_world_dict(const Dictionary &p_in, CoerceMode p_mode, Dictionary &r_out, std::string &r_err) {
	Dictionary tmp;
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
		tmp[key] = coerced;
	}
	r_out = tmp;
	return true;
}

} // namespace GardenBakerWorldApi
