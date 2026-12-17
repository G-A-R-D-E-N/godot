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
#include "baker_gpu_wave.h"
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
	using PreparedGpuJob = GardenBaker::PreparedGpuJob;
	using PreparedBatch = GardenBaker::PreparedBatch;

private:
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
	std::atomic<uint64_t> gpu_waves_executed{ 0 };
	std::atomic<uint64_t> gpu_jobs_executed{ 0 };
	std::atomic<uint64_t> gpu_fft_waves_executed{ 0 };
	std::atomic<uint64_t> gpu_fft_jobs_executed{ 0 };
	bool initialized = false;
	bool init_finished = false;
	bool shutdown_requested = false;
	bool arena_trim_requested = false;

	// Pending GPU wave handoff to gpu_thread (guarded by submit_mutex + queue_mutex).
	PreparedBatch *pending_prepared = nullptr;
	const Vector<int> *pending_gpu_indices = nullptr;
	const Vector<int> *pending_fft_indices = nullptr;
	Vector<BakeJobResult> *pending_results = nullptr;
	Vector<int> *pending_fallback_indices = nullptr;
	Error pending_status = OK;
	bool batch_pending = false;
	bool gpu_busy = false;
	bool batch_done = false;
	bool batch_aborted = false;

	static void _gpu_thread_entry(void *p_userdata);
	void _gpu_thread_loop();
	void _init_on_gpu_thread();
	void _release_on_gpu_thread();

	void _run_homogeneous_waves_on_gpu_thread(
			PreparedBatch &p_batch,
			const Vector<int> &p_indices,
			bool p_is_rdo_wave,
			Vector<BakeJobResult> &r_results,
			Vector<int> &r_fallback_indices);
	Error _run_fft_waves_on_gpu_thread(
			PreparedBatch &p_batch,
			const Vector<int> &p_indices,
			Vector<BakeJobResult> &r_results,
			Vector<int> &r_fallback_indices);
	Error _execute_prepared_on_gpu_thread(
			PreparedBatch &p_batch,
			const Vector<int> &p_gpu_indices,
			const Vector<int> &p_fft_indices,
			Vector<BakeJobResult> &r_results,
			Vector<int> &r_fallback_indices);
	Error _submit_window_to_gpu_thread(
			PreparedBatch &r_batch,
			const Vector<int> &p_gpu_indices,
			const Vector<int> &p_fft_indices,
			Vector<BakeJobResult> &r_results,
			Vector<int> &r_fallback_indices);
	Error _execute_window(const Vector<BakeJob> &p_jobs, int p_start, int p_count, Vector<BakeJobResult> &r_results);

public:
	BakerGpuBackend() = default;
	~BakerGpuBackend() override;

	bool initialize();
	void shutdown();

	BackendType get_backend_type() const override { return BACKEND_VULKAN_COMPUTE; }
	String get_backend_name() const override;
	bool is_gpu_backend() const override;
	uint64_t get_gpu_waves_executed() const { return gpu_waves_executed.load(std::memory_order_relaxed); }
	uint64_t get_gpu_jobs_executed() const { return gpu_jobs_executed.load(std::memory_order_relaxed); }
	uint64_t get_gpu_fft_waves_executed() const { return gpu_fft_waves_executed.load(std::memory_order_relaxed); }
	uint64_t get_gpu_fft_jobs_executed() const { return gpu_fft_jobs_executed.load(std::memory_order_relaxed); }

	void set_vram_budget_mb(int p_budget_mb) override;
	int get_vram_budget_mb() const override;

	Error execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) override;
};

} // namespace GardenBaker
