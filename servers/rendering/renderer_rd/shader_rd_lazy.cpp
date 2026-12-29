/**************************************************************************/
/*  shader_rd_lazy.cpp                                                    */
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

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/templates/safe_refcount.h"
#include "servers/rendering/pipeline_build_tracker.h"
#include "servers/rendering/renderer_rd/shader_rd.h"

#define ENABLE_SHADER_CACHE 1

static constexpr uint64_t CACHE_HEADER_SIZE = 4 + sizeof(uint32_t) * 2;

static bool _read_cache_header(const Ref<FileAccess> &p_file, uint64_t p_file_length, const char *p_expected_magic, uint32_t p_expected_version, uint32_t &r_third_word) {
	if (p_file_length < CACHE_HEADER_SIZE) {
		return false;
	}

	char header[4] = {};
	if (p_file->get_buffer((uint8_t *)header, 4) != 4 || memcmp(header, p_expected_magic, 4) != 0) {
		return false;
	}
	if (p_file->get_32() != p_expected_version) {
		return false;
	}

	r_third_word = p_file->get_32();
	return true;
}

static bool _read_and_create_cached_variant(const Ref<FileAccess> &p_file, uint32_t p_variant_size, RID p_placeholder, const Vector<RD::PipelineImmutableSampler> &p_immutable_samplers, RID &r_shader) {
	Vector<uint8_t> cached_bytes;
	if (cached_bytes.resize_uninitialized(p_variant_size) != OK) {
		return false;
	}
	if (p_file->get_buffer(cached_bytes.ptrw(), p_variant_size) != p_variant_size) {
		return false;
	}

	RID shader = RD::get_singleton()->shader_create_from_bytecode_with_samplers(cached_bytes, p_placeholder, p_immutable_samplers);
	if (shader.is_null()) {
		return false;
	}

	r_shader = shader;
	return true;
}

static bool _write_single_variant_cache_payload(const Ref<FileAccess> &p_file, const Vector<uint8_t> &p_shader_data, const char *p_magic, uint32_t p_version) {
	bool ok = p_file->store_buffer(reinterpret_cast<const uint8_t *>(p_magic), 4) &&
			p_file->store_32(p_version) &&
			p_file->store_32(uint32_t(p_shader_data.size())) &&
			p_file->store_buffer(p_shader_data.ptr(), p_shader_data.size()) &&
			p_file->get_position() == CACHE_HEADER_SIZE + uint64_t(p_shader_data.size()) &&
			p_file->get_error() == OK;
	p_file->close();
	return ok && p_file->get_error() == OK;
}

void ShaderRD::register_lazy_precompile_variant(int p_variant, bool p_requested) {
	if (p_variant < 0 || p_variant >= variant_defines.size() || !variants_enabled[p_variant]) {
		return;
	}
	if (p_requested ? lazy_precompile_requested_mask.is_set(p_variant) : lazy_precompile_registered_mask.is_set(p_variant)) {
		return;
	}
	MutexLock lock(lazy_precompile_mutex);
	if (uint32_t(p_variant) >= lazy_precompile_registered.size()) {
		return;
	}
	if (!lazy_precompile_registered[p_variant]) {
		lazy_precompile_registered[p_variant] = 1;
		lazy_precompile_variants.push_back(p_variant);
		lazy_precompile_registered_mask.set(p_variant);
	}
	if (p_requested) {
		lazy_precompile_requested[p_variant] = 1;
		lazy_precompile_requested_mask.set(p_variant);
	}
}

Vector<int> ShaderRD::get_lazy_precompile_variants(bool p_only_requested) {
	Vector<int> variants;
	MutexLock lock(lazy_precompile_mutex);
	variants.reserve(lazy_precompile_variants.size());
	for (uint32_t i = 0; i < lazy_precompile_registered.size(); i++) {
		if (p_only_requested ? lazy_precompile_requested[i] : lazy_precompile_registered[i]) {
			variants.push_back(i);
		}
	}
	return variants;
}

