/**************************************************************************/
/*  baker_hlod_mega_chunks_dag.cpp                                        */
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

#include "baker_hlod_mega_chunks_internal.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace GardenBaker {
namespace hlod_mega_detail {
namespace {

int read_material_index(const uint8_t *p_attr, int32_t p_vertex) {
	const float mf = read_f32_le(p_attr + int64_t(p_vertex) * k_attr_stride + 16);
	if (!std::isfinite(mf) || mf < -1e9f || mf > 1e9f) {
		return -1;
	}
	return static_cast<int>(round_half_to_even(double(mf))) >> 3;
}

bool materials_all_cull_back(const SurfaceJob &p_job, int32_t p_i0, int32_t p_i1, int32_t p_i2) {
	const int64_t mat_count = p_job.materials_cull_back.size();
	const uint8_t *mats = p_job.materials_cull_back.ptr();
	const uint8_t *attr = p_job.attribute_data.ptr();
	const int m0 = read_material_index(attr, p_i0);
	const int m1 = read_material_index(attr, p_i1);
	const int m2 = read_material_index(attr, p_i2);
	if (m0 < 0 || m0 >= mat_count || mats[m0] == 0) {
		return false;
	}
	if (m1 < 0 || m1 >= mat_count || mats[m1] == 0) {
		return false;
	}
	return m2 >= 0 && m2 < mat_count && mats[m2] != 0;
}

int dominant_axis_bucket(const Vec3f &p_n) {
	const float ax = std::fabs(p_n.x);
	const float ay = std::fabs(p_n.y);
	const float az = std::fabs(p_n.z);
	if (ax >= ay && ax >= az) {
		return p_n.x >= 0.0f ? 0 : 1;
	}
	if (ay >= az) {
		return p_n.y >= 0.0f ? 2 : 3;
	}
	return p_n.z >= 0.0f ? 4 : 5;
}

uint8_t classify_single_tri(
		const SurfaceJob &p_job,
		const float *p_pos,
		const int32_t *p_idx,
		int32_t p_tri,
		Vec3f &r_normal) {
	const int64_t t = int64_t(p_tri) * 3;
	const int32_t i0 = p_idx[t];
	const int32_t i1 = p_idx[t + 1];
	const int32_t i2 = p_idx[t + 2];
	if (!materials_all_cull_back(p_job, i0, i1, i2)) {
		return 6;
	}
	const int64_t v0 = int64_t(i0) * 3;
	const int64_t v1 = int64_t(i1) * 3;
	const int64_t v2 = int64_t(i2) * 3;
	const double ux = p_pos[v2] - p_pos[v0], uy = p_pos[v2 + 1] - p_pos[v0 + 1], uz = p_pos[v2 + 2] - p_pos[v0 + 2];
	const double vx = p_pos[v1] - p_pos[v0], vy = p_pos[v1 + 1] - p_pos[v0 + 1], vz = p_pos[v1 + 2] - p_pos[v0 + 2];
	const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
	const double nlen = std::sqrt(nx * nx + ny * ny + nz * nz);
	if (nlen <= 1e-10) {
		return 6;
	}
	const double inv = 1.0 / nlen;
	r_normal = { float(nx * inv), float(ny * inv), float(nz * inv) };
	const int64_t normal_off = int64_t(p_job.vertex_count) * k_pos_stride + int64_t(i0) * k_normal_stride;
	const Vec3f vn = oct_decode_u16_f(p_job.vertex_data.ptr() + normal_off);
	if (r_normal.x * vn.x + r_normal.y * vn.y + r_normal.z * vn.z <= 0.0f) {
		return 6;
	}
	return uint8_t(dominant_axis_bucket(r_normal));
}

void scatter_triangles(
		const int32_t *p_indices,
		const std::vector<uint8_t> &p_bucket,
		const std::vector<float> &p_normals,
		int32_t p_cursors[7],
		std::vector<int32_t> &r_out_idx,
		std::vector<float> &r_out_norm) {
	const int32_t tri_count = int32_t(p_bucket.size());
	for (int32_t t = 0; t < tri_count; t++) {
		const uint8_t b = p_bucket[size_t(t)];
		const int64_t dst = int64_t(p_cursors[b]++) * 3;
		const int64_t src = int64_t(t) * 3;
		r_out_idx[size_t(dst)] = p_indices[src];
		r_out_idx[size_t(dst + 1)] = p_indices[src + 1];
		r_out_idx[size_t(dst + 2)] = p_indices[src + 2];
		if (b < 6) {
			r_out_norm[size_t(dst)] = p_normals[size_t(src)];
			r_out_norm[size_t(dst + 1)] = p_normals[size_t(src + 1)];
			r_out_norm[size_t(dst + 2)] = p_normals[size_t(src + 2)];
		}
	}
}

Cone4f compute_normal_cone(int p_bucket, const float *p_normals, int32_t p_first_tri, int32_t p_count_tri) {
	Cone4f out;
	if (p_bucket >= 6 || p_count_tri <= 0) {
		return out;
	}
	double sx = 0.0, sy = 0.0, sz = 0.0;
	for (int32_t t = p_first_tri; t < p_first_tri + p_count_tri; t++) {
		sx += p_normals[int64_t(t) * 3];
		sy += p_normals[int64_t(t) * 3 + 1];
		sz += p_normals[int64_t(t) * 3 + 2];
	}
	const double len = std::sqrt(sx * sx + sy * sy + sz * sz);
	if (len <= 1e-10) {
		return out;
	}
	const float cx = float(sx / len), cy = float(sy / len), cz = float(sz / len);
	float min_dot = 1.0f;
	for (int32_t t = p_first_tri; t < p_first_tri + p_count_tri; t++) {
		const float d = p_normals[int64_t(t) * 3] * cx + p_normals[int64_t(t) * 3 + 1] * cy + p_normals[int64_t(t) * 3 + 2] * cz;
		min_dot = std::min(min_dot, d);
	}
	if (min_dot <= 0.05f) {
		return out;
	}
	const float padded = std::sqrt(std::max(0.0f, 1.0f - min_dot * min_dot)) + 0.02f;
	return padded >= 0.96f ? out : Cone4f{ cx, cy, cz, padded };
}

MegaChunk make_chunk(const float *p_pos, const int32_t *p_idx, int32_t p_first_idx, int32_t p_count_idx, const Cone4f &p_cone) {
	MegaChunk c;
	c.bounds = build_chunk_bounds(p_pos, p_idx, p_first_idx, p_count_idx);
	c.first_index = p_first_idx;
	c.index_count = p_count_idx;
	c.cone = p_cone;
	c.self_error = 0.0f;
	c.parent_error = std::numeric_limits<float>::max();
	return c;
}

void build_plain_chunks(const std::vector<float> &p_pos, std::vector<int32_t> &r_idx, int32_t p_chunk_tris, SurfaceResult &r_res) {
	const int32_t tri_count = int32_t(r_idx.size() / 3);
	if (tri_count > p_chunk_tris) {
		sort_bucket_by_morton({ p_pos.data(), r_idx.data(), nullptr, 0, tri_count });
	}
	const int32_t chunk_count = (tri_count + p_chunk_tris - 1) / p_chunk_tris;
	r_res.chunks.reserve(size_t(chunk_count));
	for (int32_t c = 0; c < chunk_count; c++) {
		const int32_t first_tri = c * p_chunk_tris;
		const int32_t count_tri = std::min(p_chunk_tris, tri_count - first_tri);
		r_res.chunks.push_back(make_chunk(p_pos.data(), r_idx.data(), first_tri * 3, count_tri * 3, Cone4f{}));
	}
}

void apply_billboard_padding(const SurfaceJob &p_job, const int32_t *p_idx, MegaChunk &r_chunk) {
	if (p_job.attribute_data.size() < int64_t(p_job.vertex_count) * k_attr_stride) {
		return;
	}
	const uint8_t *attr = p_job.attribute_data.ptr();
	float max_radius = 0.0f;
	const int64_t end = int64_t(r_chunk.first_index) + int64_t(r_chunk.index_count);
	for (int64_t i = r_chunk.first_index; i < end; i++) {
		const int64_t a = int64_t(p_idx[i]) * k_attr_stride + k_src_c1_offset;
		const float code = float(attr[a + 1]) * 256.0f + float(attr[a + 2]);
		max_radius = std::max(max_radius, std::pow(2.0f, code / 4096.0f - 8.0f));
	}
	const float pad = max_radius * 2.5f;
	if (pad > 0.0f) {
		r_chunk.bounds = {
			r_chunk.bounds.min_x - pad, r_chunk.bounds.min_y - pad, r_chunk.bounds.min_z - pad,
			r_chunk.bounds.max_x + pad, r_chunk.bounds.max_y + pad, r_chunk.bounds.max_z + pad,
		};
	}
}

void emit_cone_culled_buckets(
		const std::vector<float> &p_pos,
		std::vector<int32_t> &r_ordered_idx,
		std::vector<float> &r_ordered_norm,
		const int32_t p_starts[7],
		int32_t p_chunk_tris,
		SurfaceResult &r_res) {
	for (int b = 0; b < 7; b++) {
		const int32_t cnt = r_res.bucket_counts[b];
		if (cnt > p_chunk_tris) {
			sort_bucket_by_morton({ p_pos.data(), r_ordered_idx.data(), b < 6 ? r_ordered_norm.data() : nullptr, p_starts[b], cnt });
		}
		for (int32_t off = 0; off < cnt; off += p_chunk_tris) {
			const int32_t first_tri = p_starts[b] + off;
			const int32_t c_tris = std::min(p_chunk_tris, cnt - off);
			const Cone4f cone = compute_normal_cone(b, r_ordered_norm.data(), first_tri, c_tris);
			r_res.chunks.push_back(make_chunk(p_pos.data(), r_ordered_idx.data(), first_tri * 3, c_tris * 3, cone));
		}
	}
}

void build_cone_culled_chunks(
		const SurfaceJob &p_job,
		const std::vector<float> &p_pos,
		std::vector<int32_t> &r_idx,
		int32_t p_chunk_tris,
		SurfaceResult &r_res) {
	const int32_t tri_count = int32_t(r_idx.size() / 3);
	std::vector<uint8_t> tri_bucket(static_cast<size_t>(tri_count), 0);
	std::vector<float> tri_normals(size_t(tri_count) * 3, 0.0f);
	for (int32_t t = 0; t < tri_count; t++) {
		Vec3f n;
		const uint8_t b = classify_single_tri(p_job, p_pos.data(), r_idx.data(), t, n);
		tri_bucket[size_t(t)] = b;
		tri_normals[size_t(t) * 3] = n.x;
		tri_normals[size_t(t) * 3 + 1] = n.y;
		tri_normals[size_t(t) * 3 + 2] = n.z;
		r_res.bucket_counts[b]++;
	}
	r_res.has_bucket_counts = true;
	int32_t starts[7] = {};
	int32_t cursors[7] = {};
	int32_t running = 0;
	for (int b = 0; b < 7; b++) {
		starts[b] = running;
		cursors[b] = running;
		running += r_res.bucket_counts[b];
	}
	std::vector<int32_t> ordered_idx(r_idx.size());
	std::vector<float> ordered_norm(size_t(tri_count) * 3, 0.0f);
	scatter_triangles(r_idx.data(), tri_bucket, tri_normals, cursors, ordered_idx, ordered_norm);
	emit_cone_culled_buckets(p_pos, ordered_idx, ordered_norm, starts, p_chunk_tris, r_res);
	r_idx = std::move(ordered_idx);
}

bool can_cone_cull(const SurfaceJob &p_job) {
	if (p_job.materials_cull_back.is_empty()) {
		return false;
	}
	const int64_t need_vert = int64_t(p_job.vertex_count) * (k_pos_stride + k_normal_stride);
	const int64_t need_attr = int64_t(p_job.vertex_count) * k_attr_stride;
	return p_job.vertex_data.size() >= need_vert && p_job.attribute_data.size() >= need_attr;
}

bool validate_dag_leaf(const DagInput &p_in, const ClusterNode &p_leaf) {
	if (p_leaf.triangle_count < 0 || p_leaf.first_index < 0 || !std::isfinite(p_leaf.radius) || p_leaf.radius < 0.0) {
		return false;
	}
	if (!std::isfinite(p_leaf.center.x) || !std::isfinite(p_leaf.center.y) || !std::isfinite(p_leaf.center.z)) {
		return false;
	}
	const int64_t end = int64_t(p_leaf.first_index) + int64_t(p_leaf.triangle_count) * 3;
	return end <= int64_t(p_in.leaf_index_count);
}

void append_leaf_node(const DagInput &p_in, int32_t p_i, DagOutput &r_out) {
	const ClusterNode &leaf = p_in.leaves[size_t(p_i)];
	const int32_t first_out = int32_t(r_out.all_indices.size());
	const int32_t cnt = leaf.triangle_count * 3;
	for (int32_t k = 0; k < cnt; k++) {
		r_out.all_indices.push_back(p_in.leaf_indices[leaf.first_index + k]);
	}
	ClusterNode node = leaf;
	node.id = p_i;
	node.group_id = p_i;
	node.parent_group_id = -1;
	node.parent_center = leaf.center;
	node.parent_radius = leaf.radius;
	node.self_error = 0.0;
	node.parent_error = std::numeric_limits<double>::infinity();
	node.first_index = first_out;
	r_out.nodes.push_back(node);
}

void union_sphere(const std::vector<ClusterNode> &p_nodes, int32_t p_start, int32_t p_count, Vec3d &r_center, double &r_radius) {
	const double inf = std::numeric_limits<double>::infinity();
	double min_x = inf, min_y = inf, min_z = inf;
	double max_x = -inf, max_y = -inf, max_z = -inf;
	for (int32_t j = 0; j < p_count; j++) {
		const ClusterNode &n = p_nodes[size_t(p_start + j)];
		min_x = std::min(min_x, n.center.x - n.radius);
		min_y = std::min(min_y, n.center.y - n.radius);
		min_z = std::min(min_z, n.center.z - n.radius);
		max_x = std::max(max_x, n.center.x + n.radius);
		max_y = std::max(max_y, n.center.y + n.radius);
		max_z = std::max(max_z, n.center.z + n.radius);
	}
	r_center = { 0.5 * (min_x + max_x), 0.5 * (min_y + max_y), 0.5 * (min_z + max_z) };
	r_radius = 0.0;
	for (int32_t j = 0; j < p_count; j++) {
		const ClusterNode &n = p_nodes[size_t(p_start + j)];
		const double dx = n.center.x - r_center.x, dy = n.center.y - r_center.y, dz = n.center.z - r_center.z;
		r_radius = std::max(r_radius, std::sqrt(dx * dx + dy * dy + dz * dz) + n.radius);
	}
}

void build_local_remap(const DagOutput &p_out, int32_t p_start, int32_t p_count, std::vector<int32_t> &r_local_to_global) {
	std::unordered_map<int32_t, int32_t> global_to_local;
	r_local_to_global.clear();
	for (int32_t j = 0; j < p_count; j++) {
		const ClusterNode &leaf = p_out.nodes[size_t(p_start + j)];
		const int32_t end = leaf.first_index + leaf.triangle_count * 3;
		for (int32_t k = leaf.first_index; k < end; k++) {
			const int32_t gv = p_out.all_indices[size_t(k)];
			if (global_to_local.find(gv) == global_to_local.end()) {
				const int32_t lv = int32_t(r_local_to_global.size());
				global_to_local.emplace(gv, lv);
				r_local_to_global.push_back(gv);
			}
		}
	}
}

bool append_group_parent_indices(const std::vector<int32_t> &p_simp, const std::vector<int32_t> &p_local_to_global, int32_t p_group_tris, std::vector<int32_t> &r_out) {
	const int32_t simp_tris = int32_t(p_simp.size() / 3);
	if (p_simp.size() < 3 || simp_tris >= (p_group_tris * 85) / 100) {
		return false;
	}
	const size_t saved = r_out.size();
	const int32_t lvc = int32_t(p_local_to_global.size());
	for (int32_t k = 0; k < simp_tris * 3; k++) {
		const int32_t lv = p_simp[size_t(k)];
		if (lv < 0 || lv >= lvc) {
			r_out.resize(saved);
			return false;
		}
		r_out.push_back(p_local_to_global[size_t(lv)]);
	}
	return true;
}

void link_parent_group(int32_t p_start, int32_t p_count, int32_t p_parent_first, int32_t p_simp_tris, int32_t &r_next_gid, DagOutput &r_out) {
	Vec3d pc;
	double pr = 0.0;
	union_sphere(r_out.nodes, p_start, p_count, pc, pr);
	const double group_err = group_error_for_radius(pr);
	const int32_t gid = r_next_gid++;
	for (int32_t j = 0; j < p_count; j++) {
		ClusterNode &leaf = r_out.nodes[size_t(p_start + j)];
		leaf.parent_group_id = gid;
		leaf.parent_center = pc;
		leaf.parent_radius = pr;
		leaf.parent_error = group_err;
	}
	ClusterNode parent;
	parent.id = int32_t(r_out.nodes.size());
	parent.group_id = gid;
	parent.parent_group_id = -1;
	parent.center = pc;
	parent.radius = pr;
	parent.parent_center = pc;
	parent.parent_radius = pr;
	parent.self_error = group_err;
	parent.parent_error = std::numeric_limits<double>::infinity();
	parent.first_index = p_parent_first;
	parent.triangle_count = p_simp_tris;
	r_out.nodes.push_back(parent);
}

bool should_skip_surface(const SurfaceJob &p_job) {
	if (p_job.compressed || p_job.index_count / 3 < 1 || p_job.vertex_count < 3) {
		return true;
	}
	if (p_job.billboard && p_job.overlay) {
		return true;
	}
	return (p_job.billboard || p_job.overlay) && !p_job.allow_special;
}

void attach_chunks_to_result(const SurfaceJob &p_job, const std::vector<float> &p_pos, std::vector<int32_t> &r_idx, SurfaceResult &r_res) {
	const int32_t chunk_tris = std::max(k_min_chunk_tris, p_job.max_tris_per_chunk);
	if (p_job.billboard) {
		build_plain_chunks(p_pos, r_idx, chunk_tris, r_res);
		for (MegaChunk &c : r_res.chunks) {
			apply_billboard_padding(p_job, r_idx.data(), c);
		}
		return;
	}
	if (p_job.overlay || !can_cone_cull(p_job)) {
		build_plain_chunks(p_pos, r_idx, chunk_tris, r_res);
		return;
	}
	build_cone_culled_chunks(p_job, p_pos, r_idx, chunk_tris, r_res);
}

void populate_quantized_outputs(const SurfaceJob &p_job, const std::vector<float> &p_pos, SurfaceResult &r_res) {
	r_res.has_local_bounds = compute_local_bounds(p_pos.data(), p_job.vertex_count, r_res.local_bounds);
	if (p_job.billboard || p_job.overlay) {
		return;
	}
	r_res.prepacked = prepack_normals_and_attributes(
			p_job.vertex_data.ptr(), p_job.attribute_data.ptr(),
			p_job.vertex_data.size(), p_job.attribute_data.size(), p_job.vertex_count);
	if (!p_job.pack_positions || !p_job.has_origin || !p_job.has_page_origin || !r_res.prepacked.ok) {
		return;
	}
	r_res.compressed_positions_ok = try_pack_positions_with_prepacked(
			p_job.vertex_data.ptr(), r_res.prepacked, p_job.origin, p_job.page_origin, r_res.compressed_positions);
}

void attach_surface_dag(const SurfaceJob &p_job, const std::vector<float> &p_pos, SurfaceResult &r_res) {
	if (!p_job.has_dag || r_res.chunks.empty()) {
		return;
	}
	DagInput dag_in;
	dag_in.positions = p_pos.data();
	dag_in.vertex_count = p_job.vertex_count;
	dag_in.leaf_indices = r_res.source_indices.data();
	dag_in.leaf_index_count = int32_t(r_res.source_indices.size());
	dag_in.group_size = std::max(2, p_job.dag_group_size);
	for (const MegaChunk &c : r_res.chunks) {
		ClusterNode leaf;
		leaf.center = { 0.5 * (c.bounds.min_x + c.bounds.max_x), 0.5 * (c.bounds.min_y + c.bounds.max_y), 0.5 * (c.bounds.min_z + c.bounds.max_z) };
		const double dx = c.bounds.max_x - c.bounds.min_x, dy = c.bounds.max_y - c.bounds.min_y, dz = c.bounds.max_z - c.bounds.min_z;
		leaf.radius = 0.5 * std::sqrt(dx * dx + dy * dy + dz * dz);
		leaf.cone_axis = { c.cone.x, c.cone.y, c.cone.z };
		leaf.cone_cutoff = c.cone.cutoff;
		leaf.first_index = c.first_index;
		leaf.triangle_count = c.index_count / 3;
		dag_in.leaves.push_back(leaf);
	}
	for (int i = 0; i < p_job.dag_simplified_groups.size(); i++) {
		const PackedInt32Array arr = p_job.dag_simplified_groups[i];
		dag_in.simplified_groups.emplace_back(arr.ptr(), arr.ptr() + arr.size());
	}
	DagOutput dag_out = build_two_level_dag(dag_in);
	r_res.has_dag = dag_out.ok;
	r_res.dag_indices = std::move(dag_out.all_indices);
	r_res.dag_nodes = std::move(dag_out.nodes);
}

void process_dag_group(
		const DagInput &p_input,
		int32_t p_start,
		int32_t p_count,
		int32_t &r_next_gid,
		DagOutput &r_out) {
	const size_t group_idx = size_t(p_start / std::max(2, p_input.group_size));
	if (p_count < 2 || group_idx >= p_input.simplified_groups.size()) {
		return;
	}
	int32_t group_tris = 0;
	for (int32_t j = 0; j < p_count; j++) {
		group_tris += r_out.nodes[size_t(p_start + j)].triangle_count;
	}
	if (group_tris < k_min_group_tris) {
		return;
	}
	std::vector<int32_t> local_to_global;
	build_local_remap(r_out, p_start, p_count, local_to_global);
	const int32_t parent_first = int32_t(r_out.all_indices.size());
	const auto &simp = p_input.simplified_groups[group_idx];
	if (append_group_parent_indices(simp, local_to_global, group_tris, r_out.all_indices)) {
		link_parent_group(p_start, p_count, parent_first, int32_t(simp.size() / 3), r_next_gid, r_out);
	}
}

} // namespace

double group_error_for_radius(double p_radius) {
	return std::max(k_group_error_ratio * p_radius, k_min_group_error);
}

DagOutput build_two_level_dag(const DagInput &p_input) {
	DagOutput out;
	if (p_input.leaves.empty()) {
		out.ok = true;
		return out;
	}
	for (const ClusterNode &leaf : p_input.leaves) {
		if (!validate_dag_leaf(p_input, leaf)) {
			out.error_message = "invalid DAG leaf bounds or index range";
			return out;
		}
	}
	const int32_t leaf_count = int32_t(p_input.leaves.size());
	const int32_t group_size = std::max(2, p_input.group_size);
	for (int32_t i = 0; i < leaf_count; i++) {
		append_leaf_node(p_input, i, out);
	}
	int32_t next_gid = leaf_count;
	for (int32_t start = 0; start < leaf_count; start += group_size) {
		process_dag_group(p_input, start, std::min(group_size, leaf_count - start), next_gid, out);
	}
	out.ok = true;
	return out;
}

void process_surface_job(const SurfaceJob &p_job, SurfaceResult &r_res) {
	r_res = SurfaceResult{};
	r_res.surface_index = p_job.surface_index;
	if (should_skip_surface(p_job)) {
		r_res.ok = true;
		r_res.skipped = true;
		return;
	}
	std::vector<float> positions;
	std::vector<int32_t> indices;
	if (!decode_positions(p_job, positions, r_res.error_message) || !decode_indices(p_job, indices, r_res.error_message)) {
		return;
	}
	attach_chunks_to_result(p_job, positions, indices, r_res);
	r_res.total_leaf_indices = int32_t(indices.size());
	r_res.source_indices = std::move(indices);
	populate_quantized_outputs(p_job, positions, r_res);
	attach_surface_dag(p_job, positions, r_res);
	r_res.ok = true;
}

} // namespace hlod_mega_detail
} // namespace GardenBaker
