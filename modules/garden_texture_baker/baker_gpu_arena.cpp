/**************************************************************************/
/*  baker_gpu_arena.cpp                                                   */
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
	}
	for (int i = 0; i < 6; i++) {
		if (target[i] == 0u || *cur[i] == target[i]) {
			continue;
		}
		*bufs[i] = p_rd->storage_buffer_create(target[i]);
		if (bufs[i]->is_null()) {
			release_all(p_rd);
			return false;
		}
		*cur[i] = target[i];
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

} // namespace GardenBaker
