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

void append_bytes_gpu(Vector<uint8_t> &r_dst, const Vector<uint8_t> &p_src) {
	if (p_src.is_empty()) {
		return;
	}
	const int old_sz = r_dst.size();
	r_dst.resize(old_sz + p_src.size());
	std::memcpy(r_dst.ptrw() + old_sz, p_src.ptr(), static_cast<size_t>(p_src.size()));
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
#endif

} // namespace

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
		device_name = rd->get_device_name();
		initialized = true;
	} else {
		_release_on_gpu_thread();
	}
#endif
}

void BakerGpuBackend::_release_on_gpu_thread() {
#ifdef RD_ENABLED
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
		const Vector<BakeJob> *jobs = nullptr;
		Vector<BakeJobResult> *results = nullptr;
		{
			MutexLock<BinaryMutex> lock(queue_mutex);
			while (!batch_pending && !shutdown_requested) {
				queue_cv.wait(lock);
			}
			if (shutdown_requested) {
				break;
			}
			jobs = pending_jobs;
			results = pending_results;
			batch_pending = false;
		}

		const Error err = _execute_batch_on_gpu_thread(*jobs, *results);

		{
			MutexLock<BinaryMutex> lock(queue_mutex);
			pending_status = err;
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

#ifdef RD_ENABLED
struct MipStepParams {
	RenderingDevice *rd = nullptr;
	const BakerGpuPipelines *pipelines = nullptr;
	int cur_w = 0;
	int cur_h = 0;
	uint32_t flags = 0;
	bool has_next = false;
};

bool run_single_mip_step_gpu(const MipStepParams &p_step, RID p_cur_buf, Vector<uint8_t> &r_rgba8, RID &r_next_buf) {
	RenderingDevice *rd = p_step.rd;
	const uint32_t rgba8_bytes = static_cast<uint32_t>(p_step.cur_w) * static_cast<uint32_t>(p_step.cur_h) * 4u;
	RID out_rgba8 = rd->storage_buffer_create(rgba8_bytes);
	if (out_rgba8.is_null()) {
		return false;
	}

	Vector<RenderingDevice::Uniform> fin_u;
	fin_u.push_back(make_ssbo_uniform(0, p_cur_buf));
	fin_u.push_back(make_ssbo_uniform(1, out_rgba8));
	RID fin_set = rd->uniform_set_create(fin_u, p_step.pipelines->get(SHADER_MIP_FINALIZE).shader, 0);
	if (fin_set.is_null()) {
		free_if_valid(rd, out_rgba8);
		return false;
	}

	const int next_w = std::max(1, p_step.cur_w >> 1);
	const int next_h = std::max(1, p_step.cur_h >> 1);
	RID nlen_buf;
	RID ds_set;
	if (p_step.has_next) {
		r_next_buf = rd->storage_buffer_create(static_cast<uint32_t>(next_w * next_h) * 16u);
		nlen_buf = rd->storage_buffer_create(static_cast<uint32_t>(next_w * next_h) * 4u);
		if (r_next_buf.is_valid() && nlen_buf.is_valid()) {
			Vector<RenderingDevice::Uniform> ds_u;
			ds_u.push_back(make_ssbo_uniform(0, p_cur_buf));
			ds_u.push_back(make_ssbo_uniform(1, r_next_buf));
			ds_u.push_back(make_ssbo_uniform(2, nlen_buf));
			ds_set = rd->uniform_set_create(ds_u, p_step.pipelines->get(SHADER_MIP_DOWNSAMPLE).shader, 0);
		}
		if (ds_set.is_null()) {
			free_if_valid(rd, nlen_buf);
			free_if_valid(rd, r_next_buf);
			free_if_valid(rd, fin_set);
			free_if_valid(rd, out_rgba8);
			return false;
		}
	}

	MipPushConstants pc;
	pc.src_w = static_cast<uint32_t>(p_step.cur_w);
	pc.src_h = static_cast<uint32_t>(p_step.cur_h);
	pc.dst_w = pc.src_w;
	pc.dst_h = pc.src_h;
	pc.flags = p_step.flags;

	RenderingDevice::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, p_step.pipelines->get(SHADER_MIP_FINALIZE).pipeline);
	rd->compute_list_bind_uniform_set(cl, fin_set, 0);
	rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
	rd->compute_list_dispatch(cl, (pc.dst_w + 7u) / 8u, (pc.dst_h + 7u) / 8u, 1u);
	if (p_step.has_next) {
		MipPushConstants ds_pc = pc;
		ds_pc.dst_w = static_cast<uint32_t>(next_w);
		ds_pc.dst_h = static_cast<uint32_t>(next_h);
		rd->compute_list_bind_compute_pipeline(cl, p_step.pipelines->get(SHADER_MIP_DOWNSAMPLE).pipeline);
		rd->compute_list_bind_uniform_set(cl, ds_set, 0);
		rd->compute_list_set_push_constant(cl, &ds_pc, sizeof(ds_pc));
		rd->compute_list_dispatch(cl, (ds_pc.dst_w + 7u) / 8u, (ds_pc.dst_h + 7u) / 8u, 1u);
	}
	rd->compute_list_end();
	rd->submit();
	rd->sync();

	r_rgba8 = rd->buffer_get_data(out_rgba8);
	free_if_valid(rd, ds_set);
	free_if_valid(rd, nlen_buf);
	free_if_valid(rd, fin_set);
	free_if_valid(rd, out_rgba8);
	return r_rgba8.size() == static_cast<int>(rgba8_bytes);
}
#endif

bool BakerGpuBackend::downsample_and_finalize_gpu(const Vector<float> &p_mip0_rgba, int p_w, int p_h, uint32_t p_flags, Vector<Vector<uint8_t>> &r_mips_rgba8) {
#ifdef RD_ENABLED
	if (!pipelines.is_ready(SHADER_MIP_DOWNSAMPLE) || !pipelines.is_ready(SHADER_MIP_FINALIZE) || p_w <= 0 || p_h <= 0) {
		return false;
	}
	const int mip_count = compute_mip_count(p_w, p_h);
	const uint64_t mip0_bytes_u64 = static_cast<uint64_t>(p_mip0_rgba.size()) * sizeof(float);
	const uint64_t out0_bytes = static_cast<uint64_t>(p_w) * static_cast<uint64_t>(p_h) * 4ull;
	uint64_t next_bytes = 0;
	if (mip_count > 1) {
		const uint64_t next_w = static_cast<uint64_t>(std::max(1, p_w >> 1));
		const uint64_t next_h = static_cast<uint64_t>(std::max(1, p_h >> 1));
		next_bytes = next_w * next_h * 20ull; // RGBA32F next mip (16 B) + normal length (4 B).
	}
	const uint64_t budget_bytes = static_cast<uint64_t>(vram_budget_mb.load(std::memory_order_relaxed)) * 1024ull * 1024ull;
	if (mip0_bytes_u64 == 0 || mip0_bytes_u64 > UINT32_MAX || mip0_bytes_u64 + out0_bytes + next_bytes > budget_bytes) {
		return false;
	}

	r_mips_rgba8.resize(mip_count);
	const uint32_t mip0_bytes = static_cast<uint32_t>(mip0_bytes_u64);
	RID cur_buf = rd->storage_buffer_create(mip0_bytes, Span<uint8_t>(reinterpret_cast<const uint8_t *>(p_mip0_rgba.ptr()), mip0_bytes));
	if (cur_buf.is_null()) {
		return false;
	}

	int cur_w = p_w;
	int cur_h = p_h;
	bool ok = true;
	for (int k = 0; k < mip_count && ok; k++) {
		MipStepParams step{ rd, &pipelines, cur_w, cur_h, p_flags, (k + 1 < mip_count) };
		RID next_buf;
		ok = run_single_mip_step_gpu(step, cur_buf, r_mips_rgba8.write[k], next_buf);
		free_if_valid(rd, cur_buf);
		cur_buf = next_buf;
		cur_w = std::max(1, cur_w >> 1);
		cur_h = std::max(1, cur_h >> 1);
	}

	free_if_valid(rd, cur_buf);
	return ok;
#else
	(void)p_mip0_rgba;
	(void)p_w;
	(void)p_h;
	(void)p_flags;
	(void)r_mips_rgba8;
	return false;
#endif
}

bool BakerGpuBackend::encode_mip_gpu(const uint8_t *p_rgba8, int p_w, int p_h, BakeFormat p_format, float p_rdo_lambda, Vector<uint8_t> &r_out) {
#ifdef RD_ENABLED
	const BakerShaderId shader_id = format_to_bc_shader(p_format);
	if (shader_id == SHADER_MAX || !pipelines.is_ready(shader_id) || p_w <= 0 || p_h <= 0) {
		return false;
	}

	const uint32_t src_bytes = static_cast<uint32_t>(p_w) * static_cast<uint32_t>(p_h) * 4u;
	const uint32_t dst_bytes = format_mip_byte_size(p_w, p_h, p_format);
	const uint64_t budget_bytes = static_cast<uint64_t>(vram_budget_mb.load(std::memory_order_relaxed)) * 1024ull * 1024ull;
	if (static_cast<uint64_t>(src_bytes) + static_cast<uint64_t>(dst_bytes) * 2ull > budget_bytes) {
		return false;
	}

	RID src_buf = rd->storage_buffer_create(src_bytes, Span<uint8_t>(p_rgba8, src_bytes));
	RID dst_buf = rd->storage_buffer_create(dst_bytes);
	RID uset;
	if (src_buf.is_valid() && dst_buf.is_valid()) {
		Vector<RenderingDevice::Uniform> uniforms;
		uniforms.push_back(make_ssbo_uniform(0, src_buf));
		uniforms.push_back(make_ssbo_uniform(1, dst_buf));
		uset = rd->uniform_set_create(uniforms, pipelines.get(shader_id).shader, 0);
	}
	if (uset.is_null()) {
		free_if_valid(rd, dst_buf);
		free_if_valid(rd, src_buf);
		return false;
	}

	BcEncodePushConstants pc;
	pc.width = static_cast<uint32_t>(p_w);
	pc.height = static_cast<uint32_t>(p_h);
	pc.blocks_x = (pc.width + 3u) / 4u;
	pc.blocks_y = (pc.height + 3u) / 4u;
	pc.format = static_cast<uint32_t>(p_format);
	pc.rdo_lambda = p_rdo_lambda;
	pc.max_block_sse = p_rdo_lambda * 640.0f;
	pc.bonus = p_rdo_lambda * 480.0f;

	RID final_buf = dst_buf;
	RID rdo_buf;
	RID rdo_uset;
	const bool run_rdo = (p_format == FORMAT_BC7 && p_rdo_lambda > 0.0f && pipelines.is_ready(SHADER_BC_RDO_TILE_MATCH));
	if (run_rdo) {
		rdo_buf = rd->storage_buffer_create(dst_bytes);
		if (rdo_buf.is_valid()) {
			Vector<RenderingDevice::Uniform> rdo_u;
			rdo_u.push_back(make_ssbo_uniform(0, dst_buf));
			rdo_u.push_back(make_ssbo_uniform(1, rdo_buf));
			rdo_u.push_back(make_ssbo_uniform(2, src_buf));
			rdo_uset = rd->uniform_set_create(rdo_u, pipelines.get(SHADER_BC_RDO_TILE_MATCH).shader, 0);
		}
		if (rdo_uset.is_null()) {
			free_if_valid(rd, rdo_buf);
			free_if_valid(rd, uset);
			free_if_valid(rd, dst_buf);
			free_if_valid(rd, src_buf);
			return false;
		}
		final_buf = rdo_buf;
	}

	RenderingDevice::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, pipelines.get(shader_id).pipeline);
	rd->compute_list_bind_uniform_set(cl, uset, 0);
	rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
	rd->compute_list_dispatch(cl, (pc.blocks_x + 7u) / 8u, (pc.blocks_y + 7u) / 8u, 1u);
	if (run_rdo) {
		rd->compute_list_add_barrier(cl);
		rd->compute_list_bind_compute_pipeline(cl, pipelines.get(SHADER_BC_RDO_TILE_MATCH).pipeline);
		rd->compute_list_bind_uniform_set(cl, rdo_uset, 0);
		rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
		rd->compute_list_dispatch(cl, (pc.blocks_x + 15u) / 16u, (pc.blocks_y + 7u) / 8u, 1u);
	}
	rd->compute_list_end();

	rd->submit();
	rd->sync();

	r_out = rd->buffer_get_data(final_buf);
	free_if_valid(rd, rdo_uset);
	free_if_valid(rd, rdo_buf);
	free_if_valid(rd, uset);
	free_if_valid(rd, dst_buf);
	free_if_valid(rd, src_buf);
	return r_out.size() == static_cast<int>(dst_bytes);
#else
	(void)p_rgba8;
	(void)p_w;
	(void)p_h;
	(void)p_format;
	(void)p_rdo_lambda;
	(void)r_out;
	return false;
#endif
}

