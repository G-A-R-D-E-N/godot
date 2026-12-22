/**************************************************************************/
/*  compat_image_resample.cpp                                             */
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

#include "compat_image_internal.h"

#include "core/math/math_defs.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

using GardenImageCompat::ImageConstView;
using GardenImageCompat::ImageMutView;

constexpr double LANCZOS_RADIUS = 3.0;

struct LanczosFilter {
	double sx_scale = 1.0;
	double sy_scale = 1.0;
	double fx = 1.0;
	double fy = 1.0;
	int rx = 3;
	int ry = 3;
};

double lanczos_kernel(double p_x) {
	if (p_x == 0.0) {
		return 1.0;
	}
	if (std::fabs(p_x) >= LANCZOS_RADIUS) {
		return 0.0;
	}
	const double px = Math::PI * p_x;
	return (std::sin(px) / px) * (std::sin(px / LANCZOS_RADIUS) / (px / LANCZOS_RADIUS));
}

struct LanczosRowArgs {
	double cx = 0.0;
	double wy = 0.0;
	double fx = 1.0;
	int sy = 0;
	int x0 = 0;
	int x1 = 0;
};

void accumulate_lanczos_row(const ImageConstView &p_src, const LanczosRowArgs &p_row, double r_acc[4], double &r_wsum) {
	const size_t row_off = static_cast<size_t>(p_row.sy) * static_cast<size_t>(p_src.width);
	const size_t ch = static_cast<size_t>(p_src.channels);
	for (int sx = p_row.x0; sx <= p_row.x1; sx++) {
		const double w = lanczos_kernel((static_cast<double>(sx) - p_row.cx) / p_row.fx) * p_row.wy;
		if (w == 0.0) {
			continue;
		}
		const uint8_t *sp = p_src.data + (row_off + static_cast<size_t>(sx)) * ch;
		for (int c = 0; c < p_src.channels; c++) {
			r_acc[c] += static_cast<double>(sp[c]) * w;
		}
		r_wsum += w;
	}
}

void sample_lanczos_pixel(const ImageConstView &p_src, const LanczosFilter &p_flt, const ImageMutView &p_dst, int p_idx_xy[2]) {
	const double cx = (static_cast<double>(p_idx_xy[0]) + 0.5) * p_flt.sx_scale - 0.5;
	const double cy = (static_cast<double>(p_idx_xy[1]) + 0.5) * p_flt.sy_scale - 0.5;
	const int x0 = std::max(0, static_cast<int>(std::floor(cx)) - p_flt.rx);
	const int x1 = std::min(p_src.width - 1, static_cast<int>(std::floor(cx)) + p_flt.rx);
	const int y0 = std::max(0, static_cast<int>(std::floor(cy)) - p_flt.ry);
	const int y1 = std::min(p_src.height - 1, static_cast<int>(std::floor(cy)) + p_flt.ry);
	double acc[4] = {};
	double wsum = 0.0;
	for (int sy = y0; sy <= y1; sy++) {
		const double wy = lanczos_kernel((static_cast<double>(sy) - cy) / p_flt.fy);
		if (wy != 0.0) {
			accumulate_lanczos_row(p_src, { cx, wy, p_flt.fx, sy, x0, x1 }, acc, wsum);
		}
	}
	const size_t ch = static_cast<size_t>(p_src.channels);
	uint8_t *dp = p_dst.data + (static_cast<size_t>(p_idx_xy[1]) * static_cast<size_t>(p_dst.width) + static_cast<size_t>(p_idx_xy[0])) * ch;
	const double inv = (wsum != 0.0) ? (1.0 / wsum) : 0.0;
	for (int c = 0; c < p_src.channels; c++) {
		dp[c] = static_cast<uint8_t>(std::lround(std::max(0.0, std::min(255.0, acc[c] * inv))));
	}
}

