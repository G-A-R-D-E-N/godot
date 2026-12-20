/**************************************************************************/
/*  baker_skin_weld_geom.cpp                                              */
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

#include "baker_material_utils_internal.h"

namespace GardenBaker {
namespace mat_utils {
namespace {

constexpr double k_max_quant_val = 4.5e18;
constexpr double k_max_rim_edge_span = 1e7;

bool quantize_coord(double p_v, double p_scale, int64_t &r_out) {
	const double s = p_v * p_scale;
	if (!std::isfinite(s) || std::fabs(s) > k_max_quant_val) {
		return false;
	}
	r_out = static_cast<int64_t>(std::llrint(s));
	return true;
}

void stamp_rim_edge(const double *p_uvs, const Key2 &p_edge, const int32_t p_dims[2], std::vector<double> &r_dist, bool &r_ok) {
	const double x0 = p_uvs[size_t(p_edge[0]) * 2u] * p_dims[0];
	const double y0 = p_uvs[size_t(p_edge[0]) * 2u + 1u] * p_dims[1];
	const double x1 = p_uvs[size_t(p_edge[1]) * 2u] * p_dims[0];
	const double y1 = p_uvs[size_t(p_edge[1]) * 2u + 1u] * p_dims[1];
	const double span = std::max(std::fabs(x1 - x0), std::fabs(y1 - y0));
	if (!std::isfinite(span) || span > k_max_rim_edge_span) {
		r_ok = false;
		return;
	}
	const int steps = std::max(1, static_cast<int>(std::ceil(2.0 * span)));
	for (int k = 0; k <= steps; k++) {
		const double f = static_cast<double>(k) / static_cast<double>(steps);
		const double px = x0 + (x1 - x0) * f;
		const double py = y0 + (y1 - y0) * f;
		if (px >= 0.0 && py >= 0.0 && px <= p_dims[0] && py <= p_dims[1]) {
			const int x = std::min(static_cast<int>(std::floor(px)), p_dims[0] - 1);
			const int y = std::min(static_cast<int>(std::floor(py)), p_dims[1] - 1);
			r_dist[size_t(y) * size_t(p_dims[0]) + size_t(x)] = 0.0;
		}
	}
}

void chamfer_fwd_row(std::vector<double> &r_d, int p_w, int p_y) {
	for (int x = 0; x < p_w; x++) {
		const size_t i = size_t(p_y) * size_t(p_w) + size_t(x);
		double best = x > 0 ? std::min(r_d[i], r_d[i - 1u] + 1.0) : r_d[i];
		if (p_y > 0) {
			best = std::min(best, r_d[i - size_t(p_w)] + 1.0);
			if (x > 0) {
				best = std::min(best, r_d[i - size_t(p_w) - 1u] + k_diag);
			}
			if (x < p_w - 1) {
				best = std::min(best, r_d[i - size_t(p_w) + 1u] + k_diag);
			}
		}
		r_d[i] = best;
	}
}

void chamfer_bwd_row(std::vector<double> &r_d, int p_w, int p_h, int p_y) {
	for (int x = p_w - 1; x >= 0; x--) {
		const size_t i = size_t(p_y) * size_t(p_w) + size_t(x);
		double best = x < p_w - 1 ? std::min(r_d[i], r_d[i + 1u] + 1.0) : r_d[i];
		if (p_y < p_h - 1) {
			best = std::min(best, r_d[i + size_t(p_w)] + 1.0);
			if (x < p_w - 1) {
				best = std::min(best, r_d[i + size_t(p_w) + 1u] + k_diag);
			}
			if (x > 0) {
				best = std::min(best, r_d[i + size_t(p_w) - 1u] + k_diag);
			}
		}
		r_d[i] = best;
	}
}

void register_pos_group(std::vector<int32_t> &r_g, PairGraph &r_pg) {
	std::sort(r_g.begin(), r_g.end());
	r_g.erase(std::unique(r_g.begin(), r_g.end()), r_g.end());
	if (r_g.size() < 2u) {
		return;
	}
	const int32_t gi = static_cast<int32_t>(r_pg.groups.size());
	r_pg.pairs += static_cast<int>(r_g.size() * (r_g.size() - 1u) / 2u);
	for (size_t i = 1; i < r_g.size(); i++) {
		uf_union(r_pg.parent, r_g[0], r_g[i]);
	}
	for (int32_t node : r_g) {
		r_pg.group_of[node] = gi;
		r_pg.nodes[size_t(node)] = 1;
	}
	r_pg.groups.push_back(std::move(r_g));
}

void relax_label_px(std::vector<double> &r_dist, std::vector<int32_t> &r_src, const int32_t p_dims[2], int p_x, int p_y, int p_k) {
	static const int nx[8] = { -1, 0, -1, 1, 1, 0, 1, -1 };
	static const int ny[8] = { 0, -1, -1, -1, 0, 1, 1, 1 };
	static const double nw[8] = { 1, 1, k_diag, k_diag, 1, 1, k_diag, k_diag };
	const int xx = p_x + nx[p_k];
	const int yy = p_y + ny[p_k];
	if (xx < 0 || yy < 0 || xx >= p_dims[0] || yy >= p_dims[1]) {
		return;
	}
	const size_t i = size_t(p_y) * size_t(p_dims[0]) + size_t(p_x);
	const size_t j = size_t(yy) * size_t(p_dims[0]) + size_t(xx);
	if (r_src[j] != 0 && r_dist[j] + nw[p_k] < r_dist[i]) {
		r_dist[i] = r_dist[j] + nw[p_k];
		r_src[i] = r_src[j];
	}
}

void relax_label_pass(std::vector<double> &r_dist, std::vector<int32_t> &r_src, const int32_t p_dims[2], bool p_bwd) {
	const int w = p_dims[0];
	const int h = p_dims[1];
	const int k_start = p_bwd ? 4 : 0;
	for (int ry = 0; ry < h; ry++) {
		const int y = p_bwd ? (h - 1 - ry) : ry;
		for (int rx = 0; rx < w; rx++) {
			const int x = p_bwd ? (w - 1 - rx) : rx;
			for (int k = k_start; k < k_start + 4; k++) {
				relax_label_px(r_dist, r_src, p_dims, x, y, k);
			}
		}
	}
}

bool edge_has_partner(const Key2 &p_e, const BoundaryInfo &p_b, const PairGraph &p_pg) {
	const auto it1 = p_pg.group_of.find(static_cast<int32_t>(p_e[0]));
	const auto it2 = p_pg.group_of.find(static_cast<int32_t>(p_e[1]));
	if (it1 == p_pg.group_of.end() || it2 == p_pg.group_of.end()) {
		return false;
	}
	for (int32_t q1 : p_pg.groups[size_t(it1->second)]) {
		for (int32_t q2 : p_pg.groups[size_t(it2->second)]) {
			if (q1 != q2 && !(q1 == p_e[0] && q2 == p_e[1]) && p_b.edges.count(make_edge_key(q1, q2)) > 0) {
				return true;
			}
		}
	}
	return false;
}

} // namespace

int32_t uf_find(std::vector<int32_t> &r_p, int32_t p_a) {
	while (r_p[size_t(p_a)] != p_a) {
		r_p[size_t(p_a)] = r_p[size_t(r_p[size_t(p_a)])];
		p_a = r_p[size_t(p_a)];
	}
	return p_a;
}

void uf_union(std::vector<int32_t> &r_p, int32_t p_a, int32_t p_b) {
	const int32_t ra = uf_find(r_p, p_a);
	const int32_t rb = uf_find(r_p, p_b);
	if (ra != rb) {
		r_p[size_t(rb)] = ra;
	}
}

Key2 make_edge_key(int32_t p_a, int32_t p_b) {
	return p_a < p_b ? Key2{ p_a, p_b } : Key2{ p_b, p_a };
}

bool build_canonical(const WeldMeshInput &p_mesh, std::vector<int32_t> &r_canon) {
	std::unordered_map<Key5, int32_t, TupleHash<5>> first;
	r_canon.resize(size_t(p_mesh.vert_count));
	for (int v = 0; v < p_mesh.vert_count; v++) {
		Key5 key = {};
		const bool ok = quantize_coord(p_mesh.uvs[size_t(v) * 2u], k_weld_uv_steps, key[0]) &&
				quantize_coord(p_mesh.uvs[size_t(v) * 2u + 1u], k_weld_uv_steps, key[1]) &&
				quantize_coord(p_mesh.positions[size_t(v) * 3u], k_weld_pos_steps, key[2]) &&
				quantize_coord(p_mesh.positions[size_t(v) * 3u + 1u], k_weld_pos_steps, key[3]) &&
				quantize_coord(p_mesh.positions[size_t(v) * 3u + 2u], k_weld_pos_steps, key[4]);
		if (!ok) {
			return false;
		}
		auto it = first.find(key);
		if (it == first.end()) {
			first.emplace(key, v);
			r_canon[size_t(v)] = v;
		} else {
			r_canon[size_t(v)] = it->second;
		}
	}
	return true;
}

std::vector<int32_t> weld_triangles(const WeldMeshInput &p_mesh, const std::vector<int32_t> &p_canon) {
	std::vector<int32_t> out(p_mesh.tris.size());
	for (size_t i = 0; i < p_mesh.tris.size(); i++) {
		out[i] = p_canon[size_t(p_mesh.tris[i])];
	}
	return out;
}

std::vector<int32_t> island_components(const std::vector<int32_t> &p_canon, const std::vector<int32_t> &p_tris, int p_verts) {
	std::vector<int32_t> parent(static_cast<size_t>(p_verts));
	for (int v = 0; v < p_verts; v++) {
		parent[size_t(v)] = v;
	}
	for (size_t t = 0; t + 2 < p_tris.size(); t += 3) {
		const int32_t ra = uf_find(parent, p_canon[size_t(p_tris[t])]);
		parent[size_t(uf_find(parent, p_canon[size_t(p_tris[t + 1])]))] = ra;
		parent[size_t(uf_find(parent, p_canon[size_t(p_tris[t + 2])]))] = ra;
	}
	std::vector<int32_t> comp(static_cast<size_t>(p_verts));
	for (int v = 0; v < p_verts; v++) {
		comp[size_t(v)] = uf_find(parent, v);
	}
	return comp;
}

void rasterize_tri_label(const double *p_uvs, const int32_t *p_t, const int32_t *p_dims, std::vector<int32_t> &r_labels, int32_t p_id) {
	const double x0 = p_uvs[size_t(p_t[0]) * 2u] * p_dims[0];
	const double y0 = p_uvs[size_t(p_t[0]) * 2u + 1u] * p_dims[1];
	const double x1 = p_uvs[size_t(p_t[1]) * 2u] * p_dims[0];
	const double y1 = p_uvs[size_t(p_t[1]) * 2u + 1u] * p_dims[1];
	const double x2 = p_uvs[size_t(p_t[2]) * 2u] * p_dims[0];
	const double y2 = p_uvs[size_t(p_t[2]) * 2u + 1u] * p_dims[1];
	const double area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
	if (std::fabs(area) < 1e-12) {
		return;
	}
	const int x_lo = std::max(0, static_cast<int>(std::floor(std::min({ x0, x1, x2 }))));
	const int x_hi = std::min(p_dims[0] - 1, static_cast<int>(std::ceil(std::max({ x0, x1, x2 }))));
	const int y_lo = std::max(0, static_cast<int>(std::floor(std::min({ y0, y1, y2 }))));
	const int y_hi = std::min(p_dims[1] - 1, static_cast<int>(std::ceil(std::max({ y0, y1, y2 }))));
	for (int y = y_lo; y <= y_hi; y++) {
		for (int x = x_lo; x <= x_hi; x++) {
			const double px = x + 0.5;
			const double py = y + 0.5;
			const double w0 = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) / area;
			const double w1 = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) / area;
			if (w0 >= -1e-9 && w1 >= -1e-9 && (1.0 - w0 - w1) >= -1e-9) {
				r_labels[size_t(y) * size_t(p_dims[0]) + size_t(x)] = p_id;
			}
		}
	}
}

