/**************************************************************************/
/*  media_dispatch_bounds.h                                               */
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

#include "core/math/math_funcs.h"
#include "core/math/vector2i.h"

#include <cstdint>

struct MediaGroupRect {
	uint32_t gx0 = 0;
	uint32_t gy0 = 0;
	uint32_t gxc = 0;
	uint32_t gyc = 0;

	bool is_empty() const {
		return gxc == 0 || gyc == 0;
	}

	static MediaGroupRect from_pixels(int p_x0, int p_y0, int p_x1, int p_y1, Size2i p_size) {
		MediaGroupRect r;
		int x0 = CLAMP(p_x0, 0, p_size.x);
		int y0 = CLAMP(p_y0, 0, p_size.y);
		int x1 = CLAMP(p_x1, 0, p_size.x);
		int y1 = CLAMP(p_y1, 0, p_size.y);
		if (x1 <= x0 || y1 <= y0) {
			return r;
		}
		r.gx0 = uint32_t(x0) / 8u;
		r.gy0 = uint32_t(y0) / 8u;
		r.gxc = Math::division_round_up(uint32_t(x1), 8u) - r.gx0;
		r.gyc = Math::division_round_up(uint32_t(y1), 8u) - r.gy0;
		return r;
	}

	static MediaGroupRect from_uv_rect(const float p_rect[4], Size2i p_size, int p_pad_px) {
		return from_pixels(
				int(Math::floor(p_rect[0] * float(p_size.x))) - p_pad_px,
				int(Math::floor(p_rect[1] * float(p_size.y))) - p_pad_px,
				int(Math::ceil(p_rect[2] * float(p_size.x))) + p_pad_px,
				int(Math::ceil(p_rect[3] * float(p_size.y))) + p_pad_px,
				p_size);
	}

	MediaGroupRect to_low_res(uint32_t p_downscale, uint32_t p_low_offset, Size2i p_low_size) const {
		if (is_empty() || p_downscale == 0u) {
			return MediaGroupRect();
		}
		int ds = int(p_downscale);
		int lo = int(p_low_offset);
		return from_pixels(
				(int(gx0 * 8u) - lo - ds) / ds,
				(int(gy0 * 8u) - lo - ds) / ds,
				(int((gx0 + gxc) * 8u) - lo) / ds + 2,
				(int((gy0 + gyc) * 8u) - lo) / ds + 2,
				p_low_size);
	}
};
