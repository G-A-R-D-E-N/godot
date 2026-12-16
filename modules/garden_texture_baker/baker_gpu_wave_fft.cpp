/**************************************************************************/
/*  baker_gpu_wave_fft.cpp                                                */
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

#include "baker_gpu_wave.h"

#include "baker_cpu_bc.h"
#include "baker_cpu_fft.h"

#include "core/object/worker_thread_pool.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifdef RD_ENABLED
#include "servers/rendering/rendering_device.h"
#endif

namespace GardenBaker {

namespace {

#ifdef RD_ENABLED

struct FftWaveJobLayout {
	int prepared_idx = -1;
	uint32_t rgba_base = 0;
	uint32_t complex_base = 0;
	uint32_t energy_base = 0;
	uint32_t wg_x = 0;
	uint32_t wg_y = 0;
};

struct FftWavePlan {
	Vector<FftWaveJobLayout> jobs;
	ArenaRequest req;
	uint32_t total_out_bytes = 0;
	uint32_t total_energy_bytes = 0;
};

bool build_fft_wave_plan(const WaveExecParams &p_params, FftWavePlan &r_plan) {
	const PreparedBatch &batch = *p_params.batch;
	const Vector<int> &indices = *p_params.wave_indices;
	const int wave_count = static_cast<int>(indices.size());
	r_plan.jobs.resize(wave_count);

	uint64_t rgba_texels = 0;
	uint64_t dst_texels = 0;
	uint64_t energy_wgs = 0;

	for (int w = 0; w < wave_count; w++) {
		const int prep_idx = indices[w];
		const PreparedFftJob &job = batch.prepared_fft_ptr[prep_idx];
		if (!job.valid) {
			return false;
		}
		FftWaveJobLayout &lay = r_plan.jobs.write[w];
		lay.prepared_idx = prep_idx;
		lay.rgba_base = static_cast<uint32_t>(rgba_texels);
		lay.complex_base = static_cast<uint32_t>(dst_texels);
		lay.energy_base = static_cast<uint32_t>(energy_wgs);
		lay.wg_x = (static_cast<uint32_t>(job.dst_w) + 15u) / 16u;
		lay.wg_y = (static_cast<uint32_t>(job.dst_h) + 15u) / 16u;

		rgba_texels += static_cast<uint64_t>(job.src_w) * static_cast<uint64_t>(job.src_h);
		dst_texels += static_cast<uint64_t>(job.dst_w) * static_cast<uint64_t>(job.dst_h);
		energy_wgs += static_cast<uint64_t>(job.energy_wgs);
	}

	const uint64_t rgba_b = rgba_texels * 4ull;
	const uint64_t complex_b = dst_texels * 8ull;
	const uint64_t out_b = dst_texels * 4ull;
	const uint64_t energy_b = energy_wgs * 8ull;
	if (rgba_b == 0 || complex_b == 0 || energy_b == 0 ||
			rgba_b > kMaxSingleBufferBytes || complex_b > kMaxSingleBufferBytes ||
			out_b > kMaxSingleBufferBytes || energy_b > kMaxSingleBufferBytes) {
		return false;
	}
	r_plan.req.rgba8_bytes = static_cast<uint32_t>(rgba_b);
	r_plan.req.ping_bytes = static_cast<uint32_t>(complex_b);
	r_plan.req.pong_bytes = static_cast<uint32_t>(complex_b);
	r_plan.req.nlen_bytes = static_cast<uint32_t>(energy_b);
	r_plan.req.bc_out_bytes = static_cast<uint32_t>(out_b);
	r_plan.req.bc_rdo_bytes = 0u;
	r_plan.total_out_bytes = static_cast<uint32_t>(out_b);
	r_plan.total_energy_bytes = static_cast<uint32_t>(energy_b);
	return true;
}

bool upload_fft_wave_inputs(RenderingDevice *p_rd, const GpuArena &p_arena, const PreparedBatch &p_batch, const FftWavePlan &p_plan) {
	for (int w = 0; w < p_plan.jobs.size(); w++) {
		const FftWaveJobLayout &lay = p_plan.jobs[w];
		const PreparedFftJob &job = p_batch.prepared_fft_ptr[lay.prepared_idx];
		const NormalToHeightJob &nh = p_batch.jobs_ptr[job.original_index].normal_height;
		const uint64_t bytes = static_cast<uint64_t>(job.src_w) * static_cast<uint64_t>(job.src_h) * 4ull;
		const uint64_t dst_off = static_cast<uint64_t>(lay.rgba_base) * 4ull;
		if (static_cast<uint64_t>(nh.normal_pixels.size()) < bytes || dst_off + bytes > p_arena.rgba8_chain_bytes) {
			return false;
		}
		if (p_rd->buffer_update(p_arena.rgba8_chain_buf, static_cast<uint32_t>(dst_off), static_cast<uint32_t>(bytes), nh.normal_pixels.ptr()) != OK) {
			return false;
		}
	}
	return true;
}

struct FftRowStage {
	RID uniform_set;
	uint32_t flags = 0u;
	bool transposed_input = false;
	bool scale_inv_n = false;
};

void record_fft_row_stage(RenderingDevice *p_rd, RenderingDevice::ComputeListID p_cl,
		const PreparedBatch &p_batch, const FftWavePlan &p_plan, const FftRowStage &p_stage) {
	p_rd->compute_list_bind_uniform_set(p_cl, p_stage.uniform_set, 0);
	for (int w = 0; w < p_plan.jobs.size(); w++) {
		const FftWaveJobLayout &lay = p_plan.jobs[w];
		const PreparedFftJob &job = p_batch.prepared_fft_ptr[lay.prepared_idx];
		HeightFftPushConstants pc;
		pc.dst_w = static_cast<uint32_t>(p_stage.transposed_input ? job.dst_h : job.dst_w);
		pc.dst_h = static_cast<uint32_t>(p_stage.transposed_input ? job.dst_w : job.dst_h);
		pc.flags = p_stage.flags;
		pc.src_offset_u32 = lay.complex_base;
		pc.dst_offset_u32 = lay.complex_base;
		pc.out_scale = p_stage.scale_inv_n
				? (1.0f / static_cast<float>(static_cast<uint64_t>(job.dst_w) * static_cast<uint64_t>(job.dst_h)))
				: 1.0f;
		p_rd->compute_list_set_push_constant(p_cl, &pc, sizeof(pc));
		p_rd->compute_list_dispatch(p_cl, pc.dst_h, 1u, 1u);
	}
}

void record_fft_wave_dispatches(RenderingDevice *p_rd, RenderingDevice::ComputeListID p_cl,
		const BakerGpuPipelines &p_pipelines, const GpuArena &p_arena, const PreparedBatch &p_batch, const FftWavePlan &p_plan) {
	constexpr double kPi = 3.14159265358979323846;

	// Pass 1: staggered slope pack (rgba8 -> ping).
	p_rd->compute_list_bind_compute_pipeline(p_cl, p_pipelines.get(SHADER_HEIGHT_SLOPE_PACK).pipeline);
	p_rd->compute_list_bind_uniform_set(p_cl, p_arena.fft_slope_set, 0);
	for (int w = 0; w < p_plan.jobs.size(); w++) {
		const FftWaveJobLayout &lay = p_plan.jobs[w];
		const PreparedFftJob &job = p_batch.prepared_fft_ptr[lay.prepared_idx];
		const NormalToHeightJob &nh = p_batch.jobs_ptr[job.original_index].normal_height;
		HeightFftPushConstants pc;
		pc.src_w = static_cast<uint32_t>(job.src_w);
		pc.src_h = static_cast<uint32_t>(job.src_h);
		pc.dst_w = static_cast<uint32_t>(job.dst_w);
		pc.dst_h = static_cast<uint32_t>(job.dst_h);
		pc.flags = nh.green_down ? 1u : 0u;
		pc.factor = static_cast<uint32_t>(job.factor);
		pc.src_offset_u32 = lay.rgba_base;
		pc.dst_offset_u32 = lay.complex_base;
		p_rd->compute_list_set_push_constant(p_cl, &pc, sizeof(pc));
		p_rd->compute_list_dispatch(p_cl, (pc.dst_w + 7u) / 8u, (pc.dst_h + 7u) / 8u, 1u);
	}
	p_rd->compute_list_add_barrier(p_cl);

	// Passes 2 & 3: forward 2D FFT (ping -> pong transposed -> ping transposed).
	p_rd->compute_list_bind_compute_pipeline(p_cl, p_pipelines.get(SHADER_HEIGHT_FFT_ROW).pipeline);
	record_fft_row_stage(p_rd, p_cl, p_batch, p_plan, { p_arena.fft_ping_to_pong_set, 2u, false, false });
	p_rd->compute_list_add_barrier(p_cl);
	record_fft_row_stage(p_rd, p_cl, p_batch, p_plan, { p_arena.fft_pong_to_ping_set, 0u, true, false });
	p_rd->compute_list_add_barrier(p_cl);

	// Pass 4: Poisson spectrum solve + workgroup energy reduction (ping -> pong, nlen).
	p_rd->compute_list_bind_compute_pipeline(p_cl, p_pipelines.get(SHADER_HEIGHT_POISSON_SOLVE).pipeline);
	p_rd->compute_list_bind_uniform_set(p_cl, p_arena.fft_poisson_set, 0);
	for (int w = 0; w < p_plan.jobs.size(); w++) {
		const FftWaveJobLayout &lay = p_plan.jobs[w];
		const PreparedFftJob &job = p_batch.prepared_fft_ptr[lay.prepared_idx];
		const NormalToHeightJob &nh = p_batch.jobs_ptr[job.original_index].normal_height;
		const double d_inv = static_cast<double>(std::max(job.dst_w, job.dst_h));
		const double sig = nh.low_cut_fraction > 0.0f ? static_cast<double>(nh.low_cut_fraction) * d_inv : 0.0;
		HeightFftPushConstants pc;
		pc.dst_w = static_cast<uint32_t>(job.dst_w);
		pc.dst_h = static_cast<uint32_t>(job.dst_h);
		pc.flags = nh.low_cut_fraction > 0.0f ? 1u : 0u;
		pc.src_offset_u32 = lay.complex_base;
		pc.dst_offset_u32 = lay.complex_base;
		pc.energy_offset_u32 = lay.energy_base;
		pc.d_inv = static_cast<float>(d_inv);
		pc.two_pi_sq_sig2 = static_cast<float>(2.0 * kPi * kPi * sig * sig);
		p_rd->compute_list_set_push_constant(p_cl, &pc, sizeof(pc));
		p_rd->compute_list_dispatch(p_cl, lay.wg_x, lay.wg_y, 1u);
	}
	p_rd->compute_list_add_barrier(p_cl);

	// Passes 5 & 6: inverse 2D FFT (pong -> ping transposed -> bc_out real float).
	p_rd->compute_list_bind_compute_pipeline(p_cl, p_pipelines.get(SHADER_HEIGHT_FFT_ROW).pipeline);
	record_fft_row_stage(p_rd, p_cl, p_batch, p_plan, { p_arena.fft_pong_to_ping_set, 3u, true, false });
	p_rd->compute_list_add_barrier(p_cl);
	record_fft_row_stage(p_rd, p_cl, p_batch, p_plan, { p_arena.fft_ping_to_out_set, 5u, false, true });
}

bool append_height_bytes(Vector<uint8_t> &r_dst, const Vector<uint8_t> &p_src) {
	if (p_src.is_empty()) {
		return true;
	}
	const int64_t old_sz = r_dst.size();
	if (r_dst.resize(old_sz + p_src.size()) != OK) {
		return false;
	}
	std::memcpy(r_dst.ptrw() + old_sz, p_src.ptr(), static_cast<size_t>(p_src.size()));
	return true;
}

bool downsample_height_2x2(const Vector<float> &p_src, int p_w, int p_h, Vector<float> &r_dst) {
	const int nw = std::max(1, p_w >> 1);
	const int nh = std::max(1, p_h >> 1);
	if (r_dst.resize(int64_t(nw) * int64_t(nh)) != OK) {
		return false;
	}
	const float *src = p_src.ptr();
	float *dst = r_dst.ptrw();
	for (int y = 0; y < nh; y++) {
		const int sy0 = std::min(p_h - 1, y * 2);
		const int sy1 = std::min(p_h - 1, y * 2 + 1);
		for (int x = 0; x < nw; x++) {
			const int sx0 = std::min(p_w - 1, x * 2);
			const int sx1 = std::min(p_w - 1, x * 2 + 1);
			dst[y * nw + x] = 0.25f * (src[sy0 * p_w + sx0] + src[sy0 * p_w + sx1] + src[sy1 * p_w + sx0] + src[sy1 * p_w + sx1]);
		}
	}
	return true;
}

void encode_height_result_from_solve(const NormalHeightSolveOutput &p_solve, const NormalToHeightJob &p_job, BakeJobResult &r_res) {
	r_res.width = p_solve.width;
	r_res.height = p_solve.height;
	r_res.scale = p_solve.scale;
	r_res.reference_offset = p_solve.reference_offset;
	r_res.slope_residual = p_solve.slope_residual;
	r_res.status = OK;
	r_res.data.clear();

	const double relief_texels = static_cast<double>(p_solve.scale) * static_cast<double>(std::max(p_solve.width, p_solve.height));
	if ((p_job.max_slope_residual > 0.0f && p_solve.slope_residual > p_job.max_slope_residual) ||
			(p_job.min_relief_texels > 0.0f && relief_texels < static_cast<double>(p_job.min_relief_texels))) {
		r_res.mip_count = 0;
		return;
	}

	const bool gen_mips = p_job.generate_mipmaps && (p_job.output_format == FORMAT_BC4 || p_job.output_format == FORMAT_R16);
	r_res.mip_count = gen_mips ? compute_mip_count(p_solve.width, p_solve.height) : 1;
	if (!gen_mips) {
		if (p_job.output_format == FORMAT_R32F) {
			encode_heights_to_r32f(p_solve.raw_heights, r_res.data);
		} else if (p_job.output_format == FORMAT_BC4) {
			encode_bc4_from_float(p_solve.normalized_heights.ptr(), p_solve.width, p_solve.height, p_job.rdo_lambda, r_res.data);
		} else {
			encode_heights_to_r16(p_solve.normalized_heights, r_res.data);
		}
		return;
	}

	int mw = p_solve.width;
	int mh = p_solve.height;
	Vector<float> cur = p_solve.normalized_heights;
	for (int k = 0; k < r_res.mip_count; k++) {
		Vector<uint8_t> encoded;
		if (p_job.output_format == FORMAT_BC4) {
			encode_bc4_from_float(cur.ptr(), mw, mh, p_job.rdo_lambda, encoded);
		} else {
			encode_heights_to_r16(cur, encoded);
		}
		if (encoded.size() != static_cast<int64_t>(format_mip_byte_size(mw, mh, p_job.output_format)) || !append_height_bytes(r_res.data, encoded)) {
			r_res.data.clear();
			r_res.mip_count = 0;
			r_res.status = ERR_OUT_OF_MEMORY;
			return;
		}
		if (k + 1 < r_res.mip_count) {
			Vector<float> next;
			if (!downsample_height_2x2(cur, mw, mh, next)) {
				r_res.data.clear();
				r_res.mip_count = 0;
				r_res.status = ERR_OUT_OF_MEMORY;
				return;
			}
			cur = next;
			mw = std::max(1, mw >> 1);
			mh = std::max(1, mh >> 1);
		}
	}
}

struct FftFinalizeCtx {
	const PreparedBatch *batch = nullptr;
	const FftWavePlan *plan = nullptr;
	const float *heights_ptr = nullptr;
	const float *energy_ptr = nullptr;
	BakeJobResult *results_ptr = nullptr;
};

void fft_finalize_item_cb(void *p_ud, uint32_t p_w) {
	const FftFinalizeCtx &ctx = *static_cast<const FftFinalizeCtx *>(p_ud);
	const FftWaveJobLayout &lay = ctx.plan->jobs[static_cast<int>(p_w)];
	const PreparedFftJob &job = ctx.batch->prepared_fft_ptr[lay.prepared_idx];
	const NormalToHeightJob &nh = ctx.batch->jobs_ptr[job.original_index].normal_height;

	double missed = 0.0;
	double total = 0.0;
	const float *ep = ctx.energy_ptr + static_cast<size_t>(lay.energy_base) * 2u;
	for (uint32_t k = 0; k < job.energy_wgs; k++) {
		missed += static_cast<double>(ep[k * 2u + 0u]);
		total += static_cast<double>(ep[k * 2u + 1u]);
	}
	const float residual = total > 1e-18 ? static_cast<float>(std::sqrt(missed / total)) : 0.0f;

	NormalHeightSolveOutput solve;
	finalize_raw_heights_cpu(ctx.heights_ptr + lay.complex_base, job.dst_w, job.dst_h, residual, nh.clip_tail, solve);

	BakeJobResult &res = ctx.results_ptr[job.original_index];
	res.job_id = job.job_id;
	encode_height_result_from_solve(solve, nh, res);
}

bool readback_and_finalize_fft_wave(
		RenderingDevice *p_rd,
		const GpuArena &p_arena,
		const FftWavePlan &p_plan,
		const PreparedBatch &p_batch,
		Vector<BakeJobResult> &r_results) {
	const Vector<uint8_t> packed_heights = p_rd->buffer_get_data(p_arena.bc_out_buf, 0u, p_plan.total_out_bytes);
	const Vector<uint8_t> packed_energy = p_rd->buffer_get_data(p_arena.nlen_buf, 0u, p_plan.total_energy_bytes);
	if (packed_heights.size() != static_cast<int64_t>(p_plan.total_out_bytes) ||
			packed_energy.size() != static_cast<int64_t>(p_plan.total_energy_bytes)) {
		return false;
	}

	const int count = static_cast<int>(p_plan.jobs.size());
	FftFinalizeCtx fctx{
		&p_batch,
		&p_plan,
		reinterpret_cast<const float *>(packed_heights.ptr()),
		reinterpret_cast<const float *>(packed_energy.ptr()),
		r_results.ptrw(),
	};
	WorkerThreadPool *wtp = (count > 1) ? WorkerThreadPool::get_singleton() : nullptr;
	const bool can_pool = wtp != nullptr && wtp->get_thread_count() > 1 &&
			wtp->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			wtp->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
	if (can_pool) {
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(&fft_finalize_item_cb, &fctx, count, -1, true, "GardenBakerFftFin");
		wtp->wait_for_group_task_completion(gid);
	} else {
		for (int w = 0; w < count; w++) {
			fft_finalize_item_cb(&fctx, static_cast<uint32_t>(w));
		}
	}
	return true;
}
#endif

} // namespace

bool execute_gpu_fft_wave(
		RenderingDevice *p_rd,
		const BakerGpuPipelines &p_pipelines,
		GpuArena &r_arena,
		const WaveExecParams &p_params) {
#ifdef RD_ENABLED
	if (p_rd == nullptr || p_params.batch == nullptr || p_params.wave_indices == nullptr ||
			p_params.results == nullptr || p_params.wave_indices->is_empty()) {
		return false;
	}

	FftWavePlan plan;
	if (!build_fft_wave_plan(p_params, plan)) {
		return false;
	}
	if (!r_arena.ensure_capacity(p_rd, plan.req, p_params.budget_bytes)) {
		return false;
	}
	constexpr uint32_t kFftUniformMask = USET_FFT_SLOPE | USET_FFT_PING_TO_PONG | USET_FFT_PONG_TO_PING | USET_FFT_PING_TO_OUT | USET_FFT_POISSON;
	if (!r_arena.ensure_uniform_sets(p_rd, p_pipelines, kFftUniformMask)) {
		return false;
	}
	if (!upload_fft_wave_inputs(p_rd, r_arena, *p_params.batch, plan)) {
		return false;
	}

	const RenderingDevice::ComputeListID cl = p_rd->compute_list_begin();
	record_fft_wave_dispatches(p_rd, cl, p_pipelines, r_arena, *p_params.batch, plan);
	p_rd->compute_list_end();

	p_rd->submit();
	p_rd->sync();

	return readback_and_finalize_fft_wave(p_rd, r_arena, plan, *p_params.batch, *p_params.results);
#else
	(void)p_rd;
	(void)p_pipelines;
	(void)r_arena;
	(void)p_params;
	return false;
#endif
}

} // namespace GardenBaker
