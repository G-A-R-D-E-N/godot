/**************************************************************************/
/*  baker_worldspace_tscn.h                                               */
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

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace GardenBaker {

// Pure C++20 structs — zero Godot Variant/StringName/Object types so worker
// threads can build worldspace .tscn scenes with zero refcount contention.

struct WorldspaceExtResource {
	std::string type;
	std::string path;
	std::string id;
};

struct WorldspaceSubResource {
	std::string type;
	std::string id;
	std::vector<std::pair<std::string, std::string>> properties;
	std::string raw_body;
	std::string raw_block;
};

struct WorldspaceLayerSpec {
	std::string key;
	std::string editor_id;
	std::string parent;
};

struct WorldspaceTransform {
	bool has_transform = false;
	double m[12] = { 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0 };
	std::string raw;
};

struct WorldspaceNodeSpec {
	std::string name;
	std::string parent;
	std::string layer;
	std::string type;

	std::string instance_path;
	std::string instance_ext_id;

	std::string mesh_path;
	std::string mesh_type;
	std::string mesh_ext_id;
	std::string mesh_sub_id;

	std::string material_path;
	std::string material_type;
	std::string material_ext_id;

	std::string occluder_sub_id;
	std::string occluder_ext_id;

	std::vector<std::string> groups;
	WorldspaceTransform transform;
	bool has_scale = false;
	double scale[3] = { 1.0, 1.0, 1.0 };

	bool visible = true;
	bool disabled = false;
	bool unique_name = true;

	double visibility_range_end = 0.0;
	double visibility_range_end_margin = 0.0;
	int visibility_range_fade_mode = 1;

	std::vector<std::pair<std::string, std::string>> metadata;
	std::vector<std::pair<std::string, std::string>> properties;
	std::string raw_lines;
	std::string raw_section;
};

struct WorldspaceCellSpec {
	std::string stem;
	std::string root_name = "Cell";
	std::string root_type = "Node3D";
	std::vector<std::pair<std::string, std::string>> root_metadata;
	std::vector<std::pair<std::string, std::string>> root_properties;
	std::string root_raw_lines;

	std::vector<WorldspaceExtResource> ext_resources;
	std::vector<WorldspaceSubResource> sub_resources;
	std::vector<WorldspaceLayerSpec> layers;
	std::vector<WorldspaceNodeSpec> refs;
	std::vector<WorldspaceNodeSpec> nodes;

	bool has_terrain = false;
	WorldspaceNodeSpec terrain;

	std::vector<WorldspaceNodeSpec> pocket_probes;

	bool has_occluder = false;
	WorldspaceNodeSpec occluder;

	std::vector<std::string> extra_sections;

	std::string failure_marker_path;
	std::string failure_marker_text;

	bool valid = true;
	std::string parse_error;
};

std::string escape_tscn_str(const std::string &p_in);
std::string sanitize_worldspace_node_name(const std::string &p_name, const std::string &p_fallback = "Node");

// Thread-safe: pure C++20 text .tscn emission matching CellTscnWriter format.
bool emit_worldspace_cell_tscn(const WorldspaceCellSpec &p_cell, std::string &r_out, std::string &r_error);

} // namespace GardenBaker
