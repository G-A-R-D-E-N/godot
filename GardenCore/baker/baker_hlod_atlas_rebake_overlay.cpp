/**************************************************************************/
/*  baker_hlod_atlas_rebake_overlay.cpp                                   */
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

#include "baker_hlod_atlas_rebake_internal.h"

namespace GardenBaker {
namespace hlod_rebake_detail {
namespace {

double fetch_rgba8(const Rgba8ImageView &p_tex, size_t p_idx, bool p_decode, const std::array<float, 256> &p_lut) {
	const uint8_t b = p_tex.data[p_idx];
	return p_decode ? double(p_lut[b]) : double(b) / 255.0;
}

double sample_rgba8_wrap(const Rgba8ImageView &p_tex, double p_u, double p_v, int p_channel, bool p_decode, const std::array<float, 256> &p_lut) {
	const double wu = p_u - std::floor(p_u);
	const double wv = p_v - std::floor(p_v);
	const double x = wu * double(p_tex.width) - 0.5;
	const double y = wv * double(p_tex.height) - 0.5;
	const double fx = std::floor(x);
	const double fy = std::floor(y);
	const int x0 = wrap_index(int64_t(fx), p_tex.width);
	const int y0 = wrap_index(int64_t(fy), p_tex.height);
	const int x1 = (x0 + 1 == p_tex.width) ? 0 : x0 + 1;
	const int y1 = (y0 + 1 == p_tex.height) ? 0 : y0 + 1;
	const size_t w = size_t(p_tex.width);
	const double a = fetch_rgba8(p_tex, (size_t(y0) * w + size_t(x0)) * 4 + size_t(p_channel), p_decode, p_lut);
	const double b = fetch_rgba8(p_tex, (size_t(y0) * w + size_t(x1)) * 4 + size_t(p_channel), p_decode, p_lut);
	const double d = fetch_rgba8(p_tex, (size_t(y1) * w + size_t(x0)) * 4 + size_t(p_channel), p_decode, p_lut);
	const double e = fetch_rgba8(p_tex, (size_t(y1) * w + size_t(x1)) * 4 + size_t(p_channel), p_decode, p_lut);
	const double tx = x - fx;
	const double ty = y - fy;
	return (a * (1.0 - tx) + b * tx) * (1.0 - ty) + (d * (1.0 - tx) + e * tx) * ty;
}

void apply_palette_shade(const OverlayLook &p_look, double p_tg, double p_ta, const std::array<float, 256> &p_lut, Rgba4d &r_color) {
	if (p_look.palette_color) {
		const double row = p_look.palette_color_row * (p_look.use_vertex_color ? p_look.vertex_r : 1.0);
		const double x = std::pow(std::max(p_tg, 0.0), k_palette_gamma);
		r_color.r = sample_rgba8_clamped(p_look.palette, x, row, 0, true, p_lut);
		r_color.g = sample_rgba8_clamped(p_look.palette, x, row, 1, true, p_lut);
		r_color.b = sample_rgba8_clamped(p_look.palette, x, row, 2, true, p_lut);
	}
	if (p_look.palette_alpha) {
		const double alpha_mul = (p_look.use_vertex_color || p_look.use_vertex_alpha) ? p_look.vertex_a : 1.0;
		const double row = std::pow(std::max(p_look.base_a, 0.0), k_palette_gamma) * alpha_mul;
		r_color.a = sample_rgba8_clamped(p_look.palette, p_ta, row, 3, false, p_lut);
	}
}

void write_flat_normal_and_spec(OverlayAtlasBuffers &r_out, int64_t p_pixel) {
	write_rgba4f(r_out.normal, p_pixel, { 0.5f, 0.5f, 1.0f, 1.0f });
	write_rgba4f(r_out.smooth_spec, p_pixel, { 0.0f, 0.0f, 0.0f, 1.0f });
}

void sample_overlay_pixel(const OverlayContext &p_ctx, int p_i, int p_j, Rgba4d &r_sum) {
	const OverlayLook &look = *p_ctx.look;
	const int n = look.samples_per_axis;
	const double inv_n = 1.0 / double(n);
	const double inv_size = 1.0 / double(p_ctx.out.size);
	r_sum = {};
	for (int sy = 0; sy < n; sy++) {
		const double v = (double(p_j) + (double(sy) + 0.5) * inv_n) * inv_size;
		for (int sx = 0; sx < n; sx++) {
			const double u = (double(p_i) + (double(sx) + 0.5) * inv_n) * inv_size;
			const Rgba4d t = shade_overlay_texel(look, u, v, *p_ctx.srgb_lut);
			const double w = look.raw_alpha ? (look.source.data ? sample_rgba8_wrap(look.source, u, v, 3, false, *p_ctx.srgb_lut) : 1.0) : t.a;
			r_sum.r += t.r * w;
			r_sum.g += t.g * w;
			r_sum.b += t.b * w;
			r_sum.a += w;
		}
	}
}

} // namespace

double sample_rgba8_clamped(const Rgba8ImageView &p_tex, double p_u, double p_v, int p_channel, bool p_decode, const std::array<float, 256> &p_lut) {
	const double cu = std::clamp(p_u, 0.0, 1.0);
	const double cv = std::clamp(p_v, 0.0, 1.0);
	const double x = cu * double(p_tex.width) - 0.5;
	const double y = cv * double(p_tex.height) - 0.5;
	const double fx = std::floor(x);
	const double fy = std::floor(y);
	const int x0 = std::clamp(int(fx), 0, p_tex.width - 1);
	const int y0 = std::clamp(int(fy), 0, p_tex.height - 1);
	const int x1 = (fx < 0.0) ? x0 : std::min(x0 + 1, p_tex.width - 1);
	const int y1 = (fy < 0.0) ? y0 : std::min(y0 + 1, p_tex.height - 1);
	const size_t w = size_t(p_tex.width);
	const double a = fetch_rgba8(p_tex, (size_t(y0) * w + size_t(x0)) * 4 + size_t(p_channel), p_decode, p_lut);
	const double b = fetch_rgba8(p_tex, (size_t(y0) * w + size_t(x1)) * 4 + size_t(p_channel), p_decode, p_lut);
	const double d = fetch_rgba8(p_tex, (size_t(y1) * w + size_t(x0)) * 4 + size_t(p_channel), p_decode, p_lut);
	const double e = fetch_rgba8(p_tex, (size_t(y1) * w + size_t(x1)) * 4 + size_t(p_channel), p_decode, p_lut);
	const double tx = x - fx;
	const double ty = y - fy;
	return (a * (1.0 - tx) + b * tx) * (1.0 - ty) + (d * (1.0 - tx) + e * tx) * ty;
}

Rgba4d sample_source_texel(const Rgba8ImageView &p_src, double p_u, double p_v, const std::array<float, 256> &p_lut) {
	if (p_src.data == nullptr) {
		return { 1.0, 1.0, 1.0, 1.0 };
	}
	return {
		double(float(sample_rgba8_wrap(p_src, p_u, p_v, 0, true, p_lut))),
		double(float(sample_rgba8_wrap(p_src, p_u, p_v, 1, true, p_lut))),
		double(float(sample_rgba8_wrap(p_src, p_u, p_v, 2, true, p_lut))),
		double(float(sample_rgba8_wrap(p_src, p_u, p_v, 3, false, p_lut))),
	};
}

Rgba4d shade_overlay_texel(const OverlayLook &p_look, double p_u, double p_v, const std::array<float, 256> &p_lut) {
	const Rgba4d t = sample_source_texel(p_look.source, p_u, p_v, p_lut);
	Rgba4d c{
		double(srgb_to_linear(float(p_look.base_r))) * t.r,
		double(srgb_to_linear(float(p_look.base_g))) * t.g,
		double(srgb_to_linear(float(p_look.base_b))) * t.b,
		p_look.base_a * t.a,
	};
	if (p_look.use_vertex_color) {
		c.r *= p_look.vertex_r;
		c.g *= p_look.vertex_g;
		c.b *= p_look.vertex_b;
	}
	if (p_look.use_vertex_alpha) {
		c.a *= p_look.vertex_a;
	}
	if (p_look.palette.data != nullptr) {
		apply_palette_shade(p_look, t.g, t.a, p_lut, c);
	}
	return {
		std::clamp(c.r * p_look.scale, 0.0, 1.0),
		std::clamp(c.g * p_look.scale, 0.0, 1.0),
		std::clamp(c.b * p_look.scale, 0.0, 1.0),
		std::clamp(c.a, 0.0, 1.0),
	};
}

void overlay_sample_row_worker(void *p_userdata, uint32_t p_row) {
	auto *ctx = static_cast<OverlayContext *>(p_userdata);
	const int size = ctx->out.size;
	const int j = int(p_row);
	OverlayAccum acc{};
	for (int i = 0; i < size; i++) {
		Rgba4d sum{};
		sample_overlay_pixel(*ctx, i, j, sum);
		const int64_t o = (int64_t(j) * size + i) * 4;
		ctx->sums[o + 0] = sum.r;
		ctx->sums[o + 1] = sum.g;
		ctx->sums[o + 2] = sum.b;
		ctx->sums[o + 3] = sum.a;
		acc.r += sum.r;
		acc.g += sum.g;
		acc.b += sum.b;
		acc.weight += sum.a;
	}
	ctx->row_accum[j] = acc;
}

void overlay_resolve_row_worker(void *p_userdata, uint32_t p_row) {
	auto *ctx = static_cast<OverlayContext *>(p_userdata);
	const OverlayLook &look = *ctx->look;
	const int size = ctx->out.size;
	const double inv_n2 = 1.0 / double(look.samples_per_axis * look.samples_per_axis);
	const int64_t row_base = int64_t(p_row) * size;
	for (int i = 0; i < size; i++) {
		const int64_t q = row_base + i;
		const int64_t o = q * 4;
		const double a = ctx->sums[o + 3];
		const double cov = a * inv_n2;
		const bool covered = cov >= look.min_coverage;
		const bool valid_div = covered && a > 0.0;
		const double r = valid_div ? ctx->sums[o + 0] / a : ctx->global_mean.r;
		const double g = valid_div ? ctx->sums[o + 1] / a : ctx->global_mean.g;
		const double b = valid_div ? ctx->sums[o + 2] / a : ctx->global_mean.b;
		const float out_a = look.raw_alpha ? float(cov) : float(covered ? cov : 0.0);
		write_rgba4f(ctx->out.albedo, q, { linear_to_srgb(float(r)), linear_to_srgb(float(g)), linear_to_srgb(float(b)), out_a });
		write_flat_normal_and_spec(ctx->out, q);
	}
}

void palette_row_worker(void *p_userdata, uint32_t p_row) {
	auto *ctx = static_cast<OverlayContext *>(p_userdata);
	const int size = ctx->out.size;
	const double inv_size = 1.0 / double(size);
	const int j = int(p_row);
	const double v = (double(j) + 0.5) * inv_size;
	const int64_t row_base = int64_t(j) * size;
	for (int i = 0; i < size; i++) {
		const double u = (double(i) + 0.5) * inv_size;
		const Rgba8ImageView &pal = ctx->look->palette;
		const float r = linear_to_srgb(float(sample_rgba8_clamped(pal, u, v, 0, true, *ctx->srgb_lut)));
		const float g = linear_to_srgb(float(sample_rgba8_clamped(pal, u, v, 1, true, *ctx->srgb_lut)));
		const float b = linear_to_srgb(float(sample_rgba8_clamped(pal, u, v, 2, true, *ctx->srgb_lut)));
		const float a = float(sample_rgba8_clamped(pal, u, v, 3, false, *ctx->srgb_lut));
		const int64_t q = row_base + i;
		write_rgba4f(ctx->out.albedo, q, { r, g, b, a });
		write_flat_normal_and_spec(ctx->out, q);
	}
}

OverlayAccum reduce_overlay_rows(const OverlayAccum *p_rows, int p_size) {
	OverlayAccum total{};
	for (int j = 0; j < p_size; j++) {
		total.r += p_rows[j].r;
		total.g += p_rows[j].g;
		total.b += p_rows[j].b;
		total.weight += p_rows[j].weight;
	}
	if (total.weight > 0.0) {
		total.r /= total.weight;
		total.g /= total.weight;
		total.b /= total.weight;
	} else {
		total.r = 0.0;
		total.g = 0.0;
		total.b = 0.0;
	}
	return total;
}

double compute_overlay_coverage(const float *p_albedo, int p_size) {
	if (p_size <= 0) {
		return 0.0;
	}
	const int64_t pixels = int64_t(p_size) * int64_t(p_size);
	double sum = 0.0;
	for (int64_t q = 0; q < pixels; q++) {
		sum += double(p_albedo[q * 4 + 3]);
	}
	return sum / double(pixels);
}

} // namespace hlod_rebake_detail
} // namespace GardenBaker
