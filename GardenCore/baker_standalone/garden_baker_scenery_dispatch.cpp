/**************************************************************************/
/*  garden_baker_scenery_dispatch.cpp                                     */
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

#include "garden_baker_scenery_dispatch.h"

#include "baker_scenery_decimator.h"
#include "baker_scenery_mesh.h"
#include "garden_baker_world_extras_parse.h"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace GardenBakerWorldExtras {

namespace {

struct OwnedSurface {
	PackedFloat32Array positions;
	PackedFloat32Array normals;
	PackedFloat32Array uvs;
	PackedInt32Array indices;
	bool lock_border = false;

	GardenSceneryKernels::DecimatorInput view() const {
		GardenSceneryKernels::DecimatorInput in;
		in.positions = positions.ptr();
		in.normals = normals.ptr();
		in.uvs = uvs.ptr();
		in.indices = indices.ptr();
		in.position_count = positions.size();
		in.normal_count = normals.size();
		in.uv_count = uvs.size();
		in.index_count = indices.size();
		in.lock_border = lock_border;
		return in;
	}
};

bool read_surface(const Variant &p_val, OwnedSurface &r_out, std::string &r_err) {
	if (p_val.get_type() != Variant::DICTIONARY) {
		r_err = "decimate surface must be an object";
		return false;
	}
	const Dictionary d = p_val;
	if (!read_f32_field(d, "positions", r_out.positions, r_err) ||
			!read_f32_field(d, "normals", r_out.normals, r_err) ||
			!read_f32_field(d, "uvs", r_out.uvs, r_err) ||
			!read_i32_field(d, "indices", r_out.indices, r_err)) {
		return false;
	}
	if ((r_out.positions.size() % 3) != 0 || (r_out.indices.size() % 3) != 0) {
		r_err = "surface positions and indices must be multiples of 3";
		return false;
	}
	const int64_t verts = r_out.positions.size() / 3;
	for (int64_t i = 0; i < r_out.indices.size(); i++) {
		if (r_out.indices[i] < 0 || r_out.indices[i] >= verts) {
			r_err = "surface index out of range";
			return false;
		}
	}
	r_out.lock_border = bool(d.get("lock_border", false));
	return true;
}

Dictionary run_decimate(const Dictionary &p_spec) {
	if (!p_spec.has("surfaces") || p_spec["surfaces"].get_type() != Variant::ARRAY) {
		return make_extras_error("decimate requires 'surfaces' array");
	}
	const Array raw_surfaces = p_spec["surfaces"];
	std::vector<OwnedSurface> owned(static_cast<size_t>(raw_surfaces.size()));
	std::vector<GardenSceneryKernels::DecimatorInput> inputs;
	inputs.reserve(owned.size());
	std::string err;
	for (int64_t i = 0; i < raw_surfaces.size(); i++) {
		if (!read_surface(raw_surfaces[i], owned[static_cast<size_t>(i)], err)) {
			return make_extras_error(err);
		}
		inputs.push_back(owned[static_cast<size_t>(i)].view());
	}
	PackedInt32Array targets_arr;
	if (!read_i32_field(p_spec, "targets", targets_arr, err)) {
		return make_extras_error(err);
	}
	std::vector<int32_t> targets;
	if (!targets_arr.is_empty()) {
		targets.assign(targets_arr.ptr(), targets_arr.ptr() + targets_arr.size());
	}
	const Dictionary sd = p_spec.has("settings") && p_spec["settings"].get_type() == Variant::DICTIONARY ? Dictionary(p_spec["settings"]) : Dictionary();
	const int version = int(sd.get("version", GardenSceneryKernels::DECIMATOR_VERSION));
	if (version != GardenSceneryKernels::DECIMATOR_VERSION) {
		return make_extras_error("decimator version mismatch (expected " + std::to_string(GardenSceneryKernels::DECIMATOR_VERSION) + ")");
	}
	const GardenSceneryKernels::DecimatorSettings settings{
		double(sd.get("border_weight", 0.0)),
		double(sd.get("fold_weight", 0.0)),
		double(sd.get("fold_dot", 0.0)),
		double(sd.get("min_facing", 0.0)),
		double(sd.get("weld_fraction", 0.00001)),
		double(sd.get("weld_metres", 0.00001)),
		int(sd.get("max_refills", 0)),
	};
	GardenSceneryKernels::DecimatorLevels levels;
	if (!GardenSceneryKernels::decimate(inputs, targets, settings, levels)) {
		return make_extras_error("decimate failed or rejected input geometry");
	}
	Array out_levels;
	for (const auto &level : levels) {
		Array per_surface;
		for (const auto &idxs : level) {
			PackedInt32Array p;
			p.resize(static_cast<int64_t>(idxs.size()));
			for (size_t k = 0; k < idxs.size(); k++) {
				p.ptrw()[k] = idxs[k];
			}
			per_surface.push_back(p);
		}
		out_levels.push_back(per_surface);
	}
	Dictionary res;
	res["ok"] = true;
	res["op"] = "decimate";
	res["version"] = GardenSceneryKernels::DECIMATOR_VERSION;
	res["levels"] = out_levels;
	return res;
}

Dictionary run_mesh_error(const std::string &p_op, const Dictionary &p_spec) {
	PackedFloat64Array a_tris;
	PackedFloat64Array b_tris;
	std::string err;
	if (!read_f64_field(p_spec, "triangles_a", a_tris, err) || !read_f64_field(p_spec, "triangles_b", b_tris, err)) {
		return make_extras_error(err);
	}
	const int azimuths = int(p_spec.get("roof_azimuths", 0));
	const double bin = double(p_spec.get("roof_bin", 0.0));
	GardenSceneryKernels::ErrorMesh mesh_a;
	GardenSceneryKernels::ErrorMesh mesh_b;
	if (!mesh_a.build(a_tris.ptr(), a_tris.size(), azimuths, bin) || !mesh_b.build(b_tris.ptr(), b_tris.size(), azimuths, bin)) {
		return make_extras_error("ErrorMesh::build rejected triangle arrays or roofline settings");
	}
	const int samples = int(p_spec.get("samples", 256));
	const double percentile = double(p_spec.get("percentile", 0.95));
	const int seed = int(p_spec.get("seed", 0));
	double value = 0.0;
	if (p_op == "surface_error") {
		value = mesh_a.surface_error(mesh_b, samples, percentile, seed);
	} else if (p_op == "lost_error") {
		value = mesh_a.lost_error(mesh_b, samples, percentile, seed);
	} else {
		value = mesh_a.roofline_error(mesh_b, percentile);
	}
	Dictionary res;
	res["ok"] = true;
	res["op"] = String::utf8(p_op.c_str());
	res["error_value"] = std::isfinite(value) ? Variant(value) : Variant();
	res["is_infinite"] = std::isinf(value);
	return res;
}

Dictionary run_raster_mask(const Dictionary &p_spec) {
	PackedFloat32Array tris;
	std::string err;
	if (!read_f32_field(p_spec, "triangles", tris, err)) {
		return make_extras_error(err);
	}
	const int cols = int(p_spec.get("columns", 0));
	const int rows = int(p_spec.get("rows", 0));
	if (cols <= 0 || rows <= 0 || static_cast<int64_t>(cols) * rows > std::numeric_limits<int32_t>::max()) {
		return make_extras_error("raster_mask requires positive columns and rows");
	}
	const GardenSceneryKernels::RasterGrid grid{
		int(p_spec.get("first_x", 0)),
		int(p_spec.get("first_y", 0)),
		cols,
		rows,
		double(p_spec.get("step", 1.0)),
		double(p_spec.get("epsilon", 0.0)),
	};
	PackedByteArray mask;
	if (mask.resize(static_cast<int64_t>(cols) * rows) != OK) {
		return make_extras_error("raster_mask output allocation failed");
	}
	GardenSceneryKernels::raster_mask(tris.ptr(), tris.size(), grid, mask.ptrw());
	Dictionary res;
	res["ok"] = true;
	res["op"] = "raster_mask";
	res["columns"] = cols;
	res["rows"] = rows;
	res["mask"] = mask;
	return res;
}

} // namespace

Dictionary dispatch_scenery_geometry(const Dictionary &p_root) {
	const Dictionary spec = (p_root.has("spec") && p_root["spec"].get_type() == Variant::DICTIONARY) ? Dictionary(p_root["spec"]) : p_root;
	const std::string op = p_root.has("op") ? String(p_root["op"]).std_string() : "";
	if (op == "decimate") {
		return run_decimate(spec);
	}
	if (op == "surface_error" || op == "lost_error" || op == "roofline_error") {
		return run_mesh_error(op, spec);
	}
	if (op == "raster_mask") {
		return run_raster_mask(spec);
	}
	return make_extras_error("Unsupported scenery geometry op: " + op);
}

} // namespace GardenBakerWorldExtras
