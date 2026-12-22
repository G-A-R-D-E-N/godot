/**************************************************************************/
/*  garden_baker_meshes_gaps_coerce.cpp                                   */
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

#include "garden_baker_meshes_gaps_coerce.h"

#include "garden_baker_meshes_gaps_arrays.h"
#include "garden_baker_meshes_json.h"

#include <string>

namespace GardenBakerMeshesGaps {

namespace {

bool coerce_vec3_key(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key) || r_d[p_key].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array a = r_d[p_key];
	if (a.size() != 3 || !all_nums(a, 3)) {
		r_err = std::string(p_key) + " must be a 3-number array";
		return false;
	}
	r_d[p_key] = Vector3(static_cast<real_t>(double(a[0])), static_cast<real_t>(double(a[1])), static_cast<real_t>(double(a[2])));
	return true;
}

bool coerce_vec2i_key(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key) || r_d[p_key].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array a = r_d[p_key];
	if (a.size() != 2 || !all_nums(a, 2)) {
		r_err = std::string(p_key) + " must be a 2-integer array";
		return false;
	}
	r_d[p_key] = Vector2i(static_cast<int32_t>(int64_t(a[0])), static_cast<int32_t>(int64_t(a[1])));
	return true;
}

bool coerce_aabb_key(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key) || r_d[p_key].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array a = r_d[p_key];
	if (a.size() != 6 || !all_nums(a, 6)) {
		r_err = std::string(p_key) + " must be a 6-number array [px,py,pz,sx,sy,sz]";
		return false;
	}
	r_d[p_key] = AABB(
			Vector3(static_cast<real_t>(double(a[0])), static_cast<real_t>(double(a[1])), static_cast<real_t>(double(a[2]))),
			Vector3(static_cast<real_t>(double(a[3])), static_cast<real_t>(double(a[4])), static_cast<real_t>(double(a[5]))));
	return true;
}

bool coerce_transform_key(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key) || r_d[p_key].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array a = r_d[p_key];
	if (a.size() != 12 || !all_nums(a, 12)) {
		r_err = std::string(p_key) + " must be a 12-number array";
		return false;
	}
	const Basis b(
			static_cast<real_t>(double(a[0])), static_cast<real_t>(double(a[1])), static_cast<real_t>(double(a[2])),
			static_cast<real_t>(double(a[3])), static_cast<real_t>(double(a[4])), static_cast<real_t>(double(a[5])),
			static_cast<real_t>(double(a[6])), static_cast<real_t>(double(a[7])), static_cast<real_t>(double(a[8])));
	const Vector3 o(static_cast<real_t>(double(a[9])), static_cast<real_t>(double(a[10])), static_cast<real_t>(double(a[11])));
	r_d[p_key] = Transform3D(b, o);
	return true;
}

bool coerce_field_vec3(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key)) {
		return true;
	}
	PackedVector3Array arr;
	if (!read_vec3_array(r_d[p_key], arr, r_err)) {
		return false;
	}
	r_d[p_key] = arr;
	return true;
}

bool coerce_field_vec2(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key)) {
		return true;
	}
	PackedVector2Array arr;
	if (!read_vec2_array(r_d[p_key], arr, r_err)) {
		return false;
	}
	r_d[p_key] = arr;
	return true;
}

bool coerce_field_f32(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key)) {
		return true;
	}
	PackedFloat32Array arr;
	if (!GardenBakerMeshes::read_f32_array(r_d[p_key], arr, r_err)) {
		return false;
	}
	r_d[p_key] = arr;
	return true;
}

bool coerce_field_i32(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key)) {
		return true;
	}
	PackedInt32Array arr;
	if (!GardenBakerMeshes::read_i32_array(r_d[p_key], arr, r_err)) {
		return false;
	}
	r_d[p_key] = arr;
	return true;
}

bool coerce_field_color(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key)) {
		return true;
	}
	PackedColorArray arr;
	if (!read_color_array(r_d[p_key], arr, r_err)) {
		return false;
	}
	r_d[p_key] = arr;
	return true;
}

bool coerce_field_bytes(Dictionary &r_d, const char *p_key, std::string &r_err) {
	if (!r_d.has(p_key)) {
		return true;
	}
	PackedByteArray arr;
	if (!read_byte_field(r_d[p_key], arr, r_err)) {
		return false;
	}
	r_d[p_key] = arr;
	return true;
}

