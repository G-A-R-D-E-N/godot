/**************************************************************************/
/*  baker_palette_atlas_raster.cpp                                        */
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

namespace GardenBaker {
namespace palette_atlas_detail {
namespace {

struct RasterTriSetup {
	double x0 = 0.0;
	double y0 = 0.0;
	double x1 = 0.0;
	double y1 = 0.0;
	double x2 = 0.0;
	double y2 = 0.0;
	double a = 0.0;
	double b = 0.0;
	double r0 = 0.0;
	int y_start = 0;
	int y_end = 0;
};

struct EdgePts {
	double xa = 0.0;
	double ya = 0.0;
	double ra = 0.0;
	double xb = 0.0;
	double yb = 0.0;
	double rb = 0.0;
};

int sat_int(double p_v) {
	if (std::isnan(p_v)) {
		return 0;
	}
	if (p_v >= 2147483647.0) {
		return std::numeric_limits<int>::max();
	}
	if (p_v <= -2147483648.0) {
		return std::numeric_limits<int>::min();
	}
	return static_cast<int>(p_v);
}

struct Seg2d {
	double xa = 0.0;
	double ya = 0.0;
	double xb = 0.0;
	double yb = 0.0;
};

struct SpanLR {
	double xl = std::numeric_limits<double>::infinity();
	double xr = -std::numeric_limits<double>::infinity();
};

void cross_edge(const Seg2d &p_e, double p_yc, SpanLR &r_span) {
	if (p_yc < std::min(p_e.ya, p_e.yb) || p_yc > std::max(p_e.ya, p_e.yb)) {
		return;
	}
	const double x = (p_e.ya == p_e.yb) ? p_e.xa : p_e.xa + (p_yc - p_e.ya) * (p_e.xb - p_e.xa) / (p_e.yb - p_e.ya);
	const double x2 = (p_e.ya == p_e.yb) ? p_e.xb : x;
	r_span.xl = std::min(r_span.xl, std::min(x, x2));
	r_span.xr = std::max(r_span.xr, std::max(x, x2));
}

bool prepare_raster_tri(const UvTri &p_t, int p_w, int p_h, RasterTriSetup &r_s) {
	const double bu = std::floor(min3(p_t.u0, p_t.u1, p_t.u2));
	const double bv = std::floor(min3(p_t.v0, p_t.v1, p_t.v2));
	r_s.x0 = (p_t.u0 - bu) * p_w;
	r_s.y0 = (p_t.v0 - bv) * p_h;
	r_s.x1 = (p_t.u1 - bu) * p_w;
	r_s.y1 = (p_t.v1 - bv) * p_h;
	r_s.x2 = (p_t.u2 - bu) * p_w;
	r_s.y2 = (p_t.v2 - bv) * p_h;
	const double det = (r_s.x1 - r_s.x0) * (r_s.y2 - r_s.y0) - (r_s.x2 - r_s.x0) * (r_s.y1 - r_s.y0);
	if (det == 0.0 || !std::isfinite(det)) {
		return false;
	}
	r_s.a = ((p_t.r1 - p_t.r0) * (r_s.y2 - r_s.y0) - (p_t.r2 - p_t.r0) * (r_s.y1 - r_s.y0)) / det;
	r_s.b = ((r_s.x1 - r_s.x0) * (p_t.r2 - p_t.r0) - (r_s.x2 - r_s.x0) * (p_t.r1 - p_t.r0)) / det;
	r_s.r0 = p_t.r0;
	r_s.y_start = sat_int(std::ceil(min3(r_s.y0, r_s.y1, r_s.y2) - 0.5));
	r_s.y_end = sat_int(std::floor(max3(r_s.y0, r_s.y1, r_s.y2) - 0.5));
	return (static_cast<int64_t>(r_s.y_end) - r_s.y_start) <= k_max_raster_span;
}

bool scan_row_bounds(const RasterTriSetup &p_s, double p_yc, int &r_xs, int &r_xe) {
	SpanLR span;
	cross_edge({ p_s.x0, p_s.y0, p_s.x1, p_s.y1 }, p_yc, span);
	cross_edge({ p_s.x1, p_s.y1, p_s.x2, p_s.y2 }, p_yc, span);
	cross_edge({ p_s.x2, p_s.y2, p_s.x0, p_s.y0 }, p_yc, span);
	if (span.xl > span.xr || !std::isfinite(span.xl) || !std::isfinite(span.xr)) {
		return false;
	}
	r_xs = sat_int(std::ceil(span.xl - 0.5));
	r_xe = sat_int(std::floor(span.xr - 0.5));
	return (static_cast<int64_t>(r_xe) - r_xs) <= k_max_raster_span;
}

template <typename F>
int raster_visit(const UvTri &p_t, int p_w, int p_h, F &p_add) {
	RasterTriSetup s;
	if (!prepare_raster_tri(p_t, p_w, p_h, s)) {
		return 0;
	}
	int count = 0;
	for (int y = s.y_start; y <= s.y_end; y++) {
		const double yc = y + 0.5;
		int xs = 0;
		int xe = -1;
		if (!scan_row_bounds(s, yc, xs, xe)) {
			continue;
		}
		const double line_val = s.r0 + s.b * (yc - s.y0);
		const int line = index_wrap(y, p_h) * p_w;
		int xw = index_wrap(xs, p_w);
		for (int x = xs; x <= xe; x++) {
			if (!p_add(line + xw, line_val + s.a * (x + 0.5 - s.x0))) {
				return -1;
			}
			xw = (xw + 1 == p_w) ? 0 : xw + 1;
			count++;
		}
	}
	return count;
}

void raster_edge(const EdgePts &p_e, const RasterTarget &p_dst) {
	const double dx = p_e.xb - p_e.xa;
	const double dy = p_e.yb - p_e.ya;
	const double span = std::fabs(dx) > std::fabs(dy) ? std::fabs(dx) : std::fabs(dy);
	if (!std::isfinite(span) || span > static_cast<double>(k_max_raster_span)) {
		return;
	}
	const int n = sat_int(std::ceil(span));
	for (int k = 0; k <= n; k++) {
		const double s = n > 0 ? static_cast<double>(k) / n : 0.0;
		const int x = index_wrap(sat_int(std::floor(p_e.xa + dx * s)), p_dst.w);
		const int y = index_wrap(sat_int(std::floor(p_e.ya + dy * s)), p_dst.h);
		const int idx = y * p_dst.w + x;
		if (p_dst.outline_only && p_dst.source[idx] >= 0) {
			continue;
		}
		p_dst.source[idx] = p_dst.chart_id;
		p_dst.rows[idx] = static_cast<float>(p_e.ra + (p_e.rb - p_e.ra) * s);
	}
}

void raster_tri_edges(const UvTri &p_t, const RasterTarget &p_dst) {
	const double bu = std::floor(min3(p_t.u0, p_t.u1, p_t.u2));
	const double bv = std::floor(min3(p_t.v0, p_t.v1, p_t.v2));
	const double x0 = (p_t.u0 - bu) * p_dst.w;
	const double y0 = (p_t.v0 - bv) * p_dst.h;
	const double x1 = (p_t.u1 - bu) * p_dst.w;
	const double y1 = (p_t.v1 - bv) * p_dst.h;
	const double x2 = (p_t.u2 - bu) * p_dst.w;
	const double y2 = (p_t.v2 - bv) * p_dst.h;
	raster_edge({ x0, y0, p_t.r0, x1, y1, p_t.r1 }, p_dst);
	raster_edge({ x1, y1, p_t.r1, x2, y2, p_t.r2 }, p_dst);
	raster_edge({ x2, y2, p_t.r2, x0, y0, p_t.r0 }, p_dst);
}

UvTri load_tri(const BuiltAtlas &p_atlas, const float *p_rows, int p_t) {
	const int32_t *tris = p_atlas.tris.ptr();
	const float *uv = p_atlas.uv.ptr();
	const int a = tris[p_t * 3];
	const int b = tris[p_t * 3 + 1];
	const int c = tris[p_t * 3 + 2];
	return {
		uv[a * 2], uv[a * 2 + 1], p_rows[a],
		uv[b * 2], uv[b * 2 + 1], p_rows[b],
		uv[c * 2], uv[c * 2 + 1], p_rows[c]
	};
}

void fill_neighbours(int p_i, int p_w, int p_h, int p_around[8]) {
	const int x = p_i % p_w;
	const int y = p_i / p_w;
	const int xm = x == 0 ? p_w - 1 : x - 1;
	const int xp = x == p_w - 1 ? 0 : x + 1;
	const int ym = (y == 0 ? p_h - 1 : y - 1) * p_w;
	const int yc = y * p_w;
	const int yp = (y == p_h - 1 ? 0 : y + 1) * p_w;
	p_around[0] = ym + xm;
	p_around[1] = ym + x;
	p_around[2] = ym + xp;
	p_around[3] = yc + xm;
	p_around[4] = yc + xp;
	p_around[5] = yp + xm;
	p_around[6] = yp + x;
	p_around[7] = yp + xp;
}

struct SpreadCtx {
	int32_t *source = nullptr;
	float *rows = nullptr;
	float *alpha = nullptr;
	int w = 0;
	int h = 0;
};

void spread_from_texel(int p_i, const SpreadCtx &p_ctx, Vector<int32_t> &r_next) {
	int around[8];
	fill_neighbours(p_i, p_ctx.w, p_ctx.h, around);
	const int32_t root = p_ctx.source[p_i] >= 0 ? (-2 - p_i) : p_ctx.source[p_i];
	for (int k = 0; k < 8; k++) {
		const int j = around[k];
		if (p_ctx.source[j] != -1) {
			continue;
		}
		p_ctx.source[j] = root;
		p_ctx.rows[j] = p_ctx.rows[p_i];
		if (p_ctx.alpha != nullptr) {
			p_ctx.alpha[j] = p_ctx.alpha[p_i];
		}
		r_next.push_back(j);
	}
}

bool spread_level(LevelOutput &r_lv, bool p_has_alpha) {
	const int count = r_lv.width * r_lv.height;
	const SpreadCtx ctx = {
		r_lv.source.ptrw(),
		r_lv.rows.ptrw(),
		p_has_alpha ? r_lv.alpha_rows.ptrw() : nullptr,
		r_lv.width,
		r_lv.height,
	};
	Vector<int32_t> frontier;
	for (int i = 0; i < count; i++) {
		if (ctx.source[i] >= 0) {
			spread_from_texel(i, ctx, frontier);
		}
	}
	while (!frontier.is_empty()) {
		Vector<int32_t> next;
		const int32_t *cur = frontier.ptr();
		for (int k = 0; k < frontier.size(); k++) {
			spread_from_texel(cur[k], ctx, next);
		}
		frontier = next;
	}
	return true;
}

bool build_chart_tri_ranges(const BuiltAtlas &p_atlas, ChartTriRanges &r_ranges) {
	const int charts = p_atlas.chart_count;
	const int tri_count = p_atlas.tri_chart.size();
	if (r_ranges.offsets.resize(charts + 1) != OK || r_ranges.tri_indices.resize(tri_count) != OK) {
		return false;
	}
	int32_t *off = r_ranges.offsets.ptrw();
	for (int c = 0; c <= charts; c++) {
		off[c] = 0;
	}
	const int32_t *tc = p_atlas.tri_chart.ptr();
	for (int t = 0; t < tri_count; t++) {
		off[tc[t] + 1]++;
	}
	for (int c = 0; c < charts; c++) {
		off[c + 1] += off[c];
	}
	Vector<int32_t> cursor;
	if (cursor.resize(charts) != OK) {
		return false;
	}
	int32_t *cur = cursor.ptrw();
	for (int c = 0; c < charts; c++) {
		cur[c] = off[c];
	}
	int32_t *tri_idx = r_ranges.tri_indices.ptrw();
	for (int t = 0; t < tri_count; t++) {
		tri_idx[cur[tc[t]]++] = t;
	}
	return true;
}

void paint_tri_fill(const BuiltAtlas &p_atlas, const float *p_vrows, int p_t, const RasterTarget &p_dst) {
	const UvTri tri = load_tri(p_atlas, p_vrows, p_t);
	auto add = [&](int p_i, double p_v) -> bool {
		p_dst.source[p_i] = p_dst.chart_id;
		p_dst.rows[p_i] = static_cast<float>(p_v);
		return true;
	};
	raster_visit(tri, p_dst.w, p_dst.h, add);
}

void paint_chart_plane(const BuiltAtlas &p_atlas, const ChartTriRanges &p_ranges, const float *p_vrows, int p_chart, RasterTarget p_dst) {
	const int32_t *off = p_ranges.offsets.ptr();
	const int32_t *tri_idx = p_ranges.tri_indices.ptr();
	p_dst.chart_id = p_chart;
	p_dst.outline_only = false;
	for (int k = off[p_chart]; k < off[p_chart + 1]; k++) {
		paint_tri_fill(p_atlas, p_vrows, tri_idx[k], p_dst);
	}
	p_dst.outline_only = true;
	for (int k = off[p_chart]; k < off[p_chart + 1]; k++) {
		raster_tri_edges(load_tri(p_atlas, p_vrows, tri_idx[k]), p_dst);
	}
}

void paint_plane_serial(const BuiltAtlas &p_atlas, const float *p_vrows, RasterTarget p_dst) {
	const int tri_count = p_atlas.tri_chart.size();
	const int32_t *tc = p_atlas.tri_chart.ptr();
	p_dst.outline_only = false;
	for (int t = 0; t < tri_count; t++) {
		p_dst.chart_id = tc[t];
		paint_tri_fill(p_atlas, p_vrows, t, p_dst);
	}
	p_dst.outline_only = true;
	for (int t = 0; t < tri_count; t++) {
		p_dst.chart_id = tc[t];
		raster_tri_edges(load_tri(p_atlas, p_vrows, t), p_dst);
	}
}

bool alloc_level_buffers(LevelOutput &r_lv, int p_level, int p_w, int p_h, bool p_has_alpha) {
	const int64_t count = static_cast<int64_t>(p_w) * p_h;
	if (count <= 0 || count > k_max_raster_texels) {
		return false;
	}
	r_lv.level = p_level;
	r_lv.width = p_w;
	r_lv.height = p_h;
	if (r_lv.source.resize(count) != OK || r_lv.rows.resize(count) != OK) {
		return false;
	}
	if (p_has_alpha && r_lv.alpha_rows.resize(count) != OK) {
		return false;
	}
	int32_t *src = r_lv.source.ptrw();
	float *rw = r_lv.rows.ptrw();
	for (int64_t i = 0; i < count; i++) {
		src[i] = -1;
		rw[i] = 0.0f;
	}
	if (p_has_alpha) {
		float *ar = r_lv.alpha_rows.ptrw();
		for (int64_t i = 0; i < count; i++) {
			ar[i] = 0.0f;
		}
	}
	return true;
}

bool paint_level_parallel(const BuiltAtlas &p_atlas, const ChartTriRanges &p_ranges, int p_max_threads, LevelOutput &r_lv, int &r_threads) {
	int32_t *src = r_lv.source.ptrw();
	float *rw = r_lv.rows.ptrw();
	const float *vr = p_atlas.rows.ptr();
	auto body = [&](int p_c) {
		RasterTarget dst = { src, rw, r_lv.width, r_lv.height, p_c, false };
		paint_chart_plane(p_atlas, p_ranges, vr, p_c, dst);
	};
	r_threads = parallel_for_range(p_atlas.chart_count, p_max_threads, "GardenPaletteAtlasRaster", body);
	if (!p_atlas.has_alpha_rows) {
		return true;
	}
	Vector<int32_t> alpha_src;
	if (alpha_src.resize(r_lv.source.size()) != OK) {
		return false;
	}
	int32_t *asrc = alpha_src.ptrw();
	for (int64_t i = 0; i < alpha_src.size(); i++) {
		asrc[i] = -1;
	}
	float *ar = r_lv.alpha_rows.ptrw();
	const float *va = p_atlas.alpha_rows.ptr();
	auto abody = [&](int p_c) {
		RasterTarget dst = { asrc, ar, r_lv.width, r_lv.height, p_c, false };
		paint_chart_plane(p_atlas, p_ranges, va, p_c, dst);
	};
	parallel_for_range(p_atlas.chart_count, p_max_threads, "GardenPaletteAtlasAlpha", abody);
	return true;
}

bool init_alpha_src(int64_t p_count, Vector<int32_t> &r_src) {
	if (r_src.resize(p_count) != OK) {
		return false;
	}
	int32_t *ptr = r_src.ptrw();
	for (int64_t i = 0; i < p_count; i++) {
		ptr[i] = -1;
	}
	return true;
}

bool paint_level_serial_all(const BuiltAtlas &p_atlas, LevelOutput &r_lv) {
	paint_plane_serial(p_atlas, p_atlas.rows.ptr(), { r_lv.source.ptrw(), r_lv.rows.ptrw(), r_lv.width, r_lv.height, -1, false });
	if (!p_atlas.has_alpha_rows) {
		return true;
	}
	Vector<int32_t> alpha_src;
	if (!init_alpha_src(r_lv.source.size(), alpha_src)) {
		return false;
	}
	paint_plane_serial(p_atlas, p_atlas.alpha_rows.ptr(), { alpha_src.ptrw(), r_lv.alpha_rows.ptrw(), r_lv.width, r_lv.height, -1, false });
	return true;
}

bool paint_level_parallel_all(const BuiltAtlas &p_atlas, const PaletteAtlasConfig &p_cfg, LevelOutput &r_lv, int &r_threads) {
	ChartTriRanges ranges;
	return build_chart_tri_ranges(p_atlas, ranges) &&
			paint_level_parallel(p_atlas, ranges, p_cfg.max_threads, r_lv, r_threads);
}

bool build_single_level(const BuiltAtlas &p_atlas, int p_level, const PaletteAtlasConfig &p_cfg, LevelOutput &r_lv, int &r_threads) {
	const int w = std::max(1, p_atlas.width >> p_level);
	const int h = std::max(1, p_atlas.height >> p_level);
	if (!alloc_level_buffers(r_lv, p_level, w, h, p_atlas.has_alpha_rows)) {
		return false;
	}
	const bool disjoint = (p_level == 0 && p_cfg.pad >= 2 && p_atlas.width >= 4 && p_atlas.height >= 4);
	const bool ok = (disjoint && can_use_wtp(p_atlas.chart_count, p_cfg.max_threads))
			? paint_level_parallel_all(p_atlas, p_cfg, r_lv, r_threads)
			: paint_level_serial_all(p_atlas, r_lv);
	r_lv.ok = ok && spread_level(r_lv, p_atlas.has_alpha_rows);
	return r_lv.ok;
}

} // namespace

bool stamp_tri_check(int32_t *p_stamp, int p_grid, const UvTri &p_tri, int p_chart, bool p_starts) {
	if (p_starts) {
		return true;
	}
	int shared = 0;
	auto check = [&](int p_i, double) -> bool {
		return p_stamp[p_i] != p_chart || ++shared <= 1;
	};
	return raster_visit(p_tri, p_grid, p_grid, check) >= 0;
}

void stamp_tri_write(int32_t *p_stamp, int p_grid, const UvTri &p_tri, int p_chart) {
	auto write = [&](int p_i, double) -> bool {
		p_stamp[p_i] = p_chart;
		return true;
	};
	raster_visit(p_tri, p_grid, p_grid, write);
}

bool rasterize_atlas_levels(
		const BuiltAtlas &p_atlas,
		const PackedInt32Array &p_levels,
		const PaletteAtlasConfig &p_cfg,
		Vector<LevelOutput> &r_outputs,
		int &r_threads_used) {
	const int n = p_levels.size();
	if (n == 0) {
		return true;
	}
	if (r_outputs.resize(n) != OK) {
		return false;
	}
	LevelOutput *out = r_outputs.ptrw();
	const int32_t *lv = p_levels.ptr();
	if (n == 1) {
		return build_single_level(p_atlas, lv[0], p_cfg, out[0], r_threads_used);
	}
	PaletteAtlasConfig serial_cfg = p_cfg;
	serial_cfg.max_threads = 1;
	auto body = [&](int p_idx) {
		int local_t = 1;
		build_single_level(p_atlas, lv[p_idx], serial_cfg, out[p_idx], local_t);
	};
	const int used = parallel_for_range(n, p_cfg.max_threads, "GardenPaletteAtlasLevels", body);
	r_threads_used = used > r_threads_used ? used : r_threads_used;
	for (int i = 0; i < n; i++) {
		if (!out[i].ok) {
			return false;
		}
	}
	return true;
}

} // namespace palette_atlas_detail
} // namespace GardenBaker
