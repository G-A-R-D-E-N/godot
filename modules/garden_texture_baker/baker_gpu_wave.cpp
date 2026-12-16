/**************************************************************************/
/*  baker_gpu_wave.cpp                                                    */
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
RenderingDevice::Uniform make_ssbo_uniform(uint32_t p_binding, RID p_buf) {
	RenderingDevice::Uniform u;
	u.uniform_type = RenderingDevice::UNIFORM_TYPE_STORAGE_BUFFER;
	u.binding = p_binding;
	u.append_id(p_buf);
	return u;
}

void free_if_valid(RenderingDevice *p_rd, RID &r_rid) {
	if (r_rid.is_valid()) {
		p_rd->free_rid(r_rid);
		r_rid = RID();
	}
}

bool ensure_ssbo_set_2(RenderingDevice *p_rd, RID &r_set, RID p_shader, RID p_b0, RID p_b1) {
	if (r_set.is_valid()) {
		return true;
	}
	Vector<RenderingDevice::Uniform> u;
	u.push_back(make_ssbo_uniform(0, p_b0));
	u.push_back(make_ssbo_uniform(1, p_b1));
	r_set = p_rd->uniform_set_create(u, p_shader, 0);
	return r_set.is_valid();
}

bool ensure_ssbo_set_3(RenderingDevice *p_rd, RID &r_set, RID p_shader, RID p_b0, RID p_b1, RID p_b2) {
	if (r_set.is_valid()) {
		return true;
	}
	Vector<RenderingDevice::Uniform> u;
	u.push_back(make_ssbo_uniform(0, p_b0));
	u.push_back(make_ssbo_uniform(1, p_b1));
	u.push_back(make_ssbo_uniform(2, p_b2));
	r_set = p_rd->uniform_set_create(u, p_shader, 0);
	return r_set.is_valid();
}

struct MipSliceLayout {
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t float_offset_u32 = 0;
	uint32_t rgba8_offset_u32 = 0;
	uint32_t bc_byte_offset = 0;
};

struct WaveJobLayout {
	int prepared_idx = -1;
	uint32_t ping_base = 0;
	uint32_t rgba8_base = 0;
	uint32_t bc_byte_base = 0;
	Vector<MipSliceLayout> mips;
};

struct WavePlan {
	Vector<WaveJobLayout> jobs;
	ArenaRequest req;
	uint32_t uniform_mask = 0;
	uint32_t bc_out_bytes = 0;
	int max_gpu_mips = 0;
	int max_dilate_mips = 0;
	bool has_gpu_mip_gen = false;
	bool has_pong = false;
	bool is_rdo_wave = false;
};

struct WaveCursorState {
	uint64_t ping = 0;
	uint64_t pong = 0;
	uint64_t rgba8 = 0;
	uint64_t bc = 0;
	bool has_normal_ds = false;
};

void plan_job_mips(const PreparedGpuJob &p_job, WaveJobLayout &r_lay, WaveCursorState &r_cur) {
	r_lay.ping_base = static_cast<uint32_t>(r_cur.ping);
	r_lay.rgba8_base = static_cast<uint32_t>(r_cur.rgba8);
	r_lay.bc_byte_base = static_cast<uint32_t>(r_cur.bc);
	r_lay.mips.resize(p_job.mip_count);
	r_cur.bc += align_up_16_u64(p_job.total_bc_bytes);

	int mw = p_job.width;
	int mh = p_job.height;
	uint64_t local_bc = r_lay.bc_byte_base;
	for (int k = 0; k < p_job.mip_count; k++) {
		MipSliceLayout &ms = r_lay.mips.write[k];
		ms.width = static_cast<uint32_t>(mw);
		ms.height = static_cast<uint32_t>(mh);
		const uint64_t texels = static_cast<uint64_t>(mw) * static_cast<uint64_t>(mh);
		if (p_job.gpu_mip_gen) {
			uint64_t &slot = ((k & 1) == 0) ? r_cur.ping : r_cur.pong;
			ms.float_offset_u32 = static_cast<uint32_t>(slot);
			slot += texels;
		}
		ms.rgba8_offset_u32 = static_cast<uint32_t>(r_cur.rgba8);
		r_cur.rgba8 += texels;
		ms.bc_byte_offset = static_cast<uint32_t>(local_bc);
		local_bc += static_cast<uint64_t>(format_mip_byte_size(mw, mh, p_job.format));
		mw = std::max(1, mw >> 1);
		mh = std::max(1, mh >> 1);
	}
}

