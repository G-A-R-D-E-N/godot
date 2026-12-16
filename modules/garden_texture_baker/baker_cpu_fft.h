/**************************************************************************/
/*  baker_cpu_fft.h                                                       */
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

struct NormalHeightSolveOutput {
	int width = 0;
	int height = 0;
	Vector<float> normalized_heights; // [0, 1] encoded heights (or 0 when scale <= 0)
	Vector<float> raw_heights; // Mean-subtracted raw FP32 heights
	float scale = 0.0f;
	float reference_offset = 0.5f;
	float slope_residual = 0.0f;
};

void compute_normal_height_dims(int p_src_w, int p_src_h, int p_max_side, int &r_w, int &r_h, int &r_factor);
Error finalize_raw_heights_cpu(const float *p_raw_heights, int p_w, int p_h, float p_slope_residual, float p_clip_tail, NormalHeightSolveOutput &r_out);
Error solve_normal_to_height_cpu(const NormalToHeightJob &p_job, NormalHeightSolveOutput &r_out);
void encode_heights_to_r16(const Vector<float> &p_norm_heights, Vector<uint8_t> &r_out);
void encode_heights_to_r32f(const Vector<float> &p_raw_heights, Vector<uint8_t> &r_out);

} // namespace GardenBaker
