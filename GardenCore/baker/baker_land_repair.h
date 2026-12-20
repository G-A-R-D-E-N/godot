/**************************************************************************/
/*  baker_land_repair.h                                                   */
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

#pragma once

#include <cstdint>
#include <vector>

namespace GardenBaker {

constexpr int LAND_QUADS = 32;
constexpr int LAND_VERTS = LAND_QUADS + 1;
constexpr int LAND_SATURATED_STEP = 127;
constexpr float LAND_HEIGHT_SCALE = 8.0f;
constexpr double LAND_REPAIR_TOLERANCE = 0.01;
constexpr int LAND_REPAIR_MAX_ITERATIONS = 20000;

struct LandRepairInput {
	std::vector<int32_t> coords;
	std::vector<float> heights;
	float default_height = 0.0f;
	double tolerance = LAND_REPAIR_TOLERANCE;
	int max_iterations = LAND_REPAIR_MAX_ITERATIONS;
};

struct LandRepairResult {
	int cells = 0;
	int replaced = 0;
	int solved = 0;
	float max_change = 0.0f;
	int iterations = 0;
	int worst_x = 0;
	int worst_y = 0;
	bool converged = false;
	std::vector<int32_t> coords;
	std::vector<float> heights;
};

int land_step(const float *p_heights, int p_index);
int land_saturated_tail_start(const float *p_heights);
bool land_repair_saturated_tails(const LandRepairInput &p_input, LandRepairResult &r_result);

} // namespace GardenBaker