bool coerce_custom_channels(Dictionary &r_out, std::string &r_err) {
	static const char *k_keys[4] = { "custom0", "custom1", "custom2", "custom3" };
	for (const char *key : k_keys) {
		if (!r_out.has(key)) {
			continue;
		}
		const Variant val = r_out[key];
		const Variant::Type vt = val.get_type();
		if (vt == Variant::PACKED_BYTE_ARRAY || vt == Variant::STRING) {
			if (!coerce_field_bytes(r_out, key, r_err)) {
				return false;
			}
			continue;
		}
		if (vt == Variant::PACKED_FLOAT32_ARRAY || vt == Variant::ARRAY) {
			if (!coerce_field_f32(r_out, key, r_err)) {
				return false;
			}
			continue;
		}
		r_err = std::string(key) + " must be a float array or base64 byte string";
		return false;
	}
	return true;
}

bool convert_surface_dict(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	r_out = GardenBakerMeshes::clone_dict_basic(p_raw);
	const bool ok = coerce_aabb_key(r_out, "aabb", r_err) &&
			coerce_field_vec3(r_out, "vertices", r_err) &&
			coerce_field_vec3(r_out, "normals", r_err) &&
			coerce_field_f32(r_out, "tangents", r_err) &&
			coerce_field_color(r_out, "colors", r_err) &&
			coerce_field_vec2(r_out, "uvs", r_err) &&
			coerce_field_vec2(r_out, "uv2s", r_err) &&
			coerce_custom_channels(r_out, r_err) &&
			coerce_field_i32(r_out, "bones", r_err) &&
			coerce_field_f32(r_out, "weights", r_err) &&
			coerce_field_i32(r_out, "indices", r_err);
	if (!ok || !r_out.has("lods") || r_out["lods"].get_type() != Variant::ARRAY) {
		return ok;
	}
	const Array raw_lods = r_out["lods"];
	Array out_lods;
	for (int64_t i = 0; i < raw_lods.size(); i++) {
		Dictionary ld = GardenBakerMeshes::clone_dict_basic(Dictionary(raw_lods[i]));
		if (!coerce_field_i32(ld, "indices", r_err)) {
			return false;
		}
		out_lods.push_back(ld);
	}
	r_out["lods"] = out_lods;
	return true;
}

