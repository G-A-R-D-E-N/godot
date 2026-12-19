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

#include "baker_anim_gpak.h"
#include "baker_animation_batch.h"
#include "baker_audio_batch.h"
#include "baker_cubemap_layer.h"
#include "baker_dds_batch.h"
#include "baker_far_shadow_raster.h"
#include "baker_gpak_writer.h"
#include "baker_hair_scalp_cap.h"
#include "baker_hair_strands.h"
#include "baker_hex_tiling.h"
#include "baker_hlod_layers_pack.h"
#include "baker_nif_converter.h"
#include "baker_npc_rig_batch.h"
#include "baker_openpbr_heights.h"
#include "baker_openpbr_slots.h"
#include "baker_palette_atlas.h"
#include "baker_palette_bake.h"
#include "baker_resource_batch.h"
#include "baker_scene_emitter.h"
#include "baker_skin_tint.h"
#include "baker_skin_tint_batch.h"
#include "baker_spec_tint.h"
#include "baker_terrain_lod_pages.h"
#include "baker_vertex_occlusion.h"
#include "baker_worldspace_batch.h"

#include "core/config/project_settings.h"
#include "core/object/class_db.h"
#include "core/object/worker_thread_pool.h"

#include <algorithm>

GardenTextureBaker *GardenTextureBaker::singleton = nullptr;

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
		vram_budget_mb = CLAMP(configured, 128, 1920);
	}
}

