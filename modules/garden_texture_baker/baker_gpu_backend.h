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
	mutable Mutex submit_mutex;
	mutable BinaryMutex queue_mutex;
	ConditionVariable queue_cv;
	ConditionVariable done_cv;
	Thread gpu_thread;

	// Owned exclusively by gpu_thread (created, submitted, synced, and freed on the same thread).
	RenderingContextDriver *rcd = nullptr;
	RenderingDevice *rd = nullptr;
	BakerGpuPipelines pipelines;
	BakerCpuBackend cpu_fallback;

	String device_name;
	std::atomic<int64_t> vram_budget_mb{ 512 };
	bool initialized = false;
	bool init_finished = false;
	bool shutdown_requested = false;

	// Pending batch handoff to gpu_thread.
	const Vector<BakeJob> *pending_jobs = nullptr;
	Vector<BakeJobResult> *pending_results = nullptr;
	Error pending_status = OK;
	bool batch_pending = false;
	bool batch_done = false;

	static void _gpu_thread_entry(void *p_userdata);
	void _gpu_thread_loop();
	void _init_on_gpu_thread();
	void _release_on_gpu_thread();
	Error _execute_batch_on_gpu_thread(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results);

	bool downsample_and_finalize_gpu(const Vector<float> &p_mip0_rgba, int p_w, int p_h, uint32_t p_flags, Vector<Vector<uint8_t>> &r_mips_rgba8);
	bool encode_mip_gpu(const uint8_t *p_rgba8, int p_w, int p_h, BakeFormat p_format, float p_rdo_lambda, Vector<uint8_t> &r_out);
	bool run_pack_texture_gpu(const PackTextureJob &p_job, BakeJobResult &r_res);
	bool run_linear_mips_gpu(const LinearMipsTailJob &p_job, BakeJobResult &r_res);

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

	Error execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) override;
};

} // namespace GardenBaker