uint32_t bc_shader_mask_bit(BakeFormat p_format) {
	const BakerShaderId s = format_to_bc_shader(p_format);
	if (s == SHADER_BC1_BC3_ENCODE) {
		return USET_BC1_BC3;
	}
	if (s == SHADER_BC_RGTC_ENCODE) {
		return USET_BC_RGTC;
	}
	return (s == SHADER_BC7_MODE6_MODE1) ? USET_BC7 : 0u;
}

bool finalize_wave_plan_budget(const WaveCursorState &p_cur, bool p_is_rdo, WavePlan &r_plan) {
	const uint64_t ping_b = p_cur.ping * 16ull;
	const uint64_t pong_b = p_cur.pong * 16ull;
	const uint64_t nlen_b = (p_cur.pong > 0) ? (p_cur.has_normal_ds ? std::max(p_cur.ping, p_cur.pong) * 4ull : 16ull) : 0ull;
	const uint64_t rgba8_b = p_cur.rgba8 * 4ull;
	if (ping_b > kMaxSingleBufferBytes || pong_b > kMaxSingleBufferBytes || nlen_b > kMaxSingleBufferBytes ||
			rgba8_b > kMaxSingleBufferBytes || p_cur.bc > kMaxSingleBufferBytes || p_cur.bc == 0) {
		return false;
	}
	r_plan.req.ping_bytes = static_cast<uint32_t>(ping_b);
	r_plan.req.pong_bytes = static_cast<uint32_t>(pong_b);
	r_plan.req.nlen_bytes = static_cast<uint32_t>(nlen_b);
	r_plan.req.rgba8_bytes = static_cast<uint32_t>(rgba8_b);
	r_plan.req.bc_out_bytes = static_cast<uint32_t>(p_cur.bc);
	r_plan.req.bc_rdo_bytes = p_is_rdo ? static_cast<uint32_t>(p_cur.bc) : 0u;
	r_plan.bc_out_bytes = static_cast<uint32_t>(p_cur.bc);
	r_plan.has_pong = (p_cur.pong > 0);
	if (r_plan.max_gpu_mips > 1 || r_plan.max_dilate_mips > 2) {
		r_plan.uniform_mask |= USET_DS_PING_TO_PONG;
	}
	if (r_plan.max_gpu_mips > 2 || r_plan.max_dilate_mips > 1) {
		r_plan.uniform_mask |= USET_DS_PONG_TO_PING;
	}
	if (r_plan.has_gpu_mip_gen) {
		r_plan.uniform_mask |= USET_FIN_PING;
	}
	if (r_plan.has_pong) {
		r_plan.uniform_mask |= USET_FIN_PONG;
	}
	if (p_is_rdo) {
		r_plan.uniform_mask |= USET_BC_RDO;
	}
	return true;
}

bool build_wave_plan(const WaveExecParams &p_params, WavePlan &r_plan) {
	const PreparedBatch &batch = *p_params.batch;
	const Vector<int> &indices = *p_params.wave_indices;
	const int wave_count = indices.size();
	r_plan.jobs.resize(wave_count);
	r_plan.is_rdo_wave = p_params.is_rdo_wave;

	WaveCursorState cur;
	for (int w = 0; w < wave_count; w++) {
		const int prep_idx = indices[w];
		const PreparedGpuJob &job = batch.prepared[prep_idx];
		const uint32_t bc_bit = bc_shader_mask_bit(job.format);
		if (job.use_rdo != p_params.is_rdo_wave || bc_bit == 0u) {
			return false;
		}
		r_plan.uniform_mask |= bc_bit;

		WaveJobLayout &lay = r_plan.jobs.write[w];
		lay.prepared_idx = prep_idx;
		plan_job_mips(job, lay, cur);

		if (job.gpu_mip_gen) {
			r_plan.has_gpu_mip_gen = true;
			r_plan.max_gpu_mips = std::max(r_plan.max_gpu_mips, job.mip_count);
			cur.has_normal_ds |= ((job.mip_flags & MIP_FLAG_NORMAL) != 0u && job.mip_count > 1);
			if ((job.mip_flags & MIP_FLAG_ALPHA_WEIGHTED) != 0u && (job.mip_flags & MIP_FLAG_NORMAL) == 0u && job.mip_count > 1) {
				r_plan.max_dilate_mips = std::max(r_plan.max_dilate_mips, job.mip_count);
			}
		}
	}
	return finalize_wave_plan_budget(cur, p_params.is_rdo_wave, r_plan);
}

