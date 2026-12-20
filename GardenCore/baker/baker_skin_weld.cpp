/**************************************************************************/
/*  baker_skin_weld.cpp                                                   */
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

constexpr double k_cap_floors[7] = { 0.02, 0.02, 0.02, 0.004, 0.003, 0.003, 0.003 };

struct WeldConstraint {
	double u = 0.0;
	double v = 0.0;
	std::array<double, 7> target = {};
	int32_t label = 0;
	double density = 0.0;
};

struct WeldBand {
	std::vector<int32_t> idx;
	std::vector<int32_t> nn;
	std::vector<double> dist;
	std::vector<double> wtex;
};

struct WeldCtx {
	const ScatterGrid &grid;
	const WeldMeshInput &mesh;
	const std::vector<int32_t> &canon;
	const std::vector<int32_t> &comp;
	const std::vector<int32_t> &label_of_root;
	const BoundaryInfo &binfo;
};

using BucketMap = std::unordered_map<Key3, std::vector<int32_t>, TupleHash<3>>;
using TargetMap = std::unordered_map<int32_t, std::array<double, 7>>;

std::vector<double> decode_field7(const ScatterField &p_f, size_t p_n) {
	std::vector<double> f7(p_n * 7u);
	for (size_t i = 0; i < p_n; i++) {
		for (size_t c = 0; c < 3u; c++) {
			f7[i * 7u + c] = std::log(std::max(p_f.sigma[i * 3u + c], k_radius_floor_mm));
			f7[i * 7u + 4u + c] = p_f.linear[i * 3u + c];
		}
		f7[i * 7u + 3u] = p_f.weight[i];
	}
	return f7;
}

void sample_field7(const std::vector<double> &p_f7, int p_w, int p_h, double p_u, double p_v, double r_val[7]) {
	const double x = std::clamp(p_u * p_w - 0.5, 0.0, static_cast<double>(p_w - 1));
	const double y = std::clamp(p_v * p_h - 0.5, 0.0, static_cast<double>(p_h - 1));
	const int x0 = std::min(static_cast<int>(x), std::max(p_w - 2, 0));
	const int y0 = std::min(static_cast<int>(y), std::max(p_h - 2, 0));
	const int x1 = std::min(x0 + 1, p_w - 1);
	const int y1 = std::min(y0 + 1, p_h - 1);
	const double fx = x - x0;
	const double fy = y - y0;
	const size_t i00 = (size_t(y0) * size_t(p_w) + size_t(x0)) * 7u;
	const size_t i01 = (size_t(y0) * size_t(p_w) + size_t(x1)) * 7u;
	const size_t i10 = (size_t(y1) * size_t(p_w) + size_t(x0)) * 7u;
	const size_t i11 = (size_t(y1) * size_t(p_w) + size_t(x1)) * 7u;
	for (size_t c = 0; c < 7u; c++) {
		const double top = p_f7[i00 + c] * (1.0 - fx) + p_f7[i01 + c] * fx;
		const double bot = p_f7[i10 + c] * (1.0 - fx) + p_f7[i11 + c] * fx;
		r_val[c] = top * (1.0 - fy) + bot * fy;
	}
}

