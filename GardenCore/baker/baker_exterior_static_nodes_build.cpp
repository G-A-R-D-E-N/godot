/**************************************************************************/
/*  baker_exterior_static_nodes_build.cpp                                 */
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

#include "baker_exterior_static_nodes.h"

#include "GardenCore/baker/baker_exterior_cell_refs.h"
#include "GardenCore/baker/garden_texture_baker.h"

#include "core/io/resource_loader.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "scene/3d/node_3d.h"

#include <cstdint>

namespace GardenBaker {

namespace {

struct StaticBuildRequest {
	const radicle_env *env = nullptr;
	String worldspace_plugin;
	uint32_t worldspace_local_id = 0;
	int32_t grid_x = 0;
	int32_t grid_y = 0;
	StaticBuildSettings settings;
};

struct BuildState {
	const StaticBuildSettings *settings = nullptr;
	const Dictionary *base_facts = nullptr;
	HashSet<String> left_out;
	HashMap<String, Ref<PackedScene>> scenes;
	HashSet<String> used_names;
	HashSet<String> missing_seen;
	PackedStringArray missing_bases;
	int skipped[STATIC_SKIP_COUNT] = {};
	int no_facts = 0;
	int dropped = 0;
	int scene_missing = 0;
	int not_node3d = 0;
	int built = 0;
	Node3D *root = nullptr;
};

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

bool parse_fade_settings(const Dictionary &p_spec, StaticBuildSettings &r_settings, String &r_error) {
	if (!p_spec.has("fade")) {
		return true;
	}
	const Dictionary fade = p_spec["fade"];
	r_settings.fade_projection_scale = double(fade.get("projection_scale", 0.0));
	r_settings.fade_pixels = double(fade.get("pixels", 1.0));
	r_settings.fade_min_end = double(fade.get("min_end_metres", 0.0));
	r_settings.fade_max_end = double(fade.get("max_end_metres", 0.0));
	r_settings.fade_margin_fraction = double(fade.get("margin_fraction", 0.0));
	if (!(r_settings.fade_projection_scale > 0.0) || !(r_settings.fade_max_end > 0.0)) {
		r_error = "fade needs a positive projection_scale and max_end_metres";
		return false;
	}
	r_settings.fade_enabled = true;
	return true;
}

bool parse_build_request(const Dictionary &p_spec, StaticBuildRequest &r_request, String &r_error) {
	if (!spec_has_int(p_spec, "env_handle") || !spec_has_int(p_spec, "worldspace_local_id") ||
			!spec_has_int(p_spec, "grid_x") || !spec_has_int(p_spec, "grid_y")) {
		r_error = "env_handle, worldspace_local_id, grid_x and grid_y integers are required";
		return false;
	}
	const int64_t env_handle = p_spec.get("env_handle", 0);
	const int64_t local_id = p_spec.get("worldspace_local_id", 0);
	const String plugin = p_spec.get("worldspace_plugin", String());
	if (env_handle == 0 || plugin.is_empty() || local_id < 0 || local_id > int64_t(UINT32_MAX)) {
		r_error = "env_handle, worldspace_plugin and a 32-bit worldspace_local_id are required";
		return false;
	}
	const int64_t grid_x = p_spec.get("grid_x", 0);
	const int64_t grid_y = p_spec.get("grid_y", 0);
	if (grid_x < INT32_MIN || grid_x > INT32_MAX || grid_y < INT32_MIN || grid_y > INT32_MAX) {
		r_error = "grid_x and grid_y must fit in 32-bit integers";
		return false;
	}
	r_request.settings.meshes_dir = String(p_spec.get("meshes_dir_res", String())).trim_suffix("/");
	r_request.settings.fo4_to_godot = float(double(p_spec.get("fo4_to_godot", 0.0)));
	r_request.settings.origin_x = float(double(p_spec.get("origin_x", 0.0)));
	r_request.settings.origin_y = float(double(p_spec.get("origin_y", 0.0)));
	if (r_request.settings.meshes_dir.is_empty() || !(r_request.settings.fo4_to_godot > 0.0f)) {
		r_error = "meshes_dir_res and a positive fo4_to_godot are required";
		return false;
	}
	if (!parse_fade_settings(p_spec, r_request.settings, r_error)) {
		return false;
	}
	r_request.env = reinterpret_cast<const radicle_env *>(static_cast<intptr_t>(env_handle));
	r_request.worldspace_plugin = plugin;
	r_request.worldspace_local_id = uint32_t(local_id);
	r_request.grid_x = int32_t(grid_x);
	r_request.grid_y = int32_t(grid_y);
	return true;
}

Dictionary make_empty_result() {
	Dictionary result;
	result["ok"] = true;
	result["version"] = 1;
	result["found"] = false;
	result["count"] = 0;
	result["built"] = 0;
	result["skipped"] = Dictionary();
	result["missing_bases"] = PackedStringArray();
	result["root"] = Variant();
	return result;
}

HashSet<String> load_skip_refs(const Dictionary &p_spec) {
	HashSet<String> left_out;
	const PackedStringArray left_out_keys = p_spec.get("skip_refs", PackedStringArray());
	for (const String &key : left_out_keys) {
		left_out.insert(key.to_lower());
	}
	return left_out;
}

Ref<PackedScene> load_baked_scene(BuildState &r_state, const String &p_scene_path) {
	if (!r_state.scenes.has(p_scene_path)) {
		Ref<PackedScene> loaded;
		if (ResourceLoader::exists(p_scene_path)) {
			loaded = ResourceLoader::load(p_scene_path, "PackedScene");
		}
		r_state.scenes[p_scene_path] = loaded;
	}
	return r_state.scenes[p_scene_path];
}

void append_static_reference(BuildState &r_state, const radicle_cell_reference &p_ref) {
	const StaticSkip skip = classify_static_reference(p_ref);
	if (skip != STATIC_PLAIN) {
		r_state.skipped[skip]++;
		return;
	}
	const String ref_key = format_form_key(p_ref.key);
	if (r_state.left_out.has(ref_key.to_lower())) {
		r_state.dropped++;
		return;
	}
	const String base_key = format_form_key(p_ref.base);
	if (!r_state.base_facts->has(base_key)) {
		r_state.no_facts++;
		if (!r_state.missing_seen.has(base_key)) {
			r_state.missing_seen.insert(base_key);
			r_state.missing_bases.push_back(base_key);
		}
		return;
	}
	const String scene_path = baked_scene_path(text_or_empty(p_ref.base_info->model_path), r_state.settings->meshes_dir);
	const Ref<PackedScene> scene = load_baked_scene(r_state, scene_path);
	if (scene.is_null()) {
		r_state.scene_missing++;
		return;
	}
	const String wanted = ref_key.is_empty() ? static_base_name(p_ref) : static_base_name(p_ref) + "_" + ref_key.replace_char(':', '_');
	Node3D *node = build_static_node(p_ref, scene, unique_node_name(r_state.used_names, wanted), float(double(r_state.base_facts->get(base_key, 0.0))), *r_state.settings);
	if (node == nullptr) {
		r_state.not_node3d++;
		return;
	}
	r_state.root->add_child(node);
	node->set_owner(r_state.root);
	r_state.built++;
}

bool populate_static_nodes(const RadicleAbi *p_abi, radicle_cell_view *p_view, size_t p_count, BuildState &r_state, String &r_error) {
	for (size_t i = 0; i < p_count; i++) {
		radicle_cell_reference ref{};
		const RadicleStatus ref_status = p_abi->fn_cell_view_reference(p_view, i, &ref);
		if (ref_status != RADICLE_STATUS_OK) {
			r_error = vformat("radicle cell reference %d failed: %s", int(i), p_abi->last_error_string(ref_status));
			return false;
		}
		append_static_reference(r_state, ref);
	}
	return true;
}

Dictionary make_skipped_counts(const BuildState &p_state) {
	Dictionary skipped_counts;
	for (int i = STATIC_PLAIN + 1; i < STATIC_SKIP_COUNT; i++) {
		skipped_counts[static_skip_name(StaticSkip(i))] = p_state.skipped[i];
	}
	skipped_counts["no_facts"] = p_state.no_facts;
	skipped_counts["left_out"] = p_state.dropped;
	skipped_counts["scene_missing"] = p_state.scene_missing;
	skipped_counts["not_node3d"] = p_state.not_node3d;
	return skipped_counts;
}

} // namespace

Dictionary build_exterior_static_nodes_v1(const Dictionary &p_spec) {
	StaticBuildRequest request;
	String error;
	if (!parse_build_request(p_spec, request, error)) {
		return make_error(error);
	}
	const RadicleAbi *abi = nullptr;
	if (!acquire_radicle_abi(p_spec.get("radicle_lib_path", String()), abi, error)) {
		return make_error(error);
	}
	if (!abi->has_cell_view) {
		return make_error("the loaded Radicle library does not export the cell view functions");
	}

	const CharString plugin_utf8 = request.worldspace_plugin.utf8();
	const radicle_form_key world{ plugin_utf8.get_data(), request.worldspace_local_id };
	radicle_form_key cell{ nullptr, 0 };
	const RadicleStatus find_status = abi->fn_env_find_cell_at_grid(request.env, world, request.grid_x, request.grid_y, &cell);
	Dictionary result = make_empty_result();
	if (find_status == RADICLE_STATUS_NOT_FOUND) {
		return result;
	}
	if (find_status != RADICLE_STATUS_OK) {
		return make_error(vformat("radicle find cell failed: %s", abi->last_error_string(find_status)));
	}

	radicle_cell_view *view = nullptr;
	const RadicleStatus view_status = abi->fn_env_cell_view(request.env, cell, &view);
	RadicleCellViewGuard view_guard(abi, view);
	if (view_status != RADICLE_STATUS_OK || view == nullptr) {
		return make_error(vformat("radicle cell view failed: %s", abi->last_error_string(view_status)));
	}

	const Dictionary base_facts = p_spec.get("base_facts", Dictionary());
	BuildState state;
	state.settings = &request.settings;
	state.base_facts = &base_facts;
	state.left_out = load_skip_refs(p_spec);
	state.root = memnew(Node3D);
	state.root->set_name(String(p_spec.get("root_name", String("LiveStatics"))));
	const size_t count = abi->fn_cell_view_reference_count(view);
	if (!populate_static_nodes(abi, view, count, state, error)) {
		memdelete(state.root);
		return make_error(error);
	}

	result["found"] = true;
	result["cell_key"] = format_form_key(cell);
	result["count"] = int(count);
	result["built"] = state.built;
	result["skipped"] = make_skipped_counts(state);
	result["missing_bases"] = state.missing_bases;
	result["root"] = state.root;
	return result;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::build_exterior_static_nodes_v1(const Dictionary &p_spec) {
	return GardenBaker::build_exterior_static_nodes_v1(p_spec);
}
