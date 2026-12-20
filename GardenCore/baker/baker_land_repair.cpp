/**************************************************************************/
/*  baker_land_repair.cpp                                                 */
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

#include "baker_land_repair.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <unordered_map>
#include <utility>

namespace GardenBaker {

namespace {

constexpr int Q = LAND_QUADS;
constexpr int V = LAND_VERTS;
constexpr int CELL_SAMPLES = V * V;

uint64_t cell_key(int32_t p_x, int32_t p_y) {
	return (static_cast<uint64_t>(static_cast<uint32_t>(p_x)) << 32) | static_cast<uint32_t>(p_y);
}

struct SampleKey {
	int64_t i = 0;
	int64_t j = 0;
	bool operator==(const SampleKey &p_other) const { return i == p_other.i && j == p_other.j; }
};

struct SampleKeyHash {
	std::size_t operator()(const SampleKey &p_key) const {
		uint64_t h = static_cast<uint64_t>(p_key.i) * 0x9E3779B97F4A7C15ULL;
		h ^= static_cast<uint64_t>(p_key.j) + 0x7F4A7C15ULL + (h << 6) + (h >> 2);
		return static_cast<std::size_t>(h);
	}
};

int64_t floor_div(int64_t p_a, int64_t p_b) {
	int64_t q = p_a / p_b;
	if ((p_a % p_b != 0) && ((p_a < 0) != (p_b < 0))) {
		q--;
	}
	return q;
}

// Constraint: NaN propagates like .NET Math.Max, which std::max does not do.
double max_propagating_nan(double p_a, double p_b) {
	if (std::isnan(p_a) || std::isnan(p_b)) {
		return std::numeric_limits<double>::quiet_NaN();
	}
	return p_a > p_b ? p_a : p_b;
}

struct Tails {
	std::vector<std::pair<int32_t, int32_t>> order;
	std::unordered_map<uint64_t, int> start;

	int start_of(int32_t p_x, int32_t p_y) const {
		auto it = start.find(cell_key(p_x, p_y));
		return it == start.end() ? -1 : it->second;
	}
};

class Field {
	const LandRepairInput &input;
	std::unordered_map<uint64_t, std::size_t> slots;

public:
	explicit Field(const LandRepairInput &p_input) :
			input(p_input) {
		for (std::size_t c = 0; c < p_input.coords.size() / 2; c++) {
			slots[cell_key(p_input.coords[c * 2], p_input.coords[c * 2 + 1])] = c;
		}
	}

	const float *cell(int32_t p_x, int32_t p_y) const {
		auto it = slots.find(cell_key(p_x, p_y));
		return it == slots.end() ? nullptr : input.heights.data() + it->second * CELL_SAMPLES;
	}

	std::vector<std::pair<int32_t, int32_t>> sorted_coords() const {
		std::vector<std::pair<int32_t, int32_t>> coords;
		coords.reserve(slots.size());
		for (const auto &entry : slots) {
			coords.emplace_back(input.coords[entry.second * 2], input.coords[entry.second * 2 + 1]);
		}
		std::sort(coords.begin(), coords.end(), [](const std::pair<int32_t, int32_t> &p_a, const std::pair<int32_t, int32_t> &p_b) {
			return p_a.second != p_b.second ? p_a.second < p_b.second : p_a.first < p_b.first;
		});
		return coords;
	}

	bool holds(const Tails &p_broken, int32_t p_cx, int32_t p_cy, int p_lx, int p_ly, float &r_height) const {
		r_height = 0;
		const float *h = cell(p_cx, p_cy);
		if (h == nullptr) {
			return false;
		}
		int k = p_ly * V + p_lx;
		int start = p_broken.start_of(p_cx, p_cy);
		if (start >= 0 && k >= start) {
			return false;
		}
		r_height = h[k];
		return true;
	}