GardenTextureBaker::~GardenTextureBaker() {
	{
		MutexLock<BinaryMutex> qlock(batch_queue_mutex);
		batch_thread_shutdown = true;
		batch_queue_cv.notify_all();
		batch_done_cv.notify_all();
	}
	if (batch_thread.is_started()) {
		batch_thread.wait_to_finish();
	}
	Vector<BatchState *> pending;
	{
		MutexLock lock(state_mutex);
		for (const KeyValue<int64_t, BatchState *> &kv : batches) {
			pending.push_back(kv.value);
		}
		batches.clear();
	}
	for (BatchState *batch : pending) {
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
	vram_budget_mb = CLAMP(p_budget_mb, 128, 1920);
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

int32_t GardenTextureBaker::enqueue_pack_texture(int64_t p_batch_id, const Dictionary &p_spec) {
	const int out_width = int(p_spec.get("out_width", 0));
	const int out_height = int(p_spec.get("out_height", 0));
	const int fmt = int(p_spec.get("format", FORMAT_BC7));
	ERR_FAIL_COND_V(out_width <= 0 || out_height <= 0, -1);
	ERR_FAIL_COND_V_MSG(!GardenBaker::is_valid_bake_format(fmt), -1, "Invalid GardenTextureBaker BakeFormat.");

	MutexLock lock(state_mutex);
	BatchState **batch_ptr = batches.getptr(p_batch_id);
	ERR_FAIL_NULL_V_MSG(batch_ptr, -1, "Invalid GardenTextureBaker batch ID.");
	BatchState *batch = *batch_ptr;
	ERR_FAIL_COND_V_MSG(batch->submitted, -1, "Cannot enqueue into an already submitted batch.");

	GardenBaker::BakeJob job;
	job.job_id = static_cast<int32_t>(batch->jobs.size());
	job.kind = GardenBaker::JOB_PACK_TEXTURE;
	job.pack.out_width = out_width;
	job.pack.out_height = out_height;
	job.pack.format = static_cast<GardenBaker::BakeFormat>(fmt);
	job.pack.mip_flags = uint32_t(int64_t(p_spec.get("mip_flags", 0)));
	job.pack.alpha_coverage_threshold = float(p_spec.get("alpha_coverage_threshold", 0.0f));
	job.pack.rdo_lambda = float(p_spec.get("rdo_lambda", 0.0f));
	job.pack.normal_for_roughness = PackedByteArray(p_spec.get("normal_for_roughness", PackedByteArray()));
	job.pack.normal_width = int(p_spec.get("normal_width", 0));
	job.pack.normal_height = int(p_spec.get("normal_height", 0));

	const Array channel_sources = p_spec.get("channel_sources", Array());
	job.pack.channel_sources.resize(channel_sources.size());
	for (int i = 0; i < channel_sources.size(); i++) {
		job.pack.channel_sources.write[i] = PackedByteArray(channel_sources[i]);
	}

	const PackedInt32Array source_dims = p_spec.get("source_dims", PackedInt32Array());
	const PackedFloat32Array constant_fills = p_spec.get("constant_fills", PackedFloat32Array());
	for (int c = 0; c < 4; c++) {
		if (c < constant_fills.size()) {
			job.pack.constant_fills[c] = constant_fills[c];
		}
		const int base = c * 6;
		if (base + 5 < source_dims.size()) {
			job.pack.channels[c].src_idx = source_dims[base + 0];
			job.pack.channels[c].width = source_dims[base + 1];
			job.pack.channels[c].height = source_dims[base + 2];
			job.pack.channels[c].format = source_dims[base + 3];
			job.pack.channels[c].channel = source_dims[base + 4];
			job.pack.channels[c].invert = source_dims[base + 5];
		}
	}

	batch->jobs.push_back(job);
	return job.job_id;
}

int32_t GardenTextureBaker::enqueue_normal_to_height(int64_t p_batch_id, const Dictionary &p_spec) {
	const int width = int(p_spec.get("width", 0));
	const int height = int(p_spec.get("height", 0));
	const int out_fmt = int(p_spec.get("output_format", FORMAT_R16));
	ERR_FAIL_COND_V(width <= 0 || height <= 0, -1);
	ERR_FAIL_COND_V_MSG(!GardenBaker::is_valid_height_format(out_fmt), -1, "Invalid GardenTextureBaker height output BakeFormat.");

	MutexLock lock(state_mutex);
	BatchState **batch_ptr = batches.getptr(p_batch_id);
	ERR_FAIL_NULL_V_MSG(batch_ptr, -1, "Invalid GardenTextureBaker batch ID.");
	BatchState *batch = *batch_ptr;
	ERR_FAIL_COND_V_MSG(batch->submitted, -1, "Cannot enqueue into an already submitted batch.");

	GardenBaker::BakeJob job;
	job.job_id = static_cast<int32_t>(batch->jobs.size());
	job.kind = GardenBaker::JOB_NORMAL_TO_HEIGHT;
	job.normal_height.normal_pixels = PackedByteArray(p_spec.get("normal_pixels", PackedByteArray()));
	job.normal_height.width = width;
	job.normal_height.height = height;
	job.normal_height.bytes_per_pixel = int(p_spec.get("bytes_per_pixel", 4));
	job.normal_height.green_down = bool(p_spec.get("green_down", true));
	job.normal_height.max_side = int(p_spec.get("max_side", 1024));
	const float low_cut = float(p_spec.get("low_cut_fraction", 0.0f));
	job.normal_height.low_cut_fraction = Math::is_finite(low_cut) ? low_cut : 0.0f;
	job.normal_height.clip_tail = float(p_spec.get("clip_tail", 0.01f));
	job.normal_height.output_format = static_cast<GardenBaker::BakeFormat>(out_fmt);
	job.normal_height.rdo_lambda = float(p_spec.get("rdo_lambda", 0.0f));
	job.normal_height.max_slope_residual = float(p_spec.get("max_slope_residual", 0.0f));
	job.normal_height.min_relief_texels = float(p_spec.get("min_relief_texels", 0.0f));
	job.normal_height.generate_mipmaps = bool(p_spec.get("generate_mipmaps", false));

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
	job.linear_mips.rgba8_mip_chain = p_rgba8_mip_chain;
	job.linear_mips.width = p_width;
	job.linear_mips.height = p_height;
	job.linear_mips.mip_count = p_mip_count;
	job.linear_mips.format = static_cast<GardenBaker::BakeFormat>(p_format);

	batch->jobs.push_back(job);
	return job.job_id;
}

void GardenTextureBaker::_batch_thread_entry(void *p_userdata) {
	static_cast<GardenTextureBaker *>(p_userdata)->_batch_thread_loop();
}

void GardenTextureBaker::_batch_thread_loop() {
	while (true) {
		BatchState *batch = nullptr;
		{
			MutexLock<BinaryMutex> qlock(batch_queue_mutex);
			while (submitted_queue.is_empty() && !batch_thread_shutdown) {
				batch_queue_cv.wait(qlock);
			}
			if (batch_thread_shutdown) {
				break;
			}
			batch = submitted_queue[0];
			submitted_queue.remove_at(0);
		}

		batch->status = active_backend->execute_batch(batch->jobs, batch->results);

		{
			MutexLock<BinaryMutex> qlock(batch_queue_mutex);
			batch->completed = true;
			batch_done_cv.notify_all();
		}
	}
}

void GardenTextureBaker::_run_batch_now(BatchState *p_batch) {
	p_batch->status = active_backend->execute_batch(p_batch->jobs, p_batch->results);
	MutexLock<BinaryMutex> qlock(batch_queue_mutex);
	p_batch->completed = true;
	batch_done_cv.notify_all();
}

Error GardenTextureBaker::submit_batch(int64_t p_batch_id) {
	ensure_backend_initialized();
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool on_pool_worker = (wtp != nullptr) &&
			(wtp->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
					wtp->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);

	BatchState *batch = nullptr;
	bool run_inline = false;
	{
		MutexLock lock(state_mutex);
		BatchState **batch_ptr = batches.getptr(p_batch_id);
		ERR_FAIL_NULL_V_MSG(batch_ptr, ERR_INVALID_PARAMETER, "Invalid GardenTextureBaker batch ID.");
		batch = *batch_ptr;
		if (batch->submitted) {
			return OK;
		}
		if (batch->jobs.is_empty()) {
			batch->submitted = true;
			batch->completed = true;
			return OK;
		}

#ifdef THREADS_ENABLED
		if (on_pool_worker) {
			// Run inline when submitted from a WorkerThreadPool worker so ~GardenTextureBaker()
			// on that worker can never block joining batch_thread while it waits on the pool.
			batch->submitted = true;
			run_inline = true;
		} else {
			MutexLock<BinaryMutex> qlock(batch_queue_mutex);
			if (batch_thread_shutdown) {
				return ERR_UNAVAILABLE;
			}
			if (submitted_queue.push_back(batch)) {
				return ERR_OUT_OF_MEMORY;
			}
			if (!batch_thread_started) {
				batch_thread.start(&_batch_thread_entry, this);
				batch_thread_started = true;
			}
			batch->submitted = true;
			batch_queue_cv.notify_one();
		}
#else
		(void)on_pool_worker;
		batch->submitted = true;
		run_inline = true;
#endif
	}

	if (run_inline) {
		_run_batch_now(batch);
	}
	return OK;
}

Array GardenTextureBaker::wait_batch(int64_t p_batch_id) {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const bool on_pool_worker = (wtp != nullptr) &&
			(wtp->get_caller_task_id() != WorkerThreadPool::INVALID_TASK_ID ||
					wtp->get_caller_group_id() != WorkerThreadPool::INVALID_TASK_ID);

	BatchState *batch = nullptr;
	bool was_submitted = false;
	{
		MutexLock lock(state_mutex);
		BatchState **batch_ptr = batches.getptr(p_batch_id);
		ERR_FAIL_NULL_V_MSG(batch_ptr, Array(), "Invalid GardenTextureBaker batch ID.");
		batch = *batch_ptr;
		if (batch->waiting) {
			return Array();
		}
		if (batch->submitted) {
			MutexLock<BinaryMutex> qlock(batch_queue_mutex);
			if (on_pool_worker && !batch->completed) {
				ERR_FAIL_V_MSG(Array(), "Cannot block a WorkerThreadPool thread waiting on an in-flight GardenTextureBaker batch.");
			}
		}
		batch->waiting = true;
		was_submitted = batch->submitted;
	}

	if (!was_submitted) {
		ensure_backend_initialized();
		_run_batch_now(batch);
	} else {
		bool is_done = false;
		{
			MutexLock<BinaryMutex> qlock(batch_queue_mutex);
			while (!batch->completed && !batch_thread_shutdown) {
				batch_done_cv.wait(qlock);
			}
			is_done = batch->completed;
		}
		if (!is_done) {
			MutexLock lock(state_mutex);
			batch->waiting = false;
			return Array();
		}
	}

	{
		MutexLock lock(state_mutex);
		batches.erase(p_batch_id);
	}

	Array out;
	out.resize(batch->results.size());
	for (int i = 0; i < batch->results.size(); i++) {
		const GardenBaker::BakeJobResult &r = batch->results[i];
		Dictionary d;
		d["job_id"] = r.job_id;
		d["data"] = r.data;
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

GardenBaker::IBakerBackend *GardenTextureBaker::_get_active_backend() {
	ensure_backend_initialized();
	MutexLock lock(state_mutex);
	return active_backend;
}

Array GardenTextureBaker::bake_dds_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_dds_stex_batch(_get_active_backend(), p_specs, p_writer);
}

Array GardenTextureBaker::bake_openpbr_heights_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_openpbr_heights_batch(_get_active_backend(), p_specs, p_writer);
}

Array GardenTextureBaker::bake_openpbr_slots_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_openpbr_slots_batch(_get_active_backend(), p_specs, p_writer);
}

Array GardenTextureBaker::bake_openpbr_haze_retro_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_openpbr_haze_retro_batch(_get_active_backend(), p_specs, p_writer);
}

