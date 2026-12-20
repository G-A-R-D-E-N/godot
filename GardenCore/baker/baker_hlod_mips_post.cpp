/**************************************************************************/
/*  baker_hlod_mips_post.cpp                                              */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/**************************************************************************/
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

#include "baker_hlod_mips_internal.h"

#include "core/variant/dictionary.h"

#include <cstring>
#include <limits>

namespace GardenBaker {
namespace hlod_mips_detail {
namespace {

constexpr int kMinRegionTexels = 4;
constexpr int kSearchSteps = 16;
constexpr float kMaxCoverageScale = 4.0f;

struct RegionBuf {
	std::vector<float> alpha;
	std::vector<float> offset;
	std::vector<float> weight;
};

struct ApplyScaleCtx {
	float *data = nullptr;
	int w = 0;
	int h = 0;
	const std::vector<float> *scales = nullptr;
	int g = 1;
};

struct SnapCtx {
	float *data = nullptr;
	int w = 0;
	int h = 0;
	int cut = 0;
	float thr255 = 0.0f;
};

struct SatCtx {
	const float *normals = nullptr;
	int nw = 0;
	int nh = 0;
	double *sat = nullptr;
	int64_t stride = 0;
};

struct SpecAaCtx {
	float *data = nullptr;
	int lw = 0;
	int lh = 0;
	const double *sat = nullptr;
	int nw = 0;
	int nh = 0;
	int64_t stride = 0;
	const MipOpts *opts = nullptr;
};

inline float bc3_alpha(int p_val, int p_lo, int p_hi) {
	if (p_hi == p_lo) {
		return float(p_val);
	}
	const int bin = (p_val - p_lo) * ((8 << 13) / (1 + p_hi - p_lo)) >> 13;
	return float(bin * p_hi + (7 - bin) * p_lo) / 7.0f;
}

Tap node_tap(int p_texel, int p_size, int p_grid) {
	const float u = std::clamp((float(p_texel) + 0.5f) * float(p_grid) / float(p_size) - 0.5f, 0.0f, float(p_grid - 1));
	const int i0 = int(u);
	return { i0, std::min(i0 + 1, p_grid - 1), u - float(i0) };
}

std::vector<float> aggregate_targets(const CoverageTargets &p_targets, int p_g) {
	const int f = p_targets.grid / p_g;
	std::vector<float> want(size_t(p_g * p_g), 0.0f);
	const float inv = 1.0f / float(f * f);
	for (int y = 0; y < p_targets.grid; y++) {
		for (int x = 0; x < p_targets.grid; x++) {
			want[(y / f) * p_g + (x / f)] += p_targets.coverage[y * p_targets.grid + x] * inv;
		}
	}
	return want;
}

int count_hits(const RegionBuf &p_buf, float p_scale, int p_cut) {
	int hit = 0;
	for (size_t i = 0; i < p_buf.alpha.size(); i++) {
		if (alpha_byte(p_buf.alpha[i] * (p_buf.offset[i] + p_buf.weight[i] * p_scale)) >= p_cut) {
			hit++;
		}
	}
	return hit;
}

float search_scale(const RegionBuf &p_buf, float p_wanted, float p_current, int p_cut) {
	float best = p_current;
	float best_err = std::fabs(float(count_hits(p_buf, p_current, p_cut)) - p_wanted);
	if (best_err <= 0.5f) {
		return p_current;
	}
	float lo = 0.0f, hi = kMaxCoverageScale;
	for (int step = 0; step < kSearchSteps; step++) {
		const float mid = 0.5f * (lo + hi);
		const int cnt = count_hits(p_buf, mid, p_cut);
		const float err = std::fabs(float(cnt) - p_wanted);
		if (err < best_err) {
			best_err = err;
			best = mid;
		}
		if (float(cnt) < p_wanted) {
			lo = mid;
		} else {
			hi = mid;
		}
	}
	return best;
}

void split_node(int p_b, int p_node, float p_w, const std::vector<float> &p_scales, float &r_off, float &r_wt) {
	if (p_node == p_b) {
		r_wt += p_w;
	} else {
		r_off += p_w * p_scales[p_node];
	}
}

void fill_region(const FloatImg &p_lv, int p_g, int p_b, bool p_blend, const std::vector<float> &p_scales, RegionBuf &r_buf) {
	const int bx = p_b % p_g, by = p_b / p_g;
	const int y0 = int(int64_t(by) * p_lv.h / p_g), y1 = int(int64_t(by + 1) * p_lv.h / p_g);
	const int x0 = int(int64_t(bx) * p_lv.w / p_g), x1 = int(int64_t(bx + 1) * p_lv.w / p_g);
	const size_t n = size_t(std::max(0, y1 - y0) * std::max(0, x1 - x0));
	r_buf.alpha.resize(n);
	r_buf.offset.resize(n);
	r_buf.weight.resize(n);
	const float *px = p_lv.data.ptr();
	size_t i = 0;
	for (int y = y0; y < y1; y++) {
		const Tap ty = node_tap(y, p_lv.h, p_g);
		for (int x = x0; x < x1; x++, i++) {
			r_buf.alpha[i] = px[(int64_t(y) * p_lv.w + x) * 4 + 3];
			r_buf.offset[i] = 0.0f;
			r_buf.weight[i] = p_blend ? 0.0f : 1.0f;
			if (!p_blend) {
				continue;
			}
			const Tap tx = node_tap(x, p_lv.w, p_g);
			split_node(p_b, ty.i0 * p_g + tx.i0, (1.0f - tx.t) * (1.0f - ty.t), p_scales, r_buf.offset[i], r_buf.weight[i]);
			split_node(p_b, ty.i0 * p_g + tx.i1, tx.t * (1.0f - ty.t), p_scales, r_buf.offset[i], r_buf.weight[i]);
			split_node(p_b, ty.i1 * p_g + tx.i0, (1.0f - tx.t) * ty.t, p_scales, r_buf.offset[i], r_buf.weight[i]);
			split_node(p_b, ty.i1 * p_g + tx.i1, tx.t * ty.t, p_scales, r_buf.offset[i], r_buf.weight[i]);
		}
	}
}

void apply_scale_row_worker(void *p_ctx, int p_y) {
	const auto *c = static_cast<const ApplyScaleCtx *>(p_ctx);
	const Tap ty = node_tap(p_y, c->h, c->g);
	const auto &sc = *c->scales;
	float *row = c->data + int64_t(p_y) * c->w * 4;
	for (int x = 0; x < c->w; x++) {
		const Tap tx = node_tap(x, c->w, c->g);
		const float s = (1.0f - tx.t) * (1.0f - ty.t) * sc[ty.i0 * c->g + tx.i0] +
				tx.t * (1.0f - ty.t) * sc[ty.i0 * c->g + tx.i1] +
				(1.0f - tx.t) * ty.t * sc[ty.i1 * c->g + tx.i0] +
				tx.t * ty.t * sc[ty.i1 * c->g + tx.i1];
		row[x * 4 + 3] = clamp01(row[x * 4 + 3] * s);
	}
}

int snap_alpha(int p_val, int p_lo, int p_hi, int p_cut, float p_thr255) {
	if (p_hi - p_lo < 7) {
		return p_val;
	}
	const bool pass = p_val >= p_cut;
	int best = pass ? p_hi : p_lo;
	float best_err = std::numeric_limits<float>::max();
	for (int b = 0; b < 8; b++) {
		const int lvl = int(std::nearbyint(float(b * p_hi + (7 - b) * p_lo) / 7.0f));
		const float dec = bc3_alpha(lvl, p_lo, p_hi);
		if ((lvl >= p_cut) != pass || (dec >= p_thr255) != pass) {
			continue;
		}
		const float err = std::fabs(dec - float(p_val));
		if (err < best_err) {
			best_err = err;
			best = lvl;
		}
	}
	return best;
}

void snap_block_row_worker(void *p_ctx, int p_br) {
	const auto *c = static_cast<const SnapCtx *>(p_ctx);
	const int by = p_br * 4, ye = std::min(by + 4, c->h);
	int q[16];
	for (int bx = 0; bx < c->w; bx += 4) {
		const int xe = std::min(bx + 4, c->w);
		int n = 0, lo = 255, hi = 0;
		for (int y = by; y < ye; y++) {
			for (int x = bx; x < xe; x++) {
				q[n] = alpha_byte(c->data[(int64_t(y) * c->w + x) * 4 + 3]);
				lo = std::min(lo, q[n]);
				hi = std::max(hi, q[n++]);
			}
		}
		n = 0;
		for (int y = by; y < ye; y++) {
			for (int x = bx; x < xe; x++) {
				c->data[(int64_t(y) * c->w + x) * 4 + 3] = float(snap_alpha(q[n++], lo, hi, c->cut, c->thr255)) / 255.0f;
			}
		}
	}
}

void sat_horiz_worker(void *p_ctx, int p_y) {
	const auto *c = static_cast<const SatCtx *>(p_ctx);
	double *row = c->sat + int64_t(p_y + 1) * c->stride;
	const float *n = c->normals + int64_t(p_y) * c->nw * 4;
	row[0] = row[1] = row[2] = 0.0;
	for (int x = 0; x < c->nw; x++) {
		const int64_t dst = int64_t(x + 1) * 3;
		row[dst + 0] = row[dst - 3] + double(n[x * 4 + 0]);
		row[dst + 1] = row[dst - 2] + double(n[x * 4 + 1]);
		row[dst + 2] = row[dst - 1] + double(n[x * 4 + 2]);
	}
}

void sat_vert_worker(void *p_ctx, int p_x) {
	const auto *c = static_cast<const SatCtx *>(p_ctx);
	const int64_t col = int64_t(p_x + 1) * 3;
	for (int y = 0; y < c->nh; y++) {
		const int64_t cur = int64_t(y + 1) * c->stride + col;
		const int64_t prev = cur - c->stride;
		c->sat[cur + 0] += c->sat[prev + 0];
		c->sat[cur + 1] += c->sat[prev + 1];
		c->sat[cur + 2] += c->sat[prev + 2];
	}
}

float sample_normal_var(const SpecAaCtx *p_c, int p_x, int p_y) {
	const int y0 = std::min(p_y * p_c->nh / p_c->lh, p_c->nh - 1);
	const int y1 = std::clamp((p_y + 1) * p_c->nh / p_c->lh, y0 + 1, p_c->nh);
	const int x0 = std::min(p_x * p_c->nw / p_c->lw, p_c->nw - 1);
	const int x1 = std::clamp((p_x + 1) * p_c->nw / p_c->lw, x0 + 1, p_c->nw);
	const double count = double(x1 - x0) * double(y1 - y0);
	double len2 = 0.0;
	for (int k = 0; k < 3; k++) {
		const double s = p_c->sat[int64_t(y1) * p_c->stride + x1 * 3 + k] - p_c->sat[int64_t(y0) * p_c->stride + x1 * 3 + k] -
				p_c->sat[int64_t(y1) * p_c->stride + x0 * 3 + k] + p_c->sat[int64_t(y0) * p_c->stride + x0 * 3 + k];
		const double m = s / count;
		len2 += m * m;
	}
	const float r = clamp01(float(std::sqrt(len2)));
	return r >= 0.9999f ? 0.0f : 0.25f * (1.0f - r * r) / std::max(3.0f * r - r * r * r, 1e-6f);
}

void spec_aa_row_worker(void *p_ctx, int p_y) {
	const auto *c = static_cast<const SpecAaCtx *>(p_ctx);
	const int ch = c->opts->smoothness_channel;
	float *row = c->data + int64_t(p_y) * c->lw * 4;
	for (int x = 0; x < c->lw; x++) {
		const float add = std::min(c->opts->spec_aa_scale * sample_normal_var(c, x, p_y), c->opts->spec_aa_cap);
		float &val = row[x * 4 + ch];
		if (c->opts->spec_aa_roughness) {
			val = std::min(1.0f, std::sqrt(val * val + add));
		} else {
			const float r0 = clamp01(1.0f - c->opts->smoothness_scale * val);
			const float r1 = std::min(1.0f, std::sqrt(r0 * r0 + add));
			val = clamp01(std::min(val, (1.0f - r1) / c->opts->smoothness_scale));
		}
	}
}

} // namespace

CoverageTargets compute_coverage_targets(const FloatImg &p_ref, float p_threshold, int p_regions) {
	const int g = std::min(p_regions, floor_pow2(std::min(p_ref.w, p_ref.h)));
	const int cut = alpha_cut(p_threshold);
	std::vector<int64_t> hits(size_t(g * g), 0);
	std::vector<int64_t> texels(size_t(g * g), 0);
	const float *px = p_ref.data.ptr();
	for (int y = 0; y < p_ref.h; y++) {
		const int row = int(int64_t(y) * g / p_ref.h) * g;
		for (int x = 0; x < p_ref.w; x++) {
			const int r = row + int(int64_t(x) * g / p_ref.w);
			texels[r]++;
			if (alpha_byte(px[(int64_t(y) * p_ref.w + x) * 4 + 3]) >= cut) {
				hits[r]++;
			}
		}
	}
	CoverageTargets out{ p_threshold, g, std::vector<float>(size_t(g * g), 0.0f) };
	for (int r = 0; r < g * g; r++) {
		out.coverage[r] = texels[r] > 0 ? float(hits[r]) / float(texels[r]) : 0.0f;
	}
	return out;
}

bool preserve_and_snap(std::vector<FloatImg> &r_chain, const CoverageTargets &p_targets, JobState &r_state) {
	const int cut = alpha_cut(p_targets.threshold);
	const float thr255 = p_targets.threshold * 255.0f - 1e-3f;
	RegionBuf buf;
	for (FloatImg &lv : r_chain) {
		const int g = std::min(p_targets.grid, floor_pow2(std::min(lv.w, lv.h) / kMinRegionTexels));
		const std::vector<float> want = aggregate_targets(p_targets, g);
		std::vector<float> scales(size_t(g * g), 1.0f);
		for (int pass = 0; pass <= r_state.opts.alpha_sweeps; pass++) {
			for (int b = 0; b < g * g; b++) {
				fill_region(lv, g, b, pass > 0, scales, buf);
				scales[b] = search_scale(buf, want[b] * float(buf.alpha.size()), scales[b], cut);
			}
			if (g == 1) {
				break;
			}
		}
		if (std::any_of(scales.begin(), scales.end(), [](float p_s) { return p_s != 1.0f; })) {
			ApplyScaleCtx actx{ lv.data.ptrw(), lv.w, lv.h, &scales, g };
			dispatch_rows(lv.h, r_state, &apply_scale_row_worker, &actx);
		}
		if (r_state.opts.snap_to_blocks) {
			SnapCtx sctx{ lv.data.ptrw(), lv.w, lv.h, cut, thr255 };
			dispatch_rows((lv.h + 3) / 4, r_state, &snap_block_row_worker, &sctx);
		}
	}
	return true;
}

FloatImg prepare_normal_vectors(JobState &r_state) {
	FloatImg vec = r_state.opts.normals_are_vectors ? r_state.normals : map_image(r_state.normals, false, true, true, r_state);
	const int limit = r_state.opts.target_size > 0 ? r_state.opts.source_limit_factor * r_state.opts.target_size : 0;
	while (limit > 0 && std::max(vec.w, vec.h) > limit) {
		vec = halve_image(vec, false, r_state);
	}
	return vec;
}

bool apply_specular_aa(std::vector<FloatImg> &r_chain, JobState &r_state) {
	if (r_state.normals.w <= 0 || r_state.normals.h <= 0) {
		return true;
	}
	if (!r_state.opts.spec_aa_roughness && r_state.opts.smoothness_scale <= 0.0f) {
		return true;
	}
	const FloatImg vec = prepare_normal_vectors(r_state);
	if (vec.w <= 0 || vec.h <= 0) {
		return false;
	}
	const int64_t stride = int64_t(vec.w + 1) * 3;
	Vector<double> sat;
	if (sat.resize(int64_t(vec.h + 1) * stride) != OK) {
		return false;
	}
	std::fill_n(sat.ptrw(), size_t(stride), 0.0);
	SatCtx sctx{ vec.data.ptr(), vec.w, vec.h, sat.ptrw(), stride };
	dispatch_rows(vec.h, r_state, &sat_horiz_worker, &sctx);
	dispatch_rows(vec.w, r_state, &sat_vert_worker, &sctx);
	for (FloatImg &lv : r_chain) {
		SpecAaCtx actx{ lv.data.ptrw(), lv.w, lv.h, sat.ptr(), vec.w, vec.h, stride, &r_state.opts };
		dispatch_rows(lv.h, r_state, &spec_aa_row_worker, &actx);
	}
	return true;
}

static void unpack_to_rgba(const float *p_src, int p_ch, int64_t p_texels, float *r_dst) {
	for (int64_t i = 0; i < p_texels; i++) {
		const float *s = p_src + i * p_ch;
		float *d = r_dst + i * 4;
		d[0] = s[0];
		d[1] = s[1];
		d[2] = p_ch >= 3 ? s[2] : 0.0f;
		d[3] = p_ch >= 4 ? s[3] : 1.0f;
	}
}

static bool parse_alpha_threshold(const Dictionary &p_spec, MipOpts &r_o, const char *&r_err) {
	if (!p_spec.has("alpha_coverage_threshold")) {
		return true;
	}
	const float t = float(p_spec.get("alpha_coverage_threshold", -1.0f));
	if (!std::isfinite(t)) {
		r_err = "alpha_coverage_threshold must be finite";
		return false;
	}
	r_o.has_alpha_cov = t >= 0.0f && t <= 1.0f && !r_o.is_normal;
	r_o.alpha_threshold = t;
	return true;
}

static bool validate_shape_opts(const MipOpts &p_o, const char *&r_err) {
	if (p_o.in_channels < 2 || p_o.in_channels > 4) {
		r_err = "in_channels must be 2, 3, or 4";
		return false;
	}
	if (p_o.out_channels < 2 || p_o.out_channels > 4) {
		r_err = "out_channels must be 2, 3, or 4";
		return false;
	}
	if (p_o.target_size != 0 && (p_o.target_size > kMaxDim || !is_pow2(p_o.target_size) ||
			int64_t(p_o.target_size) * int64_t(p_o.target_size) * 4 > kMaxFloats)) {
		r_err = "target_size must be 0 or a power of two in [1, 8192]";
		return false;
	}
	return true;
}

static bool validate_extra_opts(const MipOpts &p_o, const char *&r_err) {
	if (p_o.source_limit_factor < 1 || p_o.source_limit_factor > 16 || !is_pow2(p_o.alpha_regions) || p_o.alpha_sweeps < 0) {
		r_err = "invalid limit factor or alpha coverage parameters";
		return false;
	}
	if (p_o.smoothness_channel < 0 || p_o.smoothness_channel > 3 || !std::isfinite(p_o.smoothness_scale) ||
			!std::isfinite(p_o.spec_aa_scale) || !std::isfinite(p_o.spec_aa_cap)) {
		r_err = "invalid specular AA parameters";
		return false;
	}
	return true;
}

bool parse_opts(const Dictionary &p_spec, MipOpts &r_o, const char *&r_err) {
	r_o.in_channels = int(p_spec.get("in_channels", 4));
	r_o.out_channels = int(p_spec.get("out_channels", r_o.in_channels));
	r_o.target_size = int(p_spec.get("target_size", 0));
	r_o.source_limit_factor = int(p_spec.get("source_limit_factor", 2));
	r_o.rgb_is_srgb = bool(p_spec.get("rgb_is_srgb", false));
	r_o.is_normal = bool(p_spec.get("is_normal", false));
	r_o.alpha_weighted = bool(p_spec.get("alpha_weighted_rgb", false));
	r_o.alpha_regions = int(p_spec.get("alpha_regions", 16));
	r_o.alpha_sweeps = int(p_spec.get("alpha_sweeps", 3));
	r_o.snap_to_blocks = bool(p_spec.get("snap_to_blocks", true));
	r_o.normals_are_vectors = bool(p_spec.get("normals_are_vectors", false));
	r_o.smoothness_channel = int(p_spec.get("smoothness_channel", 0));
	r_o.smoothness_scale = float(p_spec.get("smoothness_scale", 0.0f));
	r_o.spec_aa_roughness = bool(p_spec.get("specular_aa_roughness", false));
	r_o.spec_aa_scale = float(p_spec.get("specular_aa_scale", 40.0f));
	r_o.spec_aa_cap = float(p_spec.get("specular_aa_cap", 0.35f));
	r_o.emit_rgba8 = bool(p_spec.get("emit_rgba8", false));
	r_o.max_threads = int(p_spec.get("max_threads", 0));
	return validate_shape_opts(r_o, r_err) && validate_extra_opts(r_o, r_err) && parse_alpha_threshold(p_spec, r_o, r_err);
}

static bool parse_normals(const Dictionary &p_spec, JobState &r_state, const char *&r_err) {
	const PackedFloat32Array nrm = p_spec.get("normals", PackedFloat32Array());
	if (nrm.is_empty()) {
		return true;
	}
	const int nw = int(p_spec.get("normal_width", 0));
	const int nh = int(p_spec.get("normal_height", 0));
	const int64_t nexp = int64_t(nw) * int64_t(nh) * 4;
	if (nw <= 0 || nh <= 0 || nw > kMaxDim || nh > kMaxDim || nrm.size() != nexp || !all_finite(nrm.ptr(), nrm.size())) {
		r_err = "invalid normals buffer";
		return false;
	}
	if (!alloc_img(r_state.normals, nw, nh)) {
		r_err = "normals allocation failed";
		return false;
	}
	std::memcpy(r_state.normals.data.ptrw(), nrm.ptr(), size_t(nexp) * sizeof(float));
	return true;
}

bool parse_inputs(const Dictionary &p_spec, JobState &r_state, const char *&r_err) {
	const int w = int(p_spec.get("width", 0));
	const int h = int(p_spec.get("height", 0));
	const PackedFloat32Array px = p_spec.get("pixels", PackedFloat32Array());
	const int64_t expected = int64_t(w) * int64_t(h) * int64_t(r_state.opts.in_channels);
	if (w <= 0 || h <= 0 || w > kMaxDim || h > kMaxDim || px.is_empty() || px.size() != expected) {
		r_err = "invalid width, height, or pixels length";
		return false;
	}
	if (!all_finite(px.ptr(), px.size()) || !alloc_img(r_state.source, w, h)) {
		r_err = "non-finite pixel values or allocation failed";
		return false;
	}
	unpack_to_rgba(px.ptr(), r_state.opts.in_channels, int64_t(w) * int64_t(h), r_state.source.data.ptrw());
	return parse_normals(p_spec, r_state, r_err);
}

} // namespace hlod_mips_detail
} // namespace GardenBaker
