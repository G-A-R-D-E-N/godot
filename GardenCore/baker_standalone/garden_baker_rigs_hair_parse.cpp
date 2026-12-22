/**************************************************************************/
/*  garden_baker_rigs_hair_parse.cpp                                      */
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

namespace GardenBakerCApi {

namespace {

bool normalize_face_layer(const Variant &p_raw, Dictionary &r_dst, std::string &r_err) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_err = "layers elements must be objects";
		return false;
	}
	const Dictionary src = p_raw;
	r_dst = src;
	if (src.has("mask_dds_base64")) {
		PackedByteArray bytes;
		if (!read_b64_bytes(src["mask_dds_base64"], bytes, { "mask_dds_base64", &r_err })) {
			return false;
		}
		r_dst["mask_dds_bytes"] = bytes;
	}
	if (src.has("mask_rgba8_base64")) {
		PackedByteArray bytes;
		if (!read_b64_bytes(src["mask_rgba8_base64"], bytes, { "mask_rgba8_base64", &r_err })) {
			return false;
		}
		r_dst["mask_rgba8"] = bytes;
	}
	return true;
}

bool normalize_skin_tint_item_buffers(const Dictionary &p_src, Dictionary &r_dst, std::string &r_err) {
	static const char *const k_pairs[][2] = {
		{ "source_dds_base64", "source_dds_bytes" },
		{ "source_rgba8_base64", "source_rgba8" },
		{ "palette_dds_base64", "palette_dds_bytes" },
		{ "palette_rgba8_base64", "palette_rgba8" },
	};
	for (const auto &pair : k_pairs) {
		if (!p_src.has(pair[0])) {
			continue;
		}
		PackedByteArray bytes;
		if (!read_b64_bytes(p_src[pair[0]], bytes, { pair[0], &r_err })) {
			return false;
		}
		r_dst[pair[1]] = bytes;
	}
	return true;
}

bool normalize_skin_tint_item(const Variant &p_raw, Dictionary &r_dst, std::string &r_err) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_err = "items elements must be JSON objects";
		return false;
	}
	const Dictionary src = p_raw;
	r_dst = src;
	if (!normalize_skin_tint_item_buffers(src, r_dst, r_err)) {
		return false;
	}
	if (src.has("tint")) {
		PackedFloat32Array tint;
		if (!read_f32_array(src["tint"], 1, tint, { "tint", &r_err })) {
			return false;
		}
		r_dst["tint"] = tint;
	}
	if (src.has("layers")) {
		if (src["layers"].get_type() != Variant::ARRAY) {
			r_err = "layers must be a JSON array";
			return false;
		}
		const Array raw_layers = src["layers"];
		Array out_layers;
		for (int64_t i = 0; i < raw_layers.size(); i++) {
			Dictionary layer;
			if (!normalize_face_layer(raw_layers[i], layer, r_err)) {
				return false;
			}
			out_layers.push_back(layer);
		}
		r_dst["layers"] = out_layers;
	}
	return true;
}

bool normalize_bone_entry(const Variant &p_raw, Dictionary &r_dst, std::string &r_err) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_err = "skeleton_bones elements must be JSON objects";
		return false;
	}
	const Dictionary src = p_raw;
	r_dst = src;
	if (src.has("rest_transform")) {
		Transform3D xf;
		if (!read_transform3d(src["rest_transform"], xf, { "rest_transform", &r_err })) {
			return false;
		}
		r_dst["rest_transform"] = xf;
	}
	if (src.has("rest_pos")) {
		PackedFloat32Array f;
		if (!read_f32_array(src["rest_pos"], 3, f, { "rest_pos", &r_err }) || f.size() != 3) {
			r_err = "rest_pos must have 3 numbers";
			return false;
		}
		r_dst["rest_pos"] = Vector3(f[0], f[1], f[2]);
	}
	if (src.has("rest_scale")) {
		PackedFloat32Array f;
		if (!read_f32_array(src["rest_scale"], 3, f, { "rest_scale", &r_err }) || f.size() != 3) {
			r_err = "rest_scale must have 3 numbers";
			return false;
		}
		r_dst["rest_scale"] = Vector3(f[0], f[1], f[2]);
	}
	if (src.has("rest_rot")) {
		PackedFloat32Array f;
		if (!read_f32_array(src["rest_rot"], 1, f, { "rest_rot", &r_err })) {
			return false;
		}
		if (f.size() == 4) {
			r_dst["rest_rot"] = Quaternion(f[0], f[1], f[2], f[3]);
		} else if (f.size() == 9) {
			r_dst["rest_rot"] = Basis(f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8]);
		} else {
			r_err = "rest_rot must have 4 (quaternion) or 9 (basis) numbers";
			return false;
		}
	}
	return true;
}

