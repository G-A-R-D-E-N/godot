/**************************************************************************/
/*  meshlet_dag_cache.cpp                                                 */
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

#include "servers/rendering/vgeo/meshlet_dag_cache.h"

#include "core/io/dir_access.h"
#include "core/io/file_access.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/object/message_queue.h"
#include "core/os/thread.h"

#include <utility>

namespace {
Mutex s_abandoned_tasks_mutex;
LocalVector<WorkerThreadPool::TaskID> s_abandoned_tasks;
} // namespace

void MeshletDagCache::_reclaim_abandoned_tasks() {
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (pool == nullptr) {
		return;
	}

	LocalVector<WorkerThreadPool::TaskID> completed;
	{
		MutexLock lock(s_abandoned_tasks_mutex);
		uint32_t write_idx = 0;
		for (uint32_t i = 0; i < s_abandoned_tasks.size(); i++) {
			const WorkerThreadPool::TaskID id = s_abandoned_tasks[i];
			if (pool->is_task_completed(id)) {
				completed.push_back(id);
			} else {
				s_abandoned_tasks[write_idx++] = id;
			}
		}
		s_abandoned_tasks.resize(write_idx);
	}

	LocalVector<WorkerThreadPool::TaskID> retry;
	for (uint32_t i = 0; i < completed.size(); i++) {
		const WorkerThreadPool::TaskID id = completed[i];
		if (pool->wait_for_task_completion(id) == ERR_BUSY) {
			retry.push_back(id);
		}
	}

	if (!retry.is_empty()) {
		MutexLock lock(s_abandoned_tasks_mutex);
		for (uint32_t i = 0; i < retry.size(); i++) {
			s_abandoned_tasks.push_back(retry[i]);
		}
	}
}

MeshletDagCache::~MeshletDagCache() {
	LocalVector<AsyncJob *> pending;
	{
		MutexLock lock(job_mutex);
		for (KeyValue<int64_t, AsyncJob *> &E : jobs) {
			pending.push_back(E.value);
		}
		jobs.clear();
	}

	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	for (uint32_t i = 0; i < pending.size(); i++) {
		AsyncJob *job = pending[i];
		if (pool != nullptr && job->task_id != WorkerThreadPool::INVALID_TASK_ID) {
			const Error err = pool->wait_for_task_completion(job->task_id);
			if (err == ERR_BUSY) {
				{
					MutexLock lock(s_abandoned_tasks_mutex);
					s_abandoned_tasks.push_back(job->task_id);
				}
				if (MessageQueue::get_main_singleton() != nullptr) {
					MessageQueue::get_main_singleton()->push_callable(callable_mp_static(&MeshletDagCache::_reclaim_abandoned_tasks));
				}
				if ((job->lifetime_flags.fetch_or(2u, std::memory_order_acq_rel) & 1u) != 0u) {
					memdelete(job);
				}
				continue;
			}
		}
		memdelete(job);
	}
}

bool MeshletDagCache::is_enabled() {
	return VGeo::MeshletDagBuilder::is_enabled();
}

void MeshletDagCache::set_cache_directory(const String &p_dir) {
	MutexLock lock(cache_mutex);
	cache_dir = p_dir.strip_edges();
}

String MeshletDagCache::get_cache_directory() const {
	MutexLock lock(cache_mutex);
	return cache_dir;
}

void MeshletDagCache::set_max_memory_entries(int p_max_entries) {
	MutexLock lock(cache_mutex);
	max_memory_entries = p_max_entries > 0 ? uint32_t(p_max_entries) : 0u;
	while (lru_order.size() > max_memory_entries) {
		const uint64_t oldest = lru_order[0];
		lru_order.remove_at(0);
		memory_cache.erase(oldest);
	}
}

int MeshletDagCache::get_max_memory_entries() const {
	MutexLock lock(cache_mutex);
	return int(max_memory_entries);
}

void MeshletDagCache::clear_memory_cache() {
	MutexLock lock(cache_mutex);
	memory_cache.clear();
	lru_order.clear();
}

