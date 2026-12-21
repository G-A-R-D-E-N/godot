/**************************************************************************/
/*  baker_exterior_static_nodes.cpp                                       */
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


#include "baker_exterior_static_nodes.h"

#include "GardenCore/baker/baker_exterior_cell_refs.h"
#include "GardenCore/baker/garden_texture_baker.h"

#include "core/io/resource_loader.h"
#include "core/templates/hash_map.h"
#include "core/variant/array.h"
#include "scene/3d/node_3d.h"
#include "scene/3d/visual_instance_3d.h"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace GardenBaker {

namespace {

Dictionary make_error(const String &p_message) {
	Dictionary result;
	result["ok"] = false;
	result["error"] = p_message;
	return result;
}

String text_or_empty(const char *p_text) {
	return p_text != nullptr ? String::utf8(p_text) : String();
}

bool spec_has_int(const Dictionary &p_spec, const char *p_key) {
	return p_spec.has(p_key) && p_spec.get(p_key, Variant()).get_type() == Variant::INT;
}

String normalized_model(const String &p_path) {
	String path = p_path.replace_char('\\', '/').to_lower();
	while (path.begins_with("/")) {
		path = path.substr(1);
	}
	return path;
}

bool is_auto_generated_id(const String &p_id) {
	if (p_id.length() < 5 || p_id.substr(0, 4).to_upper() != "COPY") {
		return false;
	}
	for (int i = 4; i < p_id.length(); i++) {
		if (p_id[i] < '0' || p_id[i] > '9') {
			return false;
		}
	}
	return true;
}

bool signature_is(const radicle_base_object_info &p_info, const char *p_signature) {
	return std::memcmp(p_info.signature, p_signature, 4) == 0;
}

void multiply3(const double *p_a, const double *p_b, double *r_out) {
	double product[9];
	for (int i = 0; i < 3; i++) {
		for (int j = 0; j < 3; j++) {
			product[i * 3 + j] = p_a[i * 3] * p_b[j] + p_a[i * 3 + 1] * p_b[3 + j] + p_a[i * 3 + 2] * p_b[6 + j];
		}
	}
	std::memcpy(r_out, product, sizeof(product));
}

double round_to_thousandths(double p_value) {
	return std::floor(p_value * 1000.0 + 0.5) / 1000.0;
}

void set_meta_text(Node3D *p_node, const char *p_key, const String &p_value) {
	if (!p_value.is_empty()) {
		p_node->set_meta(p_key, p_value);
	}
}

} // namespace

StaticSkip classify_static_reference(const radicle_cell_reference &p_ref) {
	if (text_or_empty(p_ref.record_type) != "PlacedObject") {
		return STATIC_SKIP_NOT_OBJECT;
	}
	const radicle_base_object_info *base = p_ref.base_info;
	if (p_ref.has_base == 0 || base == nullptr) {
		return STATIC_SKIP_NO_BASE;
	}
	if (!signature_is(*base, "STAT") && !signature_is(*base, "MSTT")) {
		return STATIC_SKIP_NOT_STATIC;
	}
	const String model = text_or_empty(base->model_path);
	if (model.strip_edges().is_empty()) {
		return STATIC_SKIP_NO_MODEL;
	}
	if (base->editor_marker != 0) {
		return STATIC_SKIP_EDITOR_MARKER;
	}
	if (base->has_decal != 0) {
		return STATIC_SKIP_DECAL;
	}
	if (base->scol_part_count > 0) {
		return STATIC_SKIP_COLLECTION;
	}
	String normalized = normalized_model(model);
	if (normalized.begins_with("effects/")) {
		return STATIC_SKIP_EFFECT_MODEL;
	}
	if (normalized.begins_with("meshes/")) {
		normalized = normalized.substr(7);
	}
	if (normalized.begins_with("lod/")) {
		return STATIC_SKIP_LOD_MODEL;
	}
	if (p_ref.initially_disabled != 0) {
		return STATIC_SKIP_DISABLED;
	}
	return STATIC_PLAIN;
}

const char *static_skip_name(StaticSkip p_skip) {
	switch (p_skip) {
		case STATIC_PLAIN:
			return "plain";
		case STATIC_SKIP_NOT_OBJECT:
			return "not_object";
		case STATIC_SKIP_NO_BASE:
			return "no_base";
		case STATIC_SKIP_NOT_STATIC:
			return "not_static";
		case STATIC_SKIP_NO_MODEL:
			return "no_model";
		case STATIC_SKIP_EDITOR_MARKER:
			return "editor_marker";
		case STATIC_SKIP_DECAL:
			return "decal";
		case STATIC_SKIP_COLLECTION:
			return "collection";
		case STATIC_SKIP_LOD_MODEL:
			return "lod_model";
		case STATIC_SKIP_EFFECT_MODEL:
			return "effect_model";
		case STATIC_SKIP_DISABLED:
			return "initially_disabled";
		default:
			return "unknown";
	}
}