bool upload_wave_inputs(RenderingDevice *p_rd, const GpuArena &p_arena, const PreparedBatch &p_batch, const WavePlan &p_plan) {
	for (int w = 0; w < p_plan.jobs.size(); w++) {
		const WaveJobLayout &lay = p_plan.jobs[w];
		const PreparedGpuJob &job = p_batch.prepared[lay.prepared_idx];
		if (job.gpu_mip_gen) {
			const uint32_t mip0_bytes = static_cast<uint32_t>(job.width) * static_cast<uint32_t>(job.height) * 16u;
			const uint64_t dst_off = static_cast<uint64_t>(lay.ping_base) * 16ull;
			if (static_cast<uint64_t>(job.mip0_rgba.size()) * sizeof(float) != mip0_bytes ||
					dst_off + mip0_bytes > p_arena.mip_ping_bytes) {
				return false;
			}
			if (p_rd->buffer_update(p_arena.mip_ping_buf, static_cast<uint32_t>(dst_off), mip0_bytes, job.mip0_rgba.ptr()) != OK) {
				return false;
			}
		} else {
			const uint32_t chain_bytes = job.total_rgba8_texels * 4u;
			const uint64_t dst_off = static_cast<uint64_t>(lay.rgba8_base) * 4ull;
			if (job.rgba8_chain.size() != static_cast<int64_t>(chain_bytes) ||
					dst_off + chain_bytes > p_arena.rgba8_chain_bytes) {
				return false;
			}
			if (p_rd->buffer_update(p_arena.rgba8_chain_buf, static_cast<uint32_t>(dst_off), chain_bytes, job.rgba8_chain.ptr()) != OK) {
				return false;
			}
		}
	}
	return true;
}

struct DispatchContext {
	RenderingDevice *rd = nullptr;
	RenderingDevice::ComputeListID cl = 0;
	const BakerGpuPipelines *pipelines = nullptr;
	const GpuArena *arena = nullptr;
	const PreparedBatch *batch = nullptr;
	const WavePlan *plan = nullptr;
};

void record_mip_downsample_pass(const DispatchContext &p_ctx) {
	if (p_ctx.plan->max_gpu_mips <= 1) {
		return;
	}
	p_ctx.rd->compute_list_bind_compute_pipeline(p_ctx.cl, p_ctx.pipelines->get(SHADER_MIP_DOWNSAMPLE).pipeline);
	for (int k = 0; k < p_ctx.plan->max_gpu_mips - 1; k++) {
		const RID uset = ((k & 1) == 0) ? p_ctx.arena->ds_ping_to_pong_set : p_ctx.arena->ds_pong_to_ping_set;
		p_ctx.rd->compute_list_bind_uniform_set(p_ctx.cl, uset, 0);
		for (int w = 0; w < p_ctx.plan->jobs.size(); w++) {
			const WaveJobLayout &lay = p_ctx.plan->jobs[w];
			const PreparedGpuJob &job = p_ctx.batch->prepared[lay.prepared_idx];
			if (!job.gpu_mip_gen || k + 1 >= job.mip_count) {
				continue;
			}
			const MipSliceLayout &src_m = lay.mips[k];
			const MipSliceLayout &dst_m = lay.mips[k + 1];
			MipPushConstants pc;
			pc.src_w = src_m.width;
			pc.src_h = src_m.height;
			pc.dst_w = dst_m.width;
			pc.dst_h = dst_m.height;
			pc.flags = job.mip_flags & ~MIP_INTERNAL_FLAG_DILATE;
			pc.src_offset_u32 = src_m.float_offset_u32;
			pc.dst_offset_u32 = dst_m.float_offset_u32;
			p_ctx.rd->compute_list_set_push_constant(p_ctx.cl, &pc, sizeof(pc));
			p_ctx.rd->compute_list_dispatch(p_ctx.cl, (pc.dst_w + 7u) / 8u, (pc.dst_h + 7u) / 8u, 1u);
		}
		p_ctx.rd->compute_list_add_barrier(p_ctx.cl);
	}
}

