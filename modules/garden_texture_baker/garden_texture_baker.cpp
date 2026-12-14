/**************************************************************************/
/*  garden_texture_baker.cpp                                              */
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

#include "garden_texture_baker.h"

#include "core/config/project_settings.h"
#include "core/object/class_db.h"
#include "core/variant/dictionary.h"

#include <algorithm>
#include <cstring>

GardenTextureBaker *GardenTextureBaker::singleton = nullptr;

namespace {

struct AsyncBatchRunner {
	GardenTextureBaker *baker = nullptr;
	GardenBaker::IBakerBackend *backend = nullptr;
	Vector<GardenBaker::BakeJob> *jobs = nullptr;
	Vector<GardenBaker::BakeJobResult> *results = nullptr;
	Error *status = nullptr;
	bool *completed = nullptr;
};

PackedByteArray vector_to_packed(const Vector<uint8_t> &p_vec) {
	PackedByteArray out;
	if (!p_vec.is_empty()) {
		out.resize(p_vec.size());
		std::memcpy(out.ptrw(), p_vec.ptr(), static_cast<size_t>(p_vec.size()));
	}
	return out;
}

Vector<uint8_t> packed_to_vector(const PackedByteArray &p_arr) {
	Vector<uint8_t> out;
	if (!p_arr.is_empty()) {
		out.resize(p_arr.size());
		std::memcpy(out.ptrw(), p_arr.ptr(), static_cast<size_t>(p_arr.size()));
	}
	return out;
}

} // namespace

void GardenTextureBaker::register_project_settings() {
	GLOBAL_DEF("garden/baker/force_cpu", false);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "garden/baker/vram_budget_mb", PROPERTY_HINT_RANGE, "128,1920,64"), 512);
}

GardenTextureBaker::GardenTextureBaker() {
	if (singleton == nullptr) {
		singleton = this;
	}
	if (ProjectSettings::get_singleton() && ProjectSettings::get_singleton()->has_setting("garden/baker/vram_budget_mb")) {
		const int configured = int(ProjectSettings::get_singleton()->get_setting("garden/baker/vram_budget_mb"));
		vram_budget_mb = std::max(128, std::min(1920, configured));
	}
}