bool normalize_part_mesh_arrays(const Dictionary &p_src, Dictionary &r_dst, std::string &r_err) {
	if (p_src.has("positions")) {
		PackedVector3Array v;
		if (!read_vec3_array(p_src["positions"], v, { "positions", &r_err })) {
			return false;
		}
		r_dst["positions"] = v;
	}
	if (p_src.has("normals")) {
		PackedVector3Array v;
		if (!read_vec3_array(p_src["normals"], v, { "normals", &r_err })) {
			return false;
		}
		r_dst["normals"] = v;
	}
	if (p_src.has("tangents")) {
		PackedFloat32Array v;
		if (!read_f32_array(p_src["tangents"], 4, v, { "tangents", &r_err })) {
			return false;
		}
		r_dst["tangents"] = v;
	}
	if (p_src.has("uvs")) {
		PackedVector2Array v;
		if (!read_vec2_array(p_src["uvs"], v, { "uvs", &r_err })) {
			return false;
		}
		r_dst["uvs"] = v;
	}
	if (p_src.has("colors")) {
		PackedColorArray v;
		if (!read_color_array(p_src["colors"], v, { "colors", &r_err })) {
			return false;
		}
		r_dst["colors"] = v;
	}
	if (p_src.has("indices")) {
		PackedInt32Array v;
		if (!read_i32_array(p_src["indices"], v, { "indices", &r_err })) {
			return false;
		}
		r_dst["indices"] = v;
	}
	return true;
}

bool normalize_part_skin(const Dictionary &p_src, Dictionary &r_dst, std::string &r_err) {
	if (p_src.has("bone_indices")) {
		PackedInt32Array v;
		if (!read_i32_array(p_src["bone_indices"], v, { "bone_indices", &r_err })) {
			return false;
		}
		r_dst["bone_indices"] = v;
	}
	if (p_src.has("bone_weights")) {
		PackedFloat32Array v;
		if (!read_f32_array(p_src["bone_weights"], 1, v, { "bone_weights", &r_err })) {
			return false;
		}
		r_dst["bone_weights"] = v;
	}
	if (p_src.has("skin_bone_names")) {
		PackedStringArray v;
		if (!read_string_array(p_src["skin_bone_names"], v, { "skin_bone_names", &r_err })) {
			return false;
		}
		r_dst["skin_bone_names"] = v;
	}
	if (p_src.has("skin_inverse_binds")) {
		if (p_src["skin_inverse_binds"].get_type() != Variant::ARRAY) {
			r_err = "skin_inverse_binds must be a JSON array";
			return false;
		}
		const Array raw = p_src["skin_inverse_binds"];
		Array out;
		for (int64_t i = 0; i < raw.size(); i++) {
			Transform3D xf;
			if (!read_transform3d(raw[i], xf, { "skin_inverse_binds", &r_err })) {
				return false;
			}
			out.push_back(xf);
		}
		r_dst["skin_inverse_binds"] = out;
	}
	return true;
}

bool normalize_npc_part(const Variant &p_raw, Dictionary &r_dst, std::string &r_err) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_err = "parts elements must be JSON objects";
		return false;
	}
	const Dictionary src = p_raw;
	r_dst = src;
	if (src.has("nif_bytes_base64")) {
		PackedByteArray bytes;
		if (!read_b64_bytes(src["nif_bytes_base64"], bytes, { "nif_bytes_base64", &r_err })) {
			return false;
		}
		r_dst["nif_bytes"] = bytes;
	}
	return normalize_part_mesh_arrays(src, r_dst, r_err) &&
			normalize_part_skin(src, r_dst, r_err);
}