Array GardenTextureBaker::bake_mesh_scenes_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_mesh_scenes_batch(p_specs, p_writer);
}

Array GardenTextureBaker::bake_nif_batch_to_gpak(const String &p_radicle_lib_path, const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_nif_batch_to_gpak(p_radicle_lib_path, p_specs, p_writer);
}

Dictionary GardenTextureBaker::bake_npc_rigs_batch(const String &p_radicle_lib_path, const TypedArray<Dictionary> &p_specs, int p_max_threads) {
	return GardenBaker::execute_npc_rigs_batch(p_radicle_lib_path, p_specs, p_max_threads);
}

Dictionary GardenTextureBaker::bake_worldspace_cells_batch(const Dictionary &p_spec) {
	return GardenBaker::execute_worldspace_cells_batch(p_spec);
}

Array GardenTextureBaker::bake_skin_tint_batch_to_gpak(const Array &p_specs, const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_skin_tint_batch(_get_active_backend(), p_specs, p_writer);
}
PackedFloat32Array GardenTextureBaker::bake_vertex_occlusion(
		const PackedVector3Array &p_positions,
		const PackedVector3Array &p_normals,
		const PackedInt32Array &p_indices,
		const Dictionary &p_options) {
	return GardenBaker::bake_vertex_occlusion(p_positions, p_normals, p_indices, p_options);
}