void ShaderRD::_initialize_lazy_version(Version *p_version, bool p_start_async) {
	_initialize_version(p_version);
	p_version->variant_compiled.resize_initialized(variant_defines.size());
	p_version->variant_compiled.fill(false);
	p_version->variant_failed.resize_initialized(variant_defines.size());
	p_version->variant_failed.fill(false);
	for (int i = 0; i < group_enabled.size(); i++) {
		_allocate_placeholders(p_version, i);
	}
	p_version->valid = true;
	p_version->lazy_valid.set(true);
	if (p_start_async) {
		_lazy_precompile_start(p_version);
	}
}

void ShaderRD::_prepare_version(Version *p_version) {
	if (per_variant_lazy) {
		_initialize_lazy_version(p_version, true);
		return;
	}
	_initialize_version(p_version);
	for (int i = 0; i < group_enabled.size(); i++) {
		if (!group_enabled[i]) {
			_allocate_placeholders(p_version, i);
			continue;
		}
		_compile_version_start(p_version, i);
	}
}

void ShaderRD::_lazy_precompile_start(Version *p_version) {
#ifdef THREADS_ENABLED
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (pool == nullptr || pool->get_thread_count() <= 0) {
		return;
	}

	LocalVector<int> targets;
	{
		MutexLock lock(lazy_precompile_mutex);
		_retire_lazy_precompile_slots(false);
		targets = lazy_precompile_variants;
	}
	if (targets.is_empty()) {
		return;
	}

	LocalVector<int> pending_variants;
	pending_variants.reserve(targets.size());
	for (uint32_t i = 0; i < targets.size(); i++) {
		int variant = targets[i];
		if (variant < 0 || variant >= variant_defines.size() || !variants_enabled[variant]) {
			continue;
		}
		if (p_version->variant_compiled[variant]) {
			continue;
		}
		pending_variants.push_back(variant);
	}

	if (pending_variants.is_empty()) {
		return;
	}

	p_version->lazy_precompile_slot_count = pending_variants.size();
	p_version->lazy_precompile_slots = memnew_arr(Version::LazyPrecompileSlot, p_version->lazy_precompile_slot_count);
	for (uint32_t i = 0; i < p_version->lazy_precompile_slot_count; i++) {
		int variant = pending_variants[i];
		Version::LazyPrecompileSlot &slot = p_version->lazy_precompile_slots[i];
		slot.version = p_version;
		slot.variant = variant;
		slot.placeholder = p_version->variants[variant];
		p_version->lazy_precompile_started.clear(variant);
		p_version->lazy_precompile_pending.set(variant);
		PipelineBuildTracker::build_queued();
		slot.task_id = pool->add_template_task(
				this,
				&ShaderRD::_compile_lazy_precompile_slot,
				&slot,
				false,
				SNAME("ShaderLazyPrecompile"));
	}
#endif
}

void ShaderRD::_commit_lazy_precompile_slot(Version *p_version, Version::LazyPrecompileSlot &p_slot, bool p_discard) {
	if (p_slot.committed) {
		return;
	}
	p_slot.committed = true;

	if (p_slot.claimed.set_if_clear()) {
		p_slot.failed = p_discard || !_compile_variant_into_rid(p_version, p_slot.variant, p_slot.placeholder, p_slot.shader);
	} else {
		p_slot.compiled.wait();
	}
	p_version->lazy_precompile_pending.clear(p_slot.variant);
	lazy_variants_finished.fetch_add(1, std::memory_order_acq_rel);

	p_version->variant_compiled.write[p_slot.variant] = true;
	if (p_slot.failed || p_slot.shader.is_null()) {
		p_version->variant_failed.write[p_slot.variant] = true;
	} else {
		p_version->variants.write[p_slot.variant] = p_slot.shader;
	}
}

