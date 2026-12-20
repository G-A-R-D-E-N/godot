/**************************************************************************/
/*  baker_air_pockets_internal.h                                          */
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

#include "baker_air_pockets_core.h"

namespace GardenBaker {
namespace apocket {

struct Region {
	std::vector<int32_t> core;
	bool open = false;
};

struct Finder {
	const Params &params;
	const GroundGrid &ground;
	const ParallelFor &parallel;
	double h = 0.0;
	int nx = 1;
	int ny = 1;
	int nz = 1;
	int radius = 1;
	int radius_y = 1;

	Finder(const Params &p_params, const GroundGrid &p_ground, const ParallelFor &p_parallel) :
			params(p_params), ground(p_ground), parallel(p_parallel) {}

	int64_t index(int p_x, int p_y, int p_z) const { return (static_cast<int64_t>(p_z) * ny + p_y) * nx + p_x; }

	void run(int64_t p_count, bool p_allow, const std::function<void(int64_t)> &p_body) const {
		if (parallel && p_allow && p_count > 1) {
			parallel(p_count, p_body);
			return;
		}
		for (int64_t i = 0; i < p_count; i++) {
			p_body(i);
		}
	}

	double core_volume(int64_t p_count) const { return static_cast<double>(p_count) * h * h * h; }
};

void voxelize(const Finder &p_f, const std::vector<Vec3f> &p_corners, const Vec3f &p_min, std::vector<uint8_t> &r_cells);
void fill_ground(const Finder &p_f, const Vec3f &p_min, std::vector<uint8_t> &r_cells);
void dilate(const Finder &p_f, std::vector<uint8_t> &r_cells);
void fit_regions(const Finder &p_f, const std::vector<Region> &p_regions, const SceneInput &p_scene, std::vector<Pocket> &r_pockets);

} // namespace apocket
} // namespace GardenBaker