Array GardenTextureBaker::bake_vertex_occlusion_batch(const Array &p_specs) {
	return GardenBaker::bake_vertex_occlusion_batch(p_specs);
}

Array GardenTextureBaker::detect_hex_lattice_batch(const Array &p_specs) {
	return GardenBaker::execute_hex_lattice_batch(p_specs);
}

Dictionary GardenTextureBaker::pack_ba2_audio_batch_to_gpak(
		const String &p_radicle_lib_path,
		const PackedStringArray &p_ba2_paths,
		const Dictionary &p_options,
		const Ref<GpakWriter> &p_writer) {
	return GardenBaker::execute_ba2_audio_batch(p_radicle_lib_path, p_ba2_paths, p_options, p_writer);
}

Dictionary GardenTextureBaker::pack_resources_batch_to_gpak(
		const PackedStringArray &p_virtual_paths,
		const Array &p_resources,
		const Ref<GpakWriter> &p_writer,
		int p_compression_mode,
		int p_saver_flags) {
	return GardenBaker::execute_resources_batch(p_virtual_paths, p_resources, p_writer, p_compression_mode, p_saver_flags);
}

Dictionary GardenTextureBaker::pack_gpak_batch_v1(
		const Array &p_entries,
		const String &p_output_path,
		const Dictionary &p_options) {
	return GardenBaker::execute_gpak_batch_v1(p_entries, p_output_path, p_options);
}

Dictionary GardenTextureBaker::pack_animation_batch_to_gpak(
		const PackedStringArray &p_virtual_paths,
		const Array &p_items,
		const Ref<GpakWriter> &p_writer,
		int p_compression_mode) {
	return GardenBaker::execute_animation_batch(p_virtual_paths, p_items, p_writer, p_compression_mode);
}

Dictionary GardenTextureBaker::pack_animation_batch_to_gpak_v1(
		const Array &p_entries,
		const String &p_output_path,
		const Dictionary &p_options) {
	return GardenBaker::execute_animation_batch_to_gpak_v1(p_entries, p_output_path, p_options);
}

Dictionary GardenTextureBaker::pack_palette_atlas_v1(const Dictionary &p_spec) {
	return GardenBaker::pack_palette_atlas_v1(p_spec);
}

Array GardenTextureBaker::palette_bake_batch(const Array &p_specs) {
	return GardenBaker::palette_bake_batch(p_specs);
}

Array GardenTextureBaker::composite_tint_layers_batch(const Array &p_specs) {
	return GardenBaker::composite_tint_layers_batch(p_specs);
}

PackedByteArray GardenTextureBaker::apply_rgb_luts(const PackedByteArray &p_pixels, const PackedByteArray &p_luts) {
	return GardenBaker::apply_rgb_luts(p_pixels, p_luts);
}

PackedByteArray GardenTextureBaker::bake_cubemap_layer(
		const PackedByteArray &p_rgba,
		int p_width,
		int p_height,
		const PackedFloat64Array &p_layer,
		int p_layer_width,
		int p_layer_height,
		bool p_chain) {
	return GardenBaker::bake_cubemap_layer(p_rgba, p_width, p_height, p_layer, p_layer_width, p_layer_height, p_chain);
}

