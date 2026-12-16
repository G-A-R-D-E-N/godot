/**************************************************************************/
/*  baker_gpu_pipelines.cpp                                               */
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

#include "baker_gpu_pipelines.h"

#ifdef RD_ENABLED
#include "shaders/bc1_bc3_encode.glsl.gen.h"
#include "shaders/bc7_mode6_mode1.glsl.gen.h"
#include "shaders/bc_rdo_tile_match.glsl.gen.h"
#include "shaders/bc_rgtc_encode.glsl.gen.h"
#include "shaders/height_fft_row.glsl.gen.h"
#include "shaders/height_poisson_solve.glsl.gen.h"
#include "shaders/height_slope_pack.glsl.gen.h"
#include "shaders/mip_downsample.glsl.gen.h"
#include "shaders/mip_finalize.glsl.gen.h"

#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_device_binds.h"
#endif

namespace GardenBaker {

bool BakerGpuPipelines::compile_one(RenderingDevice *p_rd, BakerShaderId p_id, const char *p_glsl, const char *p_label) {
#ifdef RD_ENABLED
	if (p_rd == nullptr) {
		return false;
	}
	Ref<RDShaderFile> shader_file;
	shader_file.instantiate();
	if (shader_file->parse_versions_from_text(p_glsl) != OK) {
		shader_file->print_errors(p_label);
		return false;
	}
	RID shader_rid = p_rd->shader_create_from_spirv(shader_file->get_spirv_stages());
	if (shader_rid.is_null()) {
		return false;
	}
	RID pipe_rid = p_rd->compute_pipeline_create(shader_rid);
	if (pipe_rid.is_null()) {
		p_rd->free_rid(shader_rid);
		return false;
	}
	entries[p_id].shader = shader_rid;
	entries[p_id].pipeline = pipe_rid;
	return true;
#else
	(void)p_rd;
	(void)p_id;
	(void)p_glsl;
	(void)p_label;
	return false;
#endif
}

int BakerGpuPipelines::compile_available(RenderingDevice *p_rd) {
#ifdef RD_ENABLED
	struct Spec {
		BakerShaderId id;
		const char *glsl;
		const char *label;
	};
	const Spec specs[SHADER_MAX] = {
		{ SHADER_MIP_DOWNSAMPLE, mip_downsample_shader_glsl, "garden_baker_mip_downsample" },
		{ SHADER_MIP_FINALIZE, mip_finalize_shader_glsl, "garden_baker_mip_finalize" },
		{ SHADER_BC1_BC3_ENCODE, bc1_bc3_encode_shader_glsl, "garden_baker_bc1_bc3" },
		{ SHADER_BC_RGTC_ENCODE, bc_rgtc_encode_shader_glsl, "garden_baker_bc_rgtc" },
		{ SHADER_BC7_MODE6_MODE1, bc7_mode6_mode1_shader_glsl, "garden_baker_bc7" },
		{ SHADER_BC_RDO_TILE_MATCH, bc_rdo_tile_match_shader_glsl, "garden_baker_bc_rdo" },
		{ SHADER_HEIGHT_SLOPE_PACK, height_slope_pack_shader_glsl, "garden_baker_height_slope_pack" },
		{ SHADER_HEIGHT_FFT_ROW, height_fft_row_shader_glsl, "garden_baker_height_fft_row" },
		{ SHADER_HEIGHT_POISSON_SOLVE, height_poisson_solve_shader_glsl, "garden_baker_height_poisson_solve" },
	};
	const bool height_ok = p_rd != nullptr && p_rd->limit_get(RenderingDevice::LIMIT_MAX_COMPUTE_WORKGROUP_INVOCATIONS) >= 256 &&
			p_rd->limit_get(RenderingDevice::LIMIT_MAX_COMPUTE_WORKGROUP_SIZE_X) >= 256 &&
			p_rd->limit_get(RenderingDevice::LIMIT_MAX_COMPUTE_WORKGROUP_SIZE_Y) >= 16;
	int ready = 0;
	for (int i = 0; i < SHADER_MAX; i++) {
		if (!height_ok && (specs[i].id == SHADER_HEIGHT_FFT_ROW || specs[i].id == SHADER_HEIGHT_POISSON_SOLVE)) {
			continue;
		}
		if (compile_one(p_rd, specs[i].id, specs[i].glsl, specs[i].label)) {
			ready++;
		}
	}
	return ready;
#else
	(void)p_rd;
	return 0;
#endif
}

void BakerGpuPipelines::release_all(RenderingDevice *p_rd) {
#ifdef RD_ENABLED
	if (p_rd != nullptr) {
		for (int i = 0; i < SHADER_MAX; i++) {
			if (entries[i].pipeline.is_valid()) {
				p_rd->free_rid(entries[i].pipeline);
				entries[i].pipeline = RID();
			}
			if (entries[i].shader.is_valid()) {
				p_rd->free_rid(entries[i].shader);
				entries[i].shader = RID();
			}
		}
	}
#else
	(void)p_rd;
#endif
}

} // namespace GardenBaker