bool BakerGpuBackend::run_pack_texture_gpu(const PackTextureJob &p_job, BakeJobResult &r_res) {
	if (p_job.format == FORMAT_RGBA8 || p_job.format == FORMAT_R16 || p_job.format == FORMAT_R32F) {
		return false;
	}

	MipLevelRGBAF mip0;
	assemble_pack_mip0(p_job, mip0);

	const bool needs_cpu_mip_features = (p_job.mip_flags & (MIP_FLAG_ALPHA_WEIGHTED | MIP_FLAG_SPECULAR_AA | MIP_FLAG_PRESERVE_ALPHA_COV)) != 0;
	Vector<Vector<uint8_t>> mips_rgba8;
	if (!needs_cpu_mip_features && downsample_and_finalize_gpu(mip0.rgba, mip0.width, mip0.height, p_job.mip_flags, mips_rgba8)) {
		// GPU mip downsample + finalize succeeded.
	} else {
		MipPyramid pyr;
		build_mip_pyramid(mip0, p_job.mip_flags, p_job.alpha_coverage_threshold, pyr);
		if ((p_job.mip_flags & MIP_FLAG_SPECULAR_AA) != 0 && !p_job.normal_for_roughness.is_empty()) {
			apply_toksvig_specular_aa(pyr, p_job.normal_for_roughness, p_job.normal_width, p_job.normal_height);
		}
		mips_rgba8.resize(pyr.levels.size());
		for (int k = 0; k < pyr.levels.size(); k++) {
			finalize_mip_to_rgba8(pyr.levels[k], p_job.mip_flags, mips_rgba8.write[k]);
		}
	}

	r_res.width = mip0.width;
	r_res.height = mip0.height;
	r_res.mip_count = mips_rgba8.size();
	r_res.data.clear();

	int mw = mip0.width;
	int mh = mip0.height;
	for (int k = 0; k < mips_rgba8.size(); k++) {
		Vector<uint8_t> encoded;
		if (!encode_mip_gpu(mips_rgba8[k].ptr(), mw, mh, p_job.format, p_job.rdo_lambda, encoded)) {
			return false;
		}
		append_bytes_gpu(r_res.data, encoded);
		mw = std::max(1, mw >> 1);
		mh = std::max(1, mh >> 1);
	}
	return true;
}