PackedByteArray GardenTextureBaker::bake_cubemap_atlas_layer(
		const PackedByteArray &p_rgba,
		const PackedFloat64Array &p_layer,
		const Dictionary &p_spec) {
	GardenBaker::CubemapAtlasLayerArgs args;
	args.layer_width = int(p_spec.get("layer_width", 0));
	args.layer_height = int(p_spec.get("layer_height", 0));
	args.diffuse_width = int(p_spec.get("diffuse_width", 0));
	args.atlas_width = int(p_spec.get("atlas_width", 0));
	args.atlas_height = int(p_spec.get("atlas_height", 0));
	args.source_levels = p_spec.get("source_levels", PackedInt32Array());
	args.source_uvs = p_spec.get("source_uvs", PackedFloat32Array());
	args.clamp = bool(p_spec.get("clamp", false));
	return GardenBaker::bake_cubemap_atlas_layer(p_rgba, p_layer, args);
}

static std::vector<GardenBaker::SpecTintPart> spec_tint_parts_from(const Array &p_parts) {
	std::vector<GardenBaker::SpecTintPart> parts;
	parts.reserve(size_t(p_parts.size()));
	for (int i = 0; i < p_parts.size(); i++) {
		const Dictionary d = p_parts[i];
		GardenBaker::SpecTintPart part;
		const PackedFloat32Array uvs = d.get("uvs", PackedFloat32Array());
		part.uvs.assign(uvs.ptr(), uvs.ptr() + uvs.size());
		const PackedInt32Array tris = d.get("tris", PackedInt32Array());
		part.tris.assign(tris.ptr(), tris.ptr() + tris.size());
		const PackedFloat32Array scale = d.get("uv_scale", PackedFloat32Array());
		if (scale.size() == 2) {
			part.uv_scale[0] = scale[0];
			part.uv_scale[1] = scale[1];
		}
		const PackedFloat32Array offset = d.get("uv_offset", PackedFloat32Array());
		if (offset.size() == 2) {
			part.uv_offset[0] = offset[0];
			part.uv_offset[1] = offset[1];
		}
		part.clamp = bool(d.get("clamp", false));
		const PackedFloat64Array tint = d.get("tint", PackedFloat64Array());
		if (tint.size() == 3) {
			for (int c = 0; c < 3; c++) {
				part.tint[c] = tint[c];
			}
		}
		part.diffuse_group = int(d.get("diffuse_group", -1));
		const PackedFloat64Array weight = d.get("diffuse_weight", PackedFloat64Array());
		if (weight.size() == 3) {
			part.has_diffuse_weight = true;
			for (int c = 0; c < 3; c++) {
				part.diffuse_weight[c] = weight[c];
			}
		}
		parts.push_back(part);
	}
	return parts;
}

Dictionary GardenTextureBaker::spec_tint_group(
		const PackedByteArray &p_ss_rgba,
		int p_width,
		int p_height,
		const Array &p_parts,
		int p_diffuse_groups,
		double p_peak) {
	Dictionary out;
	out["ok"] = false;
	if (p_width <= 0 || p_height <= 0 || p_ss_rgba.size() != p_width * p_height * 4) {
		return out;
	}
	GardenBaker::SpecTintGroup group;
	const std::vector<GardenBaker::SpecTintPart> parts = spec_tint_parts_from(p_parts);
	if (!GardenBaker::bake_spec_tint_group(p_ss_rgba.ptr(), p_width, p_height, parts, p_diffuse_groups, p_peak, group)) {
		return out;
	}
	PackedByteArray spec;
	spec.resize(int(group.spec.size()));
	std::copy(group.spec.begin(), group.spec.end(), spec.ptrw());
	PackedFloat32Array smoothness;
	smoothness.resize(int(group.smoothness.size()));
	std::copy(group.smoothness.begin(), group.smoothness.end(), smoothness.ptrw());
	Array layers;
	for (const std::vector<double> &layer_values : group.diffuse_layers) {
		PackedFloat64Array layer;
		layer.resize(int(layer_values.size()));
		std::copy(layer_values.begin(), layer_values.end(), layer.ptrw());
		layers.push_back(layer);
	}
	Dictionary guard;
	guard["non_finite_triangles"] = group.guard.non_finite_triangles;
	guard["whole_tile_parts"] = group.guard.whole_tile_parts;
	guard["spread_triangles"] = group.guard.spread_triangles;
	out["ok"] = true;
	out["spec"] = spec;
	out["smoothness"] = smoothness;
	out["diffuse_layers"] = layers;
	out["guard"] = guard;
	return out;
}

