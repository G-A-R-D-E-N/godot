/**************************************************************************/
/*  baker_hair_skin.cpp                                                   */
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

#include "baker_hair_skin.h"

#include "baker_hair_skin_internal.h"
#include "garden_texture_baker.h"

#include "core/object/worker_thread_pool.h"
#include "core/variant/variant.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace GardenBaker {
namespace {

using hair_skin_detail::build_spatial_hash;
using hair_skin_detail::ClosestHit;
using hair_skin_detail::expand_bounds;
using hair_skin_detail::HairSkinGrid;
using hair_skin_detail::k_chunk_size;
using hair_skin_detail::k_default_cell_size;
using hair_skin_detail::k_default_reach;
using hair_skin_detail::k_degenerate_cross_sq;
using hair_skin_detail::query_single_point;
using hair_skin_detail::QueryProbe;
using hair_skin_detail::read_pos;
using hair_skin_detail::SkinTri;
using hair_skin_detail::vec3_cross;
using hair_skin_detail::vec3_is_finite;
using hair_skin_detail::vec3_len_sq;
using hair_skin_detail::vec3_sub;
using hair_skin_detail::Vec3d;

struct HairSkinSpec {
	PackedFloat32Array positions;
	PackedInt32Array indices;
	PackedFloat32Array queries;
	double reach = k_default_reach;
	double cell_size = k_default_cell_size;
	int max_threads = 0;
};

struct HairSkinOutputs {
	PackedInt32Array tri_indices;
	PackedFloat32Array nearest_positions;
	PackedFloat32Array distances;
	PackedFloat32Array barycentrics;
	int32_t *tri_ptr = nullptr;
	float *nearest_ptr = nullptr;
	float *dist_ptr = nullptr;
	float *bary_ptr = nullptr;
};

struct QueryTaskContext {
	const HairSkinGrid *grid = nullptr;
	const float *queries = nullptr;
	int64_t query_count = 0;
	double reach = 0.0;
	HairSkinOutputs *outputs = nullptr;
};

bool is_numeric_variant(const Variant &p_val) {
	const Variant::Type t = p_val.get_type();
	return t == Variant::FLOAT || t == Variant::INT;
}

bool parse_numeric_opt(const Dictionary &p_spec, const char *p_key, double &r_out) {
	if (!p_spec.has(p_key)) {
		return true;
	}
	const Variant val = p_spec.get(p_key, Variant());
	if (!is_numeric_variant(val)) {
		return false;
	}
	r_out = double(val);
	return true;
}

bool valid_array_sizes(const HairSkinSpec &p_spec) {
	if (p_spec.positions.size() < 9 || (p_spec.positions.size() % 3) != 0) {
		return false;
	}
	if (p_spec.indices.size() < 3 || (p_spec.indices.size() % 3) != 0) {
		return false;
	}
	return (p_spec.queries.size() % 3) == 0;
}

bool parse_spec_arrays(const Dictionary &p_spec, HairSkinSpec &r_spec) {
	if (!p_spec.has("positions") || !p_spec.has("indices") || !p_spec.has("queries")) {
		return false;
	}
	const Variant pos_var = p_spec.get("positions", Variant());
	const Variant idx_var = p_spec.get("indices", Variant());
	const Variant qry_var = p_spec.get("queries", Variant());
	if (pos_var.get_type() != Variant::PACKED_FLOAT32_ARRAY ||
			idx_var.get_type() != Variant::PACKED_INT32_ARRAY ||
			qry_var.get_type() != Variant::PACKED_FLOAT32_ARRAY) {
		return false;
	}
	r_spec.positions = pos_var;
	r_spec.indices = idx_var;
	r_spec.queries = qry_var;
	return valid_array_sizes(r_spec);
}

bool parse_spec(const Dictionary &p_spec, HairSkinSpec &r_spec) {
	if (!parse_spec_arrays(p_spec, r_spec)) {
		return false;
	}
	if (!parse_numeric_opt(p_spec, "reach", r_spec.reach) ||
			!parse_numeric_opt(p_spec, "cell_size", r_spec.cell_size)) {
		return false;
	}
	r_spec.max_threads = int(p_spec.get("max_threads", 0));
	if (!std::isfinite(r_spec.reach) || r_spec.reach < 0.0) {
		return false;
	}
	return std::isfinite(r_spec.cell_size) && r_spec.cell_size > 0.0;
}

bool valid_tri_indices(int32_t p_i0, int32_t p_i1, int32_t p_i2, int64_t p_vert_count) {
	return p_i0 >= 0 && p_i1 >= 0 && p_i2 >= 0 &&
			p_i0 < p_vert_count && p_i1 < p_vert_count && p_i2 < p_vert_count;
}

void append_if_valid_triangle(const Vec3d &p_a, const Vec3d &p_b, const Vec3d &p_c, int32_t p_orig_index, HairSkinGrid &r_grid) {
	if (!vec3_is_finite(p_a) || !vec3_is_finite(p_b) || !vec3_is_finite(p_c)) {
		return;
	}
	const double cross_sq = vec3_len_sq(vec3_cross(vec3_sub(p_b, p_a), vec3_sub(p_c, p_a)));
	if (!(cross_sq > k_degenerate_cross_sq)) {
		return;
	}
	expand_bounds(p_a, r_grid.mesh_min, r_grid.mesh_max);
	expand_bounds(p_b, r_grid.mesh_min, r_grid.mesh_max);
	expand_bounds(p_c, r_grid.mesh_min, r_grid.mesh_max);
	r_grid.tris.push_back(SkinTri{ p_a, p_b, p_c, p_orig_index });
}

bool extract_triangles(const HairSkinSpec &p_spec, HairSkinGrid &r_grid) {
	const int64_t vert_count = p_spec.positions.size() / 3;
	const int64_t tri_count = p_spec.indices.size() / 3;
	const float *pos_ptr = p_spec.positions.ptr();
	const int32_t *idx_ptr = p_spec.indices.ptr();

	r_grid.cell_size = p_spec.cell_size;
	r_grid.inv_cell = 1.0 / p_spec.cell_size;
	if (!std::isfinite(r_grid.inv_cell) || r_grid.inv_cell <= 0.0) {
		return false;
	}
	r_grid.tris.reserve(size_t(tri_count));
	for (int64_t t = 0; t < tri_count; t++) {
		const int32_t i0 = idx_ptr[t * 3 + 0];
		const int32_t i1 = idx_ptr[t * 3 + 1];
		const int32_t i2 = idx_ptr[t * 3 + 2];
		if (!valid_tri_indices(i0, i1, i2, vert_count)) {
			return false;
		}
		append_if_valid_triangle(read_pos(pos_ptr, i0), read_pos(pos_ptr, i1), read_pos(pos_ptr, i2), int32_t(t), r_grid);
	}
	return true;
}

void write_query_output(const QueryTaskContext &p_ctx, int64_t p_index, const ClosestHit &p_hit) {
	HairSkinOutputs *out = p_ctx.outputs;
	const int64_t v_base = p_index * 3;
	if (!p_hit.found) {
		out->tri_ptr[p_index] = -1;
		out->dist_ptr[p_index] = float(p_ctx.reach);
		out->nearest_ptr[v_base + 0] = 0.0f;
		out->nearest_ptr[v_base + 1] = 0.0f;
		out->nearest_ptr[v_base + 2] = 0.0f;
		out->bary_ptr[v_base + 0] = 0.0f;
		out->bary_ptr[v_base + 1] = 0.0f;
		out->bary_ptr[v_base + 2] = 0.0f;
		return;
	}
	out->tri_ptr[p_index] = p_hit.tri_index;
	out->dist_ptr[p_index] = float(std::sqrt(p_hit.dist_sq));
	out->nearest_ptr[v_base + 0] = float(p_hit.point.x);
	out->nearest_ptr[v_base + 1] = float(p_hit.point.y);
	out->nearest_ptr[v_base + 2] = float(p_hit.point.z);
	out->bary_ptr[v_base + 0] = float(p_hit.u);
	out->bary_ptr[v_base + 1] = float(p_hit.v);
	out->bary_ptr[v_base + 2] = float(p_hit.w);
}

void query_chunk_worker(void *p_userdata, uint32_t p_chunk) {
	const auto *ctx = static_cast<const QueryTaskContext *>(p_userdata);
	const int64_t start = int64_t(p_chunk) * k_chunk_size;
	const int64_t end = std::min(start + k_chunk_size, ctx->query_count);
	for (int64_t i = start; i < end; i++) {
		QueryProbe probe;
		probe.q = read_pos(ctx->queries, i);
		probe.reach = ctx->reach;
		query_single_point(*ctx->grid, probe);
		write_query_output(*ctx, i, probe.best);
	}
}

bool allocate_outputs(int64_t p_query_count, HairSkinOutputs &r_out) {
	if (r_out.tri_indices.resize(p_query_count) != OK ||
			r_out.nearest_positions.resize(p_query_count * 3) != OK ||
			r_out.distances.resize(p_query_count) != OK ||
			r_out.barycentrics.resize(p_query_count * 3) != OK) {
		return false;
	}
	r_out.tri_ptr = r_out.tri_indices.ptrw();
	r_out.nearest_ptr = r_out.nearest_positions.ptrw();
	r_out.dist_ptr = r_out.distances.ptrw();
	r_out.bary_ptr = r_out.barycentrics.ptrw();
	return true;
}

bool can_dispatch_parallel(WorkerThreadPool *p_pool, int64_t p_chunks, int p_max_threads) {
	if (p_chunks <= 1 || p_max_threads == 1 || !p_pool || p_pool->get_thread_count() <= 1) {
		return false;
	}
	return p_pool->get_caller_task_id() == WorkerThreadPool::INVALID_TASK_ID &&
			p_pool->get_caller_group_id() == WorkerThreadPool::INVALID_TASK_ID;
}

void dispatch_queries(QueryTaskContext &r_ctx, int p_max_threads) {
	if (r_ctx.query_count <= 0) {
		return;
	}
	const int64_t chunks = (r_ctx.query_count + k_chunk_size - 1) / k_chunk_size;
	WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
	if (!can_dispatch_parallel(pool, chunks, p_max_threads)) {
		for (int64_t c = 0; c < chunks; c++) {
			query_chunk_worker(&r_ctx, uint32_t(c));
		}
		return;
	}
	const int cap = std::max(1, std::min(int(chunks), pool->get_thread_count()));
	const int tasks = p_max_threads > 0 ? std::clamp(p_max_threads, 1, cap) : cap;
	const WorkerThreadPool::GroupID gid = pool->add_native_group_task(
			&query_chunk_worker,
			&r_ctx,
			int(chunks),
			tasks,
			true,
			"GardenBakerHairSkin");
	pool->wait_for_group_task_completion(gid);
}

Dictionary pack_result(const HairSkinOutputs &p_outputs, int64_t p_query_count) {
	int64_t hit_count = 0;
	for (int64_t i = 0; i < p_query_count; i++) {
		if (p_outputs.tri_ptr[i] >= 0) {
			hit_count++;
		}
	}
	Dictionary result;
	result["ok"] = true;
	result["tri_indices"] = p_outputs.tri_indices;
	result["nearest_positions"] = p_outputs.nearest_positions;
	result["distances"] = p_outputs.distances;
	result["barycentrics"] = p_outputs.barycentrics;
	result["hit_count"] = hit_count;
	return result;
}

} // namespace

Dictionary project_hair_skin_v1(const Dictionary &p_spec) {
	Dictionary fail;
	fail["ok"] = false;

	HairSkinSpec spec;
	if (!parse_spec(p_spec, spec)) {
		return fail;
	}

	HairSkinGrid grid;
	if (!extract_triangles(spec, grid)) {
		return fail;
	}
	build_spatial_hash(grid);

	const int64_t query_count = spec.queries.size() / 3;
	HairSkinOutputs outputs;
	if (!allocate_outputs(query_count, outputs)) {
		return fail;
	}

	QueryTaskContext ctx;
	ctx.grid = &grid;
	ctx.queries = spec.queries.ptr();
	ctx.query_count = query_count;
	ctx.reach = spec.reach;
	ctx.outputs = &outputs;

	dispatch_queries(ctx, spec.max_threads);
	return pack_result(outputs, query_count);
}

} // namespace GardenBaker

Dictionary GardenTextureBaker::project_hair_skin_v1(const Dictionary &p_spec) {
	return GardenBaker::project_hair_skin_v1(p_spec);
}
