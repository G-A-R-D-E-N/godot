/**************************************************************************/
/*  baker_hlod_mega_chunks.cpp                                            */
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

#include "baker_hlod_mega_chunks.h"

#include "baker_hlod_mega_chunks_internal.h"
#include "garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace GardenBaker {
namespace {

using namespace hlod_mega_detail;

constexpr int64_t k_max_safe_vertices = INT32_MAX / k_attr_stride;

struct SurfaceBatchCtx {
	const std::vector<SurfaceJob> *jobs = nullptr;
	std::vector<SurfaceResult> *results = nullptr;
};

bool read_vec3f(const Dictionary &p_dict, const char *p_key, Vec3f &r_out) {
	if (!p_dict.has(p_key)) {
		return false;
	}
	const PackedFloat32Array arr = p_dict.get(p_key, PackedFloat32Array());
	if (arr.size() < 3) {
		return false;
	}
	if (!std::isfinite(arr[0]) || !std::isfinite(arr[1]) || !std::isfinite(arr[2])) {
		return false;
	}
	r_out = { arr[0], arr[1], arr[2] };
	return true;
}

bool valid_surface_counts(const SurfaceJob &p_job) {
	if (p_job.vertex_count < 0 || p_job.index_count < 0) {
		return false;
	}
	return int64_t(p_job.vertex_count) <= k_max_safe_vertices && int64_t(p_job.index_count) <= INT32_MAX / 4;
}

bool parse_surface_job(const Dictionary &p_src, const Dictionary &p_defaults, int32_t p_idx, SurfaceJob &r_job) {
	r_job.surface_index = int32_t(p_src.get("surface_index", p_idx));
	r_job.vertex_count = int32_t(p_src.get("vertex_count", 0));
	r_job.index_count = int32_t(p_src.get("index_count", 0));
	r_job.max_tris_per_chunk = std::max(k_min_chunk_tris, int32_t(p_src.get("max_tris_per_chunk", p_defaults.get("max_tris_per_chunk", k_default_chunk_tris))));
	r_job.billboard = bool(p_src.get("billboard", false));
	r_job.overlay = bool(p_src.get("overlay", false));
	r_job.compressed = bool(p_src.get("compressed", false));
	r_job.allow_special = bool(p_src.get("allow_special", p_defaults.get("allow_special", false)));
	r_job.pack_positions = bool(p_src.get("pack_positions", false));
	r_job.has_origin = read_vec3f(p_src, "origin", r_job.origin);
	r_job.has_page_origin = read_vec3f(p_src, "page_origin", r_job.page_origin);
	read_vec3f(p_src, "aabb_position", r_job.aabb_pos);
	read_vec3f(p_src, "aabb_size", r_job.aabb_size);
	r_job.vertex_data = p_src.get("vertex_data", PackedByteArray());
	r_job.attribute_data = p_src.get("attribute_data", PackedByteArray());
	r_job.index_data = p_src.get("index_data", PackedByteArray());
	r_job.materials_cull_back = p_src.has("materials_cull_back")
			? PackedByteArray(p_src.get("materials_cull_back", PackedByteArray()))
			: PackedByteArray(p_defaults.get("materials_cull_back", PackedByteArray()));
	r_job.has_dag = bool(p_src.get("build_dag", false));
	r_job.dag_group_size = std::max(2, int32_t(p_src.get("dag_group_size", k_default_group_size)));
	r_job.dag_simplified_groups = p_src.get("dag_simplified_groups", Array());
	return valid_surface_counts(r_job);
}

void surface_worker(void *p_userdata, uint32_t p_index) {
	auto *ctx = static_cast<SurfaceBatchCtx *>(p_userdata);
	process_surface_job((*ctx->jobs)[p_index], (*ctx->results)[p_index]);
}

bool can_dispatch_parallel(WorkerThreadPool *p_pool, int64_t p_count, int p_max_threads) {
	if (p_count <= 1 || p_max_threads == 1 || !p_pool || p_pool->get_thread_count() <= 1) {
		return false;
	}
	return p_pool->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			p_pool->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

int dispatch_surface_jobs(SurfaceBatchCtx &r_ctx, int p_max_threads) {
	const int64_t count = int64_t(r_ctx.jobs->size());
	if (count <= 0) {
		return 0;
	}
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (!can_dispatch_parallel(pool, count, p_max_threads)) {
		for (int64_t i = 0; i < count; i++) {
			surface_worker(&r_ctx, uint32_t(i));
		}
		return 1;
	}
	const int cap = std::max(1, std::min(int(count), pool->get_thread_count()));
	const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(
			&surface_worker, &r_ctx, int(count), tasks, true, "GardenBakerHlodMegaChunks");
	pool->wait_for_group_task_completion(gid);
	return tasks;
}

bool copy_vec_to_byte_array(const uint8_t *p_src, int64_t p_bytes, PackedByteArray &r_out) {
	if (r_out.resize(p_bytes) != OK) {
		return false;
	}
	if (p_bytes > 0) {
		std::memcpy(r_out.ptrw(), p_src, size_t(p_bytes));
	}
	return true;
}

bool copy_i32_vec(const std::vector<int32_t> &p_src, PackedInt32Array &r_out) {
	const int64_t n = int64_t(p_src.size());
	if (r_out.resize(n) != OK) {
		return false;
	}
	if (n > 0) {
		std::memcpy(r_out.ptrw(), p_src.data(), size_t(n) * sizeof(int32_t));
	}
	return true;
}

Dictionary pack_dag_node(const ClusterNode &p_n) {
	Dictionary d;
	d["id"] = p_n.id;
	d["group_id"] = p_n.group_id;
	d["parent_group_id"] = p_n.parent_group_id;
	d["center_x"] = p_n.center.x;
	d["center_y"] = p_n.center.y;
	d["center_z"] = p_n.center.z;
	d["radius"] = p_n.radius;
	d["parent_center_x"] = p_n.parent_center.x;
	d["parent_center_y"] = p_n.parent_center.y;
	d["parent_center_z"] = p_n.parent_center.z;
	d["parent_radius"] = p_n.parent_radius;
	d["self_error"] = p_n.self_error;
	d["parent_error"] = p_n.parent_error;
	d["cone_axis_x"] = p_n.cone_axis.x;
	d["cone_axis_y"] = p_n.cone_axis.y;
	d["cone_axis_z"] = p_n.cone_axis.z;
	d["cone_cutoff"] = p_n.cone_cutoff;
	d["first_index"] = p_n.first_index;
	d["triangle_count"] = p_n.triangle_count;
	return d;
}

Array pack_dag_nodes_array(const std::vector<ClusterNode> &p_nodes) {
	Array arr;
	if (arr.resize(int64_t(p_nodes.size())) != OK) {
		return Array();
	}
	for (size_t i = 0; i < p_nodes.size(); i++) {
		arr[int64_t(i)] = pack_dag_node(p_nodes[i]);
	}
	return arr;
}

bool pack_chunks_arrays(const std::vector<MegaChunk> &p_chunks, Dictionary &r_out) {
	const int64_t n = int64_t(p_chunks.size());
	PackedFloat32Array mins, maxs, cones, errs;
	PackedInt32Array ranges;
	if (mins.resize(n * 3) != OK || maxs.resize(n * 3) != OK || ranges.resize(n * 2) != OK ||
			cones.resize(n * 4) != OK || errs.resize(n * 2) != OK) {
		return false;
	}
	for (int64_t i = 0; i < n; i++) {
		const MegaChunk &c = p_chunks[size_t(i)];
		mins.ptrw()[i * 3] = c.bounds.min_x;
		mins.ptrw()[i * 3 + 1] = c.bounds.min_y;
		mins.ptrw()[i * 3 + 2] = c.bounds.min_z;
		maxs.ptrw()[i * 3] = c.bounds.max_x;
		maxs.ptrw()[i * 3 + 1] = c.bounds.max_y;
		maxs.ptrw()[i * 3 + 2] = c.bounds.max_z;
		ranges.ptrw()[i * 2] = c.first_index;
		ranges.ptrw()[i * 2 + 1] = c.index_count;
		cones.ptrw()[i * 4] = c.cone.x;
		cones.ptrw()[i * 4 + 1] = c.cone.y;
		cones.ptrw()[i * 4 + 2] = c.cone.z;
		cones.ptrw()[i * 4 + 3] = c.cone.cutoff;
		errs.ptrw()[i * 2] = c.self_error;
		errs.ptrw()[i * 2 + 1] = c.parent_error;
	}
	r_out["chunk_count"] = n;
	r_out["chunk_bounds_min"] = mins;
	r_out["chunk_bounds_max"] = maxs;
	r_out["chunk_ranges"] = ranges;
	r_out["chunk_cones"] = cones;
	r_out["chunk_errors"] = errs;
	return true;
}

bool pack_prepacked_outputs(const SurfaceResult &p_res, Dictionary &r_out) {
	r_out["prepacked_ok"] = p_res.prepacked.ok;
	if (!p_res.prepacked.ok) {
		return true;
	}
	PackedByteArray norm_b, angle_b, attr_b;
	PackedInt32Array angle_i;
	const size_t vc = p_res.prepacked.angles.size();
	if (!copy_vec_to_byte_array(p_res.prepacked.normals.data(), int64_t(p_res.prepacked.normals.size()), norm_b) ||
			!copy_vec_to_byte_array(p_res.prepacked.attributes.data(), int64_t(p_res.prepacked.attributes.size()), attr_b) ||
			angle_b.resize(int64_t(vc) * 2) != OK || angle_i.resize(int64_t(vc)) != OK) {
		return false;
	}
	for (size_t v = 0; v < vc; v++) {
		write_u16_le(angle_b.ptrw() + v * 2, p_res.prepacked.angles[v]);
		angle_i.ptrw()[int64_t(v)] = int32_t(p_res.prepacked.angles[v]);
	}
	r_out["prepacked_normals"] = norm_b;
	r_out["prepacked_angles"] = angle_i;
	r_out["prepacked_angles_bytes"] = angle_b;
	r_out["prepacked_attributes"] = attr_b;
	return true;
}

bool pack_source_indices(const std::vector<int32_t> &p_indices, Dictionary &r_out) {
	PackedInt32Array idx_arr;
	PackedByteArray idx_bytes;
	if (!copy_i32_vec(p_indices, idx_arr) || idx_bytes.resize(int64_t(p_indices.size()) * 4) != OK) {
		return false;
	}
	for (size_t i = 0; i < p_indices.size(); i++) {
		write_i32_le(idx_bytes.ptrw() + i * 4, p_indices[i]);
	}
	r_out["source_indices"] = idx_arr;
	r_out["source_index_bytes"] = idx_bytes;
	return true;
}

bool pack_bounds_and_buckets(const SurfaceResult &p_res, Dictionary &r_out) {
	if (p_res.has_bucket_counts) {
		PackedInt32Array bc;
		if (bc.resize(7) != OK) {
			return false;
		}
		std::memcpy(bc.ptrw(), p_res.bucket_counts, 7 * sizeof(int32_t));
		r_out["bucket_counts"] = bc;
	}
	if (!p_res.has_local_bounds) {
		return true;
	}
	PackedFloat32Array lb;
	if (lb.resize(6) != OK) {
		return false;
	}
	const Aabb3f &b = p_res.local_bounds;
	float vals[6] = { b.min_x, b.min_y, b.min_z, b.max_x, b.max_y, b.max_z };
	std::memcpy(lb.ptrw(), vals, sizeof(vals));
	r_out["has_local_bounds"] = true;
	r_out["local_bounds"] = lb;
	return true;
}

bool pack_optional_surface_fields(const SurfaceResult &p_res, Dictionary &r_out) {
	if (!pack_bounds_and_buckets(p_res, r_out)) {
		return false;
	}
	r_out["compressed_positions_ok"] = p_res.compressed_positions_ok;
	if (p_res.compressed_positions_ok) {
		PackedByteArray pos_b;
		if (!copy_vec_to_byte_array(p_res.compressed_positions.data(), int64_t(p_res.compressed_positions.size()), pos_b)) {
			return false;
		}
		r_out["compressed_positions"] = pos_b;
	}
	if (!p_res.has_dag) {
		return true;
	}
	PackedInt32Array dag_idx;
	if (!copy_i32_vec(p_res.dag_indices, dag_idx)) {
		return false;
	}
	r_out["dag_all_indices"] = dag_idx;
	r_out["dag_nodes"] = pack_dag_nodes_array(p_res.dag_nodes);
	return true;
}

Dictionary pack_surface_result(const SurfaceResult &p_res) {
	Dictionary out;
	out["surface_index"] = p_res.surface_index;
	out["skipped"] = p_res.skipped;
	out["index_16"] = false;
	if (!p_res.ok || p_res.skipped) {
		out["ok"] = p_res.ok;
		out["error_message"] = p_res.error_message;
		return out;
	}
	out["total_leaf_indices"] = p_res.total_leaf_indices;
	if (!pack_source_indices(p_res.source_indices, out) || !pack_chunks_arrays(p_res.chunks, out) ||
			!pack_prepacked_outputs(p_res, out) || !pack_optional_surface_fields(p_res, out)) {
		out["ok"] = false;
		out["error_message"] = "output allocation failed";
		return out;
	}
	out["ok"] = true;
	return out;
}

bool parse_dag_leaves(const Array &p_leaves_in, std::vector<ClusterNode> &r_leaves) {
	r_leaves.reserve(size_t(p_leaves_in.size()));
	for (int i = 0; i < p_leaves_in.size(); i++) {
		const Dictionary d = p_leaves_in[i];
		ClusterNode n;
		n.center = { double(d.get("center_x", 0.0)), double(d.get("center_y", 0.0)), double(d.get("center_z", 0.0)) };
		n.radius = double(d.get("radius", 0.0));
		n.cone_axis = { double(d.get("cone_axis_x", 0.0)), double(d.get("cone_axis_y", 1.0)), double(d.get("cone_axis_z", 0.0)) };
		n.cone_cutoff = double(d.get("cone_cutoff", 1.0));
		n.first_index = int32_t(d.get("first_index", 0));
		n.triangle_count = int32_t(d.get("triangle_count", 0));
		r_leaves.push_back(n);
	}
	return true;
}

Dictionary pack_dag_output(const DagOutput &p_res) {
	Dictionary out;
	out["ok"] = p_res.ok;
	if (!p_res.ok) {
		out["error_message"] = p_res.error_message;
		return out;
	}
	PackedInt32Array all_idx;
	if (!copy_i32_vec(p_res.all_indices, all_idx)) {
		out["ok"] = false;
		out["error_message"] = "DAG output allocation failed";
		return out;
	}
	out["all_indices"] = all_idx;
	out["node_count"] = int64_t(p_res.nodes.size());
	out["nodes"] = pack_dag_nodes_array(p_res.nodes);
	return out;
}

Dictionary run_standalone_dag(const Dictionary &p_dag_spec) {
	const PackedFloat32Array pos = p_dag_spec.get("positions", PackedFloat32Array());
	const PackedInt32Array leaf_idx = p_dag_spec.get("leaf_indices", PackedInt32Array());
	if ((pos.size() % 3) != 0) {
		Dictionary out;
		out["ok"] = false;
		out["error_message"] = "DAG positions length must be divisible by 3";
		return out;
	}
	DagInput in;
	in.positions = pos.ptr();
	in.vertex_count = int32_t(pos.size() / 3);
	in.leaf_indices = leaf_idx.ptr();
	in.leaf_index_count = int32_t(leaf_idx.size());
	in.group_size = std::max(2, int32_t(p_dag_spec.get("group_size", k_default_group_size)));
	parse_dag_leaves(p_dag_spec.get("leaves", Array()), in.leaves);
	const Array simp_groups = p_dag_spec.get("simplified_groups", Array());
	for (int i = 0; i < simp_groups.size(); i++) {
		const PackedInt32Array g = simp_groups[i];
		in.simplified_groups.emplace_back(g.ptr(), g.ptr() + g.size());
	}
	return pack_dag_output(build_two_level_dag(in));
}

int run_surface_batch(const Array &p_surfaces, const Dictionary &p_spec, std::vector<SurfaceResult> &r_results) {
	const size_t count = size_t(p_surfaces.size());
	r_results.assign(count, SurfaceResult{});
	std::vector<SurfaceJob> runnable;
	std::vector<size_t> map_back;
	runnable.reserve(count);
	for (size_t i = 0; i < count; i++) {
		SurfaceJob job;
		if (parse_surface_job(Dictionary(p_surfaces[int64_t(i)]), p_spec, int32_t(i), job)) {
			runnable.push_back(std::move(job));
			map_back.push_back(i);
		} else {
			r_results[i].surface_index = job.surface_index;
			r_results[i].error_message = "invalid surface vertex/index counts";
		}
	}
	std::vector<SurfaceResult> runnable_res(runnable.size());
	SurfaceBatchCtx ctx{ &runnable, &runnable_res };
	const int threads_used = dispatch_surface_jobs(ctx, int(p_spec.get("max_threads", 0)));
	for (size_t k = 0; k < map_back.size(); k++) {
		r_results[map_back[k]] = std::move(runnable_res[k]);
	}
	return threads_used;
}

} // namespace

Dictionary build_hlod_mega_chunks_v1(const Dictionary &p_spec) {
	Dictionary out;
	const Array surfaces_in = p_spec.get("surfaces", Array());
	const int64_t count = surfaces_in.size();
	std::vector<SurfaceResult> results;
	const int threads_used = run_surface_batch(surfaces_in, p_spec, results);
	Array res_arr;
	if (res_arr.resize(count) != OK) {
		out["ok"] = false;
		out["error_message"] = "results allocation failed";
		return out;
	}
	for (int64_t i = 0; i < count; i++) {
		res_arr[i] = pack_surface_result(results[size_t(i)]);
	}
	out["ok"] = true;
	out["surface_count"] = count;
	out["thread_count_used"] = threads_used;
	out["results"] = res_arr;
	if (p_spec.has("dag")) {
		out["dag"] = run_standalone_dag(Dictionary(p_spec.get("dag", Dictionary())));
	}
	return out;
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::build_hlod_mega_chunks_v1(const Dictionary &p_spec) {
	return GardenBaker::build_hlod_mega_chunks_v1(p_spec);
}
