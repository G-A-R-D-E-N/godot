/**************************************************************************/
/*  visbuf_geometry_pool.h                                                */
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

#include "core/object/worker_thread_pool.h"
#include "core/os/mutex.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "servers/rendering/rendering_server_types.h"

#include <atomic>
#include <cstdint>

namespace RendererRD {

struct VisbufResidentVertexGpu {
	float px;
	float py;
	float pz;
	uint32_t normal_oct;
	float u;
	float v;
	uint32_t tangent_oct_sign;
	uint32_t color_rgba8;
};

struct VisbufMeshletDescGpu {
	float bound_sphere[4];
	float normal_cone[4];
	float lod_bounds[4];
	float parent_lod_bounds[4];
	uint32_t vertex_offset;
	uint32_t triangle_offset;
	uint32_t vertex_count;
	uint32_t triangle_count;
	float lod_error;
	float parent_error;
	uint32_t material_id;
	uint32_t page_id;
};

static_assert(sizeof(VisbufResidentVertexGpu) == 32, "VisbufResidentVertexGpu must be 32 bytes for std430.");
static_assert(sizeof(VisbufMeshletDescGpu) == 96, "VisbufMeshletDescGpu must be 96 bytes for std430.");

class VisbufGeometryPool {
	static constexpr uint32_t MAX_MESHLET_VERTS = 64u;
	static constexpr uint32_t MAX_MESHLET_TRIS = 124u;
	static constexpr uint32_t MAX_POOL_MESHLETS = 2097152u;

	LocalVector<VisbufResidentVertexGpu> vertices;
	LocalVector<uint8_t> triangle_bytes;
	LocalVector<VisbufMeshletDescGpu> meshlets;
	uint32_t active_meshlets = 0;

	uint32_t uploaded_vertices = 0;
	uint32_t uploaded_tri_bytes = 0;
	uint32_t uploaded_meshlets = 0;
	std::atomic<bool> uploads_dirty = { false };

	uint32_t gpu_vertex_capacity = 0;
	uint32_t gpu_tri_byte_capacity = 0;
	uint32_t gpu_meshlet_capacity = 0;

	RID vertex_buffer;
	RID triangle_buffer;
	RID meshlet_buffer;

	struct AsyncBuildJob;

	mutable Mutex pool_mutex;
	Mutex async_mutex;
	LocalVector<AsyncBuildJob *> in_flight_jobs;
	LocalVector<AsyncBuildJob *> completed_jobs;
	std::atomic<bool> has_completed = { false };
	std::atomic<bool> shutting_down = { false };
	std::atomic<uint32_t> next_job_token = { 1u };
	std::atomic<uint32_t> dag_total_surfaces = { 0u };
	std::atomic<uint32_t> dag_overflow_surfaces = { 0u };
	std::atomic<uint64_t> dag_total_tris = { 0u };
	std::atomic<uint64_t> dag_overflow_tris = { 0u };
	std::atomic<uint64_t> dag_build_usec = { 0u };
	std::atomic<uint64_t> dag_full_detail_clusters = { 0u };
	static Mutex singleton_mutex;
	static VisbufGeometryPool *singleton;

	void _ensure_gpu_buffer(RID &r_buf, uint32_t &r_cap, uint32_t p_needed, uint32_t p_elem_size, uint32_t &r_uploaded);
	bool _commit_job_locked(const AsyncBuildJob &p_job, uint32_t &r_meshlet_offset, uint32_t &r_meshlet_count);
	static void _async_build_worker(void *p_userdata);

public:
	struct CommitTarget {
		void *userdata = nullptr;
		bool (*is_token_valid)(void *p_userdata, RID p_mesh, uint32_t p_token) = nullptr;
		bool (*commit)(void *p_userdata, RID p_mesh, uint32_t p_token, uint32_t p_offset, uint32_t p_count) = nullptr;
	};

	static VisbufGeometryPool *get_singleton();
	static VisbufGeometryPool *get_singleton_if_exists() { return singleton; }
	static void shutdown_singleton();

	~VisbufGeometryPool();

	bool enqueue_surface_async(const RenderingServerTypes::SurfaceData &p_surface, RID p_mesh_rid, uint32_t &r_pending_token);
	void drain_completed_builds(const CommitTarget &p_target, uint32_t p_max_commits = 16u);
	void unregister_surface(uint32_t p_meshlet_offset, uint32_t p_meshlet_count);
	void flush_uploads();
	void cleanup();

	RID get_vertex_buffer() const { return vertex_buffer; }
	RID get_triangle_buffer() const { return triangle_buffer; }
	RID get_meshlet_buffer() const { return meshlet_buffer; }
	uint32_t get_meshlet_count() const { return meshlets.size(); }
	uint64_t get_dag_build_usec() const { return dag_build_usec.load(std::memory_order_relaxed); }
	uint64_t get_dag_full_detail_clusters() const { return dag_full_detail_clusters.load(std::memory_order_relaxed); }
	uint64_t get_gpu_bytes() const {
		return uint64_t(gpu_vertex_capacity) * sizeof(VisbufResidentVertexGpu) + gpu_tri_byte_capacity + uint64_t(gpu_meshlet_capacity) * sizeof(VisbufMeshletDescGpu);
	}
	const LocalVector<VisbufMeshletDescGpu> &get_meshlets() const { return meshlets; }
	void get_dag_overflow_stats(uint32_t &r_total_surf, uint32_t &r_over_surf, uint64_t &r_total_tris, uint64_t &r_over_tris) const {
		r_total_surf = dag_total_surfaces.load(std::memory_order_relaxed);
		r_over_surf = dag_overflow_surfaces.load(std::memory_order_relaxed);
		r_total_tris = dag_total_tris.load(std::memory_order_relaxed);
		r_over_tris = dag_overflow_tris.load(std::memory_order_relaxed);
	}
};

} // namespace RendererRD
