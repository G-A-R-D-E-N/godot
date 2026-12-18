/**************************************************************************/
/*  baker_worldspace_tscn.cpp                                             */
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

#include "baker_worldspace_tscn.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace GardenBaker {

namespace {

std::string to_lower_ascii(const std::string &p_in) {
	std::string out;
	out.reserve(p_in.size());
	for (unsigned char c : p_in) {
		if (c >= 'A' && c <= 'Z') {
			out.push_back(static_cast<char>(c - 'A' + 'a'));
		} else {
			out.push_back(static_cast<char>(c));
		}
	}
	return out;
}

std::string format_double(double p_val, int p_decimals = 6) {
	if (!std::isfinite(p_val) || std::fabs(p_val) < 1e-12) {
		return "0";
	}
	char buf[64];
	const int len = std::snprintf(buf, sizeof(buf), "%.*f", p_decimals, p_val);
	if (len <= 0) {
		return "0";
	}
	std::string s(buf, static_cast<size_t>(len));
	if (s.find('.') != std::string::npos) {
		while (!s.empty() && s.back() == '0') {
			s.pop_back();
		}
		if (!s.empty() && s.back() == '.') {
			s.pop_back();
		}
	}
	if (s == "-0" || s.empty()) {
		return "0";
	}
	return s;
}

std::string format_transform3d(const WorldspaceTransform &p_xf) {
	if (!p_xf.raw.empty()) {
		return p_xf.raw;
	}
	std::string out = "Transform3D(";
	for (int i = 0; i < 12; i++) {
		if (i > 0) {
			out.append(", ");
		}
		out.append(format_double(p_xf.m[i], 6));
	}
	out.push_back(')');
	return out;
}

std::string format_vector3(const double p_v[3]) {
	std::string out = "Vector3(";
	out.append(format_double(p_v[0], 6));
	out.append(", ");
	out.append(format_double(p_v[1], 6));
	out.append(", ");
	out.append(format_double(p_v[2], 6));
	out.push_back(')');
	return out;
}

void append_raw_with_trailing_nl(std::string &r_dst, const std::string &p_text) {
	if (p_text.empty()) {
		return;
	}
	r_dst.append(p_text);
	if (p_text.back() != '\n') {
		r_dst.push_back('\n');
	}
}

void append_kv_lines(
		std::string &r_dst,
		const std::string &p_prefix,
		const std::vector<std::pair<std::string, std::string>> &p_items) {
	for (const auto &kv : p_items) {
		if (kv.first.empty()) {
			continue;
		}
		r_dst.append(p_prefix);
		r_dst.append(kv.first);
		r_dst.append(" = ");
		r_dst.append(kv.second);
		r_dst.push_back('\n');
	}
}

class WorldspaceTscnBuilder {
	std::unordered_map<std::string, std::string> ext_ids;
	std::unordered_set<std::string> used_ext_ids;
	std::vector<std::string> ext_lines;
	int next_ext_id = 1;

	std::unordered_map<std::string, std::unordered_set<std::string>> used_names_by_parent;
	std::unordered_map<std::string, std::string> layer_paths;
	std::string layer_lines;

	std::vector<std::string> sub_blocks;
	std::string node_lines;

	void emit_layer_recursive(
			const std::string &p_key_lower,
			const std::unordered_map<std::string, WorldspaceLayerSpec> &p_map,
			std::unordered_set<std::string> &r_visiting) {
		if (layer_paths.find(p_key_lower) != layer_paths.end()) {
			return;
		}
		const auto it = p_map.find(p_key_lower);
		if (it == p_map.end() || !r_visiting.insert(p_key_lower).second) {
			layer_paths[p_key_lower] = ".";
			return;
		}
		const WorldspaceLayerSpec &info = it->second;
		std::string parent_path = ".";
		if (!info.parent.empty()) {
			const std::string parent_lower = to_lower_ascii(info.parent);
			if (p_map.find(parent_lower) != p_map.end()) {
				emit_layer_recursive(parent_lower, p_map, r_visiting);
				parent_path = layer_paths[parent_lower];
			}
		}
		const std::string base = info.editor_id.empty() ? info.key : info.editor_id;
		const std::string node_name = unique_name(parent_path, "Layer_" + base);
		layer_paths[p_key_lower] = (parent_path == ".") ? node_name : (parent_path + "/" + node_name);
		layer_lines.append("[node name=\"");
		layer_lines.append(escape_tscn_str(node_name));
		layer_lines.append("\" type=\"Node3D\" parent=\"");
		layer_lines.append(escape_tscn_str(parent_path));
		layer_lines.append("\"]\n\n");
	}