String sanitize_node_name(const String &p_name) {
	return p_name.replace_chars("./:\"%@\\", '_');
}

String baked_scene_path(const String &p_model_path, const String &p_meshes_dir) {
	String relative = p_model_path;
	const int separator = MAX(relative.rfind_char('\\'), relative.rfind_char('/'));
	const int dot = relative.rfind_char('.');
	if (dot > separator) {
		relative = relative.substr(0, dot);
	}
	return p_meshes_dir + "/meshes/" + normalized_model(relative) + ".scn";
}

String static_base_name(const radicle_cell_reference &p_ref) {
	const String ref_id = text_or_empty(p_ref.editor_id);
	if (!ref_id.is_empty() && !is_auto_generated_id(ref_id)) {
		return ref_id;
	}
	const String base_id = p_ref.base_info != nullptr ? text_or_empty(p_ref.base_info->editor_id) : String();
	if (!base_id.is_empty()) {
		return base_id;
	}
	return ref_id.is_empty() ? String("Ref") : ref_id;
}

String unique_node_name(HashSet<String> &r_used, const String &p_wanted) {
	const String name = sanitize_node_name(p_wanted);
	if (!r_used.has(name.to_lower())) {
		r_used.insert(name.to_lower());
		return name;
	}
	int suffix = 2;
	while (r_used.has((name + "_" + itos(suffix)).to_lower())) {
		suffix++;
	}
	const String unique = name + "_" + itos(suffix);
	r_used.insert(unique.to_lower());
	return unique;
}

Basis placed_basis(float p_rx, float p_ry, float p_rz, float p_scale) {
	const double cx = std::cos(-double(p_rx)), sx = std::sin(-double(p_rx));
	const double cy = std::cos(-double(p_ry)), sy = std::sin(-double(p_ry));
	const double cz = std::cos(-double(p_rz)), sz = std::sin(-double(p_rz));
	const double rot_x[9] = { 1, 0, 0, 0, cx, -sx, 0, sx, cx };
	const double rot_y[9] = { cy, 0, sy, 0, 1, 0, -sy, 0, cy };
	const double rot_z[9] = { cz, -sz, 0, sz, cz, 0, 0, 0, 1 };
	const double axis_swap[9] = { 1, 0, 0, 0, 0, 1, 0, -1, 0 };
	const double axis_swap_transposed[9] = { 1, 0, 0, 0, 0, -1, 0, 1, 0 };
	double fo4[9], mixed[9], godot[9];
	multiply3(rot_x, rot_y, mixed);
	multiply3(mixed, rot_z, fo4);
	multiply3(axis_swap, fo4, mixed);
	multiply3(mixed, axis_swap_transposed, godot);
	const double scale = (std::isfinite(p_scale) && p_scale > 0.0f) ? double(p_scale) : 1.0;
	double m[9];
	for (int i = 0; i < 9; i++) {
		m[i] = godot[i] * scale;
	}
	return Basis(Vector3(real_t(m[0]), real_t(m[3]), real_t(m[6])), Vector3(real_t(m[1]), real_t(m[4]), real_t(m[7])), Vector3(real_t(m[2]), real_t(m[5]), real_t(m[8])));
}

Vector3 placed_origin(const float p_position[3], float p_origin_x, float p_origin_y, float p_fo4_to_godot) {
	return Vector3(p_position[0] - p_origin_x, p_position[2], -(p_position[1] - p_origin_y)) * p_fo4_to_godot;
}

bool static_fade(float p_radius_fo4, float p_scale, const StaticBuildSettings &p_settings, StaticFade &r_fade) {
	if (!p_settings.fade_enabled || !(p_radius_fo4 > 0.0f)) {
		return false;
	}
	const double radius_metres = double(p_radius_fo4 * std::fabs(p_scale) * p_settings.fo4_to_godot);
	const double raw_end = radius_metres * p_settings.fade_projection_scale / MAX(p_settings.fade_pixels, 1e-3);
	const double end = CLAMP(raw_end, p_settings.fade_min_end, MAX(p_settings.fade_min_end, p_settings.fade_max_end));
	const double margin = end * p_settings.fade_margin_fraction;
	r_fade.range_end = round_to_thousandths(end - margin);
	r_fade.margin = round_to_thousandths(margin);
	return true;
}

