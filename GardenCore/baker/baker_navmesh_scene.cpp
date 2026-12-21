/**************************************************************************/
/*  baker_navmesh_scene.cpp                                               */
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


#include "baker_navmesh_scene.h"

#include "core/math/math_funcs.h"
#include "scene/3d/marker_3d.h"
#include "scene/3d/navigation/navigation_link_3d.h"
#include "scene/3d/navigation/navigation_region_3d.h"
#include "scene/resources/navigation_mesh.h"
#include "scene/resources/packed_scene.h"

#include <cmath>
#include <set>
#include <unordered_map>
#include <vector>

namespace GardenBaker {

namespace {

struct NavSettings {
	StringName root_name;
	StringName cover_root_name;
	StringName version_meta;
	StringName plugins_meta;
	StringName navmesh_meta;
	StringName door_meta;
	StringName link_target_meta;
	StringName cover_meta;
	int64_t version = 0;
	bool has_plugins = false;
	String plugins;
	uint32_t layers_all = 0;
	uint32_t layers_both = 0;
	uint32_t large_forbidden = 0;
	uint32_t flag_preferred = 0;
	uint32_t flag_water = 0;
	float cost_standard = 1.0f;
	float cost_preferred = 1.0f;
	float cost_water = 1.0f;
	float max_climb = 0.0f;
	float max_drop = 0.0f;
	Vector3 shift;
};

struct NavMeshInput {
	String form_key;
	String node_key;
	PackedFloat32Array vertices;
	PackedInt32Array triangles;
	PackedInt32Array door_tris;
	PackedInt32Array door_ids;
	PackedStringArray door_names;
	PackedStringArray door_node_names;
	bool has_class = false;
	PackedInt32Array tri_class;
	bool has_flags = false;
	PackedInt32Array tri_flags;
	PackedInt32Array link_tris;
	PackedFloat32Array link_coords;
	PackedStringArray link_targets;
	PackedInt32Array link_target_tris;
	PackedInt32Array link_target_edges;
	PackedInt32Array cover_tris;
	PackedFloat32Array cover_coords;
	PackedStringArray cover_meta;
};

struct NavStats {
	int regions = 0;
	int door_regions = 0;
	int links = 0;
	int skipped_triangles = 0;
	int skipped_links = 0;
};

enum CostKind {
	COST_STANDARD,
	COST_PREFERRED,
	COST_WATER,
};

enum LinkDirection {
	LINK_BIDIRECTIONAL,
	LINK_DROP,
	LINK_REVERSE_DROP,
	LINK_TOO_HIGH,
};

LinkDirection classify_link(float p_start_y, float p_end_y, float p_max_climb, float p_max_drop) {
	if (!std::isfinite(p_start_y) || !std::isfinite(p_end_y)) {
		return LINK_TOO_HIGH;
	}
	const float drop = p_start_y - p_end_y;
	if (std::fabs(drop) <= p_max_climb) {
		return LINK_BIDIRECTIONAL;
	}
	if (drop > p_max_climb) {
		return drop <= p_max_drop ? LINK_DROP : LINK_TOO_HIGH;
	}
	return -drop <= p_max_drop ? LINK_REVERSE_DROP : LINK_TOO_HIGH;
}

void add_child_named(Node *p_parent, Node *p_child) {
	p_parent->add_child(p_child, true);
}

void own_descendants(Node *p_root, Node *p_node) {
	for (int i = 0; i < p_node->get_child_count(); i++) {
		Node *child = p_node->get_child(i);
		child->set_owner(p_root);
		own_descendants(p_root, child);
	}
}

class MeshBuilder {
	const NavSettings &settings;
	const NavMeshInput &mesh;
	Vector<Vector3> verts;
	std::vector<bool> valid;
	std::vector<int> valid_list;
	NavStats stats;

	bool is_valid(int p_tri) const {
		return p_tri >= 0 && p_tri < int(valid.size()) && valid[p_tri];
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
		if ((flags & settings.flag_preferred) != 0) {
			return COST_PREFERRED;
		}
		return COST_STANDARD;
	}

