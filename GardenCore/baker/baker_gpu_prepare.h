/**************************************************************************/
/*  baker_gpu_prepare.h                                                   */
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

#include "baker_gpu_wave.h"

namespace GardenBaker {

inline bool shader_mask_has(uint32_t p_mask, BakerShaderId p_id) {
	return p_id < SHADER_MAX && ((p_mask & (1u << static_cast<uint32_t>(p_id))) != 0u);
}

void prepare_pack_texture_item(const PreparedBatch &p_batch, int p_idx, BakeJobResult &r_res, PreparedGpuJob &r_prep);
void prepare_linear_mips_item(const PreparedBatch &p_batch, int p_idx, BakeJobResult &r_res, PreparedGpuJob &r_prep);
void prepare_encode_rgba8_mips_item(const PreparedBatch &p_batch, int p_idx, BakeJobResult &r_res, PreparedGpuJob &r_prep);
void prepare_normal_to_height_item(const PreparedBatch &p_batch, int p_idx, BakeJobResult &r_res, PreparedFftJob &r_prep);

} // namespace GardenBaker
