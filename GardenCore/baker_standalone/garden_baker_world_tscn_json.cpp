/**************************************************************************/
/*  garden_baker_world_tscn_json.cpp                                      */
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

#include "garden_baker_world_tscn_json.h"

#include "garden_baker_world_json.h"

#include <cmath>

namespace GardenBakerWorldApi {

namespace {

std::string get_str(const Dictionary &p_dict, const char *p_key, const char *p_default = "") {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() != Variant::STRING) {
		return p_default;
	}
	return String(p_dict[p_key]).std_string();
}

void read_kv_pairs(const Dictionary &p_dict, const char *p_key, std::vector<std::pair<std::string, std::string>> &r_out) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() != Variant::DICTIONARY) {
		return;
	}
	const Dictionary src = p_dict[p_key];
	const Array keys = src.keys();
	for (int64_t i = 0; i < keys.size(); i++) {
		const String k = String(keys[i]);
		const Variant v = src[keys[i]];
		if (v.get_type() == Variant::STRING) {
			r_out.emplace_back(k.std_string(), String(v).std_string());
		} else {
			std::string encoded;
			append_world_variant_json(encoded, v);
			r_out.emplace_back(k.std_string(), std::move(encoded));
		}
	}
}

void read_string_list(const Dictionary &p_dict, const char *p_key, std::vector<std::string> &r_out) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() != Variant::ARRAY) {
		return;
	}
	const Array arr = p_dict[p_key];
	for (int64_t i = 0; i < arr.size(); i++) {
		if (arr[i].get_type() == Variant::STRING) {
			r_out.push_back(String(arr[i]).std_string());
		}
	}
}

void parse_transform(const Dictionary &p_dict, GardenBaker::WorldspaceTransform &r_tf) {
	if (!p_dict.has("transform")) {
		return;
	}
	const Variant tv = p_dict["transform"];
	if (tv.get_type() == Variant::STRING) {
		r_tf.has_transform = true;
		r_tf.raw = String(tv).std_string();
		return;
	}
	if (tv.get_type() != Variant::ARRAY) {
		return;
	}
	const Array arr = tv;
	if (arr.size() != 12) {
		return;
	}
	for (int i = 0; i < 12; i++) {
		if (!is_json_number(arr[i])) {
			return;
		}
		r_tf.m[i] = double(arr[i]);
	}
	r_tf.has_transform = true;
}

void parse_node_spec(const Dictionary &p_dict, GardenBaker::WorldspaceNodeSpec &r_node) {
	r_node.name = get_str(p_dict, "name");
	r_node.parent = get_str(p_dict, "parent");
	r_node.layer = get_str(p_dict, "layer");
	r_node.type = get_str(p_dict, "type");
	r_node.instance_path = get_str(p_dict, "instance_path");
	r_node.instance_ext_id = get_str(p_dict, "instance_ext_id");
	r_node.mesh_path = get_str(p_dict, "mesh_path");
	r_node.mesh_type = get_str(p_dict, "mesh_type");
	r_node.mesh_ext_id = get_str(p_dict, "mesh_ext_id");
	r_node.mesh_sub_id = get_str(p_dict, "mesh_sub_id");
	r_node.material_path = get_str(p_dict, "material_path");
	r_node.material_type = get_str(p_dict, "material_type");
	r_node.material_ext_id = get_str(p_dict, "material_ext_id");
	r_node.occluder_sub_id = get_str(p_dict, "occluder_sub_id");
	r_node.occluder_ext_id = get_str(p_dict, "occluder_ext_id");
	r_node.raw_lines = get_str(p_dict, "raw_lines");
	r_node.raw_section = get_str(p_dict, "raw_section");
	r_node.visible = bool(p_dict.get("visible", true));
	r_node.disabled = bool(p_dict.get("disabled", false));
	r_node.unique_name = bool(p_dict.get("unique_name", true));
	r_node.visibility_range_end = double(p_dict.get("visibility_range_end", 0.0));
	r_node.visibility_range_end_margin = double(p_dict.get("visibility_range_end_margin", 0.0));
	r_node.visibility_range_fade_mode = int(p_dict.get("visibility_range_fade_mode", 1));
	read_string_list(p_dict, "groups", r_node.groups);
	parse_transform(p_dict, r_node.transform);
	if (p_dict.has("scale") && p_dict["scale"].get_type() == Variant::ARRAY) {
		const Array s = p_dict["scale"];
		if (s.size() == 3 && is_json_number(s[0]) && is_json_number(s[1]) && is_json_number(s[2])) {
			r_node.has_scale = true;
			r_node.scale[0] = double(s[0]);
			r_node.scale[1] = double(s[1]);
			r_node.scale[2] = double(s[2]);
		}
	}
	read_kv_pairs(p_dict, "metadata", r_node.metadata);
	read_kv_pairs(p_dict, "properties", r_node.properties);
}