bool BakerGpuBackend::run_linear_mips_gpu(const LinearMipsTailJob &p_job, BakeJobResult &r_res) {
	if (p_job.format == FORMAT_RGBA8 || p_job.format == FORMAT_R16 || p_job.format == FORMAT_R32F) {
		return false;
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
		if (!encode_mip_gpu(mips_rgba8[k].ptr(), mw, mh, p_job.format, 0.0f, encoded)) {
			return false;
		}
		append_bytes_gpu(r_res.data, encoded);
		mw = std::max(1, mw >> 1);
		mh = std::max(1, mh >> 1);
	}
	return true;
}

Error BakerGpuBackend::_execute_batch_on_gpu_thread(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) {
	const int count = p_jobs.size();
	r_results.resize(count);
	Error batch_err = OK;
	for (int i = 0; i < count; i++) {
		const BakeJob &job = p_jobs[i];
		BakeJobResult &res = r_results.write[i];
		res.job_id = job.job_id;
		res.status = OK;

		bool handled = false;
		if (job.kind == JOB_PACK_TEXTURE) {
			handled = run_pack_texture_gpu(job.pack, res);
		} else if (job.kind == JOB_LINEAR_MIPS_TAIL) {
			handled = run_linear_mips_gpu(job.linear_mips, res);
		}
		if (!handled) {
			Vector<BakeJob> single;
			single.push_back(job);
			Vector<BakeJobResult> single_res;
			const Error err = cpu_fallback.execute_batch(single, single_res);
			if (!single_res.is_empty()) {
				res = single_res[0];
			}
			if (err != OK) {
				batch_err = err;
			}
		}
	}
	return batch_err;
}

Error BakerGpuBackend::execute_batch(const Vector<BakeJob> &p_jobs, Vector<BakeJobResult> &r_results) {
	MutexLock submit_lock(submit_mutex);
	MutexLock<BinaryMutex> lock(queue_mutex);
	if (!initialized || shutdown_requested) {
		return cpu_fallback.execute_batch(p_jobs, r_results);
	}
	pending_jobs = &p_jobs;
	pending_results = &r_results;
	batch_done = false;
	batch_pending = true;
	queue_cv.notify_one();
	while (!batch_done && !shutdown_requested) {
		done_cv.wait(lock);
	}
	return batch_done ? pending_status : ERR_UNAVAILABLE;
}

} // namespace GardenBaker
