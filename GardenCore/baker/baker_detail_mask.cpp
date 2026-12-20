/**************************************************************************/
/*  baker_detail_mask.cpp                                                 */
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

#include "baker_detail_mask.h"

#include "baker_detail_mask_internal.h"
#include "garden_texture_baker.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace GardenBaker {
namespace {

using namespace detail_mask_internal;

struct SampleRange {
	int i0 = 0;
	int j0 = 0;
	int i1 = -1;
	int j1 = -1;
};

struct BinGrid {
	int bins = 1;
	int bin_samples = k_default_bin_samples;
	Vector<SampleRange> ranges;
	Vector<int32_t> offsets;
	Vector<int32_t> items;
	int64_t active_footprints = 0;
};

struct GridOrigin {
	double x0 = 0.0;
	double y0 = 0.0;
	double spacing = 32.0;
};

struct RasterContext {
	const DetailMaskSpec *spec = nullptr;
	const FootprintColumns *columns = nullptr;
	const BinGrid *bins = nullptr;
	const double *heights = nullptr;
	GridOrigin origin;
	uint8_t *mask = nullptr;
};

Dictionary make_error(const char *p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = String(p_msg);
	return out;
}

bool is_numeric(const Variant &p_val) {
	const Variant::Type t = p_val.get_type();
	return t == Variant::INT || t == Variant::FLOAT;
}

bool parse_int_req(const Dictionary &p_spec, const char *p_key, int &r_out) {
	if (!p_spec.has(p_key)) {
		return false;
	}
	const Variant v = p_spec.get(p_key, Variant());
	if (v.get_type() != Variant::INT) {
		return false;
	}
	const int64_t iv = int64_t(v);
	if (iv < std::numeric_limits<int>::min() || iv > std::numeric_limits<int>::max()) {
		return false;
	}
	r_out = int(iv);
	return true;
}

bool parse_int_opt(const Dictionary &p_spec, const char *p_key, int &r_out) {
	return p_spec.has(p_key) ? parse_int_req(p_spec, p_key, r_out) : true;
}

bool parse_double_opt(const Dictionary &p_spec, const char *p_key, double &r_out) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant v = p_spec.get(p_key, Variant());
	if (!is_numeric(v)) {
		return false;
	}
	const double dv = double(v);
	if (!std::isfinite(dv) || dv <= 0.0) {
		return false;
	}
	r_out = dv;
	return true;
}

bool parse_f64_req(const Dictionary &p_spec, const char *p_key, PackedFloat64Array &r_out) {
	if (!p_spec.has(p_key)) {
		return false;
	}
	const Variant v = p_spec.get(p_key, Variant());
	if (v.get_type() != Variant::PACKED_FLOAT64_ARRAY) {
		return false;
	}
	r_out = v;
	return true;
}

bool parse_i32_req(const Dictionary &p_spec, const char *p_key, PackedInt32Array &r_out) {
	if (!p_spec.has(p_key)) {
		return false;
	}
	const Variant v = p_spec.get(p_key, Variant());
	if (v.get_type() != Variant::PACKED_INT32_ARRAY) {
		return false;
	}
	r_out = v;
	return true;
}

bool parse_grid_ints(const Dictionary &p_spec, DetailMaskSpec &r_spec) {
	if (!parse_int_req(p_spec, "grid_x", r_spec.grid_x) || !parse_int_req(p_spec, "grid_y", r_spec.grid_y)) {
		return false;
	}
	if (!parse_int_opt(p_spec, "size", r_spec.size) || !parse_int_opt(p_spec, "bin_samples", r_spec.bin_samples)) {
		return false;
	}
	return parse_int_opt(p_spec, "column_max_cells", r_spec.column_max_cells) &&
			parse_int_opt(p_spec, "max_threads", r_spec.max_threads);
}

bool options_in_range(const DetailMaskSpec &p_spec) {
	if (p_spec.size < 2 || p_spec.size > k_max_size) {
		return false;
	}
	if (p_spec.bin_samples < 1 || p_spec.bin_samples > p_spec.size) {
		return false;
	}
	if (p_spec.column_max_cells < 1 || p_spec.column_max_cells > k_max_column_cells) {
		return false;
	}
	return p_spec.max_threads >= 0;
}

