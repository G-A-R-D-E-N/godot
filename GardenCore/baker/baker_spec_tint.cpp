/**************************************************************************/
/*  baker_spec_tint.cpp                                                   */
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

#include "baker_spec_tint.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <limits>

namespace GardenBaker {
namespace {

constexpr int MAX_WRAP_IMAGES = 4096;
constexpr double WHOLE_TILE_MARGIN = 1.0;
constexpr int64_t MAX_WHOLE_TILE_BANDS = int64_t(1) << 20;
constexpr double MAX_TEXEL_COORDINATE = double(int64_t(1) << 50);
constexpr int CLIP_MAX_POINTS = 16;
constexpr double BIG = 1e9;

struct Rect {
	int x0 = 0, y0 = 0, x1 = 0, y1 = 0;

	bool empty() const { return x1 <= x0 || y1 <= y0; }

	Rect unite(const Rect &p_o) const {
		if (empty()) {
			return p_o;
		}
		if (p_o.empty()) {
			return *this;
		}
		return Rect{ std::min(x0, p_o.x0), std::min(y0, p_o.y0), std::max(x1, p_o.x1), std::max(y1, p_o.y1) };
	}
};

enum class TriState { OK, BAD_INDEX, NON_FINITE };

struct Clipper {
	double a[CLIP_MAX_POINTS * 2] = {};
	double b[CLIP_MAX_POINTS * 2] = {};
	double scratch[CLIP_MAX_POINTS * 2] = {};

	static bool inside(const double *p, int i, int axis, double bound, bool lower) {
		return lower ? p[i * 2 + axis] >= bound : p[i * 2 + axis] <= bound;
	}

	static int intersect(const double *p, int a_idx, int b_idx, int axis, double bound, double *dst, int m) {
		const int other = 1 - axis;
		const double da = p[b_idx * 2 + axis] - p[a_idx * 2 + axis];
		const double t = da != 0 ? (bound - p[a_idx * 2 + axis]) / da : 0.0;
		dst[m * 2 + axis] = bound;
		dst[m * 2 + other] = p[a_idx * 2 + other] + t * (p[b_idx * 2 + other] - p[a_idx * 2 + other]);
		return m + 1;
	}

	static int edge(const double *src, int n, double *dst, int axis, double bound, bool lower) {
		if (n == 0) {
			return 0;
		}
		int m = 0;
		int prev = n - 1;
		bool prev_in = inside(src, prev, axis, bound, lower);
		for (int cur = 0; cur < n; cur++) {
			const bool cur_in = inside(src, cur, axis, bound, lower);
			if (cur_in != prev_in && m < CLIP_MAX_POINTS) {
				m = intersect(src, prev, cur, axis, bound, dst, m);
			}
			if (cur_in && m < CLIP_MAX_POINTS) {
				dst[m * 2] = src[cur * 2];
				dst[m * 2 + 1] = src[cur * 2 + 1];
				m++;
			}
			prev = cur;
			prev_in = cur_in;
		}
		return m;
	}

	int clip_to_rect(const double *p_poly, int p_n, double p_x0, double p_y0, double p_x1, double p_y1, double *p_out) {
		std::copy(p_poly, p_poly + p_n * 2, a);
		int n = edge(a, p_n, b, 0, p_x0, true);
		n = edge(b, n, a, 0, p_x1, false);
		n = edge(a, n, b, 1, p_y0, true);
		n = edge(b, n, a, 1, p_y1, false);
		std::copy(a, a + n * 2, p_out);
		return n;
	}

	static double area(const double *p, int n) {
		double s = 0;
		for (int i = 0; i < n; i++) {
			const int j = (i + 1) % n;
			s += p[i * 2] * p[j * 2 + 1] - p[j * 2] * p[i * 2 + 1];
		}
		return 0.5 * s;
	}

