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

#include "baker_cpu_fft.h"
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
	r_prep.total_rgba8_texels = static_cast<uint32_t>(cm.rgba8_texels);
	r_prep.total_bc_bytes = static_cast<uint32_t>(cm.bc_bytes);
	pack_mips_into_contiguous_rgba8(mips_rgba8, r_prep.total_rgba8_texels, r_prep.rgba8_chain);
	r_prep.valid = true;
}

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

void BakerGpuBackend::_run_fft_waves_on_gpu_thread(
		PreparedBatch &p_batch,
		const Vector<int> &p_indices,
		Vector<BakeJobResult> &r_results,
		Vector<int> &r_fallback_indices) {
	const int total = static_cast<int>(p_indices.size());
	if (total == 0) {
		return;
	}
	const uint64_t budget_bytes = static_cast<uint64_t>(vram_budget_mb.load(std::memory_order_relaxed)) * 1024ull * 1024ull;
	int cursor = 0;

	while (cursor < total) {
		Vector<int> wave;
		FftWaveAccum acc;
		while (cursor < total) {
			const int prep_idx = p_indices[cursor];
			const PreparedFftJob &job = p_batch.prepared_fft_ptr[prep_idx];
			if (!try_add_fft_job_to_wave(job, budget_bytes, acc)) {
				if (wave.is_empty()) {
					r_fallback_indices.push_back(job.original_index);
					cursor++;
				}
				break;
			}
			wave.push_back(prep_idx);
			cursor++;
		}

		if (!wave.is_empty()) {
			const WaveExecParams params{ &p_batch, &wave, budget_bytes, false, &r_results };
			if (execute_gpu_fft_wave(rd, pipelines, arena, params)) {
				gpu_fft_waves_executed.fetch_add(1u, std::memory_order_relaxed);
				gpu_fft_jobs_executed.fetch_add(static_cast<uint64_t>(wave.size()), std::memory_order_relaxed);
			} else {
				for (int w = 0; w < wave.size(); w++) {
					r_fallback_indices.push_back(p_batch.prepared_fft_ptr[wave[w]].original_index);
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
		_run_fft_waves_on_gpu_thread(p_batch, p_fft_indices, r_results, r_fallback_indices);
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
	} else if (job.kind == JOB_NORMAL_TO_HEIGHT) {
		prepare_normal_to_height_item(*batch, orig_idx, res, fft_prep);
	} else {
		BakerCpuBackend::execute_single_job(job, res);
	}
}

static void append_fallback_indices(const PreparedBatch &p_batch, const Vector<int> &p_gpu, const Vector<int> &p_fft, Vector<int> &r_fallback) {
	for (int i = 0; i < p_gpu.size(); i++) {
		r_fallback.push_back(p_batch.prepared_ptr[p_gpu[i]].original_index);
	}
	for (int i = 0; i < p_fft.size(); i++) {
		r_fallback.push_back(p_batch.prepared_fft_ptr[p_fft[i]].original_index);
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
		if (batch.prepared_ptr[i].valid) {
			gpu_indices.push_back(i);
		}
		if (batch.prepared_fft_ptr[i].valid) {
			fft_indices.push_back(i);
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
