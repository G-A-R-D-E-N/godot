/**************************************************************************/
/*  baker_cpu_backend.cpp                                                 */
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

#include "baker_cpu_backend.h"

#include "baker_cpu_bc.h"
#include "baker_cpu_fft.h"
#include "baker_cpu_mip.h"

#include "core/object/worker_thread_pool.h"

#include <algorithm>
#include <cstring>

namespace GardenBaker {

namespace {

bool append_bytes(Vector<uint8_t> &r_dst, const Vector<uint8_t> &p_src) {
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

void run_pack_texture_job(const PackTextureJob &p_job, BakeJobResult &r_res) {
	if (!is_valid_bake_format(p_job.format)) {
		r_res.status = ERR_INVALID_PARAMETER;
		return;
	}
	MipLevelRGBAF mip0;
	assemble_pack_mip0(p_job, mip0);

	MipPyramid pyr;
	build_mip_pyramid(mip0, p_job.mip_flags, p_job.alpha_coverage_threshold, pyr);

	if ((p_job.mip_flags & MIP_FLAG_SPECULAR_AA) != 0 && !p_job.normal_for_roughness.is_empty()) {
		apply_toksvig_specular_aa(pyr, p_job.normal_for_roughness, p_job.normal_width, p_job.normal_height);
	}

	r_res.width = mip0.width;
	r_res.height = mip0.height;
	r_res.mip_count = pyr.levels.size();
	r_res.data.clear();

	for (int k = 0; k < pyr.levels.size(); k++) {
		Vector<uint8_t> rgba8;
		finalize_mip_to_rgba8(pyr.levels[k], p_job.mip_flags, rgba8);
		Vector<uint8_t> encoded;
		encode_mip_rgba8(rgba8.ptr(), pyr.levels[k].width, pyr.levels[k].height, p_job.format, p_job.rdo_lambda, encoded);
		if (!append_bytes(r_res.data, encoded)) {
			r_res.data.clear();
			r_res.mip_count = 0;
			r_res.status = ERR_OUT_OF_MEMORY;
			return;
		}
	}
}

bool downsample_height_box_2x2(const Vector<float> &p_src, int p_w, int p_h, Vector<float> &r_dst) {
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

void encode_height_mip_chain(const NormalHeightSolveOutput &p_solve, const NormalToHeightJob &p_job, BakeJobResult &r_res) {
	int mw = p_solve.width;
	int mh = p_solve.height;
	Vector<float> cur = p_solve.normalized_heights;
	const int mip_count = r_res.mip_count;
	for (int k = 0; k < mip_count; k++) {
		Vector<uint8_t> encoded;
		if (p_job.output_format == FORMAT_BC4) {
			encode_bc4_from_float(cur.ptr(), mw, mh, p_job.rdo_lambda, encoded);
		} else {
			encode_heights_to_r16(cur, encoded);
		}
		const uint32_t expected_bytes = format_mip_byte_size(mw, mh, p_job.output_format);
		if (encoded.size() != static_cast<int64_t>(expected_bytes) || !append_bytes(r_res.data, encoded)) {
			r_res.data.clear();
			r_res.mip_count = 0;
			r_res.status = ERR_OUT_OF_MEMORY;
			return;
		}
		if (k + 1 < mip_count) {
			Vector<float> next;
			if (!downsample_height_box_2x2(cur, mw, mh, next)) {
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

void run_normal_to_height_job(const NormalToHeightJob &p_job, BakeJobResult &r_res) {
	if (!is_valid_height_format(p_job.output_format)) {
		r_res.status = ERR_INVALID_PARAMETER;
		return;
	}
	NormalHeightSolveOutput solve;
	const Error solve_err = solve_normal_to_height_cpu(p_job, solve);
	if (solve_err != OK) {
		r_res.status = solve_err;
		return;
	}

	encode_height_result(solve, p_job, r_res);
}

void run_linear_mips_tail_job(const LinearMipsTailJob &p_job, BakeJobResult &r_res) {
	if (!is_valid_bake_format(p_job.format)) {
		r_res.status = ERR_INVALID_PARAMETER;
		return;
	}
	Vector<Vector<uint8_t>> mips_rgba8;
	rebuild_linear_mips_tail_rgba8(p_job, mips_rgba8);

	r_res.width = std::max(1, p_job.width);
	r_res.height = std::max(1, p_job.height);
	r_res.mip_count = mips_rgba8.size();
	r_res.data.clear();

	int mw = r_res.width;
	int mh = r_res.height;
	for (int k = 0; k < mips_rgba8.size(); k++) {
		Vector<uint8_t> encoded;
		bool level_ok = true;
		if (k == 0 && p_job.skip_top_level_encode) {
			level_ok = encoded.resize(format_mip_byte_size(mw, mh, p_job.format)) == OK;
			encoded.fill(0);
		} else {
			encode_mip_rgba8(mips_rgba8[k].ptr(), mw, mh, p_job.format, 0.0f, encoded);
		}
		if (!level_ok || !append_bytes(r_res.data, encoded)) {
			r_res.data.clear();
			r_res.mip_count = 0;
			r_res.status = ERR_OUT_OF_MEMORY;
			return;
		}
		mw = std::max(1, mw >> 1);
		mh = std::max(1, mh >> 1);
	}
}

void run_encode_rgba8_mips_job(const EncodeRgba8MipsJob &p_job, BakeJobResult &r_res) {
	if (!is_valid_bake_format(p_job.format) || p_job.width <= 0 || p_job.height <= 0) {
		r_res.status = ERR_INVALID_PARAMETER;
		return;
	}
	const int max_mips = compute_mip_count(p_job.width, p_job.height);
	if (p_job.mip_count <= 0 || p_job.mip_count > max_mips) {
		r_res.status = ERR_INVALID_PARAMETER;
		return;
	}
	int mw = p_job.width;
	int mh = p_job.height;
	int64_t expected_bytes = 0;
	for (int k = 0; k < p_job.mip_count; k++) {
		expected_bytes += int64_t(mw) * int64_t(mh) * 4;
		mw = std::max(1, mw >> 1);
		mh = std::max(1, mh >> 1);
	}
	if (int64_t(p_job.rgba8_mip_chain.size()) != expected_bytes) {
		r_res.status = ERR_INVALID_PARAMETER;
		return;
	}
	r_res.width = p_job.width;
	r_res.height = p_job.height;
	r_res.mip_count = p_job.mip_count;
	r_res.data.clear();
	mw = p_job.width;
	mh = p_job.height;
	int64_t offset = 0;
	for (int k = 0; k < p_job.mip_count; k++) {
		Vector<uint8_t> encoded;
		encode_mip_rgba8(p_job.rgba8_mip_chain.ptr() + offset, mw, mh, p_job.format, p_job.rdo_lambda, encoded);
		if (!append_bytes(r_res.data, encoded)) {
			r_res.data.clear();
			r_res.mip_count = 0;
			r_res.status = ERR_OUT_OF_MEMORY;
			return;
		}
		offset += int64_t(mw) * int64_t(mh) * 4;
		mw = std::max(1, mw >> 1);
		mh = std::max(1, mh >> 1);
	}
}

struct BatchWorkContext {
	const BakeJob *jobs = nullptr;
	BakeJobResult *results = nullptr;
};

void execute_batch_item_cb(void *p_userdata, uint32_t p_index) {
	BatchWorkContext *ctx = static_cast<BatchWorkContext *>(p_userdata);
	const BakeJob &job = ctx->jobs[p_index];
	BakeJobResult &res = ctx->results[p_index];
	res.job_id = job.job_id;
	res.status = OK;
	switch (job.kind) {
		case JOB_PACK_TEXTURE:
			run_pack_texture_job(job.pack, res);
			break;
		case JOB_NORMAL_TO_HEIGHT:
			run_normal_to_height_job(job.normal_height, res);
			break;
		case JOB_LINEAR_MIPS_TAIL:
			run_linear_mips_tail_job(job.linear_mips, res);
			break;
		case JOB_ENCODE_RGBA8_MIPS:
			run_encode_rgba8_mips_job(job.encode_mips, res);
			break;
	}
}

} // namespace

void encode_height_result(const NormalHeightSolveOutput &p_solve, const NormalToHeightJob &p_job, BakeJobResult &r_res) {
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

	encode_height_mip_chain(p_solve, p_job, r_res);
}

void BakerCpuBackend::set_vram_budget_mb(int p_budget_mb) {
	vram_budget_mb = std::max(128, std::min(1920, p_budget_mb));
}

void BakerCpuBackend::execute_single_job(const BakeJob &p_job, BakeJobResult &r_result) {
	r_result.job_id = p_job.job_id;
	r_result.status = OK;
	switch (p_job.kind) {
		case JOB_PACK_TEXTURE:
			run_pack_texture_job(p_job.pack, r_result);
			break;
		case JOB_NORMAL_TO_HEIGHT:
			run_normal_to_height_job(p_job.normal_height, r_result);
			break;
		case JOB_LINEAR_MIPS_TAIL:
			run_linear_mips_tail_job(p_job.linear_mips, r_result);
			break;
		case JOB_ENCODE_RGBA8_MIPS:
			run_encode_rgba8_mips_job(p_job.encode_mips, r_result);
			break;
	}
}

Error BakerCpuBackend::execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) {
	const int count = p_jobs.size();
	r_results.resize(count);
	if (count == 0) {
		return OK;
	}

	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool on_pool_worker = (wtp != nullptr) &&
			(wtp->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
					wtp->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);
	if (wtp != nullptr && wtp->get_thread_count() > 1 && count > 1 && !on_pool_worker) {
		BatchWorkContext ctx{ p_jobs.ptr(), r_results.ptrw() };
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(
				&execute_batch_item_cb, &ctx, count, -1, true, "GardenBakerCPU");
		wtp->wait_for_group_task_completion(gid);
	} else {
		for (int i = 0; i < count; i++) {
			execute_single_job(p_jobs[i], r_results.write[i]);
		}
	}
	for (int i = 0; i < count; i++) {
		if (r_results[i].status != OK) {
			return r_results[i].status;
		}
	}
	return OK;
}

} // namespace GardenBaker