void ShaderRD::_lazy_precompile_end(Version *p_version, bool p_discard) {
	if (p_version->lazy_precompile_slots != nullptr) {
		uint32_t count = p_version->lazy_precompile_slot_count;
		for (uint32_t i = 0; i < count; i++) {
			_commit_lazy_precompile_slot(p_version, p_version->lazy_precompile_slots[i], p_discard);
		}

		MutexLock lock(lazy_precompile_mutex);
		lazy_precompile_retired.push_back({ p_version->lazy_precompile_slots, count });
		p_version->lazy_precompile_slots = nullptr;
		p_version->lazy_precompile_slot_count = 0;
		_retire_lazy_precompile_slots(false);
	}

	if (!p_version->extra_lazy_slots.is_empty()) {
		for (uint32_t i = 0; i < p_version->extra_lazy_slots.size(); i++) {
			_commit_lazy_precompile_slot(p_version, *p_version->extra_lazy_slots[i], p_discard);
		}

		MutexLock lock(lazy_precompile_mutex);
		lazy_precompile_retired.reserve(lazy_precompile_retired.size() + p_version->extra_lazy_slots.size());
		for (uint32_t i = 0; i < p_version->extra_lazy_slots.size(); i++) {
			lazy_precompile_retired.push_back({ p_version->extra_lazy_slots[i], 1u });
		}
		p_version->extra_lazy_slots.clear();
		_retire_lazy_precompile_slots(false);
	}
}

void ShaderRD::_retire_lazy_precompile_slots(bool p_wait) {
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	uint32_t i = 0;
	while (i < lazy_precompile_retired.size()) {
		RetiredLazyPrecompileSlots &retired = lazy_precompile_retired[i];
		bool done = true;
		for (uint32_t j = 0; j < retired.count; j++) {
			WorkerThreadPool::TaskID &task_id = retired.slots[j].task_id;
			if (task_id == WorkerThreadPool::INVALID_TASK_ID) {
				continue;
			}
			if (!p_wait && !pool->is_task_completed(task_id)) {
				done = false;
				continue;
			}
			pool->wait_for_task_completion(task_id);
			task_id = WorkerThreadPool::INVALID_TASK_ID;
		}
		if (done) {
			memdelete_arr(retired.slots);
			lazy_precompile_retired.remove_at_unordered(i);
		} else {
			i++;
		}
	}
}

void ShaderRD::_compile_lazy_precompile_slot(Version::LazyPrecompileSlot *p_slot) {
	PipelineBuildTracker::QueuedScope queued_scope;
	if (!p_slot->claimed.set_if_clear()) {
		return;
	}
	p_slot->failed = !_compile_variant_into_rid(p_slot->version, p_slot->variant, p_slot->placeholder, p_slot->shader);
	p_slot->version->lazy_precompile_pending.clear(p_slot->variant);
	lazy_variants_finished.fetch_add(1, std::memory_order_acq_rel);
	p_slot->compiled.post();
}

bool ShaderRD::version_is_variant_precompiling(RID p_version, int p_variant) {
	if (!per_variant_lazy) {
		return false;
	}
	Version *version = version_owner.get_or_null(p_version);
	if (!version) {
		return false;
	}
	if (version->dirty) {
		register_lazy_precompile_variant(p_variant);
		MutexLock lock(*version->mutex);
		if (version->dirty) {
			_initialize_lazy_version(version, false);
		}
	}
	return version->lazy_precompile_pending.is_set(p_variant);
}

void ShaderRD::_start_awaited_variant(Version *p_version, int p_variant) {
	if (!WorkerThreadPool::has_awaited_threads() || p_version->lazy_precompile_started.is_set(p_variant) || !p_version->mutex->try_lock()) {
		return;
	}
	WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
	for (uint32_t i = 0; i < p_version->lazy_precompile_slot_count; i++) {
		if (p_version->lazy_precompile_slots[i].variant == p_variant) {
			task_id = p_version->lazy_precompile_slots[i].task_id;
		}
	}
	for (const Version::LazyPrecompileSlot *slot : p_version->extra_lazy_slots) {
		if (slot->variant == p_variant) {
			task_id = slot->task_id;
		}
	}
	if (task_id == WorkerThreadPool::INVALID_TASK_ID || WorkerThreadPool::get_singleton()->start_awaited_task(task_id)) {
		p_version->lazy_precompile_started.set(p_variant);
	}
	p_version->mutex->unlock();
}

