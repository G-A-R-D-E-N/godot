/**************************************************************************/
/*  garden_baker_navmesh_tscn.cpp                                         */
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

#include "garden_baker_scene_tscn_emit.h"

#include "garden_baker_world_extras_parse.h"

#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace GardenBakerWorldExtras {

namespace {

enum CostKind {
	COST_STANDARD = 0,
	COST_PREFERRED = 1,
	COST_WATER = 2,
};

enum LinkDirection {
	LINK_BIDIRECTIONAL,
	LINK_DROP,
	LINK_REVERSE_DROP,
	LINK_TOO_HIGH,
};

struct NavSettings {
	std::string root_name, cover_root_name, version_meta, plugins_meta, navmesh_meta, door_meta, link_target_meta, cover_meta, plugins;
	int64_t version = 0;
	bool has_plugins = false;
	uint32_t layers_all = 0, layers_both = 0, large_forbidden = 0, flag_preferred = 0, flag_water = 0;
	float cost_standard = 1.0f, cost_preferred = 1.0f, cost_water = 1.0f;
	float max_climb = 0.0f, max_drop = 0.0f, shift_x = 0.0f, shift_y = 0.0f, shift_z = 0.0f;
};

struct NavMeshInput {
	std::string form_key, node_key;
	PackedFloat32Array vertices, link_coords, cover_coords;
	PackedInt32Array triangles, door_tris, door_ids, tri_class, tri_flags, link_tris, link_target_tris, link_target_edges, cover_tris;
	PackedStringArray door_names, door_node_names, link_targets, cover_meta;
	bool has_class = false, has_flags = false;
};

struct NavStats {
	int regions = 0;
	int door_regions = 0;
	int links = 0;
	int skipped_triangles = 0;
	int skipped_links = 0;
};

struct TscnBuffers {
	std::string sub_resources;
	std::string nodes;
	int next_sub_id = 1;
	bool cover_root_emitted = false;
};

std::string fmt_f(double p_v) {
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << std::setprecision(9) << (p_v == 0.0 ? 0.0 : p_v);
	return oss.str();
}

std::string esc_str(const std::string &p_s) {
	std::string out;
	out.reserve(p_s.size() + 2);
	for (char c : p_s) {
		if (c == '\\' || c == '"') {
			out.push_back('\\');
		}
		out.push_back(c);
	}
	return out;
}

std::string fmt_v3(float p_x, float p_y, float p_z) {
	return "Vector3(" + fmt_f(p_x) + ", " + fmt_f(p_y) + ", " + fmt_f(p_z) + ")";
}

LinkDirection classify_link(float p_sy, float p_ey, const NavSettings &p_set) {
	if (!std::isfinite(p_sy) || !std::isfinite(p_ey)) {
		return LINK_TOO_HIGH;
	}
	const float drop = p_sy - p_ey;
	if (std::fabs(drop) <= p_set.max_climb) {
		return LINK_BIDIRECTIONAL;
	}
	if (drop > p_set.max_climb) {
		return (drop <= p_set.max_drop) ? LINK_DROP : LINK_TOO_HIGH;
	}
	return (-drop <= p_set.max_drop) ? LINK_REVERSE_DROP : LINK_TOO_HIGH;
}

bool read_settings(const Dictionary &p_spec, NavSettings &r_out, std::string &r_err) {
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

bool read_mesh(const Dictionary &p_d, NavMeshInput &r_out, std::string &r_err) {
	r_out.form_key = String(p_d.get("form_key", "")).std_string();
	r_out.node_key = String(p_d.get("node_key", "")).std_string();
	r_out.has_class = p_d.has("triangle_class");
	r_out.has_flags = p_d.has("triangle_flags");
	const bool ok = read_f32_field(p_d, "vertices", r_out.vertices, r_err) &&
			read_i32_field(p_d, "triangles", r_out.triangles, r_err) &&
			read_i32_field(p_d, "door_tris", r_out.door_tris, r_err) &&
			read_i32_field(p_d, "door_ids", r_out.door_ids, r_err) &&
			read_string_array_field(p_d, "door_names", r_out.door_names, r_err) &&
			read_string_array_field(p_d, "door_node_names", r_out.door_node_names, r_err) &&
			read_i32_field(p_d, "triangle_class", r_out.tri_class, r_err) &&
			read_i32_field(p_d, "triangle_flags", r_out.tri_flags, r_err) &&
			read_i32_field(p_d, "link_tris", r_out.link_tris, r_err) &&
			read_f32_field(p_d, "link_coords", r_out.link_coords, r_err) &&
			read_string_array_field(p_d, "link_targets", r_out.link_targets, r_err) &&
			read_i32_field(p_d, "link_target_tris", r_out.link_target_tris, r_err) &&
			read_i32_field(p_d, "link_target_edges", r_out.link_target_edges, r_err) &&
			read_i32_field(p_d, "cover_tris", r_out.cover_tris, r_err) &&
			read_f32_field(p_d, "cover_coords", r_out.cover_coords, r_err) &&
			read_string_array_field(p_d, "cover_meta", r_out.cover_meta, r_err);
	if (!ok) {
		return false;
	}
	const int64_t doors = r_out.door_tris.size();
	const int64_t links = r_out.link_tris.size();
	const int64_t covers = r_out.cover_tris.size();
	bool valid = r_out.door_ids.size() == doors && r_out.door_node_names.size() == r_out.door_names.size() &&
			r_out.link_coords.size() == links * 6 && r_out.link_targets.size() == links &&
			r_out.link_target_tris.size() == links && r_out.link_target_edges.size() == links &&
			r_out.cover_coords.size() == covers * 6 && r_out.cover_meta.size() == covers;
	for (int64_t i = 0; valid && i < doors; i++) {
		valid = r_out.door_ids[i] >= 0 && r_out.door_ids[i] < r_out.door_names.size();
	}
	if (!valid) {
		r_err = "mesh " + r_out.form_key + " has inconsistent array lengths";
	}
	return valid;
}

struct RegionEmitSpec {
	std::string name;
	std::string door;
	uint32_t layers = 0;
	float cost = 1.0f;
};

struct MeshEmitCtx {
	const NavSettings &settings;
	const NavMeshInput &mesh;
	std::vector<float> verts;
	std::vector<bool> valid;
	std::vector<int> valid_list;
	TscnBuffers &buf;
	NavStats stats;

	bool is_valid(int p_tri) const {
		return p_tri >= 0 && p_tri < static_cast<int>(valid.size()) && valid[static_cast<size_t>(p_tri)];
	}

	bool restricted(int p_tri) const {
		return settings.large_forbidden != 0 && mesh.has_class && p_tri < mesh.tri_class.size() &&
				(uint32_t(mesh.tri_class[p_tri]) & settings.large_forbidden) != 0;
	}

	uint32_t layers_of(const std::vector<int> &p_tris) const {
		for (int t : p_tris) {
			if (restricted(t)) {
				return settings.layers_all;
			}
		}
		return settings.layers_both;
	}

	CostKind cost_of(int p_tri) const {
		if (!mesh.has_flags || p_tri >= mesh.tri_flags.size()) {
			return COST_STANDARD;
		}
		const uint32_t flags = uint32_t(mesh.tri_flags[p_tri]);
		if ((flags & settings.flag_water) != 0) {
			return COST_WATER;
		}
		return (flags & settings.flag_preferred) != 0 ? COST_PREFERRED : COST_STANDARD;
	}

	void emit_region(const RegionEmitSpec &p_rs, const std::vector<int> &p_chosen) {
		const std::string sub_id = "NavigationMesh_" + std::to_string(buf.next_sub_id++);
		std::unordered_map<int, int> remap;
		std::vector<int> used;
		std::string polys;
		for (int t : p_chosen) {
			int idx[3];
			for (int k = 0; k < 3; k++) {
				const int v = mesh.triangles[static_cast<int64_t>(t) * 3 + k];
				auto it = remap.find(v);
				if (it == remap.end()) {
					idx[k] = static_cast<int>(used.size());
					remap[v] = idx[k];
					used.push_back(v);
				} else {
					idx[k] = it->second;
				}
			}
			if (!polys.empty()) {
				polys.append(", ");
			}
			polys.append("PackedInt32Array(" + std::to_string(idx[0]) + ", " + std::to_string(idx[1]) + ", " + std::to_string(idx[2]) + ")");
		}
		std::string vstr;
		for (size_t i = 0; i < used.size(); i++) {
			const size_t o = static_cast<size_t>(used[i]) * 3;
			if (i > 0) {
				vstr.append(", ");
			}
			vstr.append(fmt_f(verts[o]) + ", " + fmt_f(verts[o + 1]) + ", " + fmt_f(verts[o + 2]));
		}
		buf.sub_resources.append("\n[sub_resource type=\"NavigationMesh\" id=\"" + sub_id + "\"]\n");
		buf.sub_resources.append("vertices = PackedVector3Array(" + vstr + ")\n");
		buf.sub_resources.append("polygons = [" + polys + "]\n");
		buf.nodes.append("\n[node name=\"" + esc_str(p_rs.name) + "\" type=\"NavigationRegion3D\" parent=\".\"]\n");
		buf.nodes.append("navigation_mesh = SubResource(\"" + sub_id + "\")\n");
		buf.nodes.append("navigation_layers = " + std::to_string(p_rs.layers) + "\n");
		buf.nodes.append("travel_cost = " + fmt_f(p_rs.cost) + "\n");
		buf.nodes.append("metadata/" + esc_str(settings.navmesh_meta) + " = \"" + esc_str(mesh.form_key) + "\"\n");
		if (!p_rs.door.empty()) {
			buf.nodes.append("metadata/" + esc_str(settings.door_meta) + " = \"" + esc_str(p_rs.door) + "\"\n");
		}
	}

	int emit_cost_buckets(const std::string &p_base, const std::vector<int> &p_tris, uint32_t p_layers) {
		std::vector<int> buckets[3];
		for (int t : p_tris) {
			buckets[cost_of(t)].push_back(t);
		}
		static constexpr const char *kSfx[3] = { "", "_Preferred", "_Water" };
		const float costs[3] = { settings.cost_standard, settings.cost_preferred, settings.cost_water };
		int added = 0;
		for (int k = 0; k < 3; k++) {
			if (!buckets[k].empty()) {
				emit_region({ p_base + kSfx[k], "", p_layers, costs[k] }, buckets[k]);
				added++;
			}
		}
		return added;
	}

	void emit_regions() {
		std::vector<bool> door_tri(valid.size(), false);
		std::map<int, std::set<int>> door_groups;
		for (int64_t i = 0; i < mesh.door_tris.size(); i++) {
			const int tri = mesh.door_tris[i];
			if (!is_valid(tri)) {
				continue;
			}
			door_groups[mesh.door_ids[i]].insert(tri);
			door_tri[static_cast<size_t>(tri)] = true;
		}
		std::vector<int> open;
		std::vector<int> restricted_tris;
		for (int t : valid_list) {
			if (door_tri[static_cast<size_t>(t)]) {
				continue;
			}
			if (restricted(t)) {
				restricted_tris.push_back(t);
			} else {
				open.push_back(t);
			}
		}
		stats.regions += emit_cost_buckets("Nav_" + mesh.node_key, open, settings.layers_both);
		stats.regions += emit_cost_buckets("NavRestricted_" + mesh.node_key, restricted_tris, settings.layers_all);
		for (const auto &kv : door_groups) {
			const std::vector<int> tris(kv.second.begin(), kv.second.end());
			const std::string name = "Door_" + mesh.door_node_names[kv.first].std_string();
			emit_region({ name, mesh.door_names[kv.first].std_string(), layers_of(tris), settings.cost_standard }, tris);
			stats.door_regions++;
		}
	}

	void emit_links() {
		for (int64_t i = 0; i < mesh.link_tris.size(); i++) {
			if (!is_valid(mesh.link_tris[i])) {
				continue;
			}
			const float *c = mesh.link_coords.ptr() + i * 6;
			const float s[3] = { c[0] - settings.shift_x, c[1] - settings.shift_y, c[2] - settings.shift_z };
			const float e[3] = { c[3] - settings.shift_x, c[4] - settings.shift_y, c[5] - settings.shift_z };
			const LinkDirection dir = classify_link(s[1], e[1], settings);
			if (dir == LINK_TOO_HIGH) {
				stats.skipped_links++;
				continue;
			}
			const bool rev = (dir == LINK_REVERSE_DROP);
			const std::string meta = mesh.link_targets[i].std_string() + ":" +
					std::to_string(mesh.link_target_tris[i]) + ":" + std::to_string(mesh.link_target_edges[i]);
			buf.nodes.append("\n[node name=\"Link\" type=\"NavigationLink3D\" parent=\".\"]\n");
			buf.nodes.append("bidirectional = " + std::string(dir == LINK_BIDIRECTIONAL ? "true" : "false") + "\n");
			buf.nodes.append("start_position = " + fmt_v3(rev ? e[0] : s[0], rev ? e[1] : s[1], rev ? e[2] : s[2]) + "\n");
			buf.nodes.append("end_position = " + fmt_v3(rev ? s[0] : e[0], rev ? s[1] : e[1], rev ? s[2] : e[2]) + "\n");
			buf.nodes.append("navigation_layers = " + std::to_string(layers_of({ mesh.link_tris[i] })) + "\n");
			buf.nodes.append("metadata/" + esc_str(settings.link_target_meta) + " = \"" + esc_str(meta) + "\"\n");
			stats.links++;
		}
	}

	void emit_covers() {
		if (mesh.cover_tris.is_empty()) {
			return;
		}
		if (!buf.cover_root_emitted) {
			buf.nodes.append("\n[node name=\"" + esc_str(settings.cover_root_name) + "\" type=\"Node3D\" parent=\".\"]\n");
			buf.cover_root_emitted = true;
		}
		for (int64_t i = 0; i < mesh.cover_tris.size(); i++) {
			if (!is_valid(mesh.cover_tris[i])) {
				continue;
			}
			const float *c = mesh.cover_coords.ptr() + i * 6;
			const float mx = (c[0] + c[3]) * 0.5f - settings.shift_x;
			const float my = (c[1] + c[4]) * 0.5f - settings.shift_y;
			const float mz = (c[2] + c[5]) * 0.5f - settings.shift_z;
			buf.nodes.append("\n[node name=\"Cover\" type=\"Marker3D\" parent=\"" + esc_str(settings.cover_root_name) + "\"]\n");
			buf.nodes.append("position = " + fmt_v3(mx, my, mz) + "\n");
			buf.nodes.append("metadata/" + esc_str(settings.cover_meta) + " = \"" + esc_str(mesh.cover_meta[i].std_string()) + "\"\n");
		}
	}

	void run() {
		const int64_t vcount = mesh.vertices.size() / 3;
		verts.resize(static_cast<size_t>(vcount) * 3);
		for (int64_t i = 0; i < vcount; i++) {
			verts[static_cast<size_t>(i) * 3] = mesh.vertices[i * 3] - settings.shift_x;
			verts[static_cast<size_t>(i) * 3 + 1] = mesh.vertices[i * 3 + 1] - settings.shift_y;
			verts[static_cast<size_t>(i) * 3 + 2] = mesh.vertices[i * 3 + 2] - settings.shift_z;
		}
		const int64_t tcount = mesh.triangles.size() / 3;
		valid.assign(static_cast<size_t>(tcount), false);
		for (int64_t t = 0; t < tcount; t++) {
			const int a = mesh.triangles[t * 3];
			const int b = mesh.triangles[t * 3 + 1];
			const int c = mesh.triangles[t * 3 + 2];
			const bool ok = a >= 0 && b >= 0 && c >= 0 && a < vcount && b < vcount && c < vcount && a != b && b != c && a != c;
			if (ok) {
				valid[static_cast<size_t>(t)] = true;
				valid_list.push_back(static_cast<int>(t));
			} else {
				stats.skipped_triangles++;
			}
		}
		emit_regions();
		emit_links();
		emit_covers();
	}
};

} // namespace

Dictionary dispatch_navmesh_tscn(const Dictionary &p_root) {
	const Dictionary spec = (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) ? Dictionary(p_root["spec"]) : p_root;
	NavSettings settings;
	std::string err;
	if (!read_settings(spec, settings, err)) {
		return make_extras_error(err);
	}
	if (spec["meshes"].get_type() != Variant::ARRAY) {
		return make_extras_error("meshes must be an array");
	}
	const Array meshes = spec["meshes"];
	std::vector<NavMeshInput> inputs(static_cast<size_t>(meshes.size()));
	for (int64_t i = 0; i < meshes.size(); i++) {
		if (meshes[i].get_type() != Variant::DICTIONARY || !read_mesh(Dictionary(meshes[i]), inputs[static_cast<size_t>(i)], err)) {
			return make_extras_error(err.empty() ? "mesh entry must be an object" : err);
		}
	}
	TscnBuffers buf;
	NavStats total;
	PackedInt32Array skipped_links_by_mesh;
	for (const NavMeshInput &input : inputs) {
		MeshEmitCtx ctx{ settings, input, {}, {}, {}, buf, {} };
		ctx.run();
		total.regions += ctx.stats.regions;
		total.door_regions += ctx.stats.door_regions;
		total.links += ctx.stats.links;
		total.skipped_triangles += ctx.stats.skipped_triangles;
		total.skipped_links += ctx.stats.skipped_links;
		skipped_links_by_mesh.push_back(ctx.stats.skipped_links);
	}
	std::string tscn = "[gd_scene format=3]\n";
	tscn.append(buf.sub_resources);
	tscn.append("\n[node name=\"" + esc_str(settings.root_name) + "\" type=\"Node3D\"]\n");
	tscn.append("metadata/" + esc_str(settings.version_meta) + " = " + std::to_string(settings.version) + "\n");
	if (settings.has_plugins) {
		tscn.append("metadata/" + esc_str(settings.plugins_meta) + " = \"" + esc_str(settings.plugins) + "\"\n");
	}
	tscn.append(buf.nodes);
	Dictionary out;
	out["ok"] = true;
	out["tscn"] = String::utf8(tscn.c_str(), static_cast<int>(tscn.size()));
	out["regions"] = total.regions;
	out["door_regions"] = total.door_regions;
	out["links"] = total.links;
	out["skipped_triangles"] = total.skipped_triangles;
	out["skipped_links"] = total.skipped_links;
	out["skipped_links_by_mesh"] = skipped_links_by_mesh;
	return out;
}

} // namespace GardenBakerWorldExtras
