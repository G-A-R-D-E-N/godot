/**************************************************************************/
/*  garden_texture_baker_land_repair.cpp                                  */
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

#include "garden_texture_baker.h"

#include "baker_land_repair.h"

Dictionary GardenTextureBaker::land_repair_saturated_tails(const Dictionary &p_spec) {
	const PackedInt32Array coords = p_spec.get("coords", PackedInt32Array());
	const PackedFloat32Array heights = p_spec.get("heights", PackedFloat32Array());
	GardenBaker::LandRepairInput input;
	input.coords.assign(coords.ptr(), coords.ptr() + coords.size());
	input.heights.assign(heights.ptr(), heights.ptr() + heights.size());
	input.default_height = float(p_spec.get("default_height", 0.0));
	input.tolerance = double(p_spec.get("tolerance", GardenBaker::LAND_REPAIR_TOLERANCE));
	input.max_iterations = int(p_spec.get("max_iterations", GardenBaker::LAND_REPAIR_MAX_ITERATIONS));
	GardenBaker::LandRepairResult result;
	Dictionary out;
	if (!GardenBaker::land_repair_saturated_tails(input, result)) {
		return out;
	}
	PackedInt32Array out_coords;
	out_coords.resize(int64_t(result.coords.size()));
	if (!result.coords.empty()) {
		memcpy(out_coords.ptrw(), result.coords.data(), result.coords.size() * sizeof(int32_t));
	}
	PackedFloat32Array out_heights;
	out_heights.resize(int64_t(result.heights.size()));
	if (!result.heights.empty()) {
		memcpy(out_heights.ptrw(), result.heights.data(), result.heights.size() * sizeof(float));
	}
	out["coords"] = out_coords;
	out["heights"] = out_heights;
	out["cells"] = result.cells;
	out["replaced"] = result.replaced;
	out["solved"] = result.solved;
	out["iterations"] = result.iterations;
	out["converged"] = result.converged;
	out["max_change"] = double(result.max_change);
	out["worst_x"] = result.worst_x;
	out["worst_y"] = result.worst_y;
	return out;
}