GardenTextureBaker::~GardenTextureBaker() {
	Vector<BatchState *> pending;
	{
		MutexLock lock(state_mutex);
		for (const KeyValue<int64_t, BatchState *> &kv : batches) {
			pending.push_back(kv.value);
		}
		batches.clear();
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	for (BatchState *batch : pending) {
		if (wtp && batch->task_id != WorkerThreadPool::INVALID_TASK_ID) {
			wtp->wait_for_task_completion(batch->task_id);
		}
		memdelete(batch);
	}
	gpu_backend.shutdown();
	if (singleton == this) {
		singleton = nullptr;
	}
}

void GardenTextureBaker::ensure_backend_initialized() const {
	GardenTextureBaker *self = const_cast<GardenTextureBaker *>(this);
	MutexLock lock(self->state_mutex);
	if (self->active_backend != nullptr) {
		return;
	}
	if (self->gpu_backend.initialize()) {
		self->gpu_backend.set_vram_budget_mb(self->vram_budget_mb);
		self->active_backend = &self->gpu_backend;
	} else {
		self->cpu_backend.set_vram_budget_mb(self->vram_budget_mb);
		self->active_backend = &self->cpu_backend;
	}
}

GardenTextureBaker::Backend GardenTextureBaker::get_backend() const {
	ensure_backend_initialized();
	MutexLock lock(state_mutex);
	return static_cast<Backend>(active_backend->get_backend_type());
}

String GardenTextureBaker::get_backend_name() const {
	ensure_backend_initialized();
	MutexLock lock(state_mutex);
	return active_backend->get_backend_name();
}

bool GardenTextureBaker::is_gpu_available() const {
	ensure_backend_initialized();
	MutexLock lock(state_mutex);
	return active_backend->is_gpu_backend();
}

int GardenTextureBaker::get_vram_budget_mb() const {
	MutexLock lock(state_mutex);
	return vram_budget_mb;
}

void GardenTextureBaker::set_vram_budget_mb(int p_budget_mb) {
	MutexLock lock(state_mutex);
	vram_budget_mb = std::max(128, std::min(1920, p_budget_mb));
	gpu_backend.set_vram_budget_mb(vram_budget_mb);
	cpu_backend.set_vram_budget_mb(vram_budget_mb);
}

int64_t GardenTextureBaker::begin_batch() {
	ensure_backend_initialized();
	MutexLock lock(state_mutex);
	const int64_t id = next_batch_id++;
	batches.insert(id, memnew(BatchState));
	return id;
}

int32_t GardenTextureBaker::enqueue_pack_texture(
		int64_t p_batch_id,
		const TypedArray<PackedByteArray> &p_channel_sources,
		const PackedInt32Array &p_source_dims,
		const PackedFloat32Array &p_constant_fills,
		int p_out_width,
		int p_out_height,
		BakeFormat p_format,
		uint32_t p_mip_flags,
		float p_alpha_coverage_threshold,
		float p_rdo_lambda,
		const PackedByteArray &p_normal_for_roughness,
		int p_normal_width,
		int p_normal_height) {
	ERR_FAIL_COND_V(p_out_width <= 0 || p_out_height <= 0, -1);
	ERR_FAIL_COND_V_MSG(!GardenBaker::is_valid_bake_format(p_format), -1, "Invalid GardenTextureBaker BakeFormat.");

	MutexLock lock(state_mutex);
	BatchState **batch_ptr = batches.getptr(p_batch_id);
	ERR_FAIL_NULL_V_MSG(batch_ptr, -1, "Invalid GardenTextureBaker batch ID.");
	BatchState *batch = *batch_ptr;
	ERR_FAIL_COND_V_MSG(batch->submitted, -1, "Cannot enqueue into an already submitted batch.");

	GardenBaker::BakeJob job;
	job.job_id = static_cast<int32_t>(batch->jobs.size());
	job.kind = GardenBaker::JOB_PACK_TEXTURE;
	job.pack.out_width = p_out_width;
	job.pack.out_height = p_out_height;
	job.pack.format = static_cast<GardenBaker::BakeFormat>(p_format);
	job.pack.mip_flags = p_mip_flags;
	job.pack.alpha_coverage_threshold = p_alpha_coverage_threshold;
	job.pack.rdo_lambda = p_rdo_lambda;
	job.pack.normal_for_roughness = packed_to_vector(p_normal_for_roughness);
	job.pack.normal_width = p_normal_width;
	job.pack.normal_height = p_normal_height;

	const int src_count = p_channel_sources.size();
	job.pack.channel_sources.resize(src_count);
	for (int i = 0; i < src_count; i++) {
		const PackedByteArray arr = p_channel_sources[i];
		job.pack.channel_sources.write[i] = packed_to_vector(arr);
	}

	for (int c = 0; c < 4; c++) {
		if (c < p_constant_fills.size()) {
			job.pack.constant_fills[c] = p_constant_fills[c];
		}
		const int base = c * 6;
		if (base + 5 < p_source_dims.size()) {
			job.pack.channels[c].src_idx = p_source_dims[base + 0];
			job.pack.channels[c].width = p_source_dims[base + 1];
			job.pack.channels[c].height = p_source_dims[base + 2];
			job.pack.channels[c].format = p_source_dims[base + 3];
			job.pack.channels[c].channel = p_source_dims[base + 4];
			job.pack.channels[c].invert = p_source_dims[base + 5];
		}
	}

	batch->jobs.push_back(job);
	return job.job_id;
}

int32_t GardenTextureBaker::enqueue_normal_to_height(
		int64_t p_batch_id,
		const PackedByteArray &p_normal_pixels,
		int p_width,
		int p_height,
		int p_bytes_per_pixel,
		bool p_green_down,
		int p_max_side,
		float p_low_cut_fraction,
		float p_clip_tail,
		BakeFormat p_output_format,
		float p_rdo_lambda) {
	ERR_FAIL_COND_V(p_width <= 0 || p_height <= 0, -1);
	ERR_FAIL_COND_V_MSG(!GardenBaker::is_valid_bake_format(p_output_format), -1, "Invalid GardenTextureBaker output BakeFormat.");

	MutexLock lock(state_mutex);
	BatchState **batch_ptr = batches.getptr(p_batch_id);
	ERR_FAIL_NULL_V_MSG(batch_ptr, -1, "Invalid GardenTextureBaker batch ID.");
	BatchState *batch = *batch_ptr;
	ERR_FAIL_COND_V_MSG(batch->submitted, -1, "Cannot enqueue into an already submitted batch.");

	GardenBaker::BakeJob job;
	job.job_id = static_cast<int32_t>(batch->jobs.size());
	job.kind = GardenBaker::JOB_NORMAL_TO_HEIGHT;
	job.normal_height.normal_pixels = packed_to_vector(p_normal_pixels);
	job.normal_height.width = p_width;
	job.normal_height.height = p_height;
	job.normal_height.bytes_per_pixel = p_bytes_per_pixel;
	job.normal_height.green_down = p_green_down;
	job.normal_height.max_side = p_max_side;
	job.normal_height.low_cut_fraction = p_low_cut_fraction;
	job.normal_height.clip_tail = p_clip_tail;
	job.normal_height.output_format = static_cast<GardenBaker::BakeFormat>(p_output_format);
	job.normal_height.rdo_lambda = p_rdo_lambda;

	batch->jobs.push_back(job);
	return job.job_id;
}

int32_t GardenTextureBaker::enqueue_linear_mips_tail(
		int64_t p_batch_id,
		const PackedByteArray &p_rgba8_mip_chain,
		int p_width,
		int p_height,
		int p_mip_count,
		BakeFormat p_format) {
	ERR_FAIL_COND_V(p_width <= 0 || p_height <= 0, -1);
	ERR_FAIL_COND_V_MSG(!GardenBaker::is_valid_bake_format(p_format), -1, "Invalid GardenTextureBaker BakeFormat.");

	MutexLock lock(state_mutex);
	BatchState **batch_ptr = batches.getptr(p_batch_id);
	ERR_FAIL_NULL_V_MSG(batch_ptr, -1, "Invalid GardenTextureBaker batch ID.");
	BatchState *batch = *batch_ptr;
	ERR_FAIL_COND_V_MSG(batch->submitted, -1, "Cannot enqueue into an already submitted batch.");

	GardenBaker::BakeJob job;
	job.job_id = static_cast<int32_t>(batch->jobs.size());
	job.kind = GardenBaker::JOB_LINEAR_MIPS_TAIL;
	job.linear_mips.rgba8_mip_chain = packed_to_vector(p_rgba8_mip_chain);
	job.linear_mips.width = p_width;
	job.linear_mips.height = p_height;
	job.linear_mips.mip_count = p_mip_count;
	job.linear_mips.format = static_cast<GardenBaker::BakeFormat>(p_format);

	batch->jobs.push_back(job);
	return job.job_id;
}

void GardenTextureBaker::_execute_batch_task(void *p_userdata) {
	AsyncBatchRunner *runner = static_cast<AsyncBatchRunner *>(p_userdata);
	*runner->status = runner->backend->execute_batch(*runner->jobs, *runner->results);
	*runner->completed = true;
	memdelete(runner);
}

void GardenTextureBaker::_run_batch_now(BatchState *p_batch) {
	p_batch->status = active_backend->execute_batch(p_batch->jobs, p_batch->results);
	p_batch->completed = true;
}

Error GardenTextureBaker::submit_batch(int64_t p_batch_id) {
	ensure_backend_initialized();
	MutexLock lock(state_mutex);
	BatchState **batch_ptr = batches.getptr(p_batch_id);
	ERR_FAIL_NULL_V_MSG(batch_ptr, ERR_INVALID_PARAMETER, "Invalid GardenTextureBaker batch ID.");
	BatchState *batch = *batch_ptr;
	if (batch->submitted) {
		return OK;
	}
	batch->submitted = true;

	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (wtp != nullptr) {
		AsyncBatchRunner *runner = memnew(AsyncBatchRunner);
		runner->baker = this;
		runner->backend = active_backend;
		runner->jobs = &batch->jobs;
		runner->results = &batch->results;
		runner->status = &batch->status;
		runner->completed = &batch->completed;
		batch->task_id = wtp->add_native_task(&_execute_batch_task, runner, false, "GardenTextureBakerBatch");
	} else {
		_run_batch_now(batch);
	}
	return OK;
}

Array GardenTextureBaker::wait_batch(int64_t p_batch_id) {
	BatchState *batch = nullptr;
	{
		MutexLock lock(state_mutex);
		BatchState **batch_ptr = batches.getptr(p_batch_id);
		ERR_FAIL_NULL_V_MSG(batch_ptr, Array(), "Invalid GardenTextureBaker batch ID.");
		batch = *batch_ptr;
		batches.erase(p_batch_id);
	}

	if (!batch->submitted) {
		ensure_backend_initialized();
		_run_batch_now(batch);
	} else if (batch->task_id != WorkerThreadPool::INVALID_TASK_ID) {
		WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
		if (wtp != nullptr) {
			wtp->wait_for_task_completion(batch->task_id);
		}
	}

	Array out;
	out.resize(batch->results.size());
	for (int i = 0; i < batch->results.size(); i++) {
		const GardenBaker::BakeJobResult &r = batch->results[i];
		Dictionary d;
		d["job_id"] = r.job_id;
		d["data"] = vector_to_packed(r.data);
		d["width"] = r.width;
		d["height"] = r.height;
		d["mip_count"] = r.mip_count;
		d["scale"] = r.scale;
		d["reference_offset"] = r.reference_offset;
		d["slope_residual"] = r.slope_residual;
		out[i] = d;
	}

	memdelete(batch);
	return out;
}

void GardenTextureBaker::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_backend"), &GardenTextureBaker::get_backend);
	ClassDB::bind_method(D_METHOD("get_backend_name"), &GardenTextureBaker::get_backend_name);
	ClassDB::bind_method(D_METHOD("is_gpu_available"), &GardenTextureBaker::is_gpu_available);
	ClassDB::bind_method(D_METHOD("get_vram_budget_mb"), &GardenTextureBaker::get_vram_budget_mb);
	ClassDB::bind_method(D_METHOD("set_vram_budget_mb", "budget_mb"), &GardenTextureBaker::set_vram_budget_mb);

	ClassDB::bind_method(D_METHOD("begin_batch"), &GardenTextureBaker::begin_batch);
	ClassDB::bind_method(
			D_METHOD("enqueue_pack_texture",
					"batch_id",
					"channel_sources",
					"source_dims",
					"constant_fills",
					"out_width",
					"out_height",
					"format",
					"mip_flags",
					"alpha_coverage_threshold",
					"rdo_lambda",
					"normal_for_roughness",
					"normal_width",
					"normal_height"),
			&GardenTextureBaker::enqueue_pack_texture,
			DEFVAL(0.0f),
			DEFVAL(0.0f),
			DEFVAL(PackedByteArray()),
			DEFVAL(0),
			DEFVAL(0));
	ClassDB::bind_method(
			D_METHOD("enqueue_normal_to_height",
					"batch_id",
					"normal_pixels",
					"width",
					"height",
					"bytes_per_pixel",
					"green_down",
					"max_side",
					"low_cut_fraction",
					"clip_tail",
					"output_format",
					"rdo_lambda"),
			&GardenTextureBaker::enqueue_normal_to_height,
			DEFVAL(0.0f));
	ClassDB::bind_method(
			D_METHOD("enqueue_linear_mips_tail",
					"batch_id",
					"rgba8_mip_chain",
					"width",
					"height",
					"mip_count",
					"format"),
			&GardenTextureBaker::enqueue_linear_mips_tail);
	ClassDB::bind_method(D_METHOD("submit_batch", "batch_id"), &GardenTextureBaker::submit_batch);
	ClassDB::bind_method(D_METHOD("wait_batch", "batch_id"), &GardenTextureBaker::wait_batch);

	BIND_ENUM_CONSTANT(BACKEND_VULKAN_COMPUTE);
	BIND_ENUM_CONSTANT(BACKEND_CPU_FALLBACK);

	BIND_ENUM_CONSTANT(FORMAT_BC1);
	BIND_ENUM_CONSTANT(FORMAT_BC2);
	BIND_ENUM_CONSTANT(FORMAT_BC3);
	BIND_ENUM_CONSTANT(FORMAT_BC4);
	BIND_ENUM_CONSTANT(FORMAT_BC5);
	BIND_ENUM_CONSTANT(FORMAT_BC7);
	BIND_ENUM_CONSTANT(FORMAT_R16);
	BIND_ENUM_CONSTANT(FORMAT_RGBA8);
	BIND_ENUM_CONSTANT(FORMAT_R32F);

	BIND_ENUM_CONSTANT(MIP_FLAG_NONE);
	BIND_ENUM_CONSTANT(MIP_FLAG_SRGB);
	BIND_ENUM_CONSTANT(MIP_FLAG_NORMAL);
	BIND_ENUM_CONSTANT(MIP_FLAG_ALPHA_WEIGHTED);
	BIND_ENUM_CONSTANT(MIP_FLAG_SPECULAR_AA);
	BIND_ENUM_CONSTANT(MIP_FLAG_PRESERVE_ALPHA_COV);
	BIND_ENUM_CONSTANT(MIP_FLAG_PRESERVE_STORED_ALPHA);
}
