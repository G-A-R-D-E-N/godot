/**************************************************************************/
/*  baker_skin_tint.cpp                                                   */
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

#include "baker_skin_tint.h"

#include "core/variant/dictionary.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace GardenBaker {

namespace {

uint8_t to_byte(float p_value) {
	return static_cast<uint8_t>(std::clamp(std::nearbyint(p_value * 255.0f), 0.0f, 255.0f));
}

float alpha_blend(float p_diffuse, float p_tint, float p_alpha) {
	return p_diffuse + (p_tint - p_diffuse) * p_alpha;
}

float multiply(float p_diffuse, float p_tint, float p_alpha) {
	return p_diffuse + (p_diffuse * p_tint - p_diffuse) * p_alpha;
}

float overlay(float p_diffuse, float p_tint, float p_alpha) {
	double b = p_diffuse, s = p_tint;
	double r = b < 0.5 ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
	return static_cast<float>(b + (r - b) * p_alpha);
}

float hard_light(float p_diffuse, float p_tint, float p_alpha) {
	double b = p_diffuse, s = p_tint;
	double r = s < 0.5 ? 2 * b * s : 1 - 2 * (1 - b) * (1 - s);
	return static_cast<float>(b + (r - b) * p_alpha);
}

float soft_light(float p_diffuse, float p_tint, float p_alpha) {
	double b = p_diffuse, s = p_tint;
	double r = s < 0.5 ? 2 * b * s + b * b * (1 - 2 * s) : 2 * b * (1 - s) + std::sqrt(b) * (2 * s - 1);
	return static_cast<float>(b + (r - b) * p_alpha);
}

float blend_channel(float p_diffuse, float p_tint, float p_alpha, uint32_t p_blend_op) {
	switch (p_blend_op) {
		case 1:
			return multiply(p_diffuse, p_tint, p_alpha);
		case 2:
			return overlay(p_diffuse, p_tint, p_alpha);
		case 3:
			return soft_light(p_diffuse, p_tint, p_alpha);
		case 4:
			return hard_light(p_diffuse, p_tint, p_alpha);
		default:
			return alpha_blend(p_diffuse, p_tint, p_alpha);
	}
}

// Maps a destination index onto the mask axis, clamped; the product is widened so large sizes cannot overflow.
int mapped_index(bool p_same_size, int p_i, int p_mask_dim, int p_dim) {
	return p_same_size ? p_i : std::clamp(static_cast<int>(static_cast<int64_t>(p_i) * p_mask_dim / p_dim), 0, p_mask_dim - 1);
}

PackedByteArray composite_layer(const Dictionary &p_spec) {
	PackedByteArray out = p_spec.get("pixels", PackedByteArray());
	const PackedByteArray mask = p_spec.get("mask", PackedByteArray());
	const int width = int(p_spec.get("width", 0));
	const int height = int(p_spec.get("height", 0));
	const int mask_width = int(p_spec.get("mask_width", 0));
	const int mask_height = int(p_spec.get("mask_height", 0));
	if (width <= 0 || height <= 0 || mask_width <= 0 || mask_height <= 0) {
		return out;
	}
	const float r = float(p_spec.get("r", 0.0f));
	const float g = float(p_spec.get("g", 0.0f));
	const float b = float(p_spec.get("b", 0.0f));
	const float opacity = float(p_spec.get("opacity", 0.0f));
	const uint32_t blend_op = uint32_t(int(p_spec.get("blend_op", 0)));
	const bool use_texture_color = bool(p_spec.get("use_texture_color", false));
	const bool alpha_mask = bool(p_spec.get("alpha_mask", false));
	const bool mask_has_alpha = bool(p_spec.get("mask_has_alpha", false));
	const bool same_size = width == mask_width && height == mask_height;
	const int64_t mask_len = mask.size();
	const int64_t pixel_len = out.size();
	const uint8_t *mask_px = mask.ptr();
	uint8_t *px = out.ptrw();

	for (int y = 0; y < height; y++) {
		const int my = mapped_index(same_size, y, mask_height, height);
		const int64_t row_offset = static_cast<int64_t>(y) * width * 4;
		const int64_t mask_row_offset = static_cast<int64_t>(my) * mask_width * 4;
		for (int x = 0; x < width; x++) {
			const int mx = mapped_index(same_size, x, mask_width, width);
			const int64_t mi = mask_row_offset + static_cast<int64_t>(mx) * 4;
			if (mi < 0 || mi + 3 >= mask_len) {
				continue;
			}
			const float mask_alpha = static_cast<float>(mask_px[mi + 3]) / 255.0f;
			const float mask_weight = use_texture_color || (alpha_mask && mask_has_alpha)
					? mask_alpha
					: (static_cast<float>(mask_px[mi]) / 255.0f) * mask_alpha;
			const float weight = mask_weight * opacity;
			if (weight <= 0.0f) {
				continue;
			}
			const float sr = use_texture_color ? static_cast<float>(mask_px[mi]) / 255.0f : r;
			const float sg = use_texture_color ? static_cast<float>(mask_px[mi + 1]) / 255.0f : g;
			const float sb = use_texture_color ? static_cast<float>(mask_px[mi + 2]) / 255.0f : b;
			const int64_t pi = row_offset + static_cast<int64_t>(x) * 4;
			if (pi < 0 || pi + 2 >= pixel_len) {
				continue;
			}
			px[pi] = to_byte(blend_channel(static_cast<float>(px[pi]) / 255.0f, sr, weight, blend_op));
			px[pi + 1] = to_byte(blend_channel(static_cast<float>(px[pi + 1]) / 255.0f, sg, weight, blend_op));
			px[pi + 2] = to_byte(blend_channel(static_cast<float>(px[pi + 2]) / 255.0f, sb, weight, blend_op));
		}
	}
	return out;
}

} // namespace

Array composite_tint_layers_batch(const Array &p_specs) {
	Array out;
	out.resize(p_specs.size());
	for (int i = 0; i < p_specs.size(); i++) {
		out[i] = composite_layer(Dictionary(p_specs[i]));
	}
	return out;
}

PackedByteArray apply_rgb_luts(const PackedByteArray &p_pixels, const PackedByteArray &p_luts) {
	if (p_luts.size() != 768 || p_pixels.size() % 4 != 0) {
		return PackedByteArray();
	}
	PackedByteArray out = p_pixels;
	const uint8_t *luts = p_luts.ptr();
	uint8_t *px = out.ptrw();
	for (int64_t i = 0; i < out.size(); i += 4) {
		px[i] = luts[px[i]];
		px[i + 1] = luts[256 + px[i + 1]];
		px[i + 2] = luts[512 + px[i + 2]];
	}
	return out;
}

} // namespace GardenBaker