Node3D *build_static_node(const radicle_cell_reference &p_ref, const Ref<PackedScene> &p_scene, const String &p_name, float p_fade_radius_fo4, const StaticBuildSettings &p_settings) {
	ERR_FAIL_COND_V(p_scene.is_null(), nullptr);
	Node *instance = p_scene->instantiate(PackedScene::GEN_EDIT_STATE_DISABLED);
	Node3D *node = Object::cast_to<Node3D>(instance);
	if (node == nullptr) {
		if (instance != nullptr) {
			memdelete(instance);
		}
		return nullptr;
	}
	node->set_name(p_name);
	node->set_transform(Transform3D(placed_basis(p_ref.rotation[0], p_ref.rotation[1], p_ref.rotation[2], p_ref.scale), placed_origin(p_ref.position, p_settings.origin_x, p_settings.origin_y, p_settings.fo4_to_godot)));

	const String base_type = p_ref.base_info != nullptr ? text_or_empty(p_ref.base_info->type_name) : String();
	if (base_type == "MovableStatic") {
		node->add_to_group("movable", true);
	}
	set_meta_text(node, "fo4_form_key", format_form_key(p_ref.key));
	set_meta_text(node, "fo4_base_form_key", p_ref.has_base != 0 ? format_form_key(p_ref.base) : String());
	set_meta_text(node, "fo4_base_editor_id", p_ref.base_info != nullptr ? text_or_empty(p_ref.base_info->editor_id) : String());
	set_meta_text(node, "fo4_base_type", base_type);

	StaticFade fade;
	if (GeometryInstance3D *geometry = Object::cast_to<GeometryInstance3D>(node); geometry != nullptr && static_fade(p_fade_radius_fo4, p_ref.scale, p_settings, fade)) {
		geometry->set_visibility_range_end(real_t(fade.range_end));
		geometry->set_visibility_range_end_margin(real_t(fade.margin));
		geometry->set_visibility_range_fade_mode(GeometryInstance3D::VISIBILITY_RANGE_FADE_SELF);
	}
	return node;
}

