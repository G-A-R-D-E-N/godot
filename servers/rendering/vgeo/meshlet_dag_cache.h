/**************************************************************************/
/*  meshlet_dag_cache.h                                                   */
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

#include "core/object/ref_counted.h"
#include "core/object/worker_thread_pool.h"
#include "core/os/mutex.h"
#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "core/templates/safe_refcount.h"
#include "core/variant/dictionary.h"
#include "core/variant/variant.h"
#include "servers/rendering/vgeo/meshlet_dag_builder.h"

#include <atomic>
#include <cstdint>

class MeshletDagCache : public RefCounted {
	GDCLASS(MeshletDagCache, RefCounted);

private:
	struct AsyncJob {
		int64_t job_id = -1;
		WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
		uint64_t content_hash = 0;
		VGeo::MeshletDagConfig config;
		String cache_dir;
		LocalVector<float> positions;
		LocalVector<uint32_t> indices;
		PackedByteArray result_blob;
		SafeFlag completed;
		// Bit 0: worker finished touching job. Bit 1: cache abandoned job on ERR_BUSY.
		std::atomic<uint8_t> lifetime_flags = { 0u };
	};

	mutable Mutex cache_mutex;
	String cache_dir;
	uint32_t max_memory_entries = 256u;
	HashMap<uint64_t, PackedByteArray> memory_cache;
	LocalVector<uint64_t> lru_order;

	mutable Mutex job_mutex;
	int64_t next_job_id = 1;
	HashMap<int64_t, AsyncJob *> jobs;

	static void _pack_mesh_buffers(const PackedVector3Array &p_positions, const PackedInt32Array &p_indices, LocalVector<float> &r_positions, LocalVector<uint32_t> &r_indices);
	static String _blob_path_for_hash(const String &p_dir, uint64_t p_hash);
	static bool _load_blob_from_disk(const String &p_dir, uint64_t p_hash, PackedByteArray &r_blob);
	static void _save_blob_to_disk(const String &p_dir, uint64_t p_hash, const PackedByteArray &p_blob);
	static void _run_async_job(void *p_userdata);
	static void _reclaim_abandoned_tasks();

	bool _lookup_memory(uint64_t p_hash, PackedByteArray &r_blob);
	void _store_memory(uint64_t p_hash, const PackedByteArray &p_blob);

protected:
	static void _bind_methods();

public:
	MeshletDagCache() = default;
	~MeshletDagCache() override;

	static bool is_enabled();

	void set_cache_directory(const String &p_dir);
	String get_cache_directory() const;

	void set_max_memory_entries(int p_max_entries);
	int get_max_memory_entries() const;
	void clear_memory_cache();
	int get_memory_cache_count() const;

	uint64_t compute_content_hash(const PackedVector3Array &p_positions, const PackedInt32Array &p_indices, int p_max_vertices = 64, int p_max_triangles = 128) const;

	PackedByteArray build_sync(const PackedVector3Array &p_positions, const PackedInt32Array &p_indices, int p_max_vertices = 64, int p_max_triangles = 128);
	int64_t build_async(const PackedVector3Array &p_positions, const PackedInt32Array &p_indices, int p_max_vertices = 64, int p_max_triangles = 128);
	bool is_job_complete(int64_t p_job_id) const;
	PackedByteArray take_job_result(int64_t p_job_id);

	Dictionary get_blob_stats(const PackedByteArray &p_blob) const;
	PackedInt32Array evaluate_cut(const PackedByteArray &p_blob, float p_error_threshold) const;
};
