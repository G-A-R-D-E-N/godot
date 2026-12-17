/**************************************************************************/
/*  baker_gpu_fft_schedule.cpp                                            */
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

#include "baker_gpu_backend.h"

#include "baker_cpu_fft.h"
#include "baker_gpu_prepare.h"
#include "baker_gpu_wave_fft.h"

namespace GardenBaker {

namespace {

bool fft_shaders_ready(uint32_t p_mask) {
	return shader_mask_has(p_mask, SHADER_HEIGHT_SLOPE_PACK) &&
			shader_mask_has(p_mask, SHADER_HEIGHT_FFT_ROW) &&
			shader_mask_has(p_mask, SHADER_HEIGHT_POISSON_SOLVE);
}

bool fft_job_fits_budget(int p_src_w, int p_src_h, int p_dst_w, int p_dst_h, uint32_t p_wgs, uint64_t p_budget_bytes) {
	const uint64_t rgba_b = align_up_16_u64(static_cast<uint64_t>(p_src_w) * static_cast<uint64_t>(p_src_h) * 4ull);
	const uint64_t complex_b = align_up_16_u64(static_cast<uint64_t>(p_dst_w) * static_cast<uint64_t>(p_dst_h) * 8ull);
	const uint64_t out_b = align_up_16_u64(static_cast<uint64_t>(p_dst_w) * static_cast<uint64_t>(p_dst_h) * 4ull);
	const uint64_t energy_b = align_up_16_u64(static_cast<uint64_t>(p_wgs) * 8ull);
	if (rgba_b == 0 || complex_b == 0 || energy_b == 0 ||
			rgba_b > kMaxSingleBufferBytes || complex_b > kMaxSingleBufferBytes ||
			out_b > kMaxSingleBufferBytes || energy_b > kMaxSingleBufferBytes) {
		return false;
	}
	return (rgba_b + complex_b * 2ull + out_b + energy_b) <= p_budget_bytes;
}

struct FftWaveAccum {
	uint64_t rgba = 0;
	uint64_t dst = 0;
	uint64_t wgs = 0;
};

bool try_add_fft_job_to_wave(const PreparedFftJob &p_job, uint64_t p_budget_bytes, FftWaveAccum &r_acc) {
	const uint64_t next_rgba = r_acc.rgba + static_cast<uint64_t>(p_job.src_w) * static_cast<uint64_t>(p_job.src_h);
	const uint64_t next_dst = r_acc.dst + static_cast<uint64_t>(p_job.dst_w) * static_cast<uint64_t>(p_job.dst_h);
	const uint64_t next_wgs = r_acc.wgs + static_cast<uint64_t>(p_job.energy_wgs);

	const uint64_t rgba_b = align_up_16_u64(next_rgba * 4ull);
	const uint64_t complex_b = align_up_16_u64(next_dst * 8ull);
	const uint64_t out_b = align_up_16_u64(next_dst * 4ull);
	const uint64_t energy_b = align_up_16_u64(next_wgs * 8ull);
	const uint64_t total_b = rgba_b + complex_b * 2ull + out_b + energy_b;

	if (rgba_b > kMaxSingleBufferBytes || complex_b > kMaxSingleBufferBytes ||
			out_b > kMaxSingleBufferBytes || energy_b > kMaxSingleBufferBytes || total_b > p_budget_bytes) {
		return false;
	}
	r_acc.rgba = next_rgba;
	r_acc.dst = next_dst;
	r_acc.wgs = next_wgs;
	return true;
}

} // namespace

void prepare_normal_to_height_item(const PreparedBatch &p_batch, int p_idx, BakeJobResult &r_res, PreparedFftJob &r_prep) {
	const BakeJob &job = p_batch.jobs_ptr[p_idx];
	const NormalToHeightJob &nh = job.normal_height;
	const bool valid_src = nh.bytes_per_pixel == 4 && nh.width > 0 && nh.height > 0 &&
			nh.width <= 16384 && nh.height <= 16384 &&
			nh.normal_pixels.size() >= static_cast<int64_t>(nh.width) * static_cast<int64_t>(nh.height) * 4;
	if (!fft_shaders_ready(p_batch.ready_shader_mask) || !is_valid_height_format(nh.output_format) || !valid_src) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}

	int dst_w = 0;
	int dst_h = 0;
	int factor = 1;
	compute_normal_height_dims(nh.width, nh.height, nh.max_side, dst_w, dst_h, factor);
	const uint32_t wgs = ((static_cast<uint32_t>(dst_w) + 15u) / 16u) * ((static_cast<uint32_t>(dst_h) + 15u) / 16u);
	if (!fft_job_fits_budget(nh.width, nh.height, dst_w, dst_h, wgs, p_batch.budget_bytes)) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}

	r_prep.original_index = p_idx;
	r_prep.job_id = job.job_id;
	r_prep.src_w = nh.width;
	r_prep.src_h = nh.height;
	r_prep.dst_w = dst_w;
	r_prep.dst_h = dst_h;
	r_prep.factor = factor;
	r_prep.energy_wgs = wgs;
	r_prep.valid = true;
}

Error BakerGpuBackend::_run_fft_waves_on_gpu_thread(
		PreparedBatch &p_batch,
		const Vector<int> &p_indices,
		Vector<BakeJobResult> &r_results,
		Vector<int> &r_fallback_indices) {
	const int total = static_cast<int>(p_indices.size());
	if (total == 0) {
		return OK;
	}
	const uint64_t budget_bytes = static_cast<uint64_t>(vram_budget_mb.load(std::memory_order_relaxed)) * 1024ull * 1024ull;
	int cursor = 0;
	BakeJobResult *results = r_results.ptrw();
	const auto fail_unscheduled = [&](const Vector<int> &p_wave, int p_current) {
		for (int w = 0; w < p_wave.size(); w++) {
			results[p_batch.prepared_fft_ptr[p_wave[w]].original_index].status = ERR_OUT_OF_MEMORY;
		}
		for (int c = p_current; c < total; c++) {
			results[p_batch.prepared_fft_ptr[p_indices[c]].original_index].status = ERR_OUT_OF_MEMORY;
		}
		return ERR_OUT_OF_MEMORY;
	};

	while (cursor < total) {
		Vector<int> wave;
		FftWaveAccum acc;
		while (cursor < total) {
			const int prep_idx = p_indices[cursor];
			const PreparedFftJob &job = p_batch.prepared_fft_ptr[prep_idx];
			if (!try_add_fft_job_to_wave(job, budget_bytes, acc)) {
				if (wave.is_empty()) {
					if (r_fallback_indices.push_back(job.original_index)) {
						return fail_unscheduled(wave, cursor);
					}
					cursor++;
				}
				break;
			}
			if (wave.push_back(prep_idx)) {
				return fail_unscheduled(wave, cursor);
			}
			cursor++;
		}

		if (!wave.is_empty()) {
			const WaveExecParams params{ &p_batch, &wave, budget_bytes, false, &r_results };
			if (execute_gpu_fft_wave(rd, pipelines, arena, params)) {
				gpu_fft_waves_executed.fetch_add(1u, std::memory_order_relaxed);
				gpu_fft_jobs_executed.fetch_add(static_cast<uint64_t>(wave.size()), std::memory_order_relaxed);
			} else {
				for (int w = 0; w < wave.size(); w++) {
					if (r_fallback_indices.push_back(p_batch.prepared_fft_ptr[wave[w]].original_index)) {
						return fail_unscheduled(wave.slice(w), cursor);
					}
				}
			}
		}
	}
	return OK;
}

} // namespace GardenBaker
