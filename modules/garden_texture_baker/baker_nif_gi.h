/**************************************************************************/
/*  baker_nif_gi.h                                                        */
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

#include "core/math/color.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>
#include <vector>

namespace GardenBaker {

struct GiAlbedoHint {
	bool present = false;
	int width = 0;
	int height = 0;
	PackedByteArray rgba8;
	Vector2 opacity_range = Vector2(0.0f, 1.0f);
	float alpha_scissor = 0.5f;
	int32_t opacity_mode = 0;
	Color tint_linear = Color(1, 1, 1, 1);
	float base_weight = 1.0f;
	float base_metalness = 0.0f;
	Vector2 uv_offset = Vector2(0, 0);
	Vector2 uv_scale = Vector2(1, 1);
	bool use_vertex_color = false;
	bool vertex_color_is_srgb = false;
	bool use_vertex_alpha = false;
};

struct GiAlbedoResult {
	bool valid = false;
	Vector3 gi_albedo;
	float gi_metalness = 0.0f;
	bool has_coverage = false;
	float gi_coverage = 1.0f;
};

namespace nif_gi_detail {

inline double srgb_byte_to_linear(uint8_t p_v) {
	const double s = static_cast<double>(p_v) / 255.0;
	return s <= 0.04045 ? (s / 12.92) : std::pow((s + 0.055) / 1.055, 2.4);
}

struct ToneMip {
	int w = 0;
	int h = 0;
	std::vector<float> rgb;
	std::vector<float> cov;
};

struct ToneTex {
	std::vector<ToneMip> mips;

	static int wrap(int64_t p_i, int p_n) {
		const int64_t m = p_i % p_n;
		return static_cast<int>(m < 0 ? m + p_n : m);
	}

	static void downsample_texel(const ToneMip &p_prev, ToneMip &r_next, int p_x, int p_y) {
		const size_t o = static_cast<size_t>(p_y * r_next.w + p_x);
		const int x0 = std::min(2 * p_x, p_prev.w - 1);
		const int y0 = std::min(2 * p_y, p_prev.h - 1);
		const int x1 = p_x == r_next.w - 1 ? p_prev.w - 1 : 2 * p_x + 1;
		const int y1 = p_y == r_next.h - 1 ? p_prev.h - 1 : 2 * p_y + 1;
		const float wgt = 1.0f / static_cast<float>((x1 - x0 + 1) * (y1 - y0 + 1));
		for (int sy = y0; sy <= y1; sy++) {
			for (int sx = x0; sx <= x1; sx++) {
				const size_t i = static_cast<size_t>(sy * p_prev.w + sx);
				r_next.cov[o] += p_prev.cov[i] * wgt;
				r_next.rgb[o * 3 + 0] += p_prev.rgb[i * 3 + 0] * wgt;
				r_next.rgb[o * 3 + 1] += p_prev.rgb[i * 3 + 1] * wgt;
				r_next.rgb[o * 3 + 2] += p_prev.rgb[i * 3 + 2] * wgt;
			}
		}
	}

	void build_pyramid() {
		while (mips.back().w > 1 || mips.back().h > 1) {
			const ToneMip &prev = mips.back();
			ToneMip next;
			next.w = std::max(1, prev.w / 2);
			next.h = std::max(1, prev.h / 2);
			next.rgb.assign(static_cast<size_t>(next.w * next.h) * 3, 0.0f);
			next.cov.assign(static_cast<size_t>(next.w * next.h), 0.0f);
			for (int y = 0; y < next.h; y++) {
				for (int x = 0; x < next.w; x++) {
					downsample_texel(prev, next, x, y);
				}
			}
			mips.push_back(std::move(next));
		}
	}

