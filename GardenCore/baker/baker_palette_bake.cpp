/**************************************************************************/
/*  baker_palette_bake.cpp                                                */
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

#include "baker_palette_bake.h"

#include "core/object/worker_thread_pool.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace GardenBaker {

namespace palette_bake_detail {

struct Tap {
	int i0;
	int i1;
	double f;
};

struct Palette {
	PackedByteArray bytes;
	int w = 0;
	int h = 0;
};

struct RowGrid {
	std::vector<float> rows;
	std::vector<float> cover;
	int w = 0;
	int h = 0;
};

struct AtlasLevel {
	int offset = 0;
	int mip_w = 0;
	int mip_h = 0;
	int w = 0;
	int h = 0;
	PackedInt32Array source;
	PackedFloat32Array rows;
	PackedFloat32Array alpha_rows;
};

int clamp_int(int p_v, int p_lo, int p_hi) {
	return p_v < p_lo ? p_lo : (p_v > p_hi ? p_hi : p_v);
}

double clamp_d(double p_v, double p_lo, double p_hi) {
	return p_v < p_lo ? p_lo : (p_v > p_hi ? p_hi : p_v);
}

float clamp_f(float p_v, float p_lo, float p_hi) {
	return p_v < p_lo ? p_lo : (p_v > p_hi ? p_hi : p_v);
}

int saturate_int(double p_v) {
	if (std::isnan(p_v)) {
		return 0;
	}
	if (p_v >= 2147483647.0) {
		return std::numeric_limits<int>::max();
	}
	if (p_v <= -2147483648.0) {
		return std::numeric_limits<int>::min();
	}
	return static_cast<int>(p_v);
}

uint8_t to_byte(double p_v) {
	const double r = std::nearbyint(p_v);
	if (!(r > 0.0)) {
		return 0;
	}
	return r >= 255.0 ? uint8_t(255) : static_cast<uint8_t>(r);
}

Tap taps(double p_t, int p_n) {
	const double s = p_t * p_n - 0.5;
	const double fl = std::floor(s);
	const int i = saturate_int(fl);
	return { clamp_int(i, 0, p_n - 1), clamp_int(i + 1, 0, p_n - 1), s - i };
}

Tap texel(double p_t, int p_n) {
	const double s = std::isfinite(p_t) ? p_t * p_n - 0.5 : 0.0;
	const double f = std::floor(s);
	const int i = clamp_int(saturate_int(f - p_n * std::floor(f / p_n)), 0, p_n - 1);
	return { i, i + 1 == p_n ? 0 : i + 1, s - f };
}

double bilinear(const uint8_t *p_rgba, int p_offset, int p_w, const Tap &p_x, const Tap &p_y, int p_c, double p_unit) {
	auto px = [&](int p_px, int p_py) {
		return static_cast<double>(p_rgba[p_offset + (p_py * p_w + p_px) * 4 + p_c]) / p_unit;
	};
	const double r0 = px(p_x.i0, p_y.i0) * (1 - p_x.f) + px(p_x.i1, p_y.i0) * p_x.f;
	const double r1 = px(p_x.i0, p_y.i1) * (1 - p_x.f) + px(p_x.i1, p_y.i1) * p_x.f;
	return r0 * (1 - p_y.f) + r1 * p_y.f;
}

Palette read_palette(const Dictionary &p_spec) {
	Palette pal;
	pal.bytes = p_spec.get("palette", PackedByteArray());
	pal.w = int(p_spec.get("palette_width", 0));
	pal.h = int(p_spec.get("palette_height", 0));
	return pal;
}

bool palette_valid(const Palette &p_pal) {
	return p_pal.w > 0 && p_pal.h > 0 && p_pal.bytes.size() == int64_t(p_pal.w) * p_pal.h * 4;
}

uint8_t sample(const Palette &p_pal, const Tap &p_col, const Tap &p_row, int p_c) {
	return to_byte(bilinear(p_pal.bytes.ptr(), 0, p_pal.w, p_col, p_row, p_c, 255.0) * 255.0);
}

uint8_t palette_grey(const Palette &p_pal, double p_grey, float p_row, int p_c) {
	return sample(p_pal, taps(p_grey, p_pal.w), taps(clamp_d(static_cast<double>(p_row), 0.0, 1.0), p_pal.h), p_c);
}

float srgb_to_linear(float p_srgb) {
	return p_srgb <= 0.04045f ? p_srgb / 12.92f : std::pow((p_srgb + 0.055f) / 1.055f, 2.4f);
}

float srgb_from_linear(float p_linear) {
	return p_linear <= 0.0031308f ? p_linear * 12.92f : 1.055f * std::pow(p_linear, 1.0f / 2.4f) - 0.055f;
}

float glass_linear(float p_srgb) {
	return srgb_to_linear(clamp_f(p_srgb, 0.0f, 1.0f));
}

uint8_t tinted(const float *p_base, double p_srgb, int p_c) {
	const float linear = glass_linear(static_cast<float>(p_srgb)) * p_base[p_c];
	return to_byte(static_cast<double>(srgb_from_linear(clamp_f(linear, 0.0f, 1.0f))) * 255.0);
}

uint8_t alpha_byte(const Palette &p_pal, bool p_palette_alpha, double p_alpha, float p_row, float p_base3) {
	if (p_palette_alpha) {
		return sample(p_pal, taps(p_alpha, p_pal.w), taps(clamp_d(static_cast<double>(p_row), 0.0, 1.0), p_pal.h), 3);
	}
	return to_byte(p_alpha * p_base3 * 255.0);
}

RowGrid mip_rows(const RowGrid &p_g) {
	RowGrid r;
	r.w = std::max(1, p_g.w / 2);
	r.h = std::max(1, p_g.h / 2);
	r.rows.resize(static_cast<size_t>(r.w) * r.h);
	r.cover.resize(static_cast<size_t>(r.w) * r.h);
	const int w = p_g.w;
	const int h = p_g.h;
	const float *rw = p_g.rows.data();
	const float *cv = p_g.cover.data();
	for (int y = 0; y < r.h; y++) {
		const int ya = std::min(2 * y, h - 1) * w;
		const int yb = std::min(2 * y + 1, h - 1) * w;
		for (int x = 0; x < r.w; x++) {
			const int xa = std::min(2 * x, w - 1);
			const int xb = std::min(2 * x + 1, w - 1);
			const int i0 = ya + xa;
			const int i1 = ya + xb;
			const int i2 = yb + xa;
			const int i3 = yb + xb;
			const float cs = cv[i0] + cv[i1] + cv[i2] + cv[i3];
			r.rows[static_cast<size_t>(y) * r.w + x] = cs > 0.0f
					? (rw[i0] * cv[i0] + rw[i1] * cv[i1] + rw[i2] * cv[i2] + rw[i3] * cv[i3]) / cs
					: (rw[i0] + rw[i1] + rw[i2] + rw[i3]) * 0.25f;
			r.cover[static_cast<size_t>(y) * r.w + x] = cs * 0.25f;
		}
	}
	return r;
}

void source_uv(const int32_t *p_source, const double *p_affine, int p_w, int p_h, int p_texel, float &r_u, float &r_v) {
	const int from = p_source[p_texel] <= -2 ? -2 - p_source[p_texel] : p_texel;
	if (p_source[from] < 0) {
		r_u = 0.0f;
		r_v = 0.0f;
		return;
	}
	const int c = p_source[from] * 4;
	r_u = static_cast<float>((from % p_w + 0.5) / p_w * p_affine[c] + p_affine[c + 1]);
	r_v = static_cast<float>((from / p_w + 0.5) / p_h * p_affine[c + 2] + p_affine[c + 3]);
}

template <typename F>
void run_item(void *p_ud, uint32_t p_idx) {
	(*static_cast<F *>(p_ud))(static_cast<int>(p_idx));
}

template <typename F>
void for_each_texel(int p_count, F &p_body) {
	WorkerThreadPool *wtp = p_count > 1 ? WorkerThreadPool::get_singleton() : nullptr;
	if (wtp == nullptr || wtp->get_thread_count() <= 1 || wtp->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID || wtp->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID) {
		for (int i = 0; i < p_count; i++) {
			p_body(i);
		}
		return;
	}
	WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&run_item<F>, &p_body, p_count, -1, true, "GardenPaletteBake");
	wtp->wait_for_group_task_completion(gid);
}