	NavigationRegion3D *make_region(const String &p_name, const std::vector<int> &p_chosen, const String *p_door, uint32_t p_layers, float p_cost) const {
		std::unordered_map<int, int> remap;
		Vector<Vector3> used;
		Vector<Vector<int>> polygons;
		const int32_t *tri = mesh.triangles.ptr();
		for (int t : p_chosen) {
			Vector<int> polygon;
			polygon.resize(3);
			for (int k = 0; k < 3; k++) {
				const int vertex = tri[t * 3 + k];
				auto found = remap.find(vertex);
				int index;
				if (found == remap.end()) {
					index = used.size();
					remap[vertex] = index;
					used.push_back(verts[vertex]);
				} else {
					index = found->second;
				}
				polygon.write[k] = index;
			}
			polygons.push_back(polygon);
		}
		Ref<NavigationMesh> navigation;
		navigation.instantiate();
		navigation->set_vertices(used);
		for (int i = 0; i < polygons.size(); i++) {
			navigation->add_polygon(polygons[i]);
		}
		NavigationRegion3D *region = memnew(NavigationRegion3D);
		region->set_name(p_name);
		region->set_navigation_mesh(navigation);
		region->set_navigation_layers(p_layers);
		region->set_travel_cost(p_cost);
		region->set_meta(settings.navmesh_meta, mesh.form_key);
		if (p_door != nullptr) {
			region->set_meta(settings.door_meta, *p_door);
		}
		return region;
	}

	float cost_value(CostKind p_kind) const {
		if (p_kind == COST_PREFERRED) {
			return settings.cost_preferred;
		}
		if (p_kind == COST_WATER) {
			return settings.cost_water;
		}
		return settings.cost_standard;
	}

	int emit_cost_regions(Node *p_root, const String &p_base, const std::vector<int> &p_bucket, uint32_t p_layers) {
		if (p_bucket.empty()) {
			return 0;
		}
		std::vector<int> by_kind[3];
		for (int t : p_bucket) {
			by_kind[cost_of(t)].push_back(t);
		}
		const char *suffix[3] = { "", "_Preferred", "_Water" };
		int added = 0;
		for (int kind = 0; kind < 3; kind++) {
			if (by_kind[kind].empty()) {
				continue;
			}
			add_child_named(p_root, make_region(p_base + suffix[kind], by_kind[kind], nullptr, p_layers, cost_value(CostKind(kind))));
			added++;
		}
		return added;
	}

	void add_regions(Node *p_root) {
		std::vector<bool> door_tri(valid.size(), false);
		std::unordered_map<int, size_t> door_slot;
		std::vector<std::pair<int, std::set<int>>> groups;
		for (int i = 0; i < mesh.door_tris.size(); i++) {
			const int tri = mesh.door_tris[i];
			if (!is_valid(tri)) {
				continue;
			}
			const int id = mesh.door_ids[i];
			auto slot = door_slot.find(id);
			if (slot == door_slot.end()) {
				door_slot[id] = groups.size();
				groups.push_back({ id, std::set<int>() });
				groups.back().second.insert(tri);
			} else {
				groups[slot->second].second.insert(tri);
			}
			door_tri[tri] = true;
		}
		std::vector<int> ground;
		std::vector<int> restricted_tris;
		for (int t : valid_list) {
			if (door_tri[t]) {
				continue;
			}
			ground.push_back(t);
			if (restricted(t)) {
				restricted_tris.push_back(t);
			}
		}
		std::vector<int> open;
		if (restricted_tris.empty()) {
			open = ground;
		} else {
			for (int t : ground) {
				if (!restricted(t)) {
					open.push_back(t);
				}
			}
		}
		stats.regions += emit_cost_regions(p_root, "Nav_" + mesh.node_key, open, settings.layers_both);
		stats.regions += emit_cost_regions(p_root, "NavRestricted_" + mesh.node_key, restricted_tris, settings.layers_all);
		for (const auto &group : groups) {
			const std::vector<int> tris(group.second.begin(), group.second.end());
			const String door = mesh.door_names[group.first];
			add_child_named(p_root, make_region("Door_" + mesh.door_node_names[group.first], tris, &door, layers_of(tris), settings.cost_standard));
			stats.door_regions++;
		}
	}

	void add_links(Node *p_root) {
		for (int i = 0; i < mesh.link_tris.size(); i++) {
			const int tri = mesh.link_tris[i];
			if (!is_valid(tri)) {
				continue;
			}
			const float *c = mesh.link_coords.ptr() + i * 6;
			const Vector3 start = Vector3(c[0], c[1], c[2]) - settings.shift;
			const Vector3 end = Vector3(c[3], c[4], c[5]) - settings.shift;
			const LinkDirection direction = classify_link(float(start.y), float(end.y), settings.max_climb, settings.max_drop);
			if (direction == LINK_TOO_HIGH) {
				stats.skipped_links++;
				continue;
			}
			const bool reverse = direction == LINK_REVERSE_DROP;
			NavigationLink3D *link = memnew(NavigationLink3D);
			link->set_name("Link");
			link->set_bidirectional(direction == LINK_BIDIRECTIONAL);
			link->set_start_position(reverse ? end : start);
			link->set_end_position(reverse ? start : end);
			link->set_meta(settings.link_target_meta, mesh.link_targets[i] + ":" + itos(mesh.link_target_tris[i]) + ":" + itos(mesh.link_target_edges[i]));
			link->set_navigation_layers(layers_of({ tri }));
			add_child_named(p_root, link);
			stats.links++;
		}
	}