bool compute_coverage(const WeldMeshInput &p_mesh, const std::vector<int32_t> &p_welded, const int32_t p_dims[2], std::vector<double> &r_cov, int &r_islands) {
	std::vector<int32_t> parent(static_cast<size_t>(p_mesh.vert_count));
	for (int v = 0; v < p_mesh.vert_count; v++) {
		parent[size_t(v)] = v;
	}
	for (size_t t = 0; t + 2 < p_welded.size(); t += 3) {
		uf_union(parent, p_welded[t], p_welded[t + 1u]);
		uf_union(parent, p_welded[t], p_welded[t + 2u]);
	}
	std::unordered_map<int32_t, int32_t> ids;
	std::vector<int32_t> inside(size_t(p_dims[0]) * size_t(p_dims[1]), 0);
	for (size_t t = 0; t + 2 < p_welded.size(); t += 3) {
		int32_t &id = ids[uf_find(parent, p_welded[t])];
		if (id == 0) {
			id = static_cast<int32_t>(ids.size());
		}
		rasterize_tri_label(p_mesh.uvs.data(), p_welded.data() + t, p_dims, inside, id);
	}
	r_cov.resize(inside.size());
	for (size_t i = 0; i < inside.size(); i++) {
		r_cov[i] = static_cast<double>(inside[i]);
	}
	r_islands = count_islands(r_cov);
	return true;
}