void record_alpha_dilate_pass(const DispatchContext &p_ctx) {
	if (p_ctx.plan->max_dilate_mips <= 1) {
		return;
	}
	p_ctx.rd->compute_list_bind_compute_pipeline(p_ctx.cl, p_ctx.pipelines->get(SHADER_MIP_DOWNSAMPLE).pipeline);
	for (int k = p_ctx.plan->max_dilate_mips - 2; k >= 0; k--) {
		const RID uset = ((k & 1) == 0) ? p_ctx.arena->ds_pong_to_ping_set : p_ctx.arena->ds_ping_to_pong_set;
		p_ctx.rd->compute_list_bind_uniform_set(p_ctx.cl, uset, 0);
		for (int w = 0; w < p_ctx.plan->jobs.size(); w++) {
			const WaveJobLayout &lay = p_ctx.plan->jobs[w];
			const PreparedGpuJob &job = p_ctx.batch->prepared[lay.prepared_idx];
			if (!job.gpu_mip_gen || (job.mip_flags & MIP_FLAG_ALPHA_WEIGHTED) == 0u ||
					(job.mip_flags & MIP_FLAG_NORMAL) != 0u || k + 1 >= job.mip_count) {
				continue;
			}
			const MipSliceLayout &parent_m = lay.mips[k + 1];
			const MipSliceLayout &child_m = lay.mips[k];
			MipPushConstants pc;
			pc.src_w = parent_m.width;
			pc.src_h = parent_m.height;
			pc.dst_w = child_m.width;
			pc.dst_h = child_m.height;
			pc.flags = (job.mip_flags & ~MIP_INTERNAL_FLAG_DILATE) | MIP_INTERNAL_FLAG_DILATE;
			pc.src_offset_u32 = parent_m.float_offset_u32;
			pc.dst_offset_u32 = child_m.float_offset_u32;
			p_ctx.rd->compute_list_set_push_constant(p_ctx.cl, &pc, sizeof(pc));
			p_ctx.rd->compute_list_dispatch(p_ctx.cl, (pc.dst_w + 7u) / 8u, (pc.dst_h + 7u) / 8u, 1u);
		}
		p_ctx.rd->compute_list_add_barrier(p_ctx.cl);
	}
}

void record_mip_finalize_pass(const DispatchContext &p_ctx) {
	if (!p_ctx.plan->has_gpu_mip_gen) {
		return;
	}
	p_ctx.rd->compute_list_bind_compute_pipeline(p_ctx.cl, p_ctx.pipelines->get(SHADER_MIP_FINALIZE).pipeline);
	const int parities = p_ctx.plan->has_pong ? 2 : 1;
	for (int parity = 0; parity < parities; parity++) {
		p_ctx.rd->compute_list_bind_uniform_set(p_ctx.cl, (parity == 0) ? p_ctx.arena->fin_ping_set : p_ctx.arena->fin_pong_set, 0);
		for (int w = 0; w < p_ctx.plan->jobs.size(); w++) {
			const WaveJobLayout &lay = p_ctx.plan->jobs[w];
			const PreparedGpuJob &job = p_ctx.batch->prepared[lay.prepared_idx];
			if (!job.gpu_mip_gen) {
				continue;
			}
			for (int k = parity; k < job.mip_count; k += 2) {
				const MipSliceLayout &m = lay.mips[k];
				MipPushConstants pc;
				pc.src_w = m.width;
				pc.src_h = m.height;
				pc.dst_w = m.width;
				pc.dst_h = m.height;
				pc.flags = job.mip_flags & ~MIP_INTERNAL_FLAG_DILATE;
				pc.src_offset_u32 = m.float_offset_u32;
				pc.dst_offset_u32 = m.rgba8_offset_u32;
				p_ctx.rd->compute_list_set_push_constant(p_ctx.cl, &pc, sizeof(pc));
				p_ctx.rd->compute_list_dispatch(p_ctx.cl, (pc.dst_w + 7u) / 8u, (pc.dst_h + 7u) / 8u, 1u);
			}
		}
	}
	p_ctx.rd->compute_list_add_barrier(p_ctx.cl);
}

BcEncodePushConstants make_bc_push_constants(const PreparedGpuJob &p_job, const MipSliceLayout &p_mip) {
	BcEncodePushConstants pc;
	pc.width = p_mip.width;
	pc.height = p_mip.height;
	pc.blocks_x = (pc.width + 3u) / 4u;
	pc.blocks_y = (pc.height + 3u) / 4u;
	pc.format = static_cast<uint32_t>(p_job.format);
	pc.src_offset_u32 = p_mip.rgba8_offset_u32;
	pc.out_offset_u32 = p_mip.bc_byte_offset / 4u;
	pc.rdo_lambda = p_job.rdo_lambda;
	pc.max_block_sse = p_job.rdo_lambda * 640.0f;
	pc.bonus = p_job.rdo_lambda * 480.0f;
	return pc;
}