void parse_ext_resources(const Dictionary &p_dict, GardenBaker::WorldspaceCellSpec &r_cell) {
	if (!p_dict.has("ext_resources") || p_dict["ext_resources"].get_type() != Variant::ARRAY) {
		return;
	}
	const Array arr = p_dict["ext_resources"];
	for (int64_t i = 0; i < arr.size(); i++) {
		if (arr[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary d = arr[i];
		r_cell.ext_resources.push_back({ get_str(d, "type"), get_str(d, "path"), get_str(d, "id") });
	}
}

void parse_sub_resources(const Dictionary &p_dict, GardenBaker::WorldspaceCellSpec &r_cell) {
	if (!p_dict.has("sub_resources") || p_dict["sub_resources"].get_type() != Variant::ARRAY) {
		return;
	}
	const Array arr = p_dict["sub_resources"];
	for (int64_t i = 0; i < arr.size(); i++) {
		if (arr[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary d = arr[i];
		GardenBaker::WorldspaceSubResource sr;
		sr.type = get_str(d, "type");
		sr.id = get_str(d, "id");
		sr.raw_body = get_str(d, "raw_body");
		sr.raw_block = get_str(d, "raw_block");
		read_kv_pairs(d, "properties", sr.properties);
		r_cell.sub_resources.push_back(std::move(sr));
	}
}

void parse_layers(const Dictionary &p_dict, GardenBaker::WorldspaceCellSpec &r_cell) {
	if (!p_dict.has("layers") || p_dict["layers"].get_type() != Variant::ARRAY) {
		return;
	}
	const Array arr = p_dict["layers"];
	for (int64_t i = 0; i < arr.size(); i++) {
		if (arr[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		const Dictionary d = arr[i];
		r_cell.layers.push_back({ get_str(d, "key"), get_str(d, "editor_id"), get_str(d, "parent") });
	}
}

void parse_node_list(const Dictionary &p_dict, const char *p_key, std::vector<GardenBaker::WorldspaceNodeSpec> &r_out) {
	if (!p_dict.has(p_key) || p_dict[p_key].get_type() != Variant::ARRAY) {
		return;
	}
	const Array arr = p_dict[p_key];
	for (int64_t i = 0; i < arr.size(); i++) {
		if (arr[i].get_type() != Variant::DICTIONARY) {
			continue;
		}
		GardenBaker::WorldspaceNodeSpec node;
		parse_node_spec(Dictionary(arr[i]), node);
		r_out.push_back(std::move(node));
	}
}

Dictionary make_op_error(const std::string &p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error_message"] = String::utf8(p_msg.c_str());
	return out;
}

} // namespace

bool parse_worldspace_cell_spec(const Dictionary &p_dict, GardenBaker::WorldspaceCellSpec &r_cell, std::string &r_err) {
	r_cell = GardenBaker::WorldspaceCellSpec{};
	r_cell.stem = get_str(p_dict, "stem");
	if (r_cell.stem.empty()) {
		r_err = "Worldspace cell spec requires non-empty string 'stem'";
		return false;
	}
	r_cell.root_name = get_str(p_dict, "root_name", "Cell");
	r_cell.root_type = get_str(p_dict, "root_type", "Node3D");
	r_cell.root_raw_lines = get_str(p_dict, "root_raw_lines");
	read_kv_pairs(p_dict, "root_metadata", r_cell.root_metadata);
	read_kv_pairs(p_dict, "root_properties", r_cell.root_properties);
	parse_ext_resources(p_dict, r_cell);
	parse_sub_resources(p_dict, r_cell);
	parse_layers(p_dict, r_cell);
	parse_node_list(p_dict, "refs", r_cell.refs);
	parse_node_list(p_dict, "nodes", r_cell.nodes);
	parse_node_list(p_dict, "pocket_probes", r_cell.pocket_probes);
	if (p_dict.has("terrain") && p_dict["terrain"].get_type() == Variant::DICTIONARY) {
		r_cell.has_terrain = true;
		parse_node_spec(Dictionary(p_dict["terrain"]), r_cell.terrain);
	}
	if (p_dict.has("occluder") && p_dict["occluder"].get_type() == Variant::DICTIONARY) {
		r_cell.has_occluder = true;
		parse_node_spec(Dictionary(p_dict["occluder"]), r_cell.occluder);
	}
	read_string_list(p_dict, "extra_sections", r_cell.extra_sections);
	r_cell.valid = true;
	return true;
}

Dictionary run_land_repair_json(const Dictionary &p_spec) {
	if (!p_spec.has("coords") || !p_spec.has("heights")) {
		return make_op_error("land_repair requires 'coords' and 'heights' arrays");
	}
	PackedInt32Array coords;
	PackedFloat32Array heights;
	std::string err;
	if (!json_to_i32_array(p_spec["coords"], coords, err) || !json_to_f32_array(p_spec["heights"], heights, err)) {
		return make_op_error(err);
	}
	GardenBaker::LandRepairInput in;
	in.coords.assign(coords.ptr(), coords.ptr() + coords.size());
	in.heights.assign(heights.ptr(), heights.ptr() + heights.size());
	in.default_height = float(p_spec.get("default_height", 0.0));
	in.tolerance = double(p_spec.get("tolerance", GardenBaker::LAND_REPAIR_TOLERANCE));
	in.max_iterations = int(p_spec.get("max_iterations", GardenBaker::LAND_REPAIR_MAX_ITERATIONS));
	GardenBaker::LandRepairResult res;
	if (!GardenBaker::land_repair_saturated_tails(in, res)) {
		return make_op_error("land_repair_saturated_tails rejected input dimensions");
	}
	PackedInt32Array out_coords;
	PackedFloat32Array out_heights;
	out_coords.resize(static_cast<int64_t>(res.coords.size()));
	out_heights.resize(static_cast<int64_t>(res.heights.size()));
	for (size_t i = 0; i < res.coords.size(); i++) {
		out_coords.ptrw()[i] = res.coords[i];
	}
	for (size_t i = 0; i < res.heights.size(); i++) {
		out_heights.ptrw()[i] = res.heights[i];
	}
	Dictionary out;
	out["ok"] = true;
	out["cells"] = res.cells;
	out["replaced"] = res.replaced;
	out["solved"] = res.solved;
	out["max_change"] = double(res.max_change);
	out["iterations"] = res.iterations;
	out["worst_x"] = res.worst_x;
	out["worst_y"] = res.worst_y;
	out["converged"] = res.converged;
	out["coords"] = out_coords;
	out["heights"] = out_heights;
	return out;
}

Dictionary run_placement_dedupe_json(const Dictionary &p_spec) {
	if (!p_spec.has("items") || p_spec["items"].get_type() != Variant::ARRAY) {
		return make_op_error("placement_dedupe requires 'items' array");
	}
	const Array raw = p_spec["items"];
	std::vector<GardenBaker::DedupeItem> items;
	items.reserve(static_cast<size_t>(raw.size()));
	for (int64_t i = 0; i < raw.size(); i++) {
		if (raw[i].get_type() != Variant::DICTIONARY) {
			return make_op_error("placement_dedupe items must be JSON objects");
		}
		const Dictionary d = raw[i];
		GardenBaker::DedupeItem item;
		item.plugin_order = int(d.get("plugin_order", 0));
		item.form_id = static_cast<uint32_t>(int64_t(d.get("form_id", 0)));
		item.has_layer = d.has("layer") && d["layer"].get_type() == Variant::STRING;
		item.layer = item.has_layer ? String(d["layer"]).std_string() : std::string();
		item.code_layer = bool(d.get("code_layer", false));
		if (!d.has("matrix") || d["matrix"].get_type() != Variant::ARRAY || Array(d["matrix"]).size() != 12) {
			return make_op_error("placement_dedupe item requires 12-element 'matrix' array");
		}
		const Array mat = d["matrix"];
		for (int m = 0; m < 12; m++) {
			if (!is_json_number(mat[m]) || !std::isfinite(double(mat[m]))) {
				return make_op_error("placement_dedupe matrix elements must be finite numbers");
			}
			item.matrix[static_cast<size_t>(m)] = double(mat[m]);
		}
		items.push_back(std::move(item));
	}
	const std::vector<GardenBaker::DedupePair> pairs = GardenBaker::placement_dedupe_pairs(items);
	Array out_pairs;
	for (const GardenBaker::DedupePair &pair : pairs) {
		Dictionary entry;
		entry["dropped"] = static_cast<int64_t>(pair.dropped);
		entry["kept"] = static_cast<int64_t>(pair.kept);
		out_pairs.push_back(entry);
	}
	Dictionary out;
	out["ok"] = true;
	out["pairs"] = out_pairs;
	return out;
}

} // namespace GardenBakerWorldApi
