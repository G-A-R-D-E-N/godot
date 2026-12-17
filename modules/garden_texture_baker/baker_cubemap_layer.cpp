/**************************************************************************/
/*  baker_cubemap_layer.cpp                                               */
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

#include "baker_cubemap_layer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace GardenBaker {
namespace {

struct Level {
	std::vector<double> px;
	int w = 0;
	int h = 0;
};

struct Tap {
	int i0 = 0;
	int i1 = 0;
	double f = 0.0;
};

struct Axis {
	std::vector<int> i0;
	std::vector<int> i1;
	std::vector<double> f;
};

struct Bilinear {
	const double *layer;
	int sw;
	Axis x;
	Axis y;

	double operator()(int p_x, int p_y, int p_c) const {
		const double a = layer[(y.i0[p_y] * sw + x.i0[p_x]) * 3 + p_c], b = layer[(y.i0[p_y] * sw + x.i1[p_x]) * 3 + p_c];
		const double cc = layer[(y.i1[p_y] * sw + x.i0[p_x]) * 3 + p_c], d = layer[(y.i1[p_y] * sw + x.i1[p_x]) * 3 + p_c];
		return (a * (1 - x.f[p_x]) + b * x.f[p_x]) * (1 - y.f[p_y]) + (cc * (1 - x.f[p_x]) + d * x.f[p_x]) * y.f[p_y];
	}
};

uint8_t to8(double p_v) {
	const double r = std::nearbyint(p_v * 255.0);
	if (!(r > 0.0)) {
		return 0;
	}
	if (r >= 255.0) {
		return 255;
	}
	return static_cast<uint8_t>(r);
}

Tap tap(double p_t, int p_n, bool p_clamp) {
	const double s = std::isfinite(p_t) ? p_t * p_n - 0.5 : 0.0;
	const double f = std::floor(s);
	Tap r;
	if (p_clamp) {
		r.i0 = static_cast<int>(std::clamp(f, 0.0, static_cast<double>(p_n - 1)));
		r.i1 = static_cast<int>(std::clamp(f + 1, 0.0, static_cast<double>(p_n - 1)));
		r.f = std::clamp(s - f, 0.0, 1.0);
		return r;
	}
	r.i0 = static_cast<int>(f - p_n * std::floor(f / p_n));
	r.i1 = r.i0 + 1 == p_n ? 0 : r.i0 + 1;
	r.f = s - f;
	return r;
}

Level halve(const Level &p_src) {
	Level out;
	out.w = std::max(1, p_src.w / 2);
	out.h = std::max(1, p_src.h / 2);
	out.px.assign(static_cast<size_t>(out.w) * out.h * 3, 0.0);
	for (int y = 0; y < out.h; y++) {
		const int ya = std::min(2 * y, p_src.h - 1) * p_src.w;
		const int yb = std::min(2 * y + 1, p_src.h - 1) * p_src.w;
		for (int x = 0; x < out.w; x++) {
			const int xa = std::min(2 * x, p_src.w - 1);
			const int xb = std::min(2 * x + 1, p_src.w - 1);
			for (int c = 0; c < 3; c++) {
				out.px[(y * out.w + x) * 3 + c] = 0.25 * (p_src.px[(ya + xa) * 3 + c] + p_src.px[(ya + xb) * 3 + c] + p_src.px[(yb + xa) * 3 + c] + p_src.px[(yb + xb) * 3 + c]);
			}
		}
	}
	return out;
}

Axis axis(int p_n, int p_sn) {
	Axis a;
	a.i0.resize(static_cast<size_t>(p_n));
	a.i1.resize(static_cast<size_t>(p_n));
	a.f.resize(static_cast<size_t>(p_n));
	for (int i = 0; i < p_n; i++) {
		const double p = (i + 0.5) * p_sn / p_n - 0.5;
		const double fl = std::floor(p);
		const int lower = static_cast<int>(fl);
		a.i0[i] = std::clamp(lower, 0, p_sn - 1);
		a.i1[i] = std::clamp(lower + 1, 0, p_sn - 1);
		a.f[i] = std::clamp(p - fl, 0.0, 1.0);
	}
	return a;
}

template <typename Delta>
std::vector<double> add_layer(const uint8_t *p_rgba, uint8_t *p_out, size_t p_offset, int p_w, int p_h, Delta p_delta, bool p_downsample) {
	const int nw = std::max(1, p_w / 2), nh = std::max(1, p_h / 2);
	std::vector<double> next;
	if (p_downsample && (p_w > 1 || p_h > 1)) {
		next.assign(static_cast<size_t>(nw) * nh * 3, 0.0);
	}
	const double weight = 0.25 * (p_w == 1 ? 2 : 1) * (p_h == 1 ? 2 : 1);
	for (int y = 0; y < p_h; y++) {
		for (int x = 0; x < p_w; x++) {
			const size_t o = p_offset + (static_cast<size_t>(y) * p_w + x) * 4;
			const int n = !next.empty() && x / 2 < nw && y / 2 < nh ? ((y / 2) * nw + x / 2) * 3 : -1;
			for (int c = 0; c < 3; c++) {
				const double dl = p_delta(x, y, c);
				p_out[o + c] = to8(p_rgba[o + c] / 255.0 + dl);
				if (n >= 0) {
					next[n + c] += dl * weight;
				}
			}
			p_out[o + 3] = p_rgba[o + 3];
		}
	}
	return next;
}

// True when the layer holds fewer than w * h * 3 doubles; compares by division so INT_MAX x INT_MAX cannot overflow.
bool layer_too_small(const PackedFloat64Array &p_layer, int p_w, int p_h) {
	return static_cast<int64_t>(p_w) > (p_layer.size() / 3) / p_h;
}

} // namespace

