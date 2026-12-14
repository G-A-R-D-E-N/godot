/**************************************************************************/
/*  baker_cpu_bc_internal.h                                               */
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

#include "baker_types.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace GardenBaker {

inline uint8_t bc_clamp_round_u8(float p_v) {
	const float c = p_v < 0.0f ? 0.0f : (p_v > 255.0f ? 255.0f : p_v);
	return static_cast<uint8_t>(std::floor(c + 0.5f));
}

inline void bc_extract_block_rgba8(const uint8_t *p_img, int p_w, int p_h, int p_bx, int p_by, uint8_t r_block[64]) {
	for (int py = 0; py < 4; py++) {
		const int sy = std::min(p_h - 1, p_by * 4 + py);
		for (int px = 0; px < 4; px++) {
			const int sx = std::min(p_w - 1, p_bx * 4 + px);
			const int src = (sy * p_w + sx) * 4;
			const int dst = (py * 4 + px) * 4;
			r_block[dst + 0] = p_img[src + 0];
			r_block[dst + 1] = p_img[src + 1];
			r_block[dst + 2] = p_img[src + 2];
			r_block[dst + 3] = p_img[src + 3];
		}
	}
}

float encode_bc4_block(const float p_vals[16], uint8_t r_out[8]);
void encode_bc1_color_block(const uint8_t p_rgba[64], uint8_t r_out[8]);
void encode_bc2_block(const uint8_t p_rgba[64], uint8_t r_out[16]);
void encode_bc3_block(const uint8_t p_rgba[64], uint8_t r_out[16]);
float encode_bc7_block(const uint8_t p_rgba[64], uint8_t r_out[16]);
void decode_bc1_block(const uint8_t p_block[8], uint8_t r_rgba[64]);
void decode_bc3_block(const uint8_t p_block[16], uint8_t r_rgba[64]);
void decode_bc4_block(const uint8_t p_block[8], uint8_t r_chan[16]);
void decode_bc7_block(const uint8_t p_block[16], uint8_t r_rgba[64]);

} // namespace GardenBaker