void record_bc_encode_pass(const DispatchContext &p_ctx) {
	struct ShaderGroup {
		BakerShaderId shader;
		uint32_t mask_bit;
		RID uset;
	};
	const ShaderGroup groups[3] = {
		{ SHADER_BC1_BC3_ENCODE, USET_BC1_BC3, p_ctx.arena->bc1_bc3_set },
		{ SHADER_BC_RGTC_ENCODE, USET_BC_RGTC, p_ctx.arena->bc_rgtc_set },
		{ SHADER_BC7_MODE6_MODE1, USET_BC7, p_ctx.arena->bc7_set },
	};
	for (int g = 0; g < 3; g++) {
		if ((p_ctx.plan->uniform_mask & groups[g].mask_bit) == 0u) {
			continue;
		}
		p_ctx.rd->compute_list_bind_compute_pipeline(p_ctx.cl, p_ctx.pipelines->get(groups[g].shader).pipeline);
		p_ctx.rd->compute_list_bind_uniform_set(p_ctx.cl, groups[g].uset, 0);
		for (int w = 0; w < p_ctx.plan->jobs.size(); w++) {
			const WaveJobLayout &lay = p_ctx.plan->jobs[w];
			const PreparedGpuJob &job = p_ctx.batch->prepared[lay.prepared_idx];
			if (format_to_bc_shader(job.format) != groups[g].shader) {
				continue;
			}
			for (int k = 0; k < job.mip_count; k++) {
				const BcEncodePushConstants pc = make_bc_push_constants(job, lay.mips[k]);
				p_ctx.rd->compute_list_set_push_constant(p_ctx.cl, &pc, sizeof(pc));
				p_ctx.rd->compute_list_dispatch(p_ctx.cl, (pc.blocks_x + 7u) / 8u, (pc.blocks_y + 7u) / 8u, 1u);
			}
		}
	}
}

void record_bc_rdo_pass(const DispatchContext &p_ctx) {
	if (!p_ctx.plan->is_rdo_wave) {
		return;
	}
	p_ctx.rd->compute_list_add_barrier(p_ctx.cl);
	p_ctx.rd->compute_list_bind_compute_pipeline(p_ctx.cl, p_ctx.pipelines->get(SHADER_BC_RDO_TILE_MATCH).pipeline);
	p_ctx.rd->compute_list_bind_uniform_set(p_ctx.cl, p_ctx.arena->bc_rdo_set, 0);
	for (int w = 0; w < p_ctx.plan->jobs.size(); w++) {
		const WaveJobLayout &lay = p_ctx.plan->jobs[w];
		const PreparedGpuJob &job = p_ctx.batch->prepared[lay.prepared_idx];
		for (int k = 0; k < job.mip_count; k++) {
			const BcEncodePushConstants pc = make_bc_push_constants(job, lay.mips[k]);
			p_ctx.rd->compute_list_set_push_constant(p_ctx.cl, &pc, sizeof(pc));
			p_ctx.rd->compute_list_dispatch(p_ctx.cl, (pc.blocks_x + 15u) / 16u, (pc.blocks_y + 7u) / 8u, 1u);
		}
	}
}

bool readback_and_slice_wave(
		RenderingDevice *p_rd,
		const GpuArena &p_arena,
		const WavePlan &p_plan,
		const PreparedBatch &p_batch,
		Vector<BakeJobResult> &r_results) {
	const RID readback_buf = p_plan.is_rdo_wave ? p_arena.bc_rdo_buf : p_arena.bc_out_buf;
	const Vector<uint8_t> packed_out = p_rd->buffer_get_data(readback_buf, 0u, p_plan.bc_out_bytes);
	if (packed_out.size() != static_cast<int64_t>(p_plan.bc_out_bytes)) {
		return false;
	}
	const uint8_t *packed_ptr = packed_out.ptr();
	BakeJobResult *res_ptr = r_results.ptrw();
	for (int w = 0; w < p_plan.jobs.size(); w++) {
		const WaveJobLayout &lay = p_plan.jobs[w];
		const PreparedGpuJob &job = p_batch.prepared[lay.prepared_idx];
		BakeJobResult &res = res_ptr[job.original_index];
		res.job_id = job.job_id;
		res.width = job.width;
		res.height = job.height;
		res.mip_count = job.mip_count;
		res.status = OK;
		if (res.data.resize(static_cast<int64_t>(job.total_bc_bytes)) != OK ||
				res.data.size() < static_cast<int64_t>(job.total_bc_bytes)) {
			res.data.clear();
			res.mip_count = 0;
			res.status = ERR_OUT_OF_MEMORY;
			return false;
		}
		if (job.total_bc_bytes > 0) {
			std::memcpy(res.data.ptrw(), packed_ptr + lay.bc_byte_base, static_cast<size_t>(job.total_bc_bytes));
		}
	}
	return true;
}
#endif

} // namespace

