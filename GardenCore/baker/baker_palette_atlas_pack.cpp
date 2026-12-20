/**************************************************************************/
/*  baker_palette_atlas_pack.cpp                                          */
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

#include "baker_palette_atlas_internal.h"

#include <algorithm>
#include <limits>
#include <unordered_map>

namespace GardenBaker {
namespace palette_atlas_detail {
namespace {

struct TriAdjacency {
	Vector<int32_t> first;
	Vector<int32_t> around;
};

struct FloodState {
	const PackedInt32Array &tris;
	const Vector<double> &x;
	const Vector<double> &y;
	Vector<double> cu;
	Vector<double> cv;
	Vector<int32_t> stamp;
	Vector<int32_t> queued;
	Vector<int32_t> queue;
	TriAdjacency adj;
	int grid = 0;
	double limit = 0.0;
};

bool init_int_vec(Vector<int32_t> &r_vec, int64_t p_count, int32_t p_val) {
	if (p_count < 0 || r_vec.resize(p_count) != OK) {
		return false;
	}
	int32_t *ptr = r_vec.ptrw();
	for (int64_t i = 0; i < p_count; i++) {
		ptr[i] = p_val;
	}
	return true;
}

bool build_adjacency(const PackedInt32Array &p_tris, int p_vert_count, TriAdjacency &r_adj) {
	if (!init_int_vec(r_adj.first, static_cast<int64_t>(p_vert_count) + 1, 0)) {
		return false;
	}
	if (r_adj.around.resize(p_tris.size()) != OK) {
		return false;
	}
	int32_t *first = r_adj.first.ptrw();
	const int32_t *tris = p_tris.ptr();
	for (int64_t i = 0; i < p_tris.size(); i++) {
		first[tris[i] + 1]++;
	}
	for (int v = 0; v < p_vert_count; v++) {
		first[v + 1] += first[v];
	}
	Vector<int32_t> next = r_adj.first;
	int32_t *nxt = next.ptrw();
	int32_t *around = r_adj.around.ptrw();
	for (int64_t i = 0; i < p_tris.size(); i++) {
		around[nxt[tris[i]]++] = static_cast<int32_t>(i / 3);
	}
	return true;
}

bool init_flood_state(FloodState &r_st, double p_cell) {
	const int vert_count = r_st.x.size();
	const int tri_count = r_st.tris.size() / 3;
	const int64_t stamp_cells = static_cast<int64_t>(r_st.grid) * r_st.grid;
	if (stamp_cells <= 0 || stamp_cells > k_max_grid_cells) {
		return false;
	}
	if (!build_adjacency(r_st.tris, vert_count, r_st.adj)) {
		return false;
	}
	if (r_st.cu.resize(vert_count) != OK || r_st.cv.resize(vert_count) != OK) {
		return false;
	}
	for (int v = 0; v < vert_count; v++) {
		r_st.cu.write[v] = (r_st.x[v] * p_cell + k_cell_shift_u) / r_st.grid;
		r_st.cv.write[v] = (r_st.y[v] * p_cell + k_cell_shift_v) / r_st.grid;
	}
	return init_int_vec(r_st.stamp, stamp_cells, -1) &&
			init_int_vec(r_st.queued, tri_count, -1) &&
			r_st.queue.resize(tri_count) == OK;
}

bool check_and_stamp(FloodState &r_st, const int32_t *p_v, int p_c, bool p_starts) {
	const int a = p_v[0];
	const int b = p_v[1];
	const int d = p_v[2];
	const double tx = max3(r_st.x[a], r_st.x[b], r_st.x[d]) - min3(r_st.x[a], r_st.x[b], r_st.x[d]);
	const double ty = max3(r_st.y[a], r_st.y[b], r_st.y[d]) - min3(r_st.y[a], r_st.y[b], r_st.y[d]);
	if (tx > r_st.limit || ty > r_st.limit) {
		return true;
	}
	const UvTri cells = { r_st.cu[a], r_st.cv[a], 0.0, r_st.cu[b], r_st.cv[b], 0.0, r_st.cu[d], r_st.cv[d], 0.0 };
	if (!stamp_tri_check(r_st.stamp.ptrw(), r_st.grid, cells, p_c, p_starts)) {
		return false;
	}
	stamp_tri_write(r_st.stamp.ptrw(), r_st.grid, cells, p_c);
	return true;
}

bool try_place_tri(FloodState &r_st, int p_t, int p_c, bool p_starts, ChartBox &r_box) {
	const int32_t *tv = r_st.tris.ptr() + p_t * 3;
	const ChartBox next = {
		std::min(r_box.x0, min3(r_st.x[tv[0]], r_st.x[tv[1]], r_st.x[tv[2]])),
		std::min(r_box.y0, min3(r_st.y[tv[0]], r_st.y[tv[1]], r_st.y[tv[2]])),
		std::max(r_box.x1, max3(r_st.x[tv[0]], r_st.x[tv[1]], r_st.x[tv[2]])),
		std::max(r_box.y1, max3(r_st.y[tv[0]], r_st.y[tv[1]], r_st.y[tv[2]])),
	};
	if (!p_starts && ((next.x1 - next.x0) > r_st.limit || (next.y1 - next.y0) > r_st.limit)) {
		return false;
	}
	if (!check_and_stamp(r_st, tv, p_c, p_starts)) {
		return false;
	}
	r_box = next;
	return true;
}

void enqueue_tri_neighbors(FloodState &r_st, int p_t, int p_c, const int32_t *p_chart_of, int &r_tail) {
	const int32_t *tris = r_st.tris.ptr();
	const int32_t *first = r_st.adj.first.ptr();
	const int32_t *around = r_st.adj.around.ptr();
	int32_t *queued = r_st.queued.ptrw();
	int32_t *queue = r_st.queue.ptrw();
	for (int k = p_t * 3; k < p_t * 3 + 3; k++) {
		const int v = tris[k];
		for (int j = first[v]; j < first[v + 1]; j++) {
			const int n = around[j];
			if (p_chart_of[n] < 0 && queued[n] != p_c) {
				queued[n] = p_c;
				queue[r_tail++] = n;
			}
		}
	}
}

bool store_chart_bound(const ChartBox &p_box, int p_c, ChartBounds &r_b) {
	const double x0 = std::floor(p_box.x0);
	const double y0 = std::floor(p_box.y0);
	const double w = std::ceil(p_box.x1) - x0;
	const double h = std::ceil(p_box.y1) - y0;
	if (!std::isfinite(x0 + y0 + w + h) || w < 0.0 || h < 0.0) {
		return false;
	}
	r_b.bx.write[p_c] = x0;
	r_b.by.write[p_c] = y0;
	r_b.bw.write[p_c] = w;
	r_b.bh.write[p_c] = h;
	r_b.max_dim = std::max(r_b.max_dim, std::max(w, h));
	r_b.box_area += w * h;
	return true;
}

bool compute_chart_bounds(const ChartResult &p_charts, ChartBounds &r_b) {
	const int n = p_charts.count;
	if (r_b.bx.resize(n) != OK || r_b.by.resize(n) != OK || r_b.bw.resize(n) != OK || r_b.bh.resize(n) != OK) {
		return false;
	}
	r_b.max_dim = 1.0;
	r_b.box_area = 0.0;
	for (int c = 0; c < n; c++) {
		if (!store_chart_bound(p_charts.boxes[c], c, r_b)) {
			return false;
		}
	}
	return std::isfinite(r_b.box_area);
}

int64_t padded_box_size(double p_size, double p_scale, int p_pad) {
	const double scaled = p_size * p_scale;
	if (!std::isfinite(scaled) || scaled < 0.0 || scaled > static_cast<double>(k_max_cap)) {
		return static_cast<int64_t>(k_max_cap) + 1;
	}
	return static_cast<int64_t>(std::ceil(scaled)) + 2LL * p_pad;
}

struct ShelfCursor {
	int64_t x = 0;
	int64_t y = 0;
	int64_t shelf = 0;
	int64_t used = 0;
};

struct PackLimitCtx {
	const Vector<int32_t> &order;
	const ChartBounds &bounds;
	double scale = 1.0;
	int limit = 0;
	const PaletteAtlasConfig &cfg;
};

bool place_on_shelf(const PackLimitCtx &p_ctx, int p_c, ShelfCursor &r_cur, Vector<int32_t> &r_px, Vector<int32_t> &r_py) {
	const int64_t cw = padded_box_size(p_ctx.bounds.bw[p_c], p_ctx.scale, p_ctx.cfg.pad);
	const int64_t ch = padded_box_size(p_ctx.bounds.bh[p_c], p_ctx.scale, p_ctx.cfg.pad);
	if (r_cur.x + cw > p_ctx.limit) {
		r_cur.y += r_cur.shelf;
		r_cur.x = 0;
		r_cur.shelf = 0;
		if (r_cur.y > p_ctx.cfg.cap) {
			return false;
		}
	}
	r_px.write[p_c] = static_cast<int32_t>(r_cur.x + p_ctx.cfg.pad);
	r_py.write[p_c] = static_cast<int32_t>(r_cur.y + p_ctx.cfg.pad);
	r_cur.x += cw;
	r_cur.shelf = std::max(r_cur.shelf, ch);
	r_cur.used = std::max(r_cur.used, r_cur.x);
	return true;
}

bool pack_for_limit(const PackLimitCtx &p_ctx, PackFit &r_fit) {
	const int n = p_ctx.order.size();
	Vector<int32_t> px;
	Vector<int32_t> py;
	if (px.resize(n) != OK || py.resize(n) != OK) {
		return false;
	}
	ShelfCursor cur;
	for (int i = 0; i < n; i++) {
		if (!place_on_shelf(p_ctx, p_ctx.order[i], cur, px, py)) {
			return false;
		}
	}
	const int w = round_up_pow2_i64(cur.used, p_ctx.cfg.cap);
	const int h = round_up_pow2_i64(cur.y + cur.shelf, p_ctx.cfg.cap);
	if (w < 0 || h < 0 || h > p_ctx.cfg.cap) {
		return false;
	}
	if (!r_fit.valid || static_cast<int64_t>(w) * h < static_cast<int64_t>(r_fit.w) * r_fit.h) {
		r_fit = { px, py, w, h, true };
	}
	return true;
}

PackFit try_shelf_pack(const Vector<int32_t> &p_order, const ChartBounds &p_b, double p_s, const PaletteAtlasConfig &p_cfg) {
	PackFit best;
	int64_t widest = 0;
	for (int i = 0; i < p_order.size(); i++) {
		widest = std::max(widest, padded_box_size(p_b.bw[p_order[i]], p_s, p_cfg.pad));
	}
	if (widest <= 0 || widest > p_cfg.cap) {
		return best;
	}
	for (int limit = p_cfg.cap; limit >= widest && limit > 0; limit /= 2) {
		pack_for_limit({ p_order, p_b, p_s, limit, p_cfg }, best);
	}
	return best;
}

bool build_chart_order(const ChartBounds &p_b, Vector<int32_t> &r_order) {
	const int n = p_b.bh.size();
	if (r_order.resize(n) != OK) {
		return false;
	}
	int32_t *ord = r_order.ptrw();
	for (int c = 0; c < n; c++) {
		ord[c] = c;
	}
	std::stable_sort(ord, ord + n, [&](int32_t p_a, int32_t p_b_idx) {
		if (p_b.bh[p_a] != p_b.bh[p_b_idx]) {
			return p_b.bh[p_a] > p_b.bh[p_b_idx];
		}
		return p_a < p_b_idx;
	});
	return true;
}

struct AffineCtx {
	const ChartBounds &bounds;
	const PackFit &fit;
	double scale = 1.0;
	int diffuse_w = 0;
	int diffuse_h = 0;
};

bool fill_affine(const AffineCtx &p_ctx, PackedFloat64Array &r_affine) {
	const int charts = p_ctx.bounds.bx.size();
	if (r_affine.resize(static_cast<int64_t>(charts) * 4) != OK) {
		return false;
	}
	double *aff = r_affine.ptrw();
	for (int c = 0; c < charts; c++) {
		aff[c * 4 + 0] = p_ctx.fit.w / (p_ctx.scale * p_ctx.diffuse_w);
		aff[c * 4 + 1] = (p_ctx.bounds.bx[c] - p_ctx.fit.x[c] / p_ctx.scale) / p_ctx.diffuse_w - std::floor(p_ctx.bounds.bx[c] / p_ctx.diffuse_w);
		aff[c * 4 + 2] = p_ctx.fit.h / (p_ctx.scale * p_ctx.diffuse_h);
		aff[c * 4 + 3] = (p_ctx.bounds.by[c] - p_ctx.fit.y[c] / p_ctx.scale) / p_ctx.diffuse_h - std::floor(p_ctx.bounds.by[c] / p_ctx.diffuse_h);
	}
	return true;
}

bool dedupe_atlas_verts(const PackedInt32Array &p_kept_tris, const ChartResult &p_charts, BuiltAtlas &r_atlas, Vector<int32_t> &r_vchart) {
	if (r_atlas.tris.resize(p_kept_tris.size()) != OK || r_atlas.tri_chart.resize(p_kept_tris.size() / 3) != OK) {
		return false;
	}
	std::unordered_map<uint64_t, int32_t> index_map;
	index_map.reserve(static_cast<size_t>(p_kept_tris.size()));
	const int32_t *kept = p_kept_tris.ptr();
	int32_t *atris = r_atlas.tris.ptrw();
	int32_t *tc = r_atlas.tri_chart.ptrw();
	for (int64_t t = 0; t < r_atlas.tri_chart.size(); t++) {
		tc[t] = p_charts.chart_of[static_cast<int>(t)];
	}
	for (int64_t i = 0; i < p_kept_tris.size(); i++) {
		const int32_t c = tc[i / 3];
		const int32_t v = kept[i];
		const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(c)) << 32) | static_cast<uint32_t>(v);
		auto it = index_map.find(key);
		if (it != index_map.end()) {
			atris[i] = it->second;
			continue;
		}
		const int32_t a = static_cast<int32_t>(r_atlas.vertex.size());
		index_map.emplace(key, a);
		r_atlas.vertex.push_back(v);
		r_vchart.push_back(c);
		atris[i] = a;
	}
	return true;
}

struct FillVertCtx {
	const PaletteAtlasSpec &spec;
	const Vector<double> &x;
	const Vector<double> &y;
	const ChartBounds &bounds;
	const PackFit &fit;
	const Vector<int32_t> &vchart;
	double scale = 1.0;
};

bool fill_output_vertices(const FillVertCtx &p_ctx, BuiltAtlas &r_atlas, int &r_threads_used) {
	const int vcount = r_atlas.vertex.size();
	if (r_atlas.uv.resize(static_cast<int64_t>(vcount) * 2) != OK || r_atlas.rows.resize(vcount) != OK) {
		return false;
	}
	if (p_ctx.spec.has_alpha_rows && r_atlas.alpha_rows.resize(vcount) != OK) {
		return false;
	}
	const int32_t *verts = r_atlas.vertex.ptr();
	const int32_t *vcharts = p_ctx.vchart.ptr();
	const float *in_rows = p_ctx.spec.rows.ptr();
	const float *in_alpha = p_ctx.spec.has_alpha_rows ? p_ctx.spec.alpha_rows.ptr() : nullptr;
	float *out_uv = r_atlas.uv.ptrw();
	float *out_rows = r_atlas.rows.ptrw();
	float *out_alpha = p_ctx.spec.has_alpha_rows ? r_atlas.alpha_rows.ptrw() : nullptr;
	auto body = [&](int p_a) {
		const int v = verts[p_a];
		const int c = vcharts[p_a];
		out_uv[p_a * 2 + 0] = static_cast<float>(((p_ctx.x[v] - p_ctx.bounds.bx[c]) * p_ctx.scale + p_ctx.fit.x[c]) / p_ctx.fit.w);
		out_uv[p_a * 2 + 1] = static_cast<float>(((p_ctx.y[v] - p_ctx.bounds.by[c]) * p_ctx.scale + p_ctx.fit.y[c]) / p_ctx.fit.h);
		out_rows[p_a] = in_rows[v];
		if (out_alpha != nullptr) {
			out_alpha[p_a] = in_alpha[v];
		}
	};
	r_threads_used = parallel_for_range(vcount, p_ctx.spec.cfg.max_threads, "GardenPaletteAtlasVerts", body);
	return true;
}

} // namespace

