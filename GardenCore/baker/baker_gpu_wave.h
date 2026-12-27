/**************************************************************************/
/*  baker_gpu_wave.h                                                      */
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

#include "baker_gpu_pipelines.h"
#include "baker_types.h"

class RenderingDevice;

namespace GardenBaker {

// Vulkan 1.0 guaranteed minimum maxStorageBufferRange (128 MiB) ensures every single SSBO
// descriptor is valid on all compliant devices without requiring shader64BitIndexing.
constexpr uint64_t kMaxSingleBufferBytes = 128ull * 1024ull * 1024ull;

inline uint64_t align_up_16_u64(uint64_t p_v) {
	return (p_v + 15ull) & ~15ull;
}

inline uint32_t align_up_16_u32(uint32_t p_v) {
	return (p_v + 15u) & ~15u;
}

inline BakerShaderId format_to_bc_shader(BakeFormat p_format) {
	if (p_format == FORMAT_BC1 || p_format == FORMAT_BC2 || p_format == FORMAT_BC3) {
		return SHADER_BC1_BC3_ENCODE;
	}
	if (p_format == FORMAT_BC4 || p_format == FORMAT_BC5) {
		return SHADER_BC_RGTC_ENCODE;
	}
	if (p_format == FORMAT_BC7) {
		return SHADER_BC7_MODE6_MODE1;
	}
	return SHADER_MAX;
}

enum ArenaUniformMask : uint32_t {
	USET_DS_PING_TO_PONG = 1u << 0,
	USET_DS_PONG_TO_PING = 1u << 1,
	USET_FIN_PING = 1u << 2,
	USET_FIN_PONG = 1u << 3,
	USET_BC1_BC3 = 1u << 4,
	USET_BC_RGTC = 1u << 5,
	USET_BC7 = 1u << 6,
	USET_BC_RDO = 1u << 7,
	USET_FFT_SLOPE = 1u << 8,
	USET_FFT_PING_TO_PONG = 1u << 9,
	USET_FFT_PONG_TO_PING = 1u << 10,
	USET_FFT_PING_TO_OUT = 1u << 11,
	USET_FFT_POISSON = 1u << 12,
};

struct HeightFftPushConstants {
	uint32_t src_w = 0;
	uint32_t src_h = 0;
	uint32_t dst_w = 0;
	uint32_t dst_h = 0;
	uint32_t flags = 0;
	uint32_t factor = 1;
	uint32_t src_offset_u32 = 0;
	uint32_t dst_offset_u32 = 0;
	uint32_t energy_offset_u32 = 0;
	float d_inv = 1.0f;
	float two_pi_sq_sig2 = 0.0f;
	float out_scale = 1.0f;
};
static_assert(sizeof(HeightFftPushConstants) == 48, "HeightFftPushConstants must be 48 bytes");

struct ArenaRequest {
	uint32_t ping_bytes = 0;
	uint32_t pong_bytes = 0;
	uint32_t nlen_bytes = 0;
	uint32_t rgba8_bytes = 0;
	uint32_t bc_out_bytes = 0;
	uint32_t bc_rdo_bytes = 0;
};

struct PreparedGpuJob {
	int original_index = -1;
	int32_t job_id = 0;
	int width = 0;
	int height = 0;
	int mip_count = 1;
	BakeFormat format = FORMAT_BC7;
	uint32_t mip_flags = MIP_FLAG_NONE;
	float rdo_lambda = 0.0f;
	bool gpu_mip_gen = false;
	bool use_rdo = false;
	bool skip_top_level_encode = false;
	bool valid = false;

	Vector<float> mip0_rgba;
	Vector<uint8_t> rgba8_chain;

	uint32_t total_ping_texels = 0;
	uint32_t total_pong_texels = 0;
	uint32_t total_rgba8_texels = 0;
	uint32_t total_bc_bytes = 0;
};

struct PreparedFftJob {
	int original_index = -1;
	int32_t job_id = 0;
	int src_w = 0;
	int src_h = 0;
	int dst_w = 0;
	int dst_h = 0;
	int factor = 1;
	uint32_t energy_wgs = 0;
	bool valid = false;
};

struct PreparedBatch {
	const Vector<BakeJob> *jobs = nullptr;
	Vector<BakeJobResult> *results = nullptr;
	Vector<PreparedGpuJob> prepared;
	Vector<PreparedFftJob> prepared_fft;
	const BakeJob *jobs_ptr = nullptr;
	BakeJobResult *results_ptr = nullptr;
	PreparedGpuJob *prepared_ptr = nullptr;
	PreparedFftJob *prepared_fft_ptr = nullptr;
	int window_start = 0;
	uint32_t ready_shader_mask = 0;
	uint64_t budget_bytes = 0;
};

struct GpuArena {
	RID mip_ping_buf;
	RID mip_pong_buf;
	RID nlen_buf;
	RID rgba8_chain_buf;
	RID bc_out_buf;
	RID bc_rdo_buf;

	uint32_t mip_ping_bytes = 0;
	uint32_t mip_pong_bytes = 0;
	uint32_t nlen_bytes = 0;
	uint32_t rgba8_chain_bytes = 0;
	uint32_t bc_out_bytes = 0;
	uint32_t bc_rdo_bytes = 0;

	RID ds_ping_to_pong_set;
	RID ds_pong_to_ping_set;
	RID fin_ping_set;
	RID fin_pong_set;
	RID bc1_bc3_set;
	RID bc_rgtc_set;
	RID bc7_set;
	RID bc_rdo_set;
	RID fft_slope_set;
	RID fft_ping_to_pong_set;
	RID fft_pong_to_ping_set;
	RID fft_ping_to_out_set;
	RID fft_poisson_set;

	void release_uniform_sets(RenderingDevice *p_rd);
	void release_all(RenderingDevice *p_rd);
	void trim_to_budget(RenderingDevice *p_rd, uint64_t p_budget_bytes);
	bool ensure_capacity(RenderingDevice *p_rd, const ArenaRequest &p_req, uint64_t p_budget_bytes);
	bool ensure_fft_uniform_sets(RenderingDevice *p_rd, const BakerGpuPipelines &p_pipelines, uint32_t p_needed_mask);
	bool ensure_uniform_sets(RenderingDevice *p_rd, const BakerGpuPipelines &p_pipelines, uint32_t p_needed_mask);
};

struct WaveExecParams {
	PreparedBatch *batch = nullptr;
	const Vector<int> *wave_indices = nullptr;
	uint64_t budget_bytes = 0;
	bool is_rdo_wave = false;
	Vector<BakeJobResult> *results = nullptr;
};

bool execute_gpu_wave(
		RenderingDevice *p_rd,
		const BakerGpuPipelines &p_pipelines,
		GpuArena &r_arena,
		const WaveExecParams &p_params);

bool execute_gpu_fft_wave(
		RenderingDevice *p_rd,
		const BakerGpuPipelines &p_pipelines,
		GpuArena &r_arena,
		const WaveExecParams &p_params);

} // namespace GardenBaker
