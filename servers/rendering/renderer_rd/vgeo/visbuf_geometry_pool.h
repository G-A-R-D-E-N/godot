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

#include "core/os/mutex.h"
#include "core/object/worker_thread_pool.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "servers/rendering/rendering_server_types.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"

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

	struct AsyncBuildJob {
		VisbufGeometryPool *pool = nullptr;
		RID mesh_rid;
		uint32_t surface_index = 0;
		uint32_t token = 0;
		LocalVector<VisbufResidentVertexGpu> src_verts;
		LocalVector<uint32_t> src_indices;
		VisbufClusterDag::Result dag;
		WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
		bool built = false;
	};

	mutable Mutex pool_mutex;
	Mutex async_mutex;
	LocalVector<AsyncBuildJob *> in_flight_jobs;
	LocalVector<AsyncBuildJob *> completed_jobs;
	std::atomic<bool> has_completed = { false };
	std::atomic<bool> shutting_down = { false };
	std::atomic<uint32_t> next_job_token = { 1u };
	static Mutex singleton_mutex;
	static VisbufGeometryPool *singleton;

	void _ensure_gpu_buffer(RID &r_buf, uint32_t &r_cap, uint32_t p_needed, uint32_t p_elem_size, uint32_t &r_uploaded);
	bool _commit_dag_locked(const LocalVector<VisbufResidentVertexGpu> &p_src_verts, const VisbufClusterDag::Result &p_dag, uint32_t &r_meshlet_offset, uint32_t &r_meshlet_count);
	static void _async_build_worker(void *p_userdata);

public:
	static VisbufGeometryPool *get_singleton();
	static VisbufGeometryPool *get_singleton_if_exists() { return singleton; }
	static void shutdown_singleton();

	~VisbufGeometryPool();

	bool register_surface(const RenderingServerTypes::SurfaceData &p_surface, uint32_t &r_meshlet_offset, uint32_t &r_meshlet_count);
	bool enqueue_surface_async(const RenderingServerTypes::SurfaceData &p_surface, RID p_mesh_rid, uint32_t p_surface_index, uint32_t &r_pending_token);
	void drain_completed_builds(uint32_t p_max_commits = 64u);
	void unregister_surface(uint32_t p_meshlet_offset, uint32_t p_meshlet_count);
	void flush_uploads();
	void cleanup();

	RID get_vertex_buffer() const { return vertex_buffer; }
	RID get_triangle_buffer() const { return triangle_buffer; }
	RID get_meshlet_buffer() const { return meshlet_buffer; }
	uint32_t get_meshlet_count() const { return meshlets.size(); }
	const LocalVector<VisbufMeshletDescGpu> &get_meshlets() const { return meshlets; }
};

} // namespace RendererRD