void resample_nearest(const ImageConstView &p_src, const ImageMutView &p_dst) {
	const size_t ch = static_cast<size_t>(p_src.channels);
	for (int y = 0; y < p_dst.height; y++) {
		const int sy = std::min(p_src.height - 1, (y * p_src.height) / p_dst.height);
		const size_t srow = static_cast<size_t>(sy) * static_cast<size_t>(p_src.width);
		const size_t drow = static_cast<size_t>(y) * static_cast<size_t>(p_dst.width);
		for (int x = 0; x < p_dst.width; x++) {
			const int sx = std::min(p_src.width - 1, (x * p_src.width) / p_dst.width);
			std::memcpy(p_dst.data + (drow + static_cast<size_t>(x)) * ch, p_src.data + (srow + static_cast<size_t>(sx)) * ch, ch);
		}
	}
}

void resample_lanczos(const ImageConstView &p_src, const ImageMutView &p_dst) {
	LanczosFilter flt;
	flt.sx_scale = static_cast<double>(p_src.width) / static_cast<double>(p_dst.width);
	flt.sy_scale = static_cast<double>(p_src.height) / static_cast<double>(p_dst.height);
	flt.fx = std::max(1.0, flt.sx_scale);
	flt.fy = std::max(1.0, flt.sy_scale);
	flt.rx = static_cast<int>(std::ceil(LANCZOS_RADIUS * flt.fx));
	flt.ry = static_cast<int>(std::ceil(LANCZOS_RADIUS * flt.fy));
	for (int y = 0; y < p_dst.height; y++) {
		for (int x = 0; x < p_dst.width; x++) {
			int xy[2] = { x, y };
			sample_lanczos_pixel(p_src, flt, p_dst, xy);
		}
	}
}

void sample_bilinear_pixel(const ImageConstView &p_src, int p_dx, int p_dy, const ImageMutView &p_dst) {
	const double fy = ((static_cast<double>(p_dy) + 0.5) * static_cast<double>(p_src.height) / static_cast<double>(p_dst.height)) - 0.5;
	const int y0 = std::max(0, std::min(p_src.height - 1, static_cast<int>(std::floor(fy))));
	const int y1 = std::min(p_src.height - 1, y0 + 1);
	const double ty = std::max(0.0, std::min(1.0, fy - static_cast<double>(y0)));
	const double fx = ((static_cast<double>(p_dx) + 0.5) * static_cast<double>(p_src.width) / static_cast<double>(p_dst.width)) - 0.5;
	const int x0 = std::max(0, std::min(p_src.width - 1, static_cast<int>(std::floor(fx))));
	const int x1 = std::min(p_src.width - 1, x0 + 1);
	const double tx = std::max(0.0, std::min(1.0, fx - static_cast<double>(x0)));
	const size_t ch = static_cast<size_t>(p_src.channels);
	const uint8_t *p00 = p_src.data + (static_cast<size_t>(y0) * static_cast<size_t>(p_src.width) + static_cast<size_t>(x0)) * ch;
	const uint8_t *p10 = p_src.data + (static_cast<size_t>(y0) * static_cast<size_t>(p_src.width) + static_cast<size_t>(x1)) * ch;
	const uint8_t *p01 = p_src.data + (static_cast<size_t>(y1) * static_cast<size_t>(p_src.width) + static_cast<size_t>(x0)) * ch;
	const uint8_t *p11 = p_src.data + (static_cast<size_t>(y1) * static_cast<size_t>(p_src.width) + static_cast<size_t>(x1)) * ch;
	uint8_t *dp = p_dst.data + (static_cast<size_t>(p_dy) * static_cast<size_t>(p_dst.width) + static_cast<size_t>(p_dx)) * ch;
	for (int c = 0; c < p_src.channels; c++) {
		const double top = static_cast<double>(p00[c]) * (1.0 - tx) + static_cast<double>(p10[c]) * tx;
		const double bot = static_cast<double>(p01[c]) * (1.0 - tx) + static_cast<double>(p11[c]) * tx;
		dp[c] = static_cast<uint8_t>(std::lround(std::max(0.0, std::min(255.0, top * (1.0 - ty) + bot * ty))));
	}
}

