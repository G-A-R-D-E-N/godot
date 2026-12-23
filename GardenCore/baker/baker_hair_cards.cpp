/**************************************************************************/
/*  baker_hair_cards.cpp                                                  */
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

#include "baker_hair_strands_internal.h"

#include <limits>
#include <numeric>
#include <unordered_set>

namespace GardenBaker::HairInternal {
namespace {

struct WeldKey {
	int64_t a, b, c, u, v;
	bool operator==(const WeldKey &o) const {
		return a == o.a && b == o.b && c == o.c && u == o.u && v == o.v;
	}
};

struct WeldKeyHash {
	size_t operator()(const WeldKey &k) const {
		uint64_t h = uint64_t(k.a) * 0x9e3779b185ebca87ULL;
		h ^= uint64_t(k.b) * 0xc2b2ae3d27d4eb4fULL;
		h ^= uint64_t(k.c) * 0x165667b19e3779f9ULL;
		h ^= uint64_t(k.u) * 0x27d4eb2f165667c5ULL;
		h ^= uint64_t(k.v) * 0x85ebca77c2b2ae63ULL;
		return size_t(h ^ (h >> 32));
	}
};

struct TriKey {
	int32_t a, b, c;
	bool operator==(const TriKey &o) const { return a == o.a && b == o.b && c == o.c; }
};

struct TriKeyHash {
	size_t operator()(const TriKey &k) const {
		uint64_t h = uint64_t(uint32_t(k.a)) * 0x9e3779b185ebca87ULL;
		h ^= uint64_t(uint32_t(k.b)) * 0xc2b2ae3d27d4eb4fULL;
		h ^= uint64_t(uint32_t(k.c)) * 0x165667b19e3779f9ULL;
		return size_t(h ^ (h >> 32));
	}
};

struct EndBands {
	std::vector<int32_t> lo;
	std::vector<int32_t> hi;
	double ol = 0.0, oh = 0.0, yl = 0.0, yh = 0.0;
};

struct ColumnScanState {
	int first_valid = -1;
	int last_valid = -1;
	int min_first = std::numeric_limits<int>::max();
	int max_last = -1;
	double total = 0.0;
	double valid_sum = 0.0;
};

const std::array<float, 256> &srgb_table() {
	static const std::array<float, 256> tbl = []() {
		std::array<float, 256> t{};
		for (int i = 0; i < 256; i++) {
			const double s = double(i) / 255.0;
			t[size_t(i)] = float(s <= 0.04045 ? s / 12.92 : std::pow((s + 0.055) / 1.055, 2.4));
		}
		return t;
	}();
	return tbl;
}

int wrap_mod(int p_a, int p_m) {
	return (p_a % p_m + p_m) % p_m;
}

int64_t round_1e5(double p_v) {
	return static_cast<int64_t>(std::llround(p_v * 1e5));
}

int dsu_find(std::vector<int32_t> &r_parent, int32_t p_a) {
	while (r_parent[size_t(p_a)] != p_a) {
		r_parent[size_t(p_a)] = r_parent[size_t(r_parent[size_t(p_a)])];
		p_a = r_parent[size_t(p_a)];
	}
	return p_a;
}

bool texel_bound_ok(double p_v) {
	const double lim = double(std::numeric_limits<int>::max() / 2);
	return std::isfinite(p_v) && p_v >= -lim && p_v <= lim;
}

int wrap_texel_coord(double p_v, int p_m) {
	if (!std::isfinite(p_v) || p_m <= 0) {
		return 0;
	}
	const double r = std::fmod(std::floor(p_v), double(p_m));
	return wrap_mod(int(r), p_m);
}

bool texture_axis(const CardSurface &p_s, double p_x0, double p_x1, double p_y0, double p_y1) {
	if (!texel_bound_ok(p_x0) || !texel_bound_ok(p_x1) || !texel_bound_ok(p_y0) || !texel_bound_ok(p_y1)) {
		return p_y1 - p_y0 >= p_x1 - p_x0;
	}
	const int x0 = int(std::floor(p_x0)), x1 = std::max(x0 + 1, int(std::ceil(p_x1)));
	const int y0 = int(std::floor(p_y0)), y1 = std::max(y0 + 1, int(std::ceil(p_y1)));
	const int sx = std::max(1, (x1 - x0) / 256), sy = std::max(1, (y1 - y0) / 256);
	double ex = 0.0, ey = 0.0;
	for (int y = y0; y < y1; y += sy) {
		for (int x = x0; x < x1; x += sx) {
			const double a = p_s.alpha_at(x, y);
			const double dx = p_s.alpha_at(x + 1, y) - a, dy = p_s.alpha_at(x, y + 1) - a;
			ex += dx * dx;
			ey += dy * dy;
		}
	}
	return ex + ey < 1e-9 ? (p_y1 - p_y0 >= p_x1 - p_x0) : (ex >= ey);
}

std::vector<int32_t> unique_card_verts(const CardSurface &p_s, const std::vector<int32_t> &p_tris) {
	std::unordered_set<int32_t> seen;
	std::vector<int32_t> verts;
	for (int32_t t : p_tris) {
		for (int j = 0; j < 3; j++) {
			const int32_t v = p_s.tri[size_t(t) * 3 + size_t(j)];
			if (seen.insert(v).second) {
				verts.push_back(v);
			}
		}
	}
	return verts;
}

double avg_skin_dist(const CardSurface &p_s, const std::vector<int32_t> &p_band, const SkinSurface &p_skin) {
	double sum = 0.0;
	for (int32_t v : p_band) {
		sum += p_skin.distance(p_s.pos[size_t(v)], k_skin_cap);
	}
	return sum / double(p_band.size());
}

EndBands collect_end_bands(const CardSurface &p_s, const std::vector<int32_t> &p_verts, bool p_along_y) {
	double cmin = std::numeric_limits<double>::max(), cmax = std::numeric_limits<double>::lowest();
	for (int32_t v : p_verts) {
		const double c = p_along_y ? p_s.tex[size_t(v)].y : p_s.tex[size_t(v)].x;
		cmin = std::min(cmin, c);
		cmax = std::max(cmax, c);
	}
	const double band = 0.25 * (cmax - cmin);
	EndBands b;
	for (int32_t v : p_verts) {
		const double c = p_along_y ? p_s.tex[size_t(v)].y : p_s.tex[size_t(v)].x;
		if (c <= cmin + band) {
			b.lo.push_back(v);
			b.ol += p_s.pos[size_t(v)].len();
			b.yl += p_s.pos[size_t(v)].y;
		}
		if (c >= cmax - band) {
			b.hi.push_back(v);
			b.oh += p_s.pos[size_t(v)].len();
			b.yh += p_s.pos[size_t(v)].y;
		}
	}
	return b;
}

bool root_at_low(const CardSurface &p_s, const std::vector<int32_t> &p_tris, bool p_along_y, const SkinSurface *p_skin) {
	const std::vector<int32_t> verts = unique_card_verts(p_s, p_tris);
	if (verts.empty()) {
		return true;
	}
	const EndBands b = collect_end_bands(p_s, verts, p_along_y);
	if (b.lo.empty() || b.hi.empty()) {
		return true;
	}
	if (p_skin != nullptr) {
		const double dl = avg_skin_dist(p_s, b.lo, *p_skin), dh = avg_skin_dist(p_s, b.hi, *p_skin);
		if (std::fabs(dl - dh) > 0.001) {
			return dl < dh;
		}
	}
	const double ol = b.ol / double(b.lo.size()), oh = b.oh / double(b.hi.size());
	if (std::fabs(ol - oh) > 0.001) {
		return ol < oh;
	}
	return (b.yl / double(b.lo.size())) >= (b.yh / double(b.hi.size()));
}

Located interpolate_tri(const CardSurface &p_s, int32_t p_t, double p_b0, double p_b1, double p_b2) {
	const size_t i0 = size_t(p_s.tri[size_t(p_t) * 3]), i1 = size_t(p_s.tri[size_t(p_t) * 3 + 1]), i2 = size_t(p_s.tri[size_t(p_t) * 3 + 2]);
	Vec3d n = p_s.nrm[i0] * p_b0 + p_s.nrm[i1] * p_b1 + p_s.nrm[i2] * p_b2;
	if (n.len_sq() < 1e-12) {
		n = (p_s.pos[i1] - p_s.pos[i0]).cross(p_s.pos[i2] - p_s.pos[i0]);
	}
	n = n.len_sq() > 1e-18 ? n.normalized() : Vec3d{ 0.0, 0.0, 1.0 };
	const size_t si = (p_b0 >= p_b1 && p_b0 >= p_b2) ? i0 : (p_b1 >= p_b2 ? i1 : i2);
	float va = 1.0f;
	if (!p_s.vertex_alpha.empty()) {
		va = float(std::clamp(double(p_s.vertex_alpha[i0]) * p_b0 + double(p_s.vertex_alpha[i1]) * p_b1 + double(p_s.vertex_alpha[i2]) * p_b2, 0.0, 1.0));
	}
	return { p_s.pos[i0] * p_b0 + p_s.pos[i1] * p_b1 + p_s.pos[i2] * p_b2, p_s.uv[i0] * p_b0 + p_s.uv[i1] * p_b1 + p_s.uv[i2] * p_b2,
		p_s.c0[i0] * p_b0 + p_s.c0[i1] * p_b1 + p_s.c0[i2] * p_b2, n, p_s.tan[i0] * p_b0 + p_s.tan[i1] * p_b1 + p_s.tan[i2] * p_b2, p_s.tan_sign[si], va };
}

int select_orient(const CardSurface &p_s, const std::vector<int32_t> &p_tris, const SkinSurface *p_skin) {
	double xmin = std::numeric_limits<double>::max(), xmax = std::numeric_limits<double>::lowest();
	double ymin = std::numeric_limits<double>::max(), ymax = std::numeric_limits<double>::lowest();
	for (int32_t t : p_tris) {
		for (int j = 0; j < 3; j++) {
			const Vec2d v = p_s.tex[size_t(p_s.tri[size_t(t) * 3 + size_t(j)])];
			xmin = std::min(xmin, v.x);
			xmax = std::max(xmax, v.x);
			ymin = std::min(ymin, v.y);
			ymax = std::max(ymax, v.y);
		}
	}
	const bool along_y = texture_axis(p_s, xmin, xmax, ymin, ymax);
	const bool root_low = root_at_low(p_s, p_tris, along_y, p_skin);
	return along_y ? (root_low ? 0 : 1) : (root_low ? 2 : 3);
}

bool measure_card_raster(const CardSurface &p_s, Card &r_card, int &r_nw, int &r_nh) {
	double pmin = std::numeric_limits<double>::max(), pmax = std::numeric_limits<double>::lowest();
	double qmin = std::numeric_limits<double>::max(), qmax = std::numeric_limits<double>::lowest();
	r_card.q.resize(r_card.tris.size() * 3);
	for (size_t i = 0; i < r_card.tris.size(); i++) {
		for (int j = 0; j < 3; j++) {
			const Vec2d c = to_canon(r_card.orient, p_s.tex[size_t(p_s.tri[size_t(r_card.tris[i]) * 3 + size_t(j)])]);
			r_card.q[i * 3 + size_t(j)] = c;
			pmin = std::min(pmin, c.x);
			pmax = std::max(pmax, c.x);
			qmin = std::min(qmin, c.y);
			qmax = std::max(qmax, c.y);
		}
	}
	r_card.p0 = int(std::floor(pmin));
	r_card.q0 = int(std::floor(qmin));
	r_nw = std::max(1, int(std::ceil(pmax)) - r_card.p0);
	r_nh = std::max(1, int(std::ceil(qmax)) - r_card.q0);
	return int64_t(r_nw) * int64_t(r_nh) <= k_max_raster_texels;
}

void fill_raster_column(const CardSurface &p_s, const Card &p_card, int p_i, std::vector<float> &r_column) {
	for (size_t j = 0; j < r_column.size(); j++) {
		const Vec2d tx = to_tex(p_card.orient, p_card.p0 + p_i + 0.5, p_card.q0 + int(j) + 0.5);
		r_column[j] = p_s.alpha_at(tx.x, tx.y);
	}
}

struct AlphaRaster {
	const CardSurface &surface;
	int nw = 0;
	int nh = 0;
	double cut = 0.25;
};

struct ColumnResult {
	int count = 0;
	int first = -1;
	int last = -1;
	double sum = 0.0;
};

ColumnResult scan_single_column(const std::vector<float> &p_left, const std::vector<float> &p_mid, const std::vector<float> &p_right, double p_cut) {
	ColumnResult res;
	for (size_t j = 0; j < p_mid.size(); j++) {
		const float v = p_mid[j];
		res.sum += v;
		if (std::max({ v, p_left[j], p_right[j] }) <= p_cut) {
			continue;
		}
		res.count++;
		res.first = res.first < 0 ? int(j) : res.first;
		res.last = int(j);
	}
	return res;
}

bool scan_card_columns(Card &r_card, const AlphaRaster &p_r, std::vector<double> &r_col_sum, ColumnScanState &r_cs) {
	r_card.first.assign(size_t(p_r.nw), 0);
	r_card.last.assign(size_t(p_r.nw), 0);
	r_col_sum.assign(size_t(p_r.nw), 0.0);
	r_cs = ColumnScanState{};
	std::vector<float> left(size_t(p_r.nh), 0.0f), mid(left), right(left);
	fill_raster_column(p_r.surface, r_card, 0, mid);
	for (int i = 0; i < p_r.nw; i++) {
		if (i + 1 < p_r.nw) {
			fill_raster_column(p_r.surface, r_card, i + 1, right);
		} else {
			std::fill(right.begin(), right.end(), 0.0f);
		}
		const ColumnResult col = scan_single_column(left, mid, right, p_r.cut);
		left.swap(mid);
		mid.swap(right);
		r_cs.total += col.sum;
		if (col.count < 2) {
			continue;
		}
		r_card.first[size_t(i)] = col.first;
		r_card.last[size_t(i)] = col.last;
		r_col_sum[size_t(i)] = col.sum;
		r_cs.valid_sum += col.sum;
		r_cs.first_valid = r_cs.first_valid < 0 ? i : r_cs.first_valid;
		r_cs.last_valid = i;
		r_cs.min_first = std::min(r_cs.min_first, col.first);
		r_cs.max_last = std::max(r_cs.max_last, col.last);
	}
	if (r_cs.first_valid < 0 || r_cs.valid_sum <= 0.0) {
		return false;
	}
	r_card.vh0 = double(r_card.q0 + r_cs.min_first);
	r_card.vh1 = double(r_card.q0 + r_cs.max_last + 1);
	return true;
}

bool build_card_guides(const CardSurface &p_s, Card &r_card, const HairOptions &p_opt, int p_fv, int p_lv) {
	const double uh0 = r_card.p0 + p_fv + 0.5, uh1 = r_card.p0 + p_lv + 0.5, vm = 0.5 * (r_card.vh0 + r_card.vh1);
	if (uh1 - uh0 < 1.5 || p_opt.max_guides <= 1) {
		r_card.ug = { 0.5 * (uh0 + uh1) };
	} else {
		const double width = (locate_on_card(p_s, r_card, uh1, vm).pos - locate_on_card(p_s, r_card, uh0, vm).pos).len();
		const int k = std::clamp(int(std::ceil(width / p_opt.guide_spacing)) + 1, 2, p_opt.max_guides);
		r_card.ug.resize(size_t(k));
		for (int i = 0; i < k; i++) {
			r_card.ug[size_t(i)] = uh0 + (uh1 - uh0) * double(i) / double(k - 1);
		}
	}
	double longest = 0.0;
	r_card.guides.clear();
	for (double u : r_card.ug) {
		std::vector<Vec3d> g(size_t(p_opt.guide_points));
		double len = 0.0;
		for (int j = 0; j < p_opt.guide_points; j++) {
			const double q = r_card.vh0 + (r_card.vh1 - r_card.vh0) * double(j) / double(p_opt.guide_points - 1);
			g[size_t(j)] = locate_on_card(p_s, r_card, u, q).pos;
			len += j > 0 ? (g[size_t(j)] - g[size_t(j - 1)]).len() : 0.0;
		}
		longest = std::max(longest, len);
		r_card.guides.push_back(std::move(g));
	}
	return longest >= p_opt.min_length;
}

double card_area(const CardSurface &p_s, const std::vector<int32_t> &p_tris) {
	double area = 0.0;
	for (int32_t t : p_tris) {
		const Vec3d &a = p_s.pos[size_t(p_s.tri[size_t(t) * 3])];
		const Vec3d &b = p_s.pos[size_t(p_s.tri[size_t(t) * 3 + 1])];
		const Vec3d &c = p_s.pos[size_t(p_s.tri[size_t(t) * 3 + 2])];
		area += 0.5 * (b - a).cross(c - a).len();
	}
	return area;
}

void finalize_card_weights(const CardSurface &p_s, Card &r_card, const std::vector<double> &p_col_sum, int p_nw, int p_nh, double p_total) {
	r_card.col_cdf.resize(size_t(p_nw));
	double acc = 0.0, span_frac = 0.0, g_len = 0.0;
	const double v_span = std::max(r_card.vh1 - r_card.vh0, 1e-9);
	for (int i = 0; i < p_nw; i++) {
		acc += p_col_sum[size_t(i)];
		r_card.col_cdf[size_t(i)] = acc;
		span_frac += p_col_sum[size_t(i)] * double(r_card.last[size_t(i)] + 1 - r_card.first[size_t(i)]) / v_span;
	}
	for (const auto &g : r_card.guides) {
		for (size_t j = 1; j < g.size(); j++) {
			g_len += (g[j] - g[j - 1]).len();
		}
	}
	r_card.mean_length = (g_len / double(r_card.guides.size())) * span_frac / acc;
	r_card.weight = card_area(p_s, r_card.tris) * p_total / double(int64_t(p_nw) * int64_t(p_nh));
}

std::vector<int32_t> build_weld_ids(const CardSurface &p_s, size_t &r_key_count) {
	const size_t n = p_s.pos.size();
	std::vector<int32_t> weld(n);
	std::unordered_map<WeldKey, int32_t, WeldKeyHash> keys;
	keys.reserve(n);
	for (size_t i = 0; i < n; i++) {
		const WeldKey k{ round_1e5(p_s.pos[i].x), round_1e5(p_s.pos[i].y), round_1e5(p_s.pos[i].z),
			round_1e5(p_s.tex[i].x / double(p_s.width)), round_1e5(p_s.tex[i].y / double(p_s.height)) };
		weld[i] = keys.emplace(k, int32_t(keys.size())).first->second;
	}
	r_key_count = keys.size();
	return weld;
}

std::vector<std::vector<int32_t>> group_welded_tris(const CardSurface &p_s, const std::vector<int32_t> &p_weld, std::vector<int32_t> &r_parent, const std::vector<int32_t> &p_kept) {
	std::unordered_map<int32_t, std::vector<int32_t>> groups;
	for (int32_t t : p_kept) {
		groups[dsu_find(r_parent, p_weld[size_t(p_s.tri[size_t(t) * 3])])].push_back(t);
	}
	std::vector<std::vector<int32_t>> out;
	out.reserve(groups.size());
	for (auto &kv : groups) {
		out.push_back(std::move(kv.second));
	}
	std::sort(out.begin(), out.end(), [](const auto &l, const auto &r) { return l[0] < r[0]; });
	return out;
}

} // namespace

int CardSurface::texel_index(double p_x, double p_y) const {
	return wrap_texel_coord(p_y, height) * width + wrap_texel_coord(p_x, width);
}

float CardSurface::alpha_at(double p_x, double p_y) const {
	return float(rgba[size_t(texel_index(p_x, p_y)) * 4 + 3]) / 255.0f;
}

Vec3d CardSurface::colour_at(double p_x, double p_y) const {
	const size_t o = size_t(texel_index(p_x, p_y)) * 4;
	const auto &t = srgb_table();
	return { t[rgba[o]], t[rgba[o + 1]], t[rgba[o + 2]] };
}

Located locate_on_card(const CardSurface &p_s, const Card &p_c, double p_p, double p_q) {
	size_t best = 0;
	double best_min = -std::numeric_limits<double>::infinity(), b0 = 1.0, b1 = 0.0, b2 = 0.0;
	for (size_t i = 0; i < p_c.tris.size(); i++) {
		const Vec2d &a = p_c.q[i * 3], v0 = p_c.q[i * 3 + 1] - a, v1 = p_c.q[i * 3 + 2] - a;
		double den = v0.x * v1.y - v1.x * v0.y;
		den = std::fabs(den) < 1e-12 ? 1e-12 : den;
		const double dx = p_p - a.x, dy = p_q - a.y;
		const double l1 = (dx * v1.y - v1.x * dy) / den, l2 = (v0.x * dy - dx * v0.y) / den, l0 = 1.0 - l1 - l2;
		const double m = std::min({ l0, l1, l2 });
		if (m > best_min) {
			best_min = m;
			best = i;
			b0 = l0;
			b1 = l1;
			b2 = l2;
		}
	}
	b0 = std::max(b0, 0.0);
	b1 = std::max(b1, 0.0);
	b2 = std::max(b2, 0.0);
	const double sum = std::max(b0 + b1 + b2, 1e-9);
	return interpolate_tri(p_s, p_c.tris[best], b0 / sum, b1 / sum, b2 / sum);
}

std::vector<std::vector<int32_t>> weld_cards(const CardSurface &p_s) {
	size_t key_count = 0;
	const std::vector<int32_t> weld = build_weld_ids(p_s, key_count);
	std::vector<int32_t> parent(key_count), kept;
	std::iota(parent.begin(), parent.end(), 0);
	std::unordered_set<TriKey, TriKeyHash> seen;
	for (int32_t t = 0; t < int32_t(p_s.tri.size() / 3); t++) {
		const int32_t a = weld[size_t(p_s.tri[size_t(t) * 3])], b = weld[size_t(p_s.tri[size_t(t) * 3 + 1])], c = weld[size_t(p_s.tri[size_t(t) * 3 + 2])];
		if (a == b || b == c || a == c) {
			continue;
		}
		int32_t s[3] = { a, b, c };
		std::sort(s, s + 3);
		if (!seen.insert({ s[0], s[1], s[2] }).second) {
			continue;
		}
		kept.push_back(t);
		const int32_t ra = dsu_find(parent, a);
		parent[size_t(dsu_find(parent, b))] = ra;
		parent[size_t(dsu_find(parent, c))] = ra;
	}
	return group_welded_tris(p_s, weld, parent, kept);
}

bool analyse_card(const CardInput &p_in, const std::vector<int32_t> &p_tris, int p_index, AxisStats &r_st, Card &r_out) {
	const CardSurface &s = *p_in.surface;
	const HairOptions &opt = *p_in.opt;
	r_st.cards++;
	r_out = Card{};
	r_out.index = p_index;
	r_out.tris = p_tris;
	r_out.orient = select_orient(s, p_tris, p_in.skin);
	int nw = 0, nh = 0;
	if (!measure_card_raster(s, r_out, nw, nh)) {
		r_st.too_big++;
		return false;
	}
	std::vector<double> col_sum;
	ColumnScanState cs;
	const AlphaRaster raster{ s, nw, nh, opt.alpha_cut };
	if (!scan_card_columns(r_out, raster, col_sum, cs)) {
		r_st.no_hair++;
		return false;
	}
	if (!build_card_guides(s, r_out, opt, cs.first_valid, cs.last_valid)) {
		r_st.short_cards++;
		return false;
	}
	finalize_card_weights(s, r_out, col_sum, nw, nh, cs.total);
	return true;
}

} // namespace GardenBaker::HairInternal
