/**************************************************************************/
/*  baker_air_pockets_core.cpp                                            */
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

#include "baker_air_pockets_internal.h"

#include <algorithm>
#include <cmath>

namespace GardenBaker {
namespace apocket {

using namespace gocc_detail;

float GroundGrid::height_at(float p_x, float p_z) const {
	const float gx = std::clamp(p_x / step, 0.0f, static_cast<float>(quads));
	const float gy = std::clamp(-p_z / step, 0.0f, static_cast<float>(quads));
	const int xi = std::clamp(static_cast<int>(gx), 0, quads - 1);
	const int yi = std::clamp(static_cast<int>(gy), 0, quads - 1);
	const float fx = gx - static_cast<float>(xi);
	const float fy = gy - static_cast<float>(yi);
	const size_t n = static_cast<size_t>(quads) + 1;
	auto at = [&](int p_ix, int p_iy) { return heights[static_cast<size_t>(p_ix) * n + static_cast<size_t>(p_iy)]; };
	float a, b, c, s, t;
	if (fx + fy <= 1.0f) {
		a = at(xi, yi);
		b = at(xi + 1, yi);
		c = at(xi, yi + 1);
		s = fx;
		t = fy;
	} else {
		a = at(xi + 1, yi + 1);
		b = at(xi, yi + 1);
		c = at(xi + 1, yi);
		s = 1.0f - fx;
		t = 1.0f - fy;
	}
	return a + (b - a) * s + (c - a) * t;
}

namespace {

void flood(const Finder &p_f, std::vector<uint8_t> &r_cells, std::vector<int32_t> &r_queue, uint8_t p_wall, uint8_t p_mark) {
	int64_t head = 0;
	int64_t tail = 0;
	const int blocked = p_wall | p_mark;
	const int nx = p_f.nx;
	auto seed = [&](int64_t i) {
		if ((r_cells[static_cast<size_t>(i)] & blocked) != 0) {
			return;
		}
		const int64_t row = i - i % nx;
		while (i > row && (r_cells[static_cast<size_t>(i - 1)] & blocked) == 0) {
			i--;
		}
		r_queue[static_cast<size_t>(tail++)] = static_cast<int32_t>(i);
		do {
			r_cells[static_cast<size_t>(i++)] |= p_mark;
		} while (i < row + nx && (r_cells[static_cast<size_t>(i)] & blocked) == 0);
	};
	for (int z = 0; z < p_f.nz; z++) {
		for (int y = 0; y < p_f.ny; y++) {
			seed(p_f.index(0, y, z));
			seed(p_f.index(nx - 1, y, z));
		}
	}
	for (int z = 0; z < p_f.nz; z++) {
		for (int x = 0; x < nx; x++) {
			seed(p_f.index(x, 0, z));
			seed(p_f.index(x, p_f.ny - 1, z));
		}
	}
	for (int y = 0; y < p_f.ny; y++) {
		for (int x = 0; x < nx; x++) {
			seed(p_f.index(x, y, 0));
			seed(p_f.index(x, y, p_f.nz - 1));
		}
	}
	const int64_t slice = static_cast<int64_t>(nx) * p_f.ny;
	const int64_t total = static_cast<int64_t>(r_cells.size());
	while (head < tail) {
		const int64_t start = r_queue[static_cast<size_t>(head++)];
		const int64_t row = start / nx;
		const int y = static_cast<int>(row % p_f.ny);
		const int64_t end = (row + 1) * nx;
		for (int64_t i = start; i < end && (r_cells[static_cast<size_t>(i)] & p_mark) != 0; i++) {
			if (y > 0) {
				seed(i - nx);
			}
			if (y < p_f.ny - 1) {
				seed(i + nx);
			}
			if (i >= slice) {
				seed(i - slice);
			}
			if (i < total - slice) {
				seed(i + slice);
			}
		}
	}
}

std::vector<Region> find_regions(const Finder &p_f, std::vector<uint8_t> &r_cells, std::vector<int32_t> &r_queue) {
	std::vector<Region> regions;
	int64_t tail = 0;
	const int64_t slice = static_cast<int64_t>(p_f.nx) * p_f.ny;
	const uint8_t skip = k_closed | k_outside_closed | k_visited;
	auto visit = [&](int64_t j) {
		if ((r_cells[static_cast<size_t>(j)] & skip) != 0) {
			return;
		}
		r_cells[static_cast<size_t>(j)] |= k_visited;
		r_queue[static_cast<size_t>(tail++)] = static_cast<int32_t>(j);
	};
	const int64_t total = static_cast<int64_t>(r_cells.size());
	for (int64_t start = 0; start < total; start++) {
		if ((r_cells[static_cast<size_t>(start)] & skip) != 0) {
			continue;
		}
		int64_t head = 0;
		tail = 0;
		bool open = false;
		visit(start);
		while (head < tail) {
			const int64_t i = r_queue[static_cast<size_t>(head++)];
			if ((r_cells[static_cast<size_t>(i)] & k_outside_open) != 0) {
				open = true;
			}
			const int x = static_cast<int>(i % p_f.nx);
			const int y = static_cast<int>(i / p_f.nx % p_f.ny);
			const int z = static_cast<int>(i / slice);
			if (x > 0) {
				visit(i - 1);
			}
			if (x < p_f.nx - 1) {
				visit(i + 1);
			}
			if (y > 0) {
				visit(i - p_f.nx);
			}
			if (y < p_f.ny - 1) {
				visit(i + p_f.nx);
			}
			if (z > 0) {
				visit(i - slice);
			}
			if (z < p_f.nz - 1) {
				visit(i + slice);
			}
		}
		if (p_f.core_volume(tail) < p_f.params.min_core_volume) {
			continue;
		}
		Region region;
		region.core.assign(r_queue.begin(), r_queue.begin() + tail);
		region.open = open;
		regions.push_back(std::move(region));
	}
	return regions;
}

} // namespace

bool find_air_pockets(const SceneInput &p_scene, const Params &p_params, const GroundGrid &p_ground, const ParallelFor &p_parallel, Result &r_result) {
	r_result = Result();
	if (!(p_params.cell_size > 0.0) || !std::isfinite(p_params.cell_size) || !(p_params.opening_size > 0.0) || !(p_params.vertical_opening_size > 0.0)) {
		return false;
	}
	const Vec3f &p_min = p_scene.min;
	const Vec3f extent = Vec3f::vmax(p_scene.max - p_min, { 1e-3f, 1e-3f, 1e-3f });
	if (!extent.is_finite()) {
		return false;
	}
	Finder f(p_params, p_ground, p_parallel);
	double used = p_params.cell_size;
	while (std::ceil(extent.x / used) * std::ceil(extent.y / used) * std::ceil(extent.z / used) > static_cast<double>(p_params.max_cells)) {
		used *= 1.25;
	}
	f.h = used;
	f.nx = std::max(1, static_cast<int>(std::ceil(extent.x / used)));
	f.ny = std::max(1, static_cast<int>(std::ceil(extent.y / used)));
	f.nz = std::max(1, static_cast<int>(std::ceil(extent.z / used)));
	f.radius = std::max(1, static_cast<int>(std::nearbyint(p_params.opening_size / (2.0 * used))));
	f.radius_y = std::max(1, static_cast<int>(std::nearbyint(p_params.vertical_opening_size / (2.0 * used))));
	r_result.nx = f.nx;
	r_result.ny = f.ny;
	r_result.nz = f.nz;
	r_result.radius = f.radius;
	r_result.radius_y = f.radius_y;
	r_result.used_cell_size = used;

	std::vector<uint8_t> cells(static_cast<size_t>(f.nx) * static_cast<size_t>(f.ny) * static_cast<size_t>(f.nz), 0);
	voxelize(f, p_scene.corners, p_min, cells);
	fill_ground(f, p_min, cells);
	dilate(f, cells);
	std::vector<int32_t> queue(cells.size());
	flood(f, cells, queue, k_closed, k_outside_closed);
	flood(f, cells, queue, k_solid, k_outside_open);
	const std::vector<Region> regions = find_regions(f, cells, queue);
	queue = std::vector<int32_t>();
	r_result.region_count = static_cast<int64_t>(regions.size());
	if (p_params.keep_cells) {
		r_result.cells = cells;
	}
	if (regions.empty()) {
		return true;
	}
	fit_regions(f, regions, p_scene, r_result.pockets);
	return true;
}

} // namespace apocket
} // namespace GardenBaker
