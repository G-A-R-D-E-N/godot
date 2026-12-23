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

#include "garden_baker_json.h"
#include "garden_baker_world_dispatch.h"
#include "garden_baker_world_json.h"

#include <exception>
#include <string>

namespace {

int32_t emit_dict_result(const Dictionary &p_res, char **r_result_json) {
	std::string json;
	GardenBakerWorldApi::append_world_dict_json(json, p_res);
	if (!GardenBakerWorldApi::set_world_result_json(r_result_json, json)) {
		return static_cast<int32_t>(ERR_OUT_OF_MEMORY);
	}
	return bool(p_res.get("ok", false)) ? 0 : 1;
}

int32_t emit_error(char **r_result_json, const std::string &p_msg, int32_t p_code) {
	GardenBakerWorldApi::set_world_result_json(r_result_json, GardenBakerCApi::make_error_json(p_msg));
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

GardenBakerWorldApi::CoerceMode mode_for_worldspace_op(const std::string &p_op) {
	if (p_op == "air_pockets" || p_op == "ground_occlusion" || p_op == "vertex_occlusion") {
		return GardenBakerWorldApi::CoerceMode::VEC3_GEOM;
	}
	if (p_op == "exterior_occluder") {
		return GardenBakerWorldApi::CoerceMode::F32_GEOM;
	}
	return GardenBakerWorldApi::CoerceMode::DEFAULT;
}

GardenBakerWorldApi::CoerceMode mode_for_hlod_op(const std::string &p_op) {
	if (p_op == "ao_self" || p_op == "mega_chunks" || p_op == "mips") {
		return GardenBakerWorldApi::CoerceMode::F32_GEOM;
	}
	if (p_op == "unwrap") {
		return GardenBakerWorldApi::CoerceMode::VEC3_GEOM;
	}
	return GardenBakerWorldApi::CoerceMode::DEFAULT;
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
		if (!GardenBakerWorldApi::parse_request_object(p_request_json, root, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const std::string op = read_op(root, "terrain_lod");
		if (op != "terrain_lod" && op != "terrain_cell") {
			return emit_error(r_result_json, "Unsupported terrain op: " + op, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		Dictionary spec;
		if (!GardenBakerWorldApi::coerce_world_dict(extract_spec_dict(root), GardenBakerWorldApi::CoerceMode::DEFAULT, spec, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		return emit_dict_result(GardenBakerWorldApi::dispatch_worldspace_op(op, spec), r_result_json);
	} catch (const std::exception &e) {
		GardenBakerWorldApi::set_world_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		GardenBakerWorldApi::set_world_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_terrain_lod_bake_v1");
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
		if (!GardenBakerWorldApi::parse_request_object(p_request_json, root, err)) {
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
			const Dictionary item = GardenBakerWorldApi::compile_one_world_cell(Dictionary(raw_cells[i]));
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
		GardenBakerWorldApi::set_world_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		GardenBakerWorldApi::set_world_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_cell_compile_batch_v1");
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
		if (!GardenBakerWorldApi::parse_request_object(p_request_json, root, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const std::string op = read_op(root, "");
		if (op.empty()) {
			return emit_error(r_result_json, "Request must specify string 'op'", static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const Dictionary raw_spec = extract_spec_dict(root);
		Dictionary spec;
		if (op == "emit_tscn" || op == "land_repair" || op == "placement_dedupe") {
			spec = raw_spec;
		} else if (!GardenBakerWorldApi::coerce_world_dict(raw_spec, mode_for_worldspace_op(op), spec, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		return emit_dict_result(GardenBakerWorldApi::dispatch_worldspace_op(op, spec), r_result_json);
	} catch (const std::exception &e) {
		GardenBakerWorldApi::set_world_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		GardenBakerWorldApi::set_world_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_worldspace_bake_v1");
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
		if (!GardenBakerWorldApi::parse_request_object(p_request_json, root, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		const std::string op = read_op(root, root.has("layers") ? "layers" : "");
		if (op.empty()) {
			return emit_error(r_result_json, "Request must specify string 'op' (or 'layers' array)", static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		Dictionary spec;
		if (!GardenBakerWorldApi::coerce_world_dict(extract_spec_dict(root), mode_for_hlod_op(op), spec, err)) {
			return emit_error(r_result_json, err, static_cast<int32_t>(ERR_INVALID_PARAMETER));
		}
		return emit_dict_result(GardenBakerWorldApi::dispatch_hlod_op(op, spec), r_result_json);
	} catch (const std::exception &e) {
		GardenBakerWorldApi::set_world_error_json_noexcept(r_result_json, e.what());
		return 1;
	} catch (...) {
		GardenBakerWorldApi::set_world_error_json_noexcept(r_result_json, "Unhandled exception in garden_baker_hlod_bake_v1");
		return 1;
	}
}

} // extern "C"
