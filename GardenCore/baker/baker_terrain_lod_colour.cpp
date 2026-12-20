/**************************************************************************/
/*  baker_terrain_lod_colour.cpp                                          */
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

#include "baker_terrain_lod_pages_internal.h"

#include <cstring>

namespace GardenBaker {
namespace terrain_lod_detail {

namespace {

struct ByteTable {
	const std::unordered_map<CellCoord, int64_t, CellCoordHash> *cells = nullptr;
	const uint8_t *data = nullptr;
	int stride = 0;
};

struct ColourPassArgs {
	const ColourField *cf = nullptr;
	const TreeDesc *tree = nullptr;
	const RingData *ring = nullptr;
	bool surface = false;
	int max_threads = 0;
};

bool parse_colour_defaults(const Dictionary &p_spec, ColourField &r_cf, String &r_error) {
	const uint8_t grey = srgb_linear_to_byte(k_no_layer_grey);
	r_cf.default_rgb[0] = grey;
	r_cf.default_rgb[1] = grey;
	r_cf.default_rgb[2] = grey;
	r_cf.default_angle = encode_angle(k_default_angle_deg);
	r_cf.default_surface[0] = pack_surface_channel(0, k_surface_def_roughness);
	r_cf.default_surface[1] = pack_surface_channel(1, k_surface_def_f0);
	r_cf.default_surface[2] = pack_surface_channel(2, k_surface_def_ao);
	r_cf.default_surface[3] = pack_surface_channel(3, k_surface_def_diffuse_rough);
	if (!p_spec.has("colour_default_rgb")) {
		return true;
	}
	const PackedFloat32Array def_rgb = p_spec.get("colour_default_rgb", PackedFloat32Array());
	if (def_rgb.size() != 3 || !all_finite(def_rgb.ptr(), 3)) {
		r_error = "colour_default_rgb must have 3 finite floats";
		return false;
	}
	for (int c = 0; c < 3; c++) {
		r_cf.default_rgb[c] = srgb_linear_to_byte(def_rgb[c]);
	}
	return true;
}

bool parse_colour_cells(
		const PackedInt32Array &p_coords,
		const PackedByteArray &p_rgb,
		const PackedByteArray &p_angles,
		ColourField &r_cf,
		String &r_error) {
	if (p_coords.size() <= 0 || (p_coords.size() & 1) != 0) {
		r_error = "colour_cell_coords must be non-empty even length";
		return false;
	}
	const int64_t count = p_coords.size() / 2;
	int64_t expected_rgb = 0;
	int64_t expected_ang = 0;
	if (mul_overflows_i64(count, k_cell_rgb_bytes, expected_rgb) || p_rgb.size() != expected_rgb) {
		r_error = "colour_cell_rgb length mismatch";
		return false;
	}
	if (p_angles.size() > 0) {
		if (mul_overflows_i64(count, k_cell_verts, expected_ang) || p_angles.size() != expected_ang) {
			r_error = "colour_cell_angles length mismatch";
			return false;
		}
		r_cf.angle_data = p_angles.ptr();
		r_cf.has_angles = true;
	}
	r_cf.rgb_data = p_rgb.ptr();
	r_cf.rgb_cells.reserve(size_t(count));
	for (int64_t i = 0; i < count; i++) {
		r_cf.rgb_cells[{ p_coords[i * 2], p_coords[i * 2 + 1] }] = i;
	}
	return true;
}

bool parse_surface_cells(const PackedInt32Array &p_coords, const PackedByteArray &p_surf, ColourField &r_cf, String &r_error) {
	if (p_coords.size() == 0 && p_surf.size() == 0) {
		return true;
	}
	if (p_coords.size() <= 0 || (p_coords.size() & 1) != 0) {
		r_error = "surface_cell_coords must be non-empty even length";
		return false;
	}
	const int64_t count = p_coords.size() / 2;
	int64_t expected = 0;
	if (mul_overflows_i64(count, k_cell_surface_bytes, expected) || p_surf.size() != expected) {
		r_error = "surface_cell_data length mismatch";
		return false;
	}
	r_cf.surface_data = p_surf.ptr();
	r_cf.has_surface = true;
	r_cf.surface_cells.reserve(size_t(count));
	for (int64_t i = 0; i < count; i++) {
		r_cf.surface_cells[{ p_coords[i * 2], p_coords[i * 2 + 1] }] = i;
	}
	return true;
}

bool try_sample_bytes(const ByteTable &p_tbl, int64_t p_i, int64_t p_j, uint8_t *r_dst) {
	const int32_t gx = int32_t(floor_div(p_i, k_patch_quads));
	const int32_t gy = int32_t(floor_div(p_j, k_patch_quads));
	const int32_t x = int32_t(p_i - int64_t(gx) * k_patch_quads);
	const int32_t y = int32_t(p_j - int64_t(gy) * k_patch_quads);
	auto copy_at = [&](int32_t p_cx, int32_t p_cy, int32_t p_lx, int32_t p_ly) {
		const auto it = p_tbl.cells->find({ p_cx, p_cy });
		if (it == p_tbl.cells->end()) {
			return false;
		}
		const size_t off = size_t(it->second * k_cell_verts + p_ly * k_patch_verts + p_lx) * size_t(p_tbl.stride);
		std::memcpy(r_dst, p_tbl.data + off, size_t(p_tbl.stride));
		return true;
	};
	return copy_at(gx, gy, x, y) || (x == 0 && copy_at(gx - 1, gy, k_patch_quads, y)) ||
			(y == 0 && copy_at(gx, gy - 1, x, k_patch_quads)) ||
			(x == 0 && y == 0 && copy_at(gx - 1, gy - 1, k_patch_quads, k_patch_quads));
}

uint8_t pack_channel(bool p_surface, int p_ch, float p_val) {
	if (p_surface) {
		return pack_surface_channel(p_ch, p_val);
	}
	return (p_ch < 3) ? srgb_linear_to_byte(p_val) : encode_angle(p_val);
}

struct ColourGrid {
	int32_t width = 0;
	int32_t height = 0;
	std::vector<float> linear;
	std::vector<uint8_t> packed;
};

bool alloc_colour_grid(int32_t p_w, int32_t p_h, ColourGrid &r_grid, String &r_error) {
	int64_t pixels = 0;
	int64_t elems = 0;
	if (p_w <= 0 || p_h <= 0 || mul_overflows_i64(p_w, p_h, pixels) ||
			mul_overflows_i64(pixels, k_colour_channels, elems) || elems > k_max_sample_grid_elems) {
		r_error = "colour sample grid exceeds safe limit";
		return false;
	}
	r_grid.width = p_w;
	r_grid.height = p_h;
	r_grid.linear.resize(size_t(elems));
	r_grid.packed.resize(size_t(elems));
	return true;
}

struct SampleColourCtx {
	const ColourField *cf = nullptr;
	ColourGrid *grid = nullptr;
	int64_t i0 = 0;
	int64_t j0 = 0;
	bool surface = false;
};

void sample_colour_pixel(const SampleColourCtx &p_ctx, int64_t p_i, int64_t p_j, uint8_t *r_pk, float *r_lin) {
	if (p_ctx.surface) {
		const ByteTable st{ &p_ctx.cf->surface_cells, p_ctx.cf->surface_data, k_colour_channels };
		if (!try_sample_bytes(st, p_i, p_j, r_pk)) {
			std::memcpy(r_pk, p_ctx.cf->default_surface, k_colour_channels);
		}
		for (int ch = 0; ch < k_colour_channels; ch++) {
			r_lin[ch] = unpack_surface_channel(ch, r_pk[ch]);
		}
		return;
	}
	const ByteTable ct{ &p_ctx.cf->rgb_cells, p_ctx.cf->rgb_data, 3 };
	if (!try_sample_bytes(ct, p_i, p_j, r_pk)) {
		std::memcpy(r_pk, p_ctx.cf->default_rgb, 3);
	}
	uint8_t ang = p_ctx.cf->default_angle;
	if (p_ctx.cf->has_angles) {
		const ByteTable at{ &p_ctx.cf->rgb_cells, p_ctx.cf->angle_data, 1 };
		try_sample_bytes(at, p_i, p_j, &ang);
	}
	r_pk[3] = ang;
	for (int ch = 0; ch < 3; ch++) {
		r_lin[ch] = srgb_byte_to_linear(r_pk[ch]);
	}
	r_lin[3] = decode_angle(ang);
}

void sample_colour_row(void *p_userdata, uint32_t p_row) {
	const auto *ctx = static_cast<const SampleColourCtx *>(p_userdata);
	ColourGrid &g = *ctx->grid;
	const int64_t j = ctx->j0 + int64_t(p_row);
	float *lin = g.linear.data() + int64_t(p_row) * g.width * k_colour_channels;
	uint8_t *pk = g.packed.data() + int64_t(p_row) * g.width * k_colour_channels;
	for (int32_t c = 0; c < g.width; c++) {
		sample_colour_pixel(*ctx, ctx->i0 + c, j, pk + c * k_colour_channels, lin + c * k_colour_channels);
	}
}

struct RowTap {
	const float *mid = nullptr;
	const float *south = nullptr;
	const float *north = nullptr;
	float row_w = 2.0f;
	int32_t fine_w = 0;
};

float tent_col_sum(const RowTap &p_tap, int32_t p_col, int p_ch) {
	const int64_t idx = int64_t(p_col) * k_colour_channels + p_ch;
	float s = 2.0f * p_tap.mid[idx];
	if (p_tap.south != nullptr) {
		s += p_tap.south[idx];
	}
	if (p_tap.north != nullptr) {
		s += p_tap.north[idx];
	}
	return s;
}

void filter_colour_pixel(const RowTap &p_tap, int32_t p_c, bool p_surface, float *r_lin, uint8_t *r_pk) {
	const int32_t fc = p_c * 2;
	const bool west = (fc - 1) >= 0;
	const bool east = (fc + 1) < p_tap.fine_w;
	const float col_w = 2.0f + float(west) + float(east);
	const float inv = 1.0f / (p_tap.row_w * col_w);
	for (int ch = 0; ch < k_colour_channels; ch++) {
		float sum = 2.0f * tent_col_sum(p_tap, fc, ch);
		if (west) {
			sum += tent_col_sum(p_tap, fc - 1, ch);
		}
		if (east) {
			sum += tent_col_sum(p_tap, fc + 1, ch);
		}
		const float val = sum * inv;
		r_lin[ch] = val;
		r_pk[ch] = pack_channel(p_surface, ch, val);
	}
}

struct FilterColourCtx {
	const ColourGrid *finer = nullptr;
	ColourGrid *coarse = nullptr;
	bool surface = false;
};

void filter_colour_row(void *p_userdata, uint32_t p_row) {
	const auto *ctx = static_cast<const FilterColourCtx *>(p_userdata);
	const ColourGrid &fin = *ctx->finer;
	ColourGrid &crs = *ctx->coarse;
	const int32_t f = int32_t(p_row) * 2;
	const bool has_s = (f - 1) >= 0;
	const bool has_n = (f + 1) < fin.height;
	const float *mid = fin.linear.data() + int64_t(f) * fin.width * k_colour_channels;
	const RowTap tap{ mid,
		has_s ? (mid - int64_t(fin.width) * k_colour_channels) : nullptr,
		has_n ? (mid + int64_t(fin.width) * k_colour_channels) : nullptr,
		2.0f + float(has_s) + float(has_n),
		fin.width };
	float *dst_lin = crs.linear.data() + int64_t(p_row) * crs.width * k_colour_channels;
	uint8_t *dst_pk = crs.packed.data() + int64_t(p_row) * crs.width * k_colour_channels;
	for (int32_t c = 0; c < crs.width; c++) {
		filter_colour_pixel(tap, c, ctx->surface, dst_lin + c * k_colour_channels, dst_pk + c * k_colour_channels);
	}
}

struct ExtractPageCtx {
	const ColourGrid *grid = nullptr;
	const TreeDesc *tree = nullptr;
	int32_t level = 0;
	int32_t across = 0;
	int32_t off_x = 0;
	int32_t off_y = 0;
	uint8_t *out_bytes = nullptr;
};

void extract_colour_page(void *p_userdata, uint32_t p_idx) {
	const auto *ctx = static_cast<const ExtractPageCtx *>(p_userdata);
	const int32_t nx = int32_t(p_idx) % ctx->across;
	const int32_t ny = int32_t(p_idx) / ctx->across;
	const auto it = ctx->tree->node_to_slot.find({ ctx->level, nx + ctx->off_x, ny + ctx->off_y });
	if (it == ctx->tree->node_to_slot.end()) {
		return;
	}
	uint8_t *dst = ctx->out_bytes + it->second * k_colour_page_bytes;
	const int64_t row_bytes = int64_t(k_patch_verts) * k_colour_channels;
	const int64_t src_stride = int64_t(ctx->grid->width) * k_colour_channels;
	const uint8_t *src = ctx->grid->packed.data() + int64_t(ny) * k_patch_quads * src_stride + int64_t(nx) * k_patch_quads * k_colour_channels;
	for (int r = 0; r < k_patch_verts; r++) {
		std::memcpy(dst + int64_t(r) * row_bytes, src + int64_t(r) * src_stride, size_t(row_bytes));
	}
}

struct EncodeRingLevelCtx {
	const RingData *ring = nullptr;
	ColourGrid *grid = nullptr;
	int64_t i0 = 0;
	int64_t j0 = 0;
	bool surface = false;
};

void fill_ring_level4_row(void *p_userdata, uint32_t p_row) {
	const auto *ctx = static_cast<const EncodeRingLevelCtx *>(p_userdata);
	ColourGrid &g = *ctx->grid;
	const int64_t j = ctx->j0 + int64_t(p_row) * k_ring_stride;
	float *lin = g.linear.data() + int64_t(p_row) * g.width * k_colour_channels;
	for (int32_t c = 0; c < g.width; c++) {
		float *fx = lin + c * k_colour_channels;
		const int64_t i = ctx->i0 + int64_t(c) * k_ring_stride;
		if (ctx->surface) {
			fx[0] = k_surface_def_roughness;
			fx[1] = k_surface_def_f0;
			fx[2] = k_surface_def_ao;
			fx[3] = k_surface_def_diffuse_rough;
		} else if (ctx->ring->has_colours && ctx->ring->covers(i, j)) {
			ctx->ring->sample_colour(i, j, fx);
		} else {
			fx[0] = k_outside_linear;
			fx[1] = k_outside_linear;
			fx[2] = k_outside_linear;
			fx[3] = 0.0f;
		}
	}
}

void encode_grid_row(void *p_userdata, uint32_t p_row) {
	const auto *ctx = static_cast<const EncodeRingLevelCtx *>(p_userdata);
	ColourGrid &g = *ctx->grid;
	const float *lin = g.linear.data() + int64_t(p_row) * g.width * k_colour_channels;
	uint8_t *pk = g.packed.data() + int64_t(p_row) * g.width * k_colour_channels;
	const int32_t n = g.width * k_colour_channels;
	for (int32_t k = 0; k < n; k++) {
		pk[k] = pack_channel(ctx->surface, k % k_colour_channels, lin[k]);
	}
}

bool step_colour_level(ColourGrid &r_cur, ColourGrid &r_next, int32_t p_w, int32_t p_h, const ColourPassArgs &p_args, String &r_error) {
	if (!alloc_colour_grid(p_w, p_h, r_next, r_error)) {
		return false;
	}
	FilterColourCtx fctx{ &r_cur, &r_next, p_args.surface };
	dispatch_group_task(&filter_colour_row, &fctx, r_next.height, p_args.max_threads, "GardenTerrainColFilter");
	std::swap(r_cur, r_next);
	return true;
}

bool bake_dense_colours(const ColourPassArgs &p_args, PackedByteArray &r_pages, String &r_error) {
	const TreeDesc &tree = *p_args.tree;
	const int32_t span_x = nodes_across(tree.width_cells, tree.root_level) << tree.root_level;
	const int32_t span_y = nodes_across(tree.height_cells, tree.root_level) << tree.root_level;
	ColourGrid cur, next;
	if (!alloc_colour_grid(span_x * k_patch_quads + 1, span_y * k_patch_quads + 1, cur, r_error)) {
		return false;
	}
	SampleColourCtx sctx{ p_args.cf, &cur, int64_t(tree.origin_cell_x) * k_patch_quads,
		int64_t(tree.origin_cell_y) * k_patch_quads, p_args.surface };
	dispatch_group_task(&sample_colour_row, &sctx, cur.height, p_args.max_threads, "GardenTerrainColSample");
	for (int32_t k = 0; k <= tree.root_level; k++) {
		const int32_t across = nodes_across(tree.width_cells, k);
		const int32_t down = nodes_across(tree.height_cells, k);
		ExtractPageCtx ectx{ &cur, &tree, k, across, 0, 0, r_pages.ptrw() };
		dispatch_group_task(&extract_colour_page, &ectx, int64_t(across) * down, p_args.max_threads, "GardenTerrainColEmit");
		if (k < tree.root_level && !step_colour_level(cur, next, (span_x * k_patch_quads >> (k + 1)) + 1,
				(span_y * k_patch_quads >> (k + 1)) + 1, p_args, r_error)) {
			return false;
		}
	}
	return true;
}

bool bake_ring_colours_box(const ColourPassArgs &p_args, ColourGrid &r_box4, PackedByteArray &r_pages, String &r_error) {
	const TreeDesc &tree = *p_args.tree;
	const RingLayout &lay = tree.layout;
	ColourGrid cur, next;
	if (!alloc_colour_grid(lay.box_w * k_patch_quads + 1, lay.box_h * k_patch_quads + 1, cur, r_error)) {
		return false;
	}
	SampleColourCtx sctx{ p_args.cf, &cur, int64_t(tree.origin_cell_x + lay.box_x) * k_patch_quads,
		int64_t(tree.origin_cell_y + lay.box_y) * k_patch_quads, p_args.surface };
	dispatch_group_task(&sample_colour_row, &sctx, cur.height, p_args.max_threads, "GardenTerrainColSample");
	for (int32_t k = 0; k < k_ring_level; k++) {
		const int32_t across = nodes_across(lay.box_w, k);
		const int32_t down = nodes_across(lay.box_h, k);
		ExtractPageCtx ectx{ &cur, &tree, k, across, lay.box_x >> k, lay.box_y >> k, r_pages.ptrw() };
		dispatch_group_task(&extract_colour_page, &ectx, int64_t(across) * down, p_args.max_threads, "GardenTerrainColEmit");
		if (!step_colour_level(cur, next, (lay.box_w * k_patch_quads >> (k + 1)) + 1,
				(lay.box_h * k_patch_quads >> (k + 1)) + 1, p_args, r_error)) {
			return false;
		}
	}
	r_box4 = std::move(cur);
	return true;
}

bool emit_ring_upper_levels(ColourGrid &r_cur, int32_t p_span_x, int32_t p_span_y, const ColourPassArgs &p_args, PackedByteArray &r_pages, String &r_error) {
	const TreeDesc &tree = *p_args.tree;
	ColourGrid next;
	for (int32_t k = k_ring_level; k <= tree.root_level; k++) {
		const int32_t across = p_span_x >> k;
		const int32_t down = p_span_y >> k;
		ExtractPageCtx ectx{ &r_cur, &tree, k, across, 0, 0, r_pages.ptrw() };
		dispatch_group_task(&extract_colour_page, &ectx, int64_t(across) * down, p_args.max_threads, "GardenTerrainColEmit");
		if (k < tree.root_level && !step_colour_level(r_cur, next, (p_span_x * k_patch_quads >> (k + 1)) + 1,
				(p_span_y * k_patch_quads >> (k + 1)) + 1, p_args, r_error)) {
			return false;
		}
	}
	return true;
}

bool bake_ring_colours(const ColourPassArgs &p_args, PackedByteArray &r_pages, String &r_error) {
	ColourGrid box4, cur;
	if (!bake_ring_colours_box(p_args, box4, r_pages, r_error)) {
		return false;
	}
	const TreeDesc &tree = *p_args.tree;
	const int32_t span_x = nodes_across(tree.width_cells, tree.root_level) << tree.root_level;
	const int32_t span_y = nodes_across(tree.height_cells, tree.root_level) << tree.root_level;
	if (!alloc_colour_grid((span_x * k_patch_quads >> k_ring_level) + 1, (span_y * k_patch_quads >> k_ring_level) + 1, cur, r_error)) {
		return false;
	}
	EncodeRingLevelCtx rctx{ p_args.ring, &cur, int64_t(tree.origin_cell_x) * k_patch_quads,
		int64_t(tree.origin_cell_y) * k_patch_quads, p_args.surface };
	dispatch_group_task(&fill_ring_level4_row, &rctx, cur.height, p_args.max_threads, "GardenTerrainRingCol");
	const int32_t bc0 = tree.layout.box_x * k_patch_quads / k_ring_stride;
	const int32_t br0 = tree.layout.box_y * k_patch_quads / k_ring_stride;
	const size_t copy_bytes = size_t(box4.width) * k_colour_channels * sizeof(float);
	for (int32_t r = 0; r < box4.height; r++) {
		float *dst = cur.linear.data() + (int64_t(br0 + r) * cur.width + bc0) * k_colour_channels;
		std::memcpy(dst, box4.linear.data() + int64_t(r) * box4.width * k_colour_channels, copy_bytes);
	}
	dispatch_group_task(&encode_grid_row, &rctx, cur.height, p_args.max_threads, "GardenTerrainRingEnc");
	return emit_ring_upper_levels(cur, span_x, span_y, p_args, r_pages, r_error);
}

bool run_colour_pass(const ColourPassArgs &p_args, PackedByteArray &r_pages, String &r_error) {
	int64_t total_bytes = 0;
	if (mul_overflows_i64(int64_t(p_args.tree->nodes.size()), k_colour_page_bytes, total_bytes) ||
			r_pages.resize(total_bytes) != OK) {
		r_error = "failed to allocate colour/surface pages buffer";
		return false;
	}
	return p_args.tree->sparse ? bake_ring_colours(p_args, r_pages, r_error) : bake_dense_colours(p_args, r_pages, r_error);
}

} // namespace

bool bake_colour_stage(const Dictionary &p_spec, const TreeDesc &p_tree, const RingData &p_ring, int p_max_threads, Dictionary &r_out, String &r_error) {
	ColourField cf;
	const PackedInt32Array c_coords = p_spec.get("colour_cell_coords", PackedInt32Array());
	const PackedByteArray c_rgb = p_spec.get("colour_cell_rgb", PackedByteArray());
	const PackedByteArray c_ang = p_spec.get("colour_cell_angles", PackedByteArray());
	const PackedInt32Array s_coords = p_spec.get("surface_cell_coords", PackedInt32Array());
	const PackedByteArray s_data = p_spec.get("surface_cell_data", PackedByteArray());
	if (!parse_colour_defaults(p_spec, cf, r_error) || !parse_colour_cells(c_coords, c_rgb, c_ang, cf, r_error) ||
			!parse_surface_cells(s_coords, s_data, cf, r_error)) {
		return false;
	}
	PackedByteArray colour_pages, surface_pages;
	const ColourPassArgs c_args{ &cf, &p_tree, &p_ring, false, p_max_threads };
	const ColourPassArgs s_args{ &cf, &p_tree, &p_ring, true, p_max_threads };
	if (!run_colour_pass(c_args, colour_pages, r_error) || (cf.has_surface && !run_colour_pass(s_args, surface_pages, r_error))) {
		return false;
	}
	r_out["colour_page_count"] = int64_t(p_tree.nodes.size());
	r_out["colour_pages"] = colour_pages;
	r_out["has_surface"] = cf.has_surface;
	r_out["surface_pages"] = surface_pages;
	return true;
}

} // namespace terrain_lod_detail
} // namespace GardenBaker
