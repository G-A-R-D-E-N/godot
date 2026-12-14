/**************************************************************************/
/*  baker_cpu_mip.h                                                       */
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

struct MipLevelRGBAF {
	int width = 0;
	int height = 0;
	Vector<float> rgba; // width * height * 4
};

struct MipPyramid {
	Vector<MipLevelRGBAF> levels;
	Vector<Vector<float>> normal_lengths; // Populated when MIP_FLAG_NORMAL is set.
};

float srgb_to_linear(float p_srgb);
float linear_to_srgb(float p_linear);
uint8_t quantize_unorm8(float p_val);

void assemble_pack_mip0(const PackTextureJob &p_job, MipLevelRGBAF &r_mip0);
void build_mip_pyramid(const MipLevelRGBAF &p_mip0, uint32_t p_mip_flags, float p_alpha_coverage_threshold, MipPyramid &r_pyramid);
void apply_toksvig_specular_aa(MipPyramid &r_roughness_pyramid, const Vector<uint8_t> &p_normal_rgba8, int p_normal_w, int p_normal_h, float p_var_scale = 1.0f, float p_max_var = 0.15f);
void finalize_mip_to_rgba8(const MipLevelRGBAF &p_level, uint32_t p_mip_flags, Vector<uint8_t> &r_rgba8);

void rebuild_linear_mips_tail_rgba8(const LinearMipsTailJob &p_job, Vector<Vector<uint8_t>> &r_mip_rgba8);

} // namespace GardenBaker