int MeshletDagCache::get_memory_cache_count() const {
	MutexLock lock(cache_mutex);
	return int(memory_cache.size());
}

void MeshletDagCache::_pack_mesh_buffers(const PackedVector3Array &p_positions, const PackedInt32Array &p_indices, LocalVector<float> &r_positions, LocalVector<uint32_t> &r_indices) {
	r_positions.clear();
	r_indices.clear();
	const int64_t v_count = p_positions.size();
	const int64_t i_count = p_indices.size();
	if (v_count <= 0 || i_count <= 0) {
		return;
	}
	r_positions.resize(uint32_t(v_count * 3));
	const Vector3 *vp = p_positions.ptr();
	for (int64_t v = 0; v < v_count; v++) {
		r_positions[uint32_t(v * 3 + 0)] = float(vp[v].x);
		r_positions[uint32_t(v * 3 + 1)] = float(vp[v].y);
		r_positions[uint32_t(v * 3 + 2)] = float(vp[v].z);
	}
	r_indices.resize(uint32_t(i_count));
	const int32_t *ip = p_indices.ptr();
	for (int64_t i = 0; i < i_count; i++) {
		r_indices[uint32_t(i)] = ip[i] >= 0 ? uint32_t(ip[i]) : UINT32_MAX;
	}
}

String MeshletDagCache::_blob_path_for_hash(const String &p_dir, uint64_t p_hash) {
	return p_dir.path_join(String::num_uint64(p_hash, 16, false).lpad(16, "0") + ".mdag");
}

bool MeshletDagCache::_load_blob_from_disk(const String &p_dir, uint64_t p_hash, PackedByteArray &r_blob) {
	r_blob.clear();
	if (p_dir.is_empty()) {
		return false;
	}
	const String path = _blob_path_for_hash(p_dir, p_hash);
	if (!FileAccess::exists(path)) {
		return false;
	}
	Error err = OK;
	PackedByteArray raw = FileAccess::get_file_as_bytes(path, &err);
	if (err != OK || raw.is_empty()) {
		return false;
	}
	VGeo::MeshletDagData probe;
	if (!VGeo::MeshletDagData::deserialize(raw, probe) || probe.content_hash != p_hash) {
		return false;
	}
	r_blob = raw;
	return true;
}

void MeshletDagCache::_save_blob_to_disk(const String &p_dir, uint64_t p_hash, const PackedByteArray &p_blob) {
	if (p_dir.is_empty() || p_blob.is_empty()) {
		return;
	}
	DirAccess::make_dir_recursive_absolute(p_dir);
	const String final_path = _blob_path_for_hash(p_dir, p_hash);
	const uint64_t tid = uint64_t(Thread::get_caller_id());
	const String tmp_path = vformat("%s.%d.tmp", final_path, tid);
	Error err = OK;
	Ref<FileAccess> f = FileAccess::open(tmp_path, FileAccess::WRITE, &err);
	if (err != OK || f.is_null()) {
		return;
	}
	f->store_buffer(p_blob.ptr(), uint64_t(p_blob.size()));
	f->close();
	if (DirAccess::rename_absolute(tmp_path, final_path) != OK) {
		Ref<FileAccess> direct = FileAccess::open(final_path, FileAccess::WRITE, &err);
		if (err == OK && direct.is_valid()) {
			direct->store_buffer(p_blob.ptr(), uint64_t(p_blob.size()));
			direct->close();
		}
		DirAccess::remove_absolute(tmp_path);
	}
}

bool MeshletDagCache::_lookup_memory(uint64_t p_hash, PackedByteArray &r_blob) {
	MutexLock lock(cache_mutex);
	const PackedByteArray *found = memory_cache.getptr(p_hash);
	if (found == nullptr) {
		return false;
	}
	const int64_t idx = lru_order.find(p_hash);
	if (idx >= 0) {
		lru_order.remove_at(uint32_t(idx));
		lru_order.push_back(p_hash);
	}
	r_blob = *found;
	return true;
}

