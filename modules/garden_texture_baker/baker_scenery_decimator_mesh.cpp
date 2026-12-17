/**************************************************************************/
/*  baker_scenery_decimator_mesh.cpp                                      */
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

#include "baker_scenery_decimator_mesh.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <limits>

namespace GardenSceneryKernels {

namespace Decimation {

Mesh::Mesh(const std::vector<DecimatorInput> &p_surfaces, const DecimatorSettings &p_settings) :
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

namespace {

constexpr double WELD_CELL_LIMIT = 9.0e18;

} // namespace

void Mesh::abandon_weld() {
	// Leave an empty mesh behind: no points, no vertex lists, so no triangle can be built from stale indices.
	weld_ok = false;
	px.clear();
	py.clear();
	pz.clear();
	for (std::vector<int> &p : point_of) {
		p.clear();
	}
	verts_at.clear();
}

void Mesh::weld() {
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
			const double fx = (x - min_x) / cell, fy = (y - min_y) / cell, fz = (z - min_z) / cell;
			// Constraint: the rounded cell index must fit int64_t; NaN and infinity also fail this test.
			if (!(fx < WELD_CELL_LIMIT && fy < WELD_CELL_LIMIT && fz < WELD_CELL_LIMIT)) {
				abandon_weld();
				return;
			}
			const Key3 key = { static_cast<int64_t>(std::nearbyint(fx)),
				static_cast<int64_t>(std::nearbyint(fy)),
				static_cast<int64_t>(std::nearbyint(fz)) };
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

void Mesh::add_triangles() {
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

void Mesh::add_quadrics() {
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

bool Mesh::normal(int a, int b, int c, double &nx, double &ny, double &nz, double &area) const {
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

int Mesh::partner(int surface, int vertex, int u, int v) {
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
		const float sum = normals[c * 3] * normals[vertex * 3] + normals[c * 3 + 1] * normals[vertex * 3 + 1] + normals[c * 3 + 2] * normals[vertex * 3 + 2];
		const double dot = sum;
		if (dot > best_dot) {
			best_dot = dot;
			best = c;
		}
	}
	return best;
}

int Mesh::nearest_uv(const std::vector<int> &candidates, const DecimatorInput &source, int vertex) {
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

bool Mesh::flips(int t, int corner, int v) const {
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

std::vector<std::vector<int32_t>> Mesh::snapshot() const {
	std::vector<std::vector<int32_t>> lists(surfaces.size());
	for (size_t t = 0; t < tri_alive.size(); t++) {
		if (tri_alive[t]) {
			std::vector<int32_t> &list = lists[tri_surface[t]];
			list.insert(list.end(), { tri_verts[t * 3], tri_verts[t * 3 + 1], tri_verts[t * 3 + 2] });
		}
	}
	return lists;
}

Facet FoldCheck::face(const Mesh &mesh, int t, int from, int to) {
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

bool FoldCheck::facing(const Mesh &mesh, const Facet &a, const Facet &b) {
	return a.valid && b.valid && a.nx * b.nx + a.ny * b.ny + a.nz * b.nz <= -mesh.settings.fold_dot;
}

void FoldCheck::fold(const Facet &a, const Facet &b) {
	bool added = false;
	folded.at({ a.id, 0, 0 }, added) = a.area;
	folded.at({ b.id, 0, 0 }, added) = b.area;
}

bool FoldCheck::knife_across(const Mesh &mesh, int t, const Facet &seen, int u, int w) {
	for (const int z : mesh.tris[u]) {
		if (z != t && mesh.tri_alive[z] && mesh.has(z, w) && facing(mesh, seen, face(mesh, z))) {
			return true;
		}
	}
	return false;
}

void FoldCheck::collect_faces(const Mesh &mesh, int u, int v) {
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
}

int FoldCheck::find_twin(const Mesh &mesh, const Arrival &a) const {
	int twin = -1;
	for (int f = 0; f < static_cast<int>(fan.size()); f++) {
		if (mesh.has(fan[f].id, a.next) && mesh.has(fan[f].id, a.prev)) {
			twin = f;
		}
	}
	return twin;
}

void FoldCheck::add_arrival(const Mesh &mesh, int u, int v, const Moved &m) {
	Arrival a;
	a.before = face(mesh, m.triangle);
	a.after = face(mesh, m.triangle, u, v);
	a.next = mesh.tri_points[m.triangle * 3 + (m.corner + 1) % 3];
	a.prev = mesh.tri_points[m.triangle * 3 + (m.corner + 2) % 3];
	const int twin = find_twin(mesh, a);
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

void FoldCheck::fold_with_fan(const Mesh &mesh, const Arrival &a) {
	for (const Facet &f : fan) {
		const bool fresh = (mesh.has(f.id, a.next) && !a.old_knife_next) || (mesh.has(f.id, a.prev) && !a.old_knife_prev);
		if (fresh && facing(mesh, a.after, f)) {
			fold(a.after, f);
		}
	}
}

void FoldCheck::fold_with_later(const Mesh &mesh, size_t i) {
	const Arrival &a = arrivals[i];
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
}

void FoldCheck::fold_with_far(const Mesh &mesh, int u, int v, const Arrival &a) {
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

void FoldCheck::fold_arrival(const Mesh &mesh, int u, int v, size_t i) {
	const Arrival &a = arrivals[i];
	if (a.gone) {
		return;
	}
	fold_with_fan(mesh, a);
	fold_with_later(mesh, i);
	fold_with_far(mesh, u, v, a);
}

bool FoldCheck::has_survivors() const {
	bool survivors = false;
	for (const Arrival &a : arrivals) {
		survivors |= !a.gone;
	}
	for (const Facet &f : fan) {
		survivors |= killed.count(f.id) == 0;
	}
	return survivors;
}

void FoldCheck::fold_dying(const Mesh &mesh) {
	for (size_t i = 0; i < dying.size(); i++) {
		for (size_t j = i + 1; j < dying.size(); j++) {
			if (facing(mesh, dying[i], dying[j])) {
				fold(dying[i], dying[j]);
			}
		}
	}
}

double FoldCheck::folded_area(const Mesh &mesh, int u, int v, const std::vector<Moved> &moved) {
	folded.clear();
	dying.clear();
	fan.clear();
	arrivals.clear();
	killed.clear();

	collect_faces(mesh, u, v);
	for (const Moved &m : moved) {
		add_arrival(mesh, u, v, m);
	}
	for (size_t i = 0; i < arrivals.size(); i++) {
		fold_arrival(mesh, u, v, i);
	}
	if (!has_survivors()) {
		fold_dying(mesh);
	}

	double sum = 0;
	for (const auto &entry : folded.entries) {
		sum += entry.second;
	}
	return 0.5 * sum;
}

} // namespace Decimation

} // namespace GardenSceneryKernels
