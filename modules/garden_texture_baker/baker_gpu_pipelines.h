/**************************************************************************/
/*  baker_gpu_pipelines.h                                                 */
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

#include "core/templates/rid.h"

class RenderingDevice;

namespace GardenBaker {

enum BakerShaderId : int {
	SHADER_MIP_DOWNSAMPLE = 0,
	SHADER_MIP_FINALIZE,
	SHADER_BC1_BC3_ENCODE,
	SHADER_BC_RGTC_ENCODE,
	SHADER_BC7_MODE6_MODE1,
	SHADER_BC_RDO_TILE_MATCH,
	SHADER_HEIGHT_SLOPE_PACK,
	SHADER_HEIGHT_FFT_ROW,
	SHADER_HEIGHT_POISSON_SOLVE,
	SHADER_MAX,
};

struct BakerPipelineEntry {
	RID shader;
	RID pipeline;

	bool is_ready() const { return shader.is_valid() && pipeline.is_valid(); }
};

class BakerGpuPipelines {
	BakerPipelineEntry entries[SHADER_MAX];

	bool compile_one(RenderingDevice *p_rd, BakerShaderId p_id, const char *p_glsl, const char *p_label);

public:
	// Compiles each pipeline independently; returns count of ready pipelines (graceful per-pipeline degradation).
	int compile_available(RenderingDevice *p_rd);
	void release_all(RenderingDevice *p_rd);

	const BakerPipelineEntry &get(BakerShaderId p_id) const { return entries[p_id]; }
	bool is_ready(BakerShaderId p_id) const { return entries[p_id].is_ready(); }
};

} // namespace GardenBaker
