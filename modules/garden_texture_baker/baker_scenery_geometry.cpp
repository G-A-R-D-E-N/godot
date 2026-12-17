/**************************************************************************/
/*  baker_scenery_geometry.cpp                                            */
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

#include "baker_scenery_geometry.h"

#include "baker_scenery_decimator.h"

#include "core/object/class_db.h"

#include <vector>

namespace {

constexpr int ERROR_VERSION = 2;

} // namespace

bool GardenSceneryMesh::set_triangles(int p_version, const PackedFloat64Array &p_triangles, int p_roof_azimuths, double p_roof_bin) {
	return p_version == ERROR_VERSION && mesh.build(p_triangles.ptr(), p_triangles.size(), p_roof_azimuths, p_roof_bin);
}

double GardenSceneryMesh::surface_error(const Ref<GardenSceneryMesh> &p_other, int p_samples, double p_percentile, int p_seed) const {
	ERR_FAIL_COND_V(p_other.is_null(), 0);
	return mesh.surface_error(p_other->mesh, p_samples, p_percentile, p_seed);
}

double GardenSceneryMesh::lost_error(const Ref<GardenSceneryMesh> &p_level, int p_samples, double p_percentile, int p_seed) const {
	ERR_FAIL_COND_V(p_level.is_null(), 0);
	return mesh.lost_error(p_level->mesh, p_samples, p_percentile, p_seed);
}

double GardenSceneryMesh::roofline_error(const Ref<GardenSceneryMesh> &p_other, double p_percentile) const {
	ERR_FAIL_COND_V(p_other.is_null(), 0);
	return mesh.roofline_error(p_other->mesh, p_percentile);
}

void GardenSceneryMesh::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_triangles", "version", "triangles", "roof_azimuths", "roof_bin"), &GardenSceneryMesh::set_triangles);
	ClassDB::bind_method(D_METHOD("surface_error", "other", "samples", "percentile", "seed"), &GardenSceneryMesh::surface_error);
	ClassDB::bind_method(D_METHOD("lost_error", "level", "samples", "percentile", "seed"), &GardenSceneryMesh::lost_error);
	ClassDB::bind_method(D_METHOD("roofline_error", "other", "percentile"), &GardenSceneryMesh::roofline_error);
}

Variant GardenSceneryGeometry::decimate_levels(const Array &p_surfaces, const PackedInt32Array &p_targets, const Dictionary &p_settings) {
	using namespace GardenSceneryKernels;
	if (static_cast<int>(p_settings.get("version", 0)) != DECIMATOR_VERSION) {
		return Variant();
	}
	DecimatorSettings settings;
	settings.border_weight = p_settings.get("border_weight", 0.0);
	settings.fold_weight = p_settings.get("fold_weight", 0.0);
	settings.fold_dot = p_settings.get("fold_dot", 0.0);
	settings.min_facing = p_settings.get("min_facing", 0.0);
	settings.weld_fraction = p_settings.get("weld_fraction", 0.0);
	settings.weld_metres = p_settings.get("weld_metres", 0.0);
	settings.max_refills = p_settings.get("max_refills", 0);
	ERR_FAIL_COND_V(!(settings.weld_metres > 0), Variant());

	const int count = p_surfaces.size();
	std::vector<PackedFloat32Array> floats;
	std::vector<PackedInt32Array> ints;
	std::vector<DecimatorInput> surfaces(count);
	for (int s = 0; s < count; s++) {
		const Dictionary entry = p_surfaces[s];
		const PackedFloat32Array positions = entry.get("positions", PackedFloat32Array());
		const PackedFloat32Array normals = entry.get("normals", PackedFloat32Array());
		const PackedFloat32Array uvs = entry.get("uvs", PackedFloat32Array());
		const PackedInt32Array indices = entry.get("indices", PackedInt32Array());
		floats.insert(floats.end(), { positions, normals, uvs });
		ints.push_back(indices);
		DecimatorInput &input = surfaces[s];
		input.positions = positions.ptr();
		input.position_count = positions.size();
		input.normals = normals.ptr();
		input.normal_count = normals.size();
		input.uvs = uvs.ptr();
		input.uv_count = uvs.size();
		input.indices = indices.ptr();
		input.index_count = indices.size();
		input.lock_border = entry.get("lock_border", false);
	}
	const std::vector<int32_t> targets(p_targets.ptr(), p_targets.ptr() + p_targets.size());

	DecimatorLevels levels;
	if (!decimate(surfaces, targets, settings, levels)) {
		return Variant();
	}
	Array result;
	for (const std::vector<std::vector<int32_t>> &level : levels) {
		Array lists;
		for (const std::vector<int32_t> &list : level) {
			PackedInt32Array indices;
			if (indices.resize(list.size()) != OK) {
				return Variant();
			}
			int32_t *write = indices.ptrw();
			for (size_t i = 0; i < list.size(); i++) {
				write[i] = list[i];
			}
			lists.push_back(indices);
		}
		result.push_back(lists);
	}
	return result;
}

PackedByteArray GardenSceneryGeometry::raster_mask(const PackedFloat32Array &p_triangles, int p_first_x, int p_first_y, int p_columns, int p_rows, double p_step, double p_epsilon) {
	PackedByteArray mask;
	ERR_FAIL_COND_V(p_columns < 0 || p_rows < 0 || static_cast<int64_t>(p_columns) * p_rows > INT32_MAX, mask);
	if (mask.resize(static_cast<int64_t>(p_columns) * p_rows) != OK) {
		return PackedByteArray();
	}
	const GardenSceneryKernels::RasterGrid grid = { p_first_x, p_first_y, p_columns, p_rows, p_step, p_epsilon };
	GardenSceneryKernels::raster_mask(p_triangles.ptr(), p_triangles.size(), grid, mask.ptrw());
	return mask;
}

void GardenSceneryGeometry::_bind_methods() {
	ClassDB::bind_static_method("GardenSceneryGeometry", D_METHOD("decimate_levels", "surfaces", "targets", "settings"), &GardenSceneryGeometry::decimate_levels);
	ClassDB::bind_static_method("GardenSceneryGeometry", D_METHOD("raster_mask", "triangles", "first_x", "first_y", "columns", "rows", "step", "epsilon"), &GardenSceneryGeometry::raster_mask);
}
