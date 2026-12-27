/**************************************************************************/
/*  baker_gpu_prepare.cpp                                                 */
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

#include "baker_gpu_prepare.h"

#include "baker_cpu_backend.h"
#include "baker_cpu_mip.h"

#include <algorithm>
#include <cstring>

namespace GardenBaker {

namespace {

struct JobBufferMetrics {
	uint64_t ping_texels = 0;
	uint64_t pong_texels = 0;
	uint64_t rgba8_texels = 0;
	uint64_t bc_bytes = 0;
	bool valid = false;
};

JobBufferMetrics compute_job_metrics(int p_w, int p_h, int p_mip_count, BakeFormat p_format, bool p_gpu_mip_gen) {
	JobBufferMetrics m;
	if (p_w <= 0 || p_h <= 0 || p_w > 16384 || p_h > 16384 || p_mip_count <= 0) {
		return m;
	}
	int mw = p_w;
	int mh = p_h;
	for (int k = 0; k < p_mip_count; k++) {
		const uint64_t texels = static_cast<uint64_t>(mw) * static_cast<uint64_t>(mh);
		if (p_gpu_mip_gen) {
			if ((k & 1) == 0) {
				m.ping_texels += texels;
			} else {
				m.pong_texels += texels;
			}
		}
		m.rgba8_texels += texels;
		m.bc_bytes += static_cast<uint64_t>(format_mip_byte_size(mw, mh, p_format));
		mw = std::max(1, mw >> 1);
		mh = std::max(1, mh >> 1);
	}
	m.valid = (m.rgba8_texels > 0 && m.bc_bytes > 0);
	return m;
}

struct BudgetCheckSpec {
	uint32_t mip_flags = 0;
	int mip_count = 1;
	bool gpu_mip_gen = false;
	bool use_rdo = false;
	uint64_t budget_bytes = 0;
};

bool metrics_fit_budget(const JobBufferMetrics &p_m, const BudgetCheckSpec &p_spec) {
	if (!p_m.valid) {
		return false;
	}
	const uint64_t ping_b = p_spec.gpu_mip_gen ? align_up_16_u64(p_m.ping_texels * 16ull) : 0ull;
	const uint64_t pong_b = (p_spec.gpu_mip_gen && p_m.pong_texels > 0) ? align_up_16_u64(p_m.pong_texels * 16ull) : 0ull;
	const bool has_normal_ds = p_spec.gpu_mip_gen && p_spec.mip_count > 1 && ((p_spec.mip_flags & MIP_FLAG_NORMAL) != 0u);
	const uint64_t nlen_b = (p_spec.gpu_mip_gen && p_m.pong_texels > 0)
			? (has_normal_ds ? align_up_16_u64(std::max(p_m.ping_texels, p_m.pong_texels) * 4ull) : 16ull)
			: 0ull;
	const uint64_t rgba8_b = align_up_16_u64(p_m.rgba8_texels * 4ull);
	const uint64_t bc_out_b = align_up_16_u64(p_m.bc_bytes);
	const uint64_t bc_rdo_b = p_spec.use_rdo ? bc_out_b : 0ull;

	if (ping_b > kMaxSingleBufferBytes || pong_b > kMaxSingleBufferBytes ||
			nlen_b > kMaxSingleBufferBytes || rgba8_b > kMaxSingleBufferBytes ||
			bc_out_b > kMaxSingleBufferBytes || bc_rdo_b > kMaxSingleBufferBytes) {
		return false;
	}
	return (ping_b + pong_b + nlen_b + rgba8_b + bc_out_b + bc_rdo_b) <= p_spec.budget_bytes;
}

void pack_mips_into_contiguous_rgba8(const Vector<Vector<uint8_t>> &p_mips, uint32_t p_total_texels, Vector<uint8_t> &r_chain) {
	r_chain.resize(static_cast<int64_t>(p_total_texels) * 4);
	uint8_t *dst = r_chain.ptrw();
	int64_t offset = 0;
	for (int k = 0; k < p_mips.size(); k++) {
		const int64_t sz = p_mips[k].size();
		if (sz > 0 && offset + sz <= r_chain.size()) {
			std::memcpy(dst + offset, p_mips[k].ptr(), static_cast<size_t>(sz));
			offset += sz;
		}
	}
}

void fill_prepared_common(PreparedGpuJob &r_prep, int p_idx, int32_t p_job_id, int p_w, int p_h) {
	r_prep.original_index = p_idx;
	r_prep.job_id = p_job_id;
	r_prep.width = p_w;
	r_prep.height = p_h;
}

} // namespace

void prepare_pack_texture_item(const PreparedBatch &p_batch, int p_idx, BakeJobResult &r_res, PreparedGpuJob &r_prep) {
	const BakeJob &job = p_batch.jobs_ptr[p_idx];
	const PackTextureJob &pack = job.pack;
	const BakerShaderId bc_shader = format_to_bc_shader(pack.format);
	if (!is_valid_bake_format(pack.format) || bc_shader == SHADER_MAX || !shader_mask_has(p_batch.ready_shader_mask, bc_shader)) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}