bool extract_charts(const ChartExtractInput &p_in, ChartResult &r_out) {
	const int tri_count = p_in.tris.size() / 3;
	FloodState st = { p_in.tris, p_in.x, p_in.y, {}, {}, {}, {}, {}, {}, p_in.grid, p_in.limit };
	if (!init_flood_state(st, p_in.cell) || !init_int_vec(r_out.chart_of, tri_count, -1)) {
		return false;
	}
	r_out.count = 0;
	r_out.boxes.clear();
	const double inf = std::numeric_limits<double>::infinity();
	for (int seed = 0; seed < tri_count; seed++) {
		if (r_out.chart_of[seed] >= 0) {
			continue;
		}
		const int c = r_out.count++;
		ChartBox box = { inf, inf, -inf, -inf };
		int tail = 0;
		st.queue.write[tail++] = seed;
		st.queued.write[seed] = c;
		for (int head = 0; head < tail; head++) {
			const int t = st.queue[head];
			if (!try_place_tri(st, t, c, t == seed, box)) {
				continue;
			}
			r_out.chart_of.write[t] = c;
			enqueue_tri_neighbors(st, t, c, r_out.chart_of.ptr(), tail);
		}
		r_out.boxes.push_back(box);
	}
	return r_out.count > 0;
}

double pick_initial_scale(const ChartBounds &p_b, const PaletteAtlasConfig &p_cfg) {
	const double s_dim = (p_cfg.cap - 2.0 * p_cfg.pad) / p_b.max_dim;
	const double s_area = p_cfg.cap / std::sqrt(std::max(1.0, p_b.box_area));
	return std::min(1.0, std::min(s_dim, s_area));
}

