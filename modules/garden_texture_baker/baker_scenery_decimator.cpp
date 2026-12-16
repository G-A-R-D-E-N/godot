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

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace GardenSceneryKernels {

namespace {

constexpr double MAX_COORDINATE = 1e12;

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

// A map that is walked in insertion order, like a .NET Dictionary nothing was removed from.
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

struct Collapse {
	int u, v, version_u, version_v;
};

// .NET sorts NaN before every number.
bool cost_less(double a, double b) {
	return std::isnan(a) ? !std::isnan(b) : a < b;
}

// .NET PriorityQueue: a four-way heap. Its sift rules decide which of two equal costs leaves first.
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

	Mesh(const std::vector<DecimatorInput> &p_surfaces, const DecimatorSettings &p_settings) :
			surfaces(p_surfaces), settings(p_settings) {
		point_of.resize(surfaces.size());
		weld();
		const size_t n = px.size();
		tris.resize(n);
		q.resize(n);
		point_area.assign(n, 0);
		locked.assign(n, 0);
		dead.assign(n, 0);
		version.assign(n, 0);
		add_triangles();
		add_quadrics();
	}

	void weld() {
		for (const DecimatorInput &s : surfaces) {
			for (int64_t i = 0; i < s.position_count / 3 * 3; i++) {
				if (!std::isfinite(s.positions[i])) {
					return;
				}
			}
		}
		double min_x = DBL_MAX, min_y = DBL_MAX, min_z = DBL_MAX, max_x = -DBL_MAX, max_y = -DBL_MAX, max_z = -DBL_MAX;
		for (const DecimatorInput &s : surfaces) {
			for (int64_t v = 0; v + 2 < s.position_count; v += 3) {
				min_x = std::min(min_x, static_cast<double>(s.positions[v]));
				max_x = std::max(max_x, static_cast<double>(s.positions[v]));
				min_y = std::min(min_y, static_cast<double>(s.positions[v + 1]));
				max_y = std::max(max_y, static_cast<double>(s.positions[v + 1]));
				min_z = std::min(min_z, static_cast<double>(s.positions[v + 2]));
				max_z = std::max(max_z, static_cast<double>(s.positions[v + 2]));
			}
		}
		const double dx = max_x - min_x, dy = max_y - min_y, dz = max_z - min_z;
		const double cell = std::max(std::sqrt(dx * dx + dy * dy + dz * dz) * settings.weld_fraction, settings.weld_metres);
		std::unordered_map<Key3, int, Key3Hash> points;
		for (size_t s = 0; s < surfaces.size(); s++) {
			const float *positions = surfaces[s].positions;
			const int count = static_cast<int>(surfaces[s].position_count / 3);
			point_of[s].resize(count);
			for (int v = 0; v < count; v++) {
				const double x = positions[v * 3], y = positions[v * 3 + 1], z = positions[v * 3 + 2];
				// nearbyint rounds ties to even, as Math.Round does.
				const Key3 key = { static_cast<int64_t>(std::nearbyint((x - min_x) / cell)),
					static_cast<int64_t>(std::nearbyint((y - min_y) / cell)),
					static_cast<int64_t>(std::nearbyint((z - min_z) / cell)) };
				const auto inserted = points.emplace(key, static_cast<int>(px.size()));
				const int p = inserted.first->second;
				if (inserted.second) {
					px.push_back(x);
					py.push_back(y);
					pz.push_back(z);
				}
				point_of[s][v] = p;
				bool added = false;
				verts_at.at({ static_cast<int64_t>(s), p, 0 }, added).push_back(v);
			}
		}
	}

	void add_triangles() {
		for (size_t s = 0; s < surfaces.size(); s++) {
			const int32_t *indices = surfaces[s].indices;
			const uint32_t count = static_cast<uint32_t>(point_of[s].size());
			for (int64_t i = 0; i + 2 < surfaces[s].index_count; i += 3) {
				const int a = indices[i], b = indices[i + 1], c = indices[i + 2];
				if (static_cast<uint32_t>(a) >= count || static_cast<uint32_t>(b) >= count || static_cast<uint32_t>(c) >= count) {
					continue;
				}
				const int pa = point_of[s][a], pb = point_of[s][b], pc = point_of[s][c];
				if (pa == pb || pb == pc || pa == pc) {
					continue;
				}
				const int t = static_cast<int>(tri_alive.size());
				tri_surface.push_back(static_cast<int>(s));
				tri_verts.insert(tri_verts.end(), { a, b, c });
				tri_points.insert(tri_points.end(), { pa, pb, pc });
				tri_alive.push_back(1);
				tris[pa].push_back(t);
				tris[pb].push_back(t);
				tris[pc].push_back(t);
				double nx, ny, nz, area;
				const bool valid = normal(pa, pb, pc, nx, ny, nz, area);
				in_normal.insert(in_normal.end(), { valid ? nx : std::numeric_limits<double>::quiet_NaN(), ny, nz });
				point_area[pa] += area;
				point_area[pb] += area;
				point_area[pc] += area;
			}
		}
		alive = static_cast<int>(tri_alive.size());
	}

	void add_quadrics() {
		struct Edge {
			int count = 0, triangle = 0;
		};
		OrderedMap<Edge> edges;
		for (int t = 0; t < static_cast<int>(tri_alive.size()); t++) {
			const int a = tri_points[t * 3], b = tri_points[t * 3 + 1], c = tri_points[t * 3 + 2];
			double nx, ny, nz, area;
			if (!normal(a, b, c, nx, ny, nz, area)) {
				continue;
			}
			const double d = -(nx * px[a] + ny * py[a] + nz * pz[a]);
			q[a].add_plane(nx, ny, nz, d, area);
			q[b].add_plane(nx, ny, nz, d, area);
			q[c].add_plane(nx, ny, nz, d, area);
			for (int k = 0; k < 3; k++) {
				const int u = tri_points[t * 3 + k], v = tri_points[t * 3 + (k + 1) % 3];
				bool added = false;
				Edge &edge = edges.at({ tri_surface[t], std::min(u, v), std::max(u, v) }, added);
				if (added) {
					edge.triangle = t;
				}
				edge.count++;
			}
		}
		for (const auto &entry : edges.entries) {
			if (entry.second.count != 1) {
				continue;
			}
			const int t = entry.second.triangle;
			const int u = static_cast<int>(entry.first.b), v = static_cast<int>(entry.first.c);
			if (surfaces[entry.first.a].lock_border) {
				locked[u] = locked[v] = 1;
			}
			double nx, ny, nz, area;
			if (!normal(tri_points[t * 3], tri_points[t * 3 + 1], tri_points[t * 3 + 2], nx, ny, nz, area)) {
				continue;
			}
			const double ex = px[v] - px[u], ey = py[v] - py[u], ez = pz[v] - pz[u];
			double bx = ey * nz - ez * ny, by = ez * nx - ex * nz, bz = ex * ny - ey * nx;
			const double length = std::sqrt(bx * bx + by * by + bz * bz);
			if (length <= 0) {
				continue;
			}
			bx /= length;
			by /= length;
			bz /= length;
			const double d = -(bx * px[u] + by * py[u] + bz * pz[u]);
			const double w = settings.border_weight * (ex * ex + ey * ey + ez * ez);
			q[u].add_plane(bx, by, bz, d, w);
			q[v].add_plane(bx, by, bz, d, w);
		}
	}

	bool normal(int a, int b, int c, double &nx, double &ny, double &nz, double &area) const {
		const double ux = px[b] - px[a], uy = py[b] - py[a], uz = pz[b] - pz[a];
		const double vx = px[c] - px[a], vy = py[c] - py[a], vz = pz[c] - pz[a];
		nx = uy * vz - uz * vy;
		ny = uz * vx - ux * vz;
		nz = ux * vy - uy * vx;
		const double length = std::sqrt(nx * nx + ny * ny + nz * nz);
		area = 0.5 * length;
		const double uu = ux * ux + uy * uy + uz * uz, vv = vx * vx + vy * vy + vz * vz;
		if (length * length <= 1e-24 * uu * vv) {
			return false;
		}
		nx /= length;
		ny /= length;
		nz /= length;
		return true;
	}

	bool has(int t, int p) const {
		return tri_points[t * 3] == p || tri_points[t * 3 + 1] == p || tri_points[t * 3 + 2] == p;
	}

	void others(int t, int p, int &r_next, int &r_prev) const {
		const int k = tri_points[t * 3] == p ? 0 : (tri_points[t * 3 + 1] == p ? 1 : 2);
		r_next = tri_points[t * 3 + (k + 1) % 3];
		r_prev = tri_points[t * 3 + (k + 2) % 3];
	}

	int partner(int surface, int vertex, int u, int v) {
		const std::vector<int> *candidates = verts_at.find({ surface, v, 0 });
		if (!candidates) {
			return -1;
		}
		if (candidates->size() == 1) {
			return (*candidates)[0];
		}
		for (const int t : tris[u]) {
			if (!tri_alive[t] || tri_surface[t] != surface) {
				continue;
			}
			int at = -1, other = -1;
			for (int c = 0; c < 3; c++) {
				if (tri_verts[t * 3 + c] == vertex && tri_points[t * 3 + c] == u) {
					at = c;
				} else if (tri_points[t * 3 + c] == v) {
					other = tri_verts[t * 3 + c];
				}
			}
			if (at >= 0 && other >= 0) {
				return other;
			}
		}
		const DecimatorInput &source = surfaces[surface];
		const float *normals = source.normals;
		const int64_t normal_count = source.normal_count;
		if (source.uv_count >= (static_cast<int64_t>(vertex) + 1) * 2) {
			return nearest_uv(*candidates, source, vertex);
		}
		int best = (*candidates)[0];
		if (normal_count < (static_cast<int64_t>(vertex) + 1) * 3) {
			return best;
		}
		double best_dot = -std::numeric_limits<double>::infinity();
		for (const int c : *candidates) {
			if (normal_count < (static_cast<int64_t>(c) + 1) * 3) {
				continue;
			}
			// Summed in float, as the C# expression is.
			const float sum = normals[c * 3] * normals[vertex * 3] + normals[c * 3 + 1] * normals[vertex * 3 + 1] + normals[c * 3 + 2] * normals[vertex * 3 + 2];
			const double dot = sum;
			if (dot > best_dot) {
				best_dot = dot;
				best = c;
			}
		}
		return best;
	}

	static int nearest_uv(const std::vector<int> &candidates, const DecimatorInput &source, int vertex) {
		const float *uvs = source.uvs;
		const float *normals = source.normals;
		int best = -1;
		double best_uv = std::numeric_limits<double>::infinity(), best_dot = -std::numeric_limits<double>::infinity();
		for (const int c : candidates) {
			if (source.uv_count < (static_cast<int64_t>(c) + 1) * 2) {
				continue;
			}
			const float du_single = uvs[c * 2] - uvs[vertex * 2], dv_single = uvs[c * 2 + 1] - uvs[vertex * 2 + 1];
			const double du = du_single, dv = dv_single;
			const double uv = du * du + dv * dv;
			float sum = 0;
			if (source.normal_count >= (static_cast<int64_t>(std::max(c, vertex)) + 1) * 3) {
				sum = normals[c * 3] * normals[vertex * 3] + normals[c * 3 + 1] * normals[vertex * 3 + 1] + normals[c * 3 + 2] * normals[vertex * 3 + 2];
			}
			const double dot = sum;
			if (best < 0 || uv < best_uv || (uv == best_uv && dot > best_dot)) {
				best = c;
				best_uv = uv;
				best_dot = dot;
			}
		}
		return best < 0 ? candidates[0] : best;
	}

	bool flips(int t, int corner, int v) const {
		int a = tri_points[t * 3], b = tri_points[t * 3 + 1], c = tri_points[t * 3 + 2];
		double ox, oy, oz, nx, ny, nz, area;
		const bool current = normal(a, b, c, ox, oy, oz, area);
		if (corner == 0) {
			a = v;
		} else if (corner == 1) {
			b = v;
		} else {
			c = v;
		}
		if (a == b || b == c || a == c) {
			return true;
		}
		if (!normal(a, b, c, nx, ny, nz, area)) {
			return true;
		}
		if (current && ox * nx + oy * ny + oz * nz < settings.min_facing) {
			return true;
		}
		const double ix = in_normal[t * 3], iy = in_normal[t * 3 + 1], iz = in_normal[t * 3 + 2];
		return !std::isnan(ix) && ix * nx + iy * ny + iz * nz < settings.min_facing;
	}

	std::vector<std::vector<int32_t>> snapshot() const {
		std::vector<std::vector<int32_t>> lists(surfaces.size());
		for (size_t t = 0; t < tri_alive.size(); t++) {
			if (tri_alive[t]) {
				std::vector<int32_t> &list = lists[tri_surface[t]];
				list.insert(list.end(), { tri_verts[t * 3], tri_verts[t * 3 + 1], tri_verts[t * 3 + 2] });
			}
		}
		return lists;
	}
};

// MeshDecimatorFoldCheck.cs.
struct FoldCheck {
	OrderedMap<double> folded;
	std::vector<Facet> dying, fan;
	std::vector<Arrival> arrivals;
	std::unordered_set<int> killed;

	static Facet face(const Mesh &mesh, int t, int from = -1, int to = -1) {
		int a = mesh.tri_points[t * 3], b = mesh.tri_points[t * 3 + 1], c = mesh.tri_points[t * 3 + 2];
		if (a == from) {
			a = to;
		} else if (b == from) {
			b = to;
		} else if (c == from) {
			c = to;
		}
		Facet f;
		f.id = t;
		f.valid = mesh.normal(a, b, c, f.nx, f.ny, f.nz, f.area);
		return f;
	}

	static bool facing(const Mesh &mesh, const Facet &a, const Facet &b) {
		return a.valid && b.valid && a.nx * b.nx + a.ny * b.ny + a.nz * b.nz <= -mesh.settings.fold_dot;
	}

	void fold(const Facet &a, const Facet &b) {
		bool added = false;
		folded.at({ a.id, 0, 0 }, added) = a.area;
		folded.at({ b.id, 0, 0 }, added) = b.area;
	}

	static bool knife_across(const Mesh &mesh, int t, const Facet &seen, int u, int w) {
		for (const int z : mesh.tris[u]) {
			if (z != t && mesh.tri_alive[z] && mesh.has(z, w) && facing(mesh, seen, face(mesh, z))) {
				return true;
			}
		}
		return false;
	}

	double folded_area(const Mesh &mesh, int u, int v, const std::vector<Moved> &moved) {
		folded.clear();
		dying.clear();
		fan.clear();
		arrivals.clear();
		killed.clear();

		for (const int t : mesh.tris[u]) {
			if (mesh.tri_alive[t] && mesh.has(t, v)) {
				dying.push_back(face(mesh, t));
			}
		}
		for (const int t : mesh.tris[v]) {
			if (mesh.tri_alive[t] && !mesh.has(t, u)) {
				fan.push_back(face(mesh, t));
			}
		}

		for (const Moved &m : moved) {
			Arrival a;
			a.before = face(mesh, m.triangle);
			a.after = face(mesh, m.triangle, u, v);
			a.next = mesh.tri_points[m.triangle * 3 + (m.corner + 1) % 3];
			a.prev = mesh.tri_points[m.triangle * 3 + (m.corner + 2) % 3];
			int twin = -1;
			for (int f = 0; f < static_cast<int>(fan.size()); f++) {
				if (mesh.has(fan[f].id, a.next) && mesh.has(fan[f].id, a.prev)) {
					twin = f;
				}
			}
			if (twin >= 0) {
				a.gone = true;
				int next, prev;
				mesh.others(fan[twin].id, v, next, prev);
				if (next != a.next) {
					fold(a.after, fan[twin]);
					killed.insert(fan[twin].id);
				}
			} else {
				a.old_knife_next = knife_across(mesh, m.triangle, a.before, u, a.next);
				a.old_knife_prev = knife_across(mesh, m.triangle, a.before, u, a.prev);
			}
			arrivals.push_back(a);
		}

		for (size_t i = 0; i < arrivals.size(); i++) {
			const Arrival &a = arrivals[i];
			if (a.gone) {
				continue;
			}
			for (const Facet &f : fan) {
				const bool fresh = (mesh.has(f.id, a.next) && !a.old_knife_next) || (mesh.has(f.id, a.prev) && !a.old_knife_prev);
				if (fresh && facing(mesh, a.after, f)) {
					fold(a.after, f);
				}
			}
			for (size_t j = i + 1; j < arrivals.size(); j++) {
				const Arrival &b = arrivals[j];
				if (b.gone) {
					continue;
				}
				const bool adjacent = a.next == b.next || a.next == b.prev || a.prev == b.next || a.prev == b.prev;
				if (adjacent && facing(mesh, a.after, b.after) && !facing(mesh, a.before, b.before)) {
					fold(a.after, b.after);
				}
			}
			for (const int t : mesh.tris[a.next]) {
				if (!mesh.tri_alive[t] || t == a.before.id || !mesh.has(t, a.prev) || mesh.has(t, u) || mesh.has(t, v)) {
					continue;
				}
				const Facet far_face = face(mesh, t);
				if (facing(mesh, a.after, far_face) && !facing(mesh, a.before, far_face)) {
					fold(a.after, far_face);
				}
			}
		}

		bool survivors = false;
		for (const Arrival &a : arrivals) {
			survivors |= !a.gone;
		}
		for (const Facet &f : fan) {
			survivors |= killed.count(f.id) == 0;
		}
		if (!survivors) {
			for (size_t i = 0; i < dying.size(); i++) {
				for (size_t j = i + 1; j < dying.size(); j++) {
					if (facing(mesh, dying[i], dying[j])) {
						fold(dying[i], dying[j]);
					}
				}
			}
		}

		double sum = 0;
		for (const auto &entry : folded.entries) {
			sum += entry.second;
		}
		return 0.5 * sum;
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
	// Insertion order is push order, which breaks ties between equal costs.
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
		// Math.Max keeps a NaN.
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

	Attempt try_collapse(int u, int v, double priority, double &r_floor) {
		if (mesh.locked[u]) {
			return REFUSED;
		}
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
				return REFUSED;
			}
			moved.push_back({ t, corner, partner });
		}
		if (!shared) {
			return REFUSED;
		}
		if (mesh.settings.fold_weight > 0) {
			const double area = fold_check.folded_area(mesh, u, v, moved);
			r_floor = mesh.settings.fold_weight * area * (mesh.point_area[u] + mesh.point_area[v]);
			if (r_floor > priority) {
				return DEFERRED;
			}
		}
		for (const int t : mesh.tris[u]) {
			if (mesh.tri_alive[t] && mesh.has(t, v)) {
				kill(t);
			}
		}
		existing.clear();
		for (const int t : mesh.tris[v]) {
			if (!mesh.tri_alive[t]) {
				continue;
			}
			int next, prev;
			mesh.others(t, v, next, prev);
			existing[{ std::min(next, prev), std::max(next, prev), 0 }] = t;
		}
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
		mesh.q[v].add(mesh.q[u]);
		mesh.point_area[v] += mesh.point_area[u];
		mesh.dead[u] = 1;
		mesh.tris[u].clear();
		mesh.version[v]++;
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
		r_levels.push_back(runner.mesh.snapshot());
		while (next < targets.size() && runner.mesh.alive <= targets[next]) {
			next++;
		}
	}
	return true;
}

} // namespace GardenSceneryKernels
