/**************************************************************************/
/*  baker_cpu_mip.cpp                                                     */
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

#include "baker_cpu_mip.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace GardenBaker {

namespace {

inline float clamp01(float p_v) {
	return p_v < 0.0f ? 0.0f : (p_v > 1.0f ? 1.0f : p_v);
}

const float *get_unorm8_lut() {
	static const std::array<float, 256> lut = []() {
		std::array<float, 256> t{};
		for (int i = 0; i < 256; i++) {
			t[i] = static_cast<float>(i) / 255.0f;
		}
		return t;
	}();
	return lut.data();
}

const float *get_srgb_u8_to_linear_lut() {
	static const std::array<float, 256> lut = []() {
		std::array<float, 256> t{};
		for (int i = 0; i < 256; i++) {
			t[i] = srgb_to_linear(static_cast<float>(i) / 255.0f);
		}
		return t;
	}();
	return lut.data();
}

struct SourceView {
	const uint8_t *data = nullptr;
	int64_t size = 0;
	int width = 0;
	int height = 0;
	int format = SRC_FMT_RGBA8;
	int channel = 0;
};

float read_source_texel_channel(const SourceView &p_view, int p_x, int p_y) {
	if (p_view.data == nullptr || p_view.width <= 0 || p_view.height <= 0 || p_view.size <= 0) {
		return 0.0f;
	}
	const int64_t cx = std::max(0, std::min(p_view.width - 1, p_x));
	const int64_t cy = std::max(0, std::min(p_view.height - 1, p_y));
	const int64_t idx = cy * int64_t(p_view.width) + cx;
	const int64_t total_size = int64_t(p_view.size);

	const float *unorm_lut = get_unorm8_lut();
	switch (p_view.format) {
		case SRC_FMT_R8:
			return idx < total_size ? unorm_lut[p_view.data[idx]] : 0.0f;
		case SRC_FMT_RG8: {
			const int64_t off = idx * 2 + (p_view.channel & 1);
			return off < total_size ? unorm_lut[p_view.data[off]] : 0.0f;
		}
		case SRC_FMT_RGBA8: {
			const int64_t off = idx * 4 + (p_view.channel & 3);
			return off < total_size ? unorm_lut[p_view.data[off]] : 0.0f;
		}
		case SRC_FMT_RGBAF: {
			const int64_t off = (idx * 4 + (p_view.channel & 3)) * 4;
			if (off + 4 <= total_size) {
				float val = 0.0f;
				std::memcpy(&val, p_view.data + off, sizeof(float));
				return val;
			}
			return 0.0f;
		}
	}
	return 0.0f;
}

float sample_channel_bilinear(const Vector<uint8_t> &p_src, const ChannelDesc &p_desc, int p_x, int p_y, int p_out_w, int p_out_h, bool p_is_srgb) {
	const SourceView view{ p_src.ptr(), p_src.size(), p_desc.width, p_desc.height, p_desc.format, p_desc.channel };
	if (p_desc.width == p_out_w && p_desc.height == p_out_h) {
		return read_source_texel_channel(view, p_x, p_y);
	}
	const float u = (static_cast<float>(p_x) + 0.5f) * static_cast<float>(p_desc.width) / static_cast<float>(p_out_w) - 0.5f;
	const float v = (static_cast<float>(p_y) + 0.5f) * static_cast<float>(p_desc.height) / static_cast<float>(p_out_h) - 0.5f;
	const int x0 = static_cast<int>(std::floor(u));
	const int y0 = static_cast<int>(std::floor(v));
	const float fx = u - static_cast<float>(x0);
	const float fy = v - static_cast<float>(y0);

	float s00 = read_source_texel_channel(view, x0, y0);
	float s10 = read_source_texel_channel(view, x0 + 1, y0);
	float s01 = read_source_texel_channel(view, x0, y0 + 1);
	float s11 = read_source_texel_channel(view, x0 + 1, y0 + 1);
	if (p_is_srgb) {
		s00 = srgb_to_linear(s00);
		s10 = srgb_to_linear(s10);
		s01 = srgb_to_linear(s01);
		s11 = srgb_to_linear(s11);
	}
	const float blended = (s00 * (1.0f - fx) + s10 * fx) * (1.0f - fy) + (s01 * (1.0f - fx) + s11 * fx) * fy;
	return p_is_srgb ? linear_to_srgb(blended) : blended;
}

void average_texel_2x2(const float *p_src, const int p_idx[4], bool p_alpha_weighted, float r_avg[4]) {
	float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
	if (!p_alpha_weighted) {
		for (int i = 0; i < 4; i++) {
			r += p_src[p_idx[i] + 0] * 0.25f;
			g += p_src[p_idx[i] + 1] * 0.25f;
			b += p_src[p_idx[i] + 2] * 0.25f;
			a += p_src[p_idx[i] + 3] * 0.25f;
		}
		r_avg[0] = r;
		r_avg[1] = g;
		r_avg[2] = b;
		r_avg[3] = a;
		return;
	}

	float sum_a = 0.0f;
	for (int i = 0; i < 4; i++) {
		const float ta = p_src[p_idx[i] + 3];
		r += p_src[p_idx[i] + 0] * ta;
		g += p_src[p_idx[i] + 1] * ta;
		b += p_src[p_idx[i] + 2] * ta;
		sum_a += ta;
	}
	if (sum_a > 1e-6f) {
		r_avg[0] = r / sum_a;
		r_avg[1] = g / sum_a;
		r_avg[2] = b / sum_a;
		r_avg[3] = sum_a * 0.25f;
		return;
	}
	r_avg[0] = r_avg[1] = r_avg[2] = 0.0f;
	for (int i = 0; i < 4; i++) {
		r_avg[0] += p_src[p_idx[i] + 0] * 0.25f;
		r_avg[1] += p_src[p_idx[i] + 1] * 0.25f;
		r_avg[2] += p_src[p_idx[i] + 2] * 0.25f;
	}
	r_avg[3] = 0.0f;
}

void write_downsampled_texel(const float p_avg[4], bool p_is_normal, float *r_dst, float *r_nlen) {
	if (!p_is_normal) {
		r_dst[0] = p_avg[0];
		r_dst[1] = p_avg[1];
		r_dst[2] = p_avg[2];
		r_dst[3] = p_avg[3];
		return;
	}
	const float len = std::sqrt(p_avg[0] * p_avg[0] + p_avg[1] * p_avg[1] + p_avg[2] * p_avg[2]);
	if (r_nlen) {
		*r_nlen = std::min(1.0f, len);
	}
	if (len > 1e-6f) {
		r_dst[0] = p_avg[0] / len;
		r_dst[1] = p_avg[1] / len;
		r_dst[2] = p_avg[2] / len;
	} else {
		r_dst[0] = 0.0f;
		r_dst[1] = 0.0f;
		r_dst[2] = 1.0f;
	}
	r_dst[3] = p_avg[3];
}

void downsample_level_2x2(const MipLevelRGBAF &p_src, uint32_t p_flags, MipLevelRGBAF &r_dst, Vector<float> *r_normal_len, MipLevelRGBAF *r_unnorm_dst = nullptr) {
	const int dw = std::max(1, p_src.width >> 1);
	const int dh = std::max(1, p_src.height >> 1);
	r_dst.width = dw;
	r_dst.height = dh;
	r_dst.rgba.resize(dw * dh * 4);
	if (r_normal_len) {
		r_normal_len->resize(dw * dh);
	}
	if (r_unnorm_dst) {
		r_unnorm_dst->width = dw;
		r_unnorm_dst->height = dh;
		r_unnorm_dst->rgba.resize(dw * dh * 4);
	}

	const bool is_normal = (p_flags & MIP_FLAG_NORMAL) != 0;
	const bool alpha_weighted = (p_flags & MIP_FLAG_ALPHA_WEIGHTED) != 0 && !is_normal;
	const float *src = p_src.rgba.ptr();
	float *dst = r_dst.rgba.ptrw();
	float *nlen = r_normal_len ? r_normal_len->ptrw() : nullptr;
	float *unnorm = r_unnorm_dst ? r_unnorm_dst->rgba.ptrw() : nullptr;

	for (int y = 0; y < dh; y++) {
		const int sy0 = std::min(p_src.height - 1, y * 2);
		const int sy1 = std::min(p_src.height - 1, y * 2 + 1);
		for (int x = 0; x < dw; x++) {
			const int sx0 = std::min(p_src.width - 1, x * 2);
			const int sx1 = std::min(p_src.width - 1, x * 2 + 1);
			const int idx[4] = {
				(sy0 * p_src.width + sx0) * 4,
				(sy0 * p_src.width + sx1) * 4,
				(sy1 * p_src.width + sx0) * 4,
				(sy1 * p_src.width + sx1) * 4,
			};
			float avg[4];
			average_texel_2x2(src, idx, alpha_weighted, avg);
			const int di = (y * dw + x) * 4;
			if (unnorm) {
				unnorm[di + 0] = avg[0];
				unnorm[di + 1] = avg[1];
				unnorm[di + 2] = avg[2];
				unnorm[di + 3] = avg[3];
			}
			write_downsampled_texel(avg, is_normal, dst + di, nlen ? (nlen + y * dw + x) : nullptr);
		}
	}
}

void dilate_transparent_rgb(MipLevelRGBAF &r_child, const MipLevelRGBAF &p_parent) {
	const float eps = 0.5f / 255.0f;
	float *child = r_child.rgba.ptrw();
	const float *parent = p_parent.rgba.ptr();
	for (int y = 0; y < r_child.height; y++) {
		const int py = std::min(p_parent.height - 1, y >> 1);
		for (int x = 0; x < r_child.width; x++) {
			const int ci = (y * r_child.width + x) * 4;
			if (child[ci + 3] <= eps) {
				const int px = std::min(p_parent.width - 1, x >> 1);
				const int pi = (py * p_parent.width + px) * 4;
				child[ci + 0] = parent[pi + 0];
				child[ci + 1] = parent[pi + 1];
				child[ci + 2] = parent[pi + 2];
			}
		}
	}
}

double compute_filtered_coverage(const MipLevelRGBAF &p_mip, float p_scale, float p_threshold) {
	const int w = p_mip.width;
	const int h = p_mip.height;
	const float *rgba = p_mip.rgba.ptr();
	int64_t passed = 0;
	for (int y = 0; y < h; y++) {
		const int ym = (y == 0) ? (h - 1) : (y - 1);
		const int yp = (y + 1 == h) ? 0 : (y + 1);
		const int row = y * w;
		const int row_m = ym * w;
		const int row_p = yp * w;
		for (int x = 0; x < w; x++) {
			const int xm = (x == 0) ? (w - 1) : (x - 1);
			const int xp = (x + 1 == w) ? 0 : (x + 1);
			const float c = rgba[(row + x) * 4 + 3];
			const float l = rgba[(row + xm) * 4 + 3];
			const float r = rgba[(row + xp) * 4 + 3];
			const float u = rgba[(row_m + x) * 4 + 3];
			const float d = rgba[(row_p + x) * 4 + 3];
			const float ul = rgba[(row_m + xm) * 4 + 3];
			const float ur = rgba[(row_m + xp) * 4 + 3];
			const float dl = rgba[(row_p + xm) * 4 + 3];
			const float dr = rgba[(row_p + xp) * 4 + 3];

			const float q0 = 0.5625f * c + 0.1875f * (l + u) + 0.0625f * ul;
			const float q1 = 0.5625f * c + 0.1875f * (r + u) + 0.0625f * ur;
			const float q2 = 0.5625f * c + 0.1875f * (l + d) + 0.0625f * dl;
			const float q3 = 0.5625f * c + 0.1875f * (r + d) + 0.0625f * dr;
			passed += (clamp01(q0 * p_scale) >= p_threshold) ? 1 : 0;
			passed += (clamp01(q1 * p_scale) >= p_threshold) ? 1 : 0;
			passed += (clamp01(q2 * p_scale) >= p_threshold) ? 1 : 0;
			passed += (clamp01(q3 * p_scale) >= p_threshold) ? 1 : 0;
		}
	}
	return static_cast<double>(passed) / static_cast<double>(4 * int64_t(w) * int64_t(h));
}

void build_filtered_sub_alphas(const MipLevelRGBAF &p_mip, Vector<float> &r_sub_alphas) {
	const int w = p_mip.width;
	const int h = p_mip.height;
	const float *rgba = p_mip.rgba.ptr();
	r_sub_alphas.resize(w * h * 4);
	float *out = r_sub_alphas.ptrw();
	for (int y = 0; y < h; y++) {
		const int ym = (y == 0) ? (h - 1) : (y - 1);
		const int yp = (y + 1 == h) ? 0 : (y + 1);
		const int row = y * w;
		const int row_m = ym * w;
		const int row_p = yp * w;
		for (int x = 0; x < w; x++) {
			const int xm = (x == 0) ? (w - 1) : (x - 1);
			const int xp = (x + 1 == w) ? 0 : (x + 1);
			const float c = rgba[(row + x) * 4 + 3];
			const float l = rgba[(row + xm) * 4 + 3];
			const float r = rgba[(row + xp) * 4 + 3];
			const float u = rgba[(row_m + x) * 4 + 3];
			const float d = rgba[(row_p + x) * 4 + 3];
			const float ul = rgba[(row_m + xm) * 4 + 3];
			const float ur = rgba[(row_m + xp) * 4 + 3];
			const float dl = rgba[(row_p + xm) * 4 + 3];
			const float dr = rgba[(row_p + xp) * 4 + 3];

			const int oi = (row + x) * 4;
			out[oi + 0] = 0.5625f * c + 0.1875f * (l + u) + 0.0625f * ul;
			out[oi + 1] = 0.5625f * c + 0.1875f * (r + u) + 0.0625f * ur;
			out[oi + 2] = 0.5625f * c + 0.1875f * (l + d) + 0.0625f * dl;
			out[oi + 3] = 0.5625f * c + 0.1875f * (r + d) + 0.0625f * dr;
		}
	}
}

void preserve_alpha_coverage(MipPyramid &r_pyramid, float p_threshold) {
	if (r_pyramid.levels.size() <= 1 || p_threshold <= 0.0f) {
		return;
	}
	const double target_cov = compute_filtered_coverage(r_pyramid.levels[0], 1.0f, p_threshold);
	Vector<float> sub_alphas;
	for (int k = 1; k < r_pyramid.levels.size(); k++) {
		MipLevelRGBAF &mip = r_pyramid.levels.write[k];
		build_filtered_sub_alphas(mip, sub_alphas);
		const float *sub_ptr = sub_alphas.ptr();
		const int sub_count = sub_alphas.size();
		const double inv_sub_count = 1.0 / static_cast<double>(sub_count);
		float lo = 0.0f;
		float hi = 16.0f;
		float best_scale = 1.0f;
		double best_err = 1e9;
		for (int step = 0; step < 16; step++) {
			const float mid = 0.5f * (lo + hi);
			int64_t passed = 0;
			for (int i = 0; i < sub_count; i++) {
				passed += (clamp01(sub_ptr[i] * mid) >= p_threshold) ? 1 : 0;
			}
			const double cov = static_cast<double>(passed) * inv_sub_count;
			const double err = std::abs(cov - target_cov);
			if (err < best_err) {
				best_err = err;
				best_scale = mid;
			}
			if (cov < target_cov) {
				lo = mid;
			} else {
				hi = mid;
			}
		}
		float *ptr = mip.rgba.ptrw();
		const int count = mip.width * mip.height;
		for (int i = 0; i < count; i++) {
			ptr[i * 4 + 3] = clamp01(ptr[i * 4 + 3] * best_scale);
		}
	}
}

} // namespace