bool compute_rim_distance(const WeldMeshInput &p_mesh, const std::vector<int32_t> &p_welded, const int32_t p_dims[2], std::vector<double> &r_dist) {
	std::unordered_map<Key2, int, TupleHash<2>> uses;
	for (size_t t = 0; t + 2 < p_welded.size(); t += 3) {
		for (int e = 0; e < 3; e++) {
			uses[make_edge_key(p_welded[t + size_t(e)], p_welded[t + size_t((e + 1) % 3)])]++;
		}
	}
	r_dist.assign(size_t(p_dims[0]) * size_t(p_dims[1]), std::numeric_limits<double>::max());
	bool ok = true;
	for (const auto &kv : uses) {
		if (kv.second == 1) {
			stamp_rim_edge(p_mesh.uvs.data(), kv.first, p_dims, r_dist, ok);
		}
	}
	if (!ok) {
		return false;
	}
	for (int y = 0; y < p_dims[1]; y++) {
		chamfer_fwd_row(r_dist, p_dims[0], y);
	}
	for (int y = p_dims[1] - 1; y >= 0; y--) {
		chamfer_bwd_row(r_dist, p_dims[0], p_dims[1], y);
	}
	return true;
}

int count_islands(const std::vector<double> &p_coverage) {
	std::unordered_set<int32_t> seen;
	for (double c : p_coverage) {
		if (c > 0.0) {
			seen.insert(static_cast<int32_t>(c));
		}
	}
	return static_cast<int>(seen.size());
}