bool parse_options(const Dictionary &p_spec, DetailMaskSpec &r_spec) {
	if (!parse_grid_ints(p_spec, r_spec)) {
		return false;
	}
	if (!parse_double_opt(p_spec, "cell_size_fo4", r_spec.cell_size_fo4)) {
		return false;
	}
	return parse_double_opt(p_spec, "column_cell_size", r_spec.column_cell_size) && options_in_range(r_spec);
}

bool parse_footprint_arrays(const Dictionary &p_spec, DetailMaskSpec &r_spec) {
	if (!parse_f64_req(p_spec, "heights", r_spec.heights) ||
			!parse_f64_req(p_spec, "world_to_local", r_spec.world_to_local)) {
		return false;
	}
	if (!parse_f64_req(p_spec, "bounds_min", r_spec.bounds_min) ||
			!parse_f64_req(p_spec, "bounds_max", r_spec.bounds_max)) {
		return false;
	}
	return parse_f64_req(p_spec, "scales", r_spec.scales) && parse_i32_req(p_spec, "kinds", r_spec.kinds);
}

bool parse_footprints(const Dictionary &p_spec, DetailMaskSpec &r_spec) {
	if (!parse_footprint_arrays(p_spec, r_spec)) {
		return false;
	}
	const int64_t f = r_spec.scales.size();
	if (f < 0 || f > k_max_footprints || r_spec.kinds.size() != f) {
		return false;
	}
	if (r_spec.world_to_local.size() != f * 12) {
		return false;
	}
	if (r_spec.bounds_min.size() != f * 3 || r_spec.bounds_max.size() != f * 3) {
		return false;
	}
	r_spec.footprint_count = f;
	return true;
}

bool parse_meshes(const Dictionary &p_spec, DetailMaskSpec &r_spec) {
	const bool has_tris = p_spec.has("mesh_triangles");
	const bool has_offs = p_spec.has("mesh_tri_offsets");
	if (has_tris != has_offs) {
		return false;
	}
	if (!has_tris) {
		return true;
	}
	if (!parse_f64_req(p_spec, "mesh_triangles", r_spec.mesh_triangles) ||
			!parse_i32_req(p_spec, "mesh_tri_offsets", r_spec.mesh_tri_offsets)) {
		return false;
	}
	if ((r_spec.mesh_triangles.size() % 9) != 0 || r_spec.mesh_tri_offsets.size() < 1) {
		return false;
	}
	r_spec.mesh_count = r_spec.mesh_tri_offsets.size() - 1;
	return true;
}

bool validate_mesh_offsets(const DetailMaskSpec &p_spec) {
	if (p_spec.mesh_count == 0 && p_spec.mesh_tri_offsets.is_empty()) {
		return true;
	}
	const int64_t total_tris = p_spec.mesh_triangles.size() / 9;
	const int32_t *offs = p_spec.mesh_tri_offsets.ptr();
	if (offs[0] != 0 || offs[p_spec.mesh_count] != total_tris) {
		return false;
	}
	for (int64_t m = 0; m < p_spec.mesh_count; m++) {
		if (offs[m + 1] < offs[m]) {
			return false;
		}
	}
	return all_finite(p_spec.mesh_triangles.ptr(), p_spec.mesh_triangles.size());
}

bool valid_single_footprint(const DetailMaskSpec &p_spec, int64_t p_idx) {
	if (!(p_spec.scales.ptr()[p_idx] > 0.0)) {
		return false;
	}
	const int32_t k = p_spec.kinds.ptr()[p_idx];
	if (k < KIND_OBJECT || k > KIND_DECAL) {
		return false;
	}
	const double *mn = p_spec.bounds_min.ptr() + p_idx * 3;
	const double *mx = p_spec.bounds_max.ptr() + p_idx * 3;
	return mn[0] <= mx[0] && mn[1] <= mx[1] && mn[2] <= mx[2];
}

