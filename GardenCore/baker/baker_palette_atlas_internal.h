/**************************************************************************/
/*  baker_palette_atlas_internal.h                                        */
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

#include "core/object/worker_thread_pool.h"
#include "core/templates/vector.h"
#include "core/variant/array.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <cmath>
#include <cstdint>

namespace GardenBaker {
namespace palette_atlas_detail {

constexpr int k_default_cap = 4096;
constexpr int k_min_cap = 16;
constexpr int k_max_cap = 8192;
constexpr int k_default_pad = 4;
constexpr int k_default_pack_attempts = 64;
constexpr int k_max_pack_attempts = 256;
constexpr double k_default_shrink = 0.95;
constexpr double k_default_max_outside_share = 0.1;
constexpr double k_cell_shift_u = 0.0123;
constexpr double k_cell_shift_v = 0.0371;
constexpr int k_max_level = 15;
constexpr int64_t k_max_grid_cells = 8192LL * 8192LL;
constexpr int64_t k_max_raster_texels = 8192LL * 8192LL;
constexpr int64_t k_max_raster_span = 16384;

struct PaletteAtlasConfig {
	int cap = k_default_cap;
	int pad = k_default_pad;
	int pack_attempts = k_default_pack_attempts;
	double shrink = k_default_shrink;
	double max_outside_share = k_default_max_outside_share;
	int max_threads = 0;
	bool rasterize_all_levels = false;
};

struct PaletteAtlasSpec {
	PackedInt32Array tris;
	PackedFloat32Array rows;
	PackedFloat32Array alpha_rows;
	Vector<double> tex_u;
	Vector<double> tex_v;
	Vector<double> pos_x;
	Vector<double> pos_y;
	Vector<double> pos_z;
	PackedInt32Array levels;
	int vertex_count = 0;
	int diffuse_w = 0;
	int diffuse_h = 0;
	bool has_alpha_rows = false;
	PaletteAtlasConfig cfg;
};

struct UvTri {
	double u0 = 0.0;
	double v0 = 0.0;
	double r0 = 0.0;
	double u1 = 0.0;
	double v1 = 0.0;
	double r1 = 0.0;
	double u2 = 0.0;
	double v2 = 0.0;
	double r2 = 0.0;
};

struct ChartBox {
	double x0 = 0.0;
	double y0 = 0.0;
	double x1 = 0.0;
	double y1 = 0.0;
};

struct ChartResult {
	Vector<int32_t> chart_of;
	Vector<ChartBox> boxes;
	int count = 0;
};

struct ChartBounds {
	Vector<double> bx;
	Vector<double> by;
	Vector<double> bw;
	Vector<double> bh;
	double max_dim = 1.0;
	double box_area = 0.0;
};

struct PackFit {
	Vector<int32_t> x;
	Vector<int32_t> y;
	int w = 0;
	int h = 0;
	bool valid = false;
};

struct BuiltAtlas {
	int width = 0;
	int height = 0;
	double scale = 0.0;
	int chart_count = 0;
	bool has_alpha_rows = false;
	PackedInt32Array vertex;
	PackedFloat32Array uv;
	PackedInt32Array tris;
	PackedFloat32Array rows;
	PackedFloat32Array alpha_rows;
	PackedInt32Array tri_chart;
	PackedFloat64Array affine;
	PackedByteArray outside;
};

struct LevelOutput {
	int level = 0;
	int width = 0;
	int height = 0;
	PackedInt32Array source;
	PackedFloat32Array rows;
	PackedFloat32Array alpha_rows;
	bool ok = false;
};

struct ChartTriRanges {
	Vector<int32_t> offsets;
	Vector<int32_t> tri_indices;
};

struct RasterTarget {
	int32_t *source = nullptr;
	float *rows = nullptr;
	int w = 0;
	int h = 0;
	int chart_id = -1;
	bool outline_only = false;
};

inline double min3(double p_a, double p_b, double p_c) {
	const double m = p_a < p_b ? p_a : p_b;
	return m < p_c ? m : p_c;
}

inline double max3(double p_a, double p_b, double p_c) {
	const double m = p_a > p_b ? p_a : p_b;
	return m > p_c ? m : p_c;
}

inline int index_wrap(int p_i, int p_n) {
	const int r = p_i % p_n;
	return r < 0 ? r + p_n : r;
}

inline bool is_power_of_two_int(int p_v) {
	return p_v > 0 && (p_v & (p_v - 1)) == 0;
}

inline int round_up_pow2_i64(int64_t p_v, int p_max) {
	if (p_v <= 1) {
		return 1;
	}
	if (p_v > p_max) {
		return -1;
	}
	int64_t p = 1;
	while (p < p_v) {
		p <<= 1;
	}
	return p > p_max ? -1 : static_cast<int>(p);
}

inline bool can_use_wtp(int p_count, int p_max_threads) {
	if (p_count <= 1 || p_max_threads == 1) {
		return false;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (wtp == nullptr || wtp->get_thread_count() <= 1) {
		return false;
	}
	return wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

template <typename F>
inline void run_group_cb(void *p_ud, uint32_t p_idx) {
	(*static_cast<F *>(p_ud))(static_cast<int>(p_idx));
}

template <typename F>
inline int parallel_for_range(int p_count, int p_max_threads, const char *p_desc, F &p_body) {
	if (!can_use_wtp(p_count, p_max_threads)) {
		for (int i = 0; i < p_count; i++) {
			p_body(i);
		}
		return 1;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const int pool_threads = wtp->get_thread_count();
	const int cap_threads = (p_max_threads > 1 && p_max_threads < pool_threads) ? p_max_threads : pool_threads;
	const int tasks = p_count < cap_threads ? p_count : cap_threads;
	WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&run_group_cb<F>, &p_body, p_count, tasks, true, p_desc);
	wtp->wait_for_group_task_completion(gid);
	return tasks;
}

struct ChartExtractInput {
	const PackedInt32Array &tris;
	const Vector<double> &x;
	const Vector<double> &y;
	double cell = 1.0;
	int grid = 0;
	double limit = 0.0;
};

struct PackAtlasInput {
	const PaletteAtlasSpec &spec;
	const Vector<double> &x;
	const Vector<double> &y;
	const PackedInt32Array &kept_tris;
	const ChartResult &charts;
	const PackedByteArray &outside;
};

bool stamp_tri_check(int32_t *p_stamp, int p_grid, const UvTri &p_tri, int p_chart, bool p_starts);
void stamp_tri_write(int32_t *p_stamp, int p_grid, const UvTri &p_tri, int p_chart);

bool extract_charts(const ChartExtractInput &p_in, ChartResult &r_out);

bool build_packed_atlas(const PackAtlasInput &p_in, BuiltAtlas &r_atlas, int &r_threads_used);

bool rasterize_atlas_levels(
		const BuiltAtlas &p_atlas,
		const PackedInt32Array &p_levels,
		const PaletteAtlasConfig &p_cfg,
		Vector<LevelOutput> &r_outputs,
		int &r_threads_used);

} // namespace palette_atlas_detail
} // namespace GardenBaker