	MipLevelRGBAF mip0;
	assemble_pack_mip0(pack, mip0);
	if (mip0.width <= 0 || mip0.height <= 0) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}

	const int mip_count = compute_mip_count(mip0.width, mip0.height);
	const bool use_rdo = (pack.format == FORMAT_BC7 && pack.rdo_lambda > 0.0f &&
			shader_mask_has(p_batch.ready_shader_mask, SHADER_BC_RDO_TILE_MATCH));
	const bool has_normal_and_aw = ((pack.mip_flags & MIP_FLAG_NORMAL) != 0u) && ((pack.mip_flags & MIP_FLAG_ALPHA_WEIGHTED) != 0u);
	const bool needs_cpu_mips = ((pack.mip_flags & (MIP_FLAG_SPECULAR_AA | MIP_FLAG_PRESERVE_ALPHA_COV)) != 0u) || has_normal_and_aw;
	const bool has_mip_shaders = shader_mask_has(p_batch.ready_shader_mask, SHADER_MIP_DOWNSAMPLE) &&
			shader_mask_has(p_batch.ready_shader_mask, SHADER_MIP_FINALIZE);

	if (!needs_cpu_mips && has_mip_shaders) {
		const JobBufferMetrics gm = compute_job_metrics(mip0.width, mip0.height, mip_count, pack.format, true);
		const BudgetCheckSpec spec{ pack.mip_flags, mip_count, true, use_rdo, p_batch.budget_bytes };
		if (metrics_fit_budget(gm, spec)) {
			fill_prepared_common(r_prep, p_idx, job.job_id, mip0.width, mip0.height);
			r_prep.mip_count = mip_count;
			r_prep.format = pack.format;
			r_prep.mip_flags = pack.mip_flags;
			r_prep.rdo_lambda = pack.rdo_lambda;
			r_prep.gpu_mip_gen = true;
			r_prep.use_rdo = use_rdo;
			r_prep.mip0_rgba = mip0.rgba;
			r_prep.total_ping_texels = static_cast<uint32_t>(gm.ping_texels);
			r_prep.total_pong_texels = static_cast<uint32_t>(gm.pong_texels);
			r_prep.total_rgba8_texels = static_cast<uint32_t>(gm.rgba8_texels);
			r_prep.total_bc_bytes = static_cast<uint32_t>(gm.bc_bytes);
			r_prep.valid = true;
			return;
		}
	}

	const JobBufferMetrics cm = compute_job_metrics(mip0.width, mip0.height, mip_count, pack.format, false);
	const BudgetCheckSpec cspec{ pack.mip_flags, mip_count, false, use_rdo, p_batch.budget_bytes };
	if (!metrics_fit_budget(cm, cspec)) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}

	MipPyramid pyr;
	build_mip_pyramid(mip0, pack.mip_flags, pack.alpha_coverage_threshold, pyr);
	if ((pack.mip_flags & MIP_FLAG_SPECULAR_AA) != 0u && !pack.normal_for_roughness.is_empty()) {
		apply_toksvig_specular_aa(pyr, pack.normal_for_roughness, pack.normal_width, pack.normal_height);
	}
	Vector<Vector<uint8_t>> mips_rgba8;
	mips_rgba8.resize(pyr.levels.size());
	for (int k = 0; k < pyr.levels.size(); k++) {
		finalize_mip_to_rgba8(pyr.levels[k], pack.mip_flags, mips_rgba8.write[k]);
	}

	fill_prepared_common(r_prep, p_idx, job.job_id, mip0.width, mip0.height);
	r_prep.mip_count = static_cast<int>(pyr.levels.size());
	r_prep.format = pack.format;
	r_prep.mip_flags = pack.mip_flags;
	r_prep.rdo_lambda = pack.rdo_lambda;
	r_prep.gpu_mip_gen = false;
	r_prep.use_rdo = use_rdo;
	r_prep.total_rgba8_texels = static_cast<uint32_t>(cm.rgba8_texels);
	r_prep.total_bc_bytes = static_cast<uint32_t>(cm.bc_bytes);
	pack_mips_into_contiguous_rgba8(mips_rgba8, r_prep.total_rgba8_texels, r_prep.rgba8_chain);
	r_prep.valid = true;
}