double perp_density(const WeldCtx &p_ctx, int32_t p_v1, int32_t p_v2) {
	const double gd = std::max(p_ctx.grid.texels_per_mm, 0.0);
	const auto it = p_ctx.binfo.edge_tri.find(make_edge_key(p_v1, p_v2));
	if (it == p_ctx.binfo.edge_tri.end()) {
		return gd;
	}
	const size_t t = size_t(it->second) * 3u;
	const int32_t a = p_ctx.canon[size_t(p_ctx.mesh.tris[t])];
	const int32_t b = p_ctx.canon[size_t(p_ctx.mesh.tris[t + 1u])];
	const int32_t c = p_ctx.canon[size_t(p_ctx.mesh.tris[t + 2u])];
	const double *p = p_ctx.mesh.positions.data();
	const double bx = (p[size_t(b) * 3u] - p[size_t(a) * 3u]) * 1000.0;
	const double by = (p[size_t(b) * 3u + 1u] - p[size_t(a) * 3u + 1u]) * 1000.0;
	const double bz = (p[size_t(b) * 3u + 2u] - p[size_t(a) * 3u + 2u]) * 1000.0;
	const double cx = (p[size_t(c) * 3u] - p[size_t(a) * 3u]) * 1000.0;
	const double cy = (p[size_t(c) * 3u + 1u] - p[size_t(a) * 3u + 1u]) * 1000.0;
	const double cz = (p[size_t(c) * 3u + 2u] - p[size_t(a) * 3u + 2u]) * 1000.0;
	const double area3 = 0.5 * std::sqrt(sq_d(by * cz - bz * cy) + sq_d(bz * cx - bx * cz) + sq_d(bx * cy - by * cx));
	const double *u = p_ctx.mesh.uvs.data();
	const double ub = (u[size_t(b) * 2u] - u[size_t(a) * 2u]) * p_ctx.grid.w;
	const double vb = (u[size_t(b) * 2u + 1u] - u[size_t(a) * 2u + 1u]) * p_ctx.grid.h;
	const double uc = (u[size_t(c) * 2u] - u[size_t(a) * 2u]) * p_ctx.grid.w;
	const double vc = (u[size_t(c) * 2u + 1u] - u[size_t(a) * 2u + 1u]) * p_ctx.grid.h;
	const double area_u = 0.5 * std::fabs(ub * vc - vb * uc);
	const double e3 = std::sqrt(sq_d(p[size_t(p_v2) * 3u] - p[size_t(p_v1) * 3u]) + sq_d(p[size_t(p_v2) * 3u + 1u] - p[size_t(p_v1) * 3u + 1u]) + sq_d(p[size_t(p_v2) * 3u + 2u] - p[size_t(p_v1) * 3u + 2u])) * 1000.0;
	const double eu = std::sqrt(sq_d((u[size_t(p_v2) * 2u] - u[size_t(p_v1) * 2u]) * p_ctx.grid.w) + sq_d((u[size_t(p_v2) * 2u + 1u] - u[size_t(p_v1) * 2u + 1u]) * p_ctx.grid.h));
	if (area3 < 1e-9 || area_u < 1e-12 || e3 < 1e-9 || eu < 1e-9) {
		return gd;
	}
	return std::clamp((area_u / area3) * (e3 / eu), 0.3 * gd, 3.0 * gd);
}

TargetMap group_targets(PairGraph &r_pg, const WeldMeshInput &p_m, const std::vector<double> &p_f7, const ScatterGrid &p_g) {
	TargetMap sums;
	double val[7] = {};
	for (const auto &group : r_pg.groups) {
		std::array<double, 7> &sum = sums[uf_find(r_pg.parent, group[0])];
		for (int32_t node : group) {
			sample_field7(p_f7, p_g.w, p_g.h, p_m.uvs[size_t(node) * 2u], p_m.uvs[size_t(node) * 2u + 1u], val);
			for (size_t c = 0; c < 7u; c++) {
				sum[c] += val[c];
			}
		}
		for (size_t c = 0; c < 7u; c++) {
			sum[c] /= static_cast<double>(group.size());
		}
	}
	return sums;
}

