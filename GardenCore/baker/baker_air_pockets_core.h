/**************************************************************************/
/*  baker_air_pockets_core.h                                              */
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

#include "baker_ground_occlusion_internal.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace GardenBaker {
namespace apocket {

using gocc_detail::Vec3f;

constexpr double k_surface_skip = 0.02;
constexpr double k_min_blend = 0.05;
constexpr double k_max_blend = 0.5;
constexpr double k_max_wall_thickness = 0.6;
constexpr double k_max_wall_search = 1.0;
constexpr double k_wall_hit_fraction = 0.4;
constexpr int k_min_wall_faces = 4;
constexpr double k_default_wall_thickness = 0.1;
constexpr int k_closure_rays = 96;
constexpr double k_closure_reach = 2.0;
constexpr double k_wall_normal_tilt = 0.2;
constexpr int k_max_alpha_layers = 6;
constexpr float k_alpha_skip = 1e-3f;
constexpr int k_parallel_tri_threshold = 256;
constexpr int k_parallel_line_threshold = 256;

constexpr uint8_t k_solid = 1;
constexpr uint8_t k_closed = 2;
constexpr uint8_t k_outside_closed = 4;
constexpr uint8_t k_outside_open = 8;
constexpr uint8_t k_visited = 16;

struct Params {
	double cell_size = 0.25;
	double opening_size = 1.5;
	double vertical_opening_size = 0.5;
	double min_volume = 8.0;
	double min_core_volume = 1.5;
	double min_height = 1.8;
	double min_width = 1.5;
	bool has_blend_override = false;
	double blend_override = 0.0;
	double min_closure = 0.75;
	double min_wall_agreement = 0.5;
	int64_t max_cells = 40000000;
	bool keep_cells = false;
};

struct SceneInput {
	std::vector<Vec3f> corners; // 3 vertices per triangle
	std::vector<uint8_t> flags; // empty or one byte per triangle
	std::vector<uint8_t> opacity; // empty or one byte per triangle
	Vec3f min;
	Vec3f max;
};

struct GroundGrid {
	const float *heights = nullptr;
	int quads = 0;
	float step = 0.0f;
	bool enabled() const { return heights != nullptr && quads >= 1; }
	float height_at(float p_x, float p_z) const;
};

struct Pocket {
	Vec3f center;
	Vec3f axis_x;
	Vec3f axis_z;
	Vec3f size;
	double blend = 0.0;
	double air_volume = 0.0;
	double fill = 0.0;
	bool open = false;
	int wall_faces = 0;
	double closure = 1.0;
};

struct Result {
	std::vector<Pocket> pockets;
	std::vector<uint8_t> cells;
	int nx = 0;
	int ny = 0;
	int nz = 0;
	int radius = 0;
	int radius_y = 0;
	double used_cell_size = 0.0;
	int64_t region_count = 0;
};

using ParallelFor = std::function<void(int64_t, const std::function<void(int64_t)> &)>;

bool triangle_box_overlap(const Vec3f &p_center, const Vec3f &p_half, const Vec3f &p_a, const Vec3f &p_b, const Vec3f &p_c);

bool find_air_pockets(const SceneInput &p_scene, const Params &p_params, const GroundGrid &p_ground, const ParallelFor &p_parallel, Result &r_result);

} // namespace apocket
} // namespace GardenBaker