void GpuArena::release_uniform_sets(RenderingDevice *p_rd) {
#ifdef RD_ENABLED
	if (p_rd == nullptr) {
		return;
	}
	free_if_valid(p_rd, ds_ping_to_pong_set);
	free_if_valid(p_rd, ds_pong_to_ping_set);
	free_if_valid(p_rd, fin_ping_set);
	free_if_valid(p_rd, fin_pong_set);
	free_if_valid(p_rd, bc1_bc3_set);
	free_if_valid(p_rd, bc_rgtc_set);
	free_if_valid(p_rd, bc7_set);
	free_if_valid(p_rd, bc_rdo_set);
	free_if_valid(p_rd, fft_slope_set);
	free_if_valid(p_rd, fft_ping_to_pong_set);
	free_if_valid(p_rd, fft_pong_to_ping_set);
	free_if_valid(p_rd, fft_ping_to_out_set);
	free_if_valid(p_rd, fft_poisson_set);
#else
	(void)p_rd;
#endif
}

void GpuArena::release_all(RenderingDevice *p_rd) {
#ifdef RD_ENABLED
	if (p_rd != nullptr) {
		release_uniform_sets(p_rd);
		free_if_valid(p_rd, mip_ping_buf);
		free_if_valid(p_rd, mip_pong_buf);
		free_if_valid(p_rd, nlen_buf);
		free_if_valid(p_rd, rgba8_chain_buf);
		free_if_valid(p_rd, bc_out_buf);
		free_if_valid(p_rd, bc_rdo_buf);
	}
#else
	(void)p_rd;
#endif
	mip_ping_bytes = 0;
	mip_pong_bytes = 0;
	nlen_bytes = 0;
	rgba8_chain_bytes = 0;
	bc_out_bytes = 0;
	bc_rdo_bytes = 0;
}

void GpuArena::trim_to_budget(RenderingDevice *p_rd, uint64_t p_budget_bytes) {
	const uint64_t total = uint64_t(mip_ping_bytes) + uint64_t(mip_pong_bytes) + uint64_t(nlen_bytes) +
			uint64_t(rgba8_chain_bytes) + uint64_t(bc_out_bytes) + uint64_t(bc_rdo_bytes);
	if (total > p_budget_bytes) {
		release_all(p_rd);
#ifdef RD_ENABLED
		if (p_rd != nullptr) {
			// Flush deferred resource frees on the local RenderingDevice before going idle.
			p_rd->submit();
			p_rd->sync();
		}
#endif
	}
}

#ifdef RD_ENABLED
static bool compute_arena_target_sizes(const uint32_t p_req[6], const uint32_t p_cur[6], uint64_t p_budget_bytes, uint32_t r_target[6]) {
	uint64_t req_sum = 0;
	for (int i = 0; i < 6; i++) {
		if (static_cast<uint64_t>(p_req[i]) > kMaxSingleBufferBytes) {
			return false;
		}
		req_sum += static_cast<uint64_t>(p_req[i]);
	}
	if (req_sum > p_budget_bytes) {
		return false;
	}

	uint64_t target_sum = 0;
	for (int i = 0; i < 6; i++) {
		r_target[i] = (p_cur[i] >= p_req[i]) ? p_cur[i] : p_req[i];
		target_sum += static_cast<uint64_t>(r_target[i]);
	}
	if (target_sum > p_budget_bytes) {
		target_sum = 0;
		for (int i = 0; i < 6; i++) {
			r_target[i] = p_req[i];
			target_sum += static_cast<uint64_t>(r_target[i]);
		}
	}
	for (int i = 0; i < 6; i++) {
		if (p_req[i] <= p_cur[i]) {
			continue;
		}
		const uint64_t grown = align_up_16_u64(static_cast<uint64_t>(p_req[i]) + static_cast<uint64_t>(p_req[i]) / 4ull);
		const uint64_t extra = grown - static_cast<uint64_t>(r_target[i]);
		if (grown <= kMaxSingleBufferBytes && target_sum + extra <= p_budget_bytes) {
			r_target[i] = static_cast<uint32_t>(grown);
			target_sum += extra;
		}
	}
	return true;
}
#endif