	bool known(const Tails &p_broken, int64_t p_i, int64_t p_j, float &r_height) const {
		int32_t gx = static_cast<int32_t>(floor_div(p_i, Q));
		int32_t gy = static_cast<int32_t>(floor_div(p_j, Q));
		int x = static_cast<int>(p_i - static_cast<int64_t>(gx) * Q);
		int y = static_cast<int>(p_j - static_cast<int64_t>(gy) * Q);
		if (holds(p_broken, gx, gy, x, y, r_height)) {
			return true;
		}
		if (x == 0 && holds(p_broken, gx - 1, gy, Q, y, r_height)) {
			return true;
		}
		if (y == 0 && holds(p_broken, gx, gy - 1, x, Q, r_height)) {
			return true;
		}
		if (x == 0 && y == 0 && holds(p_broken, gx - 1, gy - 1, Q, Q, r_height)) {
			return true;
		}
		r_height = 0;
		return false;
	}
};

struct SeamCopy {
	int d;
	int local;
};

bool misses_its_neighbours(const Field &p_field, const Tails &p_candidates, int32_t p_gx, int32_t p_gy, int p_start) {
	const float *h = p_field.cell(p_gx, p_gy);
	for (int k = p_start; k < CELL_SAMPLES; k++) {
		int lx = k % V, ly = k / V;
		SeamCopy cx[2], cy[2];
		int nx = 1, ny = 1;
		cx[0] = { 0, lx };
		cy[0] = { 0, ly };
		if (lx == 0) {
			cx[1] = { -1, Q };
			nx = 2;
		} else if (lx == Q) {
			cx[0] = { 0, Q };
			cx[1] = { 1, 0 };
			nx = 2;
		}
		if (ly == 0) {
			cy[1] = { -1, Q };
			ny = 2;
		} else if (ly == Q) {
			cy[0] = { 0, Q };
			cy[1] = { 1, 0 };
			ny = 2;
		}
		for (int ix = 0; ix < nx; ix++) {
			for (int iy = 0; iy < ny; iy++) {
				int dx = cx[ix].d, ox = cx[ix].local;
				int dy = cy[iy].d, oy = cy[iy].local;
				const float *other = (dx == 0 && dy == 0) ? nullptr : p_field.cell(p_gx + dx, p_gy + dy);
				if (other == nullptr) {
					continue;
				}
				int o = oy * V + ox;
				int s = p_candidates.start_of(p_gx + dx, p_gy + dy);
				if (s >= 0 && o >= s) {
					continue;
				}
				if (std::fabs(other[o] - h[k]) > LAND_HEIGHT_SCALE) {
					return true;
				}
			}
		}
	}
	return false;
}

Tails find_broken_tails(const Field &p_field) {
	std::vector<std::pair<int32_t, int32_t>> coords = p_field.sorted_coords();
	Tails candidates;
	for (const auto &c : coords) {
		int s = land_saturated_tail_start(p_field.cell(c.first, c.second));
		if (s >= 0) {
			candidates.order.push_back(c);
			candidates.start[cell_key(c.first, c.second)] = s;
		}
	}
	Tails broken;
	for (const auto &c : candidates.order) {
		int s = candidates.start_of(c.first, c.second);
		if (misses_its_neighbours(p_field, candidates, c.first, c.second, s)) {
			broken.order.push_back(c);
			broken.start[cell_key(c.first, c.second)] = s;
		}
	}
	return broken;
}

using UnknownIndex = std::unordered_map<SampleKey, int, SampleKeyHash>;

struct Unknowns {
	UnknownIndex index;
	std::vector<SampleKey> order;
};

Unknowns collect_unknowns(const Field &p_field, const Tails &p_broken) {
	Unknowns unknown;
	for (const auto &c : p_broken.order) {
		int start = p_broken.start_of(c.first, c.second);
		for (int k = start; k < CELL_SAMPLES; k++) {
			SampleKey key{ static_cast<int64_t>(c.first) * Q + k % V, static_cast<int64_t>(c.second) * Q + k / V };
			float ignored;
			if (!p_field.known(p_broken, key.i, key.j, ignored) && unknown.index.emplace(key, static_cast<int>(unknown.order.size())).second) {
				unknown.order.push_back(key);
			}
		}
	}
	return unknown;
}

struct Solved {
	std::vector<double> value;
	int iterations = 0;
	bool converged = false;
};

Solved solve_unknowns(const Field &p_field, const Tails &p_broken, const Unknowns &p_unknown, const LandRepairInput &p_input) {
	static const int NEIGHBOURS[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
	const std::size_t n = p_unknown.order.size();
	Solved out;
	out.value.assign(n, 0.0);
	std::vector<double> fixed_sum(n, 0.0);
	std::vector<int> count(n, 0);
	std::vector<std::vector<int>> links(n);
	double boundary_mean = 0;
	int boundary_count = 0;
	for (std::size_t u = 0; u < n; u++) {
		const SampleKey &at = p_unknown.order[u];
		for (const auto &d : NEIGHBOURS) {
			SampleKey nb{ at.i + d[0], at.j + d[1] };
			auto it = p_unknown.index.find(nb);
			float h;
			if (it != p_unknown.index.end()) {
				links[u].push_back(it->second);
				count[u]++;
			} else if (p_field.known(p_broken, nb.i, nb.j, h)) {
				fixed_sum[u] += h;
				count[u]++;
				boundary_mean += h;
				boundary_count++;
			}
		}
	}
	std::fill(out.value.begin(), out.value.end(), boundary_count > 0 ? boundary_mean / boundary_count : static_cast<double>(p_input.default_height));

	const double omega = 1.8;
	double change = std::numeric_limits<double>::max();
	while (change > p_input.tolerance && out.iterations < p_input.max_iterations && n > 0) {
		change = 0;
		for (std::size_t u = 0; u < n; u++) {
			if (count[u] == 0) {
				continue;
			}
			double sum = fixed_sum[u];
			for (int v : links[u]) {
				sum += out.value[v];
			}
			double next = out.value[u] + omega * (sum / count[u] - out.value[u]);
			change = max_propagating_nan(change, std::fabs(next - out.value[u]));
			out.value[u] = next;
		}
		out.iterations++;
	}
	out.converged = change <= p_input.tolerance || n == 0;
	return out;
}

void apply_repaired_tails(const Field &p_field, const Tails &p_broken, const Unknowns &p_unknown, const Solved &p_solved, LandRepairResult &r_result) {
	r_result.cells = static_cast<int>(p_broken.order.size());
	r_result.solved = static_cast<int>(p_solved.value.size());
	r_result.iterations = p_solved.iterations;
	r_result.converged = p_solved.converged;
	r_result.heights.reserve(p_broken.order.size() * CELL_SAMPLES);
	for (const auto &c : p_broken.order) {
		const int32_t gx = c.first, gy = c.second;
		int start = p_broken.start_of(gx, gy);
		const float *h = p_field.cell(gx, gy);
		std::size_t at = r_result.heights.size();
		r_result.heights.insert(r_result.heights.end(), h, h + CELL_SAMPLES);
		for (int k = start; k < CELL_SAMPLES; k++) {
			int64_t i = static_cast<int64_t>(gx) * Q + k % V, j = static_cast<int64_t>(gy) * Q + k / V;
			float known;
			auto it = p_unknown.index.find(SampleKey{ i, j });
			float next = it != p_unknown.index.end() ? static_cast<float>(p_solved.value[it->second]) : (p_field.known(p_broken, i, j, known) ? known : h[k]);
			float d = std::fabs(next - h[k]);
			if (d > r_result.max_change) {
				r_result.max_change = d;
				r_result.worst_x = gx;
				r_result.worst_y = gy;
			}
			r_result.heights[at + k] = next;
			r_result.replaced++;
		}
		r_result.coords.push_back(gx);
		r_result.coords.push_back(gy);
	}
}

} // namespace

int land_step(const float *p_heights, int p_index) {
	int x = p_index % V;
	float previous = x > 0 ? p_heights[p_index - 1] : p_heights[p_index - V];
	return static_cast<int>(std::nearbyintf((p_heights[p_index] - previous) / LAND_HEIGHT_SCALE));
}

int land_saturated_tail_start(const float *p_heights) {
	int last = CELL_SAMPLES - 1;
	while (last > 0 && land_step(p_heights, last) == 0) {
		last--;
	}
	if (last == 0 || CELL_SAMPLES - 1 - last < V) {
		return -1;
	}
	int start = last;
	while (start > 1 && std::abs(land_step(p_heights, start - 1)) >= LAND_SATURATED_STEP) {
		start--;
	}
	return start == last ? -1 : start;
}

bool land_repair_saturated_tails(const LandRepairInput &p_input, LandRepairResult &r_result) {
	r_result = LandRepairResult();
	if (p_input.coords.size() % 2 != 0 || p_input.heights.size() != (p_input.coords.size() / 2) * CELL_SAMPLES) {
		return false;
	}
	Field field(p_input);
	Tails broken = find_broken_tails(field);
	if (broken.order.empty()) {
		return true;
	}
	Unknowns unknown = collect_unknowns(field, broken);
	Solved solved = solve_unknowns(field, broken, unknown, p_input);
	apply_repaired_tails(field, broken, unknown, solved, r_result);
	return true;
}

} // namespace GardenBaker
