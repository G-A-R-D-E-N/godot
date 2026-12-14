/**************************************************************************/
/*  baker_gpu_backend.h                                                   */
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

#include "baker_cpu_backend.h"
#include "baker_types.h"

#include "core/os/mutex.h"
#include "core/templates/rid.h"

class RenderingContextDriver;
class RenderingDevice;

namespace GardenBaker {

enum BakerShaderId : int {
	SHADER_MIP_ASSEMBLE = 0,
	SHADER_MIP_DOWNSAMPLE,
	SHADER_MIP_DILATE_RGB,
	SHADER_MIP_ALPHA_COVERAGE,
	SHADER_MIP_SPECULAR_AA,
	SHADER_MIP_FINALIZE,
	SHADER_NH_SLOPE_DOWNSAMPLE,
	SHADER_FFT_1D_RADIX2,
	SHADER_NH_POISSON_SPECTRAL,
	SHADER_NH_CLIP_ENCODE,
	SHADER_BC1_BC3_ENCODE,
	SHADER_BC_RGTC_ENCODE,
	SHADER_BC7_MODE6_MODE1,
	SHADER_BC_RDO_TILE_MATCH,
	SHADER_MAX,
};

struct BakerPipelineEntry {
	RID shader;
	RID pipeline;
};

class BakerGpuBackend : public IBakerBackend {
	mutable Mutex gpu_mutex;
	RenderingContextDriver *rcd = nullptr;
	RenderingDevice *rd = nullptr;
	BakerPipelineEntry pipelines[SHADER_MAX];
	BakerCpuBackend cpu_fallback;
	String device_name;
	int vram_budget_mb = 512;
	bool initialized = false;

	bool compile_all_shaders();
	bool compile_shader(BakerShaderId p_id, const char *p_glsl_source, const char *p_label);
	void release_resources();

	bool encode_mip_gpu(const uint8_t *p_rgba8, int p_w, int p_h, BakeFormat p_format, float p_rdo_lambda, Vector<uint8_t> &r_out);
	bool run_pack_texture_gpu(const PackTextureJob &p_job, BakeJobResult &r_res);
	bool run_linear_mips_gpu(const LinearMipsTailJob &p_job, BakeJobResult &r_res);

public:
	BakerGpuBackend() = default;
	~BakerGpuBackend() override;

	// Attempts to create a local Vulkan RenderingDevice and compile compute shaders.
	// Returns false cleanly when unavailable or when GARDEN_BAKER_CPU=1 is set.
	bool initialize();
	void shutdown();

	BackendType get_backend_type() const override { return BACKEND_VULKAN_COMPUTE; }
	String get_backend_name() const override;
	bool is_gpu_backend() const override { return initialized; }

	void set_vram_budget_mb(int p_budget_mb) override;
	int get_vram_budget_mb() const override { return vram_budget_mb; }

	Error execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) override;
};

} // namespace GardenBaker