void append_edge_constraints(const WeldCtx &p_ctx, const TargetMap &p_tgt, PairGraph &r_pg, const Key2 &p_e, double p_spacing, std::vector<WeldConstraint> &r_cons) {
	const int32_t v1 = static_cast<int32_t>(p_e[0]);
	const int32_t v2 = static_cast<int32_t>(p_e[1]);
	const double u1 = p_ctx.mesh.uvs[size_t(v1) * 2u];
	const double w1 = p_ctx.mesh.uvs[size_t(v1) * 2u + 1u];
	const double u2 = p_ctx.mesh.uvs[size_t(v2) * 2u];
	const double w2 = p_ctx.mesh.uvs[size_t(v2) * 2u + 1u];
	const int steps = std::max(1, static_cast<int>(std::ceil(std::sqrt(sq_d((u2 - u1) * p_ctx.grid.w) + sq_d((w2 - w1) * p_ctx.grid.h)) / p_spacing)));
	const auto &t1 = p_tgt.at(uf_find(r_pg.parent, v1));
	const auto &t2 = p_tgt.at(uf_find(r_pg.parent, v2));
	const double dens = perp_density(p_ctx, v1, v2);
	const int32_t lbl = p_ctx.label_of_root[size_t(p_ctx.comp[size_t(v1)])];
	for (int i = 0; i <= steps; i++) {
		const double f = static_cast<double>(i) / static_cast<double>(steps);
		WeldConstraint con{ u1 + (u2 - u1) * f, w1 + (w2 - w1) * f, {}, lbl, dens };
		for (size_t c = 0; c < 7u; c++) {
			con.target[c] = t1[c] * (1.0 - f) + t2[c] * f;
		}
		r_cons.push_back(con);
	}
}

void build_constraints(const WeldCtx &p_ctx, PairGraph &r_pg, const std::vector<Key2> &p_side, const std::vector<double> &p_f7, double p_spacing, std::vector<WeldConstraint> &r_cons) {
	const TargetMap targets = group_targets(r_pg, p_ctx.mesh, p_f7, p_ctx.grid);
	std::vector<uint8_t> in_side(size_t(p_ctx.mesh.vert_count), 0);
	for (const Key2 &e : p_side) {
		in_side[size_t(e[0])] = 1;
		in_side[size_t(e[1])] = 1;
		append_edge_constraints(p_ctx, targets, r_pg, e, p_spacing, r_cons);
	}
	for (int v = 0; v < p_ctx.mesh.vert_count; v++) {
		if (!r_pg.nodes[size_t(v)] || in_side[size_t(v)]) {
			continue;
		}
		const int32_t lbl = p_ctx.label_of_root[size_t(p_ctx.comp[size_t(v)])];
		if (lbl != 0) {
			r_cons.push_back({ p_ctx.mesh.uvs[size_t(v) * 2u], p_ctx.mesh.uvs[size_t(v) * 2u + 1u], targets.at(uf_find(r_pg.parent, v)), lbl, std::max(p_ctx.grid.texels_per_mm, 0.0) });
		}
	}
}

int32_t nearest_constraint(const BucketMap &p_buckets, const std::vector<WeldConstraint> &p_cons, const ScatterGrid &p_g, const Key3 &p_cell, const double p_px[2], double &r_d2) {
	int32_t best = -1;
	r_d2 = std::numeric_limits<double>::max();
	for (int t = 0; t < 9; t++) {
		const auto it = p_buckets.find(Key3{ p_cell[0], p_cell[1] + t % 3 - 1, p_cell[2] + t / 3 - 1 });
		if (it == p_buckets.end()) {
			continue;
		}
		for (int32_t ci : it->second) {
			const double d2 = sq_d(p_cons[size_t(ci)].u * p_g.w - p_px[0]) + sq_d(p_cons[size_t(ci)].v * p_g.h - p_px[1]);
			if (d2 < r_d2) {
				r_d2 = d2;
				best = ci;
			}
		}
	}
	return best;
}

