/**************************************************************************/
/*  baker_skin_tint_math.cpp                                              */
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

#include "baker_skin_tint_math.h"

#include <algorithm>
#include <cmath>

namespace GardenBaker {

namespace {

struct PaletteTap {
	int i0 = 0;
	int i1 = 0;
	double f = 0.0;
};

uint8_t to_byte(float p_value) {
	const float scaled = std::round(p_value * 255.0f);
	return static_cast<uint8_t>(std::clamp(scaled, 0.0f, 255.0f));
}

float soft_light_ch(float p_diffuse, float p_tint, float p_alpha) {
	const double b = static_cast<double>(p_diffuse);
	const double s = static_cast<double>(p_tint);
	const double r = (s < 0.5)
			? (2.0 * b * s + b * b * (1.0 - 2.0 * s))
			: (2.0 * b * (1.0 - s) + std::sqrt(b) * (2.0 * s - 1.0));
	return static_cast<float>(b + (r - b) * static_cast<double>(p_alpha));
}

float overlay_ch(float p_diffuse, float p_tint, float p_alpha) {
	const double b = static_cast<double>(p_diffuse);
	const double s = static_cast<double>(p_tint);
	const double r = (b < 0.5) ? (2.0 * b * s) : (1.0 - 2.0 * (1.0 - b) * (1.0 - s));
	return static_cast<float>(b + (r - b) * static_cast<double>(p_alpha));
}

float hard_light_ch(float p_diffuse, float p_tint, float p_alpha) {
	const double b = static_cast<double>(p_diffuse);
	const double s = static_cast<double>(p_tint);
	const double r = (s < 0.5) ? (2.0 * b * s) : (1.0 - 2.0 * (1.0 - b) * (1.0 - s));
	return static_cast<float>(b + (r - b) * static_cast<double>(p_alpha));
}

float multiply_ch(float p_diffuse, float p_tint, float p_alpha) {
	return p_diffuse + (p_diffuse * p_tint - p_diffuse) * p_alpha;
}

float alpha_blend_ch(float p_diffuse, float p_tint, float p_alpha) {
	return p_diffuse + (p_tint - p_diffuse) * p_alpha;
}

float hair_tint_ch(float p_diffuse, float p_tint, float p_alpha) {
	const float d = std::clamp(p_diffuse, 0.0f, 1.0f);
	const float t = std::clamp(p_tint, 0.0f, 1.0f);
	const float tinted = std::clamp(2.0f * d * t, 0.0f, 1.0f);
	return d + (tinted - d) * p_alpha;
}

float blend_channel(float p_diffuse, float p_tint, float p_alpha, uint32_t p_op) {
	switch (p_op) {
		case 1:
			return multiply_ch(p_diffuse, p_tint, p_alpha);
		case 2:
			return overlay_ch(p_diffuse, p_tint, p_alpha);
		case 3:
			return soft_light_ch(p_diffuse, p_tint, p_alpha);
		case 4:
			return hard_light_ch(p_diffuse, p_tint, p_alpha);
		default:
			return alpha_blend_ch(p_diffuse, p_tint, p_alpha);
	}
}

bool is_near_white(float p_r, float p_g, float p_b) {
	return p_r >= 0.94f && p_g >= 0.94f && p_b >= 0.94f;
}

bool is_lip_mask_name(const String &p_text) {
	return !p_text.is_empty() && p_text.findn("lip") >= 0;
}

PaletteTap palette_taps(double p_t, int p_n) {
	const double s = p_t * static_cast<double>(p_n) - 0.5;
	const int i = static_cast<int>(std::floor(s));
	return PaletteTap{
		std::clamp(i, 0, p_n - 1),
		std::clamp(i + 1, 0, p_n - 1),
		s - static_cast<double>(i),
	};
}

uint8_t palette_sample(const uint8_t *p_pal, int p_pw, const PaletteTap &p_col, const PaletteTap &p_row, int p_c) {
	const auto sample_px = [p_pal, p_pw, p_c](int p_x, int p_y) -> double {
		return static_cast<double>(p_pal[(static_cast<size_t>(p_y) * p_pw + p_x) * 4u + p_c]) / 255.0;
	};
	const double r0 = sample_px(p_col.i0, p_row.i0) * (1.0 - p_col.f) + sample_px(p_col.i1, p_row.i0) * p_col.f;
	const double r1 = sample_px(p_col.i0, p_row.i1) * (1.0 - p_col.f) + sample_px(p_col.i1, p_row.i1) * p_col.f;
	const double v = (r0 * (1.0 - p_row.f) + r1 * p_row.f) * 255.0;
	return static_cast<uint8_t>(std::clamp(std::round(v), 0.0, 255.0));
}

bool should_skip_face_layer(
		const DecodedRgbaImage &p_mask,
		const FaceLayerSpec &p_layer,
		const float p_rgb[3]) {
	if (p_layer.use_texture_color) {
		return !p_mask.has_alpha || p_mask.is_mono_white;
	}
	const String &label = p_layer.mask_name.is_empty() ? p_layer.mask_path : p_layer.mask_name;
	return is_lip_mask_name(label) && is_near_white(p_rgb[0], p_rgb[1], p_rgb[2]);
}

void blend_face_pixel(
		uint8_t *p_dst,
		const uint8_t *p_mask_px,
		const FaceLayerSpec &p_layer,
		bool p_alpha_only,
		float p_opacity,
		const float p_rgb[3]) {
	const float mask_alpha = static_cast<float>(p_mask_px[3]) / 255.0f;
	const float mask_weight = p_alpha_only
			? mask_alpha
			: (static_cast<float>(p_mask_px[0]) / 255.0f) * mask_alpha;
	const float weight = mask_weight * p_opacity;
	if (weight <= 0.0f) {
		return;
	}
	const float sr = p_layer.use_texture_color ? static_cast<float>(p_mask_px[0]) / 255.0f : p_rgb[0];
	const float sg = p_layer.use_texture_color ? static_cast<float>(p_mask_px[1]) / 255.0f : p_rgb[1];
	const float sb = p_layer.use_texture_color ? static_cast<float>(p_mask_px[2]) / 255.0f : p_rgb[2];
	p_dst[0] = to_byte(blend_channel(static_cast<float>(p_dst[0]) / 255.0f, sr, weight, p_layer.blend_op));
	p_dst[1] = to_byte(blend_channel(static_cast<float>(p_dst[1]) / 255.0f, sg, weight, p_layer.blend_op));
	p_dst[2] = to_byte(blend_channel(static_cast<float>(p_dst[2]) / 255.0f, sb, weight, p_layer.blend_op));
}

int map_mask_coord(int p_coord, int p_dst_dim, int p_mask_dim, bool p_same_size) {
	if (p_same_size) {
		return p_coord;
	}
	return std::clamp(static_cast<int>((int64_t(p_coord) * p_mask_dim) / p_dst_dim), 0, p_mask_dim - 1);
}

} // namespace

bool scan_has_transparent_pixels(const uint8_t *p_rgba, size_t p_bytes) {
	for (size_t i = 3; i < p_bytes; i += 4u) {
		if (p_rgba[i] < 255) {
			return true;
		}
	}
	return false;
}

bool scan_is_monochrome_white_mask(const uint8_t *p_rgba, size_t p_bytes) {
	int visible = 0;
	for (size_t i = 0; i + 3 < p_bytes; i += 4u) {
		if (p_rgba[i + 3] < 16) {
			continue;
		}
		visible++;
		const uint8_t r = p_rgba[i + 0];
		const uint8_t g = p_rgba[i + 1];
		const uint8_t b = p_rgba[i + 2];
		const int mn = std::min(r, std::min(g, b));
		const int mx = std::max(r, std::max(g, b));
		if (mn < 235 || (mx - mn) > 12) {
			return false;
		}
	}
	return visible > 0;
}

void build_rgb_luts(const float p_tint[4], bool p_hair, bool p_multiply, uint8_t r_luts[3][256]) {
	const float alpha = std::clamp(p_tint[3], 0.0f, 1.0f);
	for (int c = 0; c < 3; c++) {
		const float tc = p_tint[c];
		for (int v = 0; v < 256; v++) {
			const float d = static_cast<float>(v) / 255.0f;
			float out_v = 0.0f;
			if (p_hair) {
				out_v = hair_tint_ch(d, tc, alpha);
			} else if (p_multiply) {
				out_v = multiply_ch(d, tc, alpha);
			} else {
				out_v = soft_light_ch(d, tc, alpha);
			}
			r_luts[c][v] = to_byte(out_v);
		}
	}
}

void apply_rgb_luts_inplace(uint8_t *p_rgba, size_t p_bytes, const uint8_t p_luts[3][256]) {
	for (size_t i = 0; i + 3 < p_bytes; i += 4u) {
		p_rgba[i + 0] = p_luts[0][p_rgba[i + 0]];
		p_rgba[i + 1] = p_luts[1][p_rgba[i + 1]];
		p_rgba[i + 2] = p_luts[2][p_rgba[i + 2]];
	}
}

void apply_palette_row_inplace(uint8_t *p_rgba, size_t p_bytes, const DecodedRgbaImage &p_pal, double p_row) {
	if (!p_pal.ok || p_pal.width <= 0 || p_pal.height <= 0) {
		return;
	}
	const PaletteTap row_tap = palette_taps(std::clamp(p_row, 0.0, 1.0), p_pal.height);
	uint8_t lut[256 * 3];
	for (int g = 0; g < 256; g++) {
		const PaletteTap col_tap = palette_taps(static_cast<double>(g) / 255.0, p_pal.width);
		for (int c = 0; c < 3; c++) {
			lut[g * 3 + c] = palette_sample(p_pal.rgba8.data(), p_pal.width, col_tap, row_tap, c);
		}
	}
	for (size_t i = 0; i + 3 < p_bytes; i += 4u) {
		const size_t idx = static_cast<size_t>(p_rgba[i + 1]) * 3u;
		p_rgba[i + 0] = lut[idx + 0];
		p_rgba[i + 1] = lut[idx + 1];
		p_rgba[i + 2] = lut[idx + 2];
	}
}

void composite_face_layer_inplace(
		uint8_t *p_rgba,
		int p_w,
		int p_h,
		const DecodedRgbaImage &p_mask,
		const FaceLayerSpec &p_layer) {
	if (p_w <= 0 || p_h <= 0 || !p_mask.ok || p_mask.width <= 0 || p_mask.height <= 0) {
		return;
	}
	const float opacity = std::isfinite(p_layer.opacity) ? std::clamp(p_layer.opacity, 0.0f, 1.0f) : 0.0f;
	if (opacity <= 0.0f) {
		return;
	}
	const float rgb[3] = {
		std::clamp(p_layer.r, 0.0f, 1.0f),
		std::clamp(p_layer.g, 0.0f, 1.0f),
		std::clamp(p_layer.b, 0.0f, 1.0f),
	};
	if (should_skip_face_layer(p_mask, p_layer, rgb)) {
		return;
	}

	const bool same_size = (p_w == p_mask.width && p_h == p_mask.height);
	const bool alpha_only = p_layer.use_texture_color || (p_layer.alpha_mask && p_mask.has_alpha);
	const uint8_t *mask_ptr = p_mask.rgba8.data();
	const int mw = p_mask.width;
	const int mh = p_mask.height;

	for (int y = 0; y < p_h; y++) {
		const int my = map_mask_coord(y, p_h, mh, same_size);
		const size_t dst_row = static_cast<size_t>(y) * p_w * 4u;
		const size_t mask_row = static_cast<size_t>(my) * mw * 4u;
		for (int x = 0; x < p_w; x++) {
			const int mx = map_mask_coord(x, p_w, mw, same_size);
			const size_t mi = mask_row + static_cast<size_t>(mx) * 4u;
			const size_t pi = dst_row + static_cast<size_t>(x) * 4u;
			blend_face_pixel(p_rgba + pi, mask_ptr + mi, p_layer, alpha_only, opacity, rgb);
		}
	}
}

} // namespace GardenBaker
