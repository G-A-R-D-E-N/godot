/**************************************************************************/
/*  baker_detail_mask_columns.cpp                                         */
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

#include "baker_detail_mask_internal.h"

#include "core/object/worker_thread_pool.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace GardenBaker {
namespace detail_mask_internal {
namespace {

struct ColumnBuildContext {
	const double *triangles = nullptr;
	const int32_t *offsets = nullptr;
	double cell_size = k_default_column_cell_size;
	int max_cells = k_default_column_max_cells;
	FootprintColumns *columns = nullptr;
};

struct ClipState {
	double a[k_max_clipped * 3];
	double b[k_max_clipped * 3];
	int axis = 0;
	double bound = 0.0;
	bool keep_above = true;
};

float round_down_f32(double p_v) {
	const float f = static_cast<float>(p_v);
	return static_cast<double>(f) > p_v ? std::nextafter(f, -std::numeric_limits<float>::infinity()) : f;
}

float round_up_f32(double p_v) {
	const float f = static_cast<float>(p_v);
	return static_cast<double>(f) < p_v ? std::nextafter(f, std::numeric_limits<float>::infinity()) : f;
}

int column_of(double p_offset, double p_cell_size, int p_count) {
	const double raw = std::floor(p_offset / p_cell_size);
	if (!(raw > 0.0)) {
		return 0;
	}
	return raw >= double(p_count - 1) ? p_count - 1 : int(raw);
}

int clip_poly(const double *p_src, int p_n, double *r_dst, const ClipState &p_st) {
	int m = 0;
	for (int v = 0; v < p_n; v++) {
		const int w = (v + 1) % p_n;
		const double sv = p_src[v * 3 + p_st.axis];
		const double sw = p_src[w * 3 + p_st.axis];
		const double dv = p_st.keep_above ? sv - p_st.bound : p_st.bound - sv;
		const double dw = p_st.keep_above ? sw - p_st.bound : p_st.bound - sw;
		const bool in_v = dv >= 0.0;
		const bool in_w = dw >= 0.0;
		if (in_v && m < k_max_clipped) {
			r_dst[m * 3 + 0] = p_src[v * 3 + 0];
			r_dst[m * 3 + 1] = p_src[v * 3 + 1];
			r_dst[m * 3 + 2] = p_src[v * 3 + 2];
			m++;
		}
		if (in_v != in_w && m < k_max_clipped) {
			const double frac = dv / (dv - dw);
			for (int k = 0; k < 3; k++) {
				const double a = p_src[v * 3 + k];
				r_dst[m * 3 + k] = a + frac * (p_src[w * 3 + k] - a);
			}
			m++;
		}
	}
	return m;
}

void update_column_cell(const double *p_poly, int p_n, int p_cell_idx, FootprintColumns &r_col) {
	double lo = std::numeric_limits<double>::max();
	double hi = std::numeric_limits<double>::lowest();
	for (int v = 0; v < p_n; v++) {
		const double z = p_poly[v * 3 + 2];
		lo = std::min(lo, z);
		hi = std::max(hi, z);
	}
	float *low_ptr = r_col.low.ptrw();
	float *high_ptr = r_col.high.ptrw();
	low_ptr[p_cell_idx] = std::min(low_ptr[p_cell_idx], round_down_f32(lo));
	high_ptr[p_cell_idx] = std::max(high_ptr[p_cell_idx], round_up_f32(hi));
}

void clip_triangle_to_cell(const double *p_tri, int p_i, int p_j, FootprintColumns &r_col) {
	ClipState st;
	for (int k = 0; k < 9; k++) {
		st.a[k] = p_tri[k];
	}
	const double cx0 = r_col.min_x + double(p_i) * r_col.cell_size;
	const double cy0 = r_col.min_y + double(p_j) * r_col.cell_size;
	st.axis = 0;
	st.bound = cx0;
	st.keep_above = true;
	int n = clip_poly(st.a, 3, st.b, st);
	st.bound = cx0 + r_col.cell_size;
	st.keep_above = false;
	n = clip_poly(st.b, n, st.a, st);
	st.axis = 1;
	st.bound = cy0;
	st.keep_above = true;
	n = clip_poly(st.a, n, st.b, st);
	st.bound = cy0 + r_col.cell_size;
	st.keep_above = false;
	n = clip_poly(st.b, n, st.a, st);
	if (n > 0) {
		update_column_cell(st.a, n, p_j * r_col.count_x + p_i, r_col);
	}
}

void add_triangle_to_columns(const double *p_tri, FootprintColumns &r_col) {
	const double min_tx = std::min(p_tri[0], std::min(p_tri[3], p_tri[6]));
	const double max_tx = std::max(p_tri[0], std::max(p_tri[3], p_tri[6]));
	const double min_ty = std::min(p_tri[1], std::min(p_tri[4], p_tri[7]));
	const double max_ty = std::max(p_tri[1], std::max(p_tri[4], p_tri[7]));
	const int i0 = column_of(min_tx - r_col.min_x, r_col.cell_size, r_col.count_x);
	const int i1 = column_of(max_tx - r_col.min_x, r_col.cell_size, r_col.count_x);
	const int j0 = column_of(min_ty - r_col.min_y, r_col.cell_size, r_col.count_y);
	const int j1 = column_of(max_ty - r_col.min_y, r_col.cell_size, r_col.count_y);
	for (int j = j0; j <= j1; j++) {
		for (int i = i0; i <= i1; i++) {
			clip_triangle_to_cell(p_tri, i, j, r_col);
		}
	}
}

void compute_mesh_bounds(const double *p_tris, int32_t p_count, FootprintColumns &r_col) {
	double min_x = std::numeric_limits<double>::max();
	double min_y = std::numeric_limits<double>::max();
	double min_z = std::numeric_limits<double>::max();
	double max_x = std::numeric_limits<double>::lowest();
	double max_y = std::numeric_limits<double>::lowest();
	double max_z = std::numeric_limits<double>::lowest();
	const int64_t vert_count = int64_t(p_count) * 3;
	for (int64_t v = 0; v < vert_count; v++) {
		const double *p = p_tris + v * 3;
		min_x = std::min(min_x, p[0]);
		max_x = std::max(max_x, p[0]);
		min_y = std::min(min_y, p[1]);
		max_y = std::max(max_y, p[1]);
		min_z = std::min(min_z, p[2]);
		max_z = std::max(max_z, p[2]);
	}
	r_col.min_x = min_x;
	r_col.min_y = min_y;
	r_col.min_z = min_z;
	r_col.max_x = max_x;
	r_col.max_y = max_y;
	r_col.max_z = max_z;
}

void build_columns_for_mesh(const ColumnBuildContext &p_ctx, int64_t p_mesh_idx) {
	FootprintColumns &col = p_ctx.columns[p_mesh_idx];
	const int32_t t0 = p_ctx.offsets[p_mesh_idx];
	const int32_t t1 = p_ctx.offsets[p_mesh_idx + 1];
	if (t1 <= t0) {
		return;
	}
	const double *tris = p_ctx.triangles + int64_t(t0) * 9;
	const int32_t tri_count = t1 - t0;
	compute_mesh_bounds(tris, tri_count, col);
	const double span_x = col.max_x - col.min_x;
	const double span_y = col.max_y - col.min_y;
	if (!std::isfinite(span_x) || !std::isfinite(span_y)) {
		col.alloc_failed = true;
		return;
	}
	col.cell_size = std::max(p_ctx.cell_size, std::max(span_x, span_y) / double(p_ctx.max_cells));
	col.count_x = std::clamp(int(std::ceil(span_x / col.cell_size)), 1, p_ctx.max_cells + 1);
	col.count_y = std::clamp(int(std::ceil(span_y / col.cell_size)), 1, p_ctx.max_cells + 1);
	int64_t cells = 0;
	if (!checked_mul_i64(col.count_x, col.count_y, cells) || col.low.resize(cells) != OK || col.high.resize(cells) != OK) {
		col.alloc_failed = true;
		return;
	}
	std::fill_n(col.low.ptrw(), cells, std::numeric_limits<float>::max());
	std::fill_n(col.high.ptrw(), cells, std::numeric_limits<float>::lowest());
	for (int32_t t = 0; t < tri_count; t++) {
		add_triangle_to_columns(tris + int64_t(t) * 9, col);
	}
	col.valid = true;
}

void build_mesh_worker(void *p_userdata, uint32_t p_index) {
	const auto *ctx = static_cast<const ColumnBuildContext *>(p_userdata);
	build_columns_for_mesh(*ctx, int64_t(p_index));
}

bool can_dispatch_parallel(WorkerThreadPool *p_pool, int64_t p_tasks, int p_max_threads) {
	if (p_tasks <= 1 || p_max_threads == 1 || !p_pool || p_pool->get_thread_count() <= 1) {
		return false;
	}
	return p_pool->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			p_pool->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

} // namespace

bool checked_mul_i64(int64_t p_a, int64_t p_b, int64_t &r_out) {
	if (p_a < 0 || p_b < 0) {
		return false;
	}
	if (p_a > 0 && p_b > (std::numeric_limits<int64_t>::max() / p_a)) {
		return false;
	}
	r_out = p_a * p_b;
	return true;
}

bool all_finite(const double *p_data, int64_t p_count) {
	for (int64_t i = 0; i < p_count; i++) {
		if (!std::isfinite(p_data[i])) {
			return false;
		}
	}
	return true;
}

ReachParams reach_for_kind(int32_t p_kind) {
	if (p_kind == KIND_ROAD || p_kind == KIND_DOOR) {
		return { 32.0, 96.0 };
	}
	if (p_kind == KIND_DECAL) {
		return { 16.0, 64.0 };
	}
	return { 24.0, 64.0 };
}

namespace {

bool invert3(const double *p_a, double *r_dst) {
	const double det = p_a[0] * (p_a[4] * p_a[8] - p_a[5] * p_a[7]) -
			p_a[1] * (p_a[3] * p_a[8] - p_a[5] * p_a[6]) +
			p_a[2] * (p_a[3] * p_a[7] - p_a[4] * p_a[6]);
	if (!std::isfinite(det) || std::abs(det) < k_det_eps) {
		return false;
	}
	const double k = 1.0 / det;
	r_dst[0] = (p_a[4] * p_a[8] - p_a[5] * p_a[7]) * k;
	r_dst[1] = (p_a[2] * p_a[7] - p_a[1] * p_a[8]) * k;
	r_dst[2] = (p_a[1] * p_a[5] - p_a[2] * p_a[4]) * k;
	r_dst[3] = (p_a[5] * p_a[6] - p_a[3] * p_a[8]) * k;
	r_dst[4] = (p_a[0] * p_a[8] - p_a[2] * p_a[6]) * k;
	r_dst[5] = (p_a[2] * p_a[3] - p_a[0] * p_a[5]) * k;
	r_dst[6] = (p_a[3] * p_a[7] - p_a[4] * p_a[6]) * k;
	r_dst[7] = (p_a[1] * p_a[6] - p_a[0] * p_a[7]) * k;
	r_dst[8] = (p_a[0] * p_a[4] - p_a[1] * p_a[3]) * k;
	return all_finite(r_dst, 9);
}

} // namespace

bool compute_reach_bounds(const DetailMaskSpec &p_spec, int64_t p_f, Rect2d &r_rect) {
	const double *m = p_spec.world_to_local.ptr() + p_f * 12;
	const double mat[9] = { m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10] };
	double l[9];
	const ReachParams reach = reach_for_kind(p_spec.kinds.ptr()[p_f]);
	const double pad_local = (reach.margin + reach.falloff) / p_spec.scales.ptr()[p_f];
	if (!invert3(mat, l) || !std::isfinite(pad_local)) {
		return false;
	}
	const double tx = -(l[0] * m[3] + l[1] * m[7] + l[2] * m[11]);
	const double ty = -(l[3] * m[3] + l[4] * m[7] + l[5] * m[11]);
	const double *mn = p_spec.bounds_min.ptr() + p_f * 3;
	const double *mx = p_spec.bounds_max.ptr() + p_f * 3;
	double min_x = std::numeric_limits<double>::max();
	double min_y = std::numeric_limits<double>::max();
	double max_x = std::numeric_limits<double>::lowest();
	double max_y = std::numeric_limits<double>::lowest();
	for (int c = 0; c < 8; c++) {
		const double px = (c & 1) != 0 ? mx[0] + pad_local : mn[0] - pad_local;
		const double py = (c & 2) != 0 ? mx[1] + pad_local : mn[1] - pad_local;
		const double pz = (c & 4) != 0 ? mx[2] + pad_local : mn[2] - pad_local;
		const double wx = l[0] * px + l[1] * py + l[2] * pz + tx;
		const double wy = l[3] * px + l[4] * py + l[5] * pz + ty;
		min_x = std::min(min_x, wx);
		max_x = std::max(max_x, wx);
		min_y = std::min(min_y, wy);
		max_y = std::max(max_y, wy);
	}
	const double corners[4] = { min_x - 1.0, min_y - 1.0, max_x + 1.0, max_y + 1.0 };
	r_rect = { corners[0], corners[1], corners[2], corners[3] };
	return all_finite(corners, 4);
}

void dispatch_group(void (*p_fn)(void *, uint32_t), void *p_ctx, int64_t p_count, int p_max_threads, const char *p_label) {
	if (p_count <= 0) {
		return;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (!can_dispatch_parallel(pool, p_count, p_max_threads)) {
		for (int64_t i = 0; i < p_count; i++) {
			p_fn(p_ctx, uint32_t(i));
		}
		return;
	}
	const int cap = std::max(1, std::min(int(p_count), pool->get_thread_count()));
	const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(p_fn, p_ctx, int(p_count), tasks, true, p_label);
	pool->wait_for_group_task_completion(gid);
}

bool build_all_columns(const DetailMaskSpec &p_spec, Vector<FootprintColumns> &r_columns, int64_t &r_built) {
	r_built = 0;
	if (p_spec.mesh_count <= 0) {
		return true;
	}
	if (r_columns.resize(p_spec.mesh_count) != OK) {
		return false;
	}
	ColumnBuildContext ctx;
	ctx.triangles = p_spec.mesh_triangles.ptr();
	ctx.offsets = p_spec.mesh_tri_offsets.ptr();
	ctx.cell_size = p_spec.column_cell_size;
	ctx.max_cells = p_spec.column_max_cells;
	ctx.columns = r_columns.ptrw();
	dispatch_group(&build_mesh_worker, &ctx, p_spec.mesh_count, p_spec.max_threads, "GardenBakerDetailCols");
	for (int64_t m = 0; m < p_spec.mesh_count; m++) {
		if (r_columns.ptr()[m].alloc_failed) {
			return false;
		}
		if (r_columns.ptr()[m].valid) {
			r_built++;
		}
	}
	return true;
}

double column_distance(const FootprintColumns &p_col, const double *p_pt, double p_max_dist) {
	const int i0 = std::max(0, column_of(p_pt[0] - p_max_dist - p_col.min_x, p_col.cell_size, p_col.count_x));
	const int i1 = std::min(p_col.count_x - 1, column_of(p_pt[0] + p_max_dist - p_col.min_x, p_col.cell_size, p_col.count_x));
	const int j0 = std::max(0, column_of(p_pt[1] - p_max_dist - p_col.min_y, p_col.cell_size, p_col.count_y));
	const int j1 = std::min(p_col.count_y - 1, column_of(p_pt[1] + p_max_dist - p_col.min_y, p_col.cell_size, p_col.count_y));
	double best2 = p_max_dist * p_max_dist;
	const float *lo_ptr = p_col.low.ptr();
	const float *hi_ptr = p_col.high.ptr();
	for (int j = j0; j <= j1; j++) {
		const double cy0 = p_col.min_y + double(j) * p_col.cell_size;
		const double cy1 = std::min(cy0 + p_col.cell_size, p_col.max_y);
		const double dy = std::max(std::max(cy0 - p_pt[1], p_pt[1] - cy1), 0.0);
		if (dy * dy >= best2) {
			continue;
		}
		for (int i = i0; i <= i1; i++) {
			const int c = j * p_col.count_x + i;
			if (lo_ptr[c] > hi_ptr[c]) {
				continue;
			}
			const double cx0 = p_col.min_x + double(i) * p_col.cell_size;
			const double cx1 = std::min(cx0 + p_col.cell_size, p_col.max_x);
			const double dx = std::max(std::max(cx0 - p_pt[0], p_pt[0] - cx1), 0.0);
			const double dz = std::max(std::max(double(lo_ptr[c]) - p_pt[2], p_pt[2] - double(hi_ptr[c])), 0.0);
			const double d2 = dx * dx + dy * dy + dz * dz;
			best2 = std::min(best2, d2);
			if (best2 == 0.0) {
				return 0.0;
			}
		}
	}
	return std::sqrt(best2);
}

} // namespace detail_mask_internal
} // namespace GardenBaker