PackFit find_pack_fit(const Vector<int32_t> &p_order, const ChartBounds &p_b, const PaletteAtlasConfig &p_cfg, double &r_scale) {
	double s = pick_initial_scale(p_b, p_cfg);
	PackFit fit;
	for (int attempt = 0; attempt < p_cfg.pack_attempts; attempt++, s *= p_cfg.shrink) {
		if (!(s > 0.0) || !std::isfinite(s)) {
			break;
		}
		fit = try_shelf_pack(p_order, p_b, s, p_cfg);
		if (fit.valid) {
			r_scale = s;
			break;
		}
	}
	return fit;
}

bool build_packed_atlas(const PackAtlasInput &p_in, BuiltAtlas &r_atlas, int &r_threads_used) {
	ChartBounds bounds;
	Vector<int32_t> order;
	if (!compute_chart_bounds(p_in.charts, bounds) || !build_chart_order(bounds, order)) {
		return false;
	}
	double s = 1.0;
	const PackFit fit = find_pack_fit(order, bounds, p_in.spec.cfg, s);
	if (!fit.valid) {
		return false;
	}
	Vector<int32_t> vchart;
	r_atlas.width = fit.w;
	r_atlas.height = fit.h;
	r_atlas.scale = s;
	r_atlas.chart_count = p_in.charts.count;
	r_atlas.has_alpha_rows = p_in.spec.has_alpha_rows;
	r_atlas.outside = p_in.outside;
	const AffineCtx actx = { bounds, fit, s, p_in.spec.diffuse_w, p_in.spec.diffuse_h };
	const FillVertCtx vctx = { p_in.spec, p_in.x, p_in.y, bounds, fit, vchart, s };
	return fill_affine(actx, r_atlas.affine) &&
			dedupe_atlas_verts(p_in.kept_tris, p_in.charts, r_atlas, vchart) &&
			fill_output_vertices(vctx, r_atlas, r_threads_used);
}

} // namespace palette_atlas_detail
} // namespace GardenBaker