bool validate_footprint_values(const DetailMaskSpec &p_spec) {
	const int64_t f = p_spec.footprint_count;
	if (!all_finite(p_spec.world_to_local.ptr(), f * 12) || !all_finite(p_spec.scales.ptr(), f)) {
		return false;
	}
	if (!all_finite(p_spec.bounds_min.ptr(), f * 3) || !all_finite(p_spec.bounds_max.ptr(), f * 3)) {
		return false;
	}
	for (int64_t i = 0; i < f; i++) {
		if (!valid_single_footprint(p_spec, i)) {
			return false;
		}
	}
	return true;
}

bool parse_and_validate_mesh_indices(const Dictionary &p_spec, DetailMaskSpec &r_spec) {
	if (!p_spec.has("mesh_indices")) {
		return true;
	}
	if (!parse_i32_req(p_spec, "mesh_indices", r_spec.mesh_indices)) {
		return false;
	}
	if (r_spec.mesh_indices.is_empty()) {
		return true;
	}
	if (r_spec.mesh_indices.size() != r_spec.footprint_count) {
		return false;
	}
	const int32_t *ptr = r_spec.mesh_indices.ptr();
	for (int64_t i = 0; i < r_spec.footprint_count; i++) {
		if (ptr[i] < -1 || ptr[i] >= r_spec.mesh_count) {
			return false;
		}
	}
	return true;
}

bool parse_spec_meshes(const Dictionary &p_spec, DetailMaskSpec &r_spec) {
	if (!parse_meshes(p_spec, r_spec)) {
		return false;
	}
	return validate_mesh_offsets(r_spec) && parse_and_validate_mesh_indices(p_spec, r_spec);
}

bool parse_spec_data(const Dictionary &p_spec, int64_t p_samples, DetailMaskSpec &r_spec, const char *&r_err) {
	if (!parse_footprints(p_spec, r_spec) || r_spec.heights.size() != p_samples) {
		r_err = "invalid footprint or heights array layout";
		return false;
	}
	if (!all_finite(r_spec.heights.ptr(), p_samples) || !validate_footprint_values(r_spec)) {
		r_err = "non-finite or out-of-range footprint/height values";
		return false;
	}
	if (!parse_spec_meshes(p_spec, r_spec)) {
		r_err = "invalid mesh triangles, offsets, or mesh_indices";
		return false;
	}
	return true;
}

bool parse_spec(const Dictionary &p_spec, DetailMaskSpec &r_spec, const char *&r_err) {
	if (!parse_options(p_spec, r_spec)) {
		r_err = "invalid grid or option parameters";
		return false;
	}
	int64_t sample_count = 0;
	if (!checked_mul_i64(r_spec.size, r_spec.size, sample_count)) {
		r_err = "mask dimensions overflow";
		return false;
	}
	const double x0 = double(r_spec.grid_x) * r_spec.cell_size_fo4;
	const double y0 = double(r_spec.grid_y) * r_spec.cell_size_fo4;
	if (!std::isfinite(x0) || !std::isfinite(y0)) {
		r_err = "grid origin is not finite";
		return false;
	}
	return parse_spec_data(p_spec, sample_count, r_spec, r_err);
}

int bin_of(int p_sample, int p_bin_samples, int p_bins) {
	return std::clamp(p_sample / p_bin_samples, 0, p_bins - 1);
}

int first_sample(double p_s, int p_size) {
	if (!(p_s > 0.0)) {
		return 0;
	}
	return p_s >= double(p_size) ? p_size : int(std::ceil(p_s));
}

int last_sample(double p_s, int p_size) {
	if (!(p_s >= 0.0)) {
		return -1;
	}
	return p_s >= double(p_size - 1) ? p_size - 1 : int(std::floor(p_s));
}