void prepare_linear_mips_item(const PreparedBatch &p_batch, int p_idx, BakeJobResult &r_res, PreparedGpuJob &r_prep) {
	const BakeJob &job = p_batch.jobs_ptr[p_idx];
	const LinearMipsTailJob &lm = job.linear_mips;
	const BakerShaderId bc_shader = format_to_bc_shader(lm.format);
	if (!is_valid_bake_format(lm.format) || bc_shader == SHADER_MAX || !shader_mask_has(p_batch.ready_shader_mask, bc_shader)) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}

	const int w0 = std::max(1, lm.width);
	const int h0 = std::max(1, lm.height);
	const int mip_count = std::max(1, std::min(lm.mip_count, compute_mip_count(w0, h0)));
	const JobBufferMetrics cm = compute_job_metrics(w0, h0, mip_count, lm.format, false);
	const BudgetCheckSpec cspec{ MIP_FLAG_SRGB, mip_count, false, false, p_batch.budget_bytes };
	if (!metrics_fit_budget(cm, cspec)) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}

	Vector<Vector<uint8_t>> mips_rgba8;
	rebuild_linear_mips_tail_rgba8(lm, mips_rgba8);

	fill_prepared_common(r_prep, p_idx, job.job_id, w0, h0);
	r_prep.mip_count = static_cast<int>(mips_rgba8.size());
	r_prep.format = lm.format;
	r_prep.mip_flags = MIP_FLAG_SRGB;
	r_prep.gpu_mip_gen = false;
	r_prep.use_rdo = false;
	r_prep.skip_top_level_encode = lm.skip_top_level_encode;
	r_prep.total_rgba8_texels = static_cast<uint32_t>(cm.rgba8_texels);
	r_prep.total_bc_bytes = static_cast<uint32_t>(cm.bc_bytes);
	pack_mips_into_contiguous_rgba8(mips_rgba8, r_prep.total_rgba8_texels, r_prep.rgba8_chain);
	r_prep.valid = true;
}

void prepare_encode_rgba8_mips_item(const PreparedBatch &p_batch, int p_idx, BakeJobResult &r_res, PreparedGpuJob &r_prep) {
	const BakeJob &job = p_batch.jobs_ptr[p_idx];
	const EncodeRgba8MipsJob &em = job.encode_mips;
	const BakerShaderId bc_shader = format_to_bc_shader(em.format);
	if (!is_valid_bake_format(em.format) || bc_shader == SHADER_MAX || !shader_mask_has(p_batch.ready_shader_mask, bc_shader)) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}
	if (em.width <= 0 || em.height <= 0 || em.mip_count <= 0 || em.mip_count > compute_mip_count(em.width, em.height)) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}
	const bool use_rdo = (em.format == FORMAT_BC7 && em.rdo_lambda > 0.0f &&
			shader_mask_has(p_batch.ready_shader_mask, SHADER_BC_RDO_TILE_MATCH));
	const JobBufferMetrics cm = compute_job_metrics(em.width, em.height, em.mip_count, em.format, false);
	if (!cm.valid || static_cast<uint64_t>(em.rgba8_mip_chain.size()) != cm.rgba8_texels * 4ull) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}
	const BudgetCheckSpec cspec{ MIP_FLAG_NONE, em.mip_count, false, use_rdo, p_batch.budget_bytes };
	if (!metrics_fit_budget(cm, cspec)) {
		BakerCpuBackend::execute_single_job(job, r_res);
		return;
	}
	fill_prepared_common(r_prep, p_idx, job.job_id, em.width, em.height);
	r_prep.mip_count = em.mip_count;
	r_prep.format = em.format;
	r_prep.mip_flags = MIP_FLAG_NONE;
	r_prep.rdo_lambda = em.rdo_lambda;
	r_prep.gpu_mip_gen = false;
	r_prep.use_rdo = use_rdo;
	r_prep.total_rgba8_texels = static_cast<uint32_t>(cm.rgba8_texels);
	r_prep.total_bc_bytes = static_cast<uint32_t>(cm.bc_bytes);
	r_prep.rgba8_chain = em.rgba8_mip_chain;
	r_prep.valid = true;
}

} // namespace GardenBaker