void MeshletDagCache::_store_memory(uint64_t p_hash, const PackedByteArray &p_blob) {
	if (p_blob.is_empty()) {
		return;
	}
	MutexLock lock(cache_mutex);
	if (max_memory_entries == 0u) {
		return;
	}
	if (!memory_cache.has(p_hash)) {
		while (lru_order.size() >= max_memory_entries) {
			const uint64_t oldest = lru_order[0];
			lru_order.remove_at(0);
			memory_cache.erase(oldest);
		}
		lru_order.push_back(p_hash);
	}
	memory_cache[p_hash] = p_blob;
}

void MeshletDagCache::_run_async_job(void *p_userdata) {
	AsyncJob *job = static_cast<AsyncJob *>(p_userdata);
	PackedByteArray blob;
	if (_load_blob_from_disk(job->cache_dir, job->content_hash, blob)) {
		job->result_blob = blob;
	} else {
		VGeo::MeshletBuildInput input;
		input.positions = job->positions.ptr();
		input.vertex_count = job->positions.size() / 3u;
		input.position_stride = 3 * sizeof(float);
		input.indices = job->indices.ptr();
		input.index_count = job->indices.size();

		VGeo::MeshletDagData dag;
		if (VGeo::MeshletDagBuilder::build(input, job->config, dag) && dag.serialize(blob)) {
			_save_blob_to_disk(job->cache_dir, job->content_hash, blob);
			job->result_blob = blob;
		}
	}
	job->completed.set();
	if ((job->lifetime_flags.fetch_or(1u, std::memory_order_acq_rel) & 2u) != 0u) {
		memdelete(job);
		if (MessageQueue::get_main_singleton() != nullptr) {
			MessageQueue::get_main_singleton()->push_callable(callable_mp_static(&MeshletDagCache::_reclaim_abandoned_tasks));
		}
	}
}

uint64_t MeshletDagCache::compute_content_hash(const PackedVector3Array &p_positions, const PackedInt32Array &p_indices, int p_max_vertices, int p_max_triangles) const {
	LocalVector<float> pos;
	LocalVector<uint32_t> idx;
	_pack_mesh_buffers(p_positions, p_indices, pos, idx);

	VGeo::MeshletBuildInput input;
	input.positions = pos.ptr();
	input.vertex_count = pos.size() / 3u;
	input.position_stride = 3 * sizeof(float);
	input.indices = idx.ptr();
	input.index_count = idx.size();

	VGeo::MeshletDagConfig cfg;
	cfg.max_vertices = p_max_vertices > 0 ? uint32_t(p_max_vertices) : VGeo::MESHLET_DEFAULT_MAX_VERTICES;
	cfg.max_triangles = p_max_triangles > 0 ? uint32_t(p_max_triangles) : VGeo::MESHLET_DEFAULT_MAX_TRIANGLES;
	return VGeo::MeshletDagBuilder::compute_content_hash(input, cfg);
}

PackedByteArray MeshletDagCache::build_sync(const PackedVector3Array &p_positions, const PackedInt32Array &p_indices, int p_max_vertices, int p_max_triangles) {
	PackedByteArray blob;
	if (!is_enabled()) {
		return blob;
	}

	LocalVector<float> pos;
	LocalVector<uint32_t> idx;
	_pack_mesh_buffers(p_positions, p_indices, pos, idx);
	if (pos.size() < 9u || idx.size() < 3u || (idx.size() % 3u) != 0u) {
		return blob;
	}

	VGeo::MeshletBuildInput input;
	input.positions = pos.ptr();
	input.vertex_count = pos.size() / 3u;
	input.position_stride = 3 * sizeof(float);
	input.indices = idx.ptr();
	input.index_count = idx.size();

	VGeo::MeshletDagConfig cfg;
	cfg.max_vertices = p_max_vertices > 0 ? uint32_t(p_max_vertices) : VGeo::MESHLET_DEFAULT_MAX_VERTICES;
	cfg.max_triangles = p_max_triangles > 0 ? uint32_t(p_max_triangles) : VGeo::MESHLET_DEFAULT_MAX_TRIANGLES;

	const uint64_t hash = VGeo::MeshletDagBuilder::compute_content_hash(input, cfg);
	if (_lookup_memory(hash, blob)) {
		return blob;
	}

	const String dir = get_cache_directory();
	if (_load_blob_from_disk(dir, hash, blob)) {
		_store_memory(hash, blob);
		return blob;
	}

	VGeo::MeshletDagData dag;
	if (VGeo::MeshletDagBuilder::build(input, cfg, dag) && dag.serialize(blob)) {
		_save_blob_to_disk(dir, hash, blob);
		_store_memory(hash, blob);
	}
	return blob;
}