	void append_groups_attr(std::string &r_dst, const std::vector<std::string> &p_groups) const {
		if (p_groups.empty()) {
			return;
		}
		r_dst.append(" groups=[");
		for (size_t i = 0; i < p_groups.size(); i++) {
			if (i > 0) {
				r_dst.append(", ");
			}
			r_dst.push_back('"');
			r_dst.append(escape_tscn_str(p_groups[i]));
			r_dst.push_back('"');
		}
		r_dst.push_back(']');
	}

	void append_node_resources(const WorldspaceNodeSpec &p_node) {
		if (!p_node.mesh_sub_id.empty()) {
			node_lines.append("mesh = SubResource(\"");
			node_lines.append(escape_tscn_str(p_node.mesh_sub_id));
			node_lines.append("\")\n");
		} else if (!p_node.mesh_ext_id.empty()) {
			node_lines.append("mesh = ExtResource(\"");
			node_lines.append(escape_tscn_str(p_node.mesh_ext_id));
			node_lines.append("\")\n");
		} else if (!p_node.mesh_path.empty()) {
			const std::string mtype = p_node.mesh_type.empty() ? "ArrayMesh" : p_node.mesh_type;
			const std::string id = ensure_ext(p_node.mesh_path, mtype);
			node_lines.append("mesh = ExtResource(\"");
			node_lines.append(escape_tscn_str(id));
			node_lines.append("\")\n");
		}

		if (!p_node.material_ext_id.empty()) {
			node_lines.append("surface_material_override/0 = ExtResource(\"");
			node_lines.append(escape_tscn_str(p_node.material_ext_id));
			node_lines.append("\")\n");
		} else if (!p_node.material_path.empty()) {
			const std::string mtype = p_node.material_type.empty() ? "StandardMaterial3D" : p_node.material_type;
			const std::string id = ensure_ext(p_node.material_path, mtype);
			node_lines.append("surface_material_override/0 = ExtResource(\"");
			node_lines.append(escape_tscn_str(id));
			node_lines.append("\")\n");
		}

		if (!p_node.occluder_sub_id.empty()) {
			node_lines.append("occluder = SubResource(\"");
			node_lines.append(escape_tscn_str(p_node.occluder_sub_id));
			node_lines.append("\")\n");
		} else if (!p_node.occluder_ext_id.empty()) {
			node_lines.append("occluder = ExtResource(\"");
			node_lines.append(escape_tscn_str(p_node.occluder_ext_id));
			node_lines.append("\")\n");
		}
	}

	void append_node_visibility_and_props(const WorldspaceNodeSpec &p_node) {
		if (p_node.disabled) {
			node_lines.append("visible = false\nprocess_mode = 4\n");
		} else if (!p_node.visible) {
			node_lines.append("visible = false\n");
		}
		if (p_node.visibility_range_end > 0.0 && std::isfinite(p_node.visibility_range_end)) {
			node_lines.append("visibility_range_end = ");
			node_lines.append(format_double(p_node.visibility_range_end, 3));
			node_lines.append("\nvisibility_range_end_margin = ");
			node_lines.append(format_double(p_node.visibility_range_end_margin, 3));
			node_lines.append("\nvisibility_range_fade_mode = ");
			node_lines.append(std::to_string(p_node.visibility_range_fade_mode));
			node_lines.push_back('\n');
		}
		append_node_resources(p_node);
		append_kv_lines(node_lines, "", p_node.properties);
		append_raw_with_trailing_nl(node_lines, p_node.raw_lines);
	}

public:
	std::string ensure_ext(const std::string &p_path, const std::string &p_type, const std::string &p_preferred_id = "") {
		const std::string key = to_lower_ascii(p_path);
		const auto it = ext_ids.find(key);
		if (it != ext_ids.end()) {
			return it->second;
		}
		std::string id = p_preferred_id;
		if (id.empty()) {
			do {
				id = std::to_string(next_ext_id++);
			} while (used_ext_ids.find(id) != used_ext_ids.end());
		}
		used_ext_ids.insert(id);
		ext_ids[key] = id;
		std::string line = "[ext_resource type=\"";
		line.append(escape_tscn_str(p_type.empty() ? "Resource" : p_type));
		line.append("\" path=\"");
		line.append(escape_tscn_str(p_path));
		line.append("\" id=\"");
		line.append(escape_tscn_str(id));
		line.append("\"]");
		ext_lines.push_back(std::move(line));
		return id;
	}

