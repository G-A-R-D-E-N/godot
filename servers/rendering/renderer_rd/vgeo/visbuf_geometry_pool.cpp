/**************************************************************************/
/*  visbuf_geometry_pool.cpp                                              */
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

#include "visbuf_geometry_pool.h"

#include "core/math/math_funcs.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server.h"

#include <cfloat>
#include <cstring>

using namespace RendererRD;

struct VisbufGeometryPool::AsyncBuildJob {
	VisbufGeometryPool *pool = nullptr;
	RID mesh_rid;
	uint32_t token = 0;
	LocalVector<VisbufResidentVertexGpu> src_verts;
	LocalVector<uint32_t> src_indices;
	VisbufClusterDag::Result dag;
	WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
	bool built = false;
};

Mutex VisbufGeometryPool::singleton_mutex;
VisbufGeometryPool *VisbufGeometryPool::singleton = nullptr;

VisbufGeometryPool *VisbufGeometryPool::get_singleton() {
	MutexLock lock(singleton_mutex);
	if (!singleton) {
		singleton = memnew(VisbufGeometryPool);
		singleton->vertices.reserve(8388608u);
		singleton->triangle_bytes.reserve(67108864u);
		singleton->meshlets.reserve(262144u);
	}
	return singleton;
}

void VisbufGeometryPool::shutdown_singleton() {
	MutexLock lock(singleton_mutex);
	if (singleton) {
		memdelete(singleton);
		singleton = nullptr;
	}
}

VisbufGeometryPool::~VisbufGeometryPool() {
	cleanup();
}

