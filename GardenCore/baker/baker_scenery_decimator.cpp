/**************************************************************************/
/*  baker_scenery_decimator.cpp                                           */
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

#include "baker_scenery_decimator.h"
#include "baker_scenery_decimator_mesh.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace GardenSceneryKernels {

using namespace Decimation;

namespace {

constexpr double MAX_COORDINATE = 1e12;

struct Collapse {
	int u, v, version_u, version_v;
};

bool cost_less(double a, double b) {
	return std::isnan(a) ? !std::isnan(b) : a < b;
}

class Queue {
	std::vector<std::pair<Collapse, double>> nodes;

public:
	void push(const Collapse &element, double priority) {
		size_t at = nodes.size();
		nodes.push_back({ element, priority });
		const std::pair<Collapse, double> node = nodes[at];
		while (at > 0) {
			const size_t parent = (at - 1) >> 2;
			if (!cost_less(node.second, nodes[parent].second)) {
				break;
			}
			nodes[at] = nodes[parent];
			at = parent;
		}
		nodes[at] = node;
	}

	bool pop(Collapse &r_element, double &r_priority) {
		if (nodes.empty()) {
			return false;
		}
		r_element = nodes[0].first;
		r_priority = nodes[0].second;
		const std::pair<Collapse, double> node = nodes.back();
		nodes.pop_back();
		const size_t size = nodes.size();
		if (size == 0) {
			return true;
		}
		size_t at = 0, i;
		while ((i = (at << 2) + 1) < size) {
			size_t smallest = i;
			const size_t end = std::min(i + 4, size);
			while (++i < end) {
				if (cost_less(nodes[i].second, nodes[smallest].second)) {
					smallest = i;
				}
			}
			if (!cost_less(nodes[smallest].second, node.second)) {
				break;
			}
			nodes[at] = nodes[smallest];
			at = smallest;
		}
		nodes[at] = node;
		return true;
	}
};

struct Runner {
	enum Attempt {
		DONE,
		REFUSED,
		DEFERRED
	};

	Mesh mesh;
	Queue queue;
	FoldCheck fold_check;
	std::unordered_set<Key3, Key3Hash> seen;
	std::vector<Moved> moved;
	std::unordered_map<Key3, int, Key3Hash> existing;
	OrderedMap<char> around;
	int collapses = 0;
	int refills = 0;

	Runner(const std::vector<DecimatorInput> &surfaces, const DecimatorSettings &settings) :
			mesh(surfaces, settings) {
		push_all_edges();
	}

	void push_all_edges() {
		seen.clear();
		for (size_t t = 0; t < mesh.tri_alive.size(); t++) {
			if (!mesh.tri_alive[t]) {
				continue;
			}
			for (int c = 0; c < 3; c++) {
				const int a = mesh.tri_points[t * 3 + c], b = mesh.tri_points[t * 3 + (c + 1) % 3];
				if (seen.insert({ std::min(a, b), std::max(a, b), 0 }).second) {
					push(a, b);
				}
			}
		}
	}

	double cost(int u, int v) const {
		Quadric sum = mesh.q[u];
		sum.add(mesh.q[v]);
		const double at = sum.at(mesh.px[v], mesh.py[v], mesh.pz[v]);
		return std::isnan(at) || at > 0 ? at : 0;
	}

	void push(int a, int b) {
		queue.push({ a, b, mesh.version[a], mesh.version[b] }, cost(a, b));
		queue.push({ b, a, mesh.version[b], mesh.version[a] }, cost(b, a));
	}

	bool step() {
		Collapse e;
		double priority;
		while (queue.pop(e, priority)) {
			if (mesh.dead[e.u] || mesh.dead[e.v] || mesh.version[e.u] != e.version_u || mesh.version[e.v] != e.version_v) {
				continue;
			}
			double floor = 0;
			const Attempt attempt = try_collapse(e.u, e.v, priority, floor);
			if (attempt == DEFERRED) {
				queue.push(e, floor);
			}
			if (attempt != DONE) {
				continue;
			}
			collapses++;
			return true;
		}
		return false;
	}

	bool refill() {
		if (collapses == 0 || refills >= mesh.settings.max_refills) {
			return false;
		}
		collapses = 0;
		refills++;
		push_all_edges();
		return true;
	}

	bool collect_moves(int u, int v) {
		moved.clear();
		bool shared = false;
		for (const int t : mesh.tris[u]) {
			if (!mesh.tri_alive[t]) {
				continue;
			}
			int corner = -1;
			bool has_v = false;
			for (int c = 0; c < 3; c++) {
				if (mesh.tri_points[t * 3 + c] == u) {
					corner = c;
				} else if (mesh.tri_points[t * 3 + c] == v) {
					has_v = true;
				}
			}
			if (corner < 0) {
				continue;
			}
			if (has_v) {
				shared = true;
				continue;
			}
			const int partner = mesh.partner(mesh.tri_surface[t], mesh.tri_verts[t * 3 + corner], u, v);
			if (partner < 0 || mesh.flips(t, corner, v)) {
				return false;
			}
			moved.push_back({ t, corner, partner });
		}
		return shared;
	}

