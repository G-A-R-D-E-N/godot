/**************************************************************************/
/*  baker_hex_tiling.cpp                                                  */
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

#include "baker_hex_tiling.h"

#include "baker_dds_codec.h"
#include "baker_hex_joints.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace GardenBaker {

namespace {

static constexpr double HEX_MIN_SLOPE_VARIANCE = 1e-5;
static constexpr double HEX_MAX_SEAM_RATIO_CAP = 1e6;
static constexpr double HEX_MIN_NZ = 0.05;
static constexpr double HEX_TWO_PI = 6.28318530717958647692;

inline int wrap_index(int p_v, int p_n) {
	const int m = p_v % p_n;
	return m < 0 ? m + p_n : m;
}

inline bool is_pow2_pos(int p_v) {
	return p_v > 0 && (p_v & (p_v - 1)) == 0;
}

int compute_pow2_downsample_factor(int p_w, int p_h, int p_max_side) {
	int factor = 1;
	const int limit = std::max(1, p_max_side);
	while (std::max(p_w / factor, p_h / factor) > limit && (p_w / factor) > 1 && (p_h / factor) > 1) {
		factor <<= 1;
	}
	return factor;
}

struct HexChannel {
	std::vector<double> r;
	int width = 0;
	int height = 0;

	double at(double p_u, double p_v) const {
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
		const double r00 = r[static_cast<size_t>(y0) * width + x0];
		const double r01 = r[static_cast<size_t>(y0) * width + x1];
		const double r10 = r[static_cast<size_t>(y1) * width + x0];
		const double r11 = r[static_cast<size_t>(y1) * width + x1];
		return (r00 * (1.0 - fx) + r01 * fx) * (1.0 - fy) + (r10 * (1.0 - fx) + r11 * fx) * fy;
	}