PackedByteArray bake_uv(const Dictionary &p_spec) {
	PackedByteArray out = p_spec.get("pixels", PackedByteArray());
	const Palette pal = read_palette(p_spec);
	const int w0 = int(p_spec.get("width", 0));
	const int h0 = int(p_spec.get("height", 0));
	const PackedFloat32Array rows_in = p_spec.get("rows", PackedFloat32Array());
	const PackedFloat32Array cover_in = p_spec.get("cover", PackedFloat32Array());
	const int64_t count = int64_t(w0) * h0;
	if (w0 <= 0 || h0 <= 0 || !palette_valid(pal) || rows_in.size() != count || cover_in.size() != count || out.size() < count * 4) {
		return PackedByteArray();
	}
	RowGrid grid;
	grid.w = w0;
	grid.h = h0;
	grid.rows.assign(rows_in.ptr(), rows_in.ptr() + count);
	grid.cover.assign(cover_in.ptr(), cover_in.ptr() + count);
	std::vector<Tap> columns(256);
	for (int g = 0; g < 256; g++) {
		columns[g] = taps(g / 255.0, pal.w);
	}
	uint8_t *dst = out.ptrw();
	const int64_t total = out.size();
	for (int64_t offset = 0; offset + int64_t(grid.w) * grid.h * 4 <= total;) {
		const int texels = grid.w * grid.h;
		auto body = [&](int p_i) {
			uint8_t *px = dst + offset + int64_t(p_i) * 4;
			const Tap row = taps(clamp_d(static_cast<double>(grid.rows[p_i]), 0.0, 1.0), pal.h);
			const Tap &column = columns[px[1]];
			for (int c = 0; c < 3; c++) {
				px[c] = sample(pal, column, row, c);
			}
		};
		for_each_texel(texels, body);
		offset += int64_t(texels) * 4;
		if (grid.w == 1 && grid.h == 1) {
			break;
		}
		grid = mip_rows(grid);
	}
	return out;
}

