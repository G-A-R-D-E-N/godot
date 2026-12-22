/**************************************************************************/
/*  compat_image_internal.h                                               */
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

#include "core/io/image.h"

#include <cstdint>

namespace GardenImageCompat {

struct ImageConstView {
	const uint8_t *data = nullptr;
	int width = 0;
	int height = 0;
	int channels = 0;
};

struct ImageMutView {
	uint8_t *data = nullptr;
	int width = 0;
	int height = 0;
	int channels = 0;
};

uint64_t format_level_bytes(int p_w, int p_h, Image::Format p_fmt);
uint64_t format_total_bytes(int p_w, int p_h, bool p_mipmaps, Image::Format p_fmt);
int compute_mip_count(int p_w, int p_h);
int get_u8_channel_count(Image::Format p_fmt);
uint8_t clamp_u8_round(float p_v);
uint16_t clamp_u16_round(float p_v);

bool decode_bc_block(Image::Format p_fmt, const uint8_t *p_src, uint8_t r_tile[64]);
void resample_u8_level(const ImageConstView &p_src, const ImageMutView &p_dst, Image::Interpolation p_interp);
void box_downsample_u8(const ImageConstView &p_src, const ImageMutView &p_dst, bool p_renormalize);

} // namespace GardenImageCompat