WeldBand assign_band(const ScatterGrid &p_g, const std::vector<int32_t> &p_pad, const std::vector<WeldConstraint> &p_cons, const WeldSettings &p_s) {
	WeldBand b;
	b.wtex.resize(p_cons.size());
	double wmax = 0.0;
	for (size_t i = 0; i < p_cons.size(); i++) {
		b.wtex[i] = std::max(p_s.band_mm * p_cons[i].density, p_s.band_floor_texels);
		wmax = std::max(wmax, b.wtex[i]);
	}
	if (p_cons.empty() || wmax <= 0.0) {
		return b;
	}
	BucketMap buckets;
	for (size_t i = 0; i < p_cons.size(); i++) {
		buckets[Key3{ p_cons[i].label, static_cast<int64_t>(std::floor(p_cons[i].u * p_g.w / wmax)), static_cast<int64_t>(std::floor(p_cons[i].v * p_g.h / wmax)) }].push_back(static_cast<int32_t>(i));
	}
	for (int p = 0; p < p_g.w * p_g.h; p++) {
		if (p_pad[size_t(p)] == 0) {
			continue;
		}
		const double px[2] = { (p % p_g.w) + 0.5, (p / p_g.w) + 0.5 };
		const Key3 cell{ p_pad[size_t(p)], static_cast<int64_t>(std::floor(px[0] / wmax)), static_cast<int64_t>(std::floor(px[1] / wmax)) };
		double d2 = 0.0;
		const int32_t best = nearest_constraint(buckets, p_cons, p_g, cell, px, d2);
		const double d = best >= 0 ? std::sqrt(d2) : std::numeric_limits<double>::max();
		if (best >= 0 && d < b.wtex[size_t(best)]) {
			b.idx.push_back(p);
			b.nn.push_back(best);
			b.dist.push_back(d);
		}
	}
	return b;
}

double compute_errors(const std::vector<double> &p_f7, const ScatterGrid &p_g, const std::vector<WeldConstraint> &p_cons, std::vector<double> &r_err) {
	double worst = 0.0;
	double val[7] = {};
	for (size_t i = 0; i < p_cons.size(); i++) {
		sample_field7(p_f7, p_g.w, p_g.h, p_cons[i].u, p_cons[i].v, val);
		for (size_t c = 0; c < 7u; c++) {
			const double e = p_cons[i].target[c] - val[c];
			r_err[i * 7u + c] = e;
			if (c < 3u) {
				worst = std::max(worst, std::fabs(e));
			}
		}
	}
	return worst;
}

void write_weld_texel(size_t p_j, int32_t p_tex, const std::vector<double> &p_delta, const std::vector<double> &p_base, const std::vector<double> &p_orig_s, ScatterField &r_f) {
	const size_t b = p_j * 7u;
	const size_t s = size_t(p_tex) * 7u;
	for (size_t c = 0; c < 3u; c++) {
		const double sig = p_delta[b + c] == 0.0 ? p_orig_s[p_j * 3u + c] : std::exp(p_base[s + c] + p_delta[b + c]);
		r_f.sigma[size_t(p_tex) * 3u + c] = sig;
		r_f.linear[size_t(p_tex) * 3u + c] = std::clamp(p_base[s + 4u + c] + p_delta[b + 4u + c], 0.0, 1.0);
	}
	r_f.weight[size_t(p_tex)] = std::clamp(p_base[s + 3u] + p_delta[b + 3u], 0.0, 1.0);
}

void sync_cur_texel(size_t p_tex, const ScatterField &p_f, std::vector<double> &r_cur) {
	const size_t s = p_tex * 7u;
	for (size_t c = 0; c < 3u; c++) {
		r_cur[s + c] = std::log(std::max(p_f.sigma[p_tex * 3u + c], k_radius_floor_mm));
		r_cur[s + 4u + c] = p_f.linear[p_tex * 3u + c];
	}
	r_cur[s + 3u] = p_f.weight[p_tex];
}