int64_t MeshletDagCache::build_async(const PackedVector3Array &p_positions, const PackedInt32Array &p_indices, int p_max_vertices, int p_max_triangles) {
	_reclaim_abandoned_tasks();
	if (!is_enabled()) {
		return -1;
	}

	LocalVector<float> pos;
	LocalVector<uint32_t> idx;
	_pack_mesh_buffers(p_positions, p_indices, pos, idx);
	if (pos.size() < 9u || idx.size() < 3u || (idx.size() % 3u) != 0u) {
		return -1;
	}

	VGeo::MeshletDagConfig cfg;
	cfg.max_vertices = p_max_vertices > 0 ? uint32_t(p_max_vertices) : VGeo::MESHLET_DEFAULT_MAX_VERTICES;
	cfg.max_triangles = p_max_triangles > 0 ? uint32_t(p_max_triangles) : VGeo::MESHLET_DEFAULT_MAX_TRIANGLES;

	VGeo::MeshletBuildInput input;
	input.positions = pos.ptr();
	input.vertex_count = pos.size() / 3u;
	input.position_stride = 3 * sizeof(float);
	input.indices = idx.ptr();
	input.index_count = idx.size();
	const uint64_t hash = VGeo::MeshletDagBuilder::compute_content_hash(input, cfg);

	AsyncJob *job = memnew(AsyncJob);
	job->content_hash = hash;
	job->config = cfg;
	job->cache_dir = get_cache_directory();

	PackedByteArray cached;
	if (_lookup_memory(hash, cached)) {
		job->result_blob = cached;
		job->completed.set();
	} else {
		job->positions = std::move(pos);
		job->indices = std::move(idx);
	}

	int64_t id = -1;
	{
		MutexLock lock(job_mutex);
		id = next_job_id++;
		job->job_id = id;
		jobs[id] = job;
	}

	if (!job->completed.is_set()) {
		WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
		if (pool != nullptr) {
			job->task_id = pool->add_native_task(&_run_async_job, job, false, "MeshletDagBuild");
		} else {
			_run_async_job(job);
		}
	}
	return id;
}

bool MeshletDagCache::is_job_complete(int64_t p_job_id) const {
	MutexLock lock(job_mutex);
	AsyncJob *const *found = jobs.getptr(p_job_id);
	if (found == nullptr) {
		return false;
	}
	return (*found)->completed.is_set();
}

PackedByteArray MeshletDagCache::take_job_result(int64_t p_job_id) {
	_reclaim_abandoned_tasks();
	AsyncJob *job = nullptr;
	{
		MutexLock lock(job_mutex);
		AsyncJob **found = jobs.getptr(p_job_id);
		if (found == nullptr) {
			return PackedByteArray();
		}
		job = *found;
		jobs.erase(p_job_id);
	}

	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (pool != nullptr && job->task_id != WorkerThreadPool::INVALID_TASK_ID) {
		const Error err = pool->wait_for_task_completion(job->task_id);
		if (err != OK) {
			MutexLock lock(job_mutex);
			jobs[p_job_id] = job;
			return PackedByteArray();
		}
		job->task_id = WorkerThreadPool::INVALID_TASK_ID;
	}

	PackedByteArray result = job->result_blob;
	const uint64_t hash = job->content_hash;
	memdelete(job);

	if (!result.is_empty()) {
		_store_memory(hash, result);
	}
	return result;
}