	static bool from_rgba8(int p_w, int p_h, const uint8_t *p_rgba, float p_thresh, bool p_alpha_weighted, bool p_linear, ToneTex &r_out) {
		if (p_w <= 0 || p_h <= 0 || p_rgba == nullptr) {
			return false;
		}
		const int w = std::min(p_w, 128), h = std::min(p_h, 128);
		const size_t pix = static_cast<size_t>(w * h);
		std::vector<double> sum(pix * 3, 0.0), cov(pix, 0.0);
		std::vector<int> tot(pix, 0);
		const int thr = p_thresh > 0.0f ? static_cast<int>(std::clamp(std::ceil(p_thresh * 255.0 - 1e-4), 0.0, 256.0)) : 0;
		for (int y = 0; y < p_h; y++) {
			const int oy = static_cast<int>((static_cast<int64_t>(y) * h) / p_h);
			for (int x = 0; x < p_w; x++) {
				const size_t o = static_cast<size_t>(oy * w + static_cast<int>((static_cast<int64_t>(x) * w) / p_w));
				const size_t s = (static_cast<size_t>(y) * static_cast<size_t>(p_w) + static_cast<size_t>(x)) * 4;
				tot[o]++;
				if (p_rgba[s + 3] < thr) {
					continue;
				}
				const double wt = p_alpha_weighted ? (static_cast<double>(p_rgba[s + 3]) / 255.0) : 1.0;
				cov[o] += wt;
				sum[o * 3 + 0] += wt * (p_linear ? p_rgba[s + 0] / 255.0 : srgb_byte_to_linear(p_rgba[s + 0]));
				sum[o * 3 + 1] += wt * (p_linear ? p_rgba[s + 1] / 255.0 : srgb_byte_to_linear(p_rgba[s + 1]));
				sum[o * 3 + 2] += wt * (p_linear ? p_rgba[s + 2] / 255.0 : srgb_byte_to_linear(p_rgba[s + 2]));
			}
		}
		ToneMip base;
		base.w = w;
		base.h = h;
		base.rgb.assign(pix * 3, 0.0f);
		base.cov.assign(pix, 0.0f);
		for (size_t i = 0; i < pix; i++) {
			if (tot[i] == 0) {
				continue;
			}
			const double inv = 1.0 / static_cast<double>(tot[i]);
			base.cov[i] = static_cast<float>(cov[i] * inv);
			base.rgb[i * 3 + 0] = static_cast<float>(sum[i * 3 + 0] * inv);
			base.rgb[i * 3 + 1] = static_cast<float>(sum[i * 3 + 1] * inv);
			base.rgb[i * 3 + 2] = static_cast<float>(sum[i * 3 + 2] * inv);
		}
		r_out.mips.clear();
		r_out.mips.push_back(std::move(base));
		r_out.build_pyramid();
		return true;
	}