	void add_covers(Node *p_root) {
		if (mesh.cover_tris.is_empty()) {
			return;
		}
		Node3D *cover_root = Object::cast_to<Node3D>(p_root->get_node_or_null(NodePath(String(settings.cover_root_name))));
		if (cover_root == nullptr) {
			cover_root = memnew(Node3D);
			cover_root->set_name(settings.cover_root_name);
			add_child_named(p_root, cover_root);
		}
		for (int i = 0; i < mesh.cover_tris.size(); i++) {
			if (!is_valid(mesh.cover_tris[i])) {
				continue;
			}
			const float *c = mesh.cover_coords.ptr() + i * 6;
			const Vector3 a = Vector3(c[0], c[1], c[2]) - settings.shift;
			const Vector3 b = Vector3(c[3], c[4], c[5]) - settings.shift;
			Marker3D *marker = memnew(Marker3D);
			marker->set_name("Cover");
			marker->set_position((a + b) * 0.5f);
			marker->set_meta(settings.cover_meta, mesh.cover_meta[i]);
			add_child_named(cover_root, marker);
		}
	}

public:
	MeshBuilder(const NavSettings &p_settings, const NavMeshInput &p_mesh) :
			settings(p_settings), mesh(p_mesh) {}

	NavStats build_into(Node *p_root) {
		const int vertex_count = mesh.vertices.size() / 3;
		verts.resize(vertex_count);
		for (int i = 0; i < vertex_count; i++) {
			verts.write[i] = Vector3(mesh.vertices[i * 3], mesh.vertices[i * 3 + 1], mesh.vertices[i * 3 + 2]) - settings.shift;
		}
		const int tri_count = mesh.triangles.size() / 3;
		valid.assign(tri_count, false);
		for (int t = 0; t < tri_count; t++) {
			const int a = mesh.triangles[t * 3];
			const int b = mesh.triangles[t * 3 + 1];
			const int c = mesh.triangles[t * 3 + 2];
			const bool in_range = a >= 0 && b >= 0 && c >= 0 && a < vertex_count && b < vertex_count && c < vertex_count;
			if (in_range && a != b && b != c && a != c) {
				valid[t] = true;
				valid_list.push_back(t);
			} else {
				stats.skipped_triangles++;
			}
		}
		add_regions(p_root);
		add_links(p_root);
		add_covers(p_root);
		return stats;
	}
};

bool read_settings(const Dictionary &p_spec, NavSettings &r_out, String &r_error) {
	static const char *required[] = {
		"root_name", "cover_root_name", "version_meta", "plugins_meta", "navmesh_meta", "door_meta", "link_target_meta", "cover_meta",
		"version", "layers_all", "layers_both", "flag_preferred", "flag_water", "cost_standard", "cost_preferred", "cost_water",
		"max_climb", "max_drop", "origin_x", "origin_y", "scale", "large_forbidden_class", "meshes"
	};
	for (const char *key : required) {
		if (!p_spec.has(key)) {
			r_error = String("missing key ") + key;
			return false;
		}
	}
	r_out.root_name = String(p_spec["root_name"]);
	r_out.cover_root_name = String(p_spec["cover_root_name"]);
	r_out.version_meta = String(p_spec["version_meta"]);
	r_out.plugins_meta = String(p_spec["plugins_meta"]);
	r_out.navmesh_meta = String(p_spec["navmesh_meta"]);
	r_out.door_meta = String(p_spec["door_meta"]);
	r_out.link_target_meta = String(p_spec["link_target_meta"]);
	r_out.cover_meta = String(p_spec["cover_meta"]);
	r_out.version = int64_t(p_spec["version"]);
	r_out.has_plugins = p_spec.has("plugins");
	if (r_out.has_plugins) {
		r_out.plugins = String(p_spec["plugins"]);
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
	const float origin_x = float(double(p_spec["origin_x"]));
	const float origin_y = float(double(p_spec["origin_y"]));
	const float scale = float(double(p_spec["scale"]));
	r_out.shift = Vector3(origin_x, 0, -origin_y) * scale;
	return true;
}

bool read_mesh(const Dictionary &p_dict, NavMeshInput &r_out, String &r_error) {
	r_out.form_key = p_dict.get("form_key", String());
	r_out.node_key = p_dict.get("node_key", String());
	r_out.vertices = p_dict.get("vertices", PackedFloat32Array());
	r_out.triangles = p_dict.get("triangles", PackedInt32Array());
	r_out.door_tris = p_dict.get("door_tris", PackedInt32Array());
	r_out.door_ids = p_dict.get("door_ids", PackedInt32Array());
	r_out.door_names = p_dict.get("door_names", PackedStringArray());
	r_out.door_node_names = p_dict.get("door_node_names", PackedStringArray());
	r_out.has_class = p_dict.has("triangle_class");
	r_out.tri_class = p_dict.get("triangle_class", PackedInt32Array());
	r_out.has_flags = p_dict.has("triangle_flags");
	r_out.tri_flags = p_dict.get("triangle_flags", PackedInt32Array());
	r_out.link_tris = p_dict.get("link_tris", PackedInt32Array());
	r_out.link_coords = p_dict.get("link_coords", PackedFloat32Array());
	r_out.link_targets = p_dict.get("link_targets", PackedStringArray());
	r_out.link_target_tris = p_dict.get("link_target_tris", PackedInt32Array());
	r_out.link_target_edges = p_dict.get("link_target_edges", PackedInt32Array());
	r_out.cover_tris = p_dict.get("cover_tris", PackedInt32Array());
	r_out.cover_coords = p_dict.get("cover_coords", PackedFloat32Array());
	r_out.cover_meta = p_dict.get("cover_meta", PackedStringArray());

	const int doors = r_out.door_tris.size();
	const int links = r_out.link_tris.size();
	const int covers = r_out.cover_tris.size();
	bool ok = r_out.door_ids.size() == doors && r_out.door_node_names.size() == r_out.door_names.size();
	ok = ok && r_out.link_coords.size() == links * 6 && r_out.link_targets.size() == links;
	ok = ok && r_out.link_target_tris.size() == links && r_out.link_target_edges.size() == links;
	ok = ok && r_out.cover_coords.size() == covers * 6 && r_out.cover_meta.size() == covers;
	for (int i = 0; ok && i < doors; i++) {
		ok = r_out.door_ids[i] >= 0 && r_out.door_ids[i] < r_out.door_names.size();
	}
	if (!ok) {
		r_error = "mesh " + r_out.form_key + " has inconsistent array lengths";
	}
	return ok;
}

} // namespace

Dictionary build_navmesh_scene(const Dictionary &p_spec) {
	Dictionary out;
	out["ok"] = false;
	NavSettings settings;
	String error;
	if (!read_settings(p_spec, settings, error)) {
		out["error"] = error;
		return out;
	}
	const Array meshes = p_spec["meshes"];
	std::vector<NavMeshInput> inputs(meshes.size());
	for (int i = 0; i < meshes.size(); i++) {
		if (!read_mesh(meshes[i], inputs[i], error)) {
			out["error"] = error;
			return out;
		}
	}

	Node3D *root = memnew(Node3D);
	root->set_name(settings.root_name);
	root->set_meta(settings.version_meta, settings.version);
	NavStats total;
	PackedInt32Array skipped_links_by_mesh;
	for (const NavMeshInput &input : inputs) {
		const NavStats stats = MeshBuilder(settings, input).build_into(root);
		total.regions += stats.regions;
		total.door_regions += stats.door_regions;
		total.links += stats.links;
		total.skipped_triangles += stats.skipped_triangles;
		total.skipped_links += stats.skipped_links;
		skipped_links_by_mesh.push_back(stats.skipped_links);
	}
	if (settings.has_plugins) {
		root->set_meta(settings.plugins_meta, settings.plugins);
	}
	own_descendants(root, root);
	Ref<PackedScene> scene;
	scene.instantiate();
	const Error err = scene->pack(root);
	memdelete(root);
	if (err != OK) {
		out["error"] = "pack failed";
		return out;
	}
	out["ok"] = true;
	out["scene"] = scene;
	out["regions"] = total.regions;
	out["door_regions"] = total.door_regions;
	out["links"] = total.links;
	out["skipped_triangles"] = total.skipped_triangles;
	out["skipped_links"] = total.skipped_links;
	out["skipped_links_by_mesh"] = skipped_links_by_mesh;
	return out;
}

} // namespace GardenBaker