bool ShaderRD::version_poll_or_start_variant(RID p_version, int p_variant) {
	if (!per_variant_lazy) {
		return true;
	}
	if (p_variant < 0 || p_variant >= variant_defines.size() || !variants_enabled[p_variant]) {
		return true;
	}
	register_lazy_precompile_variant(p_variant);
	Version *version = version_owner.get_or_null(p_version);
	if (!version) {
		return true;
	}
	if (version->lazy_precompile_pending.is_set(p_variant)) {
		_start_awaited_variant(version, p_variant);
		return false;
	}
	if (!version->mutex->try_lock()) {
		lazy_variants_finished.fetch_add(1, std::memory_order_acq_rel);
		return false;
	}
	struct UnlockGuard {
		Mutex *mutex;
		~UnlockGuard() { mutex->unlock(); }
	} unlock_guard{ version->mutex };
	if (version->dirty) {
		_initialize_lazy_version(version, true);
	}
	if (!version->valid || version->variant_compiled.size() <= p_variant) {
		return true;
	}
	if (version->variant_compiled[p_variant]) {
		return true;
	}
	if (version->lazy_precompile_slots != nullptr) {
		for (uint32_t i = 0; i < version->lazy_precompile_slot_count; i++) {
			if (version->lazy_precompile_slots[i].variant == p_variant) {
				if (version->lazy_precompile_pending.is_set(p_variant)) {
					return false;
				}
				_commit_lazy_precompile_slot(version, version->lazy_precompile_slots[i]);
				return true;
			}
		}
	}
	for (uint32_t i = 0; i < version->extra_lazy_slots.size(); i++) {
		if (version->extra_lazy_slots[i]->variant == p_variant) {
			if (version->lazy_precompile_pending.is_set(p_variant)) {
				return false;
			}
			_commit_lazy_precompile_slot(version, *version->extra_lazy_slots[i]);
			return true;
		}
	}
#ifdef THREADS_ENABLED
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (pool != nullptr && pool->get_thread_count() > 0) {
		Version::LazyPrecompileSlot *slot = memnew_arr(Version::LazyPrecompileSlot, 1);
		slot->version = version;
		slot->variant = p_variant;
		slot->placeholder = version->variants[p_variant];
		version->lazy_precompile_started.clear(p_variant);
		version->lazy_precompile_pending.set(p_variant);
		PipelineBuildTracker::build_queued();
		slot->task_id = pool->add_template_task(
				this,
				&ShaderRD::_compile_lazy_precompile_slot,
				slot,
				false,
				SNAME("ShaderLazyPrecompile"));
		pool->move_task_to_front(slot->task_id);
		version->extra_lazy_slots.push_back(slot);
		return false;
	}
#endif
	return true;
}

RID ShaderRD::_version_get_lazy_shader(Version *p_version, int p_variant) {
	register_lazy_precompile_variant(p_variant);
	if (p_version->dirty || !p_version->valid || p_version->variant_compiled.size() <= p_variant) {
		_initialize_lazy_version(p_version, false);
	}
	if (p_version->lazy_precompile_slots != nullptr) {
		for (uint32_t i = 0; i < p_version->lazy_precompile_slot_count; i++) {
			if (p_version->lazy_precompile_slots[i].variant == p_variant) {
				_commit_lazy_precompile_slot(p_version, p_version->lazy_precompile_slots[i]);
				break;
			}
		}
	}
	for (uint32_t i = 0; i < p_version->extra_lazy_slots.size(); i++) {
		if (p_version->extra_lazy_slots[i]->variant == p_variant) {
			_commit_lazy_precompile_slot(p_version, *p_version->extra_lazy_slots[i]);
			break;
		}
	}
	if (!p_version->variant_compiled[p_variant]) {
		_compile_single_variant(p_version, p_variant);
	}
	return (p_version->valid && !p_version->variant_failed[p_variant]) ? p_version->variants[p_variant] : RID();
}