float srgb_to_linear(float p_srgb) {
	const float c = clamp01(p_srgb);
	if (c <= 0.04045f) {
		return c / 12.92f;
	}
	return std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float linear_to_srgb(float p_linear) {
	const float c = clamp01(p_linear);
	if (c <= 0.0031308f) {
		return c * 12.92f;
	}
	return 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

uint8_t quantize_unorm8(float p_val) {
	const float c = clamp01(p_val);
	return static_cast<uint8_t>(std::floor(c * 255.0f + 0.5f));
}

namespace {

bool is_identity_rgba8_source(const PackTextureJob &p_job, int p_w, int p_h, int64_t p_texels) {
	if (p_job.channel_sources.is_empty() || int64_t(p_job.channel_sources[0].size()) < p_texels * 4) {
		return false;
	}
	for (int c = 0; c < 4; c++) {
		const ChannelDesc &desc = p_job.channels[c];
		if (desc.src_idx != 0 || desc.width != p_w || desc.height != p_h ||
				desc.format != SRC_FMT_RGBA8 || desc.channel != c || desc.invert != 0) {
			return false;
		}
	}
	return true;
}

void assemble_pack_mip0_fast_rgba8(const uint8_t *p_src, int64_t p_texels, uint32_t p_flags, float *r_dst) {
	const bool is_srgb = (p_flags & MIP_FLAG_SRGB) != 0;
	const bool is_normal = (p_flags & MIP_FLAG_NORMAL) != 0;
	const float *unorm_lut = get_unorm8_lut();
	if (is_normal) {
		for (int64_t i = 0; i < p_texels; i++) {
			const int64_t o = i * 4;
			const float nx = unorm_lut[p_src[o + 0]] * 2.0f - 1.0f;
			const float ny = unorm_lut[p_src[o + 1]] * 2.0f - 1.0f;
			const float xy2 = nx * nx + ny * ny;
			if (xy2 <= 1.0f) {
				r_dst[o + 0] = nx;
				r_dst[o + 1] = ny;
				r_dst[o + 2] = std::sqrt(1.0f - xy2);
			} else {
				const float inv_len = 1.0f / std::sqrt(xy2);
				r_dst[o + 0] = nx * inv_len;
				r_dst[o + 1] = ny * inv_len;
				r_dst[o + 2] = 0.0f;
			}
			r_dst[o + 3] = unorm_lut[p_src[o + 3]];
		}
		return;
	}
	if (is_srgb) {
		const float *srgb_lut = get_srgb_u8_to_linear_lut();
		for (int64_t i = 0; i < p_texels; i++) {
			const int64_t o = i * 4;
			r_dst[o + 0] = srgb_lut[p_src[o + 0]];
			r_dst[o + 1] = srgb_lut[p_src[o + 1]];
			r_dst[o + 2] = srgb_lut[p_src[o + 2]];
			r_dst[o + 3] = unorm_lut[p_src[o + 3]];
		}
		return;
	}
	for (int64_t i = 0; i < p_texels; i++) {
		const int64_t o = i * 4;
		r_dst[o + 0] = unorm_lut[p_src[o + 0]];
		r_dst[o + 1] = unorm_lut[p_src[o + 1]];
		r_dst[o + 2] = unorm_lut[p_src[o + 2]];
		r_dst[o + 3] = unorm_lut[p_src[o + 3]];
	}
}

void write_assembled_texel(const float p_ch[4], bool p_is_normal, bool p_is_srgb, float *r_out) {
	if (p_is_normal) {
		const float nx = p_ch[0] * 2.0f - 1.0f;
		const float ny = p_ch[1] * 2.0f - 1.0f;
		const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
		const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
		if (len > 1e-6f) {
			r_out[0] = nx / len;
			r_out[1] = ny / len;
			r_out[2] = nz / len;
		} else {
			r_out[0] = 0.0f;
			r_out[1] = 0.0f;
			r_out[2] = 1.0f;
		}
		r_out[3] = p_ch[3];
	} else if (p_is_srgb) {
		r_out[0] = srgb_to_linear(p_ch[0]);
		r_out[1] = srgb_to_linear(p_ch[1]);
		r_out[2] = srgb_to_linear(p_ch[2]);
		r_out[3] = clamp01(p_ch[3]);
	} else {
		r_out[0] = clamp01(p_ch[0]);
		r_out[1] = clamp01(p_ch[1]);
		r_out[2] = clamp01(p_ch[2]);
		r_out[3] = clamp01(p_ch[3]);
	}
}

void sample_packed_texel(const PackTextureJob &p_job, int p_x, int p_y, int p_w, int p_h, float r_ch[4]) {
	const bool is_srgb = (p_job.mip_flags & MIP_FLAG_SRGB) != 0;
	const bool is_normal = (p_job.mip_flags & MIP_FLAG_NORMAL) != 0;
	for (int c = 0; c < 4; c++) {
		const ChannelDesc &desc = p_job.channels[c];
		float v = p_job.constant_fills[c];
		if (desc.src_idx >= 0 && desc.src_idx < p_job.channel_sources.size() && desc.width > 0 && desc.height > 0) {
			const bool linearize_srgb = is_srgb && !is_normal && c < 3;
			v = sample_channel_bilinear(p_job.channel_sources[desc.src_idx], desc, p_x, p_y, p_w, p_h, linearize_srgb);
		}
		if (desc.invert != 0) {
			v = 1.0f - v;
		}
		r_ch[c] = v;
	}
}

void assemble_pack_mip0_generic(const PackTextureJob &p_job, int p_w, int p_h, float *r_dst) {
	const bool is_srgb = (p_job.mip_flags & MIP_FLAG_SRGB) != 0;
	const bool is_normal = (p_job.mip_flags & MIP_FLAG_NORMAL) != 0;
	for (int y = 0; y < p_h; y++) {
		for (int x = 0; x < p_w; x++) {
			float ch_val[4];
			sample_packed_texel(p_job, x, y, p_w, p_h, ch_val);
			write_assembled_texel(ch_val, is_normal, is_srgb, r_dst + (y * p_w + x) * 4);
		}
	}
}

} // namespace

void assemble_pack_mip0(const PackTextureJob &p_job, MipLevelRGBAF &r_mip0) {
	const int w = std::max(1, std::min(16384, p_job.out_width));
	const int h = std::max(1, std::min(16384, p_job.out_height));
	const int64_t texels = int64_t(w) * int64_t(h);
	if (texels <= 0 || texels > (int64_t(16384) * int64_t(16384)) / 4) {
		r_mip0.width = 0;
		r_mip0.height = 0;
		r_mip0.rgba.clear();
		return;
	}
	r_mip0.width = w;
	r_mip0.height = h;
	r_mip0.rgba.resize(static_cast<int>(texels * 4));
	float *dst = r_mip0.rgba.ptrw();

	if (is_identity_rgba8_source(p_job, w, h, texels)) {
		assemble_pack_mip0_fast_rgba8(p_job.channel_sources[0].ptr(), texels, p_job.mip_flags, dst);
	} else {
		assemble_pack_mip0_generic(p_job, w, h, dst);
	}
}

void build_mip_pyramid(const MipLevelRGBAF &p_mip0, uint32_t p_mip_flags, float p_alpha_coverage_threshold, MipPyramid &r_pyramid) {
	const int mip_count = compute_mip_count(p_mip0.width, p_mip0.height);
	const bool is_normal = (p_mip_flags & MIP_FLAG_NORMAL) != 0;
	r_pyramid.levels.resize(mip_count);
	r_pyramid.levels.write[0] = p_mip0;

	if (is_normal) {
		r_pyramid.normal_lengths.resize(mip_count);
		r_pyramid.normal_lengths.write[0].resize(p_mip0.width * p_mip0.height);
		float *len0 = r_pyramid.normal_lengths.write[0].ptrw();
		for (int i = 0; i < p_mip0.width * p_mip0.height; i++) {
			len0[i] = 1.0f;
		}
	} else {
		r_pyramid.normal_lengths.clear();
	}

	MipLevelRGBAF unnorm_cur;
	if (is_normal) {
		unnorm_cur = p_mip0;
	}
	for (int k = 0; k < mip_count - 1; k++) {
		if (is_normal) {
			MipLevelRGBAF unnorm_next;
			downsample_level_2x2(unnorm_cur, p_mip_flags, r_pyramid.levels.write[k + 1], &r_pyramid.normal_lengths.write[k + 1], &unnorm_next);
			unnorm_cur = unnorm_next;
		} else {
			downsample_level_2x2(r_pyramid.levels[k], p_mip_flags, r_pyramid.levels.write[k + 1], nullptr);
		}
	}

	if ((p_mip_flags & MIP_FLAG_ALPHA_WEIGHTED) != 0 && !is_normal) {
		for (int k = mip_count - 2; k >= 0; k--) {
			dilate_transparent_rgb(r_pyramid.levels.write[k], r_pyramid.levels[k + 1]);
		}
	}

	if ((p_mip_flags & MIP_FLAG_PRESERVE_ALPHA_COV) != 0 && p_alpha_coverage_threshold > 0.0f && !is_normal) {
		preserve_alpha_coverage(r_pyramid, p_alpha_coverage_threshold);
	}
}

void apply_toksvig_specular_aa(MipPyramid &r_roughness_pyramid, const Vector<uint8_t> &p_normal_rgba8, int p_normal_w, int p_normal_h, float p_var_scale, float p_max_var) {
	if (p_normal_rgba8.is_empty() || p_normal_w <= 0 || p_normal_h <= 0 || r_roughness_pyramid.levels.is_empty()) {
		return;
	}
	const int64_t texel_count = int64_t(p_normal_w) * int64_t(p_normal_h);
	if (int64_t(p_normal_rgba8.size()) < texel_count * 2) {
		return;
	}

	MipLevelRGBAF normal_mip0;
	normal_mip0.width = p_normal_w;
	normal_mip0.height = p_normal_h;
	normal_mip0.rgba.resize(p_normal_w * p_normal_h * 4);
	float *dst = normal_mip0.rgba.ptrw();
	const uint8_t *src = p_normal_rgba8.ptr();
	const float *unorm_lut = get_unorm8_lut();
	const int bpp = (p_normal_rgba8.size() >= p_normal_w * p_normal_h * 4) ? 4 : 2;
	for (int i = 0; i < p_normal_w * p_normal_h; i++) {
		const float nx = unorm_lut[src[i * bpp + 0]] * 2.0f - 1.0f;
		const float ny = unorm_lut[src[i * bpp + 1]] * 2.0f - 1.0f;
		const float nz = std::sqrt(std::max(0.0f, 1.0f - nx * nx - ny * ny));
		dst[i * 4 + 0] = nx;
		dst[i * 4 + 1] = ny;
		dst[i * 4 + 2] = nz;
		dst[i * 4 + 3] = 1.0f;
	}

	MipPyramid normal_pyr;
	build_mip_pyramid(normal_mip0, MIP_FLAG_NORMAL, 0.0f, normal_pyr);

	Vector<int> x_map;
	for (int k = 1; k < r_roughness_pyramid.levels.size(); k++) {
		MipLevelRGBAF &rmip = r_roughness_pyramid.levels.write[k];
		const int n_idx = std::min(k, static_cast<int>(normal_pyr.normal_lengths.size()) - 1);
		const MipLevelRGBAF &nmip = normal_pyr.levels[n_idx];
		const float *nlen_ptr = normal_pyr.normal_lengths[n_idx].ptr();
		float *rptr = rmip.rgba.ptrw();
		if (nmip.width == rmip.width && nmip.height == rmip.height) {
			const int count = rmip.width * rmip.height;
			for (int i = 0; i < count; i++) {
				const float r = nlen_ptr[i];
				const int oi = i * 4 + 1;
				const float rough = clamp01(rptr[oi]);
				if (r >= 0.9999f) {
					rptr[oi] = rough;
				} else {
					const float v = 0.25f * (1.0f - r * r) / std::max(3.0f * r - r * r * r, 1e-6f);
					rptr[oi] = std::min(1.0f, std::sqrt(rough * rough + std::min(p_var_scale * v, p_max_var)));
				}
			}
			continue;
		}
		const int rw_safe = std::max(1, rmip.width);
		const int rh_safe = std::max(1, rmip.height);
		x_map.resize(rmip.width);
		int *x_map_ptr = x_map.ptrw();
		for (int x = 0; x < rmip.width; x++) {
			x_map_ptr[x] = std::min(nmip.width - 1, (x * nmip.width) / rw_safe);
		}
		for (int y = 0; y < rmip.height; y++) {
			const int ny = std::min(nmip.height - 1, (y * nmip.height) / rh_safe);
			const float *nlen_row = nlen_ptr + ny * nmip.width;
			float *rrow = rptr + y * rmip.width * 4;
			for (int x = 0; x < rmip.width; x++) {
				const float r = nlen_row[x_map_ptr[x]];
				const int oi = x * 4 + 1;
				const float rough = clamp01(rrow[oi]);
				if (r >= 0.9999f) {
					rrow[oi] = rough;
				} else {
					const float v = 0.25f * (1.0f - r * r) / std::max(3.0f * r - r * r * r, 1e-6f);
					rrow[oi] = std::min(1.0f, std::sqrt(rough * rough + std::min(p_var_scale * v, p_max_var)));
				}
			}
		}
	}
}

void finalize_mip_to_rgba8(const MipLevelRGBAF &p_level, uint32_t p_mip_flags, Vector<uint8_t> &r_rgba8) {
	const int count = p_level.width * p_level.height;
	r_rgba8.resize(count * 4);
	const float *src = p_level.rgba.ptr();
	uint8_t *dst = r_rgba8.ptrw();
	const bool is_srgb = (p_mip_flags & MIP_FLAG_SRGB) != 0;
	const bool is_normal = (p_mip_flags & MIP_FLAG_NORMAL) != 0;

	if (is_normal) {
		for (int i = 0; i < count; i++) {
			const int o = i * 4;
			dst[o + 0] = quantize_unorm8(src[o + 0] * 0.5f + 0.5f);
			dst[o + 1] = quantize_unorm8(src[o + 1] * 0.5f + 0.5f);
			dst[o + 2] = quantize_unorm8(src[o + 2] * 0.5f + 0.5f);
			dst[o + 3] = quantize_unorm8(src[o + 3]);
		}
	} else if (is_srgb) {
		for (int i = 0; i < count; i++) {
			const int o = i * 4;
			dst[o + 0] = quantize_unorm8(linear_to_srgb(src[o + 0]));
			dst[o + 1] = quantize_unorm8(linear_to_srgb(src[o + 1]));
			dst[o + 2] = quantize_unorm8(linear_to_srgb(src[o + 2]));
			dst[o + 3] = quantize_unorm8(src[o + 3]);
		}
	} else {
		for (int i = 0; i < count; i++) {
			const int o = i * 4;
			dst[o + 0] = quantize_unorm8(src[o + 0]);
			dst[o + 1] = quantize_unorm8(src[o + 1]);
			dst[o + 2] = quantize_unorm8(src[o + 2]);
			dst[o + 3] = quantize_unorm8(src[o + 3]);
		}
	}
}

void rebuild_linear_mips_tail_rgba8(const LinearMipsTailJob &p_job, Vector<Vector<uint8_t>> &r_mip_rgba8) {
	const int w0 = std::max(1, p_job.width);
	const int h0 = std::max(1, p_job.height);
	const int max_mips = compute_mip_count(w0, h0);
	const int mip_count = std::max(1, std::min(p_job.mip_count, max_mips));
	r_mip_rgba8.resize(mip_count);

	const uint8_t *chain = p_job.rgba8_mip_chain.ptr();
	const int chain_size = p_job.rgba8_mip_chain.size();

	// Keep mip 0 verbatim and decode into linear work-space.
	MipLevelRGBAF mip0;
	mip0.width = w0;
	mip0.height = h0;
	mip0.rgba.resize(w0 * h0 * 4);
	r_mip_rgba8.write[0].resize(w0 * h0 * 4);
	uint8_t *m0_out = r_mip_rgba8.write[0].ptrw();
	float *m0_lin = mip0.rgba.ptrw();

	const float *srgb_lut = get_srgb_u8_to_linear_lut();
	const float *unorm_lut = get_unorm8_lut();
	const int m0_texels = w0 * h0;
	const int m0_bytes = m0_texels * 4;
	if (chain_size >= m0_bytes) {
		std::memcpy(m0_out, chain, static_cast<size_t>(m0_bytes));
		for (int i = 0; i < m0_texels; i++) {
			const int off = i * 4;
			m0_lin[off + 0] = srgb_lut[chain[off + 0]];
			m0_lin[off + 1] = srgb_lut[chain[off + 1]];
			m0_lin[off + 2] = srgb_lut[chain[off + 2]];
			m0_lin[off + 3] = unorm_lut[chain[off + 3]];
		}
	} else {
		for (int i = 0; i < m0_texels; i++) {
			const int off = i * 4;
			const uint8_t r = (off + 0 < chain_size) ? chain[off + 0] : 0;
			const uint8_t g = (off + 1 < chain_size) ? chain[off + 1] : 0;
			const uint8_t b = (off + 2 < chain_size) ? chain[off + 2] : 0;
			const uint8_t a = (off + 3 < chain_size) ? chain[off + 3] : 255;
			m0_out[off + 0] = r;
			m0_out[off + 1] = g;
			m0_out[off + 2] = b;
			m0_out[off + 3] = a;
			m0_lin[off + 0] = srgb_lut[r];
			m0_lin[off + 1] = srgb_lut[g];
			m0_lin[off + 2] = srgb_lut[b];
			m0_lin[off + 3] = unorm_lut[a];
		}
	}

	MipPyramid pyr;
	build_mip_pyramid(mip0, MIP_FLAG_SRGB, 0.0f, pyr);

	int stored_offset = w0 * h0 * 4;
	for (int k = 1; k < mip_count; k++) {
		const MipLevelRGBAF &lvl = pyr.levels[k];
		finalize_mip_to_rgba8(lvl, MIP_FLAG_SRGB, r_mip_rgba8.write[k]);
		const int byte_len = lvl.width * lvl.height * 4;
		// Preserve stored mip k alpha channel verbatim when present in input chain.
		if (stored_offset + byte_len <= chain_size) {
			uint8_t *out_ptr = r_mip_rgba8.write[k].ptrw();
			for (int i = 0; i < lvl.width * lvl.height; i++) {
				out_ptr[i * 4 + 3] = chain[stored_offset + i * 4 + 3];
			}
		}
		stored_offset += byte_len;
	}
}

} // namespace GardenBaker