	double far_max(double p_radius_tiles) const {
		double far_val = -std::numeric_limits<double>::max();
		const double r2 = p_radius_tiles * p_radius_tiles;
		for (int row = 0; row < height; row++) {
			const double dy = static_cast<double>(std::min(row, height - row)) / static_cast<double>(height);
			for (int col = 0; col < width; col++) {
				const double dx = static_cast<double>(std::min(col, width - col)) / static_cast<double>(width);
				if (dx * dx + dy * dy >= r2) {
					far_val = std::max(far_val, r[static_cast<size_t>(row) * width + col]);
				}
			}
		}
		return far_val;
	}
};

struct HexField {
	std::vector<HexChannel> channels;
	bool flat = true;
	double seam = 0.0;
	double density = 1.0;
	HexGridResult grid;
};

struct HexLatticeResult {
	bool ok = false;
	int a = 0;
	int b = 0;
	int d = 0;
	double min_corr = 0.0;
	double far_corr = 0.0;
	bool flat = true;
	bool height_exact = false;
	double seam = 0.0;
	double density = 1.0;
	HexGridResult grid;
};

void fft_1d(double *p_re, double *p_im, int p_n, bool p_inverse) {
	for (int i = 1, j = 0; i < p_n; i++) {
		int bit = p_n >> 1;
		for (; j & bit; bit >>= 1) {
			j ^= bit;
		}
		j ^= bit;
		if (i < j) {
			std::swap(p_re[i], p_re[j]);
			std::swap(p_im[i], p_im[j]);
		}
	}
	const double sign = p_inverse ? 1.0 : -1.0;
	for (int len = 2; len <= p_n; len <<= 1) {
		const double ang = sign * HEX_TWO_PI / static_cast<double>(len);
		const double wr_step = std::cos(ang);
		const double wi_step = std::sin(ang);
		const int half = len >> 1;
		for (int i = 0; i < p_n; i += len) {
			double wr = 1.0;
			double wi = 0.0;
			for (int j = 0; j < half; j++) {
				const double ur = p_re[i + j];
				const double ui = p_im[i + j];
				const double vr = p_re[i + j + half] * wr - p_im[i + j + half] * wi;
				const double vi = p_re[i + j + half] * wi + p_im[i + j + half] * wr;
				p_re[i + j] = ur + vr;
				p_im[i + j] = ui + vi;
				p_re[i + j + half] = ur - vr;
				p_im[i + j + half] = ui - vi;
				const double nwr = wr * wr_step - wi * wi_step;
				wi = wr * wi_step + wi * wr_step;
				wr = nwr;
			}
		}
	}
	if (p_inverse) {
		const double inv_n = 1.0 / static_cast<double>(p_n);
		for (int i = 0; i < p_n; i++) {
			p_re[i] *= inv_n;
			p_im[i] *= inv_n;
		}
	}
}

void fft_2d(std::vector<double> &r_re, std::vector<double> &r_im, int p_w, int p_h, bool p_inverse) {
	for (int y = 0; y < p_h; y++) {
		fft_1d(r_re.data() + static_cast<size_t>(y) * p_w, r_im.data() + static_cast<size_t>(y) * p_w, p_w, p_inverse);
	}
	std::vector<double> col_re(static_cast<size_t>(p_h));
	std::vector<double> col_im(static_cast<size_t>(p_h));
	for (int x = 0; x < p_w; x++) {
		for (int y = 0; y < p_h; y++) {
			col_re[static_cast<size_t>(y)] = r_re[static_cast<size_t>(y) * p_w + x];
			col_im[static_cast<size_t>(y)] = r_im[static_cast<size_t>(y) * p_w + x];
		}
		fft_1d(col_re.data(), col_im.data(), p_h, p_inverse);
		for (int y = 0; y < p_h; y++) {
			r_re[static_cast<size_t>(y) * p_w + x] = col_re[static_cast<size_t>(y)];
			r_im[static_cast<size_t>(y) * p_w + x] = col_im[static_cast<size_t>(y)];
		}
	}
}

double wrap_ratio(const std::vector<double> &p_g, int p_w, int p_h, bool p_columns, bool p_differenced) {
	const int along = p_columns ? p_w : p_h;
	const int across = p_columns ? p_h : p_w;
	if (along < 2) {
		return 0.0;
	}
	std::vector<double> pair(static_cast<size_t>(along), 0.0);
	for (int s = 0; s < across; s++) {
		for (int t = 0; t < along; t++) {
			const size_t i = p_columns ? (static_cast<size_t>(s) * p_w + t) : (static_cast<size_t>(t) * p_w + s);
			double v = p_g[i];
			if (!p_differenced) {
				const size_t j = p_columns
						? (static_cast<size_t>(s) * p_w + ((t + 1) % p_w))
						: (static_cast<size_t>((t + 1) % p_h) * p_w + s);
				v -= p_g[j];
			}
			pair[static_cast<size_t>(t)] += v * v;
		}
	}
	const double edge = pair[static_cast<size_t>(along - 1)] / static_cast<double>(across);
	double rest = 0.0;
	for (int t = 0; t < along - 1; t++) {
		rest = std::max(rest, pair[static_cast<size_t>(t)] / static_cast<double>(across));
	}
	return edge > 0.0 ? std::min(edge / std::max(rest, 1e-18), HEX_MAX_SEAM_RATIO_CAP) : 0.0;
}

HexField correlate_fields(std::vector<double> &r_p, std::vector<double> &r_q, int p_w, int p_h, bool p_differenced) {
	HexField out;
	const size_t count = static_cast<size_t>(p_w) * static_cast<size_t>(p_h);
	std::vector<double> *grids[2] = { &r_p, &r_q };
	double vars[2] = { 0.0, 0.0 };
	double total = 0.0;
	double density = 0.0;

	for (int k = 0; k < 2; k++) {
		std::vector<double> &g = *grids[k];
		double sum = 0.0;
		for (size_t i = 0; i < count; i++) {
			sum += g[i];
		}
		const double mean = sum / static_cast<double>(count);
		double v = 0.0;
		double l1 = 0.0;
		for (size_t i = 0; i < count; i++) {
			g[i] -= mean;
			v += g[i] * g[i];
			l1 += std::abs(g[i]);
		}
		vars[k] = v / static_cast<double>(count);
		total += vars[k];
		const double avg_l1 = l1 / static_cast<double>(count);
		density += avg_l1 * avg_l1;
	}
	if (!(total >= HEX_MIN_SLOPE_VARIANCE)) {
		out.flat = true;
		return out;
	}

	out.flat = false;
	out.density = std::min(density / total, 1.0);
	double seam = 0.0;
	for (int k = 0; k < 2; k++) {
		if (!(vars[k] >= HEX_MIN_SLOPE_VARIANCE * 0.01)) {
			continue;
		}
		std::vector<double> &re = *grids[k];
		if (p_differenced) {
			seam = std::max(seam, wrap_ratio(re, p_w, p_h, k == 0, true));
		} else {
			seam = std::max(seam, std::max(wrap_ratio(re, p_w, p_h, true, false), wrap_ratio(re, p_w, p_h, false, false)));
		}
		std::vector<double> im(count, 0.0);
		fft_2d(re, im, p_w, p_h, false);
		for (size_t i = 0; i < count; i++) {
			re[i] = re[i] * re[i] + im[i] * im[i];
			im[i] = 0.0;
		}
		fft_2d(re, im, p_w, p_h, true);
		const double r0 = re[0];
		if (r0 > 0.0) {
			for (size_t i = 0; i < count; i++) {
				re[i] /= r0;
			}
		}
		HexChannel ch;
		ch.r = re;
		ch.width = p_w;
		ch.height = p_h;
		out.channels.push_back(std::move(ch));
	}
	out.seam = seam;
	return out;
}

HexField build_normal_field(const std::vector<uint8_t> &p_px, int p_w, int p_h, const HexOptions &p_o) {
	const int factor = compute_pow2_downsample_factor(p_w, p_h, p_o.max_side);
	const int sw = p_w / factor;
	const int sh = p_h / factor;
	std::vector<double> p(static_cast<size_t>(sw) * sh, 0.0);
	std::vector<double> q(static_cast<size_t>(sw) * sh, 0.0);
	for (int r = 0; r < p_h; r++) {
		const int row = (r / factor) * sw;
		for (int c = 0; c < p_w; c++) {
			const size_t off = (static_cast<size_t>(r) * p_w + c) * 4u;
			const double nx = 2.0 * (p_px[off + 0] / 255.0) - 1.0;
			const double ny = 2.0 * (p_px[off + 1] / 255.0) - 1.0;
			const double nz = std::sqrt(std::max(0.0, 1.0 - nx * nx - ny * ny));
			if (nz <= HEX_MIN_NZ) {
				continue;
			}
			const size_t i = static_cast<size_t>(row + (c / factor));
			p[i] -= nx / nz;
			q[i] += ny / nz;
		}
	}
	const double inv = 1.0 / (static_cast<double>(factor) * static_cast<double>(factor));
	for (size_t i = 0; i < p.size(); i++) {
		p[i] *= inv;
		q[i] *= inv;
	}
	HexField field = correlate_fields(p, q, sw, sh, false);
	if (!field.flat && p_o.slab_grids) {
		field.grid = measure_hex_joints(p_px, p_w, p_h, p_o);
	}
	return field;
}

HexField build_albedo_field(const std::vector<uint8_t> &p_px, int p_w, int p_h, int p_max_side) {
	const int factor = compute_pow2_downsample_factor(p_w, p_h, p_max_side);
	const int sw = p_w / factor;
	const int sh = p_h / factor;
	std::vector<double> lum(static_cast<size_t>(sw) * sh, 0.0);
	for (int r = 0; r < p_h; r++) {
		const int row = (r / factor) * sw;
		for (int c = 0; c < p_w; c++) {
			const size_t off = (static_cast<size_t>(r) * p_w + c) * 4u;
			lum[static_cast<size_t>(row + (c / factor))] += (0.2126 * p_px[off + 0] + 0.7152 * p_px[off + 1] + 0.0722 * p_px[off + 2]) / 255.0;
		}
	}
	const double inv = 1.0 / (static_cast<double>(factor) * static_cast<double>(factor));
	std::vector<double> p(static_cast<size_t>(sw) * sh, 0.0);
	std::vector<double> q(static_cast<size_t>(sw) * sh, 0.0);
	for (int r = 0; r < sh; r++) {
		for (int c = 0; c < sw; c++) {
			const double l = lum[static_cast<size_t>(r) * sw + c];
			p[static_cast<size_t>(r) * sw + c] = (lum[static_cast<size_t>(r) * sw + ((c + 1) % sw)] - l) * inv;
			q[static_cast<size_t>(r) * sw + c] = (lum[static_cast<size_t>((r + 1) % sh) * sw + c] - l) * inv;
		}
	}
	return correlate_fields(p, q, sw, sh, true);
}

double min_channel_corr(const std::vector<const HexChannel *> &p_channels, double p_u, double p_v) {
	double corr = std::numeric_limits<double>::max();
	for (const HexChannel *ch : p_channels) {
		corr = std::min(corr, ch->at(p_u, p_v));
	}
	return corr;
}

double evaluate_lattice_candidate(const std::vector<const HexChannel *> &p_channels, int p_a, int p_b, int p_d, double p_min_corr) {
	const int n = p_a * p_d;
	double mn = std::numeric_limits<double>::max();
	for (int i = 0; i < p_a; i++) {
		for (int j = 0; j < p_d; j++) {
			if (i == 0 && j == 0) {
				continue;
			}
			const double u = static_cast<double>(i) / static_cast<double>(p_a);
			const double v = static_cast<double>(j * p_a - i * p_b) / static_cast<double>(n);
			mn = std::min(mn, min_channel_corr(p_channels, u, v));
			if (mn < p_min_corr) {
				return mn;
			}
		}
	}
	return mn;
}

void collect_structured_channels(
		const HexField &p_normal,
		const HexField *p_albedo,
		const HexOptions &p_o,
		std::vector<const HexChannel *> &r_structured,
		HexLatticeResult &r_out) {
	double far_val = -std::numeric_limits<double>::max();
	double seam = 0.0;
	double density = 1.0;
	bool height_exact = !p_normal.channels.empty();
	const HexField *fields[2] = { &p_normal, p_albedo };
	for (int f = 0; f < 2; f++) {
		if (fields[f] == nullptr || fields[f]->flat) {
			continue;
		}
		seam = std::max(seam, fields[f]->seam);
		density = std::min(density, fields[f]->density);
		for (const HexChannel &ch : fields[f]->channels) {
			const double fv = ch.far_max(p_o.far_radius_tiles);
			far_val = std::max(far_val, fv);
			if (fv >= p_o.max_stochastic_corr) {
				r_structured.push_back(&ch);
			} else if (f == 0) {
				height_exact = false;
			}
		}
	}
	r_out.far_corr = far_val;
	r_out.seam = seam;
	r_out.density = density;
	r_out.height_exact = height_exact;
}

void search_best_lattice(const std::vector<const HexChannel *> &p_structured, const HexOptions &p_o, HexLatticeResult &r_out) {
	int min_w = p_structured[0]->width;
	int min_h = p_structured[0]->height;
	for (const HexChannel *ch : p_structured) {
		min_w = std::min(min_w, ch->width);
		min_h = std::min(min_h, ch->height);
	}
	const int half_w = min_w / 2;
	const int half_h = min_h / 2;
	if (half_w < 1 || half_h < 1) {
		return;
	}
	const int64_t dim_cap = static_cast<int64_t>(half_w) * static_cast<int64_t>(half_h);
	const int max_n = static_cast<int>(std::min<int64_t>(p_o.max_offsets, dim_cap));
	int best_a = 0, best_b = 0, best_d = 0;
	double best_c = -std::numeric_limits<double>::max();
	for (int n = 2; n <= max_n; n++) {
		for (int a = 1; a <= n; a++) {
			const int d = ((n % a) == 0) ? (n / a) : 0;
			if (d == 0 || a > half_w || d > half_h) {
				continue;
			}
			for (int b = 0; b < a; b++) {
				const double mn = evaluate_lattice_candidate(p_structured, a, b, d, p_o.min_lattice_corr);
				if (mn >= p_o.min_lattice_corr && (a * d > best_a * best_d || (a * d == best_a * best_d && mn > best_c))) {
					best_a = a;
					best_b = b;
					best_d = d;
					best_c = mn;
				}
			}
		}
	}
	r_out.a = best_a;
	r_out.b = best_b;
	r_out.d = best_d;
	r_out.min_corr = best_a > 0 ? best_c : 0.0;
	r_out.height_exact = best_a > 0 && r_out.height_exact;
}

HexLatticeResult detect_lattice(const HexField &p_normal, const HexField *p_albedo, const HexOptions &p_o) {
	HexLatticeResult out;
	out.ok = true;
	if (p_normal.flat) {
		out.flat = true;
		return out;
	}
	out.flat = false;
	out.grid = p_normal.grid;

	std::vector<const HexChannel *> structured;
	collect_structured_channels(p_normal, p_albedo, p_o, structured, out);
	if (structured.empty()) {
		out.height_exact = false;
		return out;
	}
	search_best_lattice(structured, p_o, out);
	return out;
}

struct HexJob {
	PackedByteArray normal_dds_bytes;
	PackedByteArray albedo_dds_bytes;
	PackedByteArray normal_rgba8;
	int normal_w = 0;
	int normal_h = 0;
	PackedByteArray albedo_rgba8;
	int albedo_w = 0;
	int albedo_h = 0;
	HexOptions options;
	HexLatticeResult result;
};

bool load_rgba8_input(const PackedByteArray &p_buf, int p_w, int p_h, std::vector<uint8_t> &r_out) {
	if (p_w < 1 || p_h < 1 || p_w > 16384 || p_h > 16384 || !is_pow2_pos(p_w) || !is_pow2_pos(p_h)) {
		return false;
	}
	const uint64_t needed = static_cast<uint64_t>(p_w) * static_cast<uint64_t>(p_h) * 4ULL;
	if (static_cast<uint64_t>(p_buf.size()) < needed) {
		return false;
	}
	r_out.assign(p_buf.ptr(), p_buf.ptr() + static_cast<size_t>(needed));
	return true;
}

void run_hex_job(HexJob &r_job) {
	std::vector<uint8_t> norm_px;
	int nw = 0, nh = 0;
	if (!r_job.normal_rgba8.is_empty()) {
		nw = r_job.normal_w;
		nh = r_job.normal_h;
		if (!load_rgba8_input(r_job.normal_rgba8, nw, nh, norm_px)) {
			return;
		}
	} else if (!r_job.normal_dds_bytes.is_empty()) {
		if (!load_dds_mip_rgba8_from_bytes(r_job.normal_dds_bytes.ptr(), static_cast<size_t>(r_job.normal_dds_bytes.size()), 0, nw, nh, norm_px) || !is_pow2_pos(nw) || !is_pow2_pos(nh)) {
			return;
		}
	} else {
		return;
	}

	const HexField normal_field = build_normal_field(norm_px, nw, nh, r_job.options);
	HexField albedo_field;
	const HexField *albedo_ptr = nullptr;
	std::vector<uint8_t> alb_px;
	int aw = 0, ah = 0;
	if (!r_job.albedo_rgba8.is_empty()) {
		aw = r_job.albedo_w;
		ah = r_job.albedo_h;
		if (!load_rgba8_input(r_job.albedo_rgba8, aw, ah, alb_px)) {
			return;
		}
	} else if (!r_job.albedo_dds_bytes.is_empty()) {
		if (!load_dds_mip_rgba8_from_bytes(r_job.albedo_dds_bytes.ptr(), static_cast<size_t>(r_job.albedo_dds_bytes.size()), r_job.options.max_side, aw, ah, alb_px) || !is_pow2_pos(aw) || !is_pow2_pos(ah)) {
			return;
		}
	}
	if (!alb_px.empty()) {
		albedo_field = build_albedo_field(alb_px, aw, ah, r_job.options.max_side);
		albedo_ptr = &albedo_field;
	}

	r_job.result = detect_lattice(normal_field, albedo_ptr, r_job.options);
}

struct HexBatchCtx {
	HexJob *jobs = nullptr;
};

void hex_job_cb(void *p_ud, uint32_t p_idx) {
	run_hex_job(static_cast<HexBatchCtx *>(p_ud)->jobs[p_idx]);
}

HexJob parse_hex_job_spec(const Dictionary &p_s) {
	HexJob j;
	j.normal_dds_bytes = PackedByteArray(p_s.get("normal_dds_bytes", PackedByteArray()));
	j.albedo_dds_bytes = PackedByteArray(p_s.get("albedo_dds_bytes", PackedByteArray()));
	j.normal_rgba8 = PackedByteArray(p_s.get("normal_rgba8", PackedByteArray()));
	j.normal_w = int(p_s.get("normal_width", 0));
	j.normal_h = int(p_s.get("normal_height", 0));
	j.albedo_rgba8 = PackedByteArray(p_s.get("albedo_rgba8", PackedByteArray()));
	j.albedo_w = int(p_s.get("albedo_width", 0));
	j.albedo_h = int(p_s.get("albedo_height", 0));
	j.options.max_side = std::max(16, int(p_s.get("max_side", 256)));
	j.options.min_lattice_corr = double(p_s.get("min_lattice_correlation", 0.5));
	j.options.max_stochastic_corr = double(p_s.get("max_stochastic_correlation", 0.2));
	j.options.far_radius_tiles = double(p_s.get("far_radius_tiles", 0.125));
	j.options.max_offsets = std::max(2, int(p_s.get("max_offsets", 64)));
	j.options.slab_grids = bool(p_s.get("slab_grids", true));
	j.options.joint_segments = std::max(1, int(p_s.get("joint_segments", 16)));
	j.options.joint_sigma = double(p_s.get("joint_sigma", 3.0));
	j.options.joint_peak_fraction = double(p_s.get("joint_peak_fraction", 0.5));
	j.options.joint_grid_coverage = double(p_s.get("joint_grid_coverage", 0.6));
	j.options.joint_bond_coverage = double(p_s.get("joint_bond_coverage", 0.35));
	j.options.joint_line_coverage = double(p_s.get("joint_line_coverage", 0.75));
	j.options.joint_max_count = std::max(2, int(p_s.get("joint_max_count", 32)));
	j.options.joint_min_side = std::max(16, int(p_s.get("joint_min_side", 128)));
	j.options.joint_bond_contrast = double(p_s.get("joint_bond_contrast", 1.25));
	return j;
}

Dictionary build_hex_result_dict(const HexLatticeResult &p_r) {
	Dictionary d;
	d["ok"] = p_r.ok;
	d["a"] = p_r.a;
	d["b"] = p_r.b;
	d["d"] = p_r.d;
	d["min_correlation"] = p_r.min_corr;
	d["far_correlation"] = p_r.far_corr;
	d["flat"] = p_r.flat;
	d["height_exact"] = p_r.height_exact;
	d["seam"] = p_r.seam;
	d["density"] = p_r.density;
	d["grid_kind"] = p_r.grid.kind;
	d["grid_u"] = p_r.grid.u;
	d["grid_v"] = p_r.grid.v;
	d["grid_phase_u"] = p_r.grid.phase_u;
	d["grid_phase_v"] = p_r.grid.phase_v;
	d["grid_score"] = p_r.grid.score;
	d["grid_bond"] = p_r.grid.bond;
	d["grid_cell_phase_u"] = p_r.grid.cell_phase_u;
	d["grid_cell_phase_v"] = p_r.grid.cell_phase_v;
	return d;
}

uint64_t estimate_hex_job_bytes(const HexJob &p_job) {
	uint64_t bytes = 0;
	if (!p_job.normal_rgba8.is_empty() && p_job.normal_w > 0 && p_job.normal_h > 0) {
		bytes += static_cast<uint64_t>(p_job.normal_w) * static_cast<uint64_t>(p_job.normal_h) * 4ULL;
	} else if (!p_job.normal_dds_bytes.is_empty()) {
		// Conservative 4K RGBA8 estimate for a DDS of unknown dimensions.
		bytes += 64ULL * 1024ULL * 1024ULL;
	}
	if (!p_job.albedo_rgba8.is_empty() && p_job.albedo_w > 0 && p_job.albedo_h > 0) {
		bytes += static_cast<uint64_t>(p_job.albedo_w) * static_cast<uint64_t>(p_job.albedo_h) * 4ULL;
	} else if (!p_job.albedo_dds_bytes.is_empty()) {
		const uint64_t side = static_cast<uint64_t>(std::max(16, p_job.options.max_side));
		bytes += side * side * 4ULL;
	}
	return std::max<uint64_t>(bytes, 1024ULL * 1024ULL);
}

int compute_hex_wave_size(const std::vector<HexJob> &p_jobs, int p_base) {
	constexpr int HEX_MAX_WAVE_JOBS = 8;
	constexpr uint64_t HEX_WAVE_MEMORY_BUDGET = 256ULL * 1024ULL * 1024ULL;
	const int count = static_cast<int>(p_jobs.size());
	uint64_t wave_bytes = 0;
	int wave = 0;
	while (p_base + wave < count && wave < HEX_MAX_WAVE_JOBS) {
		const uint64_t job_bytes = estimate_hex_job_bytes(p_jobs[static_cast<size_t>(p_base + wave)]);
		if (wave > 0 && wave_bytes + job_bytes > HEX_WAVE_MEMORY_BUDGET) {
			break;
		}
		wave_bytes += job_bytes;
		wave++;
	}
	return std::max(1, wave);
}

} // namespace

Array execute_hex_lattice_batch(const Array &p_specs) {
	const int count = p_specs.size();
	Array out;
	if (count == 0) {
		return out;
	}

	std::vector<HexJob> jobs(static_cast<size_t>(count));
	for (int i = 0; i < count; i++) {
		jobs[static_cast<size_t>(i)] = parse_hex_job_spec(p_specs[i]);
	}

	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool use_pool = count > 1 && wtp != nullptr && wtp->get_thread_count() > 1 &&
			wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
	if (use_pool) {
		for (int base = 0; base < count;) {
			const int wave = compute_hex_wave_size(jobs, base);
			HexBatchCtx ctx{ jobs.data() + base };
			WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&hex_job_cb, &ctx, wave, -1, true, "GardenHexTiling");
			wtp->wait_for_group_task_completion(gid);
			base += wave;
		}
	} else {
		for (int i = 0; i < count; i++) {
			run_hex_job(jobs[static_cast<size_t>(i)]);
		}
	}

	out.resize(count);
	for (int i = 0; i < count; i++) {
		out[i] = build_hex_result_dict(jobs[static_cast<size_t>(i)].result);
	}
	return out;
}

} // namespace GardenBaker
