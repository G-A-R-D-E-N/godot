/**************************************************************************/
/*  garden_baker_static_nodes_tscn.cpp                                    */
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

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace GardenBakerWorldExtras {

namespace {

struct StaticSettings {
	std::string meshes_dir;
	std::string root_name = "Statics";
	float fo4_to_godot = 0.0142875f;
	float origin_x = 0.0f;
	float origin_y = 0.0f;
	bool fade_enabled = false;
	double fade_projection_scale = 0.0;
	double fade_pixels = 1.0;
	double fade_min_end = 0.0;
	double fade_max_end = 0.0;
	double fade_margin_fraction = 0.0;
};

struct StaticFade {
	bool enabled = false;
	double range_end = 0.0;
	double margin = 0.0;
};

std::string to_lower_ascii(std::string p_s) {
	for (char &c : p_s) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return p_s;
}

std::string norm_model(std::string p_path) {
	for (char &c : p_path) {
		if (c == '\\') {
			c = '/';
		}
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	size_t start = 0;
	while (start < p_path.size() && p_path[start] == '/') {
		start++;
	}
	return p_path.substr(start);
}

std::string sanitize_name(std::string p_name) {
	static constexpr const char *kBad = "./:\"%@\\";
	for (char &c : p_name) {
		if (std::strchr(kBad, c) != nullptr) {
			c = '_';
		}
	}
	return p_name;
}

std::string unique_name(std::set<std::string> &r_used, const std::string &p_wanted) {
	const std::string base = sanitize_name(p_wanted.empty() ? "Ref" : p_wanted);
	if (r_used.insert(to_lower_ascii(base)).second) {
		return base;
	}
	for (int suffix = 2;; suffix++) {
		const std::string cand = base + "_" + std::to_string(suffix);
		if (r_used.insert(to_lower_ascii(cand)).second) {
			return cand;
		}
	}
}

bool is_auto_id(const std::string &p_id) {
	if (p_id.size() < 5) {
		return false;
	}
	const std::string head = to_lower_ascii(p_id.substr(0, 4));
	if (head != "copy") {
		return false;
	}
	for (size_t i = 4; i < p_id.size(); i++) {
		if (p_id[i] < '0' || p_id[i] > '9') {
			return false;
		}
	}
	return true;
}

std::string baked_scene_path(const std::string &p_model, const std::string &p_dir) {
	const size_t sep = p_model.find_last_of("\\/");
	const size_t dot = p_model.rfind('.');
	const std::string rel = (dot != std::string::npos && (sep == std::string::npos || dot > sep)) ? p_model.substr(0, dot) : p_model;
	return p_dir + "/meshes/" + norm_model(rel) + ".scn";
}

const char *classify_ref(const Dictionary &p_ref) {
	if (String(p_ref.get("record_type", "")).std_string() != "PlacedObject") {
		return "not_object";
	}
	if (!bool(p_ref.get("has_base", true))) {
		return "no_base";
	}
	const std::string sig = String(p_ref.get("signature", "")).std_string();
	if (sig != "STAT" && sig != "MSTT") {
		return "not_static";
	}
	const std::string model = String(p_ref.get("model_path", "")).strip_edges().std_string();
	if (model.empty()) {
		return "no_model";
	}
	if (bool(p_ref.get("editor_marker", false))) {
		return "editor_marker";
	}
	if (bool(p_ref.get("has_decal", false))) {
		return "decal";
	}
	if (int64_t(p_ref.get("scol_part_count", 0)) > 0) {
		return "collection";
	}
	std::string nm = norm_model(model);
	if (nm.rfind("effects/", 0) == 0) {
		return "effect_model";
	}
	if (nm.rfind("meshes/", 0) == 0) {
		nm = nm.substr(7);
	}
	if (nm.rfind("lod/", 0) == 0) {
		return "lod_model";
	}
	if (bool(p_ref.get("initially_disabled", false))) {
		return "initially_disabled";
	}
	return "plain";
}

void mul3(const double *p_a, const double *p_b, double *r_out) {
	double prod[9];
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			prod[i * 3 + j] = p_a[i * 3] * p_b[j] + p_a[i * 3 + 1] * p_b[3 + j] + p_a[i * 3 + 2] * p_b[6 + j];
		}
	}
	std::memcpy(r_out, prod, sizeof(prod));
}

std::string fmt_d(double p_v) {
	std::ostringstream oss;
	oss.imbue(std::locale::classic());
	oss << std::setprecision(9) << (p_v == 0.0 ? 0.0 : p_v);
	return oss.str();
}

std::string esc(const std::string &p_s) {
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

bool read_triple_arr(const Dictionary &p_d, const char *p_key, float (&r_out)[3]) {
	r_out[0] = r_out[1] = r_out[2] = 0.0f;
	if (!p_d.has(p_key) || p_d[p_key].get_type() != Variant::ARRAY) {
		return true;
	}
	const Array a = p_d[p_key];
	if (a.size() != 3) {
		return false;
	}
	r_out[0] = float(double(a[0]));
	r_out[1] = float(double(a[1]));
	r_out[2] = float(double(a[2]));
	return true;
}

StaticFade compute_fade(float p_radius, float p_scale, const StaticSettings &p_set) {
	StaticFade out;
	if (!p_set.fade_enabled || !(p_radius > 0.0f)) {
		return out;
	}
	const double sc = (std::isfinite(p_scale) && p_scale > 0.0f) ? double(p_scale) : 1.0;
	const double rm = double(p_radius) * sc * double(p_set.fo4_to_godot);
	const double raw = rm * p_set.fade_projection_scale / std::max(p_set.fade_pixels, 1e-3);
	const double end = std::clamp(raw, p_set.fade_min_end, std::max(p_set.fade_min_end, p_set.fade_max_end));
	const double margin = end * p_set.fade_margin_fraction;
	out.enabled = true;
	out.range_end = std::floor((end - margin) * 1000.0 + 0.5) / 1000.0;
	out.margin = std::floor(margin * 1000.0 + 0.5) / 1000.0;
	return out;
}

std::string format_transform(const float p_pos[3], const float p_rot[3], float p_scale, const StaticSettings &p_set) {
	const double cx = std::cos(-double(p_rot[0])), sx = std::sin(-double(p_rot[0]));
	const double cy = std::cos(-double(p_rot[1])), sy = std::sin(-double(p_rot[1]));
	const double cz = std::cos(-double(p_rot[2])), sz = std::sin(-double(p_rot[2]));
	const double rx[9] = { 1, 0, 0, 0, cx, -sx, 0, sx, cx };
	const double ry[9] = { cy, 0, sy, 0, 1, 0, -sy, 0, cy };
	const double rz[9] = { cz, -sz, 0, sz, cz, 0, 0, 0, 1 };
	const double sw[9] = { 1, 0, 0, 0, 0, 1, 0, -1, 0 };
	const double swt[9] = { 1, 0, 0, 0, 0, -1, 0, 1, 0 };
	double fo4[9], tmp[9], gd[9];
	mul3(rx, ry, tmp);
	mul3(tmp, rz, fo4);
	mul3(sw, fo4, tmp);
	mul3(tmp, swt, gd);
	const double sc = (std::isfinite(p_scale) && p_scale > 0.0f) ? double(p_scale) : 1.0;
	const double ox = (p_pos[0] - p_set.origin_x) * p_set.fo4_to_godot;
	const double oy = p_pos[2] * p_set.fo4_to_godot;
	const double oz = -(p_pos[1] - p_set.origin_y) * p_set.fo4_to_godot;
	std::string s = "Transform3D(";
	for (int i = 0; i < 9; i++) {
		s.append(fmt_d(gd[i] * sc) + ", ");
	}
	return s + fmt_d(ox) + ", " + fmt_d(oy) + ", " + fmt_d(oz) + ")";
}

void emit_node_meta(std::string &r_out, const char *p_key, const std::string &p_val) {
	if (!p_val.empty()) {
		r_out.append("metadata/" + std::string(p_key) + " = \"" + esc(p_val) + "\"\n");
	}
}

struct EmitState {
	const StaticSettings &settings;
	std::map<std::string, std::string> ext_ids;
	std::string ext_block;
	std::string nodes_block;
	std::set<std::string> used_names;
	std::map<std::string, int64_t> skip_counts;
	int64_t placed = 0;

	const std::string &register_ext(const std::string &p_path) {
		auto it = ext_ids.find(p_path);
		if (it != ext_ids.end()) {
			return it->second;
		}
		const std::string id = "Static_" + std::to_string(ext_ids.size() + 1);
		ext_block.append("[ext_resource type=\"PackedScene\" path=\"" + esc(p_path) + "\" id=\"" + id + "\"]\n");
		return ext_ids.emplace(p_path, id).first->second;
	}

	bool emit_one(const Dictionary &p_ref) {
		const char *kind = classify_ref(p_ref);
		if (std::strcmp(kind, "plain") != 0) {
			skip_counts[kind]++;
			return true;
		}
		float pos[3];
		float rot[3];
		if (!read_triple_arr(p_ref, "position", pos) || !read_triple_arr(p_ref, "rotation", rot)) {
			return false;
		}
		const std::string ref_id = String(p_ref.get("editor_id", "")).std_string();
		const std::string base_id = String(p_ref.get("base_editor_id", "")).std_string();
		const std::string wanted = (!ref_id.empty() && !is_auto_id(ref_id)) ? ref_id : (!base_id.empty() ? base_id : (ref_id.empty() ? "Ref" : ref_id));
		const std::string name = unique_name(used_names, wanted);
		const std::string model = String(p_ref.get("model_path", "")).std_string();
		const std::string ext_id = register_ext(baked_scene_path(model, settings.meshes_dir));
		const float scale = float(double(p_ref.get("scale", 1.0)));
		const std::string base_type = String(p_ref.get("base_type", "")).std_string();
		nodes_block.append("\n[node name=\"" + esc(name) + "\" parent=\".\" instance=ExtResource(\"" + ext_id + "\")");
		if (base_type == "MovableStatic") {
			nodes_block.append(" groups=[\"movable\"]");
		}
		nodes_block.append("]\ntransform = " + format_transform(pos, rot, scale, settings) + "\n");
		const StaticFade fade = compute_fade(float(double(p_ref.get("fade_radius_fo4", 0.0))), scale, settings);
		if (fade.enabled) {
			nodes_block.append("visibility_range_end = " + fmt_d(fade.range_end) + "\n");
			nodes_block.append("visibility_range_end_margin = " + fmt_d(fade.margin) + "\n");
			nodes_block.append("visibility_range_fade_mode = 1\n");
		}
		emit_node_meta(nodes_block, "fo4_form_key", String(p_ref.get("form_key", "")).std_string());
		emit_node_meta(nodes_block, "fo4_base_form_key", String(p_ref.get("base_form_key", "")).std_string());
		emit_node_meta(nodes_block, "fo4_base_editor_id", base_id);
		emit_node_meta(nodes_block, "fo4_base_type", base_type);
		placed++;
		return true;
	}
};

} // namespace

Dictionary dispatch_exterior_static_tscn(const Dictionary &p_root) {
	const Dictionary spec = (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) ? Dictionary(p_root["spec"]) : p_root;
	if (!spec.has("refs") || spec["refs"].get_type() != Variant::ARRAY) {
		return make_extras_error("exterior_static_tscn requires 'refs' array");
	}
	StaticSettings s;
	s.meshes_dir = String(spec.get("meshes_dir", "res://baked")).std_string();
	s.root_name = String(spec.get("root_name", "Statics")).std_string();
	s.fo4_to_godot = float(double(spec.get("fo4_to_godot", 0.0142875)));
	s.origin_x = float(double(spec.get("origin_x", 0.0)));
	s.origin_y = float(double(spec.get("origin_y", 0.0)));
	s.fade_enabled = bool(spec.get("fade_enabled", false));
	s.fade_projection_scale = double(spec.get("fade_projection_scale", 0.0));
	s.fade_pixels = double(spec.get("fade_pixels", 1.0));
	s.fade_min_end = double(spec.get("fade_min_end", 0.0));
	s.fade_max_end = double(spec.get("fade_max_end", 0.0));
	s.fade_margin_fraction = double(spec.get("fade_margin_fraction", 0.0));
	EmitState state{ s, {}, "", "", {}, {}, 0 };
	const Array refs = spec["refs"];
	for (int64_t i = 0; i < refs.size(); i++) {
		if (refs[i].get_type() != Variant::DICTIONARY || !state.emit_one(Dictionary(refs[i]))) {
			return make_extras_error("exterior_static_tscn ref entry or position/rotation array is malformed");
		}
	}
	std::string tscn = "[gd_scene format=3]\n";
	if (!state.ext_block.empty()) {
		tscn.push_back('\n');
		tscn.append(state.ext_block);
	}
	tscn.append("\n[node name=\"" + esc(s.root_name) + "\" type=\"Node3D\"]\n");
	tscn.append(state.nodes_block);
	Dictionary skips;
	for (const auto &kv : state.skip_counts) {
		skips[String::utf8(kv.first.c_str())] = kv.second;
	}
	Dictionary out;
	out["ok"] = true;
	out["tscn"] = String::utf8(tscn.c_str(), static_cast<int>(tscn.size()));
	out["placed_count"] = state.placed;
	out["ext_resource_count"] = static_cast<int64_t>(state.ext_ids.size());
	out["skipped"] = skips;
	return out;
}

} // namespace GardenBakerWorldExtras
