/**************************************************************************/
/*  test_garden_land_repair.h                                             */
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

#include "tests/test_macros.h"

#include "GardenCore/baker/baker_land_repair.h"

#include <cmath>
#include <map>
#include <utility>
#include <vector>

namespace TestGardenLandRepair {

constexpr int V = GardenBaker::LAND_VERTS;
constexpr int BREAK_ROW = 16;
constexpr float SEA_FLOOR = -352.0f;
constexpr float STEP = GardenBaker::LAND_HEIGHT_SCALE;

using CellMap = std::map<std::pair<int, int>, std::vector<float>>;

static double north_slope(double p_x, double p_y) {
	return 26000 - p_y * 2.2 + 300 * std::sin(p_x / 1900.0);
}

static std::vector<float> cell_heights(int p_gx, int p_gy, bool p_sea) {
	std::vector<float> h(V * V);
	for (int y = 0; y < V; y++) {
		for (int x = 0; x < V; x++) {
			double v = north_slope(p_gx * 4096.0 + x * 128.0, p_gy * 4096.0 + y * 128.0);
			h[y * V + x] = p_sea ? SEA_FLOOR : float(std::nearbyint(v / 8) * 8);
		}
	}
	return h;
}

static std::vector<float> cut_off(std::vector<float> p_h, int p_run, int p_landing) {
	const int r = BREAK_ROW;
	p_h[r * V] = p_h[(r - 1) * V] - GardenBaker::LAND_SATURATED_STEP * STEP;
	for (int x = 1; x < V; x++) {
		int step = x < p_run ? -GardenBaker::LAND_SATURATED_STEP : (x == p_run ? p_landing : 0);
		p_h[r * V + x] = p_h[r * V + x - 1] + step * STEP;
	}
	for (int y = r + 1; y < V; y++) {
		for (int x = 0; x < V; x++) {
			p_h[y * V + x] = p_h[r * V];
		}
	}
	return p_h;
}

static CellMap broken_north_edge(int p_width) {
	CellMap cells;
	for (int gy = 0; gy < 3; gy++) {
		for (int gx = 0; gx < p_width; gx++) {
			cells[{ gx, gy }] = cell_heights(gx, gy, false);
		}
	}
	for (int gx = 0; gx < p_width; gx++) {
		cells[{ gx, 3 }] = cell_heights(gx, 3, true);
		cells[{ gx, 2 }] = cut_off(cells[{ gx, 2 }], 6 + gx % 5, -20 - gx);
	}
	return cells;
}

static const std::vector<float> &at(const CellMap &p_cells, int p_gx, int p_gy) {
	return p_cells.at({ p_gx, p_gy });
}

static GardenBaker::LandRepairInput to_input(const CellMap &p_cells) {
	GardenBaker::LandRepairInput input;
	input.default_height = -2048.0f;
	for (const auto &entry : p_cells) {
		input.coords.push_back(entry.first.first);
		input.coords.push_back(entry.first.second);
		input.heights.insert(input.heights.end(), entry.second.begin(), entry.second.end());
	}
	return input;
}

static void apply_repair(CellMap &r_cells, const GardenBaker::LandRepairResult &p_result) {
	for (int c = 0; c < p_result.cells; c++) {
		r_cells[{ p_result.coords[c * 2], p_result.coords[c * 2 + 1] }] =
				std::vector<float>(p_result.heights.begin() + c * V * V, p_result.heights.begin() + (c + 1) * V * V);
	}
}

static int east_seam_mismatches(const CellMap &p_cells) {
	int mismatches = 0;
	for (const auto &entry : p_cells) {
		auto east = p_cells.find({ entry.first.first + 1, entry.first.second });
		if (east == p_cells.end()) {
			continue;
		}
		for (int y = 0; y < V; y++) {
			if (entry.second[y * V + (V - 1)] != east->second[y * V]) {
				mismatches++;
			}
		}
	}
	return mismatches;
}

TEST_CASE("[GardenTextureBaker] Land step reads the LAND deltas") {
	std::vector<float> h(V * V, 0.0f);
	for (int y = 0; y < V; y++) {
		h[y * V] = y * 3 * STEP;
		for (int x = 1; x < V; x++) {
			h[y * V + x] = h[y * V + x - 1] + (x == 5 ? -127 * STEP : 0.0f);
		}
	}
	CHECK(GardenBaker::land_step(h.data(), V) == 3);
	CHECK(GardenBaker::land_step(h.data(), 5) == -127);
	CHECK(GardenBaker::land_step(h.data(), 6) == 0);
}

TEST_CASE("[GardenTextureBaker] Land tail start finds the first cut off step and ignores ordinary cells") {
	CHECK(GardenBaker::land_saturated_tail_start(cut_off(cell_heights(0, 0, false), 8, -44).data()) == BREAK_ROW * V);
	CHECK(GardenBaker::land_saturated_tail_start(cut_off(cell_heights(0, 0, false), 1, -44).data()) == BREAK_ROW * V);
	for (int gx = -2; gx < 2; gx++) {
		CHECK(GardenBaker::land_saturated_tail_start(cell_heights(gx, 3, false).data()) == -1);
	}
	std::vector<float> short_tail = cut_off(cell_heights(0, 0, false), 8, -44);
	short_tail[V * V - 1] += STEP;
	CHECK(GardenBaker::land_saturated_tail_start(short_tail.data()) == -1);
}

TEST_CASE("[GardenTextureBaker] Land repair refills cut off rows without steps or shelves") {
	const int width = 5;
	CellMap cells = broken_north_edge(width);
	const CellMap before = cells;
	CHECK(east_seam_mismatches(cells) > 0);

	GardenBaker::LandRepairResult result;
	CHECK(GardenBaker::land_repair_saturated_tails(to_input(cells), result));
	CHECK(result.cells == width);
	CHECK(result.converged);
	CHECK(result.replaced == width * (V * V - BREAK_ROW * V));
	apply_repair(cells, result);
	CHECK(east_seam_mismatches(cells) == 0);

	for (int gx = 0; gx < width; gx++) {
		const std::vector<float> &h = cells[{ gx, 2 }];
		const std::vector<float> &old = before.at({ gx, 2 });
		for (int k = 0; k < BREAK_ROW * V; k++) {
			CHECK(h[k] == old[k]);
		}
		for (int x = 0; x < V; x++) {
			CHECK(h[32 * V + x] == SEA_FLOOR);
			for (int y = BREAK_ROW; y < V; y++) {
				CHECK(h[y * V + x] >= SEA_FLOOR - 1);
				CHECK(h[y * V + x] <= h[(y - 1) * V + x] + 1);
			}
		}
		for (int gy : { 0, 1, 3 }) {
			CHECK(at(cells, gx, gy) == at(before, gx, gy));
		}
	}
}

TEST_CASE("[GardenTextureBaker] Land repair follows an intact neighbour across the cut off rows") {
	CellMap cells = broken_north_edge(3);
	cells[{ -1, 2 }] = cell_heights(-1, 2, false);
	cells[{ -1, 3 }] = cell_heights(-1, 3, true);
	const std::vector<float> intact = cells[{ -1, 2 }];

	GardenBaker::LandRepairResult result;
	CHECK(GardenBaker::land_repair_saturated_tails(to_input(cells), result));
	CHECK(result.cells == 3);
	apply_repair(cells, result);
	CHECK(at(cells, -1, 2) == intact);
	for (int y = 0; y < V - 1; y++) {
		CHECK(at(cells, -1, 2)[y * V + (V - 1)] == at(cells, 0, 2)[y * V]);
	}
}

TEST_CASE("[GardenTextureBaker] Land repair leaves cells that meet their neighbours and clean worlds alone") {
	CellMap cliff;
	cliff[{ 0, 2 }] = cut_off(cell_heights(0, 2, false), 8, -44);
	cliff[{ 0, 3 }] = std::vector<float>(V * V, cliff[{ 0, 2 }][V * V - 1]);
	GardenBaker::LandRepairResult result;
	CHECK(GardenBaker::land_repair_saturated_tails(to_input(cliff), result));
	CHECK(result.cells == 0);
	CHECK(result.heights.empty());

	CellMap clean;
	for (int gy = 0; gy < 3; gy++) {
		clean[{ 0, gy }] = cell_heights(0, gy, false);
	}
	CHECK(GardenBaker::land_repair_saturated_tails(to_input(clean), result));
	CHECK(result.cells == 0);
}

TEST_CASE("[GardenTextureBaker] Land repair reports when it stops before settling and rejects mismatched sizes") {
	GardenBaker::LandRepairInput input = to_input(broken_north_edge(2));
	input.max_iterations = 1;
	GardenBaker::LandRepairResult result;
	CHECK(GardenBaker::land_repair_saturated_tails(input, result));
	CHECK(result.cells == 2);
	CHECK(result.iterations == 1);
	CHECK(!result.converged);

	input.heights.pop_back();
	CHECK(!GardenBaker::land_repair_saturated_tails(input, result));
}

} // namespace TestGardenLandRepair
