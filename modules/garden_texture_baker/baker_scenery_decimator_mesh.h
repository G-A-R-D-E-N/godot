/**************************************************************************/
/*  baker_scenery_decimator_mesh.h                                        */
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

#include "baker_scenery_decimator_types.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace GardenSceneryKernels {

namespace Decimation {

struct Key3 {
	int64_t a, b, c;
	bool operator==(const Key3 &o) const { return a == o.a && b == o.b && c == o.c; }
};

struct Key3Hash {
	size_t operator()(const Key3 &k) const {
		uint64_t h = static_cast<uint64_t>(k.a) * 0x9E3779B97F4A7C15ull;
		h = (h ^ static_cast<uint64_t>(k.b)) * 0xC2B2AE3D27D4EB4Full;
		h = (h ^ static_cast<uint64_t>(k.c)) * 0x165667B19E3779F9ull;
		return static_cast<size_t>(h ^ (h >> 29));
	}
};

template <class Value>
struct OrderedMap {
	std::unordered_map<Key3, size_t, Key3Hash> index;
	std::vector<std::pair<Key3, Value>> entries;

	void clear() {
		index.clear();
		entries.clear();
	}
	Value *find(const Key3 &key) {
		const auto found = index.find(key);
		return found == index.end() ? nullptr : &entries[found->second].second;
	}
	Value &at(const Key3 &key, bool &r_added) {
		const auto inserted = index.emplace(key, entries.size());
		r_added = inserted.second;
		if (r_added) {
			entries.push_back({ key, Value() });
		}
		return entries[inserted.first->second].second;
	}
};

struct Quadric {
	double a = 0, b = 0, c = 0, d = 0, e = 0, f = 0, g = 0, h = 0, i = 0, j = 0;

	void add_plane(double nx, double ny, double nz, double offset, double w) {
		a += w * nx * nx;
		b += w * nx * ny;
		c += w * nx * nz;
		d += w * nx * offset;
		e += w * ny * ny;
		f += w * ny * nz;
		g += w * ny * offset;
		h += w * nz * nz;
		i += w * nz * offset;
		j += w * offset * offset;
	}
	void add(const Quadric &q) {
		a += q.a;
		b += q.b;
		c += q.c;
		d += q.d;
		e += q.e;
		f += q.f;
		g += q.g;
		h += q.h;
		i += q.i;
		j += q.j;
	}
	double at(double x, double y, double z) const {
		return a * x * x + 2 * b * x * y + 2 * c * x * z + 2 * d * x + e * y * y + 2 * f * y * z + 2 * g * y + h * z * z + 2 * i * z + j;
	}
};

struct Facet {
	int id;
	bool valid;
	double nx, ny, nz, area;
};

struct Arrival {
	Facet before, after;
	int next = 0, prev = 0;
	bool gone = false, old_knife_next = false, old_knife_prev = false;
};

struct Moved {
	int triangle, corner, vertex;
};

struct Mesh {
	const std::vector<DecimatorInput> &surfaces;
	const DecimatorSettings &settings;
	std::vector<double> px, py, pz, point_area, in_normal;
	std::vector<std::vector<int>> point_of, tris;
	OrderedMap<std::vector<int>> verts_at;
	std::vector<int> tri_surface, tri_verts, tri_points;
	std::vector<char> tri_alive, locked, dead;
	std::vector<Quadric> q;
	std::vector<int> version;
	int alive = 0;
	bool weld_ok = true;

	Mesh(const std::vector<DecimatorInput> &p_surfaces, const DecimatorSettings &p_settings);

	void weld();
	void abandon_weld();
	void add_triangles();
	void add_quadrics();
	bool normal(int a, int b, int c, double &nx, double &ny, double &nz, double &area) const;

	bool has(int t, int p) const {
		return tri_points[t * 3] == p || tri_points[t * 3 + 1] == p || tri_points[t * 3 + 2] == p;
	}

	void others(int t, int p, int &r_next, int &r_prev) const {
		const int k = tri_points[t * 3] == p ? 0 : (tri_points[t * 3 + 1] == p ? 1 : 2);
		r_next = tri_points[t * 3 + (k + 1) % 3];
		r_prev = tri_points[t * 3 + (k + 2) % 3];
	}

	int partner(int surface, int vertex, int u, int v);
	static int nearest_uv(const std::vector<int> &candidates, const DecimatorInput &source, int vertex);
	bool flips(int t, int corner, int v) const;
	std::vector<std::vector<int32_t>> snapshot() const;
};

struct FoldCheck {
	OrderedMap<double> folded;
	std::vector<Facet> dying, fan;
	std::vector<Arrival> arrivals;
	std::unordered_set<int> killed;

	static Facet face(const Mesh &mesh, int t, int from = -1, int to = -1);
	static bool facing(const Mesh &mesh, const Facet &a, const Facet &b);
	void fold(const Facet &a, const Facet &b);
	static bool knife_across(const Mesh &mesh, int t, const Facet &seen, int u, int w);
	void collect_faces(const Mesh &mesh, int u, int v);
	int find_twin(const Mesh &mesh, const Arrival &a) const;
	void add_arrival(const Mesh &mesh, int u, int v, const Moved &m);
	void fold_with_fan(const Mesh &mesh, const Arrival &a);
	void fold_with_later(const Mesh &mesh, size_t i);
	void fold_with_far(const Mesh &mesh, int u, int v, const Arrival &a);
	void fold_arrival(const Mesh &mesh, int u, int v, size_t i);
	bool has_survivors() const;
	void fold_dying(const Mesh &mesh);
	double folded_area(const Mesh &mesh, int u, int v, const std::vector<Moved> &moved);
};

} // namespace Decimation

} // namespace GardenSceneryKernels