PackedFloat64Array GardenTextureBaker::spec_full_layer(const PackedFloat32Array &p_smoothness, const PackedFloat64Array &p_weight) {
	PackedFloat64Array out;
	if (p_weight.size() != 3) {
		return out;
	}
	const std::vector<float> smoothness(p_smoothness.ptr(), p_smoothness.ptr() + p_smoothness.size());
	const double weight[3] = { p_weight[0], p_weight[1], p_weight[2] };
	const std::vector<double> layer = GardenBaker::spec_full_layer(smoothness, weight);
	out.resize(int(layer.size()));
	std::copy(layer.begin(), layer.end(), out.ptrw());
	return out;
}

Dictionary GardenTextureBaker::far_shadow_raster_region(const Dictionary &p_spec) {
	GardenBaker::FarShadowRasterRequest request;
	request.positions = p_spec.get("positions", PackedFloat32Array());
	request.mesh_triangle_counts = p_spec.get("mesh_triangle_counts", PackedInt32Array());
	request.placement_meshes = p_spec.get("placement_meshes", PackedInt32Array());
	request.matrices = p_spec.get("matrices", PackedFloat64Array());
	request.min_cell_x = int(p_spec.get("min_cell_x", 0));
	request.min_cell_y = int(p_spec.get("min_cell_y", 0));
	request.max_cell_x = int(p_spec.get("max_cell_x", 0));
	request.max_cell_y = int(p_spec.get("max_cell_y", 0));
	request.cell_metres = double(p_spec.get("cell_metres", 0.0));
	request.texel_metres = double(p_spec.get("texel_metres", 0.0));
	request.texels_per_cell = int(p_spec.get("texels_per_cell", 0));
	request.sub_samples = int(p_spec.get("sub_samples", 0));
	request.spacing = double(p_spec.get("spacing", 0.0));
	request.tests = p_spec.get("tests", Dictionary());
	return GardenBaker::far_shadow_raster_region(request);
}
Dictionary GardenTextureBaker::bake_hair_strands_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_hair_strands_v1(p_spec);
}

