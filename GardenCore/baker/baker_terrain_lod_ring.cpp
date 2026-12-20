/**************************************************************************/
/*  baker_terrain_lod_ring.cpp                                            */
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

namespace GardenBaker {
namespace terrain_lod_detail {

namespace {

bool touches(const NodeId &p_id, const int32_t p_rect[4]) {
	const int32_t mx = p_id.min_cell_x();
	const int32_t my = p_id.min_cell_y();
	const int32_t sz = p_id.size_cells();
	return mx < p_rect[0] + p_rect[2] && mx + sz > p_rect[0] &&
			my < p_rect[1] + p_rect[3] && my + sz > p_rect[1];
}

float ring_bilinear(const RingData &p_ring, const float *p_vals, int p_ch_count, int p_ch, int64_t p_i, int64_t p_j) {
	const int64_t i0 = int64_t(p_ring.min_cell_x) * k_patch_quads;
	const int64_t j0 = int64_t(p_ring.min_cell_y) * k_patch_quads;
	const double u = std::clamp(double(p_i - i0) / double(k_ring_stride), 0.0, double(p_ring.points_x - 1));
	const double v = std::clamp(double(p_j - j0) / double(k_ring_stride), 0.0, double(p_ring.points_y - 1));
	const int32_t x0 = std::min(int32_t(u), p_ring.points_x - 2);
	const int32_t y0 = std::min(int32_t(v), p_ring.points_y - 2);
	const double fx = u - double(x0);
	const double fy = v - double(y0);
	const int64_t a = int64_t(y0) * p_ring.points_x + x0;
	const double south = double(p_vals[a * p_ch_count + p_ch]) * (1.0 - fx) + double(p_vals[(a + 1) * p_ch_count + p_ch]) * fx;
	const double north = double(p_vals[(a + p_ring.points_x) * p_ch_count + p_ch]) * (1.0 - fx) +
			double(p_vals[(a + p_ring.points_x + 1) * p_ch_count + p_ch]) * fx;
	return float(south * (1.0 - fy) + north * fy);
}

bool rect_aligned_to_ring(int32_t p_x, int32_t p_y, int32_t p_w, int32_t p_h) {
	const int32_t mask = (1 << k_ring_level) - 1;
	return ((p_x | p_y | p_w | p_h) & mask) == 0;
}

bool parse_ring_colours(const Dictionary &p_rd, int64_t p_pts, RingData &r_ring, String &r_error) {
	const PackedFloat32Array colours = p_rd.get("colours", PackedFloat32Array());
	if (colours.size() == 0) {
		return true;
	}
	int64_t expected = 0;
	if (mul_overflows_i64(p_pts, k_colour_channels, expected) || colours.size() != expected ||
			!all_finite(colours.ptr(), colours.size())) {
		r_error = "ring colours invalid or non-finite";
		return false;
	}
	r_ring.colours.assign(colours.ptr(), colours.ptr() + colours.size());
	r_ring.has_colours = true;
	return true;
}

} // namespace

bool parse_ring_data(const Dictionary &p_spec, RingData &r_ring, String &r_error) {
	if (!p_spec.has("ring") || p_spec["ring"].get_type() != Variant::DICTIONARY) {
		return true;
	}
	const Dictionary rd = p_spec["ring"];
	r_ring.min_cell_x = int32_t(int64_t(rd.get("min_cell_x", 0)));
	r_ring.min_cell_y = int32_t(int64_t(rd.get("min_cell_y", 0)));
	r_ring.width_cells = int32_t(int64_t(rd.get("width_cells", 0)));
	r_ring.height_cells = int32_t(int64_t(rd.get("height_cells", 0)));
	if (r_ring.width_cells <= 0 || r_ring.height_cells <= 0 ||
			r_ring.width_cells > k_max_cell_span || r_ring.height_cells > k_max_cell_span) {
		r_error = "ring dimensions out of range";
		return false;
	}
	r_ring.points_x = r_ring.width_cells * k_ring_points_per_cell + 1;
	r_ring.points_y = r_ring.height_cells * k_ring_points_per_cell + 1;
	const int64_t pts = int64_t(r_ring.points_x) * int64_t(r_ring.points_y);
	const PackedFloat32Array heights = rd.get("heights", PackedFloat32Array());
	if (heights.size() != pts || !all_finite(heights.ptr(), heights.size())) {
		r_error = "ring heights invalid or non-finite";
		return false;
	}
	r_ring.heights.assign(heights.ptr(), heights.ptr() + pts);
	r_ring.present = parse_ring_colours(rd, pts, r_ring, r_error);
	return r_ring.present;
}

bool compute_ring_layout(const HeightField &p_hf, const RingData &p_ring, RingLayout &r_lay, String &r_error) {
	const int64_t bw = int64_t(p_hf.max_x) - int64_t(p_hf.min_x) + 1;
	const int64_t bh = int64_t(p_hf.max_y) - int64_t(p_hf.min_y) + 1;
	if (bw <= 0 || bh <= 0 || bw > k_max_cell_span || bh > k_max_cell_span) {
		r_error = "height cell bounds span out of range";
		return false;
	}
	const int32_t ox = p_hf.min_x - k_ring_align * ceil_div(std::max(0, p_hf.min_x - p_ring.min_cell_x), k_ring_align);
	const int32_t oy = p_hf.min_y - k_ring_align * ceil_div(std::max(0, p_hf.min_y - p_ring.min_cell_y), k_ring_align);
	const int32_t w = std::max(p_hf.max_x, p_ring.min_cell_x + p_ring.width_cells - 1) - ox + 1;
	const int32_t h = std::max(p_hf.max_y, p_ring.min_cell_y + p_ring.height_cells - 1) - oy + 1;
	int32_t root = k_ring_level;
	while (root < k_max_ring_root_level && (1 << root) < std::max(w, h)) {
		root++;
	}
	if ((1 << root) < std::max(w, h)) {
		r_error = "ring tree exceeds maximum root level";
		return false;
	}
	r_lay = { ox, oy, w, h, root, p_hf.min_x - ox, p_hf.min_y - oy, int32_t(bw), int32_t(bh),
		p_ring.min_cell_x - ox, p_ring.min_cell_y - oy, p_ring.width_cells, p_ring.height_cells };
	if (!rect_aligned_to_ring(r_lay.box_x, r_lay.box_y, r_lay.box_w, r_lay.box_h) ||
			!rect_aligned_to_ring(r_lay.ring_x, r_lay.ring_y, r_lay.ring_w, r_lay.ring_h)) {
		r_error = "ring and LAND box must align to 16-cell boundaries";
		return false;
	}
	return true;
}

bool RingData::covers(int64_t p_i, int64_t p_j) const {
	const int64_t i0 = int64_t(min_cell_x) * k_patch_quads;
	const int64_t j0 = int64_t(min_cell_y) * k_patch_quads;
	return present && p_i >= i0 && p_j >= j0 &&
			p_i <= i0 + int64_t(width_cells) * k_patch_quads &&
			p_j <= j0 + int64_t(height_cells) * k_patch_quads;
}

float RingData::sample_height(int64_t p_i, int64_t p_j) const { return ring_bilinear(*this, heights.data(), 1, 0, p_i, p_j); }

void RingData::sample_colour(int64_t p_i, int64_t p_j, float r_rgba[4]) const {
	for (int c = 0; c < k_colour_channels; c++) {
		r_rgba[c] = ring_bilinear(*this, colours.data(), k_colour_channels, c, p_i, p_j);
	}
}

bool RingLayout::in_box(const NodeId &p_id) const {
	const int32_t mx = p_id.min_cell_x();
	const int32_t my = p_id.min_cell_y();
	const int32_t sz = p_id.size_cells();
	return mx >= box_x && my >= box_y && mx + sz <= box_x + box_w && my + sz <= box_y + box_h;
}

bool RingLayout::exists(const NodeId &p_id) const {
	if (p_id.level < k_ring_level) {
		return in_box(p_id);
	}
	const int32_t box_rect[4] = { box_x, box_y, box_w, box_h };
	const int32_t ring_rect[4] = { ring_x, ring_y, ring_w, ring_h };
	return touches(p_id, box_rect) || touches(p_id, ring_rect);
}

} // namespace terrain_lod_detail
} // namespace GardenBaker
