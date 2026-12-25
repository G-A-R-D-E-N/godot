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

#include "core/config/project_settings.h"
#include "core/crypto/crypto_core.h"
#include "core/math/math_funcs.h"
#include "core/os/os.h"
#include "core/templates/sort_array.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_pass.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_tree_pack.h"

#include <thirdparty/meshoptimizer/meshoptimizer.h>

#include <cfloat>
#include <cstring>

using namespace RendererRD;

struct VisbufGeometryPool::AsyncBuildJob {
	VisbufGeometryPool *pool = nullptr;
	RID mesh_rid;
	uint32_t token = 0;
	uint32_t surface_index = 0;
	String mesh_path;
	uint32_t vertex_count = 0;
	std::atomic<uint64_t> started_usec = { 0u };
	uint64_t since_usec = 0;
	const VisbufTreePackEntry *saved_tree = nullptr;
	const VisbufStepsPackEntry *saved_steps = nullptr;
	VisbufStepChooser::Steps steps;
	uint32_t tree_surface = 0;
	uint32_t tree_surface_count = 0;
	RenderingServerTypes::SurfaceData surface;
	AABB mesh_aabb;
	LocalVector<VisbufResidentVertexGpu> src_verts;
	LocalVector<uint32_t> src_indices;
	VisbufClusterDag::Result dag;
	PackedSurface packed;
	WorkerThreadPool::TaskID task_id = WorkerThreadPool::INVALID_TASK_ID;
	uint32_t in_flight_index = 0;
	bool built = false;
};

uint32_t VisbufRangeList::take(uint32_t p_count, uint32_t p_limit) {
	uint32_t best = UINT32_MAX;
	for (uint32_t i = 0; i < holes.size(); i++) {
		if (holes[i].count >= p_count && (best == UINT32_MAX || holes[i].count < holes[best].count)) {
			best = i;
			if (holes[i].count == p_count) {
				break;
			}
		}
	}
	uint32_t from = end;
	if (best != UINT32_MAX) {
		from = holes[best].from;
		holes[best].from += p_count;
		holes[best].count -= p_count;
		if (holes[best].count == 0u) {
			holes.remove_at(best);
		}
	} else {
		if (uint64_t(end) + p_count > p_limit) {
			return UINT32_MAX;
		}
		end += p_count;
	}
	used += p_count;
	return from;
}

void VisbufRangeList::give_back(uint32_t p_from, uint32_t p_count) {
	if (p_count == 0u) {
		return;
	}
	used -= p_count;
	uint32_t low = 0;
	uint32_t high = holes.size();
	while (low < high) {
		const uint32_t mid = (low + high) / 2u;
		if (holes[mid].from < p_from) {
			low = mid + 1u;
		} else {
			high = mid;
		}
	}
	const bool joins_next = low < holes.size() && p_from + p_count == holes[low].from;
	const bool joins_last = low > 0u && holes[low - 1u].from + holes[low - 1u].count == p_from;
	if (joins_last) {
		holes[low - 1u].count += p_count;
		if (joins_next) {
			holes[low - 1u].count += holes[low].count;
			holes.remove_at(low);
		}
	} else if (joins_next) {
		holes[low].from = p_from;
		holes[low].count += p_count;
	} else {
		holes.insert(low, { p_from, p_count });
	}
	const Range &last = holes[holes.size() - 1u];
	if (last.from + last.count == end) {
		end = last.from;
		holes.remove_at(holes.size() - 1u);
	}
}

Mutex VisbufGeometryPool::singleton_mutex;
VisbufGeometryPool *VisbufGeometryPool::singleton = nullptr;

