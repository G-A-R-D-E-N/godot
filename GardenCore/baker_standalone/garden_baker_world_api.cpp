/**************************************************************************/
/*  garden_baker_world_api.cpp                                            */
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

#include "garden_baker_world_api.h"

#include "baker_air_pockets.h"
#include "baker_air_pockets_placed.h"
#include "baker_exterior_occluder.h"
#include "baker_ground_occlusion.h"
#include "baker_hlod_ao_self.h"
#include "baker_hlod_atlas_rebake.h"
#include "baker_hlod_layer.h"
#include "baker_hlod_layers_pack.h"
#include "baker_hlod_mega_chunks.h"
#include "baker_hlod_mips.h"
#include "baker_lod_select.h"
#include "baker_placed_transform.h"
#include "baker_room_portal.h"
#include "baker_terrain_cell.h"
#include "baker_terrain_lod_pages.h"
#include "baker_vertex_occlusion.h"
#include "baker_worldspace_tscn.h"
#include "garden_baker_json.h"
#include "garden_baker_world_json.h"
#include "garden_baker_world_tscn_json.h"

#include <exception>
#include <string>

namespace {

using GardenBakerCApi::make_error_json;
using GardenBakerWorldApi::append_world_dict_json;
using GardenBakerWorldApi::CoerceMode;
using GardenBakerWorldApi::coerce_world_dict;
using GardenBakerWorldApi::parse_request_object;
using GardenBakerWorldApi::parse_worldspace_cell_spec;
using GardenBakerWorldApi::run_land_repair_json;
using GardenBakerWorldApi::run_placement_dedupe_json;
using GardenBakerWorldApi::set_world_error_json_noexcept;
using GardenBakerWorldApi::set_world_result_json;

int32_t emit_dict_result(const Dictionary &p_res, char **r_result_json) {
	std::string json;
	append_world_dict_json(json, p_res);
	if (!set_world_result_json(r_result_json, json)) {
		return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
	}
	return bool(p_res.get("ok", false)) ? 0 : 1;
}

int32_t emit_error(char **r_result_json, const std::string &p_msg, int32_t p_code) {
	set_world_result_json(r_result_json, make_error_json(p_msg));
	return p_code;
}

Dictionary extract_spec_dict(const Dictionary &p_root) {
	if (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) {
		return Dictionary(p_root["spec"]);
	}
	return p_root;
}

std::string read_op(const Dictionary &p_root, const char *p_fallback) {
	if (p_root.has("op") && p_root["op"].get_type() == Variant::STRING) {
		return String(p_root["op"]).std_string();
	}
	return p_fallback;
}

CoerceMode mode_for_worldspace_op(const std::string &p_op) {
	if (p_op == "air_pockets" || p_op == "ground_occlusion" || p_op == "vertex_occlusion") {
		return CoerceMode::VEC3_GEOM;
	}
	if (p_op == "exterior_occluder") {
		return CoerceMode::F32_GEOM;
	}
	return CoerceMode::DEFAULT;
}

Dictionary compile_one_cell(const Dictionary &p_raw) {
	Dictionary out;
	GardenBaker::WorldspaceCellSpec cell;
	std::string err;
	if (!parse_worldspace_cell_spec(p_raw, cell, err)) {
		out["ok"] = false;
		out["error"] = String::utf8(err.c_str());
		return out;
	}
	std::string tscn;
	if (!GardenBaker::emit_worldspace_cell_tscn(cell, tscn, err)) {
		out["ok"] = false;
		out["stem"] = String::utf8(cell.stem.c_str());
		out["error"] = String::utf8(err.c_str());
		return out;
	}
	out["ok"] = true;
	out["stem"] = String::utf8(cell.stem.c_str());
	out["tscn"] = String::utf8(tscn.c_str());
	if (!p_raw.has("terrain_cell")) {
		return out;
	}
	if (p_raw["terrain_cell"].get_type() != Variant::DICTIONARY) {
		out["ok"] = false;
		out["error"] = "terrain_cell must be a JSON object";
		return out;
	}
	Dictionary terrain_spec;
	if (!coerce_world_dict(Dictionary(p_raw["terrain_cell"]), CoerceMode::DEFAULT, terrain_spec, err)) {
		out["ok"] = false;
		out["error"] = String::utf8(err.c_str());
		return out;
	}
	const Dictionary terrain_res = GardenBaker::bake_terrain_cell_v1(terrain_spec);
	out["terrain_cell_result"] = terrain_res;
	out["ok"] = bool(terrain_res.get("ok", false));
	return out;
}

Dictionary dispatch_worldspace_op(const std::string &p_op, const Dictionary &p_spec) {
	if (p_op == "terrain_cell") {
		return GardenBaker::bake_terrain_cell_v1(p_spec);
	}
	if (p_op == "terrain_lod") {
		return GardenBaker::bake_terrain_lod_pages_v1(p_spec);
	}
	if (p_op == "air_pockets") {
		return GardenBaker::find_air_pockets_v1(p_spec);
	}
	if (p_op == "air_pockets_placed") {
		return GardenBaker::find_air_pockets_placed_v1(p_spec);
	}
	if (p_op == "ground_occlusion") {
		return GardenBaker::bake_ground_occlusion_v1(p_spec);
	}
	if (p_op == "exterior_occluder") {
		return GardenBaker::build_exterior_occluder_v1(p_spec);
	}
	if (p_op == "room_leaks") {
		return GardenBaker::bake_room_leaks_v1(p_spec);
	}
	if (p_op == "lod_select") {
		return GardenBaker::select_quadtree_lod_batch(p_spec);
	}
	if (p_op == "placed_transforms") {
		return GardenBaker::format_placed_transforms_v1(p_spec);
	}
	if (p_op == "land_repair") {
		return run_land_repair_json(p_spec);
	}
	if (p_op == "placement_dedupe") {
		return run_placement_dedupe_json(p_spec);
	}
	if (p_op == "emit_tscn") {
		return compile_one_cell(p_spec);
	}
	if (p_op == "vertex_occlusion") {
		if (!p_spec.has("specs") || p_spec["specs"].get_type() != Variant::ARRAY) {
			Dictionary err;
			err["ok"] = false;
			err["error_message"] = "vertex_occlusion requires 'specs' array";
			return err;
		}
		Dictionary out;
		out["ok"] = true;
		out["results"] = GardenBaker::bake_vertex_occlusion_batch(Array(p_spec["specs"]));
		return out;
	}
	Dictionary err;
	err["ok"] = false;
	err["error_message"] = String::utf8(("Unknown worldspace op: " + p_op).c_str());
	return err;
}

Dictionary dispatch_hlod_op(const std::string &p_op, const Dictionary &p_spec) {
	if (p_op == "layers") {
		return GardenBaker::bake_hlod_layers_v1(p_spec, nullptr);
	}
	if (p_op == "mega_chunks") {
		return GardenBaker::build_hlod_mega_chunks_v1(p_spec);
	}
	if (p_op == "mips") {
		return GardenBaker::bake_hlod_mips_v1(p_spec);
	}
	if (p_op == "ao_self") {
		return GardenBaker::bake_hlod_ao_self_v1(p_spec);
	}
	if (p_op == "atlas_rebake") {
		return GardenBaker::rebake_hlod_atlas_v1(p_spec);
	}
	if (p_op == "select_nodes") {
		Dictionary out;
		out["ok"] = true;
		out["indices"] = GardenBaker::select_hlod_nodes_batch(p_spec);
		return out;
	}
	if (p_op == "layers_batch") {
		if (!p_spec.has("specs") || p_spec["specs"].get_type() != Variant::ARRAY) {
			Dictionary err;
			err["ok"] = false;
			err["error_message"] = "layers_batch requires 'specs' array";
			return err;
		}
		Dictionary out;
		out["ok"] = true;
		out["layers"] = GardenBaker::bake_hlod_layers_batch(Array(p_spec["specs"]), int(p_spec.get("max_threads", 0)));
		return out;
	}
	Dictionary err;
	err["ok"] = false;
	err["error_message"] = String::utf8(("Unknown HLOD op: " + p_op).c_str());
	return err;
}

} // namespace