PackedByteArray bake_cubemap_layer(
		const PackedByteArray &p_rgba,
		int p_width,
		int p_height,
		const PackedFloat64Array &p_layer,
		int p_layer_width,
		int p_layer_height,
		bool p_chain) {
	PackedByteArray empty;
	if (p_width < 1 || p_height < 1 || p_layer_width < 1 || p_layer_height < 1 ||
			layer_too_small(p_layer, p_layer_width, p_layer_height)) {
		return empty;
	}
	// Check the RGBA size before the axes allocate per-pixel tables; both modes need the whole first level.
	const uint64_t level0_bytes = static_cast<uint64_t>(p_width) * static_cast<uint64_t>(p_height) * 4U;
	if (static_cast<uint64_t>(p_rgba.size()) < level0_bytes) {
		return empty;
	}
	const Bilinear bilinear{ p_layer.ptr(), p_layer_width, axis(p_width, p_layer_width), axis(p_height, p_layer_height) };

	if (!p_chain) {
		PackedByteArray out;
		if (out.resize(static_cast<int64_t>(level0_bytes)) != OK) {
			return empty;
		}
		add_layer(p_rgba.ptr(), out.ptrw(), 0, p_width, p_height, bilinear, false);
		return out;
	}

	PackedByteArray out;
	if (out.resize(p_rgba.size()) != OK) {
		return empty;
	}
	const size_t rgba_size = static_cast<size_t>(p_rgba.size());
	uint8_t *dst = out.ptrw();
	size_t offset = 0;
	int w = p_width, h = p_height;
	bool first = true;
	std::vector<double> prev;
	for (;;) {
		if (offset + static_cast<size_t>(w) * h * 4 > rgba_size) {
			return empty;
		}
		auto delta = [&](int x, int y, int c) {
			return first ? bilinear(x, y, c) : prev[(static_cast<size_t>(y) * w + x) * 3 + c];
		};
		std::vector<double> next = add_layer(p_rgba.ptr(), dst, offset, w, h, delta, true);
		offset += static_cast<size_t>(w) * h * 4;
		if (next.empty()) {
			break;
		}
		prev = std::move(next);
		first = false;
		w = std::max(1, w / 2);
		h = std::max(1, h / 2);
	}
	if (offset != rgba_size) {
		return empty;
	}
	return out;
}

PackedByteArray bake_cubemap_atlas_layer(
		const PackedByteArray &p_rgba,
		const PackedFloat64Array &p_layer,
		const CubemapAtlasLayerArgs &p_args) {
	PackedByteArray empty;
	if (p_args.layer_width < 1 || p_args.layer_height < 1 || p_args.diffuse_width < 1 || p_args.atlas_width < 1 || p_args.atlas_height < 1 ||
			layer_too_small(p_layer, p_args.layer_width, p_args.layer_height)) {
		return empty;
	}
	const int shift = static_cast<int>(std::nearbyint(std::log2(static_cast<double>(p_args.layer_width) / std::max(1, p_args.diffuse_width))));
	const size_t rgba_size = static_cast<size_t>(p_rgba.size());
	const size_t uv_count = static_cast<size_t>(p_args.source_uvs.size());
	const size_t level_count = static_cast<size_t>(p_args.source_levels.size());

	std::vector<Level> pyramid;
	pyramid.push_back(Level{ std::vector<double>(p_layer.ptr(), p_layer.ptr() + p_layer.size()), p_args.layer_width, p_args.layer_height });

	PackedByteArray out;
	if (out.resize(p_rgba.size()) != OK) {
		return empty;
	}
	uint8_t *dst = out.ptrw();
	const uint8_t *src_rgba = p_rgba.ptr();
	const float *uvs = p_args.source_uvs.ptr();
	size_t p = 0, uv = 0;
	for (size_t level = 0; level < level_count; level++) {
		const int lw = std::max(1, p_args.atlas_width >> static_cast<int>(level));
		const int lh = std::max(1, p_args.atlas_height >> static_cast<int>(level));
		const size_t texels = static_cast<size_t>(lw) * lh;
		if (p + texels * 4 > rgba_size || uv + texels * 2 > uv_count) {
			return empty;
		}
		const int want = static_cast<int>(std::clamp<int64_t>(static_cast<int64_t>(p_args.source_levels[level]) + shift, 0, std::numeric_limits<int>::max()));
		while (static_cast<int>(pyramid.size()) <= want && (pyramid.back().w > 1 || pyramid.back().h > 1)) {
			pyramid.push_back(halve(pyramid.back()));
		}
		const Level &src = pyramid[std::min(want, static_cast<int>(pyramid.size()) - 1)];
		for (size_t i = 0; i < texels; i++) {
			const size_t o = p + i * 4;
			const Tap tx = tap(static_cast<double>(uvs[uv + i * 2]), src.w, p_args.clamp);
			const Tap ty = tap(static_cast<double>(uvs[uv + i * 2 + 1]), src.h, p_args.clamp);
			for (int c = 0; c < 3; c++) {
				const double top = src.px[(ty.i0 * src.w + tx.i0) * 3 + c] * (1 - tx.f) + src.px[(ty.i0 * src.w + tx.i1) * 3 + c] * tx.f;
				const double bottom = src.px[(ty.i1 * src.w + tx.i0) * 3 + c] * (1 - tx.f) + src.px[(ty.i1 * src.w + tx.i1) * 3 + c] * tx.f;
				dst[o + c] = to8(src_rgba[o + c] / 255.0 + top * (1 - ty.f) + bottom * ty.f);
			}
			dst[o + 3] = src_rgba[o + 3];
		}
		p += texels * 4;
		uv += texels * 2;
		if (lw == 1 && lh == 1) {
			return p == rgba_size ? out : empty;
		}
	}
	return empty;
}

} // namespace GardenBaker