void write_box_pixel(const uint8_t *const p_samples[4], int p_ch, bool p_renormalize, uint8_t *r_dp) {
	if (!p_renormalize || p_ch < 3) {
		for (int c = 0; c < p_ch; c++) {
			const uint32_t sum = p_samples[0][c] + p_samples[1][c] + p_samples[2][c] + p_samples[3][c];
			r_dp[c] = static_cast<uint8_t>((sum + 2u) >> 2);
		}
		return;
	}
	float nx = 0.0f;
	float ny = 0.0f;
	float nz = 0.0f;
	for (int s = 0; s < 4; s++) {
		nx += (static_cast<float>(p_samples[s][0]) / 255.0f) * 2.0f - 1.0f;
		ny += (static_cast<float>(p_samples[s][1]) / 255.0f) * 2.0f - 1.0f;
		nz += (static_cast<float>(p_samples[s][2]) / 255.0f) * 2.0f - 1.0f;
	}
	const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
	if (len > 1e-6f) {
		nx /= len;
		ny /= len;
		nz /= len;
	} else {
		nx = 0.0f;
		ny = 0.0f;
		nz = 1.0f;
	}
	r_dp[0] = GardenImageCompat::clamp_u8_round(nx * 0.5f + 0.5f);
	r_dp[1] = GardenImageCompat::clamp_u8_round(ny * 0.5f + 0.5f);
	r_dp[2] = GardenImageCompat::clamp_u8_round(nz * 0.5f + 0.5f);
	if (p_ch == 4) {
		const uint32_t a = p_samples[0][3] + p_samples[1][3] + p_samples[2][3] + p_samples[3][3];
		r_dp[3] = static_cast<uint8_t>((a + 2u) >> 2);
	}
}

} // namespace

namespace GardenImageCompat {

void resample_u8_level(const ImageConstView &p_src, const ImageMutView &p_dst, Image::Interpolation p_interp) {
	if (p_interp == Image::INTERPOLATE_NEAREST) {
		resample_nearest(p_src, p_dst);
		return;
	}
	if (p_interp == Image::INTERPOLATE_LANCZOS) {
		resample_lanczos(p_src, p_dst);
		return;
	}
	for (int y = 0; y < p_dst.height; y++) {
		for (int x = 0; x < p_dst.width; x++) {
			sample_bilinear_pixel(p_src, x, y, p_dst);
		}
	}
}

void box_downsample_u8(const ImageConstView &p_src, const ImageMutView &p_dst, bool p_renormalize) {
	const size_t ch = static_cast<size_t>(p_src.channels);
	for (int y = 0; y < p_dst.height; y++) {
		const int sy0 = std::min(p_src.height - 1, y * 2);
		const int sy1 = std::min(p_src.height - 1, sy0 + 1);
		const size_t r0 = static_cast<size_t>(sy0) * static_cast<size_t>(p_src.width);
		const size_t r1 = static_cast<size_t>(sy1) * static_cast<size_t>(p_src.width);
		const size_t drow = static_cast<size_t>(y) * static_cast<size_t>(p_dst.width);
		for (int x = 0; x < p_dst.width; x++) {
			const int sx0 = std::min(p_src.width - 1, x * 2);
			const int sx1 = std::min(p_src.width - 1, sx0 + 1);
			const uint8_t *samples[4] = {
				p_src.data + (r0 + static_cast<size_t>(sx0)) * ch,
				p_src.data + (r0 + static_cast<size_t>(sx1)) * ch,
				p_src.data + (r1 + static_cast<size_t>(sx0)) * ch,
				p_src.data + (r1 + static_cast<size_t>(sx1)) * ch,
			};
			write_box_pixel(samples, p_src.channels, p_renormalize, p_dst.data + (drow + static_cast<size_t>(x)) * ch);
		}
	}
}

} // namespace GardenImageCompat