extern "C" {

int32_t garden_baker_terrain_lod_bake_v1(const char *p_request_json, char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary root;
		std::string err;
		if (!parse_request_object(p_request_json, root, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const std::string op = read_op(root, "terrain_lod");
		if (op != "terrain_lod" && op != "terrain_cell") {
			return emit_error(r_result_json, "Unsupported terrain op: " + op, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		Dictionary spec;
		if (!coerce_world_dict(extract_spec_dict(root), CoerceMode::DEFAULT, spec, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const Dictionary res = (op == "terrain_cell")
				? GardenBaker::bake_terrain_cell_v1(spec)
				: GardenBaker::bake_terrain_lod_pages_v1(spec);
		return emit_dict_result(res, r_result_json);
	} catch (const std::exception &e) {
		set_world_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_world_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_terrain_lod_bake_v1");
		return 1;
	}
}

int32_t garden_baker_cell_compile_batch_v1(const char *p_request_json, char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary root;
		std::string err;
		if (!parse_request_object(p_request_json, root, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		if (!root.has("cells") || root["cells"].get_type() != Variant::ARRAY) {
			return emit_error(r_result_json, "Request must contain a 'cells' array", static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const Array raw_cells = root["cells"];
		Array results;
		int64_t failed_count = 0;
		for (int64_t i = 0; i < raw_cells.size(); i++) {
			if (raw_cells[i].get_type() != Variant::DICTIONARY) {
				Dictionary bad;
				bad["ok"] = false;
				bad["error"] = "Cell entry must be a JSON object";
				results.push_back(bad);
				failed_count++;
				continue;
			}
			const Dictionary item = compile_one_cell(Dictionary(raw_cells[i]));
			if (!bool(item.get("ok", false))) {
				failed_count++;
			}
			results.push_back(item);
		}
		Dictionary out;
		out["ok"] = (failed_count == 0);
		out["cell_count"] = raw_cells.size();
		out["failed_count"] = failed_count;
		out["cells"] = results;
		return emit_dict_result(out, r_result_json);
	} catch (const std::exception &e) {
		set_world_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_world_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_cell_compile_batch_v1");
		return 1;
	}
}

int32_t garden_baker_worldspace_bake_v1(const char *p_request_json, char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary root;
		std::string err;
		if (!parse_request_object(p_request_json, root, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const std::string op = read_op(root, "");
		if (op.empty()) {
			return emit_error(r_result_json, "Request must specify string 'op'", static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const Dictionary raw_spec = extract_spec_dict(root);
		Dictionary spec = raw_spec;
		if (op != "emit_tscn" && op != "land_repair" && op != "placement_dedupe") {
			if (!coerce_world_dict(raw_spec, mode_for_worldspace_op(op), spec, err)) {
				return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
			}
		}
		const Dictionary res = dispatch_worldspace_op(op, spec);
		return emit_dict_result(res, r_result_json);
	} catch (const std::exception &e) {
		set_world_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_world_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_worldspace_bake_v1");
		return 1;
	}
}

int32_t garden_baker_hlod_bake_v1(const char *p_request_json, char **r_result_json) {
	if (r_result_json != nullptr) {
		*r_result_json = nullptr;
	}
	try {
		Dictionary root;
		std::string err;
		if (!parse_request_object(p_request_json, root, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const std::string op = read_op(root, root.has("layers") ? "layers" : "");
		if (op.empty()) {
			return emit_error(r_result_json, "Request must specify string 'op' (or 'layers' array)", static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const CoerceMode mode = (op == "ao_self") ? CoerceMode::F32_GEOM : CoerceMode::DEFAULT;
		Dictionary spec;
		if (!coerce_world_dict(extract_spec_dict(root), mode, spec, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const Dictionary res = dispatch_hlod_op(op, spec);
		return emit_dict_result(res, r_result_json);
	} catch (const std::exception &e) {
		set_world_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		set_world_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_hlod_bake_v1");
		return 1;
	}
}

} // extern "C"
