/**************************************************************************/
/*  baker_exterior_cell_refs.cpp                                          */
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


#include "baker_exterior_cell_refs.h"

#include "GardenCore/baker/garden_texture_baker.h"

#include "core/math/vector3.h"
#include "core/variant/array.h"
#include "core/variant/variant.h"

#include <cstdint>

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

struct ExteriorCellRequest {
	const radicle_env *env = nullptr;
	String plugin;
	uint32_t worldspace_local_id = 0;
	int32_t grid_x = 0;
	int32_t grid_y = 0;
	String radicle_lib_path;
};

bool has_required_spec_ints(const Dictionary &p_spec) {
	return spec_has_int(p_spec, "env_handle") && spec_has_int(p_spec, "worldspace_local_id") &&
			spec_has_int(p_spec, "grid_x") && spec_has_int(p_spec, "grid_y");
}

bool is_valid_worldspace(int64_t p_env_handle, const String &p_plugin, int64_t p_local_id) {
	return p_env_handle != 0 && !p_plugin.is_empty() && p_local_id >= 0 && p_local_id <= int64_t(UINT32_MAX);
}

bool fits_int32(int64_t p_value) {
	return p_value >= INT32_MIN && p_value <= INT32_MAX;
}

Dictionary parse_exterior_cell_request(const Dictionary &p_spec, ExteriorCellRequest &r_req) {
	if (!has_required_spec_ints(p_spec)) {
		return make_error("env_handle, worldspace_local_id, grid_x and grid_y integers are required");
	}
	const int64_t env_handle = p_spec.get("env_handle", 0);
	const int64_t local_id = p_spec.get("worldspace_local_id", 0);
	const String plugin = p_spec.get("worldspace_plugin", String());
	if (!is_valid_worldspace(env_handle, plugin, local_id)) {
		return make_error("env_handle, worldspace_plugin and a 32-bit worldspace_local_id are required");
	}
	const int64_t grid_x = p_spec.get("grid_x", 0);
	const int64_t grid_y = p_spec.get("grid_y", 0);
	if (!fits_int32(grid_x) || !fits_int32(grid_y)) {
		return make_error("grid_x and grid_y must fit in 32-bit integers");
	}
	r_req.env = reinterpret_cast<const radicle_env *>(static_cast<intptr_t>(env_handle));
	r_req.plugin = plugin;
	r_req.worldspace_local_id = uint32_t(local_id);
	r_req.grid_x = int32_t(grid_x);
	r_req.grid_y = int32_t(grid_y);
	r_req.radicle_lib_path = p_spec.get("radicle_lib_path", String());
	return Dictionary();
}

Dictionary acquire_cell_view_abi(const String &p_lib_path, const RadicleAbi *&r_abi) {
	String abi_error;
	if (!acquire_radicle_abi(p_lib_path, r_abi, abi_error)) {
		return make_error(abi_error);
	}
	if (!r_abi->has_cell_view) {
		return make_error("the loaded Radicle library does not export the cell view functions");
	}
	return Dictionary();
}

Dictionary make_empty_cell_result() {
	Dictionary result;
	result["ok"] = true;
	result["version"] = 1;
	result["found"] = false;
	result["count"] = 0;
	result["refs"] = Array();
	return result;
}

Dictionary read_cell_view_refs(const RadicleAbi *p_abi, const radicle_env *p_env, const radicle_form_key &p_cell) {
	radicle_cell_view *view = nullptr;
	const RadicleStatus view_status = p_abi->fn_env_cell_view(p_env, p_cell, &view);
	RadicleCellViewGuard view_guard(p_abi, view);
	if (view_status != RADICLE_STATUS_OK || view == nullptr) {
		return make_error(vformat("radicle cell view failed: %s", p_abi->last_error_string(view_status)));
	}
	const size_t count = p_abi->fn_cell_view_reference_count(view);
	Array refs;
	refs.resize(int(count));
	for (size_t i = 0; i < count; i++) {
		radicle_cell_reference ref{};
		const RadicleStatus ref_status = p_abi->fn_cell_view_reference(view, i, &ref);
		if (ref_status != RADICLE_STATUS_OK) {
			return make_error(vformat("radicle cell reference %d failed: %s", int(i), p_abi->last_error_string(ref_status)));
		}
		refs[int(i)] = cell_reference_to_dict(ref);
	}
	Dictionary result = make_empty_cell_result();
	result["found"] = true;
	result["cell_key"] = format_form_key(p_cell);
	result["count"] = int(count);
	result["refs"] = refs;
	return result;
}

} // namespace

String format_form_key(const radicle_form_key &p_key) {
	return String::num_int64(int64_t(p_key.local_id), 16, true).lpad(6, "0") + ":" + text_or_empty(p_key.plugin);
}

Dictionary cell_reference_to_dict(const radicle_cell_reference &p_ref) {
	Dictionary entry;
	entry["key"] = format_form_key(p_ref.key);
	entry["base_key"] = p_ref.has_base != 0 ? format_form_key(p_ref.base) : String();
	entry["record_type"] = text_or_empty(p_ref.record_type);
	entry["editor_id"] = text_or_empty(p_ref.editor_id);
	entry["model_path"] = p_ref.base_info != nullptr ? text_or_empty(p_ref.base_info->model_path) : String();
	entry["position"] = Vector3(p_ref.position[0], p_ref.position[1], p_ref.position[2]);
	entry["rotation"] = Vector3(p_ref.rotation[0], p_ref.rotation[1], p_ref.rotation[2]);
	entry["scale"] = p_ref.scale;
	entry["persistent"] = p_ref.persistent != 0;
	entry["initially_disabled"] = p_ref.initially_disabled != 0;
	return entry;
}

Dictionary read_exterior_cell_refs_v1(const Dictionary &p_spec) {
	ExteriorCellRequest req;
	const Dictionary parse_error = parse_exterior_cell_request(p_spec, req);
	if (!parse_error.is_empty()) {
		return parse_error;
	}
	const RadicleAbi *abi = nullptr;
	const Dictionary abi_error = acquire_cell_view_abi(req.radicle_lib_path, abi);
	if (!abi_error.is_empty()) {
		return abi_error;
	}
	const CharString plugin_utf8 = req.plugin.utf8();
	const radicle_form_key world{ plugin_utf8.get_data(), req.worldspace_local_id };
	radicle_form_key cell{ nullptr, 0 };
	const RadicleStatus find_status = abi->fn_env_find_cell_at_grid(req.env, world, req.grid_x, req.grid_y, &cell);
	if (find_status == RADICLE_STATUS_NOT_FOUND) {
		return make_empty_cell_result();
	}
	if (find_status != RADICLE_STATUS_OK) {
		return make_error(vformat("radicle find cell failed: %s", abi->last_error_string(find_status)));
	}
	return read_cell_view_refs(abi, req.env, cell);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::read_exterior_cell_refs_v1(const Dictionary &p_spec) {
	return GardenBaker::read_exterior_cell_refs_v1(p_spec);
}
