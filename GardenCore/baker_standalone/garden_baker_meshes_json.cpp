/**************************************************************************/
/*  garden_baker_meshes_json.cpp                                          */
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

#include "garden_baker_meshes_json.h"

#include "garden_baker_json.h"
#include "scene/resources/surface_tool.h"

#include <cmath>
#include <string>

extern bool (*array_mesh_lightmap_unwrap_callback)(
		float p_texel_size,
		const float *p_vertices,
		const float *p_normals,
		int p_vertex_count,
		const int *p_indices,
		int p_index_count,
		const uint8_t *p_cache_data,
		bool *r_use_cache,
		uint8_t **r_mesh_cache,
		int *r_mesh_cache_size,
		float **r_uv,
		int **r_vertex,
		int *r_vertex_count,
		int **r_index,
		int *r_index_count,
		int *r_size_hint_x,
		int *r_size_hint_y);

namespace GardenBakerMeshes {

namespace {

using GardenBakerCApi::append_json_string;
using GardenBakerCApi::append_variant_json;
using GardenBakerCApi::base64_decode;
using GardenBakerCApi::parse_json_value;

bool is_numeric(const Variant &p_v) {
	return p_v.get_type() == Variant::INT || p_v.get_type() == Variant::FLOAT;
}

bool decode_b64_field(const Dictionary &p_src, const char *p_b64_key, PackedByteArray &r_bytes, std::string &r_err) {
	if (!p_src.has(p_b64_key)) {
		return true;
	}
	const Variant val = p_src[p_b64_key];
	if (val.get_type() != Variant::STRING) {
		r_err = std::string(p_b64_key) + " must be a base64 string";
		return false;
	}
	return base64_decode(String(val).std_string(), r_bytes, r_err);
}

bool copy_b64_to_bytes_key(const Dictionary &p_src, const char *p_b64_key, const char *p_dst_key, Dictionary &r_dst) {
	PackedByteArray decoded;
	std::string err;
	if (!decode_b64_field(p_src, p_b64_key, decoded, err)) {
		r_dst["__err"] = String::utf8(err.c_str());
		return false;
	}
	if (p_src.has(p_b64_key)) {
		r_dst[p_dst_key] = decoded;
	}
	return true;
}

bool coerce_vec2_field(Dictionary &r_dict, const char *p_key, std::string &r_err) {
	if (!r_dict.has(p_key) || r_dict[p_key].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array a = r_dict[p_key];
	if (a.size() != 2 || !is_numeric(a[0]) || !is_numeric(a[1])) {
		r_err = std::string(p_key) + " must be a 2-number array";
		return false;
	}
	r_dict[p_key] = Vector2(static_cast<real_t>(double(a[0])), static_cast<real_t>(double(a[1])));
	return true;
}

bool coerce_vec3_field(Dictionary &r_dict, const char *p_key, std::string &r_err) {
	if (!r_dict.has(p_key) || r_dict[p_key].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array a = r_dict[p_key];
	if (a.size() != 3 || !is_numeric(a[0]) || !is_numeric(a[1]) || !is_numeric(a[2])) {
		r_err = std::string(p_key) + " must be a 3-number array";
		return false;
	}
	r_dict[p_key] = Vector3(static_cast<real_t>(double(a[0])), static_cast<real_t>(double(a[1])), static_cast<real_t>(double(a[2])));
	return true;
}

bool coerce_color_field(Dictionary &r_dict, const char *p_key, std::string &r_err) {
	if (!r_dict.has(p_key) || r_dict[p_key].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array a = r_dict[p_key];
	if ((a.size() != 3 && a.size() != 4) || !is_numeric(a[0]) || !is_numeric(a[1]) || !is_numeric(a[2]) || (a.size() == 4 && !is_numeric(a[3]))) {
		r_err = std::string(p_key) + " must be a 3- or 4-number color array";
		return false;
	}
	const float alpha = (a.size() == 4) ? static_cast<float>(double(a[3])) : 1.0f;
	r_dict[p_key] = Color(static_cast<float>(double(a[0])), static_cast<float>(double(a[1])), static_cast<float>(double(a[2])), alpha);
	return true;
}

bool convert_gi_hint(const Dictionary &p_raw, bool p_is_emission, Dictionary &r_out, std::string &r_err) {
	r_out = clone_dict_basic(p_raw, "rgba8_base64");
	if (p_raw.has("rgba8_base64")) {
		PackedByteArray bytes;
		if (!decode_b64_field(p_raw, "rgba8_base64", bytes, r_err)) {
			return false;
		}
		r_out["rgba8"] = bytes;
	}
	if (!coerce_vec2_field(r_out, "uv_offset", r_err) || !coerce_vec2_field(r_out, "uv_scale", r_err)) {
		return false;
	}
	if (p_is_emission) {
		return coerce_vec3_field(r_out, "tint_linear", r_err);
	}
	return coerce_vec2_field(r_out, "opacity_range", r_err) && coerce_color_field(r_out, "tint_linear", r_err);
}

bool convert_piece_spec(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	r_out = clone_dict_basic(p_raw);
	if (p_raw.has("tris")) {
		PackedInt32Array tris;
		if (!read_i32_array(p_raw["tris"], tris, r_err)) {
			return false;
		}
		r_out["tris"] = tris;
	}
	if (p_raw.has("atlas_vertex")) {
		PackedInt32Array av;
		if (!read_i32_array(p_raw["atlas_vertex"], av, r_err)) {
			return false;
		}
		r_out["atlas_vertex"] = av;
	}
	if (p_raw.has("atlas_uv")) {
		PackedFloat32Array auv;
		if (!read_f32_array(p_raw["atlas_uv"], auv, r_err)) {
			return false;
		}
		r_out["atlas_uv"] = auv;
	}
	if (p_raw.has("gi_albedo_hint") && p_raw["gi_albedo_hint"].get_type() == Variant::DICTIONARY) {
		Dictionary hint;
		if (!convert_gi_hint(Dictionary(p_raw["gi_albedo_hint"]), false, hint, r_err)) {
			return false;
		}
		r_out["gi_albedo_hint"] = hint;
	}
	return true;
}

bool convert_part_spec(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	r_out = clone_dict_basic(p_raw);
	if (!coerce_color_field(r_out, "emission_color", r_err)) {
		return false;
	}
	if (p_raw.has("gi_albedo_hint") && p_raw["gi_albedo_hint"].get_type() == Variant::DICTIONARY) {
		Dictionary hint;
		if (!convert_gi_hint(Dictionary(p_raw["gi_albedo_hint"]), false, hint, r_err)) {
			return false;
		}
		r_out["gi_albedo_hint"] = hint;
	}
	if (p_raw.has("gi_emission_hint") && p_raw["gi_emission_hint"].get_type() == Variant::DICTIONARY) {
		Dictionary hint;
		if (!convert_gi_hint(Dictionary(p_raw["gi_emission_hint"]), true, hint, r_err)) {
			return false;
		}
		r_out["gi_emission_hint"] = hint;
	}
	if (p_raw.has("pieces") && p_raw["pieces"].get_type() == Variant::ARRAY) {
		const Array raw_pieces = p_raw["pieces"];
		Array out_pieces;
		for (int64_t i = 0; i < raw_pieces.size(); i++) {
			if (raw_pieces[i].get_type() != Variant::DICTIONARY) {
				r_err = "part piece must be a JSON object";
				return false;
			}
			Dictionary piece;
			if (!convert_piece_spec(Dictionary(raw_pieces[i]), piece, r_err)) {
				return false;
			}
			out_pieces.push_back(piece);
		}
		r_out["pieces"] = out_pieces;
	}
	return true;
}

std::string output_key_name(const String &p_key) {
	if (p_key == "stex_bytes") {
		return "stex_bytes_base64";
	}
	if (p_key == "thumb_rgba8") {
		return "thumb_rgba8_base64";
	}
	if (p_key == "rough_stex_bytes") {
		return "rough_stex_bytes_base64";
	}
	if (p_key == "spec_stex_bytes") {
		return "spec_stex_bytes_base64";
	}
	if (p_key == "scn_bytes") {
		return "scn_bytes_base64";
	}
	return p_key.std_string();
}

void append_result_item_json(std::string &r_out, const Dictionary &p_item) {
	r_out.push_back('{');
	const Array keys = p_item.keys();
	for (int64_t i = 0; i < keys.size(); i++) {
		if (i > 0) {
			r_out.push_back(',');
		}
		const String key = String(keys[i]);
		append_json_string(r_out, output_key_name(key));
		r_out.push_back(':');
		append_variant_json(r_out, p_item[keys[i]]);
	}
	r_out.push_back('}');
}

} // namespace

bool read_i32_array(const Variant &p_val, PackedInt32Array &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::PACKED_INT32_ARRAY) {
		r_out = p_val;
		return true;
	}
	if (p_val.get_type() != Variant::ARRAY) { r_err = "expected integer array"; return false; }
	const Array arr = p_val;
	r_out.resize(arr.size());
	for (int64_t i = 0; i < arr.size(); i++) {
		if (!is_numeric(arr[i])) { r_err = "integer array contains non-numeric element"; return false; }
		r_out.write[i] = static_cast<int32_t>(int64_t(arr[i]));
	}
	return true;
}

bool read_f32_array(const Variant &p_val, PackedFloat32Array &r_out, std::string &r_err) {
	if (p_val.get_type() == Variant::PACKED_FLOAT32_ARRAY) {
		r_out = p_val;
		return true;
	}
	if (p_val.get_type() != Variant::ARRAY) { r_err = "expected number array"; return false; }
	const Array arr = p_val;
	r_out.resize(arr.size());
	for (int64_t i = 0; i < arr.size(); i++) {
		if (!is_numeric(arr[i])) { r_err = "number array contains non-numeric element"; return false; }
		r_out.write[i] = static_cast<float>(double(arr[i]));
	}
	return true;
}

Dictionary clone_dict_basic(const Dictionary &p_src, const char *p_skip_key) {
	Dictionary dst;
	const Array keys = p_src.keys();
	for (int64_t i = 0; i < keys.size(); i++) {
		if (p_skip_key != nullptr && String(keys[i]) == p_skip_key) {
			continue;
		}
		dst[keys[i]] = p_src[keys[i]];
	}
	return dst;
}

bool parse_request_object(const char *p_json, Dictionary &r_req, std::string &r_err) {
	if (p_json == nullptr || p_json[0] == '\0') {
		r_err = "request JSON is null or empty";
		return false;
	}
	Variant root;
	if (!parse_json_value(p_json, root, r_err)) {
		return false;
	}
	if (root.get_type() != Variant::DICTIONARY) {
		r_err = "request JSON must be an object";
		return false;
	}
	r_req = Dictionary(root);
	return true;
}

bool extract_writer_options(const Dictionary &p_req, WriterOptions &r_opts, std::string &r_err) {
	if (p_req.has("output_gpak_path")) {
		if (p_req["output_gpak_path"].get_type() != Variant::STRING) {
			r_err = "output_gpak_path must be a string";
			return false;
		}
		r_opts.output_gpak_path = String(p_req["output_gpak_path"]);
	}
	r_opts.max_chunk_bytes = int64_t(p_req.get("max_chunk_bytes", int64_t(0)));
	if (r_opts.max_chunk_bytes < 0) {
		r_err = "max_chunk_bytes must be non-negative";
		return false;
	}
	r_opts.mount_prefix = String(p_req.get("mount_prefix", String()));
	r_opts.is_delta = bool(p_req.get("is_delta", false));
	r_opts.zstd_level = int(p_req.get("zstd_level", 3));
	r_opts.cluster_tree_path = String(p_req.get("cluster_tree_path", String()));
	r_opts.cluster_tree_names_root = String(p_req.get("cluster_tree_names_root", String()));
	return true;
}

bool extract_specs_array(const Dictionary &p_req, Array &r_raw_specs, std::string &r_err) {
	if (!p_req.has("specs") || p_req["specs"].get_type() != Variant::ARRAY) {
		r_err = "request JSON must contain a 'specs' array";
		return false;
	}
	r_raw_specs = Array(p_req["specs"]);
	for (int64_t i = 0; i < r_raw_specs.size(); i++) {
		if (r_raw_specs[i].get_type() != Variant::DICTIONARY) {
			r_err = "each entry in 'specs' must be a JSON object";
			return false;
		}
	}
	return true;
}

bool convert_dds_spec(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	r_out = clone_dict_basic(p_raw, "dds_bytes_base64");
	if (!p_raw.has("dds_bytes_base64")) {
		r_err = "DDS spec missing required 'dds_bytes_base64'";
		return false;
	}
	if (!copy_b64_to_bytes_key(p_raw, "dds_bytes_base64", "dds_bytes", r_out)) {
		r_err = String(r_out["__err"]).std_string();
		return false;
	}
	return true;
}

bool convert_openpbr_spec(const Dictionary &p_raw, const std::string &p_mode, Dictionary &r_out, std::string &r_err) {
	r_out = clone_dict_basic(p_raw, "dds_bytes_base64");
	if (!copy_b64_to_bytes_key(p_raw, "dds_bytes_base64", "dds_bytes", r_out)) {
		r_err = String(r_out["__err"]).std_string();
		return false;
	}
	if (p_mode == "slots") {
		r_out = clone_dict_basic(r_out, "spec_tint_rgb8_base64");
		if (!copy_b64_to_bytes_key(p_raw, "spec_tint_rgb8_base64", "spec_tint_rgb8", r_out)) {
			r_err = String(r_out["__err"]).std_string();
			return false;
		}
	}
	if (p_mode == "heights") {
		r_out = clone_dict_basic(r_out, "normal_rgba8_base64");
		if (!copy_b64_to_bytes_key(p_raw, "normal_rgba8_base64", "normal_rgba8", r_out)) {
			r_err = String(r_out["__err"]).std_string();
			return false;
		}
	}
	if (!r_out.has("dds_bytes") && (p_mode != "heights" || !r_out.has("normal_rgba8"))) {
		r_err = (p_mode == "heights")
				? "OpenPBR height spec requires 'dds_bytes_base64' or 'normal_rgba8_base64'"
				: "OpenPBR spec missing required 'dds_bytes_base64'";
		return false;
	}
	return true;
}

int32_t convert_nif_spec(const Dictionary &p_raw, Dictionary &r_out, std::string &r_err) {
	garden_baker_install_real_nif_geom();
	const bool lods_ready = SurfaceTool::simplify_scale_func != nullptr && SurfaceTool::simplify_with_attrib_func != nullptr;
	if (bool(p_raw.get("mesh_lods", false)) && !lods_ready) {
		r_err = "mesh_lods is unavailable in standalone CPU build (meshoptimizer not linked)";
		return static_cast<int32_t>(ERR_UNAVAILABLE);
	}
	const double unwrap_texel = double(p_raw.get("unwrap_texel_size", 0.0));
	if (std::isfinite(unwrap_texel) && unwrap_texel > 0.0 && array_mesh_lightmap_unwrap_callback == nullptr) {
		r_err = "unwrap_texel_size > 0 is unavailable in standalone CPU build (xatlas unwrap callback not linked)";
		return static_cast<int32_t>(ERR_UNAVAILABLE);
	}
	if (!p_raw.has("nif_bytes_base64")) {
		r_err = "NIF spec missing required 'nif_bytes_base64'";
		return static_cast<int32_t>(ERR_INVALID_PARAMETER);
	}
	r_out = clone_dict_basic(p_raw, "nif_bytes_base64");
	if (!copy_b64_to_bytes_key(p_raw, "nif_bytes_base64", "nif_bytes", r_out)) {
		r_err = String(r_out["__err"]).std_string();
		return static_cast<int32_t>(ERR_INVALID_PARAMETER);
	}
	if (p_raw.has("collides_with_nothing_layers")) {
		PackedInt32Array layers;
		if (!read_i32_array(p_raw["collides_with_nothing_layers"], layers, r_err)) {
			return static_cast<int32_t>(ERR_INVALID_PARAMETER);
		}
		r_out["collides_with_nothing_layers"] = layers;
	}
	if (p_raw.has("parts") && p_raw["parts"].get_type() == Variant::ARRAY) {
		const Array raw_parts = p_raw["parts"];
		Array out_parts;
		for (int64_t i = 0; i < raw_parts.size(); i++) {
			if (raw_parts[i].get_type() != Variant::DICTIONARY) {
				r_err = "NIF part spec must be a JSON object";
				return static_cast<int32_t>(ERR_INVALID_PARAMETER);
			}
			Dictionary part;
			if (!convert_part_spec(Dictionary(raw_parts[i]), part, r_err)) {
				return static_cast<int32_t>(ERR_INVALID_PARAMETER);
			}
			out_parts.push_back(part);
		}
		r_out["parts"] = out_parts;
	}
	return 0;
}

std::string build_batch_result_json(
		const std::string &p_mode,
		const Array &p_results,
		const GpakWriter *p_writer,
		bool &r_all_ok) {
	r_all_ok = true;
	for (int64_t i = 0; i < p_results.size(); i++) {
		const Dictionary item = p_results[i];
		if (!bool(item.get("ok", false))) {
			r_all_ok = false;
			break;
		}
	}
	std::string json = "{\"ok\":";
	json.append(r_all_ok ? "true" : "false");
	json.append(",\"backend\":\"cpu\"");
	if (!p_mode.empty()) {
		json.append(",\"mode\":");
		append_json_string(json, p_mode);
	}
	if (p_writer != nullptr) {
		json.append(",\"written_chunks\":");
		append_variant_json(json, p_writer->get_written_chunks());
		json.append(",\"entry_count\":");
		json.append(std::to_string(static_cast<int64_t>(p_writer->get_entry_count())));
		json.append(",\"unique_blob_count\":");
		json.append(std::to_string(static_cast<int64_t>(p_writer->get_unique_blob_count())));
		json.append(",\"dedup_bytes_saved\":");
		json.append(std::to_string(static_cast<int64_t>(p_writer->get_dedup_bytes_saved())));
		json.append(",\"total_uncompressed_bytes\":");
		json.append(std::to_string(static_cast<int64_t>(p_writer->get_total_uncompressed_bytes())));
		json.append(",\"total_compressed_bytes\":");
		json.append(std::to_string(static_cast<int64_t>(p_writer->get_total_compressed_bytes())));
	}
	json.append(",\"results\":[");
	for (int64_t i = 0; i < p_results.size(); i++) {
		if (i > 0) {
			json.push_back(',');
		}
		append_result_item_json(json, Dictionary(p_results[i]));
	}
	json.append("]}");
	return json;
}

} // namespace GardenBakerMeshes
