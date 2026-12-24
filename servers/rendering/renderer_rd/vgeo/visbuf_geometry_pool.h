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
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_compact_geometry.h"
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

struct VisbufPackedVertexGpu {
	uint32_t position_low;
	uint32_t position_high;
	uint32_t normal_tangent;
	uint32_t uv;
	uint32_t color_rgba8;
};

struct VisbufMeshletDescGpu {
	float bound_sphere[4];
	float surface_sphere[4];
	float lod_bounds[4];
	float parent_lod_bounds[4];
	float position_grid[4];
	float uv_range[4];
	uint32_t vertex_offset;
	uint32_t triangle_offset;
	uint32_t vertex_count;
	uint32_t triangle_count;
	float lod_error;
	float parent_error;
	uint32_t material_id;
	uint32_t page_id;
};

static_assert(sizeof(VisbufResidentVertexGpu) == 32, "VisbufResidentVertexGpu must stay 32 bytes, saved cluster trees hold it.");
static_assert(sizeof(VisbufPackedVertexGpu) == 20, "VisbufPackedVertexGpu must be 20 bytes for std430.");
static_assert(sizeof(VisbufMeshletDescGpu) == 128, "VisbufMeshletDescGpu must be 128 bytes for std430.");

class VisbufTreePack;
struct VisbufStepsPackEntry;

class VisbufRangeList {
	struct Range {
		uint32_t from;
		uint32_t count;
	};
	LocalVector<Range> holes;
	uint32_t end = 0;
	uint32_t used = 0;

public:
	uint32_t take(uint32_t p_count, uint32_t p_limit);
	void give_back(uint32_t p_from, uint32_t p_count);
	uint32_t get_end() const { return end; }
	uint32_t get_used() const { return used; }
	uint32_t get_hole_count() const { return holes.size(); }
};

class VisbufGeometryPool {
	static constexpr uint32_t MAX_MESHLET_VERTS = 64u;
	static constexpr uint32_t MAX_MESHLET_TRIS = 124u;
	static constexpr uint32_t MAX_POOL_MESHLETS = 2097152u;
	static constexpr uint64_t MOST_GROWTH_BYTES = 134217728u;

	struct ContentKey {
		uint64_t part[2] = {};

		bool operator==(const ContentKey &p_other) const { return part[0] == p_other.part[0] && part[1] == p_other.part[1]; }
		uint32_t hash() const { return hash_one_uint64(part[0]); }
	};

	struct PackedSurface {
		LocalVector<VisbufPackedVertexGpu> vertices;
		LocalVector<uint8_t> triangle_bytes;
		LocalVector<VisbufMeshletDescGpu> meshlets;
		ContentKey key;
		VisbufCompactGeometry::Packed compact;

		uint32_t get_vertex_count() const { return vertices.size() + compact.vertex_words.size(); }
		uint32_t get_triangle_byte_count() const { return triangle_bytes.size() + compact.triangle_words.size() * uint32_t(sizeof(uint32_t)); }
		uint32_t get_meshlet_count() const { return meshlets.size() + compact.meshlets.size(); }
		uint64_t get_bytes() const {
			return uint64_t(vertices.size()) * sizeof(VisbufPackedVertexGpu) + uint64_t(compact.vertex_words.size()) * sizeof(uint32_t) + get_triangle_byte_count() +
					uint64_t(meshlets.size()) * sizeof(VisbufMeshletDescGpu) + uint64_t(compact.meshlets.size()) * sizeof(VisbufCompactMeshletGpu);
		}
	};

	struct SurfaceRange {
		uint32_t vertex_offset = 0;
		uint32_t vertex_count = 0;
		uint32_t triangle_offset = 0;
		uint32_t triangle_bytes = 0;
		uint32_t meshlet_offset = 0;
		uint32_t meshlet_count = 0;
		uint32_t users = 1;
		ContentKey key;
		float sphere[4] = {};
	};

	struct PendingUpload {
		SurfaceRange range;
		PackedSurface data;
	};

	VisbufRangeList vertex_ranges;
	VisbufRangeList triangle_ranges;
	VisbufRangeList meshlet_ranges;
	HashMap<uint32_t, SurfaceRange> surface_ranges;
	HashMap<ContentKey, uint32_t> ranges_by_content;
	uint32_t shared_surfaces = 0;
	LocalVector<PendingUpload> pending_uploads;
	uint64_t last_drain_usec = 0;
	uint32_t dropped_surfaces = 0;

	uint32_t vertex_size = sizeof(VisbufPackedVertexGpu);
	uint32_t meshlet_size = sizeof(VisbufMeshletDescGpu);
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
	LocalVector<AsyncBuildJob *> nameless_jobs;
	LocalVector<AsyncBuildJob *> waiting_jobs;
	HashSet<uint32_t> waiting_tokens;
	uint64_t waiting_bytes = 0;
	uint32_t waiting_at = 0;
	std::atomic<bool> has_nameless = { false };
	VisbufTreePack *tree_pack = nullptr;
	std::atomic<bool> uploads_dirty = { false };
	std::atomic<bool> has_completed = { false };
	std::atomic<bool> shutting_down = { false };
	std::atomic<uint32_t> next_job_token = { 1u };
	std::atomic<uint32_t> dag_total_surfaces = { 0u };
	std::atomic<uint32_t> dag_stuck_surfaces = { 0u };
	std::atomic<uint64_t> dag_total_tris = { 0u };
	std::atomic<uint64_t> dag_root_tris = { 0u };
	std::atomic<uint64_t> dag_build_usec = { 0u };
	std::atomic<uint64_t> dag_full_detail_clusters = { 0u };
	std::atomic<uint32_t> saved_trees = { 0u };
	std::atomic<uint32_t> unfit_trees = { 0u };
	static Mutex singleton_mutex;
	static VisbufGeometryPool *singleton;