void run_weld_iterations(const WeldBand &p_band, const std::vector<WeldConstraint> &p_cons, const WeldSettings &p_s, const ScatterGrid &p_g, const std::vector<double> &p_base, ScatterField &r_f) {
	const size_t m = p_band.idx.size();
	std::vector<double> err(p_cons.size() * 7u, 0.0);
	compute_errors(p_base, p_g, p_cons, err);
	std::vector<double> cap(m * 7u, 0.0);
	std::vector<double> fade(m, 0.0);
	std::vector<double> orig_s(m * 3u, 0.0);
	for (size_t j = 0; j < m; j++) {
		const size_t ni = size_t(p_band.nn[j]);
		for (size_t c = 0; c < 7u; c++) {
			cap[j * 7u + c] = p_s.cap_k * std::fabs(err[ni * 7u + c]) + k_cap_floors[c];
		}
		fade[j] = 1.0 - smoothstep_d(0.0, p_band.wtex[ni], p_band.dist[j]);
		for (size_t c = 0; c < 3u; c++) {
			orig_s[j * 3u + c] = r_f.sigma[size_t(p_band.idx[j]) * 3u + c];
		}
	}
	std::vector<double> delta(m * 7u, 0.0);
	std::vector<double> cur = p_base;
	for (int it = 0; it < p_s.iterations; it++) {
		compute_errors(cur, p_g, p_cons, err);
		for (size_t j = 0; j < m; j++) {
			const size_t ni = size_t(p_band.nn[j]);
			for (size_t c = 0; c < 7u; c++) {
				delta[j * 7u + c] = std::clamp(delta[j * 7u + c] + fade[j] * err[ni * 7u + c], -cap[j * 7u + c], cap[j * 7u + c]);
			}
			write_weld_texel(j, p_band.idx[j], delta, p_base, orig_s, r_f);
			sync_cur_texel(size_t(p_band.idx[j]), r_f, cur);
		}
	}
}

std::vector<int32_t> raster_island_labels(const WeldMeshInput &p_mesh, const PairGraph &p_pg, const ScatterGrid &p_grid, const std::vector<int32_t> &p_comp, std::vector<int32_t> &r_label_of_root) {
	std::vector<int32_t> lab(size_t(p_grid.w) * size_t(p_grid.h), 0);
	r_label_of_root.assign(size_t(p_mesh.vert_count), 0);
	int32_t next_lbl = 0;
	const int32_t dims[2] = { p_grid.w, p_grid.h };
	for (size_t t = 0; t + 2 < p_mesh.tris.size(); t += 3) {
		const int32_t root = p_comp[size_t(p_pg.canon[size_t(p_mesh.tris[t])])];
		if (r_label_of_root[size_t(root)] == 0) {
			r_label_of_root[size_t(root)] = ++next_lbl;
		}
		rasterize_tri_label(p_mesh.uvs.data(), p_mesh.tris.data() + t, dims, lab, r_label_of_root[size_t(root)]);
	}
	return lab;
}

} // namespace

WeldStats apply_skin_weld(ScatterField &r_field, const ScatterGrid &p_grid, const WeldMeshInput &p_mesh, const WeldSettings &p_settings) {
	WeldStats ws;
	PairGraph pg;
	if (!build_pair_graph(p_mesh, pg) || pg.pairs == 0) {
		return ws;
	}
	const std::vector<int32_t> comp = island_components(pg.canon, p_mesh.tris, p_mesh.vert_count);
	std::vector<int32_t> label_of_root;
	const std::vector<int32_t> lab = raster_island_labels(p_mesh, pg, p_grid, comp, label_of_root);
	const BoundaryInfo binfo = find_boundary_edges(pg.canon, p_mesh.tris);
	const std::vector<Key2> side = find_side_edges(binfo, pg);
	const WeldCtx ctx{ p_grid, p_mesh, pg.canon, comp, label_of_root, binfo };
	const std::vector<double> base = decode_field7(r_field, size_t(p_grid.w) * size_t(p_grid.h));
	std::vector<WeldConstraint> cons;
	build_constraints(ctx, pg, side, base, p_settings.spacing, cons);
	const WeldBand band = assign_band(p_grid, pad_labels(lab, p_grid.w, p_grid.h, p_settings.pad_rings), cons, p_settings);
	std::vector<double> err(cons.size() * 7u, 0.0);
	ws = { true, pg.pairs, static_cast<int>(side.size()), static_cast<int>(cons.size()), static_cast<int>(band.idx.size()), compute_errors(base, p_grid, cons, err), 0.0 };
	if (band.idx.empty()) {
		ws.error_after = ws.error_before;
		return ws;
	}
	run_weld_iterations(band, cons, p_settings, p_grid, base, r_field);
	ws.error_after = compute_errors(decode_field7(r_field, size_t(p_grid.w) * size_t(p_grid.h)), p_grid, cons, err);
	return ws;
}

} // namespace mat_utils
} // namespace GardenBaker