bool GpuArena::ensure_capacity(RenderingDevice *p_rd, const ArenaRequest &p_req, uint64_t p_budget_bytes) {
#ifdef RD_ENABLED
	if (p_rd == nullptr) {
		return false;
	}
	const uint32_t req[6] = {
		p_req.ping_bytes > 0 ? align_up_16_u32(p_req.ping_bytes) : 0u,
		p_req.pong_bytes > 0 ? align_up_16_u32(p_req.pong_bytes) : 0u,
		p_req.nlen_bytes > 0 ? align_up_16_u32(p_req.nlen_bytes) : 0u,
		p_req.rgba8_bytes > 0 ? align_up_16_u32(p_req.rgba8_bytes) : 0u,
		p_req.bc_out_bytes > 0 ? align_up_16_u32(p_req.bc_out_bytes) : 0u,
		p_req.bc_rdo_bytes > 0 ? align_up_16_u32(p_req.bc_rdo_bytes) : 0u,
	};
	const uint32_t cur_vals[6] = { mip_ping_bytes, mip_pong_bytes, nlen_bytes, rgba8_chain_bytes, bc_out_bytes, bc_rdo_bytes };
	uint32_t target[6];
	if (!compute_arena_target_sizes(req, cur_vals, p_budget_bytes, target)) {
		return false;
	}

	RID *bufs[6] = { &mip_ping_buf, &mip_pong_buf, &nlen_buf, &rgba8_chain_buf, &bc_out_buf, &bc_rdo_buf };
	uint32_t *cur[6] = { &mip_ping_bytes, &mip_pong_bytes, &nlen_bytes, &rgba8_chain_bytes, &bc_out_bytes, &bc_rdo_bytes };
	bool any_changed = false;
	for (int i = 0; i < 6; i++) {
		if (target[i] != *cur[i] || (target[i] > 0 && bufs[i]->is_null())) {
			any_changed = true;
			break;
		}
	}
	if (!any_changed) {
		return true;
	}

	release_uniform_sets(p_rd);
	for (int i = 0; i < 6; i++) {
		if (target[i] == *cur[i] && (target[i] == 0 || bufs[i]->is_valid())) {
			continue;
		}
		free_if_valid(p_rd, *bufs[i]);
		*cur[i] = 0u;
		if (target[i] > 0u) {
			*bufs[i] = p_rd->storage_buffer_create(target[i]);
			if (bufs[i]->is_null()) {
				release_all(p_rd);
				return false;
			}
			*cur[i] = target[i];
		}
	}
	return true;
#else
	(void)p_rd;
	(void)p_req;
	(void)p_budget_bytes;
	return false;
#endif
}

bool GpuArena::ensure_fft_uniform_sets(RenderingDevice *p_rd, const BakerGpuPipelines &p_pipelines, uint32_t p_needed_mask) {
#ifdef RD_ENABLED
	if ((p_needed_mask & USET_FFT_SLOPE) != 0u &&
			!ensure_ssbo_set_2(p_rd, fft_slope_set, p_pipelines.get(SHADER_HEIGHT_SLOPE_PACK).shader, rgba8_chain_buf, mip_ping_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_FFT_PING_TO_PONG) != 0u &&
			!ensure_ssbo_set_2(p_rd, fft_ping_to_pong_set, p_pipelines.get(SHADER_HEIGHT_FFT_ROW).shader, mip_ping_buf, mip_pong_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_FFT_PONG_TO_PING) != 0u &&
			!ensure_ssbo_set_2(p_rd, fft_pong_to_ping_set, p_pipelines.get(SHADER_HEIGHT_FFT_ROW).shader, mip_pong_buf, mip_ping_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_FFT_PING_TO_OUT) != 0u &&
			!ensure_ssbo_set_2(p_rd, fft_ping_to_out_set, p_pipelines.get(SHADER_HEIGHT_FFT_ROW).shader, mip_ping_buf, bc_out_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_FFT_POISSON) != 0u &&
			!ensure_ssbo_set_3(p_rd, fft_poisson_set, p_pipelines.get(SHADER_HEIGHT_POISSON_SOLVE).shader, mip_ping_buf, mip_pong_buf, nlen_buf)) {
		return false;
	}
	return true;
#else
	(void)p_rd;
	(void)p_pipelines;
	(void)p_needed_mask;
	return false;
#endif
}