	void sample(double p_u, double p_v, int p_lvl, double &r_r, double &r_g, double &r_b, double &r_c) const {
		const ToneMip &m = mips[static_cast<size_t>(std::clamp(p_lvl, 0, static_cast<int>(mips.size()) - 1))];
		const double x = p_u * m.w - 0.5, y = p_v * m.h - 0.5;
		const double fx = std::floor(x), fy = std::floor(y);
		const double tx = x - fx, ty = y - fy;
		const int x0 = wrap(static_cast<int64_t>(fx), m.w), x1 = wrap(static_cast<int64_t>(fx) + 1, m.w);
		const int y0 = wrap(static_cast<int64_t>(fy), m.h), y1 = wrap(static_cast<int64_t>(fy) + 1, m.h);
		const size_t idx[4] = {
			static_cast<size_t>(y0 * m.w + x0), static_cast<size_t>(y0 * m.w + x1),
			static_cast<size_t>(y1 * m.w + x0), static_cast<size_t>(y1 * m.w + x1)
		};
		const double wt[4] = { (1.0 - tx) * (1.0 - ty), tx * (1.0 - ty), (1.0 - tx) * ty, tx * ty };
		r_r = r_g = r_b = r_c = 0.0;
		for (int k = 0; k < 4; k++) {
			r_r += m.rgb[idx[k] * 3 + 0] * wt[k];
			r_g += m.rgb[idx[k] * 3 + 1] * wt[k];
			r_b += m.rgb[idx[k] * 3 + 2] * wt[k];
			r_c += m.cov[idx[k]] * wt[k];
		}
	}
};

struct ToneMeshView {
	const PackedVector3Array *verts = nullptr;
	const PackedInt32Array *tris = nullptr;
	const PackedVector2Array *uvs = nullptr;
	Vector2 scale;
	Vector2 offset;
};

struct ToneTri {
	double u[3] = {};
	double v[3] = {};
	Vector3 col[3];
};

struct ToneInset {
	double s = 1.0;
	double b = 1.0 / 3.0;
	double c = 1.0 / 3.0;
};

struct ToneSums {
	double r = 0.0;
	double g = 0.0;
	double b = 0.0;
	double w = 0.0;
};

struct ToneMean {
	double r = 0.0;
	double g = 0.0;
	double b = 0.0;
};

inline double compute_triangle_areas(const ToneMeshView &p_mesh, std::vector<double> &r_areas) {
	const int64_t vcount = p_mesh.verts->size();
	const int64_t tcount = static_cast<int64_t>(r_areas.size());
	const Vector3 *vp = p_mesh.verts->ptr();
	const int32_t *tp = p_mesh.tris->ptr();
	double total_area = 0.0;
	for (int64_t t = 0; t < tcount; t++) {
		const int32_t a = tp[t * 3 + 0], b = tp[t * 3 + 1], c = tp[t * 3 + 2];
		if (a < 0 || b < 0 || c < 0 || a >= vcount || b >= vcount || c >= vcount) {
			continue;
		}
		const double area = 0.5 * static_cast<double>((vp[b] - vp[a]).cross(vp[c] - vp[a]).length());
		if (area > 0.0) {
			r_areas[static_cast<size_t>(t)] = area;
			total_area += area;
		}
	}
	return total_area;
}

inline void load_tone_tri(const ToneMeshView &p_mesh, const std::vector<Vector3> &p_colors, int64_t p_t, ToneTri &r_tri) {
	const int32_t *tp = p_mesh.tris->ptr();
	const Vector2 *uvp = p_mesh.uvs->ptr();
	const int64_t uvc = p_mesh.uvs->size();
	for (int k = 0; k < 3; k++) {
		const int32_t idx = tp[p_t * 3 + k];
		const Vector2 uv = idx < uvc ? uvp[idx] : Vector2();
		r_tri.u[k] = static_cast<double>(uv.x) * p_mesh.scale.x + p_mesh.offset.x;
		r_tri.v[k] = static_cast<double>(uv.y) * p_mesh.scale.y + p_mesh.offset.y;
		r_tri.col[k] = static_cast<size_t>(idx) < p_colors.size() ? p_colors[static_cast<size_t>(idx)] : Vector3(1, 1, 1);
	}
}

inline ToneInset compute_tone_inset(const ToneTri &p_tri, double p_tw, double p_th, double p_fp, double p_inset_texels) {
	const double *u = p_tri.u;
	const double *v = p_tri.v;
	const double la = std::hypot((u[2] - u[1]) * p_tw, (v[2] - v[1]) * p_th);
	const double lb = std::hypot((u[0] - u[2]) * p_tw, (v[0] - v[2]) * p_th);
	const double lc = std::hypot((u[1] - u[0]) * p_tw, (v[1] - v[0]) * p_th);
	const double per = la + lb + lc;
	ToneInset inset;
	if (per > 0.0) {
		inset.s = std::clamp(1.0 - p_inset_texels / (2.0 * p_fp / per), 0.0, 1.0);
		inset.b = lb / per;
		inset.c = lc / per;
	} else {
		inset.s = 0.0;
	}
	return inset;
}

inline void accumulate_tone_triangle(
		const ToneTex &p_tex,
		const ToneTri &p_tri,
		double p_area,
		double p_total_area,
		double p_inset_texels,
		ToneSums &r_sums) {
	constexpr double R2X = 0.7548776662466927;
	constexpr double R2Y = 0.5698402909980532;
	const double tw = static_cast<double>(p_tex.mips[0].w), th = static_cast<double>(p_tex.mips[0].h);
	const double *u = p_tri.u;
	const double *v = p_tri.v;
	const Vector3 *col = p_tri.col;
	const double fp = std::fabs((u[1] - u[0]) * (v[2] - v[0]) - (u[2] - u[0]) * (v[1] - v[0])) * 0.5 * tw * th;
	const int n = static_cast<int>(std::clamp(std::min(std::ceil(4096.0 * p_area / p_total_area), std::ceil(fp * 4.0)), 1.0, 256.0));
	const bool whole = (std::max({ u[0], u[1], u[2] }) - std::min({ u[0], u[1], u[2] }) >= 1.0) &&
			(std::max({ v[0], v[1], v[2] }) - std::min({ v[0], v[1], v[2] }) >= 1.0);
	const int lvl = (whole && fp / n > 1.0) ? std::min(static_cast<int>(p_tex.mips.size()) - 1, static_cast<int>(std::floor(0.5 * std::log2(fp / n))) + 1) : 0;
	const ToneInset inset = (!whole && p_inset_texels > 0.0) ? compute_tone_inset(p_tri, tw, th, fp, p_inset_texels) : ToneInset();
	const double w = p_area / n;
	for (int i = 0; i < n; i++) {
		double s1 = 1.0 / 3.0, s2 = 1.0 / 3.0;
		if (n > 1) {
			s1 = (0.5 + i * R2X) - std::floor(0.5 + i * R2X);
			s2 = (0.5 + i * R2Y) - std::floor(0.5 + i * R2Y);
			if (s1 + s2 > 1.0) {
				s1 = 1.0 - s1;
				s2 = 1.0 - s2;
			}
		}
		const double wb = inset.b + inset.s * (s1 - inset.b), wc = inset.c + inset.s * (s2 - inset.c), wa = 1.0 - wb - wc;
		double r = 0.0, g = 0.0, b = 0.0, cov = 0.0;
		p_tex.sample(wa * u[0] + wb * u[1] + wc * u[2], wa * v[0] + wb * v[1] + wc * v[2], lvl, r, g, b, cov);
		r_sums.r += w * r * (wa * col[0].x + wb * col[1].x + wc * col[2].x);
		r_sums.g += w * g * (wa * col[0].y + wb * col[1].y + wc * col[2].y);
		r_sums.b += w * b * (wa * col[0].z + wb * col[1].z + wc * col[2].z);
		r_sums.w += w * cov;
	}
}

inline bool accumulate_tone_mean(
		const ToneTex &p_tex,
		const ToneMeshView &p_mesh,
		const std::vector<Vector3> &p_colors,
		double p_inset_texels,
		ToneMean &r_mean) {
	const int64_t vcount = p_mesh.verts->size();
	const int64_t tcount = p_mesh.tris->size() / 3;
	if (vcount <= 0 || tcount <= 0) {
		return false;
	}
	std::vector<double> areas(static_cast<size_t>(tcount), 0.0);
	const double total_area = compute_triangle_areas(p_mesh, areas);
	if (!(total_area > 0.0)) {
		return false;
	}
	ToneSums sums;
	for (int64_t t = 0; t < tcount; t++) {
		const double area = areas[static_cast<size_t>(t)];
		if (!(area > 0.0)) {
			continue;
		}
		ToneTri tri;
		load_tone_tri(p_mesh, p_colors, t, tri);
		accumulate_tone_triangle(p_tex, tri, area, total_area, p_inset_texels, sums);
	}
	if (sums.w <= total_area * 1e-6) {
		return false;
	}
	r_mean.r = sums.r / sums.w;
	r_mean.g = sums.g / sums.w;
	r_mean.b = sums.b / sums.w;
	return true;
}

inline bool gi_hint_usable(const GiAlbedoHint &p_hint) {
	return p_hint.present && p_hint.width > 0 && p_hint.height > 0 &&
			static_cast<int64_t>(p_hint.width) * static_cast<int64_t>(p_hint.height) <= p_hint.rgba8.size() / 4;
}

inline float gi_alpha_threshold(const GiAlbedoHint &p_hint) {
	const float low = static_cast<float>(p_hint.opacity_range.x);
	const float high = static_cast<float>(p_hint.opacity_range.y);
	return p_hint.opacity_mode == 1
			? (high <= low ? (low >= p_hint.alpha_scissor ? 0.0f : 2.0f) : std::clamp((p_hint.alpha_scissor - low) / (high - low), 0.0f, 2.0f))
			: 0.0f;
}

inline std::vector<Vector3> gi_vertex_colors(const GiAlbedoHint &p_hint, const PackedColorArray &p_vcolors) {
	std::vector<Vector3> cols;
	if (p_hint.use_vertex_color && !p_vcolors.is_empty()) {
		cols.resize(static_cast<size_t>(p_vcolors.size()));
		for (int64_t i = 0; i < p_vcolors.size(); i++) {
			const Color c = p_hint.vertex_color_is_srgb ? p_vcolors[i].srgb_to_linear() : p_vcolors[i];
			cols[static_cast<size_t>(i)] = Vector3(c.r, c.g, c.b);
		}
	}
	return cols;
}

inline std::vector<Vector3> gi_vertex_alphas(const GiAlbedoHint &p_hint, const PackedColorArray &p_vcolors) {
	std::vector<Vector3> acols;
	if (p_hint.use_vertex_alpha && !p_vcolors.is_empty()) {
		acols.resize(static_cast<size_t>(p_vcolors.size()));
		for (int64_t i = 0; i < p_vcolors.size(); i++) {
			const float a = p_vcolors[i].a;
			acols[static_cast<size_t>(i)] = Vector3(a, a, a);
		}
	}
	return acols;
}

inline std::vector<uint8_t> gi_opacity_rgba(const GiAlbedoHint &p_hint) {
	const float low = static_cast<float>(p_hint.opacity_range.x);
	const float high = static_cast<float>(p_hint.opacity_range.y);
	const size_t nbytes = static_cast<size_t>(p_hint.width) * static_cast<size_t>(p_hint.height) * 4;
	std::vector<uint8_t> op_rgba(nbytes);
	const uint8_t *src = p_hint.rgba8.ptr();
	for (size_t i = 0; i + 3 < nbytes; i += 4) {
		const uint8_t v = static_cast<uint8_t>(std::lround(std::clamp(low + (high - low) * (src[i + 3] / 255.0), 0.0, 1.0) * 255.0));
		op_rgba[i] = op_rgba[i + 1] = op_rgba[i + 2] = v;
		op_rgba[i + 3] = 255;
	}
	return op_rgba;
}

inline void apply_gi_coverage(
		const GiAlbedoHint &p_hint,
		const ToneMeshView &p_mesh,
		const PackedColorArray &p_vcolors,
		GiAlbedoResult &r_out) {
	const std::vector<uint8_t> op_rgba = gi_opacity_rgba(p_hint);
	ToneTex cov_tex;
	if (!ToneTex::from_rgba8(p_hint.width, p_hint.height, op_rgba.data(), 0.0f, false, true, cov_tex)) {
		return;
	}
	const std::vector<Vector3> acols = gi_vertex_alphas(p_hint, p_vcolors);
	ToneMean cov;
	if (accumulate_tone_mean(cov_tex, p_mesh, acols, 0.0, cov)) {
		r_out.has_coverage = true;
		r_out.gi_coverage = static_cast<float>(std::clamp(cov.r, 0.0, 1.0));
	}
}

} // namespace nif_gi_detail

inline GiAlbedoResult compute_surface_gi_albedo(
		const GiAlbedoHint &p_hint,
		const PackedVector3Array &p_verts,
		const PackedInt32Array &p_tris,
		const PackedVector2Array &p_uvs,
		const PackedColorArray &p_vcolors) {
	GiAlbedoResult out;
	if (!nif_gi_detail::gi_hint_usable(p_hint)) {
		return out;
	}
	const float thr = nif_gi_detail::gi_alpha_threshold(p_hint);
	const bool blend = p_hint.opacity_mode == 2;
	nif_gi_detail::ToneTex tone;
	if (!nif_gi_detail::ToneTex::from_rgba8(p_hint.width, p_hint.height, p_hint.rgba8.ptr(), thr, blend, false, tone)) {
		return out;
	}
	const std::vector<Vector3> cols = nif_gi_detail::gi_vertex_colors(p_hint, p_vcolors);
	const nif_gi_detail::ToneMeshView mesh = { &p_verts, &p_tris, &p_uvs, p_hint.uv_scale, p_hint.uv_offset };
	nif_gi_detail::ToneMean mean;
	if (!nif_gi_detail::accumulate_tone_mean(tone, mesh, cols, 0.5, mean)) {
		return out;
	}
	const float bw = std::clamp(p_hint.base_weight, 0.0f, 1.0f);
	out.valid = true;
	out.gi_albedo = Vector3(
			static_cast<real_t>(std::clamp(mean.r * p_hint.tint_linear.r * bw, 0.0, 1.0)),
			static_cast<real_t>(std::clamp(mean.g * p_hint.tint_linear.g * bw, 0.0, 1.0)),
			static_cast<real_t>(std::clamp(mean.b * p_hint.tint_linear.b * bw, 0.0, 1.0)));
	out.gi_metalness = std::clamp(p_hint.base_metalness, 0.0f, 1.0f);
	if (blend) {
		nif_gi_detail::apply_gi_coverage(p_hint, mesh, p_vcolors, out);
	}
	return out;
}

} // namespace GardenBaker