Dictionary MeshletDagCache::get_blob_stats(const PackedByteArray &p_blob) const {
	Dictionary out;
	VGeo::MeshletDagData dag;
	if (!VGeo::MeshletDagData::deserialize(p_blob, dag)) {
		out["valid"] = false;
		return out;
	}
	out["valid"] = true;
	out["content_hash"] = dag.content_hash;
	out["vertex_count"] = int64_t(dag.vertex_count);
	out["index_count"] = int64_t(dag.index_count);
	out["node_count"] = int64_t(dag.nodes.size());
	out["group_count"] = int64_t(dag.group_count);
	out["max_lod"] = int64_t(dag.max_lod);
	out["root_node_index"] = int64_t(dag.root_node_index);
	out["meshlet_vertex_count"] = int64_t(dag.meshlet_vertices.size());
	out["meshlet_triangle_count"] = int64_t(dag.meshlet_triangles.size() / 3u);
	return out;
}

PackedInt32Array MeshletDagCache::evaluate_cut(const PackedByteArray &p_blob, float p_error_threshold) const {
	PackedInt32Array out;
	VGeo::MeshletDagData dag;
	if (!VGeo::MeshletDagData::deserialize(p_blob, dag)) {
		return out;
	}
	LocalVector<uint32_t> cut;
	dag.evaluate_cut_uniform(p_error_threshold, cut);
	out.resize(int64_t(cut.size()));
	int32_t *dst = out.ptrw();
	for (uint32_t i = 0; i < cut.size(); i++) {
		dst[i] = int32_t(cut[i]);
	}
	return out;
}

void MeshletDagCache::_bind_methods() {
	ClassDB::bind_static_method("MeshletDagCache", D_METHOD("is_enabled"), &MeshletDagCache::is_enabled);
	ClassDB::bind_method(D_METHOD("set_cache_directory", "dir"), &MeshletDagCache::set_cache_directory);
	ClassDB::bind_method(D_METHOD("get_cache_directory"), &MeshletDagCache::get_cache_directory);
	ClassDB::bind_method(D_METHOD("set_max_memory_entries", "max_entries"), &MeshletDagCache::set_max_memory_entries);
	ClassDB::bind_method(D_METHOD("get_max_memory_entries"), &MeshletDagCache::get_max_memory_entries);
	ClassDB::bind_method(D_METHOD("clear_memory_cache"), &MeshletDagCache::clear_memory_cache);
	ClassDB::bind_method(D_METHOD("get_memory_cache_count"), &MeshletDagCache::get_memory_cache_count);
	ClassDB::bind_method(D_METHOD("compute_content_hash", "positions", "indices", "max_vertices", "max_triangles"), &MeshletDagCache::compute_content_hash, DEFVAL(64), DEFVAL(128));
	ClassDB::bind_method(D_METHOD("build_sync", "positions", "indices", "max_vertices", "max_triangles"), &MeshletDagCache::build_sync, DEFVAL(64), DEFVAL(128));
	ClassDB::bind_method(D_METHOD("build_async", "positions", "indices", "max_vertices", "max_triangles"), &MeshletDagCache::build_async, DEFVAL(64), DEFVAL(128));
	ClassDB::bind_method(D_METHOD("is_job_complete", "job_id"), &MeshletDagCache::is_job_complete);
	ClassDB::bind_method(D_METHOD("take_job_result", "job_id"), &MeshletDagCache::take_job_result);
	ClassDB::bind_method(D_METHOD("get_blob_stats", "blob"), &MeshletDagCache::get_blob_stats);
	ClassDB::bind_method(D_METHOD("evaluate_cut", "blob", "error_threshold"), &MeshletDagCache::evaluate_cut);
}
