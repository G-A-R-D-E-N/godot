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

#include "baker_gpu_prepare.h"

#include "core/config/project_settings.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/os.h"

#include <algorithm>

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
	if (wtp != nullptr && wtp->get_thread_count() > 1 && n > 1 && !on_pool_worker) {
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

} // namespace

BakerGpuBackend::~BakerGpuBackend() {
	shutdown();
}

void BakerGpuBackend::set_vram_budget_mb(int p_budget_mb) {
	const int clamped = std::max(128, std::min(1920, p_budget_mb));
	const int64_t prev = vram_budget_mb.exchange(static_cast<int64_t>(clamped), std::memory_order_relaxed);
	MutexLock<BinaryMutex> lock(queue_mutex);
	cpu_fallback.set_vram_budget_mb(clamped);
	if (clamped < prev && initialized && !shutdown_requested) {
		arena_trim_requested = true;
		queue_cv.notify_one();
	}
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
	MutexLock<BinaryMutex> lock(queue_mutex);
	initialized = false;
	device_name = String();
	gpu_busy = false;
	if (batch_pending) {
		batch_pending = false;
		batch_aborted = true;
		pending_status = ERR_UNAVAILABLE;
		batch_done = true;
	}
	done_cv.notify_all();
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
		PreparedBatch *prepared = nullptr;
		const Vector<int> *gpu_indices = nullptr;
		const Vector<int> *fft_indices = nullptr;
		Vector<BakeJobResult> *results = nullptr;
		Vector<int> *fallback_indices = nullptr;
		bool do_trim = false;
		{
			MutexLock<BinaryMutex> lock(queue_mutex);
			while (!batch_pending && !arena_trim_requested && !shutdown_requested) {
				queue_cv.wait(lock);
			}
			if (shutdown_requested) {
				if (batch_pending) {
					batch_pending = false;
					batch_aborted = true;
					pending_status = ERR_UNAVAILABLE;
					batch_done = true;
					done_cv.notify_all();
				}
				break;
			}
			if (batch_pending) {
				prepared = pending_prepared;
				gpu_indices = pending_gpu_indices;
				fft_indices = pending_fft_indices;
				results = pending_results;
				fallback_indices = pending_fallback_indices;
				batch_pending = false;
				gpu_busy = true;
			} else if (arena_trim_requested) {
				arena_trim_requested = false;
				do_trim = true;
			}
		}

		if (do_trim) {
			const uint64_t budget_bytes = static_cast<uint64_t>(vram_budget_mb.load(std::memory_order_relaxed)) * 1024ull * 1024ull;
			arena.trim_to_budget(rd, budget_bytes);
			continue;
		}

		const Error err = _execute_prepared_on_gpu_thread(*prepared, *gpu_indices, *fft_indices, *results, *fallback_indices);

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

namespace {

struct WavePackAccum {
	uint64_t ping = 0;
	uint64_t pong = 0;
	uint64_t rgba8 = 0;
	uint64_t bc_out = 0;
	bool normal_ds = false;
};

bool try_add_job_to_wave(const PreparedGpuJob &p_job, bool p_is_rdo, uint64_t p_budget_bytes, WavePackAccum &r_acc) {
	const uint64_t next_ping = r_acc.ping + p_job.total_ping_texels;
	const uint64_t next_pong = r_acc.pong + p_job.total_pong_texels;
	const uint64_t next_rgba8 = r_acc.rgba8 + p_job.total_rgba8_texels;
	const uint64_t next_bc = r_acc.bc_out + align_up_16_u64(p_job.total_bc_bytes);
	const bool next_normal = r_acc.normal_ds ||
			(p_job.gpu_mip_gen && p_job.mip_count > 1 && (p_job.mip_flags & MIP_FLAG_NORMAL) != 0u);

	const uint64_t ping_b = next_ping > 0 ? align_up_16_u64(next_ping * 16ull) : 0ull;
	const uint64_t pong_b = next_pong > 0 ? align_up_16_u64(next_pong * 16ull) : 0ull;
	const uint64_t nlen_b = next_pong > 0
			? (next_normal ? align_up_16_u64(std::max(next_ping, next_pong) * 4ull) : 16ull)
			: 0ull;
	const uint64_t rgba8_b = align_up_16_u64(next_rgba8 * 4ull);
	const uint64_t total_b = ping_b + pong_b + nlen_b + rgba8_b + next_bc + (p_is_rdo ? next_bc : 0ull);

	if (ping_b > kMaxSingleBufferBytes || pong_b > kMaxSingleBufferBytes ||
			nlen_b > kMaxSingleBufferBytes || rgba8_b > kMaxSingleBufferBytes ||
			next_bc > kMaxSingleBufferBytes || total_b > p_budget_bytes) {
		return false;
	}
	r_acc.ping = next_ping;
	r_acc.pong = next_pong;
	r_acc.rgba8 = next_rgba8;
	r_acc.bc_out = next_bc;
	r_acc.normal_ds = next_normal;
	return true;
}

} // namespace

void BakerGpuBackend::_run_homogeneous_waves_on_gpu_thread(
		PreparedBatch &p_batch,
		const Vector<int> &p_indices,
		bool p_is_rdo_wave,
		Vector<BakeJobResult> &r_results,
		Vector<int> &r_fallback_indices) {
	const int total = p_indices.size();
	if (total == 0) {
		return;
	}
	const uint64_t budget_bytes = static_cast<uint64_t>(vram_budget_mb.load(std::memory_order_relaxed)) * 1024ull * 1024ull;
	int cursor = 0;

	while (cursor < total) {
		Vector<int> wave;
		WavePackAccum acc;
		while (cursor < total) {
			const int prep_idx = p_indices[cursor];
			PreparedGpuJob &job = p_batch.prepared_ptr[prep_idx];
			if (!try_add_job_to_wave(job, p_is_rdo_wave, budget_bytes, acc)) {
				if (wave.is_empty()) {
					job.mip0_rgba.clear();
					job.rgba8_chain.clear();
					r_fallback_indices.push_back(job.original_index);
					cursor++;
				}
				break;
			}
			wave.push_back(prep_idx);
			cursor++;
		}

		if (!wave.is_empty()) {
			const WaveExecParams params{ &p_batch, &wave, budget_bytes, p_is_rdo_wave, &r_results };
			if (execute_gpu_wave(rd, pipelines, arena, params)) {
				gpu_waves_executed.fetch_add(1u, std::memory_order_relaxed);
				gpu_jobs_executed.fetch_add(static_cast<uint64_t>(wave.size()), std::memory_order_relaxed);
			} else {
				for (int w = 0; w < wave.size(); w++) {
					PreparedGpuJob &job = p_batch.prepared_ptr[wave[w]];
					job.mip0_rgba.clear();
					job.rgba8_chain.clear();
					r_fallback_indices.push_back(job.original_index);
				}
			}
		}
	}
}

Error BakerGpuBackend::_execute_prepared_on_gpu_thread(
		PreparedBatch &p_batch,
		const Vector<int> &p_gpu_indices,
		const Vector<int> &p_fft_indices,
		Vector<BakeJobResult> &r_results,
		Vector<int> &r_fallback_indices) {
	r_fallback_indices.clear();
	if (!p_gpu_indices.is_empty()) {
		Vector<int> non_rdo_indices;
		Vector<int> rdo_indices;
		for (int i = 0; i < p_gpu_indices.size(); i++) {
			const int prep_idx = p_gpu_indices[i];
			if (p_batch.prepared[prep_idx].use_rdo) {
				rdo_indices.push_back(prep_idx);
			} else {
				non_rdo_indices.push_back(prep_idx);
			}
		}
		_run_homogeneous_waves_on_gpu_thread(p_batch, non_rdo_indices, false, r_results, r_fallback_indices);
		_run_homogeneous_waves_on_gpu_thread(p_batch, rdo_indices, true, r_results, r_fallback_indices);
	}
	if (!p_fft_indices.is_empty()) {
		return _run_fft_waves_on_gpu_thread(p_batch, p_fft_indices, r_results, r_fallback_indices);
	}
	return OK;
}

static void prepare_window_item_cb(void *p_userdata, uint32_t p_local_index) {
	PreparedBatch *batch = static_cast<PreparedBatch *>(p_userdata);
	const int local_idx = static_cast<int>(p_local_index);
	const int orig_idx = batch->window_start + local_idx;
	const BakeJob &job = batch->jobs_ptr[orig_idx];
	BakeJobResult &res = batch->results_ptr[orig_idx];
	PreparedGpuJob &prep = batch->prepared_ptr[local_idx];
	PreparedFftJob &fft_prep = batch->prepared_fft_ptr[local_idx];
	prep.valid = false;
	fft_prep.valid = false;
	res.job_id = job.job_id;
	res.status = OK;

	if (job.kind == JOB_PACK_TEXTURE) {
		prepare_pack_texture_item(*batch, orig_idx, res, prep);
	} else if (job.kind == JOB_LINEAR_MIPS_TAIL) {
		prepare_linear_mips_item(*batch, orig_idx, res, prep);
	} else if (job.kind == JOB_ENCODE_RGBA8_MIPS) {
		prepare_encode_rgba8_mips_item(*batch, orig_idx, res, prep);
	} else if (job.kind == JOB_NORMAL_TO_HEIGHT) {
		prepare_normal_to_height_item(*batch, orig_idx, res, fft_prep);
	} else {
		BakerCpuBackend::execute_single_job(job, res);
	}
}

static void append_fallback_index(const PreparedBatch &p_batch, int p_original_index, Vector<int> &r_fallback) {
	if (r_fallback.push_back(p_original_index)) {
		p_batch.results_ptr[p_original_index].status = ERR_OUT_OF_MEMORY;
	}
}

static void append_fallback_indices(const PreparedBatch &p_batch, const Vector<int> &p_gpu, const Vector<int> &p_fft, Vector<int> &r_fallback) {
	for (int i = 0; i < p_gpu.size(); i++) {
		append_fallback_index(p_batch, p_batch.prepared_ptr[p_gpu[i]].original_index, r_fallback);
	}
	for (int i = 0; i < p_fft.size(); i++) {
		append_fallback_index(p_batch, p_batch.prepared_fft_ptr[p_fft[i]].original_index, r_fallback);
	}
}

Error BakerGpuBackend::_submit_window_to_gpu_thread(
		PreparedBatch &r_batch,
		const Vector<int> &p_gpu_indices,
		const Vector<int> &p_fft_indices,
		Vector<BakeJobResult> &r_results,
		Vector<int> &r_fallback_indices) {
	MutexLock submit_lock(submit_mutex);
	MutexLock<BinaryMutex> lock(queue_mutex);
	if (!initialized || shutdown_requested) {
		append_fallback_indices(r_batch, p_gpu_indices, p_fft_indices, r_fallback_indices);
		return OK;
	}
	pending_prepared = &r_batch;
	pending_gpu_indices = &p_gpu_indices;
	pending_fft_indices = &p_fft_indices;
	pending_results = &r_results;
	pending_fallback_indices = &r_fallback_indices;
	batch_done = false;
	batch_aborted = false;
	batch_pending = true;
	queue_cv.notify_one();
	while (!batch_done && (gpu_busy || !shutdown_requested)) {
		done_cv.wait(lock);
	}
	if (batch_done && !batch_aborted) {
		return pending_status;
	}
	batch_pending = false;
	append_fallback_indices(r_batch, p_gpu_indices, p_fft_indices, r_fallback_indices);
	return OK;
}

Error BakerGpuBackend::_execute_window(const Vector<BakeJob> &p_jobs, int p_start, int p_count, Vector<BakeJobResult> &r_results) {
	PreparedBatch batch;
	batch.jobs = &p_jobs;
	batch.results = &r_results;
	batch.prepared.resize(p_count);
	batch.prepared_fft.resize(p_count);
	batch.jobs_ptr = p_jobs.ptr();
	batch.results_ptr = r_results.ptrw();
	batch.prepared_ptr = batch.prepared.ptrw();
	batch.prepared_fft_ptr = batch.prepared_fft.ptrw();
	batch.window_start = p_start;
	batch.ready_shader_mask = ready_shader_mask.load(std::memory_order_acquire);
	batch.budget_bytes = static_cast<uint64_t>(vram_budget_mb.load(std::memory_order_relaxed)) * 1024ull * 1024ull;

	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool on_pool_worker = (wtp != nullptr) &&
			(wtp->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
					wtp->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);
	if (wtp != nullptr && wtp->get_thread_count() > 1 && p_count > 1 && !on_pool_worker) {
		WorkerThreadPool::GroupID gid = wtp->add_native_group_task(
				&prepare_window_item_cb, &batch, p_count, -1, true, "GardenBakerPrep");
		wtp->wait_for_group_task_completion(gid);
	} else {
		for (int i = 0; i < p_count; i++) {
			prepare_window_item_cb(&batch, static_cast<uint32_t>(i));
		}
	}

	Vector<int> gpu_indices;
	Vector<int> fft_indices;
	for (int i = 0; i < p_count; i++) {
		if (batch.prepared_ptr[i].valid && gpu_indices.push_back(i)) {
			batch.results_ptr[batch.window_start + i].status = ERR_OUT_OF_MEMORY;
		}
		if (batch.prepared_fft_ptr[i].valid && fft_indices.push_back(i)) {
			batch.results_ptr[batch.window_start + i].status = ERR_OUT_OF_MEMORY;
		}
	}

	Vector<int> fallback_indices;
	Error gpu_err = OK;
	if (!gpu_indices.is_empty() || !fft_indices.is_empty()) {
		gpu_err = _submit_window_to_gpu_thread(batch, gpu_indices, fft_indices, r_results, fallback_indices);
	}

	batch.prepared.clear();
	batch.prepared_fft.clear();
	if (!fallback_indices.is_empty()) {
		run_cpu_fallback_for_indices(p_jobs, fallback_indices, r_results);
	}
	return gpu_err;
}

static uint64_t estimate_job_host_bytes(const BakeJob &p_job) {
	if (p_job.kind == JOB_PACK_TEXTURE) {
		const uint64_t w = static_cast<uint64_t>(std::max(1, std::min(16384, p_job.pack.out_width)));
		const uint64_t h = static_cast<uint64_t>(std::max(1, std::min(16384, p_job.pack.out_height)));
		return w * h * 16ull;
	}
	if (p_job.kind == JOB_LINEAR_MIPS_TAIL) {
		const uint64_t w = static_cast<uint64_t>(std::max(1, std::min(16384, p_job.linear_mips.width)));
		const uint64_t h = static_cast<uint64_t>(std::max(1, std::min(16384, p_job.linear_mips.height)));
		return (w * h * 16ull) / 3ull;
	}
	if (p_job.kind == JOB_ENCODE_RGBA8_MIPS) {
		const uint64_t w = static_cast<uint64_t>(std::max(1, std::min(16384, p_job.encode_mips.width)));
		const uint64_t h = static_cast<uint64_t>(std::max(1, std::min(16384, p_job.encode_mips.height)));
		return static_cast<uint64_t>(p_job.encode_mips.rgba8_mip_chain.size()) + (w * h * 4ull);
	}
	if (p_job.kind == JOB_NORMAL_TO_HEIGHT) {
		const uint64_t w = static_cast<uint64_t>(std::max(1, std::min(16384, p_job.normal_height.width)));
		const uint64_t h = static_cast<uint64_t>(std::max(1, std::min(16384, p_job.normal_height.height)));
		return w * h * 8ull;
	}
	return 0ull;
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

	// Process large batches in windows bounded by both job count and estimated host memory
	// so peak host RAM stays bounded while still saturating WorkerThreadPool and GPU waves.
	constexpr int kMaxPrepWindowJobs = 32;
	constexpr uint64_t kMaxPrepWindowHostBytes = 256ull * 1024ull * 1024ull;
	Error batch_err = OK;
	int start = 0;
	while (start < count) {
		int window_count = 0;
		uint64_t window_host_bytes = 0;
		while (start + window_count < count && window_count < kMaxPrepWindowJobs) {
			const uint64_t est = estimate_job_host_bytes(p_jobs[start + window_count]);
			if (window_count > 0 && window_host_bytes + est > kMaxPrepWindowHostBytes) {
				break;
			}
			window_host_bytes += est;
			window_count++;
		}
		const Error err = _execute_window(p_jobs, start, window_count, r_results);
		if (err != OK && batch_err == OK) {
			batch_err = err;
		}
		start += window_count;
	}
	for (int i = 0; i < count; i++) {
		if (r_results[i].status != OK) {
			return r_results[i].status;
		}
	}
	return batch_err;
}

} // namespace GardenBaker