bool accumulate_bin_counts(const BinGrid &p_bins, const SampleRange &p_r, Vector<int32_t> &r_counts, int64_t &r_total) {
	const int bi0 = bin_of(p_r.i0, p_bins.bin_samples, p_bins.bins);
	const int bi1 = bin_of(p_r.i1, p_bins.bin_samples, p_bins.bins);
	const int bj0 = bin_of(p_r.j0, p_bins.bin_samples, p_bins.bins);
	const int bj1 = bin_of(p_r.j1, p_bins.bin_samples, p_bins.bins);
	const int64_t added = int64_t(bi1 - bi0 + 1) * int64_t(bj1 - bj0 + 1);
	if (added > k_max_bin_entries - r_total) {
		return false;
	}
	int32_t *cnt = r_counts.ptrw();
	for (int bj = bj0; bj <= bj1; bj++) {
		for (int bi = bi0; bi <= bi1; bi++) {
			cnt[bj * p_bins.bins + bi]++;
		}
	}
	r_total += added;
	return true;
}

void scatter_footprint_bins(BinGrid &r_bins, int32_t p_f, const SampleRange &p_r, Vector<int32_t> &r_cursor) {
	const int bi0 = bin_of(p_r.i0, r_bins.bin_samples, r_bins.bins);
	const int bi1 = bin_of(p_r.i1, r_bins.bin_samples, r_bins.bins);
	const int bj0 = bin_of(p_r.j0, r_bins.bin_samples, r_bins.bins);
	const int bj1 = bin_of(p_r.j1, r_bins.bin_samples, r_bins.bins);
	int32_t *cur = r_cursor.ptrw();
	int32_t *items = r_bins.items.ptrw();
	for (int bj = bj0; bj <= bj1; bj++) {
		for (int bi = bi0; bi <= bi1; bi++) {
			items[cur[bj * r_bins.bins + bi]++] = p_f;
		}
	}
}

bool compute_footprint_ranges(const DetailMaskSpec &p_spec, const GridOrigin &p_origin, BinGrid &r_bins, Vector<int32_t> &r_counts, int64_t &r_total) {
	SampleRange *ranges = r_bins.ranges.ptrw();
	for (int64_t f = 0; f < p_spec.footprint_count; f++) {
		Rect2d rect;
		if (!compute_reach_bounds(p_spec, f, rect)) {
			return false;
		}
		const int i0 = first_sample((rect.min_x - p_origin.x0) / p_origin.spacing, p_spec.size);
		const int i1 = last_sample((rect.max_x - p_origin.x0) / p_origin.spacing, p_spec.size);
		const int j0 = first_sample((rect.min_y - p_origin.y0) / p_origin.spacing, p_spec.size);
		const int j1 = last_sample((rect.max_y - p_origin.y0) / p_origin.spacing, p_spec.size);
		if (i0 > i1 || j0 > j1) {
			ranges[f] = { 0, 0, -1, -1 };
			continue;
		}
		ranges[f] = { i0, j0, i1, j1 };
		r_bins.active_footprints++;
		if (!accumulate_bin_counts(r_bins, ranges[f], r_counts, r_total)) {
			return false;
		}
	}
	return true;
}

bool finalize_bin_items(const Vector<int32_t> &p_counts, int64_t p_total, int64_t p_footprints, BinGrid &r_bins) {
	int32_t *offs = r_bins.offsets.ptrw();
	offs[0] = 0;
	for (int64_t b = 0; b < p_counts.size(); b++) {
		offs[b + 1] = offs[b] + p_counts.ptr()[b];
	}
	if (r_bins.items.resize(p_total) != OK) {
		return false;
	}
	Vector<int32_t> cursor;
	if (cursor.resize(r_bins.offsets.size()) != OK) {
		return false;
	}
	std::copy_n(r_bins.offsets.ptr(), r_bins.offsets.size(), cursor.ptrw());
	const SampleRange *ranges = r_bins.ranges.ptr();
	for (int64_t f = 0; f < p_footprints; f++) {
		if (ranges[f].i0 <= ranges[f].i1 && ranges[f].j0 <= ranges[f].j1) {
			scatter_footprint_bins(r_bins, int32_t(f), ranges[f], cursor);
		}
	}
	return true;
}

