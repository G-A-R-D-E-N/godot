/**************************************************************************/
/*  baker_gpu_backend.h                                                   */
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

#include "baker_cpu_backend.h"
#include "baker_gpu_pipelines.h"
#include "baker_types.h"

#include "core/os/condition_variable.h"
#include "core/os/mutex.h"
#include "core/os/thread.h"

#include <atomic>

class RenderingContextDriver;
class RenderingDevice;

namespace GardenBaker {

class BakerGpuBackend : public IBakerBackend {
public:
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
		bool valid = false;

		Vector<float> mip0_rgba;
		Vector<uint8_t> rgba8_chain;

		uint32_t total_ping_texels = 0;
		uint32_t total_pong_texels = 0;
		uint32_t total_rgba8_texels = 0;
		uint32_t total_bc_bytes = 0;
	};

	struct PreparedBatch {
		const Vector<BakeJob> *jobs = nullptr;
		Vector<BakeJobResult> *results = nullptr;
		Vector<PreparedGpuJob> prepared;
		const BakeJob *jobs_ptr = nullptr;
		BakeJobResult *results_ptr = nullptr;
		PreparedGpuJob *prepared_ptr = nullptr;
		uint32_t ready_shader_mask = 0;
		uint64_t budget_bytes = 0;
	};

private:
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

		void release_uniform_sets(RenderingDevice *p_rd);
		void release_all(RenderingDevice *p_rd);
	};

	mutable Mutex submit_mutex;
	mutable BinaryMutex queue_mutex;
	ConditionVariable queue_cv;
	ConditionVariable done_cv;
	Thread gpu_thread;

	// Owned exclusively by gpu_thread (created, submitted, synced, and freed on the same thread).
	RenderingContextDriver *rcd = nullptr;
	RenderingDevice *rd = nullptr;
	BakerGpuPipelines pipelines;
	GpuArena arena;
	BakerCpuBackend cpu_fallback;

	String device_name;
	std::atomic<int64_t> vram_budget_mb{ 512 };
	std::atomic<uint32_t> ready_shader_mask{ 0 };
	bool initialized = false;
	bool init_finished = false;
	bool shutdown_requested = false;

	// Pending GPU wave handoff to gpu_thread (guarded by submit_mutex + queue_mutex).
	const PreparedBatch *pending_prepared = nullptr;
	const Vector<int> *pending_gpu_indices = nullptr;
	Vector<BakeJobResult> *pending_results = nullptr;
	Vector<int> *pending_fallback_indices = nullptr;
	Error pending_status = OK;
	bool batch_pending = false;
	bool gpu_busy = false;
	bool batch_done = false;

	static void _gpu_thread_entry(void *p_userdata);
	void _gpu_thread_loop();
	void _init_on_gpu_thread();
	void _release_on_gpu_thread();

	bool _ensure_arena_capacity(
			uint32_t p_req_ping,
			uint32_t p_req_pong,
			uint32_t p_req_nlen,
			uint32_t p_req_rgba8,
			uint32_t p_req_bc_out,
			uint32_t p_req_bc_rdo,
			uint64_t p_budget_bytes);
	bool _ensure_wave_uniform_sets(
			bool p_need_ds_p2p,
			bool p_need_ds_p2p_rev,
			bool p_need_fin_ping,
			bool p_need_fin_pong,
			bool p_need_bc1_bc3,
			bool p_need_bc_rgtc,
			bool p_need_bc7,
			bool p_need_bc_rdo);
	bool _execute_wave_on_gpu_thread(
			const PreparedBatch &p_batch,
			const Vector<int> &p_wave_indices,
			uint64_t p_budget_bytes,
			Vector<BakeJobResult> &r_results);
	Error _execute_prepared_on_gpu_thread(
			const PreparedBatch &p_batch,
			const Vector<int> &p_gpu_indices,
			Vector<BakeJobResult> &r_results,
			Vector<int> &r_fallback_indices);

public:
	BakerGpuBackend() = default;
	~BakerGpuBackend() override;

	bool initialize();
	void shutdown();

	BackendType get_backend_type() const override { return BACKEND_VULKAN_COMPUTE; }
	String get_backend_name() const override;
	bool is_gpu_backend() const override;

	void set_vram_budget_mb(int p_budget_mb) override;
	int get_vram_budget_mb() const override;

	// Two-phase helpers allowing callers (e.g. GardenTextureBaker::submit_batch) to fan out CPU prep
	// on WorkerThreadPool without nesting inside another WorkerThreadPool task.
	void init_prepared_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results, PreparedBatch &r_batch) const;
	static void prepare_batch_item_cb(void *p_userdata, uint32_t p_index);
	Error finish_prepared_batch(PreparedBatch &p_batch);

	Error execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) override;
};

} // namespace GardenBaker
