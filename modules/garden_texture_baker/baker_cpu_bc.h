/**************************************************************************/
/*  baker_cpu_bc.h                                                        */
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

namespace GardenBaker {

// Encodes a single RGBA8 mip level into the requested BakeFormat (BC1..BC7, R16, RGBA8, R32F).
void encode_mip_rgba8(const uint8_t *p_rgba8, int p_width, int p_height, BakeFormat p_format, float p_rdo_lambda, Vector<uint8_t> &r_out);

// Encodes a single-channel normalized [0, 1] float image directly to BC4 (with optional RDO).
void encode_bc4_from_float(const float *p_values, int p_width, int p_height, float p_rdo_lambda, Vector<uint8_t> &r_out);

// Decoders for verification and RDO block SSE evaluation.
void decode_bc1_block(const uint8_t p_block[8], uint8_t r_rgba[64]);
void decode_bc3_block(const uint8_t p_block[16], uint8_t r_rgba[64]);
void decode_bc4_block(const uint8_t p_block[8], uint8_t r_chan[16]);
void decode_bc7_block(const uint8_t p_block[16], uint8_t r_rgba[64]);

} // namespace GardenBaker
