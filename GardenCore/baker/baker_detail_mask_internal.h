/**************************************************************************/
/*  baker_detail_mask_internal.h                                          */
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

#include "core/templates/vector.h"
#include "core/variant/variant.h"

#include <cstdint>

namespace GardenBaker {
namespace detail_mask_internal {

constexpr int k_default_size = 129;
constexpr int k_max_size = 4097;
constexpr int k_default_bin_samples = 8;
constexpr double k_default_cell_size_fo4 = 4096.0;
constexpr double k_default_column_cell_size = 32.0;
constexpr int k_default_column_max_cells = 128;
constexpr int k_max_column_cells = 1024;
constexpr int64_t k_max_footprints = int64_t(1) << 20;
constexpr int64_t k_max_bin_entries = int64_t(1) << 24;
constexpr int k_rows_per_task = 8;
constexpr int k_max_clipped = 8;
constexpr double k_det_eps = 1e-12;

enum FootprintKind {
	KIND_OBJECT = 0,
	KIND_ROAD = 1,
	KIND_DOOR = 2,
	KIND_DECAL = 3,
};

struct FootprintColumns {
	bool valid = false;
	bool alloc_failed = false;
	double min_x = 0.0;
	double min_y = 0.0;
	double min_z = 0.0;
	double max_x = 0.0;
	double max_y = 0.0;
	double max_z = 0.0;
	int count_x = 0;
	int count_y = 0;
	double cell_size = 32.0;
	Vector<float> low;
	Vector<float> high;
};

struct DetailMaskSpec {
	int grid_x = 0;
	int grid_y = 0;
	int size = k_default_size;
	int bin_samples = k_default_bin_samples;
	double cell_size_fo4 = k_default_cell_size_fo4;
	double column_cell_size = k_default_column_cell_size;
	int column_max_cells = k_default_column_max_cells;
	int max_threads = 0;
	int64_t footprint_count = 0;
	int64_t mesh_count = 0;
	PackedFloat64Array heights;
	PackedFloat64Array world_to_local;
	PackedFloat64Array bounds_min;
	PackedFloat64Array bounds_max;
	PackedFloat64Array scales;
	PackedInt32Array kinds;
	PackedInt32Array mesh_indices;
	PackedFloat64Array mesh_triangles;
	PackedInt32Array mesh_tri_offsets;
};

struct ReachParams {
	double margin = 24.0;
	double falloff = 64.0;
};

struct Rect2d {
	double min_x = 0.0;
	double min_y = 0.0;
	double max_x = 0.0;
	double max_y = 0.0;
};

bool checked_mul_i64(int64_t p_a, int64_t p_b, int64_t &r_out);
bool all_finite(const double *p_data, int64_t p_count);
ReachParams reach_for_kind(int32_t p_kind);
bool compute_reach_bounds(const DetailMaskSpec &p_spec, int64_t p_f, Rect2d &r_rect);
void dispatch_group(void (*p_fn)(void *, uint32_t), void *p_ctx, int64_t p_count, int p_max_threads, const char *p_label);
bool build_all_columns(const DetailMaskSpec &p_spec, Vector<FootprintColumns> &r_columns, int64_t &r_built);
double column_distance(const FootprintColumns &p_col, const double *p_pt, double p_max_dist);

} // namespace detail_mask_internal
} // namespace GardenBaker