struct AtlasBakeParams {
	const Palette &pal;
	const uint8_t *src;
	const float *base;
	bool palette_colour;
	bool palette_alpha;
};

std::vector<double> read_affine(const Array &p_affine_in) {
	std::vector<double> affine(static_cast<size_t>(p_affine_in.size()));
	for (int k = 0; k < p_affine_in.size(); k++) {
		affine[static_cast<size_t>(k)] = double(p_affine_in[k]);
	}
	return affine;
}

bool read_atlas_level(const Dictionary &p_lv, int64_t p_diffuse_size, AtlasLevel &r_level) {
	AtlasLevel &l = r_level;
	l.offset = int(p_lv.get("offset", 0));
	l.mip_w = int(p_lv.get("mip_width", 0));
	l.mip_h = int(p_lv.get("mip_height", 0));
	l.w = int(p_lv.get("width", 0));
	l.h = int(p_lv.get("height", 0));
	l.source = p_lv.get("source", PackedInt32Array());
	l.rows = p_lv.get("rows", PackedFloat32Array());
	l.alpha_rows = p_lv.get("alpha_rows", PackedFloat32Array());
	const int64_t count = int64_t(l.w) * l.h;
	if (l.offset < 0 || l.w <= 0 || l.h <= 0 || l.mip_w <= 0 || l.mip_h <= 0 || l.source.size() != count || l.rows.size() != count || (l.alpha_rows.size() != 0 && l.alpha_rows.size() != count) || l.mip_w > (p_diffuse_size - l.offset) / 4 / l.mip_h) {
		return false;
	}
	return true;
}

bool sources_in_range(const AtlasLevel &p_level, int64_t p_affine_size) {
	const int32_t *source = p_level.source.ptr();
	const int64_t count = p_level.source.size();
	for (int64_t i = 0; i < count; i++) {
		const int64_t v = source[i];
		if (v <= -2 && -2 - v >= count) {
			return false;
		}
		if (v >= 0 && v * 4 + 4 > p_affine_size) {
			return false;
		}
	}
	return true;
}

void atlas_texel_plain(const AtlasBakeParams &p_params, const AtlasLevel &p_level, const Tap &p_x, const Tap &p_y, float p_row, uint8_t *r_q) {
	const Palette &pal = p_params.pal;
	const uint8_t *src = p_params.src;
	const Tap column = taps(bilinear(src, p_level.offset, p_level.mip_w, p_x, p_y, 1, 1.0) / 255.0, pal.w);
	const Tap row = taps(clamp_d(static_cast<double>(p_row), 0.0, 1.0), pal.h);
	for (int c = 0; c < 3; c++) {
		r_q[c] = sample(pal, column, row, c);
	}
	r_q[3] = to_byte(bilinear(src, p_level.offset, p_level.mip_w, p_x, p_y, 3, 1.0));
}