bool GpuArena::ensure_uniform_sets(RenderingDevice *p_rd, const BakerGpuPipelines &p_pipelines, uint32_t p_needed_mask) {
#ifdef RD_ENABLED
	if ((p_needed_mask & USET_DS_PING_TO_PONG) != 0u &&
			!ensure_ssbo_set_3(p_rd, ds_ping_to_pong_set, p_pipelines.get(SHADER_MIP_DOWNSAMPLE).shader, mip_ping_buf, mip_pong_buf, nlen_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_DS_PONG_TO_PING) != 0u &&
			!ensure_ssbo_set_3(p_rd, ds_pong_to_ping_set, p_pipelines.get(SHADER_MIP_DOWNSAMPLE).shader, mip_pong_buf, mip_ping_buf, nlen_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_FIN_PING) != 0u &&
			!ensure_ssbo_set_2(p_rd, fin_ping_set, p_pipelines.get(SHADER_MIP_FINALIZE).shader, mip_ping_buf, rgba8_chain_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_FIN_PONG) != 0u &&
			!ensure_ssbo_set_2(p_rd, fin_pong_set, p_pipelines.get(SHADER_MIP_FINALIZE).shader, mip_pong_buf, rgba8_chain_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_BC1_BC3) != 0u &&
			!ensure_ssbo_set_2(p_rd, bc1_bc3_set, p_pipelines.get(SHADER_BC1_BC3_ENCODE).shader, rgba8_chain_buf, bc_out_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_BC_RGTC) != 0u &&
			!ensure_ssbo_set_2(p_rd, bc_rgtc_set, p_pipelines.get(SHADER_BC_RGTC_ENCODE).shader, rgba8_chain_buf, bc_out_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_BC7) != 0u &&
			!ensure_ssbo_set_2(p_rd, bc7_set, p_pipelines.get(SHADER_BC7_MODE6_MODE1).shader, rgba8_chain_buf, bc_out_buf)) {
		return false;
	}
	if ((p_needed_mask & USET_BC_RDO) != 0u &&
			!ensure_ssbo_set_3(p_rd, bc_rdo_set, p_pipelines.get(SHADER_BC_RDO_TILE_MATCH).shader, bc_out_buf, bc_rdo_buf, rgba8_chain_buf)) {
		return false;
	}
	return ensure_fft_uniform_sets(p_rd, p_pipelines, p_needed_mask);
#else
	(void)p_rd;
	(void)p_pipelines;
	(void)p_needed_mask;
	return false;
#endif
}

bool execute_gpu_wave(
		RenderingDevice *p_rd,
		const BakerGpuPipelines &p_pipelines,
		GpuArena &r_arena,
		const WaveExecParams &p_params) {
#ifdef RD_ENABLED
	if (p_rd == nullptr || p_params.batch == nullptr || p_params.wave_indices == nullptr ||
			p_params.results == nullptr || p_params.wave_indices->is_empty()) {
		return false;
	}

	WavePlan plan;
	if (!build_wave_plan(p_params, plan)) {
		return false;
	}
	if (!r_arena.ensure_capacity(p_rd, plan.req, p_params.budget_bytes)) {
		return false;
	}
	if (!r_arena.ensure_uniform_sets(p_rd, p_pipelines, plan.uniform_mask)) {
		return false;
	}
	if (!upload_wave_inputs(p_rd, r_arena, *p_params.batch, plan)) {
		return false;
	}

	// Host inputs are now staged in GPU VRAM; release them immediately to keep host RAM bounded.
	for (int w = 0; w < plan.jobs.size(); w++) {
		PreparedGpuJob &job = p_params.batch->prepared_ptr[plan.jobs[w].prepared_idx];
		job.mip0_rgba.clear();
		job.rgba8_chain.clear();
	}

	const RenderingDevice::ComputeListID cl = p_rd->compute_list_begin();
	const DispatchContext dctx{ p_rd, cl, &p_pipelines, &r_arena, p_params.batch, &plan };
	record_mip_downsample_pass(dctx);
	record_alpha_dilate_pass(dctx);
	record_mip_finalize_pass(dctx);
	record_bc_encode_pass(dctx);
	record_bc_rdo_pass(dctx);
	p_rd->compute_list_end();

	p_rd->submit();
	p_rd->sync();

	return readback_and_slice_wave(p_rd, r_arena, plan, *p_params.batch, *p_params.results);
#else
	(void)p_rd;
	(void)p_pipelines;
	(void)r_arena;
	(void)p_params;
	return false;
#endif
}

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