Dictionary GardenTextureBaker::bake_hlod_layers_v1(const Dictionary &p_spec) {
	return GardenBaker::bake_hlod_layers_v1(p_spec);
}
void GardenTextureBaker::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_backend"), &GardenTextureBaker::get_backend);
	ClassDB::bind_method(D_METHOD("get_backend_name"), &GardenTextureBaker::get_backend_name);
	ClassDB::bind_method(D_METHOD("is_gpu_available"), &GardenTextureBaker::is_gpu_available);
	ClassDB::bind_method(D_METHOD("get_vram_budget_mb"), &GardenTextureBaker::get_vram_budget_mb);
	ClassDB::bind_method(D_METHOD("set_vram_budget_mb", "budget_mb"), &GardenTextureBaker::set_vram_budget_mb);

	ClassDB::bind_method(D_METHOD("begin_batch"), &GardenTextureBaker::begin_batch);
	ClassDB::bind_method(D_METHOD("enqueue_pack_texture", "batch_id", "spec"), &GardenTextureBaker::enqueue_pack_texture);
	ClassDB::bind_method(D_METHOD("enqueue_normal_to_height", "batch_id", "spec"), &GardenTextureBaker::enqueue_normal_to_height);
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
	ClassDB::bind_method(D_METHOD("bake_dds_batch_to_gpak", "specs", "writer"), &GardenTextureBaker::bake_dds_batch_to_gpak, DEFVAL(Ref<GpakWriter>()));
	ClassDB::bind_method(D_METHOD("bake_openpbr_heights_batch_to_gpak", "specs", "writer"), &GardenTextureBaker::bake_openpbr_heights_batch_to_gpak, DEFVAL(Ref<GpakWriter>()));
	ClassDB::bind_method(D_METHOD("bake_openpbr_slots_batch_to_gpak", "specs", "writer"), &GardenTextureBaker::bake_openpbr_slots_batch_to_gpak, DEFVAL(Ref<GpakWriter>()));
	ClassDB::bind_method(D_METHOD("bake_openpbr_haze_retro_batch_to_gpak", "specs", "writer"), &GardenTextureBaker::bake_openpbr_haze_retro_batch_to_gpak, DEFVAL(Ref<GpakWriter>()));
	ClassDB::bind_method(D_METHOD("bake_mesh_scenes_batch_to_gpak", "specs", "writer"), &GardenTextureBaker::bake_mesh_scenes_batch_to_gpak, DEFVAL(Ref<GpakWriter>()));
	ClassDB::bind_method(D_METHOD("bake_nif_batch_to_gpak", "radicle_lib_path", "specs", "writer"), &GardenTextureBaker::bake_nif_batch_to_gpak, DEFVAL(Ref<GpakWriter>()));
	ClassDB::bind_method(D_METHOD("bake_npc_rigs_batch", "radicle_lib_path", "specs", "max_threads"), &GardenTextureBaker::bake_npc_rigs_batch, DEFVAL(0));
	ClassDB::bind_method(D_METHOD("bake_worldspace_cells_batch", "spec"), &GardenTextureBaker::bake_worldspace_cells_batch);
	ClassDB::bind_method(D_METHOD("bake_skin_tint_batch_to_gpak", "specs", "writer"), &GardenTextureBaker::bake_skin_tint_batch_to_gpak, DEFVAL(Ref<GpakWriter>()));
	ClassDB::bind_method(D_METHOD("bake_vertex_occlusion", "positions", "normals", "indices", "options"), &GardenTextureBaker::bake_vertex_occlusion, DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("bake_vertex_occlusion_batch", "specs"), &GardenTextureBaker::bake_vertex_occlusion_batch);
	ClassDB::bind_method(D_METHOD("detect_hex_lattice_batch", "specs"), &GardenTextureBaker::detect_hex_lattice_batch);
	ClassDB::bind_method(
			D_METHOD("pack_ba2_audio_batch_to_gpak", "radicle_lib_path", "ba2_paths", "options", "writer"),
			&GardenTextureBaker::pack_ba2_audio_batch_to_gpak);
	ClassDB::bind_method(
			D_METHOD("pack_resources_batch_to_gpak", "virtual_paths", "resources", "writer", "compression_mode", "saver_flags"),
			&GardenTextureBaker::pack_resources_batch_to_gpak,
			DEFVAL(GpakWriter::COMPRESSION_ZSTD),
			DEFVAL(0));
	ClassDB::bind_method(
			D_METHOD("pack_gpak_batch_v1", "entries", "output_path", "options"),
			&GardenTextureBaker::pack_gpak_batch_v1,
			DEFVAL(String()),
			DEFVAL(Dictionary()));
	ClassDB::bind_method(
			D_METHOD("pack_animation_batch_to_gpak", "virtual_paths", "items", "writer", "compression_mode"),
			&GardenTextureBaker::pack_animation_batch_to_gpak,
			DEFVAL(GpakWriter::COMPRESSION_ZSTD));
	ClassDB::bind_method(
			D_METHOD("pack_animation_batch_to_gpak_v1", "entries", "output_path", "options"),
			&GardenTextureBaker::pack_animation_batch_to_gpak_v1,
			DEFVAL(String()),
			DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("pack_palette_atlas_v1", "spec"), &GardenTextureBaker::pack_palette_atlas_v1);
	ClassDB::bind_method(D_METHOD("palette_bake_batch", "specs"), &GardenTextureBaker::palette_bake_batch);
	ClassDB::bind_method(D_METHOD("composite_tint_layers_batch", "specs"), &GardenTextureBaker::composite_tint_layers_batch);
	ClassDB::bind_method(D_METHOD("apply_rgb_luts", "pixels", "luts"), &GardenTextureBaker::apply_rgb_luts);
	ClassDB::bind_method(
			D_METHOD("bake_cubemap_layer", "rgba", "width", "height", "layer", "layer_width", "layer_height", "chain"),
			&GardenTextureBaker::bake_cubemap_layer);
	ClassDB::bind_method(
			D_METHOD("bake_cubemap_atlas_layer", "rgba", "layer", "spec"),
			&GardenTextureBaker::bake_cubemap_atlas_layer);
	ClassDB::bind_method(
			D_METHOD("emission_whole_moments", "rgba", "width", "height"),
			&GardenTextureBaker::emission_whole_moments);
	ClassDB::bind_method(
			D_METHOD("spec_full_layer", "smoothness", "weight"),
			&GardenTextureBaker::spec_full_layer);
	ClassDB::bind_method(
			D_METHOD("spec_tint_group", "ss_rgba", "width", "height", "parts", "diffuse_groups", "peak"),
			&GardenTextureBaker::spec_tint_group);
	ClassDB::bind_method(
			D_METHOD("far_shadow_raster_region", "spec"),
			&GardenTextureBaker::far_shadow_raster_region);
	ClassDB::bind_method(
			D_METHOD("step_cloth_chains_batch", "chains", "max_threads"),
			&GardenTextureBaker::step_cloth_chains_batch,
			DEFVAL(0));
	ClassDB::bind_method(
			D_METHOD("step_cloth_chains_batch_v2", "chains", "max_threads"),
			&GardenTextureBaker::step_cloth_chains_batch,
			DEFVAL(0));
	ClassDB::bind_method(
			D_METHOD("tone_from_rgba8", "rgba", "width", "height", "alpha_threshold", "max_size", "alpha_weighted", "linear"),
			&GardenTextureBaker::tone_from_rgba8);
	ClassDB::bind_method(
			D_METHOD("tone_opacity_remap_rgba8", "rgba", "low", "high"),
			&GardenTextureBaker::tone_opacity_remap_rgba8);
	ClassDB::bind_method(
			D_METHOD("select_quadtree_lod_batch", "spec"),
			&GardenTextureBaker::select_quadtree_lod_batch);
	ClassDB::bind_method(
			D_METHOD("select_hlod_nodes_batch", "spec"),
			&GardenTextureBaker::select_hlod_nodes_batch);
	ClassDB::bind_method(
			D_METHOD("bake_sun_cookie", "spec"),
			&GardenTextureBaker::bake_sun_cookie);
	ClassDB::bind_method(
			D_METHOD("bake_detail_mask_v1", "spec"),
			&GardenTextureBaker::bake_detail_mask_v1);
	ClassDB::bind_method(
			D_METHOD("bake_ground_occlusion_v1", "spec"),
			&GardenTextureBaker::bake_ground_occlusion_v1);
	ClassDB::bind_method(
			D_METHOD("bake_hair_strands_v1", "spec"),
			&GardenTextureBaker::bake_hair_strands_v1);
	ClassDB::bind_method(
			D_METHOD("bake_hlod_ao_self_v1", "spec"),
			&GardenTextureBaker::bake_hlod_ao_self_v1);
	ClassDB::bind_method(
			D_METHOD("bake_hlod_mips_v1", "spec"),
			&GardenTextureBaker::bake_hlod_mips_v1);
	ClassDB::bind_method(
			D_METHOD("bake_palette_row_v1", "spec"),
			&GardenTextureBaker::bake_palette_row_v1);
	ClassDB::bind_method(
			D_METHOD("bake_room_leaks_v1", "spec"),
			&GardenTextureBaker::bake_room_leaks_v1);
	ClassDB::bind_method(
			D_METHOD("bake_skin_scatter_v1", "spec"),
			&GardenTextureBaker::bake_skin_scatter_v1);
	ClassDB::bind_method(
			D_METHOD("bake_terrain_lod_pages_v1", "spec"),
			&GardenTextureBaker::bake_terrain_lod_pages_v1);
	ClassDB::bind_method(
			D_METHOD("build_scalp_cap_v1", "spec"),
			&GardenTextureBaker::build_scalp_cap_v1);
	ClassDB::bind_method(
			D_METHOD("compute_cube_tint_v1", "spec"),
			&GardenTextureBaker::compute_cube_tint_v1);
	ClassDB::bind_method(
			D_METHOD("project_hair_skin_v1", "spec"),
			&GardenTextureBaker::project_hair_skin_v1);
	ClassDB::bind_method(
			D_METHOD("rebake_hlod_atlas_v1", "spec"),
			&GardenTextureBaker::rebake_hlod_atlas_v1);
	ClassDB::bind_method(
			D_METHOD("open_loose_cache_session", "radicle_lib_path", "roots"),
			&GardenTextureBaker::open_loose_cache_session);
	ClassDB::bind_method(
			D_METHOD("locate_loose_cached", "session_id", "rel_paths"),
			&GardenTextureBaker::locate_loose_cached);
	ClassDB::bind_method(
			D_METHOD("close_loose_cache_session", "session_id"),
			&GardenTextureBaker::close_loose_cache_session);
	ClassDB::bind_method(
			D_METHOD("bake_hlod_layers_batch", "specs", "max_threads"),
			&GardenTextureBaker::bake_hlod_layers_batch,
			DEFVAL(0));
	ClassDB::bind_method(
			D_METHOD("bake_hlod_layers_v1", "spec"),
			&GardenTextureBaker::bake_hlod_layers_v1);
	ClassDB::bind_method(
			D_METHOD("build_hlod_mega_chunks_v1", "spec"),
			&GardenTextureBaker::build_hlod_mega_chunks_v1);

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