	std::string unique_name(const std::string &p_parent_path, const std::string &p_wanted) {
		const std::string base = sanitize_worldspace_node_name(p_wanted, "Node");
		std::unordered_set<std::string> &siblings = used_names_by_parent[to_lower_ascii(p_parent_path)];
		const std::string base_lower = to_lower_ascii(base);
		if (siblings.insert(base_lower).second) {
			return base;
		}
		int suffix = 2;
		while (true) {
			const std::string cand = base + "_" + std::to_string(suffix);
			if (siblings.insert(to_lower_ascii(cand)).second) {
				return cand;
			}
			suffix++;
		}
	}

	void add_sub_resource(const WorldspaceSubResource &p_sr) {
		if (!p_sr.raw_block.empty()) {
			std::string block = p_sr.raw_block;
			if (block.back() != '\n') {
				block.push_back('\n');
			}
			if (block.size() < 2 || block[block.size() - 2] != '\n') {
				block.push_back('\n');
			}
			sub_blocks.push_back(std::move(block));
			return;
		}
		std::string block = "[sub_resource type=\"";
		block.append(escape_tscn_str(p_sr.type.empty() ? "Resource" : p_sr.type));
		block.append("\" id=\"");
		block.append(escape_tscn_str(p_sr.id));
		block.append("\"]\n");
		append_kv_lines(block, "", p_sr.properties);
		append_raw_with_trailing_nl(block, p_sr.raw_body);
		block.push_back('\n');
		sub_blocks.push_back(std::move(block));
	}

	void emit_layers(const std::vector<WorldspaceLayerSpec> &p_layers) {
		std::unordered_map<std::string, WorldspaceLayerSpec> layer_map;
		std::vector<std::string> order;
		order.reserve(p_layers.size());
		for (const WorldspaceLayerSpec &l : p_layers) {
			if (l.key.empty()) {
				continue;
			}
			const std::string k = to_lower_ascii(l.key);
			if (layer_map.find(k) == layer_map.end()) {
				order.push_back(k);
			}
			layer_map[k] = l;
		}
		std::unordered_set<std::string> visiting;
		for (const std::string &k : order) {
			emit_layer_recursive(k, layer_map, visiting);
		}
	}

	void emit_node(const WorldspaceNodeSpec &p_node, const std::string &p_default_type = "Node3D") {
		if (!p_node.raw_section.empty()) {
			append_raw_with_trailing_nl(node_lines, p_node.raw_section);
			if (node_lines.size() < 2 || node_lines[node_lines.size() - 2] != '\n') {
				node_lines.push_back('\n');
			}
			return;
		}

		std::string parent_path = p_node.parent;
		if (parent_path.empty()) {
			if (!p_node.layer.empty()) {
				const auto it = layer_paths.find(to_lower_ascii(p_node.layer));
				parent_path = (it != layer_paths.end()) ? it->second : ".";
			} else {
				parent_path = ".";
			}
		}

		const std::string name = p_node.unique_name
				? unique_name(parent_path, p_node.name.empty() ? "Ref" : p_node.name)
				: sanitize_worldspace_node_name(p_node.name, "Ref");

		std::string inst_id = p_node.instance_ext_id;
		if (inst_id.empty() && !p_node.instance_path.empty()) {
			inst_id = ensure_ext(p_node.instance_path, "PackedScene");
		}

		node_lines.append("[node name=\"");
		node_lines.append(escape_tscn_str(name));
		if (inst_id.empty()) {
			const std::string ntype = p_node.type.empty() ? p_default_type : p_node.type;
			node_lines.append("\" type=\"");
			node_lines.append(escape_tscn_str(ntype));
		}
		node_lines.append("\" parent=\"");
		node_lines.append(escape_tscn_str(parent_path));
		node_lines.push_back('"');
		if (!inst_id.empty()) {
			node_lines.append(" instance=ExtResource(\"");
			node_lines.append(escape_tscn_str(inst_id));
			node_lines.append("\")");
		}
		append_groups_attr(node_lines, p_node.groups);
		node_lines.append("]\n");

		append_kv_lines(node_lines, "metadata/", p_node.metadata);
		if (p_node.transform.has_transform || !p_node.transform.raw.empty()) {
			node_lines.append("transform = ");
			node_lines.append(format_transform3d(p_node.transform));
			node_lines.push_back('\n');
		}
		if (p_node.has_scale) {
			node_lines.append("scale = ");
			node_lines.append(format_vector3(p_node.scale));
			node_lines.push_back('\n');
		}
		append_node_visibility_and_props(p_node);
		node_lines.push_back('\n');
	}