String ShaderRD::_get_single_variant_cache_relative_path(Version *p_version, int p_group, int p_variant, const String &p_api_name) const {
	String sha1 = _version_get_sha1(p_version);
	return name.path_join(group_sha256[p_group]).path_join(sha1) + "_v" + itos(p_variant) + "." + p_api_name + ".cache";
}

bool ShaderRD::_try_load_single_variant_cache_file(RID p_placeholder, const String &p_path, RID &r_shader) {
	Ref<FileAccess> f = FileAccess::open(p_path, FileAccess::READ);
	if (f.is_null()) {
		return false;
	}

	uint64_t len = f->get_length();
	uint32_t variant_size = 0;
	if (!_read_cache_header(f, len, shader_file_header, cache_file_version, variant_size)) {
		return false;
	}
	if (variant_size == 0 || CACHE_HEADER_SIZE + uint64_t(variant_size) != len) {
		return false;
	}

	return _read_and_create_cached_variant(f, variant_size, p_placeholder, immutable_samplers, r_shader);
}

bool ShaderRD::_try_load_single_variant_cache(RID p_placeholder, const String &p_rel_path, RID &r_shader) {
	if (shader_cache_user_dir_valid && _try_load_single_variant_cache_file(p_placeholder, shader_cache_user_dir.path_join(p_rel_path), r_shader)) {
		return true;
	}
	if (shader_cache_res_dir_valid && _try_load_single_variant_cache_file(p_placeholder, shader_cache_res_dir.path_join(p_rel_path), r_shader)) {
		return true;
	}
	return false;
}

bool ShaderRD::_try_load_variant_from_group_cache_file(int p_group, int p_variant, RID p_placeholder, const String &p_path, RID &r_shader) {
	Ref<FileAccess> gf = FileAccess::open(p_path, FileAccess::READ);
	if (gf.is_null()) {
		return false;
	}

	uint64_t file_length = gf->get_length();
	uint32_t variant_count = 0;
	if (!_read_cache_header(gf, file_length, shader_file_header, cache_file_version, variant_count)) {
		return false;
	}

	const LocalVector<int> &group_variants = group_to_variant_map[p_group];
	if (variant_count != group_variants.size()) {
		return false;
	}

	for (uint32_t i = 0; i < variant_count; i++) {
		int variant_id = group_variants[i];
		uint64_t pos = gf->get_position();
		if (pos > file_length || file_length - pos < sizeof(uint32_t)) {
			return false;
		}
		uint32_t variant_size = gf->get_32();
		pos = gf->get_position();
		if (pos > file_length || uint64_t(variant_size) > file_length - pos) {
			return false;
		}
		if (variant_id != p_variant) {
			gf->seek(pos + uint64_t(variant_size));
			continue;
		}
		if (variant_size == 0) {
			return false;
		}

		return _read_and_create_cached_variant(gf, variant_size, p_placeholder, immutable_samplers, r_shader);
	}

	return false;
}

bool ShaderRD::_try_load_variant_from_group_cache(Version *p_version, int p_group, int p_variant, RID p_placeholder, const String &p_api_name, RID &r_shader) {
	if (shader_cache_user_dir_valid && _try_load_variant_from_group_cache_file(p_group, p_variant, p_placeholder, _get_cache_file_path(p_version, p_group, p_api_name, true), r_shader)) {
		return true;
	}
	if (shader_cache_res_dir_valid && _try_load_variant_from_group_cache_file(p_group, p_variant, p_placeholder, _get_cache_file_path(p_version, p_group, p_api_name, false), r_shader)) {
		return true;
	}
	return false;
}