Error Image::generate_mipmaps(bool p_renormalize) {
	if (is_empty() || is_compressed()) {
		return ERR_UNAVAILABLE;
	}
	const int ch = GardenImageCompat::get_u8_channel_count(format);
	if (ch == 0) {
		return ERR_UNAVAILABLE;
	}
	const uint64_t total = GardenImageCompat::format_total_bytes(width, height, true, format);
	Vector<uint8_t> out;
	if (out.resize(static_cast<int64_t>(total)) != OK) {
		return ERR_OUT_OF_MEMORY;
	}
	const uint64_t mip0 = GardenImageCompat::format_level_bytes(width, height, format);
	std::memcpy(out.ptrw(), data.ptr(), static_cast<size_t>(mip0));
	int pw = width;
	int ph = height;
	uint64_t prev_off = 0;
	uint64_t curr_off = mip0;
	while (!(pw == 1 && ph == 1)) {
		const int nw = std::max(1, pw >> 1);
		const int nh = std::max(1, ph >> 1);
		GardenImageCompat::box_downsample_u8(
				{ out.ptr() + prev_off, pw, ph, ch },
				{ out.ptrw() + curr_off, nw, nh, ch },
				p_renormalize);
		prev_off = curr_off;
		curr_off += GardenImageCompat::format_level_bytes(nw, nh, format);
		pw = nw;
		ph = nh;
	}
	data = std::move(out);
	mipmaps = true;
	return OK;
}

void Image::shrink_x2() {
	if (is_empty() || (width <= 1 && height <= 1)) {
		return;
	}
	const int nw = std::max(1, width >> 1);
	const int nh = std::max(1, height >> 1);
	if (mipmaps) {
		const uint64_t mip0 = GardenImageCompat::format_level_bytes(width, height, format);
		const uint64_t rem = static_cast<uint64_t>(data.size()) - mip0;
		Vector<uint8_t> out;
		if (out.resize(static_cast<int64_t>(rem)) != OK) {
			return;
		}
		std::memcpy(out.ptrw(), data.ptr() + mip0, static_cast<size_t>(rem));
		width = nw;
		height = nh;
		data = std::move(out);
		return;
	}
	if (is_compressed()) {
		return;
	}
	const int ch = GardenImageCompat::get_u8_channel_count(format);
	if (ch == 0) {
		return;
	}
	const uint64_t out_bytes = GardenImageCompat::format_level_bytes(nw, nh, format);
	Vector<uint8_t> out;
	if (out.resize(static_cast<int64_t>(out_bytes)) != OK) {
		return;
	}
	GardenImageCompat::box_downsample_u8({ data.ptr(), width, height, ch }, { out.ptrw(), nw, nh, ch }, false);
	width = nw;
	height = nh;
	data = std::move(out);
}

void Image::resize(int p_width, int p_height, Interpolation p_interpolation) {
	if (is_empty() || is_compressed() || p_width < 1 || p_height < 1 || p_width > MAX_WIDTH || p_height > MAX_HEIGHT) {
		return;
	}
	if (p_width == width && p_height == height) {
		return;
	}
	const int ch = GardenImageCompat::get_u8_channel_count(format);
	if (ch == 0) {
		return;
	}
	const bool had_mipmaps = mipmaps;
	const uint64_t new_mip0 = GardenImageCompat::format_level_bytes(p_width, p_height, format);
	Vector<uint8_t> out;
	if (out.resize(static_cast<int64_t>(new_mip0)) != OK) {
		return;
	}
	GardenImageCompat::resample_u8_level({ data.ptr(), width, height, ch }, { out.ptrw(), p_width, p_height, ch }, p_interpolation);
	width = p_width;
	height = p_height;
	mipmaps = false;
	data = std::move(out);
	if (had_mipmaps) {
		generate_mipmaps(false);
	}
}