	std::string finish(const WorldspaceCellSpec &p_cell) const {
		const size_t load_steps = ext_lines.size() + sub_blocks.size() + 1;
		std::string out;
		out.reserve(512 + ext_lines.size() * 96 + sub_blocks.size() * 128 + layer_lines.size() + node_lines.size());

		out.append("[gd_scene load_steps=");
		out.append(std::to_string(load_steps));
		out.append(" format=3]\n\n");

		for (const std::string &line : ext_lines) {
			out.append(line);
			out.push_back('\n');
		}
		if (!sub_blocks.empty()) {
			out.push_back('\n');
			for (const std::string &sr : sub_blocks) {
				out.append(sr);
			}
		}

		const std::string root_name = sanitize_worldspace_node_name(p_cell.root_name, "Cell");
		const std::string root_type = p_cell.root_type.empty() ? "Node3D" : p_cell.root_type;
		out.append("\n[node name=\"");
		out.append(escape_tscn_str(root_name));
		out.append("\" type=\"");
		out.append(escape_tscn_str(root_type));
		out.append("\"]\n");
		append_kv_lines(out, "metadata/", p_cell.root_metadata);
		append_kv_lines(out, "", p_cell.root_properties);
		append_raw_with_trailing_nl(out, p_cell.root_raw_lines);
		out.push_back('\n');

		out.append(layer_lines);
		out.append(node_lines);
		for (const std::string &extra : p_cell.extra_sections) {
			append_raw_with_trailing_nl(out, extra);
			if (out.size() < 2 || out[out.size() - 2] != '\n') {
				out.push_back('\n');
			}
		}
		return out;
	}
};

} // namespace

std::string escape_tscn_str(const std::string &p_in) {
	std::string out;
	out.reserve(p_in.size() + 8);
	for (char c : p_in) {
		switch (c) {
			case '\\':
				out.append("\\\\");
				break;
			case '"':
				out.append("\\\"");
				break;
			case '\n':
				out.append("\\n");
				break;
			case '\r':
				out.append("\\r");
				break;
			case '\t':
				out.append("\\t");
				break;
			default:
				out.push_back(c);
				break;
		}
	}
	return out;
}

std::string sanitize_worldspace_node_name(const std::string &p_name, const std::string &p_fallback) {
	std::string out;
	out.reserve(p_name.size());
	for (char c : p_name) {
		if (c == '.' || c == '/' || c == ':' || c == '"' || c == '%' || c == '@' || c == '\\') {
			out.push_back('_');
		} else {
			out.push_back(c);
		}
	}
	return out.empty() ? p_fallback : out;
}

bool emit_worldspace_cell_tscn(const WorldspaceCellSpec &p_cell, std::string &r_out, std::string &r_error) {
	if (!p_cell.valid) {
		r_error = p_cell.parse_error.empty() ? "invalid worldspace cell spec" : p_cell.parse_error;
		return false;
	}
	if (p_cell.stem.empty()) {
		r_error = "worldspace cell stem is empty";
		return false;
	}

	WorldspaceTscnBuilder builder;
	for (const WorldspaceExtResource &ext : p_cell.ext_resources) {
		if (!ext.path.empty()) {
			builder.ensure_ext(ext.path, ext.type, ext.id);
		}
	}
	for (const WorldspaceSubResource &sr : p_cell.sub_resources) {
		builder.add_sub_resource(sr);
	}
	builder.emit_layers(p_cell.layers);

	for (const WorldspaceNodeSpec &ref : p_cell.refs) {
		builder.emit_node(ref, "Node3D");
	}
	for (const WorldspaceNodeSpec &node : p_cell.nodes) {
		builder.emit_node(node, "Node3D");
	}
	if (p_cell.has_terrain) {
		WorldspaceNodeSpec terrain = p_cell.terrain;
		if (terrain.name.empty() && terrain.raw_section.empty()) {
			terrain.name = "Terrain";
		}
		builder.emit_node(terrain, "MeshInstance3D");
	}
	for (const WorldspaceNodeSpec &probe : p_cell.pocket_probes) {
		builder.emit_node(probe, "ReflectionProbe");
	}
	if (p_cell.has_occluder) {
		WorldspaceNodeSpec occ = p_cell.occluder;
		if (occ.name.empty() && occ.raw_section.empty()) {
			occ.name = "ExteriorOccluder";
		}
		builder.emit_node(occ, "OccluderInstance3D");
	}

	r_out = builder.finish(p_cell);
	return true;
}

} // namespace GardenBaker
