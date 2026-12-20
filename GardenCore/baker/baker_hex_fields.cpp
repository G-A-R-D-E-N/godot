/**************************************************************************/
/*  baker_hex_fields.cpp                                                  */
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

#include "baker_hex_fields.h"

#include "baker_hex_fft.h"

#include "core/templates/vector.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace GardenBaker {

namespace {

constexpr double HEX_MIN_NZ = 0.05; // NormalToHeight.MinNz
constexpr double HEX_MIN_SLOPE_VARIANCE = 1e-5; // Fo4HexTiling.MinSlopeVariance
constexpr double HEX_MAX_SEAM_RATIO_CAP = 1e6; // Fo4HexTiling.MaxSeamRatioCap
constexpr int64_t HEX_MAX_CELLS = int64_t(1) << 28;

bool is_pow2_side(int p_n) {
	return p_n > 0 && (p_n & (p_n - 1)) == 0;
}

int wrap_index(int p_v, int p_n) {
	const int m = p_v % p_n;
	return m < 0 ? m + p_n : m;
}

Error check_field_input(const std::vector<uint8_t> &p_px, int p_w, int p_h, int p_bpp, int p_channels) {
	if (!is_pow2_side(p_w) || !is_pow2_side(p_h)) {
		return ERR_INVALID_PARAMETER;
	}
	if (p_bpp < p_channels) {
		return ERR_INVALID_PARAMETER;
	}
	const int64_t needed = static_cast<int64_t>(p_w) * p_h * p_bpp;
	if (static_cast<int64_t>(p_px.size()) < needed) {
		return ERR_INVALID_PARAMETER;
	}
	return OK;
}

Error shrink_dims(int p_w, int p_h, int p_max_side, int &r_w, int &r_h, int &r_factor) {
	if (p_max_side == 0) {
		return ERR_INVALID_PARAMETER;
	}
	int factor = std::max(1, std::max(p_w, p_h) / p_max_side);
	factor = std::min(factor, std::min(p_w, p_h));
	// Factor must divide both sides: the grid mapping indexes up to side / factor.
	if (p_w % factor != 0 || p_h % factor != 0) {
		return ERR_INVALID_PARAMETER;
	}
	r_w = p_w / factor;
	r_h = p_h / factor;
	r_factor = factor;
	return OK;
}

Error wrap_ratio(const double *p_g, int p_w, int p_h, bool p_columns, bool p_differenced, double &r_ratio) {
	const int along = p_columns ? p_w : p_h;
	const int across = p_columns ? p_h : p_w;
	r_ratio = 0.0;
	if (along < 2) {
		return OK;
	}
	Vector<double> pair;
	if (pair.resize(along) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	double *pr = pair.ptrw();
	for (int i = 0; i < along; i++) {
		pr[i] = 0.0;
	}
	for (int s = 0; s < across; s++) {
		for (int t = 0; t < along; t++) {
			const int64_t i = p_columns ? (static_cast<int64_t>(s) * p_w + t) : (static_cast<int64_t>(t) * p_w + s);
			double v = p_g[i];
			if (!p_differenced) {
				const int64_t j = p_columns ? (static_cast<int64_t>(s) * p_w + (t + 1) % p_w) : (static_cast<int64_t>((t + 1) % p_h) * p_w + s);
				v -= p_g[j];
			}
			pr[t] += v * v;
		}
	}
	const double edge = pr[along - 1] / across;
	double rest = 0.0;
	for (int t = 0; t < along - 1; t++) {
		rest = std::max(rest, pr[t] / across);
	}
	r_ratio = edge > 0 ? std::min(edge / std::max(rest, 1e-18), HEX_MAX_SEAM_RATIO_CAP) : 0.0;
	return OK;
}

Error correlate_fields(Vector<double> &p_p, Vector<double> &p_q, int p_w, int p_h, bool p_differenced, HexField &r_out) {
	const int64_t count64 = static_cast<int64_t>(p_w) * p_h;
	const int count = static_cast<int>(count64);
	HexField out;
	Vector<double> *grids[2] = { &p_p, &p_q };
	double vars[2] = { 0.0, 0.0 };
	double total = 0.0;
	double density = 0.0;
	for (int k = 0; k < 2; k++) {
		double *g = grids[k]->ptrw();
		double sum = 0.0;
		for (int i = 0; i < count; i++) {
			sum += g[i];
		}
		const double mean = sum / count;
		double v = 0.0;
		double l1 = 0.0;
		for (int i = 0; i < count; i++) {
			g[i] -= mean;
			v += g[i] * g[i];
			l1 += std::abs(g[i]);
		}
		vars[k] = v / count;
		total += vars[k];
		density += (l1 / count) * (l1 / count);
	}
	if (!(total >= HEX_MIN_SLOPE_VARIANCE)) {
		out.flat = true;
		r_out = std::move(out);
		return OK;
	}
	density /= total;
	double seam = 0.0;
	for (int k = 0; k < 2; k++) {
		if (!(vars[k] >= HEX_MIN_SLOPE_VARIANCE * 0.01)) {
			continue;
		}
		double *re = grids[k]->ptrw();
		double ratio = 0.0;
		if (p_differenced) {
			if (wrap_ratio(re, p_w, p_h, k == 0, true, ratio) != OK) {
				return ERR_OUT_OF_MEMORY;
			}
			seam = std::max(seam, ratio);
		} else {
			double ratio_c = 0.0;
			double ratio_r = 0.0;
			if (wrap_ratio(re, p_w, p_h, true, false, ratio_c) != OK || wrap_ratio(re, p_w, p_h, false, false, ratio_r) != OK) {
				return ERR_OUT_OF_MEMORY;
			}
			seam = std::max(seam, std::max(ratio_c, ratio_r));
		}
		Vector<double> im;
		if (im.resize(count) != OK) {
			return ERR_OUT_OF_MEMORY;
		}
		double *im_w = im.ptrw();
		for (int i = 0; i < count; i++) {
			im_w[i] = 0.0;
		}
		if (hex_fft2(re, im_w, p_w, p_h, false) != OK) {
			return ERR_INVALID_PARAMETER;
		}
		for (int i = 0; i < count; i++) {
			re[i] = re[i] * re[i] + im_w[i] * im_w[i];
			im_w[i] = 0.0;
		}
		if (hex_fft2(re, im_w, p_w, p_h, true) != OK) {
			return ERR_INVALID_PARAMETER;
		}
		const double r0 = re[0];
		for (int i = 0; i < count; i++) {
			re[i] /= r0;
		}
		HexChannel ch;
		ch.r = *grids[k];
		ch.width = p_w;
		ch.height = p_h;
		out.channels.push_back(std::move(ch));
	}
	out.flat = false;
	out.seam = seam;
	out.density = std::min(density, 1.0);
	r_out = std::move(out);
	return OK;
}

Error make_grid(int p_count, Vector<double> &r_grid) {
	if (r_grid.resize(p_count) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	double *g = r_grid.ptrw();
	for (int i = 0; i < p_count; i++) {
		g[i] = 0.0;
	}
	return OK;
}

} // namespace

double HexChannel::at(double p_u, double p_v) const {
	const double fu = p_u - std::floor(p_u);
	const double fv = p_v - std::floor(p_v);
	const double x = fu * width;
	const double y = fv * height;
	const int ix = static_cast<int>(std::floor(x));
	const int iy = static_cast<int>(std::floor(y));
	const double fx = x - ix;
	const double fy = y - iy;
	const int x0 = wrap_index(ix, width);
	const int y0 = wrap_index(iy, height);
	const int x1 = (x0 + 1) % width;
	const int y1 = (y0 + 1) % height;
	const double *rp = r.ptr();
	const double r00 = rp[static_cast<int64_t>(y0) * width + x0];
	const double r01 = rp[static_cast<int64_t>(y0) * width + x1];
	const double r10 = rp[static_cast<int64_t>(y1) * width + x0];
	const double r11 = rp[static_cast<int64_t>(y1) * width + x1];
	return (r00 * (1.0 - fx) + r01 * fx) * (1.0 - fy) + (r10 * (1.0 - fx) + r11 * fx) * fy;
}

double HexChannel::far_max(double p_radius_tiles) const {
	double far_val = -std::numeric_limits<double>::max();
	const double r2 = p_radius_tiles * p_radius_tiles;
	const double *rp = r.ptr();
	for (int row = 0; row < height; row++) {
		const double dy = static_cast<double>(std::min(row, height - row)) / height;
		for (int col = 0; col < width; col++) {
			const double dx = static_cast<double>(std::min(col, width - col)) / width;
			if (dx * dx + dy * dy >= r2) {
				far_val = std::max(far_val, rp[static_cast<int64_t>(row) * width + col]);
			}
		}
	}
	return far_val;
}

Error hex_slope_field(const std::vector<uint8_t> &p_px, int p_w, int p_h, int p_bpp, int p_max_side, HexField &r_out) {
	if (check_field_input(p_px, p_w, p_h, p_bpp, 2) != OK) {
		return ERR_INVALID_PARAMETER;
	}
	int sw = 0;
	int sh = 0;
	int factor = 1;
	if (shrink_dims(p_w, p_h, p_max_side, sw, sh, factor) != OK) {
		return ERR_INVALID_PARAMETER;
	}
	if (static_cast<int64_t>(sw) * sh > HEX_MAX_CELLS) {
		return ERR_INVALID_PARAMETER;
	}
	Vector<double> p;
	Vector<double> q;
	if (make_grid(sw * sh, p) != OK || make_grid(sw * sh, q) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	double *pw = p.ptrw();
	double *qw = q.ptrw();
	for (int r = 0; r < p_h; r++) {
		const int row = (r / factor) * sw;
		for (int c = 0; c < p_w; c++) {
			const int64_t o = (static_cast<int64_t>(r) * p_w + c) * p_bpp;
			const double nx = 2.0 * (p_px[o] / 255.0) - 1.0;
			const double ny = 2.0 * (p_px[o + 1] / 255.0) - 1.0;
			const double nz = std::sqrt(std::max(0.0, 1.0 - nx * nx - ny * ny));
			if (nz <= HEX_MIN_NZ) {
				continue;
			}
			const int i = row + c / factor;
			pw[i] -= nx / nz;
			qw[i] += ny / nz;
		}
	}
	const double inv = 1.0 / (static_cast<double>(factor) * factor);
	for (int i = 0; i < sw * sh; i++) {
		pw[i] *= inv;
		qw[i] *= inv;
	}
	return correlate_fields(p, q, sw, sh, false, r_out);
}

Error hex_albedo_field(const std::vector<uint8_t> &p_px, int p_w, int p_h, int p_bpp, int p_max_side, HexField &r_out) {
	if (check_field_input(p_px, p_w, p_h, p_bpp, 3) != OK) {
		return ERR_INVALID_PARAMETER;
	}
	int sw = 0;
	int sh = 0;
	int factor = 1;
	if (shrink_dims(p_w, p_h, p_max_side, sw, sh, factor) != OK) {
		return ERR_INVALID_PARAMETER;
	}
	if (static_cast<int64_t>(sw) * sh > HEX_MAX_CELLS) {
		return ERR_INVALID_PARAMETER;
	}
	Vector<double> lum;
	if (make_grid(sw * sh, lum) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	double *lw = lum.ptrw();
	for (int r = 0; r < p_h; r++) {
		const int row = (r / factor) * sw;
		for (int c = 0; c < p_w; c++) {
			const int64_t o = (static_cast<int64_t>(r) * p_w + c) * p_bpp;
			lw[row + c / factor] += (0.2126 * p_px[o + 0] + 0.7152 * p_px[o + 1] + 0.0722 * p_px[o + 2]) / 255.0;
		}
	}
	const double inv = 1.0 / (static_cast<double>(factor) * factor);
	Vector<double> p;
	Vector<double> q;
	if (make_grid(sw * sh, p) != OK || make_grid(sw * sh, q) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	double *pw = p.ptrw();
	double *qw = q.ptrw();
	for (int r = 0; r < sh; r++) {
		for (int c = 0; c < sw; c++) {
			const double l = lw[r * sw + c];
			pw[r * sw + c] = (lw[r * sw + (c + 1) % sw] - l) * inv;
			qw[r * sw + c] = (lw[((r + 1) % sh) * sw + c] - l) * inv;
		}
	}
	return correlate_fields(p, q, sw, sh, true, r_out);
}

Error hex_normal_field(const std::vector<uint8_t> &p_px, int p_w, int p_h, int p_bpp, int p_max_side, const HexOptions &p_o, HexField &r_out) {
	Error err = hex_slope_field(p_px, p_w, p_h, p_bpp, p_max_side, r_out);
	if (err != OK) {
		return err;
	}
	if (r_out.flat || !p_o.slab_grids) {
		return OK;
	}
	if (p_bpp == 4) {
		r_out.grid = measure_hex_joints(p_px, p_w, p_h, p_o);
		return OK;
	}
	// measure_hex_joints reads RGBA at a 4-byte stride.
	std::vector<uint8_t> rgba(static_cast<size_t>(p_w) * p_h * 4, 0);
	for (int64_t i = 0; i < static_cast<int64_t>(p_w) * p_h; i++) {
		rgba[static_cast<size_t>(i) * 4 + 0] = p_px[static_cast<size_t>(i) * p_bpp + 0];
		rgba[static_cast<size_t>(i) * 4 + 1] = p_px[static_cast<size_t>(i) * p_bpp + 1];
	}
	r_out.grid = measure_hex_joints(rgba, p_w, p_h, p_o);
	return OK;
}

} // namespace GardenBaker
