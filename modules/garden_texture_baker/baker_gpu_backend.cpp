/**************************************************************************/
/*  baker_gpu_backend.cpp                                                 */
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

#include "baker_cpu_mip.h"

#include "core/config/project_settings.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"

#include <algorithm>
#include <cstring>

#ifdef RD_ENABLED
#include "servers/rendering/rendering_context_driver.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server.h"

#ifdef VULKAN_ENABLED
#include "drivers/vulkan/rendering_context_driver_vulkan.h"
#endif
#endif

namespace GardenBaker {

namespace {

constexpr uint64_t kMaxSingleBufferBytes = 1920ull * 1024ull * 1024ull;

inline uint64_t align_up_16_u64(uint64_t p_v) {
	return (p_v + 15ull) & ~15ull;
}

inline uint32_t align_up_16_u32(uint32_t p_v) {
	return (p_v + 15u) & ~15u;
}

bool is_cpu_forced_by_env_or_settings() {
	if (OS::get_singleton() && OS::get_singleton()->get_environment("GARDEN_BAKER_CPU") == "1") {
		return true;
	}
	if (ProjectSettings::get_singleton() &&
			ProjectSettings::get_singleton()->has_setting("garden/baker/force_cpu") &&
			bool(ProjectSettings::get_singleton()->get_setting("garden/baker/force_cpu"))) {
		return true;
	}
	return false;
}

BakerShaderId format_to_bc_shader(BakeFormat p_format) {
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

inline bool shader_mask_has(uint32_t p_mask, BakerShaderId p_id) {
	return p_id < SHADER_MAX && ((p_mask & (1u << static_cast<uint32_t>(p_id))) != 0u);
}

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

bool metrics_fit_budget(const JobBufferMetrics &p_m, uint32_t p_mip_flags, int p_mip_count, bool p_gpu_mip_gen, bool p_use_rdo, uint64_t p_budget_bytes) {
	if (!p_m.valid) {
		return false;
	}
	const uint64_t ping_bytes = p_gpu_mip_gen ? align_up_16_u64(p_m.ping_texels * 16ull) : 0ull;
	const uint64_t pong_bytes = (p_gpu_mip_gen && p_m.pong_texels > 0) ? align_up_16_u64(p_m.pong_texels * 16ull) : 0ull;
	const bool has_normal_ds = p_gpu_mip_gen && p_mip_count > 1 && ((p_mip_flags & MIP_FLAG_NORMAL) != 0u);
	const uint64_t nlen_bytes = (p_gpu_mip_gen && p_m.pong_texels > 0)
			? (has_normal_ds ? align_up_16_u64(std::max(p_m.ping_texels, p_m.pong_texels) * 4ull) : 16ull)
			: 0ull;
	const uint64_t rgba8_bytes = align_up_16_u64(p_m.rgba8_texels * 4ull);
	const uint64_t bc_out_bytes = align_up_16_u64(p_m.bc_bytes);
	const uint64_t bc_rdo_bytes = p_use_rdo ? bc_out_bytes : 0ull;

	if (ping_bytes > kMaxSingleBufferBytes || pong_bytes > kMaxSingleBufferBytes ||
			nlen_bytes > kMaxSingleBufferBytes || rgba8_bytes > kMaxSingleBufferBytes ||
			bc_out_bytes > kMaxSingleBufferBytes || bc_rdo_bytes > kMaxSingleBufferBytes) {
		return false;
	}
	const uint64_t total = ping_bytes + pong_bytes + nlen_bytes + rgba8_bytes + bc_out_bytes + bc_rdo_bytes;
	return total <= p_budget_bytes;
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

struct FallbackWorkContext {
	const BakeJob *jobs = nullptr;
	const int *indices = nullptr;
	BakeJobResult *results = nullptr;
};

void run_fallback_item_cb(void *p_userdata, uint32_t p_i) {
	FallbackWorkContext *ctx = static_cast<FallbackWorkContext *>(p_userdata);
	const int orig_idx = ctx->indices[p_i];
	BakerCpuBackend::execute_single_job(ctx->jobs[orig_idx], ctx->results[orig_idx]);
}

void run_cpu_fallback_for_indices(const Vector<BakeJob> &p_jobs, const Vector<int> &p_indices, Vector<BakeJobResult> &r_results) {
	const int n = p_indices.size();
	if (n == 0) {
		return;
	}
	BakeJobResult *results_ptr = r_results.ptrw();
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool on_pool_worker = (wtp != nullptr) &&
			(wtp->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
					wtp->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);
	if (wtp != nullptr && n > 1 && !on_pool_worker) {
		FallbackWorkContext ctx{ p_jobs.ptr(), p_indices.ptr(), results_ptr };
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(
				&run_fallback_item_cb, &ctx, n, -1, true, "GardenBakerCpuFallback");
		wtp->wait_for_group_task_completion(gid);
	} else {
		for (int i = 0; i < n; i++) {
			const int orig_idx = p_indices[i];
			BakerCpuBackend::execute_single_job(p_jobs[orig_idx], results_ptr[orig_idx]);
		}
	}
}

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
#endif

} // namespace

void BakerGpuBackend::GpuArena::release_uniform_sets(RenderingDevice *p_rd) {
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
#else
	(void)p_rd;
#endif
}

void BakerGpuBackend::GpuArena::release_all(RenderingDevice *p_rd) {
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

BakerGpuBackend::~BakerGpuBackend() {
	shutdown();
}

void BakerGpuBackend::set_vram_budget_mb(int p_budget_mb) {
	const int clamped = std::max(128, std::min(1920, p_budget_mb));
	vram_budget_mb.store(static_cast<int64_t>(clamped), std::memory_order_relaxed);
	MutexLock<BinaryMutex> lock(queue_mutex);
	cpu_fallback.set_vram_budget_mb(clamped);
}

int BakerGpuBackend::get_vram_budget_mb() const {
	return static_cast<int>(vram_budget_mb.load(std::memory_order_relaxed));
}

bool BakerGpuBackend::is_gpu_backend() const {
	MutexLock<BinaryMutex> lock(queue_mutex);
	return initialized;
}

String BakerGpuBackend::get_backend_name() const {
	MutexLock<BinaryMutex> lock(queue_mutex);
	if (!initialized) {
		return "Vulkan Compute (Unavailable)";
	}
	return device_name.is_empty() ? String("Vulkan Compute") : ("Vulkan Compute (" + device_name + ")");
}

void BakerGpuBackend::_gpu_thread_entry(void *p_userdata) {
	static_cast<BakerGpuBackend *>(p_userdata)->_gpu_thread_loop();
}

void BakerGpuBackend::_init_on_gpu_thread() {
#ifdef RD_ENABLED
	if (RenderingServer::get_singleton() != nullptr) {
		rd = RenderingServer::get_singleton()->create_local_rendering_device();
	}

#ifdef VULKAN_ENABLED
	if (rd == nullptr) {
		rcd = memnew(RenderingContextDriverVulkan);
		rd = memnew(RenderingDevice);
		Error err = rcd->initialize();
		if (err == OK) {
			err = rd->initialize(rcd);
		}
		if (err != OK) {
			memdelete(rd);
			memdelete(rcd);
			rd = nullptr;
			rcd = nullptr;
		}
	}
#endif

	if (rd != nullptr && pipelines.compile_available(rd) > 0) {
		uint32_t mask = 0u;
		for (int i = 0; i < SHADER_MAX; i++) {
			if (pipelines.is_ready(static_cast<BakerShaderId>(i))) {
				mask |= (1u << static_cast<uint32_t>(i));
			}
		}
		ready_shader_mask.store(mask, std::memory_order_release);
		device_name = rd->get_device_name();
		initialized = true;
	} else {
		_release_on_gpu_thread();
	}
#endif
}

void BakerGpuBackend::_release_on_gpu_thread() {
#ifdef RD_ENABLED
	arena.release_all(rd);
	pipelines.release_all(rd);
	if (rd != nullptr) {
		memdelete(rd);
		rd = nullptr;
	}
	if (rcd != nullptr) {
		memdelete(rcd);
		rcd = nullptr;
	}
#endif
	ready_shader_mask.store(0u, std::memory_order_release);
	initialized = false;
	device_name = String();
}

void BakerGpuBackend::_gpu_thread_loop() {
	_init_on_gpu_thread();
	{
		MutexLock<BinaryMutex> lock(queue_mutex);
		init_finished = true;
		done_cv.notify_all();
	}

	if (!initialized) {
		return;
	}

	while (true) {
		const PreparedBatch *prepared = nullptr;
		const Vector<int> *gpu_indices = nullptr;
		Vector<BakeJobResult> *results = nullptr;
		Vector<int> *fallback_indices = nullptr;
		{
			MutexLock<BinaryMutex> lock(queue_mutex);
			while (!batch_pending && !shutdown_requested) {
				queue_cv.wait(lock);
			}
			if (shutdown_requested) {
				if (batch_pending) {
					batch_pending = false;
					pending_status = ERR_UNAVAILABLE;
					done_cv.notify_all();
				}
				break;
			}
			prepared = pending_prepared;
			gpu_indices = pending_gpu_indices;
			results = pending_results;
			fallback_indices = pending_fallback_indices;
			batch_pending = false;
			gpu_busy = true;
		}

		const Error err = _execute_prepared_on_gpu_thread(*prepared, *gpu_indices, *results, *fallback_indices);

		{
			MutexLock<BinaryMutex> lock(queue_mutex);
			pending_status = err;
			gpu_busy = false;
			batch_done = true;
			done_cv.notify_all();
		}
	}

	_release_on_gpu_thread();
}

bool BakerGpuBackend::initialize() {
	bool needs_join = false;
	bool ok = false;
	{
		MutexLock<BinaryMutex> lock(queue_mutex);
		if (initialized) {
			return true;
		}
		if (is_cpu_forced_by_env_or_settings()) {
			return false;
		}
#if defined(RD_ENABLED) && defined(THREADS_ENABLED)
		init_finished = false;
		shutdown_requested = false;
		gpu_thread.start(&_gpu_thread_entry, this);
		while (!init_finished) {
			done_cv.wait(lock);
		}
		ok = initialized;
		needs_join = (!ok && gpu_thread.is_started());
#endif
	}
	if (needs_join) {
		gpu_thread.wait_to_finish();
	}
	return ok;
}

void BakerGpuBackend::shutdown() {
	{
		MutexLock<BinaryMutex> lock(queue_mutex);
		if (!gpu_thread.is_started()) {
			return;
		}
		shutdown_requested = true;
		queue_cv.notify_all();
		done_cv.notify_all();
	}
	gpu_thread.wait_to_finish();
}

bool BakerGpuBackend::_ensure_arena_capacity(
		uint32_t p_req_ping,
		uint32_t p_req_pong,
		uint32_t p_req_nlen,
		uint32_t p_req_rgba8,
		uint32_t p_req_bc_out,
		uint32_t p_req_bc_rdo,
		uint64_t p_budget_bytes) {
#ifdef RD_ENABLED
	if (rd == nullptr) {
		return false;
	}

	const uint32_t req[6] = {
		p_req_ping > 0 ? align_up_16_u32(p_req_ping) : 0u,
		p_req_pong > 0 ? align_up_16_u32(p_req_pong) : 0u,
		p_req_nlen > 0 ? align_up_16_u32(p_req_nlen) : 0u,
		p_req_rgba8 > 0 ? align_up_16_u32(p_req_rgba8) : 0u,
		p_req_bc_out > 0 ? align_up_16_u32(p_req_bc_out) : 0u,
		p_req_bc_rdo > 0 ? align_up_16_u32(p_req_bc_rdo) : 0u,
	};

	uint64_t req_sum = 0;
	for (int i = 0; i < 6; i++) {
		if (static_cast<uint64_t>(req[i]) > kMaxSingleBufferBytes) {
			return false;
		}
		req_sum += static_cast<uint64_t>(req[i]);
	}
	if (req_sum > p_budget_bytes) {
		return false;
	}

	RID *bufs[6] = {
		&arena.mip_ping_buf,
		&arena.mip_pong_buf,
		&arena.nlen_buf,
		&arena.rgba8_chain_buf,
		&arena.bc_out_buf,
		&arena.bc_rdo_buf,
	};
	uint32_t *cur[6] = {
		&arena.mip_ping_bytes,
		&arena.mip_pong_bytes,
		&arena.nlen_bytes,
		&arena.rgba8_chain_bytes,
		&arena.bc_out_bytes,
		&arena.bc_rdo_bytes,
	};

	uint32_t target[6];
	uint64_t target_sum = 0;
	for (int i = 0; i < 6; i++) {
		target[i] = (*cur[i] >= req[i]) ? *cur[i] : req[i];
		target_sum += static_cast<uint64_t>(target[i]);
	}

	// If retaining previously-allocated oversized buffers would exceed budget, shrink unused/oversized slots first.
	if (target_sum > p_budget_bytes) {
		target_sum = 0;
		for (int i = 0; i < 6; i++) {
			target[i] = req[i];
			target_sum += static_cast<uint64_t>(target[i]);
		}
	}

	// Apply modest 1.25x growth headroom on growing slots when spare budget allows, avoiding repeated reallocs.
	for (int i = 0; i < 6; i++) {
		if (req[i] > *cur[i]) {
			const uint64_t grown = align_up_16_u64(static_cast<uint64_t>(req[i]) + static_cast<uint64_t>(req[i]) / 4ull);
			const uint64_t extra = grown - static_cast<uint64_t>(target[i]);
			if (grown <= kMaxSingleBufferBytes && target_sum + extra <= p_budget_bytes) {
				target[i] = static_cast<uint32_t>(grown);
				target_sum += extra;
			}
		}
	}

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

	// Always release uniform sets before freeing or replacing any storage buffer they reference.
	arena.release_uniform_sets(rd);
	for (int i = 0; i < 6; i++) {
		if (target[i] != *cur[i] || (target[i] > 0 && bufs[i]->is_null())) {
			free_if_valid(rd, *bufs[i]);
			*cur[i] = 0u;
			if (target[i] > 0u) {
				*bufs[i] = rd->storage_buffer_create(target[i]);
				if (bufs[i]->is_null()) {
					arena.release_all(rd);
					return false;
				}
				*cur[i] = target[i];
			}
		}
	}
	return true;
#else
	(void)p_req_ping;
	(void)p_req_pong;
	(void)p_req_nlen;
	(void)p_req_rgba8;
	(void)p_req_bc_out;
	(void)p_req_bc_rdo;
	(void)p_budget_bytes;
	return false;
#endif
}

bool BakerGpuBackend::_ensure_wave_uniform_sets(
		bool p_need_ds_p2p,
		bool p_need_ds_p2p_rev,
		bool p_need_fin_ping,
		bool p_need_fin_pong,
		bool p_need_bc1_bc3,
		bool p_need_bc_rgtc,
		bool p_need_bc7,
		bool p_need_bc_rdo) {
#ifdef RD_ENABLED
	if (p_need_ds_p2p && arena.ds_ping_to_pong_set.is_null()) {
		Vector<RenderingDevice::Uniform> u;
		u.push_back(make_ssbo_uniform(0, arena.mip_ping_buf));
		u.push_back(make_ssbo_uniform(1, arena.mip_pong_buf));
		u.push_back(make_ssbo_uniform(2, arena.nlen_buf));
		arena.ds_ping_to_pong_set = rd->uniform_set_create(u, pipelines.get(SHADER_MIP_DOWNSAMPLE).shader, 0);
		if (arena.ds_ping_to_pong_set.is_null()) {
			return false;
		}
	}
	if (p_need_ds_p2p_rev && arena.ds_pong_to_ping_set.is_null()) {
		Vector<RenderingDevice::Uniform> u;
		u.push_back(make_ssbo_uniform(0, arena.mip_pong_buf));
		u.push_back(make_ssbo_uniform(1, arena.mip_ping_buf));
		u.push_back(make_ssbo_uniform(2, arena.nlen_buf));
		arena.ds_pong_to_ping_set = rd->uniform_set_create(u, pipelines.get(SHADER_MIP_DOWNSAMPLE).shader, 0);
		if (arena.ds_pong_to_ping_set.is_null()) {
			return false;
		}
	}
	if (p_need_fin_ping && arena.fin_ping_set.is_null()) {
		Vector<RenderingDevice::Uniform> u;
		u.push_back(make_ssbo_uniform(0, arena.mip_ping_buf));
		u.push_back(make_ssbo_uniform(1, arena.rgba8_chain_buf));
		arena.fin_ping_set = rd->uniform_set_create(u, pipelines.get(SHADER_MIP_FINALIZE).shader, 0);
		if (arena.fin_ping_set.is_null()) {
			return false;
		}
	}
	if (p_need_fin_pong && arena.fin_pong_set.is_null()) {
		Vector<RenderingDevice::Uniform> u;
		u.push_back(make_ssbo_uniform(0, arena.mip_pong_buf));
		u.push_back(make_ssbo_uniform(1, arena.rgba8_chain_buf));
		arena.fin_pong_set = rd->uniform_set_create(u, pipelines.get(SHADER_MIP_FINALIZE).shader, 0);
		if (arena.fin_pong_set.is_null()) {
			return false;
		}
	}
	if (p_need_bc1_bc3 && arena.bc1_bc3_set.is_null()) {
		Vector<RenderingDevice::Uniform> u;
		u.push_back(make_ssbo_uniform(0, arena.rgba8_chain_buf));
		u.push_back(make_ssbo_uniform(1, arena.bc_out_buf));
		arena.bc1_bc3_set = rd->uniform_set_create(u, pipelines.get(SHADER_BC1_BC3_ENCODE).shader, 0);
		if (arena.bc1_bc3_set.is_null()) {
			return false;
		}
	}
	if (p_need_bc_rgtc && arena.bc_rgtc_set.is_null()) {
		Vector<RenderingDevice::Uniform> u;
		u.push_back(make_ssbo_uniform(0, arena.rgba8_chain_buf));
		u.push_back(make_ssbo_uniform(1, arena.bc_out_buf));
		arena.bc_rgtc_set = rd->uniform_set_create(u, pipelines.get(SHADER_BC_RGTC_ENCODE).shader, 0);
		if (arena.bc_rgtc_set.is_null()) {
			return false;
		}
	}
	if (p_need_bc7 && arena.bc7_set.is_null()) {
		Vector<RenderingDevice::Uniform> u;
		u.push_back(make_ssbo_uniform(0, arena.rgba8_chain_buf));
		u.push_back(make_ssbo_uniform(1, arena.bc_out_buf));
		arena.bc7_set = rd->uniform_set_create(u, pipelines.get(SHADER_BC7_MODE6_MODE1).shader, 0);
		if (arena.bc7_set.is_null()) {
			return false;
		}
	}
	if (p_need_bc_rdo && arena.bc_rdo_set.is_null()) {
		Vector<RenderingDevice::Uniform> u;
		u.push_back(make_ssbo_uniform(0, arena.bc_out_buf));
		u.push_back(make_ssbo_uniform(1, arena.bc_rdo_buf));
		u.push_back(make_ssbo_uniform(2, arena.rgba8_chain_buf));
		arena.bc_rdo_set = rd->uniform_set_create(u, pipelines.get(SHADER_BC_RDO_TILE_MATCH).shader, 0);
		if (arena.bc_rdo_set.is_null()) {
			return false;
		}
	}
	return true;
#else
	(void)p_need_ds_p2p;
	(void)p_need_ds_p2p_rev;
	(void)p_need_fin_ping;
	(void)p_need_fin_pong;
	(void)p_need_bc1_bc3;
	(void)p_need_bc_rgtc;
	(void)p_need_bc7;
	(void)p_need_bc_rdo;
	return false;
#endif
}

bool BakerGpuBackend::_execute_wave_on_gpu_thread(
		const PreparedBatch &p_batch,
		const Vector<int> &p_wave_indices,
		uint64_t p_budget_bytes,
		Vector<BakeJobResult> &r_results) {
#ifdef RD_ENABLED
	if (rd == nullptr || p_wave_indices.is_empty()) {
		return false;
	}

	const int wave_count = p_wave_indices.size();
	Vector<WaveJobLayout> layouts;
	layouts.resize(wave_count);

	uint64_t ping_cursor = 0;
	uint64_t pong_cursor = 0;
	uint64_t rgba8_cursor = 0;
	uint64_t bc_cursor = 0;
	uint64_t wave_rdo_bytes = 0;
	bool wave_has_normal_ds = false;
	bool wave_has_gpu_mip_gen = false;
	int max_gpu_mips = 0;
	int max_dilate_mips = 0;
	bool need_bc1_bc3 = false;
	bool need_bc_rgtc = false;
	bool need_bc7 = false;

	// Place BC7 RDO jobs first in [0, wave_rdo_bytes) so bc_rdo_buf only allocates for RDO jobs.
	for (int pass = 0; pass < 2; pass++) {
		const bool want_rdo = (pass == 0);
		for (int w = 0; w < wave_count; w++) {
			const int prep_idx = p_wave_indices[w];
			const PreparedGpuJob &job = p_batch.prepared[prep_idx];
			if (job.use_rdo != want_rdo) {
				continue;
			}
			WaveJobLayout &lay = layouts.write[w];
			lay.prepared_idx = prep_idx;
			lay.bc_byte_base = static_cast<uint32_t>(bc_cursor);
			bc_cursor += align_up_16_u64(job.total_bc_bytes);
		}
		if (want_rdo) {
			wave_rdo_bytes = bc_cursor;
		}
	}
	const uint64_t wave_bc_out_bytes = bc_cursor;

	for (int w = 0; w < wave_count; w++) {
		const int prep_idx = p_wave_indices[w];
		const PreparedGpuJob &job = p_batch.prepared[prep_idx];
		WaveJobLayout &lay = layouts.write[w];
		lay.ping_base = static_cast<uint32_t>(ping_cursor);
		lay.rgba8_base = static_cast<uint32_t>(rgba8_cursor);
		lay.mips.resize(job.mip_count);

		if (job.gpu_mip_gen) {
			wave_has_gpu_mip_gen = true;
			max_gpu_mips = std::max(max_gpu_mips, job.mip_count);
			if ((job.mip_flags & MIP_FLAG_NORMAL) != 0u && job.mip_count > 1) {
				wave_has_normal_ds = true;
			}
			if ((job.mip_flags & MIP_FLAG_ALPHA_WEIGHTED) != 0u && (job.mip_flags & MIP_FLAG_NORMAL) == 0u && job.mip_count > 1) {
				max_dilate_mips = std::max(max_dilate_mips, job.mip_count);
			}
		}

		const BakerShaderId bc_shader = format_to_bc_shader(job.format);
		if (bc_shader == SHADER_BC1_BC3_ENCODE) {
			need_bc1_bc3 = true;
		} else if (bc_shader == SHADER_BC_RGTC_ENCODE) {
			need_bc_rgtc = true;
		} else if (bc_shader == SHADER_BC7_MODE6_MODE1) {
			need_bc7 = true;
		} else {
			return false;
		}

		int mw = job.width;
		int mh = job.height;
		uint64_t local_bc_byte = lay.bc_byte_base;
		for (int k = 0; k < job.mip_count; k++) {
			MipSliceLayout &ms = lay.mips.write[k];
			ms.width = static_cast<uint32_t>(mw);
			ms.height = static_cast<uint32_t>(mh);
			const uint64_t texels = static_cast<uint64_t>(mw) * static_cast<uint64_t>(mh);
			if (job.gpu_mip_gen) {
				if ((k & 1) == 0) {
					ms.float_offset_u32 = static_cast<uint32_t>(ping_cursor);
					ping_cursor += texels;
				} else {
					ms.float_offset_u32 = static_cast<uint32_t>(pong_cursor);
					pong_cursor += texels;
				}
			}
			ms.rgba8_offset_u32 = static_cast<uint32_t>(rgba8_cursor);
			rgba8_cursor += texels;
			ms.bc_byte_offset = static_cast<uint32_t>(local_bc_byte);
			local_bc_byte += static_cast<uint64_t>(format_mip_byte_size(mw, mh, job.format));
			mw = std::max(1, mw >> 1);
			mh = std::max(1, mh >> 1);
		}
	}

	const uint64_t req_ping_u64 = ping_cursor * 16ull;
	const uint64_t req_pong_u64 = pong_cursor * 16ull;
	const uint64_t req_nlen_u64 = (pong_cursor > 0)
			? (wave_has_normal_ds ? std::max(ping_cursor, pong_cursor) * 4ull : 16ull)
			: 0ull;
	const uint64_t req_rgba8_u64 = rgba8_cursor * 4ull;
	if (req_ping_u64 > kMaxSingleBufferBytes || req_pong_u64 > kMaxSingleBufferBytes ||
			req_nlen_u64 > kMaxSingleBufferBytes || req_rgba8_u64 > kMaxSingleBufferBytes ||
			wave_bc_out_bytes > kMaxSingleBufferBytes || wave_rdo_bytes > kMaxSingleBufferBytes ||
			wave_bc_out_bytes == 0) {
		return false;
	}

	if (!_ensure_arena_capacity(
				static_cast<uint32_t>(req_ping_u64),
				static_cast<uint32_t>(req_pong_u64),
				static_cast<uint32_t>(req_nlen_u64),
				static_cast<uint32_t>(req_rgba8_u64),
				static_cast<uint32_t>(wave_bc_out_bytes),
				static_cast<uint32_t>(wave_rdo_bytes),
				p_budget_bytes)) {
		return false;
	}

	const bool need_ds_p2p = (max_gpu_mips > 1) || (max_dilate_mips > 2);
	const bool need_ds_p2p_rev = (max_gpu_mips > 2) || (max_dilate_mips > 1);
	const bool need_fin_ping = wave_has_gpu_mip_gen;
	const bool need_fin_pong = (pong_cursor > 0);
	const bool need_bc_rdo = (wave_rdo_bytes > 0);

	if (!_ensure_wave_uniform_sets(
				need_ds_p2p,
				need_ds_p2p_rev,
				need_fin_ping,
				need_fin_pong,
				need_bc1_bc3,
				need_bc_rgtc,
				need_bc7,
				need_bc_rdo)) {
		return false;
	}

	// Upload all wave inputs BEFORE compute_list_begin().
	for (int w = 0; w < wave_count; w++) {
		const WaveJobLayout &lay = layouts[w];
		const PreparedGpuJob &job = p_batch.prepared[lay.prepared_idx];
		if (job.gpu_mip_gen) {
			const uint32_t mip0_bytes = static_cast<uint32_t>(job.width) * static_cast<uint32_t>(job.height) * 16u;
			const uint64_t dst_off = static_cast<uint64_t>(lay.ping_base) * 16ull;
			if (static_cast<uint64_t>(job.mip0_rgba.size()) * sizeof(float) != mip0_bytes ||
					dst_off + mip0_bytes > arena.mip_ping_bytes) {
				return false;
			}
			if (rd->buffer_update(arena.mip_ping_buf, static_cast<uint32_t>(dst_off), mip0_bytes, job.mip0_rgba.ptr()) != OK) {
				return false;
			}
		} else {
			const uint32_t chain_bytes = job.total_rgba8_texels * 4u;
			const uint64_t dst_off = static_cast<uint64_t>(lay.rgba8_base) * 4ull;
			if (job.rgba8_chain.size() != static_cast<int64_t>(chain_bytes) ||
					dst_off + chain_bytes > arena.rgba8_chain_bytes) {
				return false;
			}
			if (rd->buffer_update(arena.rgba8_chain_buf, static_cast<uint32_t>(dst_off), chain_bytes, job.rgba8_chain.ptr()) != OK) {
				return false;
			}
		}
	}

	// Record all mip downsample, optional alpha-weighted dilation, finalize, BC encode, and RDO passes into ONE ComputeList.
	RenderingDevice::ComputeListID cl = rd->compute_list_begin();

	// Pass 1: Bottom-up mip downsample (even k: ping -> pong; odd k: pong -> ping).
	if (max_gpu_mips > 1) {
		rd->compute_list_bind_compute_pipeline(cl, pipelines.get(SHADER_MIP_DOWNSAMPLE).pipeline);
		for (int k = 0; k < max_gpu_mips - 1; k++) {
			rd->compute_list_bind_uniform_set(cl, ((k & 1) == 0) ? arena.ds_ping_to_pong_set : arena.ds_pong_to_ping_set, 0);
			for (int w = 0; w < wave_count; w++) {
				const WaveJobLayout &lay = layouts[w];
				const PreparedGpuJob &job = p_batch.prepared[lay.prepared_idx];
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
				rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
				rd->compute_list_dispatch(cl, (pc.dst_w + 7u) / 8u, (pc.dst_h + 7u) / 8u, 1u);
			}
			rd->compute_list_add_barrier(cl);
		}
	}

	// Pass 2: Top-down transparent RGB dilation for MIP_FLAG_ALPHA_WEIGHTED (non-normal) matching CPU build_mip_pyramid.
	if (max_dilate_mips > 1) {
		rd->compute_list_bind_compute_pipeline(cl, pipelines.get(SHADER_MIP_DOWNSAMPLE).pipeline);
		for (int k = max_dilate_mips - 2; k >= 0; k--) {
			// Child is level k, parent is level k + 1 (opposite parity -> opposite buffer).
			rd->compute_list_bind_uniform_set(cl, ((k & 1) == 0) ? arena.ds_pong_to_ping_set : arena.ds_ping_to_pong_set, 0);
			for (int w = 0; w < wave_count; w++) {
				const WaveJobLayout &lay = layouts[w];
				const PreparedGpuJob &job = p_batch.prepared[lay.prepared_idx];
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
				rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
				rd->compute_list_dispatch(cl, (pc.dst_w + 7u) / 8u, (pc.dst_h + 7u) / 8u, 1u);
			}
			rd->compute_list_add_barrier(cl);
		}
	}

	// Pass 3: Finalize RGBA32F mips into contiguous rgba8_chain_buf.
	if (wave_has_gpu_mip_gen) {
		rd->compute_list_bind_compute_pipeline(cl, pipelines.get(SHADER_MIP_FINALIZE).pipeline);
		for (int parity = 0; parity < 2; parity++) {
			if (parity == 1 && pong_cursor == 0) {
				break;
			}
			rd->compute_list_bind_uniform_set(cl, (parity == 0) ? arena.fin_ping_set : arena.fin_pong_set, 0);
			for (int w = 0; w < wave_count; w++) {
				const WaveJobLayout &lay = layouts[w];
				const PreparedGpuJob &job = p_batch.prepared[lay.prepared_idx];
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
					rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
					rd->compute_list_dispatch(cl, (pc.dst_w + 7u) / 8u, (pc.dst_h + 7u) / 8u, 1u);
				}
			}
		}
		rd->compute_list_add_barrier(cl);
	}

	// Pass 4: BC block encode grouped by shader pipeline (1 bind per active BC shader per wave).
	const BakerShaderId bc_shaders[3] = { SHADER_BC1_BC3_ENCODE, SHADER_BC_RGTC_ENCODE, SHADER_BC7_MODE6_MODE1 };
	const bool bc_needed[3] = { need_bc1_bc3, need_bc_rgtc, need_bc7 };
	const RID bc_sets[3] = { arena.bc1_bc3_set, arena.bc_rgtc_set, arena.bc7_set };
	for (int s = 0; s < 3; s++) {
		if (!bc_needed[s]) {
			continue;
		}
		rd->compute_list_bind_compute_pipeline(cl, pipelines.get(bc_shaders[s]).pipeline);
		rd->compute_list_bind_uniform_set(cl, bc_sets[s], 0);
		for (int w = 0; w < wave_count; w++) {
			const WaveJobLayout &lay = layouts[w];
			const PreparedGpuJob &job = p_batch.prepared[lay.prepared_idx];
			if (format_to_bc_shader(job.format) != bc_shaders[s]) {
				continue;
			}
			for (int k = 0; k < job.mip_count; k++) {
				const MipSliceLayout &m = lay.mips[k];
				BcEncodePushConstants pc;
				pc.width = m.width;
				pc.height = m.height;
				pc.blocks_x = (pc.width + 3u) / 4u;
				pc.blocks_y = (pc.height + 3u) / 4u;
				pc.format = static_cast<uint32_t>(job.format);
				pc.src_offset_u32 = m.rgba8_offset_u32;
				pc.out_offset_u32 = m.bc_byte_offset / 4u;
				pc.rdo_lambda = job.rdo_lambda;
				pc.max_block_sse = job.rdo_lambda * 640.0f;
				pc.bonus = job.rdo_lambda * 480.0f;
				rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
				rd->compute_list_dispatch(cl, (pc.blocks_x + 7u) / 8u, (pc.blocks_y + 7u) / 8u, 1u);
			}
		}
	}

	// Pass 5: Optional BC7 RDO tile-matching pass.
	if (need_bc_rdo) {
		rd->compute_list_add_barrier(cl);
		rd->compute_list_bind_compute_pipeline(cl, pipelines.get(SHADER_BC_RDO_TILE_MATCH).pipeline);
		rd->compute_list_bind_uniform_set(cl, arena.bc_rdo_set, 0);
		for (int w = 0; w < wave_count; w++) {
			const WaveJobLayout &lay = layouts[w];
			const PreparedGpuJob &job = p_batch.prepared[lay.prepared_idx];
			if (!job.use_rdo) {
				continue;
			}
			for (int k = 0; k < job.mip_count; k++) {
				const MipSliceLayout &m = lay.mips[k];
				BcEncodePushConstants pc;
				pc.width = m.width;
				pc.height = m.height;
				pc.blocks_x = (pc.width + 3u) / 4u;
				pc.blocks_y = (pc.height + 3u) / 4u;
				pc.format = static_cast<uint32_t>(job.format);
				pc.src_offset_u32 = m.rgba8_offset_u32;
				pc.out_offset_u32 = m.bc_byte_offset / 4u;
				pc.rdo_lambda = job.rdo_lambda;
				pc.max_block_sse = job.rdo_lambda * 640.0f;
				pc.bonus = job.rdo_lambda * 480.0f;
				rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
				rd->compute_list_dispatch(cl, (pc.blocks_x + 15u) / 16u, (pc.blocks_y + 7u) / 8u, 1u);
			}
		}
	}

	rd->compute_list_end();

	// Merge mixed RDO + non-RDO wave outputs into bc_out_buf on GPU so there is always ONE readback per wave.
	RID readback_buf = arena.bc_out_buf;
	if (wave_rdo_bytes > 0) {
		if (wave_rdo_bytes == wave_bc_out_bytes) {
			readback_buf = arena.bc_rdo_buf;
		} else {
			if (rd->buffer_copy(arena.bc_rdo_buf, arena.bc_out_buf, 0u, 0u, static_cast<uint32_t>(wave_rdo_bytes)) != OK) {
				return false;
			}
			readback_buf = arena.bc_out_buf;
		}
	}

	rd->submit();
	rd->sync();

	const Vector<uint8_t> packed_out = rd->buffer_get_data(readback_buf, 0u, static_cast<uint32_t>(wave_bc_out_bytes));
	if (packed_out.size() != static_cast<int64_t>(wave_bc_out_bytes)) {
		return false;
	}

	const uint8_t *packed_ptr = packed_out.ptr();
	for (int w = 0; w < wave_count; w++) {
		const WaveJobLayout &lay = layouts[w];
		const PreparedGpuJob &job = p_batch.prepared[lay.prepared_idx];
		BakeJobResult &res = r_results.write[job.original_index];
		res.job_id = job.job_id;
		res.width = job.width;
		res.height = job.height;
		res.mip_count = job.mip_count;
		res.status = OK;
		res.data.resize(static_cast<int64_t>(job.total_bc_bytes));
		if (job.total_bc_bytes > 0) {
			std::memcpy(res.data.ptrw(), packed_ptr + lay.bc_byte_base, static_cast<size_t>(job.total_bc_bytes));
		}
	}
	return true;
#else
	(void)p_batch;
	(void)p_wave_indices;
	(void)p_budget_bytes;
	(void)r_results;
	return false;
#endif
}

Error BakerGpuBackend::_execute_prepared_on_gpu_thread(
		const PreparedBatch &p_batch,
		const Vector<int> &p_gpu_indices,
		Vector<BakeJobResult> &r_results,
		Vector<int> &r_fallback_indices) {
	r_fallback_indices.clear();
	const int total_gpu = p_gpu_indices.size();
	if (total_gpu == 0) {
		return OK;
	}

	const uint64_t budget_bytes = static_cast<uint64_t>(vram_budget_mb.load(std::memory_order_relaxed)) * 1024ull * 1024ull;
	int cursor = 0;
	while (cursor < total_gpu) {
		Vector<int> wave;
		uint64_t wave_ping_texels = 0;
		uint64_t wave_pong_texels = 0;
		uint64_t wave_rgba8_texels = 0;
		uint64_t wave_bc_out_bytes = 0;
		uint64_t wave_bc_rdo_bytes = 0;
		bool wave_has_normal_ds = false;

		while (cursor < total_gpu) {
			const int prep_idx = p_gpu_indices[cursor];
			const PreparedGpuJob &job = p_batch.prepared[prep_idx];

			const uint64_t next_ping = wave_ping_texels + job.total_ping_texels;
			const uint64_t next_pong = wave_pong_texels + job.total_pong_texels;
			const uint64_t next_rgba8 = wave_rgba8_texels + job.total_rgba8_texels;
			const uint64_t job_bc_aligned = align_up_16_u64(job.total_bc_bytes);
			const uint64_t next_bc_out = wave_bc_out_bytes + job_bc_aligned;
			const uint64_t next_bc_rdo = wave_bc_rdo_bytes + (job.use_rdo ? job_bc_aligned : 0ull);
			const bool next_normal_ds = wave_has_normal_ds ||
					(job.gpu_mip_gen && job.mip_count > 1 && (job.mip_flags & MIP_FLAG_NORMAL) != 0u);

			const uint64_t ping_b = next_ping > 0 ? align_up_16_u64(next_ping * 16ull) : 0ull;
			const uint64_t pong_b = next_pong > 0 ? align_up_16_u64(next_pong * 16ull) : 0ull;
			const uint64_t nlen_b = next_pong > 0
					? (next_normal_ds ? align_up_16_u64(std::max(next_ping, next_pong) * 4ull) : 16ull)
					: 0ull;
			const uint64_t rgba8_b = align_up_16_u64(next_rgba8 * 4ull);
			const uint64_t total_b = ping_b + pong_b + nlen_b + rgba8_b + next_bc_out + next_bc_rdo;

			const bool fits = (ping_b <= kMaxSingleBufferBytes && pong_b <= kMaxSingleBufferBytes &&
					nlen_b <= kMaxSingleBufferBytes && rgba8_b <= kMaxSingleBufferBytes &&
					next_bc_out <= kMaxSingleBufferBytes && next_bc_rdo <= kMaxSingleBufferBytes &&
					total_b <= budget_bytes);

			if (!fits) {
				if (wave.is_empty()) {
					// Single job exceeds current budget (e.g. budget lowered dynamically); hand back to CPU fallback off-lock.
					r_fallback_indices.push_back(job.original_index);
					cursor++;
				}
				break;
			}

			wave.push_back(prep_idx);
			wave_ping_texels = next_ping;
			wave_pong_texels = next_pong;
			wave_rgba8_texels = next_rgba8;
			wave_bc_out_bytes = next_bc_out;
			wave_bc_rdo_bytes = next_bc_rdo;
			wave_has_normal_ds = next_normal_ds;
			cursor++;
		}

		if (!wave.is_empty()) {
			if (!_execute_wave_on_gpu_thread(p_batch, wave, budget_bytes, r_results)) {
				for (int w = 0; w < wave.size(); w++) {
					r_fallback_indices.push_back(p_batch.prepared[wave[w]].original_index);
				}
			}
		}
	}
	return OK;
}

void BakerGpuBackend::init_prepared_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results, PreparedBatch &r_batch) const {
	const int count = p_jobs.size();
	r_results.resize(count);
	r_batch.jobs = &p_jobs;
	r_batch.results = &r_results;
	r_batch.prepared.resize(count);
	// Detach CowData once on the submitting thread so WorkerThreadPool workers never race on _copy_on_write().
	r_batch.jobs_ptr = p_jobs.ptr();
	r_batch.results_ptr = r_results.ptrw();
	r_batch.prepared_ptr = r_batch.prepared.ptrw();
	r_batch.ready_shader_mask = ready_shader_mask.load(std::memory_order_acquire);
	r_batch.budget_bytes = static_cast<uint64_t>(vram_budget_mb.load(std::memory_order_relaxed)) * 1024ull * 1024ull;
}

void BakerGpuBackend::prepare_batch_item_cb(void *p_userdata, uint32_t p_index) {
	PreparedBatch *batch = static_cast<PreparedBatch *>(p_userdata);
	const int idx = static_cast<int>(p_index);
	const BakeJob &job = batch->jobs_ptr[idx];
	BakeJobResult &res = batch->results_ptr[idx];
	PreparedGpuJob &prep = batch->prepared_ptr[idx];
	prep.valid = false;
	res.job_id = job.job_id;
	res.status = OK;

	const uint32_t mask = batch->ready_shader_mask;
	const uint64_t budget = batch->budget_bytes;

	if (job.kind == JOB_PACK_TEXTURE) {
		const PackTextureJob &pack = job.pack;
		const BakerShaderId bc_shader = format_to_bc_shader(pack.format);
		if (!is_valid_bake_format(pack.format) || bc_shader == SHADER_MAX || !shader_mask_has(mask, bc_shader)) {
			BakerCpuBackend::execute_single_job(job, res);
			return;
		}

		MipLevelRGBAF mip0;
		assemble_pack_mip0(pack, mip0);
		if (mip0.width <= 0 || mip0.height <= 0) {
			BakerCpuBackend::execute_single_job(job, res);
			return;
		}

		const int mip_count = compute_mip_count(mip0.width, mip0.height);
		const bool use_rdo = (pack.format == FORMAT_BC7 && pack.rdo_lambda > 0.0f &&
				shader_mask_has(mask, SHADER_BC_RDO_TILE_MATCH));
		// MIP_FLAG_ALPHA_WEIGHTED is handled natively on GPU (alpha-weighted downsample + top-down RGB dilation).
		const bool needs_cpu_mip_features = (pack.mip_flags & (MIP_FLAG_SPECULAR_AA | MIP_FLAG_PRESERVE_ALPHA_COV)) != 0u;
		const bool has_gpu_mip_shaders = shader_mask_has(mask, SHADER_MIP_DOWNSAMPLE) &&
				shader_mask_has(mask, SHADER_MIP_FINALIZE);

		if (!needs_cpu_mip_features && has_gpu_mip_shaders) {
			const JobBufferMetrics gm = compute_job_metrics(mip0.width, mip0.height, mip_count, pack.format, true);
			if (metrics_fit_budget(gm, pack.mip_flags, mip_count, true, use_rdo, budget)) {
				prep.original_index = idx;
				prep.job_id = job.job_id;
				prep.width = mip0.width;
				prep.height = mip0.height;
				prep.mip_count = mip_count;
				prep.format = pack.format;
				prep.mip_flags = pack.mip_flags;
				prep.rdo_lambda = pack.rdo_lambda;
				prep.gpu_mip_gen = true;
				prep.use_rdo = use_rdo;
				prep.mip0_rgba = mip0.rgba;
				prep.total_ping_texels = static_cast<uint32_t>(gm.ping_texels);
				prep.total_pong_texels = static_cast<uint32_t>(gm.pong_texels);
				prep.total_rgba8_texels = static_cast<uint32_t>(gm.rgba8_texels);
				prep.total_bc_bytes = static_cast<uint32_t>(gm.bc_bytes);
				prep.valid = true;
				return;
			}
		}

		// CPU mip pyramid + GPU BC encode path (for Toksvig, alpha-coverage, or when RGBA32F pyramid exceeds budget).
		const JobBufferMetrics cm = compute_job_metrics(mip0.width, mip0.height, mip_count, pack.format, false);
		if (!metrics_fit_budget(cm, pack.mip_flags, mip_count, false, use_rdo, budget)) {
			BakerCpuBackend::execute_single_job(job, res);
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

		prep.original_index = idx;
		prep.job_id = job.job_id;
		prep.width = mip0.width;
		prep.height = mip0.height;
		prep.mip_count = static_cast<int>(pyr.levels.size());
		prep.format = pack.format;
		prep.mip_flags = pack.mip_flags;
		prep.rdo_lambda = pack.rdo_lambda;
		prep.gpu_mip_gen = false;
		prep.use_rdo = use_rdo;
		prep.total_ping_texels = 0u;
		prep.total_pong_texels = 0u;
		prep.total_rgba8_texels = static_cast<uint32_t>(cm.rgba8_texels);
		prep.total_bc_bytes = static_cast<uint32_t>(cm.bc_bytes);
		pack_mips_into_contiguous_rgba8(mips_rgba8, prep.total_rgba8_texels, prep.rgba8_chain);
		prep.valid = true;
		return;
	}

	if (job.kind == JOB_LINEAR_MIPS_TAIL) {
		const LinearMipsTailJob &lm = job.linear_mips;
		const BakerShaderId bc_shader = format_to_bc_shader(lm.format);
		if (!is_valid_bake_format(lm.format) || bc_shader == SHADER_MAX || !shader_mask_has(mask, bc_shader)) {
			BakerCpuBackend::execute_single_job(job, res);
			return;
		}
		const int w0 = std::max(1, lm.width);
		const int h0 = std::max(1, lm.height);
		const int mip_count = std::max(1, std::min(lm.mip_count, compute_mip_count(w0, h0)));
		const JobBufferMetrics cm = compute_job_metrics(w0, h0, mip_count, lm.format, false);
		if (!metrics_fit_budget(cm, MIP_FLAG_SRGB, mip_count, false, false, budget)) {
			BakerCpuBackend::execute_single_job(job, res);
			return;
		}

		Vector<Vector<uint8_t>> mips_rgba8;
		rebuild_linear_mips_tail_rgba8(lm, mips_rgba8);

		prep.original_index = idx;
		prep.job_id = job.job_id;
		prep.width = w0;
		prep.height = h0;
		prep.mip_count = static_cast<int>(mips_rgba8.size());
		prep.format = lm.format;
		prep.mip_flags = MIP_FLAG_SRGB;
		prep.rdo_lambda = 0.0f;
		prep.gpu_mip_gen = false;
		prep.use_rdo = false;
		prep.total_ping_texels = 0u;
		prep.total_pong_texels = 0u;
		prep.total_rgba8_texels = static_cast<uint32_t>(cm.rgba8_texels);
		prep.total_bc_bytes = static_cast<uint32_t>(cm.bc_bytes);
		pack_mips_into_contiguous_rgba8(mips_rgba8, prep.total_rgba8_texels, prep.rgba8_chain);
		prep.valid = true;
		return;
	}

	// CPU-only job (e.g. JOB_NORMAL_TO_HEIGHT): execute in parallel completely off submit_mutex.
	BakerCpuBackend::execute_single_job(job, res);
}

Error BakerGpuBackend::finish_prepared_batch(PreparedBatch &p_batch) {
	if (p_batch.jobs == nullptr || p_batch.results == nullptr) {
		return OK;
	}
	const Vector<BakeJob> &jobs = *p_batch.jobs;
	Vector<BakeJobResult> &results = *p_batch.results;
	const int count = jobs.size();

	Vector<int> gpu_indices;
	for (int i = 0; i < count; i++) {
		if (p_batch.prepared[i].valid) {
			gpu_indices.push_back(i);
		}
	}

	Vector<int> fallback_indices;
	Error gpu_err = OK;
	if (!gpu_indices.is_empty()) {
		MutexLock submit_lock(submit_mutex);
		MutexLock<BinaryMutex> lock(queue_mutex);
		if (!initialized || shutdown_requested) {
			for (int i = 0; i < gpu_indices.size(); i++) {
				fallback_indices.push_back(gpu_indices[i]);
			}
		} else {
			pending_prepared = &p_batch;
			pending_gpu_indices = &gpu_indices;
			pending_results = &results;
			pending_fallback_indices = &fallback_indices;
			batch_done = false;
			batch_pending = true;
			queue_cv.notify_one();
			while (!batch_done && (gpu_busy || !shutdown_requested)) {
				done_cv.wait(lock);
			}
			if (batch_done) {
				gpu_err = pending_status;
			} else {
				batch_pending = false;
				for (int i = 0; i < gpu_indices.size(); i++) {
					fallback_indices.push_back(gpu_indices[i]);
				}
			}
		}
	}

	// Execute any runtime GPU fallbacks off submit_mutex.
	if (!fallback_indices.is_empty()) {
		run_cpu_fallback_for_indices(jobs, fallback_indices, results);
	}

	for (int i = 0; i < count; i++) {
		if (results[i].status != OK) {
			return results[i].status;
		}
	}
	return gpu_err;
}

Error BakerGpuBackend::execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) {
	const int count = p_jobs.size();
	r_results.resize(count);
	if (count == 0) {
		return OK;
	}
	if (!is_gpu_backend()) {
		return cpu_fallback.execute_batch(p_jobs, r_results);
	}

	// Phase 1 (OFF submit_mutex): run CPU-only jobs (NormalToHeight, RGBA8/R16/R32F, oversized)
	// and GPU job CPU prep (assemble_pack_mip0, CPU mip pyramids) in parallel on WorkerThreadPool.
	PreparedBatch prepared;
	init_prepared_batch(p_jobs, r_results, prepared);

	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool on_pool_worker = (wtp != nullptr) &&
			(wtp->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
					wtp->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);
	if (wtp != nullptr && count > 1 && !on_pool_worker) {
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(
				&prepare_batch_item_cb, &prepared, count, -1, true, "GardenBakerPrep");
		wtp->wait_for_group_task_completion(gid);
	} else {
		for (int i = 0; i < count; i++) {
			prepare_batch_item_cb(&prepared, static_cast<uint32_t>(i));
		}
	}

	// Phase 2: Submit prepared GPU waves (acquiring submit_mutex ONLY if GPU jobs exist).
	return finish_prepared_batch(prepared);
}

} // namespace GardenBaker