bool build_bin_grid(const DetailMaskSpec &p_spec, const GridOrigin &p_origin, BinGrid &r_bins) {
	r_bins.bin_samples = p_spec.bin_samples;
	r_bins.bins = std::max(1, (p_spec.size - 1) / p_spec.bin_samples);
	int64_t bin_count = 0;
	if (!checked_mul_i64(r_bins.bins, r_bins.bins, bin_count)) {
		return false;
	}
	Vector<int32_t> counts;
	if (counts.resize(bin_count) != OK || r_bins.offsets.resize(bin_count + 1) != OK ||
			r_bins.ranges.resize(p_spec.footprint_count) != OK) {
		return false;
	}
	std::fill_n(counts.ptrw(), bin_count, 0);
	int64_t total_entries = 0;
	if (!compute_footprint_ranges(p_spec, p_origin, r_bins, counts, total_entries)) {
		return false;
	}
	return finalize_bin_items(counts, total_entries, p_spec.footprint_count, r_bins);
}

double footprint_influence(const RasterContext &p_ctx, int32_t p_f, const double *p_world) {
	const DetailMaskSpec &sp = *p_ctx.spec;
	const double *m = sp.world_to_local.ptr() + int64_t(p_f) * 12;
	const double pt[3] = {
		m[0] * p_world[0] + m[1] * p_world[1] + m[2] * p_world[2] + m[3],
		m[4] * p_world[0] + m[5] * p_world[1] + m[6] * p_world[2] + m[7],
		m[8] * p_world[0] + m[9] * p_world[1] + m[10] * p_world[2] + m[11],
	};
	const double *mn = sp.bounds_min.ptr() + int64_t(p_f) * 3;
	const double *mx = sp.bounds_max.ptr() + int64_t(p_f) * 3;
	const double dx = std::max(std::max(mn[0] - pt[0], pt[0] - mx[0]), 0.0);
	const double dy = std::max(std::max(mn[1] - pt[1], pt[1] - mx[1]), 0.0);
	const double dz = std::max(std::max(mn[2] - pt[2], pt[2] - mx[2]), 0.0);
	const double scale = sp.scales.ptr()[p_f];
	const ReachParams reach = reach_for_kind(sp.kinds.ptr()[p_f]);
	const double limit = reach.margin + reach.falloff;
	double d = std::sqrt(dx * dx + dy * dy + dz * dz) * scale;
	if (d >= limit) {
		return 0.0;
	}
	const int32_t mesh_idx = sp.mesh_indices.is_empty() ? -1 : sp.mesh_indices.ptr()[p_f];
	if (mesh_idx >= 0 && p_ctx.columns[mesh_idx].valid) {
		d = column_distance(p_ctx.columns[mesh_idx], pt, limit / scale) * scale;
	}
	if (d <= reach.margin) {
		return 1.0;
	}
	if (d >= limit) {
		return 0.0;
	}
	const double s = (d - reach.margin) / reach.falloff;
	return 1.0 - s * s * (3.0 - 2.0 * s);
}

uint8_t to_mask_byte(double p_strongest) {
	const double v = std::clamp(255.0 * (1.0 - p_strongest), 0.0, 255.0);
	const double fl = std::floor(v);
	const double frac = v - fl;
	double rounded = fl;
	if (frac > 0.5 || (frac == 0.5 && std::fmod(fl, 2.0) != 0.0)) {
		rounded = fl + 1.0;
	}
	return static_cast<uint8_t>(std::clamp(rounded, 0.0, 255.0));
}

void raster_sample(const RasterContext &p_ctx, int p_i, int p_j, int p_bin_idx) {
	const int32_t b0 = p_ctx.bins->offsets.ptr()[p_bin_idx];
	const int32_t b1 = p_ctx.bins->offsets.ptr()[p_bin_idx + 1];
	if (b0 >= b1) {
		return;
	}
	const int64_t sample_idx = int64_t(p_j) * p_ctx.spec->size + p_i;
	const double world[3] = {
		p_ctx.origin.x0 + double(p_i) * p_ctx.origin.spacing,
		p_ctx.origin.y0 + double(p_j) * p_ctx.origin.spacing,
		p_ctx.heights[sample_idx],
	};
	const SampleRange *ranges = p_ctx.bins->ranges.ptr();
	const int32_t *items = p_ctx.bins->items.ptr();
	double strongest = 0.0;
	for (int32_t b = b0; b < b1; b++) {
		const int32_t f = items[b];
		const SampleRange &r = ranges[f];
		if (p_i < r.i0 || p_i > r.i1 || p_j < r.j0 || p_j > r.j1) {
			continue;
		}
		strongest = std::max(strongest, footprint_influence(p_ctx, f, world));
		if (strongest >= 1.0) {
			break;
		}
	}
	if (strongest > 0.0) {
		p_ctx.mask[sample_idx] = to_mask_byte(strongest);
	}
}