VisbufGeometryPool *VisbufGeometryPool::get_singleton() {
	MutexLock lock(singleton_mutex);
	if (!singleton) {
		singleton = memnew(VisbufGeometryPool);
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

VisbufGeometryPool::VisbufGeometryPool() {
	if (VisbufPass::is_compact_geometry_enabled()) {
		vertex_size = sizeof(uint32_t);
		meshlet_size = sizeof(VisbufCompactMeshletGpu);
	}
	String path = OS::get_singleton()->get_environment("OPENCW_VISBUF_TREE_PACK");
	if (path.is_empty()) {
		path = GLOBAL_GET("rendering/occlusion/visbuf_tree_pack");
	}
	if (!path.is_empty()) {
		tree_pack = memnew(VisbufTreePack);
		if (!tree_pack->open(path, GLOBAL_GET("rendering/occlusion/visbuf_tree_pack_names_root"))) {
			memdelete(tree_pack);
			tree_pack = nullptr;
		} else if (tree_pack->has_steps() && !VisbufPass::is_compact_geometry_enabled()) {
			ERR_PRINT(vformat("The cluster trees in '%s' need rendering/occlusion/visbuf_compact_geometry. They are not used.", path));
			memdelete(tree_pack);
			tree_pack = nullptr;
		}
		print_verbose(vformat("[GARDEN_VGEO_PACK] sets=%d", tree_pack ? tree_pack->get_set_count() : 0u));
		_open_steps();
	}
}

VisbufGeometryPool::~VisbufGeometryPool() {
	cleanup();
	if (tree_pack) {
		memdelete(tree_pack);
	}
}

String VisbufGeometryPool::describe_open_jobs() {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	const uint64_t now_usec = OS::get_singleton()->get_ticks_usec();
	uint32_t open_jobs = 0;
	uint64_t longest_usec = 0;
	const AsyncBuildJob *longest_job = nullptr;
	MutexLock alock(async_mutex);
	for (const AsyncBuildJob *job : in_flight_jobs) {
		if (!wtp || job->task_id == WorkerThreadPool::INVALID_TASK_ID || wtp->is_task_completed(job->task_id)) {
			continue;
		}
		open_jobs++;
		const uint64_t started_usec = job->started_usec.load(std::memory_order_relaxed);
		if (started_usec > 0u && now_usec - started_usec >= longest_usec) {
			longest_usec = now_usec - started_usec;
			longest_job = job;
		}
	}
	String text = vformat("jobs_open=%d longest_job_ms=%d", open_jobs, longest_usec / 1000u);
	if (longest_job) {
		text += vformat(" longest_job='%s' surface=%d vertices=%d", longest_job->mesh_path, longest_job->surface_index, longest_job->vertex_count);
	}
	return text;
}

void VisbufGeometryPool::cleanup() {
	if (OS::get_singleton()->has_environment("OPENCW_VISBUF_STATS")) {
		print_line("[GARDEN_VGEO_JOBS] At the end: " + describe_open_jobs());
		print_line(vformat("[GARDEN_VGEO_POOL] At the end: used_mb=%.1f taken_mb=%.1f vertices_mb=%.1f of %.1f triangles_mb=%.1f of %.1f clusters_mb=%.1f of %.1f", get_used_bytes() / 1048576.0, get_gpu_bytes() / 1048576.0,
				vertex_ranges.get_used() * double(vertex_size) / 1048576.0, gpu_vertex_capacity * double(vertex_size) / 1048576.0,
				triangle_ranges.get_used() / 1048576.0, gpu_tri_byte_capacity / 1048576.0,
				meshlet_ranges.get_used() * double(meshlet_size) / 1048576.0, gpu_meshlet_capacity * double(meshlet_size) / 1048576.0));
	}
	shutting_down.store(true, std::memory_order_release);
	LocalVector<AsyncBuildJob *> jobs_to_wait;
	{
		MutexLock alock(async_mutex);
		jobs_to_wait = std::move(in_flight_jobs);
		in_flight_jobs.clear();
		for (AsyncBuildJob *job : nameless_jobs) {
			memdelete(job);
		}
		nameless_jobs.clear();
		has_nameless.store(false, std::memory_order_relaxed);
		completed_jobs.clear();
		has_completed.store(false, std::memory_order_release);
	}
	for (AsyncBuildJob *job : waiting_jobs) {
		memdelete(job);
	}
	waiting_jobs.clear();
	waiting_tokens.clear();
	waiting_bytes = 0;
	_clear_steps();
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	for (uint32_t i = 0; i < jobs_to_wait.size(); i++) {
		AsyncBuildJob *job = jobs_to_wait[i];
		if (wtp && job->task_id != WorkerThreadPool::INVALID_TASK_ID) {
			wtp->wait_for_task_completion(job->task_id);
		}
		memdelete(job);
	}
	if (wtp && leftovers_task != WorkerThreadPool::INVALID_TASK_ID) {
		wtp->wait_for_task_completion(leftovers_task);
		leftovers_task = WorkerThreadPool::INVALID_TASK_ID;
	}
	leftovers_in_work = std::move(leftovers);
	_free_leftovers_task(this);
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
	vertex_ranges = VisbufRangeList();
	triangle_ranges = VisbufRangeList();
	meshlet_ranges = VisbufRangeList();
	surface_ranges.clear();
	ranges_by_content.clear();
	shared_surfaces = 0;
	pending_uploads.clear();
	gpu_vertex_capacity = 0;
	gpu_tri_byte_capacity = 0;
	gpu_meshlet_capacity = 0;
}

bool VisbufGeometryPool::ensure_gpu_buffer(RID &r_buf, uint32_t &r_cap, uint32_t p_needed, uint32_t p_elem_size, uint32_t p_start_cap) {
	if (p_needed <= r_cap) {
		return true;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, false);
	const uint32_t max_cap = UINT32_MAX / p_elem_size;
	uint64_t new_cap = MAX(r_cap, p_start_cap);
	while (new_cap < p_needed) {
		new_cap += MIN(new_cap / 2u, MOST_GROWTH_BYTES / p_elem_size);
	}
	new_cap = MIN(new_cap, uint64_t(max_cap)) & ~uint64_t(3);
	const uint64_t start_usec = OS::get_singleton()->get_ticks_usec();
	RID new_buf = rd->storage_buffer_create(uint32_t(new_cap * p_elem_size));
	ERR_FAIL_COND_V(new_buf.is_null(), false);
	if (r_buf.is_valid()) {
		const Error err = rd->buffer_copy(r_buf, new_buf, 0, 0, uint32_t(uint64_t(r_cap) * p_elem_size));
		if (err != OK) {
			rd->free_rid(new_buf);
			ERR_FAIL_V_MSG(false, "Could not move the cluster geometry into a larger buffer.");
		}
		rd->free_rid(r_buf);
	}
	static const bool prints_growth = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
	if (prints_growth) {
		print_line(vformat("[GARDEN_POOL_GROW] elem=%d old_cap=%d new_cap=%d new_mb=%.1f ms=%.2f", p_elem_size, r_cap, new_cap, double(new_cap * p_elem_size) / 1048576.0, double(OS::get_singleton()->get_ticks_usec() - start_usec) * 0.001));
	}
	r_buf = new_buf;
	r_cap = uint32_t(new_cap);
	return true;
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
	if (tri_total == 0) {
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

static void _compute_surface_sphere(const LocalVector<VisbufClusterDag::Cluster> &p_clusters, float r_sphere[4]) {
	LocalVector<float> spheres;
	spheres.reserve(p_clusters.size() * 12u);
	for (const VisbufClusterDag::Cluster &c : p_clusters) {
		for (const float *sphere : { c.bound_sphere, c.lod_bounds, c.parent_lod_bounds }) {
			for (uint32_t k = 0; k < 4u; k++) {
				spheres.push_back(sphere[k]);
			}
		}
	}
	const meshopt_Bounds whole = meshopt_computeSphereBounds(spheres.ptr(), spheres.size() / 4u, 4u * sizeof(float), spheres.ptr() + 3, 4u * sizeof(float));
	memcpy(r_sphere, whole.center, 3u * sizeof(float));
	r_sphere[3] = whole.radius * 1.001f;
}

uint32_t VisbufGeometryPool::pack_normal_tangent(const VisbufResidentVertexGpu &p_vertex) {
	const float nx = MAX(float(int16_t(p_vertex.normal_oct & 0xFFFFu)) / 32767.0f, -1.0f);
	const float ny = MAX(float(int16_t(p_vertex.normal_oct >> 16u)) / 32767.0f, -1.0f);
	const int32_t ox = CLAMP(int32_t(Math::round(nx * 1023.0f)), -1023, 1023);
	const int32_t oy = CLAMP(int32_t(Math::round(ny * 1023.0f)), -1023, 1023);
	const auto unfold = [](float p_x, float p_y) {
		Vector3 v(p_x, p_y, 1.0f - Math::abs(p_x) - Math::abs(p_y));
		if (v.z < 0.0f) {
			v.x = (1.0f - Math::abs(p_y)) * (p_x >= 0.0f ? 1.0f : -1.0f);
			v.y = (1.0f - Math::abs(p_x)) * (p_y >= 0.0f ? 1.0f : -1.0f);
		}
		return v.normalized();
	};
	const Vector3 n = unfold(ox / 1023.0f, oy / 1023.0f);
	const Vector3 t = unfold(float(p_vertex.tangent_oct_sign & 0x7FFFu) * (2.0f / 32766.0f) - 1.0f, float((p_vertex.tangent_oct_sign >> 15u) & 0x7FFFu) * (2.0f / 32766.0f) - 1.0f);
	const double side = Math::abs(ox) + Math::abs(oy) <= 1023 ? 1.0 : -1.0;
	const double a = -1.0 / (side + n.z);
	const double b = n.x * n.y * a;
	const Vector3 across(1.0 + side * n.x * n.x * a, side * b, -side * n.x);
	const Vector3 along(b, side + n.y * n.y * a, -n.y);
	const double angle = Math::atan2(double(t.dot(along)), double(t.dot(across)));
	const uint32_t turn = uint32_t(int32_t(Math::round(angle * (1024.0 / Math::TAU))) & 1023);
	return uint32_t(ox + 1023) | (uint32_t(oy + 1023) << 11u) | (turn << 22u);
}

static double _get_grid_step(double p_extent, double p_farthest, double p_most_steps) {
	static constexpr double MOST_EXACT_STEPS = 8388608.0;
	const double needed = MAX(p_extent / p_most_steps, p_farthest / MOST_EXACT_STEPS);
	return Math::pow(2.0, Math::ceil(Math::log2(MAX(needed, 1e-9))));
}

void VisbufGeometryPool::_pack_vertices(const LocalVector<VisbufResidentVertexGpu> &p_vertices, const LocalVector<uint32_t> &p_numbers, const AABB &p_mesh_aabb, PackedSurface &r_out) {
	if (VisbufPass::is_compact_geometry_enabled()) {
		VisbufCompactGeometry::pack(p_vertices, p_numbers, r_out.triangle_bytes, r_out.meshlets, p_mesh_aabb, r_out.compact);
		r_out.triangle_bytes.reset();
		r_out.meshlets.reset();
		return;
	}
	static constexpr double MOST_STEPS = 2097150.0;
	static constexpr double MOST_UV_STEPS = 65534.0;
	static constexpr double ROOM = 1.001;
	double low[3] = { DBL_MAX, DBL_MAX, DBL_MAX };
	double high[3] = { -DBL_MAX, -DBL_MAX, -DBL_MAX };
	for (uint32_t number : p_numbers) {
		const VisbufResidentVertexGpu &v = p_vertices[number];
		const float position[3] = { v.px, v.py, v.pz };
		for (uint32_t k = 0; k < 3u; k++) {
			low[k] = MIN(low[k], double(position[k]));
			high[k] = MAX(high[k], double(position[k]));
		}
	}
	double extent = 0.0;
	double farthest = 0.0;
	for (uint32_t k = 0; k < 3u; k++) {
		extent = MAX(extent, MAX(high[k] - low[k], double(p_mesh_aabb.size[k]) * ROOM));
		farthest = MAX(farthest, MAX(MAX(Math::abs(low[k]), Math::abs(high[k])), MAX(Math::abs(double(p_mesh_aabb.position[k])), Math::abs(double(p_mesh_aabb.position[k] + p_mesh_aabb.size[k]))) * ROOM));
	}
	const double step = _get_grid_step(extent, farthest, MOST_STEPS);
	double base[3];
	for (uint32_t k = 0; k < 3u; k++) {
		base[k] = Math::floor(low[k] / step);
	}
	double uv_extent = 0.0;
	double uv_farthest = 0.0;
	LocalVector<Vector2> uv_lows;
	uv_lows.resize(r_out.meshlets.size());
	r_out.vertices.resize(p_numbers.size());
	for (uint32_t mi = 0; mi < r_out.meshlets.size(); mi++) {
		VisbufMeshletDescGpu &desc = r_out.meshlets[mi];
		for (uint32_t k = 0; k < 3u; k++) {
			desc.position_grid[k] = float(base[k] * step);
		}
		desc.position_grid[3] = float(step);
		double uv_low[2] = { DBL_MAX, DBL_MAX };
		double uv_high[2] = { -DBL_MAX, -DBL_MAX };
		for (uint32_t i = 0; i < desc.vertex_count; i++) {
			const VisbufResidentVertexGpu &v = p_vertices[p_numbers[desc.vertex_offset + i]];
			const float uv[2] = { v.u, v.v };
			for (uint32_t k = 0; k < 2u; k++) {
				if (Math::is_finite(uv[k])) {
					uv_low[k] = MIN(uv_low[k], double(uv[k]));
					uv_high[k] = MAX(uv_high[k], double(uv[k]));
				}
			}
		}
		for (uint32_t k = 0; k < 2u; k++) {
			if (uv_high[k] < uv_low[k]) {
				uv_low[k] = uv_high[k] = 0.0;
			}
			uv_lows[mi][k] = uv_low[k];
			uv_extent = MAX(uv_extent, uv_high[k] - uv_low[k]);
			uv_farthest = MAX(uv_farthest, MAX(Math::abs(uv_low[k]), Math::abs(uv_high[k])));
		}
	}
	const double uv_step = _get_grid_step(uv_extent, uv_farthest, MOST_UV_STEPS);
	for (uint32_t mi = 0; mi < r_out.meshlets.size(); mi++) {
		VisbufMeshletDescGpu &desc = r_out.meshlets[mi];
		double uv_base[2];
		for (uint32_t k = 0; k < 2u; k++) {
			uv_base[k] = Math::floor(double(uv_lows[mi][k]) / uv_step);
			desc.uv_range[k] = float(uv_base[k] * uv_step);
			desc.uv_range[2u + k] = float(uv_step);
		}
		for (uint32_t i = 0; i < desc.vertex_count; i++) {
			const VisbufResidentVertexGpu &v = p_vertices[p_numbers[desc.vertex_offset + i]];
			VisbufPackedVertexGpu &packed = r_out.vertices[desc.vertex_offset + i];
			const float position[3] = { v.px, v.py, v.pz };
			uint32_t steps[3];
			for (uint32_t k = 0; k < 3u; k++) {
				steps[k] = uint32_t(CLAMP(Math::round(double(position[k]) / step) - base[k], 0.0, 2097151.0));
			}
			packed.position_low = steps[0] | (steps[1] << 21u);
			packed.position_high = (steps[1] >> 11u) | (steps[2] << 10u) | (v.tangent_oct_sign & 0x80000000u);
			packed.normal_tangent = pack_normal_tangent(v);
			const float uv[2] = { v.u, v.v };
			uint32_t uv_steps[2];
			for (uint32_t k = 0; k < 2u; k++) {
				uv_steps[k] = Math::is_finite(uv[k]) ? uint32_t(CLAMP(Math::round(double(uv[k]) / uv_step) - uv_base[k], 0.0, 65535.0)) : 0u;
			}
			packed.uv = uv_steps[0] | (uv_steps[1] << 16u);
			packed.color_rgba8 = v.color_rgba8;
		}
	}
}

void VisbufGeometryPool::_pack_surface(AsyncBuildJob &p_job) {
	const LocalVector<VisbufClusterDag::Cluster> &clusters = p_job.dag.clusters;
	struct ByParentError {
		const LocalVector<VisbufClusterDag::Cluster> *clusters = nullptr;
		bool operator()(uint32_t p_a, uint32_t p_b) const {
			const float a = (*clusters)[p_a].parent_error;
			const float b = (*clusters)[p_b].parent_error;
			return a != b ? a > b : p_a < p_b;
		}
	};
	uint32_t vertex_total = 0;
	uint32_t triangle_total = 0;
	LocalVector<uint32_t> order;
	order.resize(clusters.size());
	for (uint32_t ci = 0; ci < clusters.size(); ci++) {
		order[ci] = ci;
		vertex_total += clusters[ci].vertices.size();
		triangle_total += (clusters[ci].triangles.size() + 3u) & ~3u;
	}
	SortArray<uint32_t, ByParentError> sorter{ { &clusters } };
	sorter.sort(order.ptr(), order.size());
	float surface_sphere[4];
	_compute_surface_sphere(clusters, surface_sphere);
	PackedSurface &out = p_job.packed;
	LocalVector<uint32_t> numbers;
	numbers.resize(vertex_total);
	out.triangle_bytes.resize_initialized(triangle_total);
	out.meshlets.resize(clusters.size());
	uint32_t vertex_offset = 0;
	uint32_t triangle_offset = 0;
	for (uint32_t ci = 0; ci < clusters.size(); ci++) {
		const VisbufClusterDag::Cluster &c = clusters[order[ci]];
		memcpy(numbers.ptr() + vertex_offset, c.vertices.ptr(), c.vertices.size() * sizeof(uint32_t));
		memcpy(out.triangle_bytes.ptr() + triangle_offset, c.triangles.ptr(), c.triangles.size());

		VisbufMeshletDescGpu desc = {};
		memcpy(desc.bound_sphere, c.bound_sphere, sizeof(desc.bound_sphere));
		memcpy(desc.surface_sphere, surface_sphere, sizeof(desc.surface_sphere));
		memcpy(desc.lod_bounds, c.lod_bounds, sizeof(desc.lod_bounds));
		memcpy(desc.parent_lod_bounds, c.parent_lod_bounds, sizeof(desc.parent_lod_bounds));
		desc.vertex_offset = vertex_offset;
		desc.triangle_offset = triangle_offset;
		desc.vertex_count = c.vertices.size();
		desc.triangle_count = c.triangles.size() / 3u;
		desc.lod_error = c.lod_error;
		desc.parent_error = c.parent_error;
		out.meshlets[ci] = desc;
		vertex_offset += c.vertices.size();
		triangle_offset += (c.triangles.size() + 3u) & ~3u;
	}
	_pack_vertices(p_job.src_verts, numbers, p_job.mesh_aabb, out);
}

bool VisbufGeometryPool::_take_saved_tree(AsyncBuildJob &p_job) {
	LocalVector<uint8_t> bytes;
	VisbufTreeFile::View view;
	if (!tree_pack->read_block(*p_job.saved_tree, p_job.surface_index, bytes, view)) {
		return false;
	}
	const VisbufTreeHead &head = *view.head;
	const uint32_t source_vertices = p_job.src_verts.size();
	if (head.source_vertices != source_vertices || head.source_triangles != p_job.src_indices.size() / 3u || head.clusters == 0u) {
		unfit_trees.fetch_add(1u, std::memory_order_relaxed);
		return false;
	}
	PackedSurface &out = p_job.packed;
	out.meshlets.resize(head.clusters);
	out.triangle_bytes.resize_initialized(head.triangle_bytes);
	memcpy(out.triangle_bytes.ptr(), view.triangles, head.triangle_bytes);
	LocalVector<uint32_t> numbers;
	numbers.resize(head.vertex_numbers);
	bool usable = true;
	for (uint32_t v = 0; v < head.vertex_numbers; v++) {
		numbers[v] = view.get_vertex(v);
		usable = usable && numbers[v] < source_vertices + head.extra_vertices;
	}
	for (uint32_t v = 0; v < head.extra_vertices && usable; v++) {
		p_job.src_verts.push_back(view.extra[v]);
	}
	uint32_t root_tris = 0;
	uint32_t full_detail_clusters = 0;
	for (uint32_t i = 0; i < head.clusters && usable; i++) {
		const VisbufTreeCluster &c = view.clusters[i];
		usable = c.vertex_count <= MAX_MESHLET_VERTS && c.triangle_count <= MAX_MESHLET_TRIS && (c.triangle_start & 3u) == 0u &&
				uint64_t(c.vertex_start) + c.vertex_count <= head.vertex_numbers &&
				uint64_t(c.triangle_start) + c.triangle_count * 3u <= head.triangle_bytes;
		VisbufMeshletDescGpu desc = {};
		memcpy(desc.bound_sphere, c.bound_sphere, sizeof(desc.bound_sphere));
		memcpy(desc.surface_sphere, head.sphere, sizeof(desc.surface_sphere));
		memcpy(desc.lod_bounds, c.lod_bounds, sizeof(desc.lod_bounds));
		memcpy(desc.parent_lod_bounds, c.parent_lod_bounds, sizeof(desc.parent_lod_bounds));
		desc.vertex_offset = c.vertex_start;
		desc.triangle_offset = c.triangle_start;
		desc.vertex_count = c.vertex_count;
		desc.triangle_count = c.triangle_count;
		desc.lod_error = c.lod_error;
		desc.parent_error = c.parent_error;
		out.meshlets[i] = desc;
		root_tris += c.parent_error >= VisbufClusterDag::ROOT_PARENT_ERROR ? c.triangle_count : 0u;
		full_detail_clusters += c.lod_error == 0.0f ? 1u : 0u;
	}
	if (!usable) {
		out = PackedSurface();
		p_job.src_verts.resize(source_vertices);
		unfit_trees.fetch_add(1u, std::memory_order_relaxed);
		return false;
	}
	_pack_vertices(p_job.src_verts, numbers, p_job.mesh_aabb, out);
	saved_trees.fetch_add(1u, std::memory_order_relaxed);
	dag_total_surfaces.fetch_add(1u, std::memory_order_relaxed);
	dag_total_tris.fetch_add(head.source_triangles, std::memory_order_relaxed);
	dag_root_tris.fetch_add(root_tris, std::memory_order_relaxed);
	dag_full_detail_clusters.fetch_add(full_detail_clusters, std::memory_order_relaxed);
	return true;
}

VisbufGeometryPool::ContentKey VisbufGeometryPool::_get_step_key(const VisbufStepsPackEntry &p_saved, uint32_t p_surface, uint32_t p_step) {
	ContentKey key;
	key.part[0] = (p_saved.front << 20u) | (p_surface << 4u) | p_step;
	key.part[1] = VisbufTreeSteps::PACK_MAGIC;
	return key;
}

bool VisbufGeometryPool::_take_saved_steps(AsyncBuildJob &p_job) {
	const VisbufStepsPackEntry &saved = *p_job.saved_steps;
	LocalVector<uint8_t> front;
	VisbufTreeSteps::View view;
	if (!tree_pack->read_front(saved, front, view)) {
		return false;
	}
	uint32_t surface = 0;
	while (surface < view.head->surface_count && view.surfaces[surface].mesh_surface != p_job.surface_index) {
		surface++;
	}
	if (surface == view.head->surface_count) {
		return false;
	}
	const VisbufStepsSurface &about = view.surfaces[surface];
	const uint32_t source_corners = p_job.surface.index_count > 0 ? p_job.surface.index_count : p_job.surface.vertex_count;
	if (about.source_vertices != p_job.vertex_count || about.source_triangles != source_corners / 3u) {
		unfit_trees.fetch_add(1u, std::memory_order_relaxed);
		return false;
	}
	LocalVector<VisbufCompactGeometry::Packed> surfaces;
	if (!VisbufTreeSteps::join_steps(view, front.ptr(), nullptr, 1u, surfaces)) {
		return false;
	}
	p_job.packed.compact = std::move(surfaces[surface]);
	p_job.packed.key = _get_step_key(saved, surface, 0u);
	p_job.tree_surface = surface;
	p_job.tree_surface_count = view.head->surface_count;
	p_job.steps.count = view.head->step_count;
	uint32_t total_bytes = 0;
	for (uint32_t i = 0; i < view.head->step_count; i++) {
		total_bytes += view.steps[i].byte_count;
		p_job.steps.errors[i] = view.steps[i].error;
		p_job.steps.total_bytes[i] = total_bytes;
	}
	saved_trees.fetch_add(1u, std::memory_order_relaxed);
	dag_total_surfaces.fetch_add(1u, std::memory_order_relaxed);
	dag_total_tris.fetch_add(about.source_triangles, std::memory_order_relaxed);
	dag_root_tris.fetch_add(about.root_triangles, std::memory_order_relaxed);
	dag_full_detail_clusters.fetch_add(about.full_detail_meshlets, std::memory_order_relaxed);
	return true;
}

uint64_t VisbufGeometryPool::_get_limit_bytes() {
	return uint64_t(MAX(GLOBAL_GET_CACHED(int32_t, "rendering/occlusion/visbuf_pool_limit_mb"), 0)) << 20u;
}

VisbufGeometryPool::ContentKey VisbufGeometryPool::_get_content_key(const PackedSurface &p_data) {
	const VisbufCompactGeometry::Packed &compact = p_data.compact;
	const uint64_t counts[3] = { p_data.get_vertex_count(), p_data.get_triangle_byte_count(), p_data.get_meshlet_count() };
	CryptoCore::MD5Context md5;
	md5.start();
	md5.update(reinterpret_cast<const uint8_t *>(counts), sizeof(counts));
	md5.update(reinterpret_cast<const uint8_t *>(p_data.vertices.ptr()), p_data.vertices.size() * sizeof(VisbufPackedVertexGpu));
	md5.update(p_data.triangle_bytes.ptr(), p_data.triangle_bytes.size());
	md5.update(reinterpret_cast<const uint8_t *>(p_data.meshlets.ptr()), p_data.meshlets.size() * sizeof(VisbufMeshletDescGpu));
	md5.update(reinterpret_cast<const uint8_t *>(compact.vertex_words.ptr()), compact.vertex_words.size() * sizeof(uint32_t));
	md5.update(reinterpret_cast<const uint8_t *>(compact.triangle_words.ptr()), compact.triangle_words.size() * sizeof(uint32_t));
	md5.update(reinterpret_cast<const uint8_t *>(compact.meshlets.ptr()), compact.meshlets.size() * sizeof(VisbufCompactMeshletGpu));
	uint8_t digest[16];
	md5.finish(digest);
	ContentKey key;
	memcpy(key.part, digest, sizeof(key.part));
	return key;
}

bool VisbufGeometryPool::_take_range_locked(PackedSurface &r_data, SurfaceRange &r_range) {
	r_range.key = r_data.key;
	r_range.vertex_count = r_data.get_vertex_count();
	r_range.triangle_bytes = r_data.get_triangle_byte_count();
	r_range.meshlet_count = r_data.get_meshlet_count();
	if (get_used_bytes() + r_data.get_bytes() > _get_limit_bytes()) {
		return false;
	}
	r_range.vertex_offset = vertex_ranges.take(r_range.vertex_count, UINT32_MAX / vertex_size);
	r_range.triangle_offset = triangle_ranges.take(r_range.triangle_bytes, UINT32_MAX);
	r_range.meshlet_offset = meshlet_ranges.take(r_range.meshlet_count, MAX_POOL_MESHLETS);
	if (r_range.vertex_offset == UINT32_MAX || r_range.triangle_offset == UINT32_MAX || r_range.meshlet_offset == UINT32_MAX) {
		_give_back_locked(r_range);
		return false;
	}
	for (uint32_t i = 0; i < r_data.meshlets.size(); i++) {
		r_data.meshlets[i].vertex_offset += r_range.vertex_offset;
		r_data.meshlets[i].triangle_offset += r_range.triangle_offset;
	}
	for (VisbufCompactMeshletGpu &meshlet : r_data.compact.meshlets) {
		meshlet.vertex_offset += r_range.vertex_offset;
		meshlet.triangle_offset += r_range.triangle_offset / uint32_t(sizeof(uint32_t));
	}
	memcpy(r_range.sphere, r_data.meshlets.is_empty() ? r_data.compact.meshlets[0].surface_sphere : r_data.meshlets[0].surface_sphere, sizeof(r_range.sphere));
	return true;
}

void VisbufGeometryPool::_give_back_locked(const SurfaceRange &p_range) {
	if (p_range.vertex_offset != UINT32_MAX) {
		vertex_ranges.give_back(p_range.vertex_offset, p_range.vertex_count);
	}
	if (p_range.triangle_offset != UINT32_MAX) {
		triangle_ranges.give_back(p_range.triangle_offset, p_range.triangle_bytes);
	}
	if (p_range.meshlet_offset != UINT32_MAX) {
		meshlet_ranges.give_back(p_range.meshlet_offset, p_range.meshlet_count);
	}
}

bool VisbufGeometryPool::_commit_job_locked(AsyncBuildJob &p_job, uint32_t &r_meshlet_offset, uint32_t &r_meshlet_count) {
	PackedSurface &data = p_job.packed;
	const bool has_steps = p_job.steps.count > 1u;
	const uint32_t *same = ranges_by_content.getptr(data.key);
	if (const uint32_t *tree = has_steps ? step_trees_by_front.getptr(p_job.saved_steps->front) : nullptr) {
		const uint32_t &held_offset = step_trees[*tree].offsets[p_job.tree_surface];
		same = held_offset != UINT32_MAX ? &held_offset : nullptr;
	}
	if (same) {
		SurfaceRange &held = surface_ranges[*same];
		held.users++;
		shared_surfaces++;
		r_meshlet_offset = held.meshlet_offset;
		r_meshlet_count = held.meshlet_count;
		return true;
	}
	SurfaceRange range;
	if (!_take_range_locked(data, range)) {
		return false;
	}
	if (has_steps) {
		range.tree_surface = p_job.tree_surface;
		_join_step_tree_locked(*p_job.saved_steps, p_job.steps, p_job.tree_surface_count, range);
	}
	surface_ranges.insert(range.meshlet_offset, range);
	ranges_by_content.insert(range.key, range.meshlet_offset);
	pending_uploads.push_back({ range, std::move(data) });
	uploads_dirty.store(true, std::memory_order_release);
	r_meshlet_offset = range.meshlet_offset;
	r_meshlet_count = range.meshlet_count;
	return true;
}

void VisbufGeometryPool::_async_build_worker(void *p_userdata) {
	AsyncBuildJob *job = static_cast<AsyncBuildJob *>(p_userdata);
	VisbufGeometryPool *pool = job->pool;
	if (!pool->shutting_down.load(std::memory_order_acquire)) {
		VisbufClusterDag::Config dag_cfg;
		dag_cfg.max_verts = MAX_MESHLET_VERTS;
		dag_cfg.max_tris = MAX_MESHLET_TRIS;
		static const bool lock_open_edges = GLOBAL_GET("rendering/occlusion/visbuf_lock_open_edges");
		dag_cfg.lock_open_edges = lock_open_edges;
		dag_cfg.stop = &pool->shutting_down;
		const uint64_t start_usec = OS::get_singleton()->get_ticks_usec();
		job->started_usec.store(start_usec, std::memory_order_relaxed);
		const bool has_steps = job->saved_steps != nullptr && pool->_take_saved_steps(*job);
		const bool has_geometry = !has_steps && _extract_surface_geometry(job->surface, job->src_verts, job->src_indices);
		const bool is_saved = has_steps || (has_geometry && job->saved_tree != nullptr && pool->_take_saved_tree(*job));
		job->built = is_saved ||
				(has_geometry &&
						VisbufClusterDag::build(
								job->src_verts.ptr(), job->src_verts.size(),
								job->src_indices.ptr(), job->src_indices.size(),
								job->dag, dag_cfg));
		if (!is_saved && (job->dag.fault || job->dag.dropped_triangles > 0u)) {
			print_verbose(vformat("[GARDEN_VGEO_REFUSED] Surface %d of '%s' (%d vertices): %s, %d triangles left out.", job->surface_index, job->mesh_path, job->src_verts.size(), job->dag.fault ? String("no cluster tree, ") + job->dag.fault : String("cluster tree built"), job->dag.dropped_triangles));
		}
		if (job->built && !is_saved) {
			_pack_surface(*job);
			const uint64_t tris = uint64_t(job->src_indices.size()) / 3u;
			uint64_t root_tris = 0;
			for (const VisbufClusterDag::Cluster &cluster : job->dag.clusters) {
				if (cluster.parent_error >= VisbufClusterDag::ROOT_PARENT_ERROR) {
					root_tris += cluster.triangles.size() / 3u;
				}
			}
			pool->dag_total_surfaces.fetch_add(1u, std::memory_order_relaxed);
			pool->dag_total_tris.fetch_add(tris, std::memory_order_relaxed);
			pool->dag_root_tris.fetch_add(root_tris, std::memory_order_relaxed);
			pool->dag_full_detail_clusters.fetch_add(job->dag.lod0_count, std::memory_order_relaxed);
			if (root_tris * 2u > tris && root_tris > MAX_MESHLET_TRIS) {
				pool->dag_stuck_surfaces.fetch_add(1u, std::memory_order_relaxed);
			}
			static const bool prints_trees = !OS::get_singleton()->get_environment("GARDEN_VGEO_TREE_LOG").is_empty();
			if (prints_trees) {
				LocalVector<uint32_t> level_tris;
				level_tris.resize_initialized(job->dag.level_count);
				float top_error = 0.0f;
				for (const VisbufClusterDag::Cluster &cluster : job->dag.clusters) {
					level_tris[cluster.lod_level] += cluster.triangles.size() / 3u;
					top_error = MAX(top_error, cluster.lod_error);
				}
				String levels;
				for (uint32_t level : level_tris) {
					levels += " " + itos(level);
				}
				print_line(vformat("[GARDEN_VGEO_TREE] tris=%d verts=%d clusters=%d roots=%d root_tris=%d size=%.3f top_error=%.4f levels:%s", tris, job->src_verts.size(), job->dag.clusters.size(), job->dag.root_count, root_tris, job->surface.aabb.size.length(), top_error, levels));
			}
		}
		if (job->built && !has_steps) {
			job->packed.key = _get_content_key(job->packed);
		}
		job->surface = RenderingServerTypes::SurfaceData();
		job->src_verts.reset();
		job->src_indices.reset();
		job->dag.clusters.reset();
		pool->dag_build_usec.fetch_add(OS::get_singleton()->get_ticks_usec() - start_usec, std::memory_order_relaxed);
	}
	MutexLock alock(pool->async_mutex);
	if (!pool->shutting_down.load(std::memory_order_acquire)) {
		pool->completed_jobs.push_back(job);
		pool->has_completed.store(true, std::memory_order_release);
	}
}

void VisbufGeometryPool::_start_job_locked(AsyncBuildJob *p_job) {
	p_job->in_flight_index = in_flight_jobs.size();
	in_flight_jobs.push_back(p_job);
	p_job->task_id = WorkerThreadPool::get_singleton()->add_native_task(&_async_build_worker, p_job, false, "VisbufClusterDagBuild");
	if (GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_trees_before_pipelines")) {
		WorkerThreadPool::get_singleton()->move_task_to_front(p_job->task_id);
	}
}

void VisbufGeometryPool::name_mesh(RID p_mesh_rid, const String &p_mesh_path) {
	if (!has_nameless.load(std::memory_order_acquire) || p_mesh_path.is_empty()) {
		return;
	}
	const VisbufTreePackEntry *saved_tree = tree_pack->find(p_mesh_path);
	const VisbufStepsPackEntry *saved_steps = tree_pack->find_steps(p_mesh_path);
	MutexLock alock(async_mutex);
	for (uint32_t i = nameless_jobs.size(); i > 0u; i--) {
		AsyncBuildJob *job = nameless_jobs[i - 1u];
		if (job->mesh_rid == p_mesh_rid) {
			nameless_jobs.remove_at_unordered(i - 1u);
			job->saved_tree = saved_tree;
			job->saved_steps = saved_steps;
			_start_job_locked(job);
		}
	}
	has_nameless.store(!nameless_jobs.is_empty(), std::memory_order_release);
}

uint32_t VisbufGeometryPool::reserve_token() {
	const uint32_t token = next_job_token.fetch_add(1u, std::memory_order_relaxed);
	return token != 0u ? token : next_job_token.fetch_add(1u, std::memory_order_relaxed);
}

bool VisbufGeometryPool::enqueue_surface_async(const RenderingServerTypes::SurfaceData &p_surface, RID p_mesh_rid, uint32_t p_surface_index, const String &p_mesh_path, const AABB &p_mesh_aabb, uint32_t p_token) {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (!wtp || shutting_down.load(std::memory_order_acquire)) {
		return false;
	}
	if (p_surface.primitive != RSE::PRIMITIVE_TRIANGLES || p_surface.vertex_count < 3 || p_surface.vertex_data.is_empty()) {
		return false;
	}
	if (p_surface.format & (RSE::ARRAY_FLAG_USE_2D_VERTICES | RSE::ARRAY_FLAG_USE_DYNAMIC_UPDATE | RSE::ARRAY_FORMAT_BONES | RSE::ARRAY_FORMAT_WEIGHTS)) {
		return false;
	}
	AsyncBuildJob *job = memnew(AsyncBuildJob);
	job->pool = this;
	job->mesh_rid = p_mesh_rid;
	job->token = p_token;
	job->surface = p_surface;
	job->mesh_aabb = p_surface.whole_mesh_aabb.has_surface() ? p_surface.whole_mesh_aabb : p_mesh_aabb;
	job->surface_index = p_surface_index;
	job->mesh_path = p_mesh_path;
	job->vertex_count = p_surface.vertex_count;
	job->saved_tree = tree_pack ? tree_pack->find(p_mesh_path) : nullptr;
	job->saved_steps = tree_pack ? tree_pack->find_steps(p_mesh_path) : nullptr;
	MutexLock alock(async_mutex);
	if (tree_pack && p_mesh_path.is_empty()) {
		job->since_usec = OS::get_singleton()->get_ticks_usec();
		nameless_jobs.push_back(job);
		has_nameless.store(true, std::memory_order_release);
	} else {
		_start_job_locked(job);
	}
	return true;
}

bool VisbufGeometryPool::spreads_new_trees() {
	return GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_spread_new_trees");
}

void VisbufGeometryPool::_free_leftovers_task(void *p_pool) {
	Leftovers &left = static_cast<VisbufGeometryPool *>(p_pool)->leftovers_in_work;
	for (AsyncBuildJob *job : left.jobs) {
		memdelete(job);
	}
	left = Leftovers();
}

void VisbufGeometryPool::_drop_job(AsyncBuildJob *p_job) {
	if (spreads_new_trees()) {
		leftovers.jobs.push_back(p_job);
	} else {
		memdelete(p_job);
	}
}

void VisbufGeometryPool::_free_leftovers() {
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (leftovers_task != WorkerThreadPool::INVALID_TASK_ID) {
		if (!wtp->is_task_completed(leftovers_task)) {
			return;
		}
		wtp->wait_for_task_completion(leftovers_task);
		leftovers_task = WorkerThreadPool::INVALID_TASK_ID;
	}
	if (leftovers.jobs.is_empty() && leftovers.uploads.is_empty() && leftovers.steps.is_empty()) {
		return;
	}
	leftovers_in_work = std::move(leftovers);
	leftovers = Leftovers();
	leftovers_task = wtp->add_native_task(&VisbufGeometryPool::_free_leftovers_task, this, true, SNAME("FreeClusterBuildData"));
}

void VisbufGeometryPool::_finish_job(AsyncBuildJob *p_job, const CommitTarget &p_target) {
	static constexpr uint64_t MAX_WAITING_BYTES = 536870912u;
	if (!p_target.is_token_valid(p_target.userdata, p_job->mesh_rid, p_job->token)) {
		_drop_job(p_job);
		return;
	}
	uint32_t offset = 0;
	uint32_t count = 0;
	if (p_job->built && p_job->packed.get_meshlet_count() > 0u) {
		bool has_room = false;
		{
			MutexLock lock(pool_mutex);
			has_room = _commit_job_locked(*p_job, offset, count);
		}
		const uint64_t bytes = p_job->packed.get_bytes();
		if (!has_room && waiting_bytes + bytes <= MAX_WAITING_BYTES) {
			waiting_bytes += bytes;
			waiting_tokens.insert(p_job->token);
			waiting_jobs.push_back(p_job);
			return;
		}
		dropped_surfaces += uint32_t(!has_room);
	}
	if (!p_target.commit(p_target.userdata, p_job->mesh_rid, p_job->token, offset, count) && count > 0u) {
		unregister_surface(offset, count, nullptr);
	}
	_drop_job(p_job);
}

uint64_t VisbufGeometryPool::_retry_waiting_jobs(const CommitTarget &p_target, uint64_t p_byte_budget) {
	static constexpr uint32_t LOOKS_PER_PICTURE = 64u;
	if (waiting_jobs.is_empty()) {
		return 0;
	}
	uint64_t room = 0;
	{
		MutexLock lock(pool_mutex);
		const uint64_t used = get_used_bytes();
		room = _get_limit_bytes() > used ? _get_limit_bytes() - used : 0u;
	}
	uint64_t taken_bytes = 0;
	const uint32_t looks = MIN(waiting_jobs.size(), LOOKS_PER_PICTURE);
	for (uint32_t i = 0; i < looks && taken_bytes < p_byte_budget; i++) {
		waiting_at = waiting_at < waiting_jobs.size() ? waiting_at : 0u;
		AsyncBuildJob *job = waiting_jobs[waiting_at];
		bool held = false;
		{
			MutexLock lock(pool_mutex);
			held = ranges_by_content.has(job->packed.key);
		}
		const uint64_t bytes = job->packed.get_bytes();
		if (!held && taken_bytes + bytes > room && p_target.is_token_valid(p_target.userdata, job->mesh_rid, job->token)) {
			waiting_at++;
			continue;
		}
		waiting_jobs.remove_at_unordered(waiting_at);
		waiting_tokens.erase(job->token);
		waiting_bytes -= bytes;
		taken_bytes += held ? 0u : bytes;
		_finish_job(job, p_target);
	}
	return taken_bytes;
}

bool VisbufGeometryPool::_lock_jobs_unless_busy(uint32_t &r_misses) {
	static constexpr uint32_t MOST_MISSES = 4u;
	if (r_misses >= MOST_MISSES) {
		async_mutex.lock();
	} else if (!async_mutex.try_lock()) {
		r_misses++;
		return false;
	}
	r_misses = 0;
	return true;
}

void VisbufGeometryPool::drain_completed_builds(const CommitTarget &p_target) {
	ERR_FAIL_COND(p_target.is_token_valid == nullptr || p_target.commit == nullptr);
	if (has_nameless.load(std::memory_order_acquire) && _lock_jobs_unless_busy(naming_misses)) {
		static constexpr uint64_t LONGEST_WAIT_USEC = 100000u;
		const uint64_t now_usec = OS::get_singleton()->get_ticks_usec();
		for (uint32_t i = nameless_jobs.size(); i > 0u; i--) {
			AsyncBuildJob *job = nameless_jobs[i - 1u];
			if (now_usec >= job->since_usec + LONGEST_WAIT_USEC) {
				nameless_jobs.remove_at_unordered(i - 1u);
				_start_job_locked(job);
			}
		}
		has_nameless.store(!nameless_jobs.is_empty(), std::memory_order_release);
		async_mutex.unlock();
	}
	const uint64_t now_usec = OS::get_singleton()->get_ticks_usec();
	const bool spreads = spreads_new_trees();
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	if (spreads && frame == last_drain_frame) {
		return;
	}
	last_drain_frame = frame;
	const uint64_t elapsed_usec = spreads ? get_spread_usec(now_usec - last_drain_usec, usual_usec) : now_usec - last_drain_usec;
	usual_usec = elapsed_usec;
	_free_leftovers();
	const bool any_completed = has_completed.load(std::memory_order_acquire);
	if (!any_completed && waiting_jobs.is_empty()) {
		last_drain_usec = now_usec;
		return;
	}
	static constexpr uint64_t UPLOAD_BYTES_PER_USEC = 512u;
	static constexpr uint64_t MIN_UPLOAD_BYTES = 1048576u;
	static constexpr uint64_t MAX_UPLOAD_BYTES = 33554432u;
	static constexpr uint64_t USEC_PER_JOB = 32u;
	static constexpr uint64_t MIN_JOBS = 32u;
	static constexpr uint64_t MIN_JOBS_SPREAD = 8u;
	static constexpr uint64_t MAX_JOBS = 1024u;
	static constexpr float PART_OF_PICTURE = 0.125f;
	const uint64_t byte_budget = CLAMP(elapsed_usec * UPLOAD_BYTES_PER_USEC, MIN_UPLOAD_BYTES, MAX_UPLOAD_BYTES);
	const uint64_t job_budget = spreads ? CLAMP(uint64_t(elapsed_usec * PART_OF_PICTURE / usec_per_job), MIN_JOBS_SPREAD, MAX_JOBS) : CLAMP(elapsed_usec / USEC_PER_JOB, MIN_JOBS, MAX_JOBS);
	const uint64_t previous_drain_usec = last_drain_usec;
	last_drain_usec = now_usec;
	uint64_t batch_bytes = _retry_waiting_jobs(p_target, byte_budget);
	if (!any_completed) {
		return;
	}
	WorkerThreadPool *wtp = WorkerThreadPool::get_singleton();
	if (!_lock_jobs_unless_busy(drain_misses)) {
		if (batch_bytes == 0) {
			last_drain_usec = previous_drain_usec;
		}
		return;
	}
	LocalVector<AsyncBuildJob *> batch;
	{
		uint32_t kept = 0;
		for (AsyncBuildJob *job : completed_jobs) {
			if (batch_bytes >= byte_budget || batch.size() >= job_budget || (wtp && job->task_id != WorkerThreadPool::INVALID_TASK_ID && !wtp->is_task_completed(job->task_id))) {
				completed_jobs[kept++] = job;
				continue;
			}
			batch.push_back(job);
			batch_bytes += job->packed.get_bytes();
			if (job->in_flight_index < in_flight_jobs.size() && in_flight_jobs[job->in_flight_index] == job) {
				in_flight_jobs[in_flight_jobs.size() - 1]->in_flight_index = job->in_flight_index;
				in_flight_jobs.remove_at_unordered(job->in_flight_index);
			}
		}
		completed_jobs.resize(kept);
		if (completed_jobs.is_empty()) {
			has_completed.store(false, std::memory_order_release);
		}
		async_mutex.unlock();
	}
	const uint64_t batch_from_usec = OS::get_singleton()->get_ticks_usec();
	for (uint32_t i = 0; i < batch.size(); i++) {
		AsyncBuildJob *job = batch[i];
		if (wtp && job->task_id != WorkerThreadPool::INVALID_TASK_ID) {
			wtp->wait_for_task_completion(job->task_id);
			job->task_id = WorkerThreadPool::INVALID_TASK_ID;
		}
		_finish_job(job, p_target);
	}
	if (!batch.is_empty()) {
		const float batch_usec_per_job = float(OS::get_singleton()->get_ticks_usec() - batch_from_usec) / batch.size();
		usec_per_job = MAX(Math::lerp(usec_per_job, batch_usec_per_job, 0.25f), 0.5f);
	}
}

void VisbufGeometryPool::unregister_surface(uint32_t p_meshlet_offset, uint32_t p_meshlet_count, void *p_surface) {
	if (p_meshlet_count == 0) {
		return;
	}
	MutexLock lock(pool_mutex);
	SurfaceRange *found = surface_ranges.getptr(p_meshlet_offset);
	ERR_FAIL_NULL(found);
	if (found->tree != VisbufStepChooser::NO_TREE) {
		LocalVector<StepUser> &users = step_trees[found->tree].users;
		for (uint32_t i = 0; i < users.size(); i++) {
			if (users[i].surface == p_surface) {
				users.remove_at_unordered(i);
				break;
			}
		}
	}
	if (found->users > 1u) {
		found->users--;
		shared_surfaces--;
		return;
	}
	const SurfaceRange range = *found;
	ranges_by_content.erase(range.key);
	_give_back_locked(range);
	surface_ranges.erase(p_meshlet_offset);
	if (range.tree != VisbufStepChooser::NO_TREE) {
		_leave_step_tree_locked(range);
	}
}

bool VisbufGeometryPool::get_surface_sphere(uint32_t p_meshlet_offset, float r_sphere[4]) const {
	MutexLock lock(pool_mutex);
	const SurfaceRange *range = surface_ranges.getptr(p_meshlet_offset);
	if (range == nullptr) {
		return false;
	}
	memcpy(r_sphere, range->sphere, sizeof(range->sphere));
	return true;
}

bool VisbufGeometryPool::_make_buffer_room_locked(uint32_t p_vertex_end, uint32_t p_triangle_end, uint32_t p_meshlet_end) {
	const auto start_bytes = [](const String &p_part, uint64_t p_share) {
		const uint64_t part_mb = uint64_t(MAX(int(GLOBAL_GET("rendering/occlusion/visbuf_pool_start_" + p_part + "_mb")), 0));
		return part_mb > 0u ? part_mb << 20u : (uint64_t(MAX(int(GLOBAL_GET("rendering/occlusion/visbuf_pool_start_mb")), 0)) << 20u) * p_share / 100u;
	};
	static const uint64_t vertex_bytes = start_bytes("vertices", 64u);
	static const uint64_t triangle_bytes = start_bytes("triangles", 27u);
	static const uint64_t meshlet_bytes = start_bytes("clusters", 9u);
	const uint32_t vertex_start = MAX(41943040u / vertex_size, uint32_t(vertex_bytes / vertex_size));
	const uint32_t triangle_start = MAX(16777216u, uint32_t(triangle_bytes));
	const uint32_t meshlet_start = MAX(131072u, uint32_t(meshlet_bytes / meshlet_size));
	return ensure_gpu_buffer(vertex_buffer, gpu_vertex_capacity, p_vertex_end, vertex_size, vertex_start) &&
			ensure_gpu_buffer(triangle_buffer, gpu_tri_byte_capacity, p_triangle_end, sizeof(uint8_t), triangle_start) &&
			ensure_gpu_buffer(meshlet_buffer, gpu_meshlet_capacity, p_meshlet_end, meshlet_size, meshlet_start);
}

bool VisbufGeometryPool::flush_uploads() {
	if (!uploads_dirty.load(std::memory_order_acquire)) {
		return true;
	}
	MutexLock lock(pool_mutex);
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, false);
	uint32_t vertex_end = 0;
	uint32_t triangle_end = 0;
	uint32_t meshlet_end = 0;
	for (const PendingUpload &upload : pending_uploads) {
		vertex_end = MAX(vertex_end, upload.range.vertex_offset + upload.range.vertex_count);
		triangle_end = MAX(triangle_end, upload.range.triangle_offset + upload.range.triangle_bytes);
		meshlet_end = MAX(meshlet_end, upload.range.meshlet_offset + upload.range.meshlet_count);
	}
	const bool fits = _make_buffer_room_locked(vertex_end, triangle_end, meshlet_end);
	if (!fits) {
		ERR_PRINT_ONCE("The graphics card has no memory left for cluster geometry.");
		return false;
	}
	for (const PendingUpload &upload : pending_uploads) {
		const VisbufCompactGeometry::Packed &compact = upload.data.compact;
		const bool is_compact = !compact.meshlets.is_empty();
		const void *vertex_data = is_compact ? static_cast<const void *>(compact.vertex_words.ptr()) : upload.data.vertices.ptr();
		const void *triangle_data = is_compact ? static_cast<const void *>(compact.triangle_words.ptr()) : upload.data.triangle_bytes.ptr();
		const void *meshlet_data = is_compact ? static_cast<const void *>(compact.meshlets.ptr()) : upload.data.meshlets.ptr();
		rd->buffer_update(vertex_buffer, upload.range.vertex_offset * vertex_size, upload.range.vertex_count * vertex_size, vertex_data);
		rd->buffer_update(triangle_buffer, upload.range.triangle_offset, upload.range.triangle_bytes, triangle_data);
		rd->buffer_update(meshlet_buffer, upload.range.meshlet_offset * meshlet_size, upload.range.meshlet_count * meshlet_size, meshlet_data);
		flushed_bytes += uint64_t(upload.range.vertex_count) * vertex_size + upload.range.triangle_bytes + uint64_t(upload.range.meshlet_count) * meshlet_size;
	}
	if (spreads_new_trees()) {
		leftovers.uploads.push_back(std::move(pending_uploads));
		pending_uploads = LocalVector<PendingUpload>();
	} else {
		pending_uploads.clear();
	}
	uploads_dirty.store(false, std::memory_order_relaxed);
	return true;
}