void atlas_texel_effect(const AtlasBakeParams &p_params, const AtlasLevel &p_level, const Tap &p_x, const Tap &p_y, float p_row, float p_alpha_row, uint8_t *r_q) {
	const Palette &pal = p_params.pal;
	const uint8_t *src = p_params.src;
	if (p_params.palette_colour) {
		const double grey = bilinear(src, p_level.offset, p_level.mip_w, p_x, p_y, 1, 1.0) / 255.0;
		const Tap col = taps(grey, pal.w);
		const Tap row = taps(clamp_d(static_cast<double>(p_row), 0.0, 1.0), pal.h);
		for (int c = 0; c < 3; c++) {
			r_q[c] = sample(pal, col, row, c);
		}
	} else {
		for (int c = 0; c < 3; c++) {
			r_q[c] = tinted(p_params.base, bilinear(src, p_level.offset, p_level.mip_w, p_x, p_y, c, 1.0) / 255.0, c);
		}
	}
	r_q[3] = alpha_byte(pal, p_params.palette_alpha, bilinear(src, p_level.offset, p_level.mip_w, p_x, p_y, 3, 1.0) / 255.0, p_alpha_row, p_params.base[3]);
}

PackedByteArray bake_atlas(const Dictionary &p_spec, bool p_effect) {
	const PackedByteArray diffuse = p_spec.get("pixels", PackedByteArray());
	const Array affine_in = p_spec.get("affine", Array());
	const PackedFloat32Array base = p_spec.get("base", PackedFloat32Array());
	const Palette pal = read_palette(p_spec);
	const bool palette_colour = bool(p_spec.get("palette_colour", false));
	const bool palette_alpha = bool(p_spec.get("palette_alpha", false));
	const Array levels = p_spec.get("levels", Array());
	const std::vector<double> affine = read_affine(affine_in);
	if (!palette_valid(pal) || affine.size() < 4 || levels.is_empty() || (p_effect && base.size() != 4)) {
		return PackedByteArray();
	}
	std::vector<AtlasLevel> list;
	int64_t total = 0;
	for (int k = 0; k < levels.size(); k++) {
		AtlasLevel l;
		if (!read_atlas_level(Dictionary(levels[k]), diffuse.size(), l) || !sources_in_range(l, int64_t(affine.size()))) {
			return PackedByteArray();
		}
		const int64_t count = int64_t(l.w) * l.h;
		total += count * 4;
		list.push_back(l);
	}
	PackedByteArray out;
	if (out.resize(total) != OK) {
		return PackedByteArray();
	}
	uint8_t *dst = out.ptrw();
	const double *aff = affine.data();
	const AtlasBakeParams params = { pal, diffuse.ptr(), base.ptr(), palette_colour, palette_alpha };
	int64_t start = 0;
	for (const AtlasLevel &l : list) {
		const int texels = l.w * l.h;
		const int32_t *source = l.source.ptr();
		const float *rows = l.rows.ptr();
		const bool has_alpha = l.alpha_rows.size() == texels;
		const float *alpha = has_alpha ? l.alpha_rows.ptr() : nullptr;
		uint8_t *level = dst + start;
		auto body = [&](int p_i) {
			float u = 0.0f;
			float v = 0.0f;
			source_uv(source, aff, l.w, l.h, p_i, u, v);
			const Tap x = texel(u, l.mip_w);
			const Tap y = texel(v, l.mip_h);
			uint8_t *q = level + int64_t(p_i) * 4;
			if (!p_effect) {
				atlas_texel_plain(params, l, x, y, rows[p_i], q);
				return;
			}
			atlas_texel_effect(params, l, x, y, rows[p_i], has_alpha ? alpha[p_i] : 0.0f, q);
		};
		for_each_texel(texels, body);
		start += int64_t(texels) * 4;
	}
	return out;
}

} // namespace palette_bake_detail

Array palette_bake_batch(const Array &p_specs) {
	Array out;
	for (int i = 0; i < p_specs.size(); i++) {
		const Dictionary spec = Dictionary(p_specs[i]);
		const String kind = spec.get("kind", String());
		if (kind == String("uv")) {
			out.push_back(palette_bake_detail::bake_uv(spec));
		} else if (kind == String("atlas")) {
			out.push_back(palette_bake_detail::bake_atlas(spec, false));
		} else if (kind == String("effect_atlas")) {
			out.push_back(palette_bake_detail::bake_atlas(spec, true));
		} else {
			out.push_back(PackedByteArray());
		}
	}
	return out;
}

} // namespace GardenBaker
