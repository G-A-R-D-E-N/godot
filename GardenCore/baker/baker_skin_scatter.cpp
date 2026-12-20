/**************************************************************************/
/*  baker_skin_scatter.cpp                                                */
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

#include "baker_material_utils_internal.h"

#include "core/variant/variant.h"

namespace GardenBaker {
namespace mat_utils {
namespace {

constexpr int k_pad_rings = 8;
constexpr double k_rim_fade_low = 0.55;
constexpr double k_rim_fade_high = 0.95;
constexpr double k_seam_fade_texels = 3.0;
constexpr double k_seam_fade_min_w = 2.0;

struct IslandMap {
	std::vector<int32_t> own;
	std::vector<double> share;
};

struct IslandBox {
	int x0 = 0;
	int y0 = 0;
	int x1 = 0;
	int y1 = 0;
};

struct IslandBlurCtx {
	const std::vector<double> &log_lum;
	const ScatterGrid &grid;
	const IslandMap &isl;
	double sigma = 0.0;
	std::vector<double> &base;
	std::vector<double> &inside;
};

struct PadUpdate {
	size_t idx = 0;
	double r = 0.0;
	double g = 0.0;
	double b = 0.0;
};

double boundary_a(double p_eta) {
	const double f = fdr(p_eta);
	return (1.0 + f) / (1.0 - f);
}

double total_reflectance(double p_alpha_p, double p_a) {
	const double s = std::sqrt(3.0 * (1.0 - p_alpha_p));
	return p_alpha_p * 0.5 * (1.0 + std::exp(-4.0 / 3.0 * p_a * s)) * std::exp(-s);
}

double reduced_albedo(double p_refl, double p_a) {
	if (p_refl <= 0.0) {
		return 0.0;
	}
	double lo = 0.0;
	double hi = k_max_reduced_albedo;
	if (p_refl >= total_reflectance(hi, p_a)) {
		return hi;
	}
	for (int i = 0; i < 64; i++) {
		const double mid = 0.5 * (lo + hi);
		if (total_reflectance(mid, p_a) < p_refl) {
			lo = mid;
		} else {
			hi = mid;
		}
	}
	return 0.5 * (lo + hi);
}

double unit_variance(double p_alpha_p, double p_a) {
	const double s = std::sqrt(3.0 * (1.0 - std::min(p_alpha_p, k_max_reduced_albedo)));
	const double zv = 1.0 + 4.0 * p_a / 3.0;
	const double er = std::exp(-s);
	const double ev = std::exp(-s * zv);
	return (er + zv * ev) / (s * (er + ev));
}

double shape_factor(double p_refl, double p_a) {
	const double ap = reduced_albedo(p_refl, p_a);
	return ap * ap * unit_variance(ap, p_a);
}

std::vector<double> build_radius_table(double p_mu, double p_a, double p_weight) {
	std::vector<double> tbl(k_table_size);
	const double inv_mu2 = 1.0 / (p_mu * p_mu);
	for (int i = 0; i < k_table_size; i++) {
		const double r = static_cast<double>(i) / static_cast<double>(k_table_size - 1);
		tbl[size_t(i)] = std::sqrt((shape_factor(r, p_a) * inv_mu2) / p_weight);
	}
	return tbl;
}

double lookup_table(const std::vector<double> &p_tbl, double p_refl) {
	const double x = std::clamp(p_refl, 0.0, 1.0) * static_cast<double>(k_table_size - 1);
	const int i = std::min(static_cast<int>(x), k_table_size - 2);
	const double f = x - static_cast<double>(i);
	return p_tbl[size_t(i)] * (1.0 - f) + p_tbl[size_t(i) + 1u] * f;
}

void scan_pad_row(const ScatterArgs &p_a, const std::vector<float> &p_img, const std::vector<uint8_t> &p_fill, int p_y, std::vector<PadUpdate> &r_out) {
	static const int dx[4] = { -1, 1, 0, 0 };
	static const int dy[4] = { 0, 0, -1, 1 };
	for (int x = 0; x < p_a.src_w; x++) {
		const size_t i = size_t(p_y) * size_t(p_a.src_w) + size_t(x);
		if (p_fill[i] != 0) {
			continue;
		}
		double r = 0.0, g = 0.0, b = 0.0;
		int cnt = 0;
		for (int k = 0; k < 4; k++) {
			const int xx = x + dx[k];
			const int yy = p_y + dy[k];
			if (xx < 0 || yy < 0 || xx >= p_a.src_w || yy >= p_a.src_h) {
				continue;
			}
			const size_t j = size_t(yy) * size_t(p_a.src_w) + size_t(xx);
			if (p_fill[j] == 0) {
				continue;
			}
			r += srgb_to_linear_d(p_img[j * 4u + 0u]);
			g += srgb_to_linear_d(p_img[j * 4u + 1u]);
			b += srgb_to_linear_d(p_img[j * 4u + 2u]);
			cnt++;
		}
		if (cnt > 0) {
			r_out.push_back({ i, r / cnt, g / cnt, b / cnt });
		}
	}
}

bool apply_pad_updates(const std::vector<std::vector<PadUpdate>> &p_rows, std::vector<float> &r_img, std::vector<uint8_t> &r_fill) {
	bool changed = false;
	for (const auto &row : p_rows) {
		for (const PadUpdate &u : row) {
			r_img[u.idx * 4u + 0u] = static_cast<float>(linear_to_srgb_d(u.r));
			r_img[u.idx * 4u + 1u] = static_cast<float>(linear_to_srgb_d(u.g));
			r_img[u.idx * 4u + 2u] = static_cast<float>(linear_to_srgb_d(u.b));
			r_fill[u.idx] = 1;
			changed = true;
		}
	}
	return changed;
}

void pad_islands(const ScatterArgs &p_a, std::vector<float> &r_img) {
	const size_t n = size_t(p_a.src_w) * size_t(p_a.src_h);
	std::vector<uint8_t> filled(n, 0);
	bool any = false;
	for (size_t i = 0; i < n; i++) {
		filled[i] = p_a.coverage[i] > 0.0 ? 1 : 0;
		any = any || (filled[i] != 0);
	}
	if (!any) {
		return;
	}
	std::vector<std::vector<PadUpdate>> per_row(size_t(p_a.src_h));
	for (int ring = 0; ring < k_pad_rings; ring++) {
		auto body = [&](int p_y) {
			per_row[size_t(p_y)].clear();
			scan_pad_row(p_a, r_img, filled, p_y, per_row[size_t(p_y)]);
		};
		parallel_for(p_a.src_h, p_a.max_threads, body);
		if (!apply_pad_updates(per_row, r_img, filled)) {
			break;
		}
	}
}

std::vector<double> downsample_linear(const std::vector<float> &p_srgb, const ScatterArgs &p_a, int p_w, int p_h) {
	std::vector<double> out(size_t(p_w) * size_t(p_h) * 3u);
	const int f = p_a.factor;
	const double inv = 1.0 / static_cast<double>(f * f);
	auto body = [&](int p_y) {
		for (int x = 0; x < p_w; x++) {
			for (int c = 0; c < 3; c++) {
				double sum = 0.0;
				for (int t = 0; t < f * f; t++) {
					const size_t sx = size_t(x * f + t % f);
					const size_t sy = size_t(p_y * f + t / f);
					const float v = p_srgb[(sy * size_t(p_a.src_w) + sx) * 4u + size_t(c)];
					sum += srgb_to_linear_d(std::clamp(static_cast<double>(v), 0.0, 1.0));
				}
				out[(size_t(p_y) * size_t(p_w) + size_t(x)) * 3u + size_t(c)] = sum * inv;
			}
		}
	};
	parallel_for(p_h, p_a.max_threads, body);
	return out;
}

void tally_island_cell(const std::vector<double> &p_labels, const ScatterArgs &p_a, int p_x, int p_y, int32_t &r_own, double &r_share) {
	const int f = p_a.factor;
	std::vector<std::pair<int32_t, int>> counts;
	for (int t = 0; t < f * f; t++) {
		const size_t sx = size_t(p_x * f + t % f);
		const size_t sy = size_t(p_y * f + t / f);
		const int32_t id = static_cast<int32_t>(p_labels[sy * size_t(p_a.src_w) + sx]);
		if (id <= 0) {
			continue;
		}
		auto it = std::find_if(counts.begin(), counts.end(), [id](const auto &p_kv) { return p_kv.first == id; });
		if (it != counts.end()) {
			it->second++;
		} else {
			counts.push_back({ id, 1 });
		}
	}
	int best_cnt = 0;
	for (const auto &kv : counts) {
		if (kv.second > best_cnt) {
			best_cnt = kv.second;
			r_own = kv.first;
		}
	}
	r_share = best_cnt > 0 ? static_cast<double>(best_cnt) / static_cast<double>(f * f) : 0.0;
}

IslandMap islands_down(const std::vector<double> &p_labels, const ScatterArgs &p_a, int p_w, int p_h) {
	IslandMap m;
	const size_t n = size_t(p_w) * size_t(p_h);
	m.own.assign(n, 0);
	m.share.assign(n, 0.0);
	auto body = [&](int p_y) {
		for (int x = 0; x < p_w; x++) {
			const size_t i = size_t(p_y) * size_t(p_w) + size_t(x);
			tally_island_cell(p_labels, p_a, x, p_y, m.own[i], m.share[i]);
		}
	};
	parallel_for(p_h, p_a.max_threads, body);
	return m;
}

std::vector<double> min_down(const std::vector<double> &p_src, const ScatterArgs &p_a, int p_w, int p_h) {
	if (p_a.factor == 1) {
		return p_src;
	}
	std::vector<double> out(size_t(p_w) * size_t(p_h));
	const int f = p_a.factor;
	auto body = [&](int p_y) {
		for (int x = 0; x < p_w; x++) {
			double m = std::numeric_limits<double>::max();
			for (int t = 0; t < f * f; t++) {
				const size_t sx = size_t(x * f + t % f);
				const size_t sy = size_t(p_y * f + t / f);
				m = std::min(m, p_src[sy * size_t(p_a.src_w) + sx]);
			}
			out[size_t(p_y) * size_t(p_w) + size_t(x)] = m / static_cast<double>(f);
		}
	};
	parallel_for(p_h, p_a.max_threads, body);
	return out;
}

std::vector<double> build_gauss_kernel(double p_sigma, int &r_radius) {
	r_radius = static_cast<int>(std::ceil(3.0 * p_sigma));
	std::vector<double> k(size_t(2 * r_radius + 1));
	double total = 0.0;
	for (int i = -r_radius; i <= r_radius; i++) {
		const double w = std::exp(-static_cast<double>(i * i) / (2.0 * p_sigma * p_sigma));
		k[size_t(i + r_radius)] = w;
		total += w;
	}
	for (double &w : k) {
		w /= total;
	}
	return k;
}

std::vector<double> gauss_blur(const std::vector<double> &p_src, int p_w, int p_h, double p_sigma, int p_max_threads) {
	if (p_sigma < 0.3) {
		return p_src;
	}
	int radius = 0;
	const std::vector<double> kernel = build_gauss_kernel(p_sigma, radius);
	std::vector<double> tmp(size_t(p_w) * size_t(p_h));
	std::vector<double> out(size_t(p_w) * size_t(p_h));
	auto pass_h = [&](int p_y) {
		for (int x = 0; x < p_w; x++) {
			double s = 0.0;
			for (int k = -radius; k <= radius; k++) {
				s += kernel[size_t(k + radius)] * p_src[size_t(p_y) * size_t(p_w) + size_t(std::clamp(x + k, 0, p_w - 1))];
			}
			tmp[size_t(p_y) * size_t(p_w) + size_t(x)] = s;
		}
	};
	auto pass_v = [&](int p_y) {
		for (int x = 0; x < p_w; x++) {
			double s = 0.0;
			for (int k = -radius; k <= radius; k++) {
				s += kernel[size_t(k + radius)] * tmp[size_t(std::clamp(p_y + k, 0, p_h - 1)) * size_t(p_w) + size_t(x)];
			}
			out[size_t(p_y) * size_t(p_w) + size_t(x)] = s;
		}
	};
	parallel_for(p_h, p_max_threads, pass_h);
	parallel_for(p_h, p_max_threads, pass_v);
	return out;
}

void blur_single_island(IslandBlurCtx &r_ctx, int32_t p_id, const IslandBox &p_b) {
	const int pad = static_cast<int>(std::ceil(3.0 * r_ctx.sigma)) + 1;
	const int x0 = std::max(0, p_b.x0 - pad);
	const int y0 = std::max(0, p_b.y0 - pad);
	const int bw = std::min(r_ctx.grid.w - 1, p_b.x1 + pad) - x0 + 1;
	const int bh = std::min(r_ctx.grid.h - 1, p_b.y1 + pad) - y0 + 1;
	std::vector<double> c(size_t(bw) * size_t(bh), 0.0);
	std::vector<double> held(size_t(bw) * size_t(bh), 0.0);
	for (int y = 0; y < bh; y++) {
		for (int x = 0; x < bw; x++) {
			const size_t i = size_t(y + y0) * size_t(r_ctx.grid.w) + size_t(x + x0);
			if (r_ctx.isl.own[i] == p_id) {
				c[size_t(y) * size_t(bw) + size_t(x)] = r_ctx.isl.share[i];
				held[size_t(y) * size_t(bw) + size_t(x)] = r_ctx.isl.share[i] * r_ctx.log_lum[i];
			}
		}
	}
	const std::vector<double> num = gauss_blur(held, bw, bh, r_ctx.sigma, r_ctx.grid.max_threads);
	const std::vector<double> den = gauss_blur(c, bw, bh, r_ctx.sigma, r_ctx.grid.max_threads);
	for (int y = 0; y < bh; y++) {
		for (int x = 0; x < bw; x++) {
			const size_t i = size_t(y + y0) * size_t(r_ctx.grid.w) + size_t(x + x0);
			if (r_ctx.isl.own[i] == p_id) {
				const size_t bi = size_t(y) * size_t(bw) + size_t(x);
				r_ctx.inside[i] = den[bi];
				r_ctx.base[i] = den[bi] > 1e-6 ? num[bi] / den[bi] : r_ctx.log_lum[i];
			}
		}
	}
}

void island_blur(IslandBlurCtx &r_ctx) {
	std::unordered_map<int32_t, IslandBox> boxes;
	for (int y = 0; y < r_ctx.grid.h; y++) {
		for (int x = 0; x < r_ctx.grid.w; x++) {
			const int32_t id = r_ctx.isl.own[size_t(y) * size_t(r_ctx.grid.w) + size_t(x)];
			if (id == 0) {
				continue;
			}
			auto it = boxes.find(id);
			if (it == boxes.end()) {
				boxes.emplace(id, IslandBox{ x, y, x, y });
			} else {
				it->second = { std::min(it->second.x0, x), std::min(it->second.y0, y), std::max(it->second.x1, x), std::max(it->second.y1, y) };
			}
		}
	}
	for (const auto &kv : boxes) {
		blur_single_island(r_ctx, kv.first, kv.second);
	}
}

std::vector<double> compute_log_lum_and_skin(ScatterField &r_f, const ScatterGrid &p_g, const ScatterSettings &p_s) {
	const size_t n = size_t(p_g.w) * size_t(p_g.h);
	r_f.skin.resize(n);
	std::vector<double> log_lum(n);
	auto lum_body = [&](int p_y) {
		for (int x = 0; x < p_g.w; x++) {
			const size_t i = size_t(p_y) * size_t(p_g.w) + size_t(x);
			const double r = r_f.linear[i * 3u + 0u];
			const double g = r_f.linear[i * 3u + 1u];
			const double b = r_f.linear[i * 3u + 2u];
			r_f.skin[i] = smoothstep_d(p_s.skin_chroma_low, p_s.skin_chroma_high, (r - b) / (r + g + b + 1e-6));
			log_lum[i] = std::log(std::max(0.2126 * r + 0.7152 * g + 0.0722 * b, 1e-5));
		}
	};
	parallel_for(p_g.h, p_g.max_threads, lum_body);
	return log_lum;
}

void compute_weights(ScatterField &r_f, const ScatterGrid &p_g, const ScatterSettings &p_s, const IslandMap *p_isl, const std::vector<double> *p_rim) {
	const size_t n = size_t(p_g.w) * size_t(p_g.h);
	const std::vector<double> log_lum = compute_log_lum_and_skin(r_f, p_g, p_s);
	const double blur_sigma = p_s.mark_scale * std::sqrt(p_s.ref_var_mm2[0] / p_s.weight) * p_g.texels_per_mm;
	std::vector<double> base_lum = p_isl ? log_lum : gauss_blur(log_lum, p_g.w, p_g.h, blur_sigma, p_g.max_threads);
	std::vector<double> inside(p_isl ? n : 0, 0.0);
	if (p_isl) {
		IslandBlurCtx ctx{ log_lum, p_g, *p_isl, blur_sigma, base_lum, inside };
		island_blur(ctx);
	}
	r_f.weight.resize(n);
	auto w_body = [&](int p_y) {
		for (int x = 0; x < p_g.w; x++) {
			const size_t i = size_t(p_y) * size_t(p_g.w) + size_t(x);
			double mark = smoothstep_d(p_s.mark_low, p_s.mark_high, std::fabs(log_lum[i] - base_lum[i]));
			if (p_isl) {
				mark *= p_isl->own[i] > 0 ? smoothstep_d(k_rim_fade_low, k_rim_fade_high, inside[i]) : 0.0;
			}
			if (p_rim) {
				mark *= smoothstep_d(k_seam_fade_texels, k_seam_fade_texels + std::max(k_seam_fade_min_w, blur_sigma), (*p_rim)[i]);
			}
			r_f.weight[i] = p_s.weight * r_f.skin[i] * (1.0 - mark);
		}
	};
	parallel_for(p_g.h, p_g.max_threads, w_body);
}

void compute_sigma_field(ScatterField &r_f, const ScatterGrid &p_g, const ScatterSettings &p_s) {
	const double a = boundary_a(p_s.ior);
	std::array<std::vector<double>, 3> tables;
	for (int c = 0; c < 3; c++) {
		const double mu = std::sqrt(shape_factor(p_s.ref_albedo[size_t(c)], a) / p_s.ref_var_mm2[size_t(c)]);
		tables[size_t(c)] = build_radius_table(mu, a, p_s.weight);
	}
	const size_t n = size_t(p_g.w) * size_t(p_g.h);
	r_f.sigma.resize(n * 3u);
	auto body = [&](int p_y) {
		for (int x = 0; x < p_g.w; x++) {
			const size_t i = size_t(p_y) * size_t(p_g.w) + size_t(x);
			for (int c = 0; c < 3; c++) {
				r_f.sigma[i * 3u + size_t(c)] = lookup_table(tables[size_t(c)], r_f.linear[i * 3u + size_t(c)]);
			}
		}
	};
	parallel_for(p_g.h, p_g.max_threads, body);
}

double compute_peak_and_share(const ScatterField &p_f, const IslandMap *p_isl, double &r_share) {
	double peak = 0.0;
	double skin_sum = 0.0;
	size_t covered = 0;
	for (size_t i = 0; i < p_f.skin.size(); i++) {
		if (p_isl && !(p_isl->share[i] > 0.0)) {
			continue;
		}
		covered++;
		skin_sum += p_f.skin[i];
		if (p_f.skin[i] > 0.0) {
			peak = std::max(peak, std::max({ p_f.sigma[i * 3u], p_f.sigma[i * 3u + 1u], p_f.sigma[i * 3u + 2u] }));
		}
	}
	r_share = covered > 0 ? skin_sum / static_cast<double>(covered) : 0.0;
	return std::max(0.05, std::ceil(peak / 0.05) * 0.05);
}

bool pack_scatter_outputs(const ScatterField &p_f, const ScatterGrid &p_g, const IslandMap *p_isl, Dictionary &r_res) {
	double share = 0.0;
	const double range = compute_peak_and_share(p_f, p_isl, share);
	const size_t n = size_t(p_g.w) * size_t(p_g.h);
	PackedFloat32Array cw;
	PackedFloat32Array rr;
	if (cw.resize(static_cast<int64_t>(n * 4u)) != OK || rr.resize(static_cast<int64_t>(n * 4u)) != OK) {
		return false;
	}
	float *cwp = cw.ptrw();
	float *rrp = rr.ptrw();
	auto body = [&](int p_y) {
		for (int x = 0; x < p_g.w; x++) {
			const size_t i = size_t(p_y) * size_t(p_g.w) + size_t(x);
			const double m = std::max({ p_f.sigma[i * 3u], p_f.sigma[i * 3u + 1u], p_f.sigma[i * 3u + 2u] });
			for (int c = 0; c < 3; c++) {
				cwp[i * 4u + size_t(c)] = static_cast<float>(linear_to_srgb_d(p_f.linear[i * 3u + size_t(c)]));
				rrp[i * 4u + size_t(c)] = m > 0.0 ? static_cast<float>(p_f.sigma[i * 3u + size_t(c)] / m) : 1.0f;
			}
			cwp[i * 4u + 3u] = static_cast<float>(p_f.weight[i]);
			rrp[i * 4u + 3u] = static_cast<float>(std::clamp(m / range, 0.0, 1.0));
		}
	};
	parallel_for(p_g.h, p_g.max_threads, body);
	r_res["color_weight"] = cw;
	r_res["radius_scale_radius"] = rr;
	r_res["radius_range_mm"] = range;
	r_res["skin_share"] = share;
	return true;
}

bool prepare_mesh_maps(ScatterArgs &r_a, int &r_islands) {
	if (!r_a.mesh.valid) {
		r_islands = r_a.coverage.empty() ? 0 : count_islands(r_a.coverage);
		return true;
	}
	std::vector<int32_t> canon;
	if (!build_canonical(r_a.mesh, canon)) {
		return false;
	}
	const std::vector<int32_t> welded = weld_triangles(r_a.mesh, canon);
	const int32_t dims[2] = { r_a.src_w, r_a.src_h };
	if (r_a.coverage.empty() && !compute_coverage(r_a.mesh, welded, dims, r_a.coverage, r_islands)) {
		return false;
	}
	if (r_islands == 0 && !r_a.coverage.empty()) {
		r_islands = count_islands(r_a.coverage);
	}
	return !r_a.rim_distance.empty() || compute_rim_distance(r_a.mesh, welded, dims, r_a.rim_distance);
}

Dictionary build_scatter_result(const ScatterGrid &p_g, const ScatterArgs &p_a, int p_islands, const WeldStats &p_ws) {
	Dictionary res;
	res["ok"] = true;
	res["width"] = p_g.w;
	res["height"] = p_g.h;
	res["factor"] = p_g.factor;
	res["density_per_mm"] = p_a.density;
	res["islands"] = p_islands;
	res["weld_applied"] = p_ws.applied;
	res["weld_pairs"] = p_ws.pairs;
	res["weld_side_edges"] = p_ws.side_edges;
	res["weld_constraints"] = p_ws.constraints;
	res["weld_band_texels"] = p_ws.band_texels;
	res["weld_error_before"] = p_ws.error_before;
	res["weld_error_after"] = p_ws.error_after;
	return res;
}

WeldStats maybe_apply_weld(ScatterField &r_field, const ScatterGrid &p_grid, const ScatterArgs &p_args) {
	if (!p_args.seam_weld || !p_args.mesh.valid) {
		return WeldStats{};
	}
	return apply_skin_weld(r_field, p_grid, p_args.mesh, p_args.weld_settings);
}

} // namespace

double fdr(double p_eta) {
	return -1.440 / (p_eta * p_eta) + 0.710 / p_eta + 0.668 + 0.0636 * p_eta;
}

Dictionary run_skin_scatter_v1(const Dictionary &p_spec) {
	ScatterArgs args;
	String err;
	if (!parse_scatter_args(p_spec, args, err)) {
		return make_fail(err);
	}
	int islands = 0;
	if (!prepare_mesh_maps(args, islands)) {
		return make_fail("mesh coordinates overflow or cannot be welded");
	}
	if (!args.coverage.empty()) {
		pad_islands(args, args.srgb_rgba);
	}
	const ScatterGrid grid{ args.src_w / args.factor, args.src_h / args.factor, args.factor, args.max_threads, args.density / args.factor };
	ScatterField field;
	field.linear = downsample_linear(args.srgb_rgba, args, grid.w, grid.h);
	const bool has_cov = !args.coverage.empty();
	const IslandMap isl = has_cov ? islands_down(args.coverage, args, grid.w, grid.h) : IslandMap{};
	const std::vector<double> rim = args.rim_distance.empty() ? std::vector<double>{} : min_down(args.rim_distance, args, grid.w, grid.h);
	const IslandMap *isl_ptr = has_cov ? &isl : nullptr;
	compute_weights(field, grid, args.settings, isl_ptr, args.rim_distance.empty() ? nullptr : &rim);
	compute_sigma_field(field, grid, args.settings);
	Dictionary res = build_scatter_result(grid, args, islands, maybe_apply_weld(field, grid, args));
	return pack_scatter_outputs(field, grid, isl_ptr, res) ? res : make_fail("failed to allocate skin scatter output arrays");
}

} // namespace mat_utils
} // namespace GardenBaker