Dictionary build_exterior_static_nodes_v1(const Dictionary &p_spec) {
	if (!spec_has_int(p_spec, "env_handle") || !spec_has_int(p_spec, "worldspace_local_id") ||
			!spec_has_int(p_spec, "grid_x") || !spec_has_int(p_spec, "grid_y")) {
		return make_error("env_handle, worldspace_local_id, grid_x and grid_y integers are required");
	}
	const int64_t env_handle = p_spec.get("env_handle", 0);
	const int64_t local_id = p_spec.get("worldspace_local_id", 0);
	const String plugin = p_spec.get("worldspace_plugin", String());
	if (env_handle == 0 || plugin.is_empty() || local_id < 0 || local_id > int64_t(UINT32_MAX)) {
		return make_error("env_handle, worldspace_plugin and a 32-bit worldspace_local_id are required");
	}
	const int64_t grid_x = p_spec.get("grid_x", 0);
	const int64_t grid_y = p_spec.get("grid_y", 0);
	if (grid_x < INT32_MIN || grid_x > INT32_MAX || grid_y < INT32_MIN || grid_y > INT32_MAX) {
		return make_error("grid_x and grid_y must fit in 32-bit integers");
	}
	StaticBuildSettings settings;
	settings.meshes_dir = String(p_spec.get("meshes_dir_res", String())).trim_suffix("/");
	settings.fo4_to_godot = float(double(p_spec.get("fo4_to_godot", 0.0)));
	settings.origin_x = float(double(p_spec.get("origin_x", 0.0)));
	settings.origin_y = float(double(p_spec.get("origin_y", 0.0)));
	if (settings.meshes_dir.is_empty() || !(settings.fo4_to_godot > 0.0f)) {
		return make_error("meshes_dir_res and a positive fo4_to_godot are required");
	}
	if (p_spec.has("fade")) {
		const Dictionary fade = p_spec["fade"];
		settings.fade_projection_scale = double(fade.get("projection_scale", 0.0));
		settings.fade_pixels = double(fade.get("pixels", 1.0));
		settings.fade_min_end = double(fade.get("min_end_metres", 0.0));
		settings.fade_max_end = double(fade.get("max_end_metres", 0.0));
		settings.fade_margin_fraction = double(fade.get("margin_fraction", 0.0));
		if (!(settings.fade_projection_scale > 0.0) || !(settings.fade_max_end > 0.0)) {
			return make_error("fade needs a positive projection_scale and max_end_metres");
		}
		settings.fade_enabled = true;
	}

	const RadicleAbi *abi = nullptr;
	String abi_error;
	if (!acquire_radicle_abi(p_spec.get("radicle_lib_path", String()), abi, abi_error)) {
		return make_error(abi_error);
	}
	if (!abi->has_cell_view) {
		return make_error("the loaded Radicle library does not export the cell view functions");
	}

	const radicle_env *env = reinterpret_cast<const radicle_env *>(static_cast<intptr_t>(env_handle));
	const CharString plugin_utf8 = plugin.utf8();
	const radicle_form_key world{ plugin_utf8.get_data(), uint32_t(local_id) };
	radicle_form_key cell{ nullptr, 0 };
	const RadicleStatus find_status = abi->fn_env_find_cell_at_grid(env, world, int32_t(grid_x), int32_t(grid_y), &cell);
	Dictionary result;
	result["ok"] = true;
	result["version"] = 1;
	result["found"] = false;
	result["count"] = 0;
	result["built"] = 0;
	result["skipped"] = Dictionary();
	result["missing_bases"] = PackedStringArray();
	result["root"] = Variant();
	if (find_status == RADICLE_STATUS_NOT_FOUND) {
		return result;
	}
	if (find_status != RADICLE_STATUS_OK) {
		return make_error(vformat("radicle find cell failed: %s", abi->last_error_string(find_status)));
	}

	radicle_cell_view *view = nullptr;
	const RadicleStatus view_status = abi->fn_env_cell_view(env, cell, &view);
	RadicleCellViewGuard view_guard(abi, view);
	if (view_status != RADICLE_STATUS_OK || view == nullptr) {
		return make_error(vformat("radicle cell view failed: %s", abi->last_error_string(view_status)));
	}

	const Dictionary base_facts = p_spec.get("base_facts", Dictionary());
	HashSet<String> left_out;
	const PackedStringArray left_out_keys = p_spec.get("skip_refs", PackedStringArray());
	for (const String &key : left_out_keys) {
		left_out.insert(key.to_lower());
	}

	Node3D *root = memnew(Node3D);
	root->set_name(String(p_spec.get("root_name", String("LiveStatics"))));
	HashMap<String, Ref<PackedScene>> scenes;
	HashSet<String> used_names;
	HashSet<String> missing_seen;
	PackedStringArray missing_bases;
	int skipped[STATIC_SKIP_COUNT] = {};
	int no_facts = 0, dropped = 0, scene_missing = 0, not_node3d = 0, built = 0;

	const size_t count = abi->fn_cell_view_reference_count(view);
	for (size_t i = 0; i < count; i++) {
		radicle_cell_reference ref{};
		const RadicleStatus ref_status = abi->fn_cell_view_reference(view, i, &ref);
		if (ref_status != RADICLE_STATUS_OK) {
			memdelete(root);
			return make_error(vformat("radicle cell reference %d failed: %s", int(i), abi->last_error_string(ref_status)));
		}
		const StaticSkip skip = classify_static_reference(ref);
		if (skip != STATIC_PLAIN) {
			skipped[skip]++;
			continue;
		}
		const String ref_key = format_form_key(ref.key);
		if (left_out.has(ref_key.to_lower())) {
			dropped++;
			continue;
		}
		const String base_key = format_form_key(ref.base);
		if (!base_facts.has(base_key)) {
			no_facts++;
			if (!missing_seen.has(base_key)) {
				missing_seen.insert(base_key);
				missing_bases.push_back(base_key);
			}
			continue;
		}
		const String scene_path = baked_scene_path(text_or_empty(ref.base_info->model_path), settings.meshes_dir);
		if (!scenes.has(scene_path)) {
			Ref<PackedScene> loaded;
			if (ResourceLoader::exists(scene_path)) {
				loaded = ResourceLoader::load(scene_path, "PackedScene");
			}
			scenes[scene_path] = loaded;
		}
		const Ref<PackedScene> scene = scenes[scene_path];
		if (scene.is_null()) {
			scene_missing++;
			continue;
		}
		const String wanted = ref_key.is_empty() ? static_base_name(ref) : static_base_name(ref) + "_" + ref_key.replace_char(':', '_');
		Node3D *node = build_static_node(ref, scene, unique_node_name(used_names, wanted), float(double(base_facts.get(base_key, 0.0))), settings);
		if (node == nullptr) {
			not_node3d++;
			continue;
		}
		root->add_child(node);
		node->set_owner(root);
		built++;
	}

	Dictionary skipped_counts;
	for (int i = STATIC_PLAIN + 1; i < STATIC_SKIP_COUNT; i++) {
		skipped_counts[static_skip_name(StaticSkip(i))] = skipped[i];
	}
	skipped_counts["no_facts"] = no_facts;
	skipped_counts["left_out"] = dropped;
	skipped_counts["scene_missing"] = scene_missing;
	skipped_counts["not_node3d"] = not_node3d;
	result["found"] = true;
	result["cell_key"] = format_form_key(cell);
	result["count"] = int(count);
	result["built"] = built;
	result["skipped"] = skipped_counts;
	result["missing_bases"] = missing_bases;
	result["root"] = root;
	return result;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::build_exterior_static_nodes_v1(const Dictionary &p_spec) {
	return GardenBaker::build_exterior_static_nodes_v1(p_spec);
}