void raster_band_worker(void *p_userdata, uint32_t p_band) {
	const auto *ctx = static_cast<const RasterContext *>(p_userdata);
	const int size = ctx->spec->size;
	const int j0 = int(p_band) * k_rows_per_task;
	const int j1 = std::min(j0 + k_rows_per_task, size);
	for (int j = j0; j < j1; j++) {
		const int bj_base = bin_of(j, ctx->bins->bin_samples, ctx->bins->bins) * ctx->bins->bins;
		for (int i = 0; i < size; i++) {
			const int bin_idx = bj_base + bin_of(i, ctx->bins->bin_samples, ctx->bins->bins);
			raster_sample(*ctx, i, j, bin_idx);
		}
	}
}

Dictionary pack_result(const PackedByteArray &p_mask, const DetailMaskSpec &p_spec, const BinGrid &p_bins, int64_t p_meshes_built) {
	const int64_t n = p_mask.size();
	const uint8_t *ptr = p_mask.ptr();
	int64_t masked = 0;
	for (int64_t i = 0; i < n; i++) {
		if (ptr[i] < 255) {
			masked++;
		}
	}
	Dictionary out;
	out["ok"] = true;
	out["mask"] = p_mask;
	out["size"] = p_spec.size;
	out["all_unmasked"] = masked == 0;
	out["masked_samples"] = masked;
	out["active_footprints"] = p_bins.active_footprints;
	out["meshes_built"] = p_meshes_built;
	out["bins_x"] = p_bins.bins;
	out["bins_y"] = p_bins.bins;
	return out;
}

Dictionary run_raster(const DetailMaskSpec &p_spec, PackedByteArray &r_mask) {
	BinGrid bins;
	bins.bins = std::max(1, (p_spec.size - 1) / p_spec.bin_samples);
	if (p_spec.footprint_count == 0) {
		return pack_result(r_mask, p_spec, bins, 0);
	}
	Vector<FootprintColumns> columns;
	int64_t meshes_built = 0;
	if (!build_all_columns(p_spec, columns, meshes_built)) {
		return make_error("failed to build triangle footprint columns");
	}
	const GridOrigin origin{
		double(p_spec.grid_x) * p_spec.cell_size_fo4,
		double(p_spec.grid_y) * p_spec.cell_size_fo4,
		p_spec.cell_size_fo4 / double(p_spec.size - 1),
	};
	if (!build_bin_grid(p_spec, origin, bins)) {
		return make_error("failed to build footprint bin grid");
	}
	RasterContext ctx{ &p_spec, columns.ptr(), &bins, p_spec.heights.ptr(), origin, r_mask.ptrw() };
	const int64_t bands = (p_spec.size + k_rows_per_task - 1) / k_rows_per_task;
	dispatch_group(&raster_band_worker, &ctx, bands, p_spec.max_threads, "GardenBakerDetailMask");
	return pack_result(r_mask, p_spec, bins, meshes_built);
}

} // namespace

Dictionary bake_detail_mask_v1(const Dictionary &p_spec) {
	const char *err = nullptr;
	DetailMaskSpec spec;
	if (!parse_spec(p_spec, spec, err)) {
		return make_error(err ? err : "invalid spec");
	}
	const int64_t sample_count = int64_t(spec.size) * int64_t(spec.size);
	PackedByteArray mask;
	if (mask.resize(sample_count) != OK) {
		return make_error("failed to allocate output mask");
	}
	std::fill_n(mask.ptrw(), sample_count, uint8_t(255));
	return run_raster(spec, mask);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_detail_mask_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_detail_mask_v1(p_spec);
}