bool convert_mesh_dict(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	r_out = GardenBakerMeshes::clone_dict_basic(p_raw);
	if (!coerce_aabb_key(r_out, "custom_aabb", r_err) || !coerce_vec2i_key(r_out, "lightmap_size_hint", r_err)) {
		return false;
	}
	if (!p_raw.has("surfaces") || p_raw["surfaces"].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array raw_s = p_raw["surfaces"];
	Array out_s;
	for (int64_t i = 0; i < raw_s.size(); i++) {
		Dictionary sd;
		if (!convert_surface_dict(Dictionary(raw_s[i]), sd, r_err)) {
			return false;
		}
		out_s.push_back(sd);
	}
	r_out["surfaces"] = out_s;
	return true;
}

bool convert_occ_shape(const Dictionary &p_raw, Dictionary &r_out, bool p_require_positions, std::string &r_err) {
	r_out = GardenBakerMeshes::clone_dict_basic(p_raw);
	const bool ok = coerce_field_vec3(r_out, "positions", r_err) &&
			coerce_field_vec3(r_out, "normals", r_err) &&
			coerce_field_i32(r_out, "indices", r_err) &&
			coerce_field_bytes(r_out, "triangle_flags", r_err) &&
			coerce_field_bytes(r_out, "triangle_opacity", r_err) &&
			coerce_field_vec3(r_out, "occluder_corners", r_err) &&
			coerce_field_bytes(r_out, "occluder_flags", r_err) &&
			coerce_field_bytes(r_out, "occluder_opacity", r_err) &&
			coerce_vec3_key(r_out, "bbox_min", r_err) &&
			coerce_vec3_key(r_out, "bbox_max", r_err);
	if (!ok) {
		return false;
	}
	if (p_require_positions && (!r_out.has("positions") || PackedVector3Array(r_out["positions"]).is_empty())) {
		r_err = "occlusion spec requires non-empty 'positions'";
		return false;
	}
	return true;
}

bool convert_scene_shapes(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	if (!p_raw.has("shapes") || p_raw["shapes"].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array raw_sh = p_raw["shapes"];
	Array out_sh;
	for (int64_t i = 0; i < raw_sh.size(); i++) {
		Dictionary sh = GardenBakerMeshes::clone_dict_basic(Dictionary(raw_sh[i]));
		if (!coerce_vec3_key(sh, "size", r_err) || !coerce_field_vec3(sh, "points", r_err) || !coerce_field_vec3(sh, "faces", r_err) || !coerce_field_vec3(sh, "data", r_err)) {
			return false;
		}
		out_sh.push_back(sh);
	}
	r_out["shapes"] = out_sh;
	return true;
}

bool convert_scene_nodes(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	if (!p_raw.has("nodes") || p_raw["nodes"].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array raw_n = p_raw["nodes"];
	Array out_n;
	for (int64_t i = 0; i < raw_n.size(); i++) {
		Dictionary nd = GardenBakerMeshes::clone_dict_basic(Dictionary(raw_n[i]));
		if (!coerce_transform_key(nd, "transform", r_err)) {
			return false;
		}
		if (nd.has("groups")) {
			PackedStringArray grps;
			if (!read_str_array(nd["groups"], grps, r_err)) {
				return false;
			}
			nd["groups"] = grps;
		}
		out_n.push_back(nd);
	}
	r_out["nodes"] = out_n;
	return true;
}

} // namespace

bool convert_hex_spec(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	r_out = GardenBakerMeshes::clone_dict_basic(p_raw, "normal_dds_bytes_base64");
	r_out = GardenBakerMeshes::clone_dict_basic(r_out, "albedo_dds_bytes_base64");
	r_out = GardenBakerMeshes::clone_dict_basic(r_out, "normal_rgba8_base64");
	r_out = GardenBakerMeshes::clone_dict_basic(r_out, "albedo_rgba8_base64");
	const bool ok = decode_b64_key(p_raw, "normal_dds_bytes_base64", "normal_dds_bytes", r_out) &&
			decode_b64_key(p_raw, "albedo_dds_bytes_base64", "albedo_dds_bytes", r_out) &&
			decode_b64_key(p_raw, "normal_rgba8_base64", "normal_rgba8", r_out) &&
			decode_b64_key(p_raw, "albedo_rgba8_base64", "albedo_rgba8", r_out);
	if (!ok) {
		r_err = String(r_out["__err"]).std_string();
		return false;
	}
	if (!r_out.has("normal_dds_bytes") && !r_out.has("normal_rgba8")) {
		r_err = "hex lattice spec requires normal_dds_bytes_base64 or normal_rgba8_base64";
		return false;
	}
	return true;
}

bool convert_scene_spec(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	r_out = GardenBakerMeshes::clone_dict_basic(p_raw);
	if (p_raw.has("meshes") && p_raw["meshes"].get_type() == Variant::ARRAY) {
		const Array raw_m = p_raw["meshes"];
		Array out_m;
		for (int64_t i = 0; i < raw_m.size(); i++) {
			Dictionary md;
			if (!convert_mesh_dict(Dictionary(raw_m[i]), md, r_err)) {
				return false;
			}
			out_m.push_back(md);
		}
		r_out["meshes"] = out_m;
	}
	return convert_scene_shapes(p_raw, r_out, r_err) && convert_scene_nodes(p_raw, r_out, r_err);
}

bool convert_occlusion_spec(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	const bool has_shapes = p_raw.has("shapes");
	if (!convert_occ_shape(p_raw, r_out, !has_shapes, r_err)) {
		return false;
	}
	if (!has_shapes) {
		return true;
	}
	if (p_raw["shapes"].get_type() != Variant::ARRAY) {
		r_err = "occlusion 'shapes' must be an array";
		return false;
	}
	const Array raw_s = p_raw["shapes"];
	if (raw_s.is_empty()) {
		r_err = "occlusion 'shapes' must not be empty";
		return false;
	}
	Array out_s;
	for (int64_t i = 0; i < raw_s.size(); i++) {
		if (raw_s[i].get_type() != Variant::DICTIONARY) {
			r_err = "occlusion shape entry must be a JSON object";
			return false;
		}
		Dictionary sd;
		if (!convert_occ_shape(Dictionary(raw_s[i]), sd, true, r_err)) {
			return false;
		}
		out_s.push_back(sd);
	}
	r_out["shapes"] = out_s;
	return true;
}

} // namespace GardenBakerMeshesGaps