bool normalize_npc_spec(const Variant &p_raw, Dictionary &r_dst, std::string &r_err) {
	if (p_raw.get_type() != Variant::DICTIONARY) {
		r_err = "specs elements must be JSON objects";
		return false;
	}
	const Dictionary src = p_raw;
	r_dst = src;
	if (src.has("skeleton_bones")) {
		if (src["skeleton_bones"].get_type() != Variant::ARRAY) {
			r_err = "skeleton_bones must be a JSON array";
			return false;
		}
		const Array raw_bones = src["skeleton_bones"];
		Array bones;
		for (int64_t i = 0; i < raw_bones.size(); i++) {
			Dictionary bone;
			if (!normalize_bone_entry(raw_bones[i], bone, r_err)) {
				return false;
			}
			bones.push_back(bone);
		}
		r_dst["skeleton_bones"] = bones;
	}
	if (!src.has("parts") || src["parts"].get_type() != Variant::ARRAY) {
		r_err = "NPC spec requires a parts array";
		return false;
	}
	const Array raw_parts = src["parts"];
	Array parts;
	for (int64_t i = 0; i < raw_parts.size(); i++) {
		Dictionary part;
		if (!normalize_npc_part(raw_parts[i], part, r_err)) {
			return false;
		}
		parts.push_back(part);
	}
	r_dst["parts"] = parts;
	return true;
}

} // namespace

bool parse_skin_tint_request_json(const char *p_json, SkinTintRequest &r_req, std::string &r_err) {
	Variant root;
	if (!parse_json_value(p_json, root, r_err)) {
		return false;
	}
	if (root.get_type() != Variant::DICTIONARY) {
		r_err = "Skin tint request JSON must be an object";
		return false;
	}
	const Dictionary src = root;
	if (!src.has("items") || src["items"].get_type() != Variant::ARRAY) {
		r_err = "Skin tint request requires an items array";
		return false;
	}
	r_req = SkinTintRequest{};
	r_req.output_gpak_path = String(src.get("output_gpak_path", String())).strip_edges();
	r_req.mount_prefix = String(src.get("mount_prefix", String()));
	r_req.is_delta = bool(src.get("is_delta", false));
	r_req.zstd_level = int(src.get("zstd_level", 3));
	const Array raw_items = src["items"];
	for (int64_t i = 0; i < raw_items.size(); i++) {
		Dictionary item;
		if (!normalize_skin_tint_item(raw_items[i], item, r_err)) {
			return false;
		}
		if (!item.has("zstd_level")) {
			item["zstd_level"] = r_req.zstd_level;
		}
		r_req.items.push_back(item);
	}
	return true;
}

bool parse_npc_rig_request_json(const char *p_json, NpcRigRequest &r_req, std::string &r_err) {
	Variant root;
	if (!parse_json_value(p_json, root, r_err)) {
		return false;
	}
	if (root.get_type() != Variant::DICTIONARY) {
		r_err = "NPC rig request JSON must be an object";
		return false;
	}
	const Dictionary src = root;
	if (!src.has("specs") || src["specs"].get_type() != Variant::ARRAY) {
		r_err = "NPC rig request requires a specs array";
		return false;
	}
	r_req = NpcRigRequest{};
	r_req.radicle_lib_path = String(src.get("radicle_lib_path", String()));
	r_req.max_threads = int(src.get("max_threads", 0));
	const Array raw_specs = src["specs"];
	for (int64_t i = 0; i < raw_specs.size(); i++) {
		Dictionary spec;
		if (!normalize_npc_spec(raw_specs[i], spec, r_err)) {
			return false;
		}
		r_req.specs.push_back(spec);
	}
	return true;
}

} // namespace GardenBakerCApi
