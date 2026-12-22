/**************************************************************************/
/*  garden_baker_world_dispatch.cpp                                       */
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

#include "garden_baker_world_dispatch.h"

#include "baker_air_pockets.h"
#include "baker_air_pockets_placed.h"
#include "baker_exterior_occluder.h"
#include "baker_ground_occlusion.h"
#include "baker_lod_select.h"
#include "baker_placed_transform.h"
#include "baker_room_portal.h"
#include "baker_terrain_cell.h"
#include "baker_terrain_lod_pages.h"
#include "baker_vertex_occlusion.h"
#include "baker_worldspace_tscn.h"
#include "garden_baker_world_json.h"
#include "garden_baker_world_tscn_json.h"

namespace GardenBakerWorldApi {

namespace {

Dictionary make_dispatch_error(const std::string &p_msg) {
	Dictionary err;
	err["ok"] = false;
	err["error_message"] = String::utf8(p_msg.c_str());
	return err;
}

bool quadtree_spec_has_valid_lengths(const Dictionary &p_spec) {
	const PackedInt32Array levels = p_spec.get("levels", PackedInt32Array());
	const int64_t n = levels.size();
	if (n <= 0) {
		return false;
	}
	const PackedInt32Array xs = p_spec.get("xs", PackedInt32Array());
	const PackedInt32Array ys = p_spec.get("ys", PackedInt32Array());
	const PackedVector3Array bmin = p_spec.get("bounds_min", PackedVector3Array());
	const PackedVector3Array bmax = p_spec.get("bounds_max", PackedVector3Array());
	const PackedInt32Array coff = p_spec.get("children_offsets", PackedInt32Array());
	return xs.size() == n && ys.size() == n && bmin.size() == n && bmax.size() == n && coff.size() == n + 1;
}

Dictionary run_lod_select(const Dictionary &p_spec) {
	if (!quadtree_spec_has_valid_lengths(p_spec)) {
		return make_dispatch_error("lod_select requires matching non-empty levels/xs/ys/bounds_min/bounds_max and children_offsets of length n+1");
	}
	constexpr int32_t k_max_lod_level = 32;
	int64_t min_level = 0;
	std::string err;
	if (!read_int_field(p_spec, "min_level", min_level, err)) {
		return make_dispatch_error(err);
	}
	if (min_level < 0 || min_level > k_max_lod_level) {
		return make_dispatch_error("lod_select min_level must be in [0, 32]");
	}
	const PackedInt32Array levels = p_spec.get("levels", PackedInt32Array());
	for (int64_t i = 0; i < levels.size(); i++) {
		if (levels[i] < 0 || levels[i] > k_max_lod_level) {
			return make_dispatch_error("lod_select levels entries must be in [0, 32]");
		}
	}
	Dictionary out = GardenBaker::select_quadtree_lod_batch(p_spec);
	out["ok"] = true;
	return out;
}

bool shape_has_positions(const Variant &p_entry) {
	if (p_entry.get_type() != Variant::DICTIONARY) {
		return false;
	}
	const Dictionary d(p_entry);
	if (!d.has("positions")) {
		return false;
	}
	const Variant pos = d["positions"];
	if (pos.get_type() != Variant::PACKED_VECTOR3_ARRAY) {
		return false;
	}
	return !PackedVector3Array(pos).is_empty();
}

bool vertex_occ_spec_valid(const Variant &p_entry) {
	if (p_entry.get_type() != Variant::DICTIONARY) {
		return false;
	}
	const Dictionary spec(p_entry);
	if (!spec.has("shapes")) {
		return shape_has_positions(p_entry);
	}
	if (spec["shapes"].get_type() != Variant::ARRAY) {
		return false;
	}
	const Array shapes(spec["shapes"]);
	if (shapes.is_empty()) {
		return false;
	}
	for (int64_t i = 0; i < shapes.size(); i++) {
		if (!shape_has_positions(shapes[i])) {
			return false;
		}
	}
	return true;
}

Dictionary run_vertex_occlusion(const Dictionary &p_spec) {
	if (!p_spec.has("specs") || p_spec["specs"].get_type() != Variant::ARRAY) {
		return make_dispatch_error("vertex_occlusion requires 'specs' array");
	}
	const Array specs(p_spec["specs"]);
	if (specs.is_empty()) {
		return make_dispatch_error("vertex_occlusion requires non-empty 'specs' array");
	}
	for (int64_t i = 0; i < specs.size(); i++) {
		if (!vertex_occ_spec_valid(specs[i])) {
			return make_dispatch_error("vertex_occlusion spec or shape must be an object with non-empty 'positions'");
		}
	}
	Dictionary out;
	out["ok"] = true;
	out["results"] = GardenBaker::bake_vertex_occlusion_batch(specs);
	return out;
}

} // namespace

Dictionary compile_one_world_cell(const Dictionary &p_raw) {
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
		return run_lod_select(p_spec);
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
		return compile_one_world_cell(p_spec);
	}
	if (p_op == "vertex_occlusion") {
		return run_vertex_occlusion(p_spec);
	}
	return make_dispatch_error("Unknown worldspace op: " + p_op);
}

} // namespace GardenBakerWorldApi
