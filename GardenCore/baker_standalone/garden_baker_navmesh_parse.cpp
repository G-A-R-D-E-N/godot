/**************************************************************************/
/*  garden_baker_navmesh_parse.cpp                                        */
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

#include "garden_baker_navmesh_internal.h"

#include "garden_baker_world_extras_parse.h"

namespace GardenBakerWorldExtras {

namespace {

bool read_mesh_geom(const Dictionary &p_d, NavMeshInput &r_out, std::string &r_err) {
	r_out.has_class = p_d.has("triangle_class");
	r_out.has_flags = p_d.has("triangle_flags");
	return read_f32_field(p_d, "vertices", r_out.vertices, r_err) &&
			read_i32_field(p_d, "triangles", r_out.triangles, r_err) &&
			read_i32_field(p_d, "triangle_class", r_out.tri_class, r_err) &&
			read_i32_field(p_d, "triangle_flags", r_out.tri_flags, r_err);
}

bool read_mesh_doors(const Dictionary &p_d, NavMeshInput &r_out, std::string &r_err) {
	return read_i32_field(p_d, "door_tris", r_out.door_tris, r_err) &&
			read_i32_field(p_d, "door_ids", r_out.door_ids, r_err) &&
			read_string_array_field(p_d, "door_names", r_out.door_names, r_err) &&
			read_string_array_field(p_d, "door_node_names", r_out.door_node_names, r_err);
}

bool read_mesh_links(const Dictionary &p_d, NavMeshInput &r_out, std::string &r_err) {
	return read_i32_field(p_d, "link_tris", r_out.link_tris, r_err) &&
			read_f32_field(p_d, "link_coords", r_out.link_coords, r_err) &&
			read_string_array_field(p_d, "link_targets", r_out.link_targets, r_err) &&
			read_i32_field(p_d, "link_target_tris", r_out.link_target_tris, r_err) &&
			read_i32_field(p_d, "link_target_edges", r_out.link_target_edges, r_err);
}

bool read_mesh_covers(const Dictionary &p_d, NavMeshInput &r_out, std::string &r_err) {
	return read_i32_field(p_d, "cover_tris", r_out.cover_tris, r_err) &&
			read_f32_field(p_d, "cover_coords", r_out.cover_coords, r_err) &&
			read_string_array_field(p_d, "cover_meta", r_out.cover_meta, r_err);
}

bool validate_door_ids(const NavMeshInput &p_m) {
	for (int64_t i = 0; i < p_m.door_tris.size(); i++) {
		if (p_m.door_ids[i] < 0 || p_m.door_ids[i] >= p_m.door_names.size()) {
			return false;
		}
	}
	return true;
}

bool validate_mesh_lengths(const NavMeshInput &p_m, std::string &r_err) {
	const int64_t doors = p_m.door_tris.size();
	const int64_t links = p_m.link_tris.size();
	const int64_t covers = p_m.cover_tris.size();
	const bool doors_ok = p_m.door_ids.size() == doors && p_m.door_node_names.size() == p_m.door_names.size() && validate_door_ids(p_m);
	const bool links_ok = p_m.link_coords.size() == links * 6 && p_m.link_targets.size() == links &&
			p_m.link_target_tris.size() == links && p_m.link_target_edges.size() == links;
	const bool covers_ok = p_m.cover_coords.size() == covers * 6 && p_m.cover_meta.size() == covers;
	if (!doors_ok || !links_ok || !covers_ok) {
		r_err = "mesh " + p_m.form_key + " has inconsistent array lengths";
		return false;
	}
	return true;
}

} // namespace

bool read_navmesh_settings(const Dictionary &p_spec, NavSettings &r_out, std::string &r_err) {
	static constexpr const char *kRequired[] = {
		"root_name", "cover_root_name", "version_meta", "plugins_meta", "navmesh_meta",
		"door_meta", "link_target_meta", "cover_meta", "version", "layers_all", "layers_both",
		"flag_preferred", "flag_water", "cost_standard", "cost_preferred", "cost_water",
		"max_climb", "max_drop", "origin_x", "origin_y", "scale", "large_forbidden_class", "meshes",
	};
	for (const char *key : kRequired) {
		if (!p_spec.has(key)) {
			r_err = std::string("missing key ") + key;
			return false;
		}
	}
	r_out.root_name = String(p_spec["root_name"]).std_string();
	r_out.cover_root_name = String(p_spec["cover_root_name"]).std_string();
	r_out.version_meta = String(p_spec["version_meta"]).std_string();
	r_out.plugins_meta = String(p_spec["plugins_meta"]).std_string();
	r_out.navmesh_meta = String(p_spec["navmesh_meta"]).std_string();
	r_out.door_meta = String(p_spec["door_meta"]).std_string();
	r_out.link_target_meta = String(p_spec["link_target_meta"]).std_string();
	r_out.cover_meta = String(p_spec["cover_meta"]).std_string();
	r_out.version = int64_t(p_spec["version"]);
	r_out.has_plugins = p_spec.has("plugins");
	if (r_out.has_plugins) {
		r_out.plugins = String(p_spec["plugins"]).std_string();
	}
	r_out.layers_all = uint32_t(int64_t(p_spec["layers_all"]));
	r_out.layers_both = uint32_t(int64_t(p_spec["layers_both"]));
	r_out.large_forbidden = uint32_t(int64_t(p_spec["large_forbidden_class"]));
	r_out.flag_preferred = uint32_t(int64_t(p_spec["flag_preferred"]));
	r_out.flag_water = uint32_t(int64_t(p_spec["flag_water"]));
	r_out.cost_standard = float(double(p_spec["cost_standard"]));
	r_out.cost_preferred = float(double(p_spec["cost_preferred"]));
	r_out.cost_water = float(double(p_spec["cost_water"]));
	r_out.max_climb = float(double(p_spec["max_climb"]));
	r_out.max_drop = float(double(p_spec["max_drop"]));
	const float scale = float(double(p_spec["scale"]));
	r_out.shift_x = float(double(p_spec["origin_x"])) * scale;
	r_out.shift_z = -float(double(p_spec["origin_y"])) * scale;
	return true;
}

bool read_navmesh_input(const Dictionary &p_d, NavMeshInput &r_out, std::string &r_err) {
	r_out.form_key = String(p_d.get("form_key", "")).std_string();
	r_out.node_key = String(p_d.get("node_key", "")).std_string();
	if (!read_mesh_geom(p_d, r_out, r_err) || !read_mesh_doors(p_d, r_out, r_err)) {
		return false;
	}
	if (!read_mesh_links(p_d, r_out, r_err) || !read_mesh_covers(p_d, r_out, r_err)) {
		return false;
	}
	return validate_mesh_lengths(r_out, r_err);
}

} // namespace GardenBakerWorldExtras