void ShaderRD::_save_single_variant_cache(const String &p_rel_path, const Vector<uint8_t> &p_shader_data) const {
	if (!shader_cache_user_dir_valid || p_rel_path.is_empty() || p_shader_data.is_empty()) {
		return;
	}
	if (uint64_t(p_shader_data.size()) > UINT32_MAX) {
		return;
	}

	String final_path = shader_cache_user_dir.path_join(p_rel_path);
	Ref<DirAccess> da = DirAccess::create_for_path(final_path);
	if (da.is_null()) {
		return;
	}

	static SafeNumeric<uint64_t> tmp_counter;
	uint64_t pid = OS::get_singleton() ? uint64_t(OS::get_singleton()->get_process_id()) : 0;
	String tmp_path = final_path + "." + uitos(pid) + "." + uitos(tmp_counter.postincrement()) + ".tmp";

	bool write_ok = false;
	{
		Ref<FileAccess> f = FileAccess::open(tmp_path, FileAccess::WRITE);
		if (f.is_null()) {
			return;
		}
		write_ok = _write_single_variant_cache_payload(f, p_shader_data, shader_file_header, cache_file_version);
	}

	if (!write_ok || da->rename(tmp_path, final_path) != OK) {
		da->remove(tmp_path);
	}
}

bool ShaderRD::_compile_variant_into_rid(Version *p_version, int p_variant, RID p_placeholder, RID &r_shader) {
	if (!variants_enabled[p_variant]) {
		return false;
	}

	int group = variant_to_group[p_variant];

	RD *rd = RD::get_singleton();
#if ENABLE_SHADER_CACHE
	String rel_path;
	bool cache_available = (shader_cache_user_dir_valid || shader_cache_res_dir_valid) && group >= 0 && (uint32_t)group < group_sha256.size() && !group_sha256[group].is_empty();
	if (cache_available) {
		String api_safe_name = String(rd->get_device_api_name()).validate_filename().to_lower();
		rel_path = _get_single_variant_cache_relative_path(p_version, group, p_variant, api_safe_name);
		if (_try_load_single_variant_cache(p_placeholder, rel_path, r_shader)) {
			return true;
		}
		if (_try_load_variant_from_group_cache(p_version, group, p_variant, p_placeholder, api_safe_name, r_shader)) {
			return true;
		}
	}
#endif

	CompileData compile_data;
	compile_data.version = p_version;
	compile_data.group = group;

	const String variant_name = name + ":" + itos(p_variant);
	PipelineBuildTracker::BuildScope build_scope("Program", variant_name);
	Vector<String> variant_stage_sources = _build_variant_stage_sources(p_variant, compile_data);
	Vector<RD::ShaderStageSPIRVData> variant_stages = compile_stages(variant_stage_sources, dynamic_buffers);
	if (unlikely(variant_stages.is_empty())) {
		return false;
	}

	Vector<uint8_t> shader_data = rd->shader_compile_binary_from_spirv(variant_stages, variant_name);
	if (unlikely(shader_data.is_empty())) {
		return false;
	}

	RID shader = rd->shader_create_from_bytecode_with_samplers(shader_data, p_placeholder, immutable_samplers);
	if (unlikely(shader.is_null())) {
		return false;
	}

	r_shader = shader;

#if ENABLE_SHADER_CACHE
	_save_single_variant_cache(rel_path, shader_data);
#endif
	return true;
}

void ShaderRD::_compile_single_variant(Version *p_version, int p_variant) {
	p_version->variant_compiled.write[p_variant] = true;
	RID shader;
	if (!_compile_variant_into_rid(p_version, p_variant, p_version->variants[p_variant], shader)) {
		p_version->variant_failed.write[p_variant] = true;
	} else {
		p_version->variants.write[p_variant] = shader;
	}
	lazy_variants_finished.fetch_add(1, std::memory_order_acq_rel);
}