	static uint64_t _get_limit_bytes();
	bool _commit_job_locked(AsyncBuildJob &p_job, uint32_t &r_meshlet_offset, uint32_t &r_meshlet_count);
	static void _pack_vertices(const LocalVector<VisbufResidentVertexGpu> &p_vertices, const LocalVector<uint32_t> &p_numbers, const AABB &p_mesh_aabb, PackedSurface &r_out);
	static void _pack_surface(AsyncBuildJob &p_job);
	static ContentKey _get_content_key(const PackedSurface &p_data);
	static void _async_build_worker(void *p_userdata);
	bool _take_saved_tree(AsyncBuildJob &p_job);
	bool _take_saved_steps(AsyncBuildJob &p_job);
	static ContentKey _get_step_key(const VisbufStepsPackEntry &p_saved, uint32_t p_surface, uint32_t p_step);
	void _start_job_locked(AsyncBuildJob *p_job);

public:
	struct CommitTarget {
		void *userdata = nullptr;
		bool (*is_token_valid)(void *p_userdata, RID p_mesh, uint32_t p_token) = nullptr;
		bool (*commit)(void *p_userdata, RID p_mesh, uint32_t p_token, uint32_t p_offset, uint32_t p_count) = nullptr;
	};

private:
	void _finish_job(AsyncBuildJob *p_job, const CommitTarget &p_target);
	uint64_t _retry_waiting_jobs(const CommitTarget &p_target, uint64_t p_byte_budget);

public:

	static uint32_t pack_normal_tangent(const VisbufResidentVertexGpu &p_vertex);
	static bool ensure_gpu_buffer(RID &r_buf, uint32_t &r_cap, uint32_t p_needed, uint32_t p_elem_size, uint32_t p_start_cap);
	static VisbufGeometryPool *get_singleton();
	static VisbufGeometryPool *get_singleton_if_exists() { return singleton; }
	static void shutdown_singleton();

	VisbufGeometryPool();
	~VisbufGeometryPool();

	bool enqueue_surface_async(const RenderingServerTypes::SurfaceData &p_surface, RID p_mesh_rid, uint32_t p_surface_index, const String &p_mesh_path, const AABB &p_mesh_aabb, uint32_t &r_pending_token);
	void name_mesh(RID p_mesh_rid, const String &p_mesh_path);
	void drain_completed_builds(const CommitTarget &p_target);
	void unregister_surface(uint32_t p_meshlet_offset, uint32_t p_meshlet_count);
	bool get_surface_sphere(uint32_t p_meshlet_offset, float r_sphere[4]) const;
	bool flush_uploads();
	void cleanup();
	String describe_open_jobs();

	RID get_vertex_buffer() const { return vertex_buffer; }
	RID get_triangle_buffer() const { return triangle_buffer; }
	RID get_meshlet_buffer() const { return meshlet_buffer; }
	uint32_t get_meshlet_count() const { return meshlet_ranges.get_used(); }
	uint32_t get_surface_count() const { return surface_ranges.size(); }
	uint32_t get_shared_surface_count() const { return shared_surfaces; }
	uint32_t get_refused_surface_count() const { return waiting_jobs.size() + dropped_surfaces; }
	bool waits_for_room(uint32_t p_token) const { return waiting_tokens.has(p_token); }
	uint32_t get_hole_count() const { return vertex_ranges.get_hole_count(); }
	uint64_t get_dag_build_usec() const { return dag_build_usec.load(std::memory_order_relaxed); }
	uint64_t get_dag_full_detail_clusters() const { return dag_full_detail_clusters.load(std::memory_order_relaxed); }
	uint32_t get_saved_tree_count() const { return saved_trees.load(std::memory_order_relaxed); }
	uint32_t get_unfit_tree_count() const { return unfit_trees.load(std::memory_order_relaxed); }
	uint64_t get_gpu_bytes() const {
		return uint64_t(gpu_vertex_capacity) * vertex_size + gpu_tri_byte_capacity + uint64_t(gpu_meshlet_capacity) * meshlet_size;
	}
	uint64_t get_used_bytes() const {
		return uint64_t(vertex_ranges.get_used()) * vertex_size + triangle_ranges.get_used() + uint64_t(meshlet_ranges.get_used()) * meshlet_size;
	}
	void get_dag_stats(uint32_t &r_total_surf, uint32_t &r_stuck_surf, uint64_t &r_total_tris, uint64_t &r_root_tris) const {
		r_total_surf = dag_total_surfaces.load(std::memory_order_relaxed);
		r_stuck_surf = dag_stuck_surfaces.load(std::memory_order_relaxed);
		r_total_tris = dag_total_tris.load(std::memory_order_relaxed);
		r_root_tris = dag_root_tris.load(std::memory_order_relaxed);
	}
};

} // namespace RendererRD
