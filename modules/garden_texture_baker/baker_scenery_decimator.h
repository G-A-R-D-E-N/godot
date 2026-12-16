/**************************************************************************/
/*  baker_scenery_decimator.h                                             */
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

#pragma once

#include <cstdint>
#include <vector>

// Invariant: every expression and every ordering keeps MeshDecimator.cs, so both return the same index lists.
namespace GardenSceneryKernels {

// Invariant: the MeshDecimator.Version this port matches; raise it only together with the port.
constexpr int DECIMATOR_VERSION = 5;

struct DecimatorInput {
	const float *positions = nullptr;
	const float *normals = nullptr;
	const float *uvs = nullptr;
	const int32_t *indices = nullptr;
	int64_t position_count = 0;
	int64_t normal_count = 0;
	int64_t uv_count = 0;
	int64_t index_count = 0;
	bool lock_border = false;
};

struct DecimatorSettings {
	double border_weight = 0;
	double fold_weight = 0;
	double fold_dot = 0;
	double min_facing = 0;
	double weld_fraction = 0;
	double weld_metres = 0;
	int max_refills = 0;
};

// One entry per reached target, each holding one index list per surface.
using DecimatorLevels = std::vector<std::vector<std::vector<int32_t>>>;

// False for coordinates the C# code has to handle itself.
bool decimate(const std::vector<DecimatorInput> &surfaces, const std::vector<int32_t> &targets, const DecimatorSettings &settings, DecimatorLevels &r_levels);

} // namespace GardenSceneryKernels
