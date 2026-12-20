/**************************************************************************/
/*  baker_hlod_mips.cpp                                                   */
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

#include "baker_hlod_mips.h"
#include "baker_hlod_mips_internal.h"

#include "garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/array.h"
#include "core/variant/typed_array.h"

#include <cstring>

namespace GardenBaker {
namespace hlod_mips_detail {
namespace {

struct GroupCtx {
	RowFn fn = nullptr;
	void *ctx = nullptr;
};

struct MapCtx {
	const float *src = nullptr;
	float *dst = nullptr;
	int w = 0;
	bool to_linear = false;
	bool is_normal = false;
	bool decode = false;
};

struct HalveCtx {
	const float *src = nullptr;
	float *dst = nullptr;
	int sw = 0;
	int sh = 0;
	int dw = 0;
	bool weighted = false;
};

struct UpscaleCtx {
	const float *src = nullptr;
	float *dst = nullptr;
	int sw = 0;
	int sh = 0;
	int dw = 0;
	int dh = 0;
	bool weighted = false;
};

struct RenormCtx {
	float *data = nullptr;
	int w = 0;
};

int ceil_pow2(int p_v) {
	int r = 1;
	const int m = std::max(1, p_v);
	while (r < m) {
		r <<= 1;
	}
	return r;
}

void group_trampoline(void *p_userdata, uint32_t p_index) {
	const auto *g = static_cast<const GroupCtx *>(p_userdata);
	g->fn(g->ctx, int(p_index));
}

bool can_use_pool(int p_rows, int p_max_threads, WorkerThreadPool *&r_pool) {
	r_pool = WorkerThreadPool::get_singleton();
	if (p_rows < kMinParallelRows || p_max_threads == 1 || !r_pool || r_pool->get_thread_count() <= 1) {
		return false;
	}
	const bool nested = r_pool->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
			r_pool->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID;
	return !nested;
}

Tap wrap_tap(int p_dst, int p_dst_sz, int p_src_sz) {
	const float f = (float(p_dst) + 0.5f) * float(p_src_sz) / float(p_dst_sz) - 0.5f;
	int i = int(std::floor(f));
	const float t = f - float(i);
	i = (i % p_src_sz + p_src_sz) % p_src_sz;
	return { i, (i + 1) % p_src_sz, t };
}

void decode_normal_row(const float *p_s, float *r_d, int p_w) {
	for (int x = 0; x < p_w; x++) {
		const int p = x * 4;
		const float nx = p_s[p] * 2.0f - 1.0f;
		const float ny = p_s[p + 1] * 2.0f - 1.0f;
		const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
		const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
		const float inv = len > 1e-6f ? 1.0f / len : 1.0f;
		r_d[p + 0] = nx * inv;
		r_d[p + 1] = ny * inv;
		r_d[p + 2] = nz * inv;
		r_d[p + 3] = 1.0f;
	}
}

void encode_normal_row(const float *p_s, float *r_d, int p_w, bool p_renorm) {
	for (int x = 0; x < p_w; x++) {
		const int p = x * 4;
		const float nx = p_s[p], ny = p_s[p + 1], nz = p_s[p + 2];
		const float len = p_renorm ? std::sqrt(nx * nx + ny * ny + nz * nz) : 1.0f;
		const bool ok = !p_renorm || len > 1e-6f;
		r_d[p + 0] = ok ? clamp01((nx / len) * 0.5f + 0.5f) : 0.5f;
		r_d[p + 1] = ok ? clamp01((ny / len) * 0.5f + 0.5f) : 0.5f;
		r_d[p + 2] = 0.0f;
		r_d[p + 3] = 1.0f;
	}
}

void map_row_worker(void *p_ctx, int p_y) {
	const auto *c = static_cast<const MapCtx *>(p_ctx);
	const float *s = c->src + int64_t(p_y) * c->w * 4;
	float *d = c->dst + int64_t(p_y) * c->w * 4;
	if (c->is_normal) {
		c->decode ? decode_normal_row(s, d, c->w) : encode_normal_row(s, d, c->w, false);
		return;
	}
	for (int x = 0; x < c->w; x++) {
		const int p = x * 4;
		for (int k = 0; k < 3; k++) {
			d[p + k] = c->to_linear ? srgb_to_lin(s[p + k]) : lin_to_srgb(s[p + k]);
		}
		d[p + 3] = c->to_linear ? s[p + 3] : clamp01(s[p + 3]);
	}
}

void halve_texel(const float *p_s, const int64_t p_i[4], bool p_weighted, float r_out[4]) {
	const float a0 = p_s[p_i[0] + 3], a1 = p_s[p_i[1] + 3];
	const float a2 = p_s[p_i[2] + 3], a3 = p_s[p_i[3] + 3];
	const float sum = a0 + a1 + a2 + a3;
	const bool weigh = p_weighted && sum > 1e-6f;
	for (int k = 0; k < 4; k++) {
		const float v0 = p_s[p_i[0] + k], v1 = p_s[p_i[1] + k];
		const float v2 = p_s[p_i[2] + k], v3 = p_s[p_i[3] + k];
		r_out[k] = (weigh && k < 3) ? (v0 * a0 + v1 * a1 + v2 * a2 + v3 * a3) / sum : 0.25f * (v0 + v1 + v2 + v3);
	}
}

void halve_row_worker(void *p_ctx, int p_y) {
	const auto *c = static_cast<const HalveCtx *>(p_ctx);
	const int64_t y0 = std::min(p_y * 2, c->sh - 1);
	const int64_t y1 = std::min(p_y * 2 + 1, c->sh - 1);
	float *d = c->dst + int64_t(p_y) * c->dw * 4;
	for (int x = 0; x < c->dw; x++) {
		const int64_t x0 = std::min(x * 2, c->sw - 1);
		const int64_t x1 = std::min(x * 2 + 1, c->sw - 1);
		const int64_t idx[4] = { (y0 * c->sw + x0) * 4, (y0 * c->sw + x1) * 4, (y1 * c->sw + x0) * 4, (y1 * c->sw + x1) * 4 };
		halve_texel(c->src, idx, c->weighted, d + x * 4);
	}
}

void renorm_row_worker(void *p_ctx, int p_y) {
	const auto *c = static_cast<const RenormCtx *>(p_ctx);
	float *d = c->data + int64_t(p_y) * c->w * 4;
	for (int x = 0; x < c->w; x++) {
		float *p = d + x * 4;
		const float len = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
		if (len > 1e-6f) {
			p[0] /= len;
			p[1] /= len;
			p[2] /= len;
		} else {
			p[0] = 0.0f;
			p[1] = 0.0f;
			p[2] = 1.0f;
		}
	}
}

void clamp_copy_row_worker(void *p_ctx, int p_y) {
	const auto *c = static_cast<const MapCtx *>(p_ctx);
	const float *s = c->src + int64_t(p_y) * c->w * 4;
	float *d = c->dst + int64_t(p_y) * c->w * 4;
	for (int x = 0; x < c->w * 4; x++) {
		d[x] = clamp01(s[x]);
	}
}

void upscale_row_worker(void *p_ctx, int p_y) {
	const auto *c = static_cast<const UpscaleCtx *>(p_ctx);
	const Tap ty = wrap_tap(p_y, c->dh, c->sh);
	float *d = c->dst + int64_t(p_y) * c->dw * 4;
	for (int x = 0; x < c->dw; x++) {
		const Tap tx = wrap_tap(x, c->dw, c->sw);
		float w00 = (1.0f - tx.t) * (1.0f - ty.t), w10 = tx.t * (1.0f - ty.t);
		float w01 = (1.0f - tx.t) * ty.t, w11 = tx.t * ty.t;
		const int64_t p00 = (int64_t(ty.i0) * c->sw + tx.i0) * 4, p10 = (int64_t(ty.i0) * c->sw + tx.i1) * 4;
		const int64_t p01 = (int64_t(ty.i1) * c->sw + tx.i0) * 4, p11 = (int64_t(ty.i1) * c->sw + tx.i1) * 4;
		const float a = w00 * c->src[p00 + 3] + w10 * c->src[p10 + 3] + w01 * c->src[p01 + 3] + w11 * c->src[p11 + 3];
		d[x * 4 + 3] = a;
		if (c->weighted && a > 1e-6f) {
			w00 *= c->src[p00 + 3] / a;
			w10 *= c->src[p10 + 3] / a;
			w01 *= c->src[p01 + 3] / a;
			w11 *= c->src[p11 + 3] / a;
		}
		for (int k = 0; k < 3; k++) {
			d[x * 4 + k] = w00 * c->src[p00 + k] + w10 * c->src[p10 + k] + w01 * c->src[p01 + k] + w11 * c->src[p11 + k];
		}
	}
}

FloatImg upscale_image(const FloatImg &p_src, int p_w, int p_h, JobState &r_state) {
	const FloatImg lin = r_state.opts.rgb_is_srgb ? map_image(p_src, true, false, false, r_state) : p_src;
	FloatImg dst;
	if (!alloc_img(dst, p_w, p_h)) {
		return dst;
	}
	const bool weighted = r_state.opts.alpha_weighted && !r_state.opts.is_normal;
	UpscaleCtx ctx{ lin.data.ptr(), dst.data.ptrw(), lin.w, lin.h, p_w, p_h, weighted };
	dispatch_rows(p_h, r_state, &upscale_row_worker, &ctx);
	return r_state.opts.rgb_is_srgb ? map_image(dst, false, false, false, r_state) : dst;
}

FloatImg encode_normal_image(const FloatImg &p_src) {
	FloatImg enc;
	if (!alloc_img(enc, p_src.w, p_src.h)) {
		return enc;
	}
	const float *sp = p_src.data.ptr();
	float *dp = enc.data.ptrw();
	for (int y = 0; y < p_src.h; y++) {
		encode_normal_row(sp + int64_t(y) * p_src.w * 4, dp + int64_t(y) * p_src.w * 4, p_src.w, true);
	}
	return enc;
}

FloatImg reduce_image(const FloatImg &p_src, int p_limit, JobState &r_state) {
	if (p_limit <= 0 || std::max(p_src.w, p_src.h) <= p_limit) {
		return p_src;
	}
	const bool is_norm = r_state.opts.is_normal;
	const bool is_srgb = !is_norm && r_state.opts.rgb_is_srgb;
	FloatImg work = (is_norm || is_srgb) ? map_image(p_src, is_srgb, is_norm, is_norm, r_state) : p_src;
	while (std::max(work.w, work.h) > p_limit) {
		work = halve_image(work, r_state.opts.alpha_weighted && !is_norm, r_state);
	}
	if (is_norm) {
		return encode_normal_image(work);
	}
	return is_srgb ? map_image(work, false, false, false, r_state) : work;
}

void dilate_transparent(std::vector<FloatImg> &r_levels) {
	constexpr float kEmpty = 0.5f / 255.0f;
	for (int i = int(r_levels.size()) - 2; i >= 0; i--) {
		float *ld = r_levels[i].data.ptrw();
		const float *pd = r_levels[i + 1].data.ptr();
		const int lw = r_levels[i].w, lh = r_levels[i].h, pw = r_levels[i + 1].w, ph = r_levels[i + 1].h;
		for (int y = 0; y < lh; y++) {
			const int py = std::min(y >> 1, ph - 1);
			for (int x = 0; x < lw; x++) {
				const int64_t idx = (int64_t(y) * lw + x) * 4;
				if (ld[idx + 3] > kEmpty) {
					continue;
				}
				const int64_t pidx = (int64_t(py) * pw + std::min(x >> 1, pw - 1)) * 4;
				ld[idx + 0] = pd[pidx + 0];
				ld[idx + 1] = pd[pidx + 1];
				ld[idx + 2] = pd[pidx + 2];
			}
		}
	}
}

void finalize_pyramid(std::vector<FloatImg> &r_levels, JobState &r_state) {
	const bool is_norm = r_state.opts.is_normal;
	const bool is_srgb = !is_norm && r_state.opts.rgb_is_srgb;
	for (FloatImg &lv : r_levels) {
		if (is_norm || is_srgb) {
			lv = map_image(lv, false, is_norm, false, r_state);
			continue;
		}
		FloatImg cl;
		if (!alloc_img(cl, lv.w, lv.h)) {
			continue;
		}
		MapCtx c{ lv.data.ptr(), cl.data.ptrw(), lv.w, false, false, false };
		dispatch_rows(lv.h, r_state, &clamp_copy_row_worker, &c);
		lv = std::move(cl);
	}
}

std::vector<FloatImg> build_packed_pyramid(const FloatImg &p_top, JobState &r_state) {
	const bool is_norm = r_state.opts.is_normal;
	const bool is_srgb = !is_norm && r_state.opts.rgb_is_srgb;
	FloatImg work = (is_norm || is_srgb) ? map_image(p_top, is_srgb, is_norm, is_norm, r_state) : p_top;
	FloatImg mean = work;
	std::vector<FloatImg> levels{ work };
	while (work.w > 1 || work.h > 1) {
		if (is_norm) {
			mean = halve_image(mean, false, r_state);
			work = mean;
			RenormCtx rc{ work.data.ptrw(), work.w };
			dispatch_rows(work.h, r_state, &renorm_row_worker, &rc);
		} else {
			work = halve_image(work, r_state.opts.alpha_weighted, r_state);
		}
		levels.push_back(work);
	}
	if (r_state.opts.alpha_weighted && !is_norm) {
		dilate_transparent(levels);
	}
	finalize_pyramid(levels, r_state);
	return levels;
}

bool chain_has_empty(const std::vector<FloatImg> &p_chain) {
	return p_chain.empty() || std::any_of(p_chain.begin(), p_chain.end(), [](const FloatImg &p_img) {
		return p_img.w <= 0 || p_img.h <= 0;
	});
}

std::vector<FloatImg> slice_or_upscale_chain(const std::vector<FloatImg> &p_levels, int p_top, int p_size, JobState &r_state) {
	std::vector<FloatImg> chain;
	if (p_top >= p_size) {
		int skip = 0;
		for (int s = p_top; s > p_size; s >>= 1) {
			skip++;
		}
		chain.assign(p_levels.begin() + skip, p_levels.end());
		return chain;
	}
	for (int s = p_size; s > p_top; s >>= 1) {
		chain.push_back(upscale_image(p_levels[0], s, s, r_state));
	}
	chain.insert(chain.end(), p_levels.begin(), p_levels.end());
	return chain_has_empty(chain) ? std::vector<FloatImg>{} : chain;
}

std::vector<FloatImg> build_chain(JobState &r_state) {
	if (r_state.opts.target_size <= 0) {
		return build_packed_pyramid(r_state.source, r_state);
	}
	const int size = r_state.opts.target_size;
	const int limit = int(std::min<int64_t>(kMaxDim, int64_t(r_state.opts.source_limit_factor) * size));
	const FloatImg reduced = reduce_image(r_state.source, limit, r_state);
	const int top = ceil_pow2(std::max(reduced.w, reduced.h));
	if (reduced.w <= 0 || int64_t(top) * int64_t(top) * 4 > kMaxFloats) {
		return {};
	}
	const FloatImg start = (reduced.w == top && reduced.h == top) ? reduced : upscale_image(reduced, top, top, r_state);
	const std::vector<FloatImg> levels = start.w > 0 ? build_packed_pyramid(start, r_state) : std::vector<FloatImg>{};
	return chain_has_empty(levels) ? std::vector<FloatImg>{} : slice_or_upscale_chain(levels, top, size, r_state);
}

bool pack_level_floats(const FloatImg &p_lv, int p_ch, PackedFloat32Array &r_buf) {
	const int64_t texels = int64_t(p_lv.w) * int64_t(p_lv.h);
	if (r_buf.resize(texels * p_ch) != OK) {
		return false;
	}
	const float *src = p_lv.data.ptr();
	float *dst = r_buf.ptrw();
	for (int64_t t = 0; t < texels; t++) {
		for (int k = 0; k < p_ch; k++) {
			dst[t * p_ch + k] = src[t * 4 + k];
		}
	}
	return true;
}

bool pack_rgba8(const std::vector<FloatImg> &p_chain, int64_t p_total_bytes, PackedByteArray &r_out) {
	if (r_out.resize(p_total_bytes) != OK) {
		return false;
	}
	uint8_t *bdst = r_out.ptrw();
	int64_t off = 0;
	for (const FloatImg &lv : p_chain) {
		const float *src = lv.data.ptr();
		const int64_t n = lv.data.size();
		for (int64_t i = 0; i < n; i++) {
			bdst[off++] = uint8_t(alpha_byte(src[i]));
		}
	}
	return true;
}

bool pack_output(const std::vector<FloatImg> &p_chain, const JobState &p_state, Dictionary &r_out) {
	const int count = int(p_chain.size());
	PackedInt32Array widths, heights;
	if (widths.resize(count) != OK || heights.resize(count) != OK) {
		return false;
	}
	Array levels;
	int64_t total_bytes = 0;
	for (int i = 0; i < count; i++) {
		PackedFloat32Array buf;
		if (!pack_level_floats(p_chain[i], p_state.opts.out_channels, buf)) {
			return false;
		}
		widths.set(i, p_chain[i].w);
		heights.set(i, p_chain[i].h);
		levels.push_back(buf);
		total_bytes += int64_t(p_chain[i].w) * int64_t(p_chain[i].h) * 4;
	}
	if (p_state.opts.emit_rgba8) {
		PackedByteArray rgba8;
		if (!pack_rgba8(p_chain, total_bytes, rgba8)) {
			return false;
		}
		r_out["rgba8"] = rgba8;
	}
	r_out["ok"] = true;
	r_out["mip_count"] = count;
	r_out["out_channels"] = p_state.opts.out_channels;
	r_out["widths"] = widths;
	r_out["heights"] = heights;
	r_out["levels"] = levels;
	r_out["used_mt"] = p_state.used_mt;
	return true;
}

Dictionary make_err(const char *p_msg) {
	Dictionary out;
	out["ok"] = false;
	out["error"] = String(p_msg);
	return out;
}

} // namespace

bool all_finite(const float *p_ptr, int64_t p_count) {
	for (int64_t i = 0; i < p_count; i++) {
		if (!std::isfinite(p_ptr[i])) {
			return false;
		}
	}
	return true;
}

int floor_pow2(int p_v) {
	int r = 1;
	const int m = std::max(1, p_v);
	while ((r << 1) > 0 && (r << 1) <= m) {
		r <<= 1;
	}
	return r;
}

bool alloc_img(FloatImg &r_img, int p_w, int p_h) {
	if (p_w <= 0 || p_h <= 0 || p_w > kMaxDim || p_h > kMaxDim) {
		return false;
	}
	const int64_t total = int64_t(p_w) * int64_t(p_h) * 4;
	if (total <= 0 || total > kMaxFloats || r_img.data.resize(total) != OK) {
		return false;
	}
	r_img.w = p_w;
	r_img.h = p_h;
	std::memset(r_img.data.ptrw(), 0, size_t(total) * sizeof(float));
	return true;
}

void dispatch_rows(int p_rows, JobState &r_state, RowFn p_fn, void *p_ctx) {
	WorkerThreadPool *pool = nullptr;
	if (!can_use_pool(p_rows, r_state.opts.max_threads, pool)) {
		for (int i = 0; i < p_rows; i++) {
			p_fn(p_ctx, i);
		}
		return;
	}
	r_state.used_mt = true;
	const int cap = std::max(1, std::min(p_rows, pool->get_thread_count()));
	const int tasks = r_state.opts.max_threads > 0 ? std::clamp(r_state.opts.max_threads, 1, cap) : cap;
	GroupCtx g{ p_fn, p_ctx };
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(
			&group_trampoline, &g, p_rows, tasks, true, SNAME("GardenBaker::bake_hlod_mips_v1"));
	pool->wait_for_group_task_completion(gid);
}

FloatImg map_image(const FloatImg &p_src, bool p_to_linear, bool p_is_normal, bool p_decode, JobState &r_state) {
	FloatImg dst;
	if (!alloc_img(dst, p_src.w, p_src.h)) {
		return dst;
	}
	MapCtx ctx{ p_src.data.ptr(), dst.data.ptrw(), p_src.w, p_to_linear, p_is_normal, p_decode };
	dispatch_rows(p_src.h, r_state, &map_row_worker, &ctx);
	return dst;
}

FloatImg halve_image(const FloatImg &p_src, bool p_weighted, JobState &r_state) {
	FloatImg dst;
	const int dw = std::max(1, p_src.w >> 1);
	const int dh = std::max(1, p_src.h >> 1);
	if (!alloc_img(dst, dw, dh)) {
		return dst;
	}
	HalveCtx ctx{ p_src.data.ptr(), dst.data.ptrw(), p_src.w, p_src.h, dw, p_weighted };
	dispatch_rows(dh, r_state, &halve_row_worker, &ctx);
	return dst;
}

} // namespace hlod_mips_detail

Dictionary bake_hlod_mips_v1(const Dictionary &p_spec) {
	using namespace hlod_mips_detail;
	JobState state;
	const char *err = nullptr;
	if (!parse_opts(p_spec, state.opts, err) || !parse_inputs(p_spec, state, err)) {
		return make_err(err);
	}
	CoverageTargets targets;
	if (state.opts.has_alpha_cov) {
		targets = compute_coverage_targets(state.source, state.opts.alpha_threshold, state.opts.alpha_regions);
	}
	std::vector<FloatImg> chain = build_chain(state);
	if (chain_has_empty(chain)) {
		return make_err("mip chain allocation failed");
	}
	if (state.opts.has_alpha_cov && !preserve_and_snap(chain, targets, state)) {
		return make_err("alpha coverage processing failed");
	}
	if (!apply_specular_aa(chain, state)) {
		return make_err("specular AA processing failed");
	}
	Dictionary out;
	if (!pack_output(chain, state, out)) {
		return make_err("output buffer allocation failed");
	}
	return out;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::bake_hlod_mips_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_hlod_mips_v1(p_spec);
}