	static bool contains_square(const double *p, int n, int px, int py, double orient) {
		for (int i = 0; i < n; i++) {
			const int j = (i + 1) % n;
			const double ex = p[j * 2] - p[i * 2], ey = p[j * 2 + 1] - p[i * 2 + 1];
			for (int c = 0; c < 4; c++) {
				const double cx = double(px + (c & 1)) - p[i * 2], cy = double(py + (c >> 1)) - p[i * 2 + 1];
				if ((ex * cy - ey * cx) * orient < 0) {
					return false;
				}
			}
		}
		return true;
	}
};

TriState texel_triangle(const SpecTintPart &p_part, size_t p_t, int p_w, int p_h, double *r_tri) {
	const size_t vert_count = p_part.uvs.size() / 2;
	TriState state = TriState::OK;
	for (int k = 0; k < 3; k++) {
		const int32_t v = p_part.tris[p_t + k];
		if (v < 0 || size_t(v) >= vert_count) {
			return TriState::BAD_INDEX;
		}
		// Float before widening to double: matches C# evaluation order.
		const float u = p_part.uvs[size_t(v) * 2] * p_part.uv_scale[0] + p_part.uv_offset[0];
		const float vv = p_part.uvs[size_t(v) * 2 + 1] * p_part.uv_scale[1] + p_part.uv_offset[1];
		r_tri[k * 2] = double(u) * p_w;
		r_tri[k * 2 + 1] = double(vv) * p_h;
		if (!std::isfinite(r_tri[k * 2]) || !std::isfinite(r_tri[k * 2 + 1])) {
			state = TriState::NON_FINITE;
		}
	}
	return state;
}

bool span(const double *p_t, double p_y, double &r_lo, double &r_hi) {
	r_lo = std::numeric_limits<double>::max();
	r_hi = std::numeric_limits<double>::lowest();
	for (int a = 0; a < 3; a++) {
		const int b = (a + 1) % 3;
		const double xa = p_t[a * 2], ya = p_t[a * 2 + 1], xb = p_t[b * 2], yb = p_t[b * 2 + 1];
		if (p_y < std::min(ya, yb) || p_y > std::max(ya, yb)) {
			continue;
		}
		double x0 = xa, x1 = xb;
		if (ya != yb) {
			x0 = x1 = xa + (p_y - ya) / (yb - ya) * (xb - xa);
		}
		r_lo = std::min(r_lo, std::min(x0, x1));
		r_hi = std::max(r_hi, std::max(x0, x1));
	}
	return r_lo <= r_hi;
}

bool contains_whole_tile(const double *p_t, int p_w, int p_h) {
	const double m = WHOLE_TILE_MARGIN;
	const double min_y = std::min(p_t[1], std::min(p_t[3], p_t[5])), max_y = std::max(p_t[1], std::max(p_t[3], p_t[5]));
	const double mid_y = p_t[1] + p_t[3] + p_t[5] - min_y - max_y;
	const int64_t first = int64_t(std::ceil((min_y + m) / p_h));
	const int64_t last = int64_t(std::floor((max_y - m) / p_h)) - 1;
	if (last < first) {
		return false;
	}
	const int64_t start = std::clamp<int64_t>(int64_t(std::floor(mid_y / p_h)), first, last);
	for (int64_t i = 0; i < MAX_WHOLE_TILE_BANDS; i++) {
		const int64_t off = (i + 1) / 2;
		if (start - off < first && start + off > last) {
			break;
		}
		const int64_t ky = (i & 1) == 1 ? start - off : start + off;
		if (ky < first || ky > last) {
			continue;
		}
		const double y0 = double(ky) * p_h - m, y1 = double(ky + 1) * p_h + m;
		double l0 = 0, r0 = 0, l1 = 0, r1 = 0;
		if (!span(p_t, y0, l0, r0) || !span(p_t, y1, l1, r1)) {
			continue;
		}
		const double lo = std::max(l0, l1) + m, hi = std::min(r0, r1) - m;
		const double kx = std::ceil(lo / p_w);
		if ((kx + 1) * p_w <= hi) {
			return true;
		}
	}
	return false;
}

bool has_whole_tile(const double *p_tri, int p_w, int p_h) {
	const double min_x = std::min(p_tri[0], std::min(p_tri[2], p_tri[4])), max_x = std::max(p_tri[0], std::max(p_tri[2], p_tri[4]));
	const double min_y = std::min(p_tri[1], std::min(p_tri[3], p_tri[5])), max_y = std::max(p_tri[1], std::max(p_tri[3], p_tri[5]));
	if (std::max(std::max(-min_x, max_x), std::max(-min_y, max_y)) > MAX_TEXEL_COORDINATE) {
		return false;
	}
	const double tiles_x = std::floor(max_x / p_w) - std::floor(min_x / p_w) + 1;
	const double tiles_y = std::floor(max_y / p_h) - std::floor(min_y / p_h) + 1;
	if (tiles_x < 3 || tiles_y < 3) {
		return false;
	}
	if (tiles_y <= tiles_x) {
		return contains_whole_tile(p_tri, p_w, p_h);
	}
	double swapped[6];
	for (int k = 0; k < 3; k++) {
		swapped[k * 2] = p_tri[k * 2 + 1];
		swapped[k * 2 + 1] = p_tri[k * 2];
	}
	return contains_whole_tile(swapped, p_h, p_w);
}

bool scan_triangles(const SpecTintPart &p_part, int p_w, int p_h, double *r_tri, SpecTintGuard &r_counts) {
	bool whole = false;
	for (size_t t = 0; t + 2 < p_part.tris.size(); t += 3) {
		const TriState state = texel_triangle(p_part, t, p_w, p_h, r_tri);
		if (state == TriState::NON_FINITE) {
			r_counts.non_finite_triangles++;
		}
		if (state == TriState::OK && !whole && !p_part.clamp) {
			whole = has_whole_tile(r_tri, p_w, p_h);
		}
	}
	return whole;
}

bool enumerable_images(double p_fx0, double p_fx1, double p_fy0, double p_fy1, int p_w, int p_h) {
	return (p_fx1 - p_fx0 + 1) * (p_fy1 - p_fy0 + 1) <= MAX_WRAP_IMAGES &&
			std::max(-p_fx0, p_fx1) * p_w <= double(INT_MAX) &&
			std::max(-p_fy0, p_fy1) * p_h <= double(INT_MAX);
}

Rect strip(const double *p_tri, Clipper &p_clip, double p_x0, double p_y0, double p_x1, double p_y1, int p_axis, bool p_far,
		int p_w, int p_h, double *p_alpha) {
	double *piece = p_clip.scratch;
	const int n = p_clip.clip_to_rect(p_tri, 3, p_x0, p_y0, p_x1, p_y1, piece);
	if (n < 3) {
		return Rect{};
	}
	const double area_v = std::fabs(Clipper::area(piece, n));
	if (area_v <= 1e-15) {
		return Rect{};
	}

	const int along = p_axis == 0 ? p_h : p_w;
	const int fixed_idx = p_far ? (p_axis == 0 ? p_w - 1 : p_h - 1) : 0;
	double lo = std::numeric_limits<double>::max(), hi = std::numeric_limits<double>::lowest(), centre = 0;
	for (int k = 0; k < n; k++) {
		const double c = piece[k * 2 + (p_axis == 0 ? 1 : 0)];
		lo = std::min(lo, c);
		hi = std::max(hi, c);
		centre += c;
	}
	centre /= n;
	const double span_lo = std::max(lo, 0.0), span_hi = std::min(hi, double(along)), span_v = span_hi - span_lo;

	auto add = [&](int p_along_idx, double p_a) {
		const int x = p_axis == 0 ? fixed_idx : p_along_idx, y = p_axis == 0 ? p_along_idx : fixed_idx;
		p_alpha[y * p_w + x] += p_a;
	};

	if (span_v <= 1e-12) {
		const int corner = centre < 0 ? 0 : along - 1;
		add(corner, area_v);
		return p_axis == 0 ? Rect{ fixed_idx, corner, fixed_idx + 1, corner + 1 } : Rect{ corner, fixed_idx, corner + 1, fixed_idx + 1 };
	}

	const int k0 = std::max(int(std::floor(span_lo)), 0), k1 = std::min(int(std::ceil(span_hi)), along);
	for (int k = k0; k < k1; k++) {
		const double ov = std::min(double(k + 1), span_hi) - std::max(double(k), span_lo);
		if (ov > 1e-12) {
			add(k, area_v * (ov / span_v));
		}
	}
	return p_axis == 0 ? Rect{ fixed_idx, k0, fixed_idx + 1, k1 } : Rect{ k0, fixed_idx, k1, fixed_idx + 1 };
}

Rect near_texels(const double *p_img, int p_w, int p_h, Clipper &p_clip, double *p_piece) {
	const int n = p_clip.clip_to_rect(p_img, 3, -1, -1, p_w + 1, p_h + 1, p_piece);
	if (n < 3) {
		return Rect{};
	}
	double min_x = std::numeric_limits<double>::max(), min_y = min_x;
	double max_x = std::numeric_limits<double>::lowest(), max_y = max_x;
	for (int k = 0; k < n; k++) {
		min_x = std::min(min_x, p_piece[k * 2]);
		max_x = std::max(max_x, p_piece[k * 2]);
		min_y = std::min(min_y, p_piece[k * 2 + 1]);
		max_y = std::max(max_y, p_piece[k * 2 + 1]);
	}
	return Rect{ std::max(int(std::floor(min_x)) - 1, 0), std::max(int(std::floor(min_y)) - 1, 0),
		std::min(int(std::ceil(max_x)) + 1, p_w), std::min(int(std::ceil(max_y)) + 1, p_h) };
}

Rect rasterise(const double *p_poly, int p_n, int p_w, double *p_alpha, Clipper &p_clip, Rect p_window) {
	const double area_v = Clipper::area(p_poly, p_n);
	if (std::fabs(area_v) < 1e-18) {
		return Rect{};
	}
	const double orient = area_v > 0 ? 1.0 : -1.0;
	double min_x = std::numeric_limits<double>::max(), min_y = min_x;
	double max_x = std::numeric_limits<double>::lowest(), max_y = max_x;
	for (int k = 0; k < p_n; k++) {
		min_x = std::min(min_x, p_poly[k * 2]);
		max_x = std::max(max_x, p_poly[k * 2]);
		min_y = std::min(min_y, p_poly[k * 2 + 1]);
		max_y = std::max(max_y, p_poly[k * 2 + 1]);
	}
	const int x0 = std::max(int(std::floor(min_x)), p_window.x0), x1 = std::min(int(std::ceil(max_x)), p_window.x1);
	const int y0 = std::max(int(std::floor(min_y)), p_window.y0), y1 = std::min(int(std::ceil(max_y)), p_window.y1);
	if (x1 <= x0 || y1 <= y0) {
		return Rect{};
	}

	double *piece = p_clip.scratch;
	for (int py = y0; py < y1; py++) {
		for (int px = x0; px < x1; px++) {
			if (Clipper::contains_square(p_poly, p_n, px, py, orient)) {
				p_alpha[py * p_w + px] += 1.0;
				continue;
			}
			const int m = p_clip.clip_to_rect(p_poly, p_n, px, py, px + 1, py + 1, piece);
			if (m >= 3) {
				p_alpha[py * p_w + px] += std::fabs(Clipper::area(piece, m));
			}
		}
	}
	return Rect{ x0, y0, x1, y1 };
}

Rect coverage(const SpecTintPart &p_part, int p_w, int p_h, double *p_alpha, Clipper &p_clip, SpecTintGuard &p_counts) {
	Rect touched{};
	double tri[6] = {};

	if (scan_triangles(p_part, p_w, p_h, tri, p_counts)) {
		std::fill(p_alpha, p_alpha + size_t(p_w) * size_t(p_h), 1.0);
		p_counts.whole_tile_parts++;
		return Rect{ 0, 0, p_w, p_h };
	}

	double spread = 0;
	double near[CLIP_MAX_POINTS * 2] = {};
	double img[6] = {};
	double inside_poly[CLIP_MAX_POINTS * 2] = {};
	const Rect full{ 0, 0, p_w, p_h };

	for (size_t t = 0; t + 2 < p_part.tris.size(); t += 3) {
		if (texel_triangle(p_part, t, p_w, p_h, tri) != TriState::OK) {
			continue;
		}
		const double min_x = std::min(tri[0], std::min(tri[2], tri[4])), max_x = std::max(tri[0], std::max(tri[2], tri[4]));
		const double min_y = std::min(tri[1], std::min(tri[3], tri[5])), max_y = std::max(tri[1], std::max(tri[3], tri[5]));

		if (!p_part.clamp) {
			const double fx0 = std::floor(min_x / p_w), fx1 = std::floor(max_x / p_w);
			const double fy0 = std::floor(min_y / p_h), fy1 = std::floor(max_y / p_h);
			if (!enumerable_images(fx0, fx1, fy0, fy1, p_w, p_h)) {
				spread += std::fabs(Clipper::area(tri, 3)) / (double(p_w) * p_h);
				p_counts.spread_triangles++;
				continue;
			}
			const int kx0 = int(fx0), kx1 = int(fx1), ky0 = int(fy0), ky1 = int(fy1);
			for (int kx = kx0; kx <= kx1; kx++) {
				for (int ky = ky0; ky <= ky1; ky++) {
					for (int k = 0; k < 3; k++) {
						img[k * 2] = tri[k * 2] - double(kx * p_w);
						img[k * 2 + 1] = tri[k * 2 + 1] - double(ky * p_h);
					}
					const Rect window = near_texels(img, p_w, p_h, p_clip, near);
					if (!window.empty()) {
						touched = touched.unite(rasterise(img, 3, p_w, p_alpha, p_clip, window));
					}
				}
			}
			continue;
		}

		if (min_x >= 0 && min_y >= 0 && max_x <= p_w && max_y <= p_h) {
			touched = touched.unite(rasterise(tri, 3, p_w, p_alpha, p_clip, full));
			continue;
		}

		const int n = p_clip.clip_to_rect(tri, 3, 0, 0, p_w, p_h, inside_poly);
		if (n >= 3 && std::fabs(Clipper::area(inside_poly, n)) > 1e-18) {
			touched = touched.unite(rasterise(inside_poly, n, p_w, p_alpha, p_clip, full));
		}

		touched = touched.unite(strip(tri, p_clip, -BIG, 0, 0, p_h, 0, false, p_w, p_h, p_alpha));
		touched = touched.unite(strip(tri, p_clip, p_w, 0, BIG, p_h, 0, true, p_w, p_h, p_alpha));
		touched = touched.unite(strip(tri, p_clip, 0, -BIG, p_w, 0, 1, false, p_w, p_h, p_alpha));
		touched = touched.unite(strip(tri, p_clip, 0, p_h, p_w, BIG, 1, true, p_w, p_h, p_alpha));
		touched = touched.unite(strip(tri, p_clip, -BIG, -BIG, 0, 0, 0, false, p_w, p_h, p_alpha));
		touched = touched.unite(strip(tri, p_clip, p_w, -BIG, BIG, 0, 0, true, p_w, p_h, p_alpha));
		touched = touched.unite(strip(tri, p_clip, -BIG, p_h, 0, BIG, 0, false, p_w, p_h, p_alpha));
		touched = touched.unite(strip(tri, p_clip, p_w, p_h, BIG, BIG, 0, true, p_w, p_h, p_alpha));
	}

	if (spread > 0) {
		const size_t texels = size_t(p_w) * size_t(p_h);
		for (size_t i = 0; i < texels; i++) {
			p_alpha[i] += spread;
		}
		touched = full;
	}
	return touched;
}

} // namespace

bool bake_spec_tint_group(const uint8_t *p_ss_rgba, int p_w, int p_h, const std::vector<SpecTintPart> &p_parts,
		int p_diffuse_groups, double p_peak, SpecTintGroup &r_out) {
	r_out = SpecTintGroup();
	if (p_w < 1 || p_h < 1 || p_diffuse_groups < 0) {
		return false;
	}
	const size_t texels = size_t(p_w) * size_t(p_h);

	std::vector<float> smooth(texels);
	for (size_t i = 0; i < texels; i++) {
		smooth[i] = float(p_ss_rgba[i * 4]) / 255.0f;
	}

	std::vector<double> rgb(texels * 3, 0.0);
	std::vector<double> owned(texels, 0.0);
	std::vector<double> alpha(texels, 0.0);
	std::vector<std::vector<double>> d_sum(static_cast<size_t>(p_diffuse_groups));
	std::vector<std::vector<double>> d_tot(static_cast<size_t>(p_diffuse_groups));
	for (int g = 0; g < p_diffuse_groups; g++) {
		d_sum[size_t(g)].assign(texels * 3, 0.0);
		d_tot[size_t(g)].assign(texels, 0.0);
	}

	Clipper clip;
	SpecTintGuard counts;
	for (const SpecTintPart &part : p_parts) {
		const Rect touched = coverage(part, p_w, p_h, alpha.data(), clip, counts);
		if (touched.empty()) {
			continue;
		}
		for (int y = touched.y0; y < touched.y1; y++) {
			for (int x = touched.x0; x < touched.x1; x++) {
				const size_t i = size_t(y) * p_w + x;
				const double a = std::min(alpha[i], 1.0);
				alpha[i] = 0;
				if (a <= 0) {
					continue;
				}
				rgb[i * 3] += a * part.tint[0];
				rgb[i * 3 + 1] += a * part.tint[1];
				rgb[i * 3 + 2] += a * part.tint[2];
				owned[i] += a;
				if (part.has_diffuse_weight && part.diffuse_group >= 0 && part.diffuse_group < p_diffuse_groups) {
					std::vector<double> &ds = d_sum[size_t(part.diffuse_group)];
					ds[i * 3] += a * part.diffuse_weight[0];
					ds[i * 3 + 1] += a * part.diffuse_weight[1];
					ds[i * 3 + 2] += a * part.diffuse_weight[2];
					d_tot[size_t(part.diffuse_group)][i] += a;
				}
			}
		}
	}

	r_out.diffuse_layers.resize(size_t(p_diffuse_groups));
	for (int g = 0; g < p_diffuse_groups; g++) {
		std::vector<double> &layer = d_sum[size_t(g)];
		const std::vector<double> &tot = d_tot[size_t(g)];
		for (size_t i = 0; i < texels; i++) {
			const double k = double(smooth[i]) * (tot[i] > 1.0 ? 1.0 / tot[i] : 1.0);
			layer[i * 3] *= k;
			layer[i * 3 + 1] *= k;
			layer[i * 3 + 2] *= k;
		}
		r_out.diffuse_layers[size_t(g)] = std::move(layer);
	}

	for (size_t i = 0; i < texels; i++) {
		const double s = double(smooth[i]);
		if (owned[i] > 1e-12) {
			rgb[i * 3] = s * rgb[i * 3] / owned[i];
			rgb[i * 3 + 1] = s * rgb[i * 3 + 1] / owned[i];
			rgb[i * 3 + 2] = s * rgb[i * 3 + 2] / owned[i];
		} else {
			rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = s;
		}
	}

	r_out.spec.resize(texels * 3);
	for (size_t i = 0; i < r_out.spec.size(); i++) {
		const double l = std::clamp(rgb[i] / p_peak, 0.0, 1.0);
		const double srgb = l <= 0.0031308 ? l * 12.92 : 1.055 * std::pow(l, 1.0 / 2.4) - 0.055;
		r_out.spec[i] = uint8_t(std::clamp(std::nearbyint(srgb * 255.0), 0.0, 255.0));
	}

	r_out.smoothness = std::move(smooth);
	r_out.guard = counts;
	return true;
}

std::vector<double> spec_full_layer(const std::vector<float> &p_smoothness, const double p_weight[3]) {
	std::vector<double> layer(p_smoothness.size() * 3);
	for (size_t i = 0; i < p_smoothness.size(); i++) {
		for (int c = 0; c < 3; c++) {
			layer[i * 3 + size_t(c)] = double(p_smoothness[i]) * p_weight[c];
		}
	}
	return layer;
}

} // namespace GardenBaker