bool build_pair_graph(const WeldMeshInput &p_mesh, PairGraph &r_pg) {
	if (!build_canonical(p_mesh, r_pg.canon)) {
		return false;
	}
	std::unordered_map<Key3, std::vector<int32_t>, TupleHash<3>> by_pos;
	for (int v = 0; v < p_mesh.vert_count; v++) {
		Key3 key = {};
		const bool ok = quantize_coord(p_mesh.positions[size_t(v) * 3u], k_weld_pos_steps, key[0]) &&
				quantize_coord(p_mesh.positions[size_t(v) * 3u + 1u], k_weld_pos_steps, key[1]) &&
				quantize_coord(p_mesh.positions[size_t(v) * 3u + 2u], k_weld_pos_steps, key[2]);
		if (!ok) {
			return false;
		}
		by_pos[key].push_back(r_pg.canon[size_t(v)]);
	}
	r_pg.parent.resize(size_t(p_mesh.vert_count));
	r_pg.nodes.assign(size_t(p_mesh.vert_count), 0);
	for (int v = 0; v < p_mesh.vert_count; v++) {
		r_pg.parent[size_t(v)] = v;
	}
	for (auto &kv : by_pos) {
		register_pos_group(kv.second, r_pg);
	}
	return true;
}

std::vector<int32_t> pad_labels(const std::vector<int32_t> &p_labels, int p_w, int p_h, int p_rings) {
	const size_t n = p_labels.size();
	std::vector<double> dist(n, 0.0);
	std::vector<int32_t> src(n, 0);
	for (size_t i = 0; i < n; i++) {
		if (p_labels[i] > 0) {
			src[i] = p_labels[i];
		} else {
			dist[i] = std::numeric_limits<double>::max();
		}
	}
	const int32_t dims[2] = { p_w, p_h };
	relax_label_pass(dist, src, dims, false);
	relax_label_pass(dist, src, dims, true);
	std::vector<int32_t> out(n, 0);
	for (size_t i = 0; i < n; i++) {
		out[i] = dist[i] <= static_cast<double>(p_rings) ? src[i] : 0;
	}
	return out;
}

BoundaryInfo find_boundary_edges(const std::vector<int32_t> &p_canon, const std::vector<int32_t> &p_tris) {
	std::unordered_map<Key2, std::pair<int, int32_t>, TupleHash<2>> counts;
	for (size_t t = 0; t + 2 < p_tris.size(); t += 3) {
		for (int e = 0; e < 3; e++) {
			const int32_t a = p_canon[size_t(p_tris[t + size_t(e)])];
			const int32_t b = p_canon[size_t(p_tris[t + size_t((e + 1) % 3)])];
			if (a == b) {
				continue;
			}
			auto &slot = counts[make_edge_key(a, b)];
			slot.first++;
			slot.second = static_cast<int32_t>(t / 3u);
		}
	}
	BoundaryInfo out;
	for (const auto &kv : counts) {
		if (kv.second.first == 1) {
			out.edges.insert(kv.first);
			out.edge_tri.emplace(kv.first, kv.second.second);
		}
	}
	return out;
}

std::vector<Key2> find_side_edges(const BoundaryInfo &p_b, const PairGraph &p_pg) {
	std::vector<Key2> sorted(p_b.edges.begin(), p_b.edges.end());
	std::sort(sorted.begin(), sorted.end());
	std::vector<Key2> side;
	for (const Key2 &e : sorted) {
		if (edge_has_partner(e, p_b, p_pg)) {
			side.push_back(e);
		}
	}
	return side;
}

} // namespace mat_utils
} // namespace GardenBaker