	bool should_defer(int u, int v, double priority, double &r_floor) {
		if (mesh.settings.fold_weight > 0) {
			const double area = fold_check.folded_area(mesh, u, v, moved);
			r_floor = mesh.settings.fold_weight * area * (mesh.point_area[u] + mesh.point_area[v]);
			if (r_floor > priority) {
				return true;
			}
		}
		return false;
	}

	void kill_shared(int u, int v) {
		for (const int t : mesh.tris[u]) {
			if (mesh.tri_alive[t] && mesh.has(t, v)) {
				kill(t);
			}
		}
	}

	void index_existing(int v) {
		existing.clear();
		for (const int t : mesh.tris[v]) {
			if (!mesh.tri_alive[t]) {
				continue;
			}
			int next, prev;
			mesh.others(t, v, next, prev);
			existing[{ std::min(next, prev), std::max(next, prev), 0 }] = t;
		}
	}

	void reattach_moved(int v) {
		for (const Moved &m : moved) {
			const int next = mesh.tri_points[m.triangle * 3 + (m.corner + 1) % 3], prev = mesh.tri_points[m.triangle * 3 + (m.corner + 2) % 3];
			const auto twin = existing.find({ std::min(next, prev), std::max(next, prev), 0 });
			if (twin != existing.end() && mesh.tri_alive[twin->second]) {
				int twin_next, twin_prev;
				mesh.others(twin->second, v, twin_next, twin_prev);
				if (twin_next != next) {
					kill(twin->second);
				}
				kill(m.triangle);
				continue;
			}
			mesh.tri_points[m.triangle * 3 + m.corner] = v;
			mesh.tri_verts[m.triangle * 3 + m.corner] = m.vertex;
			mesh.tris[v].push_back(m.triangle);
		}
	}

	void requeue_around(int v) {
		std::vector<int> &live = mesh.tris[v];
		live.erase(std::remove_if(live.begin(), live.end(), [this](int t) { return !mesh.tri_alive[t]; }), live.end());
		around.clear();
		for (const int t : live) {
			for (int c = 0; c < 3; c++) {
				if (mesh.tri_points[t * 3 + c] != v) {
					bool added = false;
					around.at({ mesh.tri_points[t * 3 + c], 0, 0 }, added);
				}
			}
		}
		for (const auto &entry : around.entries) {
			push(v, static_cast<int>(entry.first.a));
		}
	}

	void apply_collapse(int u, int v) {
		kill_shared(u, v);
		index_existing(v);
		reattach_moved(v);
		mesh.q[v].add(mesh.q[u]);
		mesh.point_area[v] += mesh.point_area[u];
		mesh.dead[u] = 1;
		mesh.tris[u].clear();
		mesh.version[v]++;
		requeue_around(v);
	}

	Attempt try_collapse(int u, int v, double priority, double &r_floor) {
		if (mesh.locked[u]) {
			return REFUSED;
		}
		if (!collect_moves(u, v)) {
			return REFUSED;
		}
		if (should_defer(u, v, priority, r_floor)) {
			return DEFERRED;
		}
		apply_collapse(u, v);
		return DONE;
	}

	void kill(int t) {
		if (!mesh.tri_alive[t]) {
			return;
		}
		mesh.tri_alive[t] = 0;
		mesh.alive--;
	}
};

} // namespace

bool decimate(const std::vector<DecimatorInput> &surfaces, const std::vector<int32_t> &targets, const DecimatorSettings &settings, DecimatorLevels &r_levels) {
	r_levels.clear();
	for (const DecimatorInput &s : surfaces) {
		for (int64_t i = 0; i < s.position_count; i++) {
			if (std::isfinite(s.positions[i]) && std::abs(s.positions[i]) > MAX_COORDINATE) {
				return false;
			}
		}
	}
	if (targets.empty()) {
		return true;
	}
	Runner runner(surfaces, settings);
	if (!runner.mesh.weld_ok) {
		return false;
	}
	if (runner.mesh.alive == 0) {
		return true;
	}
	size_t next = 0;
	while (next < targets.size() && runner.mesh.alive <= targets[next]) {
		next++;
	}
	while (next < targets.size()) {
		if (!runner.step()) {
			if (!runner.refill()) {
				break;
			}
			continue;
		}
		if (runner.mesh.alive > targets[next]) {
			continue;
		}
		while (next < targets.size() && runner.mesh.alive <= targets[next]) {
			r_levels.push_back(runner.mesh.snapshot());
			next++;
		}
	}
	return true;
}

} // namespace GardenSceneryKernels