void VisbufGeometryPool::cleanup() {
	shutting_down.store(true, std::memory_order_release);
	LocalVector<AsyncBuildJob *> jobs_to_wait;
	{
		MutexLock alock(async_mutex);
		jobs_to_wait = std::move(in_flight_jobs);
		in_flight_jobs.clear();
		completed_jobs.clear();
		has_completed.store(false, std::memory_order_release);
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	for (uint32_t i = 0; i < jobs_to_wait.size(); i++) {
		AsyncBuildJob *job = jobs_to_wait[i];
		if (wtp && job->task_id != WorkerThreadPool::INVALID_TASK_ID) {
			wtp->wait_for_task_completion(job->task_id);
		}
		memdelete(job);
	}
	shutting_down.store(false, std::memory_order_release);

	MutexLock lock(pool_mutex);
	RD *rd = RD::get_singleton();
	if (rd) {
		if (vertex_buffer.is_valid()) {
			rd->free_rid(vertex_buffer);
		}
		if (triangle_buffer.is_valid()) {
			rd->free_rid(triangle_buffer);
		}
		if (meshlet_buffer.is_valid()) {
			rd->free_rid(meshlet_buffer);
		}
	}
	vertex_buffer = RID();
	triangle_buffer = RID();
	meshlet_buffer = RID();
	vertices.clear();
	triangle_bytes.clear();
	meshlets.clear();
	active_meshlets = 0;
	uploaded_vertices = 0;
	uploaded_tri_bytes = 0;
	uploaded_meshlets = 0;
	gpu_vertex_capacity = 0;
	gpu_tri_byte_capacity = 0;
	gpu_meshlet_capacity = 0;
}

void VisbufGeometryPool::_ensure_gpu_buffer(RID &r_buf, uint32_t &r_cap, uint32_t p_needed, uint32_t p_elem_size, uint32_t &r_uploaded) {
	if (p_needed == 0 || p_needed <= r_cap) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);
	const uint32_t min_cap = (p_elem_size == 1u) ? 67108864u : ((p_elem_size <= 32u) ? 8388608u : 262144u);
	uint32_t new_cap = MAX(r_cap, min_cap);
	while (new_cap < p_needed) {
		new_cap = new_cap * 2u;
	}
	const uint64_t g0 = (OS::get_singleton() && !OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").is_empty()) ? OS::get_singleton()->get_ticks_usec() : 0;
	const uint64_t new_bytes = uint64_t(new_cap) * uint64_t(p_elem_size);
	RID new_buf = rd->storage_buffer_create(uint32_t(new_bytes));
	ERR_FAIL_COND(new_buf.is_null());
	bool copied = false;
	if (r_buf.is_valid()) {
		const uint64_t copy_bytes = uint64_t(r_uploaded) * uint64_t(p_elem_size);
		if (copy_bytes > 0 && copy_bytes <= UINT32_MAX) {
			copied = (rd->buffer_copy(r_buf, new_buf, 0, 0, uint32_t(copy_bytes)) == OK);
		}
		rd->free_rid(r_buf);
	}
	if (g0 != 0) {
		const uint64_t gdt = OS::get_singleton()->get_ticks_usec() - g0;
		print_line(vformat("[GARDEN_POOL_GROW] elem=%d old_cap=%d new_cap=%d new_mb=%.1f copied=%d ms=%.2f",
				(int)p_elem_size, (int)r_cap, (int)new_cap, (double)new_bytes / (1024.0 * 1024.0), copied ? 1 : 0, (double)gdt * 0.001));
	}
	r_buf = new_buf;
	r_cap = new_cap;
	if (!copied) {
		r_uploaded = 0;
	}
}

static void _oct_encode(const Vector3 &p_v, const Vector3 &p_fallback, float &r_ox, float &r_oy) {
	Vector3 n = p_v;
	const real_t len_sq = n.length_squared();
	n = (len_sq > 1e-12) ? (n / Math::sqrt(len_sq)) : p_fallback;
	const float inv_l1 = 1.0f / (float(Math::abs(n.x)) + float(Math::abs(n.y)) + float(Math::abs(n.z)));
	float ox = float(n.x) * inv_l1;
	float oy = float(n.y) * inv_l1;
	if (n.z < 0.0) {
		const float tx = (1.0f - Math::abs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
		const float ty = (1.0f - Math::abs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
		ox = tx;
		oy = ty;
	}
	r_ox = ox;
	r_oy = oy;
}

static uint32_t _encode_oct_snorm16(const Vector3 &p_v) {
	float ox = 0.0f, oy = 0.0f;
	_oct_encode(p_v, Vector3(0.0f, 1.0f, 0.0f), ox, oy);
	const int32_t ix = CLAMP(int32_t(Math::round(ox * 32767.0f)), -32767, 32767);
	const int32_t iy = CLAMP(int32_t(Math::round(oy * 32767.0f)), -32767, 32767);
	return uint32_t(uint16_t(int16_t(ix))) | (uint32_t(uint16_t(int16_t(iy))) << 16u);
}

static uint32_t _encode_oct_tan15(const Vector3 &p_v, float p_sign) {
	float ox = 0.0f, oy = 0.0f;
	_oct_encode(p_v, Vector3(1.0f, 0.0f, 0.0f), ox, oy);
	const uint32_t ux = uint32_t(CLAMP(int32_t(Math::round((ox * 0.5f + 0.5f) * 32766.0f)), 0, 32766));
	const uint32_t uy = uint32_t(CLAMP(int32_t(Math::round((oy * 0.5f + 0.5f) * 32766.0f)), 0, 32766));
	const uint32_t sign_bit = (p_sign >= 0.0f) ? 0x80000000u : 0u;
	return (ux & 0x7FFFu) | ((uy & 0x7FFFu) << 15u) | sign_bit;
}

static VisbufResidentVertexGpu _pack_vertex(const Vector3 *p_pos, const Vector3 *p_nrm, const float *p_tan, const Vector2 *p_uv, const Color *p_col, uint32_t p_idx) {
	VisbufResidentVertexGpu rv = {};
	const Vector3 &pos = p_pos[p_idx];
	rv.px = float(pos.x);
	rv.py = float(pos.y);
	rv.pz = float(pos.z);
	rv.normal_oct = _encode_oct_snorm16(p_nrm ? p_nrm[p_idx] : Vector3(0.0f, 1.0f, 0.0f));
	rv.u = p_uv ? float(p_uv[p_idx].x) : 0.0f;
	rv.v = p_uv ? float(p_uv[p_idx].y) : 0.0f;
	if (p_tan) {
		rv.tangent_oct_sign = _encode_oct_tan15(Vector3(p_tan[p_idx * 4 + 0], p_tan[p_idx * 4 + 1], p_tan[p_idx * 4 + 2]), p_tan[p_idx * 4 + 3]);
	} else {
		rv.tangent_oct_sign = _encode_oct_tan15(Vector3(1.0f, 0.0f, 0.0f), 1.0f);
	}
	if (p_col) {
		const Color &c = p_col[p_idx];
		const uint32_t cr = uint32_t(CLAMP(int32_t(Math::round(c.r * 255.0f)), 0, 255));
		const uint32_t cg = uint32_t(CLAMP(int32_t(Math::round(c.g * 255.0f)), 0, 255));
		const uint32_t cb = uint32_t(CLAMP(int32_t(Math::round(c.b * 255.0f)), 0, 255));
		const uint32_t ca = uint32_t(CLAMP(int32_t(Math::round(c.a * 255.0f)), 0, 255));
		rv.color_rgba8 = cr | (cg << 8u) | (cb << 16u) | (ca << 24u);
	} else {
		rv.color_rgba8 = 0xFFFFFFFFu;
	}
	return rv;
}

static bool _collect_valid_indices(const PackedInt32Array &p_idx_arr, uint32_t p_vcount, uint32_t p_tri_total, LocalVector<uint32_t> &r_src_indices) {
	const bool has_idx = p_idx_arr.size() >= 3;
	const int32_t *idx_ptr = has_idx ? p_idx_arr.ptr() : nullptr;
	r_src_indices.reserve(p_tri_total * 3u);
	for (uint32_t t = 0; t < p_tri_total; t++) {
		const uint32_t i0 = has_idx ? uint32_t(idx_ptr[t * 3 + 0]) : (t * 3 + 0);
		const uint32_t i1 = has_idx ? uint32_t(idx_ptr[t * 3 + 1]) : (t * 3 + 1);
		const uint32_t i2 = has_idx ? uint32_t(idx_ptr[t * 3 + 2]) : (t * 3 + 2);
		if (i0 >= p_vcount || i1 >= p_vcount || i2 >= p_vcount) {
			continue;
		}
		r_src_indices.push_back(i0);
		r_src_indices.push_back(i1);
		r_src_indices.push_back(i2);
	}
	return r_src_indices.size() >= 3u;
}

static bool _extract_surface_geometry(const RenderingServerTypes::SurfaceData &p_surface, LocalVector<VisbufResidentVertexGpu> &r_src_verts, LocalVector<uint32_t> &r_src_indices) {
	if (p_surface.primitive != RSE::PRIMITIVE_TRIANGLES || p_surface.vertex_count < 3) {
		return false;
	}
	if (p_surface.format & (RSE::ARRAY_FLAG_USE_2D_VERTICES | RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS)) {
		return false;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	if (!rs) {
		return false;
	}

	const Array arrays = rs->mesh_create_arrays_from_surface_data(p_surface);
	if (arrays.size() != RSE::ARRAY_MAX) {
		return false;
	}
	const PackedVector3Array pos_arr = arrays[RSE::ARRAY_VERTEX];
	if (pos_arr.size() < 3) {
		return false;
	}
	const PackedInt32Array idx_arr = arrays[RSE::ARRAY_INDEX];
	const uint32_t vcount = uint32_t(pos_arr.size());
	const uint32_t tri_total = idx_arr.size() >= 3 ? (uint32_t(idx_arr.size()) / 3u) : (vcount / 3u);
	if (tri_total == 0 || tri_total > 65536u) {
		return false;
	}

	const PackedVector3Array nrm_arr = arrays[RSE::ARRAY_NORMAL];
	const PackedFloat32Array tan_arr = arrays[RSE::ARRAY_TANGENT];
	const PackedVector2Array uv_arr = arrays[RSE::ARRAY_TEX_UV];
	const PackedColorArray col_arr = arrays[RSE::ARRAY_COLOR];

	const Vector3 *pos_ptr = pos_arr.ptr();
	const Vector3 *nrm_ptr = nrm_arr.size() == pos_arr.size() ? nrm_arr.ptr() : nullptr;
	const float *tan_ptr = tan_arr.size() == pos_arr.size() * 4 ? tan_arr.ptr() : nullptr;
	const Vector2 *uv_ptr = uv_arr.size() == pos_arr.size() ? uv_arr.ptr() : nullptr;
	const Color *col_ptr = col_arr.size() == pos_arr.size() ? col_arr.ptr() : nullptr;

	r_src_verts.resize(vcount);
	for (uint32_t v = 0; v < vcount; v++) {
		r_src_verts[v] = _pack_vertex(pos_ptr, nrm_ptr, tan_ptr, uv_ptr, col_ptr, v);
	}
	return _collect_valid_indices(idx_arr, vcount, tri_total, r_src_indices);
}

bool VisbufGeometryPool::_commit_job_locked(const AsyncBuildJob &p_job, uint32_t &r_meshlet_offset, uint32_t &r_meshlet_count) {
	const VisbufClusterDag::Result &p_dag = p_job.dag;
	const LocalVector<VisbufResidentVertexGpu> &p_src_verts = p_job.src_verts;
	if (p_dag.clusters.is_empty() || meshlets.size() + p_dag.clusters.size() > MAX_POOL_MESHLETS) {
		return false;
	}
	r_meshlet_offset = meshlets.size();

	for (uint32_t ci = 0; ci < p_dag.clusters.size(); ci++) {
		const VisbufClusterDag::Cluster &c = p_dag.clusters[ci];
		while ((triangle_bytes.size() & 3u) != 0u) {
			triangle_bytes.push_back(0);
		}
		const uint32_t v_off = vertices.size();
		const uint32_t t_off = triangle_bytes.size();

		const uint32_t v_cnt = c.vertices.size();
		vertices.resize(v_off + v_cnt);
		for (uint32_t v = 0; v < v_cnt; v++) {
			vertices[v_off + v] = p_src_verts[c.vertices[v]];
		}
		const uint32_t tb_len = c.triangles.size();
		triangle_bytes.resize(t_off + tb_len);
		memcpy(triangle_bytes.ptr() + t_off, c.triangles.ptr(), tb_len);

		VisbufMeshletDescGpu desc = {};
		memcpy(desc.bound_sphere, c.bound_sphere, 4u * sizeof(float));
		memcpy(desc.normal_cone, c.normal_cone, 4u * sizeof(float));
		memcpy(desc.lod_bounds, c.lod_bounds, 4u * sizeof(float));
		memcpy(desc.parent_lod_bounds, c.parent_lod_bounds, 4u * sizeof(float));
		desc.vertex_offset = v_off;
		desc.triangle_offset = t_off;
		desc.vertex_count = v_cnt;
		desc.triangle_count = tb_len / 3u;
		desc.lod_error = c.lod_error;
		desc.parent_error = c.parent_error;
		meshlets.push_back(desc);
	}

	r_meshlet_count = meshlets.size() - r_meshlet_offset;
	active_meshlets += r_meshlet_count;
	if (r_meshlet_count > 0) {
		uploads_dirty.store(true, std::memory_order_release);
	}
	return r_meshlet_count > 0;
}

void VisbufGeometryPool::_async_build_worker(void *p_userdata) {
	AsyncBuildJob *job = static_cast<AsyncBuildJob *>(p_userdata);
	VisbufGeometryPool *pool = job->pool;
	if (!pool->shutting_down.load(std::memory_order_acquire)) {
		VisbufClusterDag::Config dag_cfg;
		dag_cfg.max_verts = MAX_MESHLET_VERTS;
		dag_cfg.max_tris = MAX_MESHLET_TRIS;
		const uint64_t start_usec = OS::get_singleton()->get_ticks_usec();
		job->built = VisbufClusterDag::build(
				job->src_verts.ptr(), job->src_verts.size(),
				job->src_indices.ptr(), job->src_indices.size(),
				job->dag, dag_cfg);
		if (job->built) {
			const uint64_t tris = uint64_t(job->src_indices.size()) / 3u;
			pool->dag_total_surfaces.fetch_add(1u, std::memory_order_relaxed);
			pool->dag_total_tris.fetch_add(tris, std::memory_order_relaxed);
			pool->dag_build_usec.fetch_add(OS::get_singleton()->get_ticks_usec() - start_usec, std::memory_order_relaxed);
			pool->dag_full_detail_clusters.fetch_add(job->dag.lod0_count, std::memory_order_relaxed);
			if (job->dag.lod0_count > dag_cfg.max_dag_clusters) {
				pool->dag_overflow_surfaces.fetch_add(1u, std::memory_order_relaxed);
				pool->dag_overflow_tris.fetch_add(tris, std::memory_order_relaxed);
			}
		}
	}
	MutexLock alock(pool->async_mutex);
	if (!pool->shutting_down.load(std::memory_order_acquire)) {
		pool->completed_jobs.push_back(job);
		pool->has_completed.store(true, std::memory_order_release);
	}
}

bool VisbufGeometryPool::enqueue_surface_async(const RenderingServerTypes::SurfaceData &p_surface, RID p_mesh_rid, uint32_t &r_pending_token) {
	r_pending_token = 0;
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (!wtp || shutting_down.load(std::memory_order_acquire)) {
		return false;
	}
	LocalVector<VisbufResidentVertexGpu> src_verts;
	LocalVector<uint32_t> src_indices;
	if (!_extract_surface_geometry(p_surface, src_verts, src_indices)) {
		return false;
	}
	uint32_t token = next_job_token.fetch_add(1u, std::memory_order_relaxed);
	if (token == 0u) {
		token = next_job_token.fetch_add(1u, std::memory_order_relaxed);
	}
	AsyncBuildJob *job = memnew(AsyncBuildJob);
	job->pool = this;
	job->mesh_rid = p_mesh_rid;
	job->token = token;
	job->src_verts = std::move(src_verts);
	job->src_indices = std::move(src_indices);
	{
		MutexLock alock(async_mutex);
		in_flight_jobs.push_back(job);
		job->task_id = wtp->add_native_task(&_async_build_worker, job, false, "VisbufClusterDagBuild");
	}
	r_pending_token = token;
	return true;
}

void VisbufGeometryPool::drain_completed_builds(const CommitTarget &p_target, uint32_t p_max_commits) {
	if (!has_completed.load(std::memory_order_acquire)) {
		return;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	LocalVector<AsyncBuildJob *> batch;
	{
		MutexLock alock(async_mutex);
		batch.reserve(MIN(completed_jobs.size(), p_max_commits));
		uint32_t idx = completed_jobs.size();
		while (idx > 0 && batch.size() < p_max_commits) {
			idx--;
			AsyncBuildJob *job = completed_jobs[idx];
			if (wtp && job->task_id != WorkerThreadPool::INVALID_TASK_ID && !wtp->is_task_completed(job->task_id)) {
				continue;
			}
			completed_jobs[idx] = completed_jobs[completed_jobs.size() - 1];
			completed_jobs.resize(completed_jobs.size() - 1);
			batch.push_back(job);
			for (uint32_t j = 0; j < in_flight_jobs.size(); j++) {
				if (in_flight_jobs[j] == job) {
					in_flight_jobs[j] = in_flight_jobs[in_flight_jobs.size() - 1];
					in_flight_jobs.resize(in_flight_jobs.size() - 1);
					break;
				}
			}
		}
		if (completed_jobs.is_empty()) {
			has_completed.store(false, std::memory_order_release);
		}
	}
	for (uint32_t i = 0; i < batch.size(); i++) {
		AsyncBuildJob *job = batch[i];
		if (wtp && job->task_id != WorkerThreadPool::INVALID_TASK_ID) {
			wtp->wait_for_task_completion(job->task_id);
		}
		if (job->built && p_target.is_token_valid && p_target.commit && p_target.is_token_valid(p_target.userdata, job->mesh_rid, job->token)) {
			uint32_t offset = 0;
			uint32_t count = 0;
			bool committed = false;
			{
				MutexLock lock(pool_mutex);
				committed = _commit_job_locked(*job, offset, count);
			}
			if (committed && !p_target.commit(p_target.userdata, job->mesh_rid, job->token, offset, count)) {
				unregister_surface(offset, count);
			}
		}
		memdelete(job);
	}
}

void VisbufGeometryPool::unregister_surface(uint32_t p_meshlet_offset, uint32_t p_meshlet_count) {
	if (p_meshlet_count == 0) {
		return;
	}
	MutexLock lock(pool_mutex);
	active_meshlets = (active_meshlets > p_meshlet_count) ? (active_meshlets - p_meshlet_count) : 0u;
	if (active_meshlets == 0u) {
		vertices.clear();
		triangle_bytes.clear();
		meshlets.clear();
		uploaded_vertices = 0;
		uploaded_tri_bytes = 0;
		uploaded_meshlets = 0;
	} else if (p_meshlet_offset + p_meshlet_count == meshlets.size()) {
		const uint32_t trim_v = meshlets[p_meshlet_offset].vertex_offset;
		const uint32_t trim_t = meshlets[p_meshlet_offset].triangle_offset;
		meshlets.resize(p_meshlet_offset);
		vertices.resize(trim_v);
		triangle_bytes.resize(trim_t);
		uploaded_meshlets = MIN(uploaded_meshlets, meshlets.size());
		uploaded_vertices = MIN(uploaded_vertices, vertices.size());
		uploaded_tri_bytes = MIN(uploaded_tri_bytes, triangle_bytes.size());
	}
}

void VisbufGeometryPool::flush_uploads() {
	if (!uploads_dirty.load(std::memory_order_acquire)) {
		return;
	}
	MutexLock lock(pool_mutex);
	uploads_dirty.store(false, std::memory_order_relaxed);
	if (meshlets.is_empty()) {
		return;
	}
	while ((triangle_bytes.size() & 3u) != 0u) {
		triangle_bytes.push_back(0);
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	_ensure_gpu_buffer(vertex_buffer, gpu_vertex_capacity, vertices.size(), sizeof(VisbufResidentVertexGpu), uploaded_vertices);
	_ensure_gpu_buffer(triangle_buffer, gpu_tri_byte_capacity, triangle_bytes.size(), sizeof(uint8_t), uploaded_tri_bytes);
	_ensure_gpu_buffer(meshlet_buffer, gpu_meshlet_capacity, meshlets.size(), sizeof(VisbufMeshletDescGpu), uploaded_meshlets);

	if (uploaded_vertices < vertices.size()) {
		const uint32_t count = vertices.size() - uploaded_vertices;
		rd->buffer_update(vertex_buffer, uint64_t(uploaded_vertices) * sizeof(VisbufResidentVertexGpu), uint64_t(count) * sizeof(VisbufResidentVertexGpu), vertices.ptr() + uploaded_vertices);
		uploaded_vertices = vertices.size();
	}
	if (uploaded_tri_bytes < triangle_bytes.size()) {
		const uint32_t count = triangle_bytes.size() - uploaded_tri_bytes;
		rd->buffer_update(triangle_buffer, uploaded_tri_bytes, count, triangle_bytes.ptr() + uploaded_tri_bytes);
		uploaded_tri_bytes = triangle_bytes.size();
	}
	if (uploaded_meshlets < meshlets.size()) {
		const uint32_t count = meshlets.size() - uploaded_meshlets;
		rd->buffer_update(meshlet_buffer, uint64_t(uploaded_meshlets) * sizeof(VisbufMeshletDescGpu), uint64_t(count) * sizeof(VisbufMeshletDescGpu), meshlets.ptr() + uploaded_meshlets);
		uploaded_meshlets = meshlets.size();
	}
}
