/**************************************************************************/
/*  meshlet_dag_builder.cpp                                               */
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

#include "servers/rendering/vgeo/meshlet_dag_builder.h"

#include "core/os/os.h"
#include "core/string/ustring.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_MESHOPTIMIZER_ENABLED
#include <thirdparty/meshoptimizer/meshoptimizer.h>
#endif

#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace VGeo {

namespace {

static constexpr uint64_t FNV1A_PRIME = 1099511628211ULL;
static constexpr uint32_t MAX_DAG_ITERATIONS = 32u;
static constexpr uint32_t OWNER_UNSET = 0xFFFFFFFFu;
static constexpr uint32_t OWNER_SHARED = 0xFFFFFFFEu;

static inline const float *vertex_pos_ptr(const MeshletBuildInput &p_input, uint32_t p_index) {
	const uint8_t *base = reinterpret_cast<const uint8_t *>(p_input.positions);
	return reinterpret_cast<const float *>(base + size_t(p_index) * p_input.position_stride);
}

static inline bool is_valid_triangle(const MeshletBuildInput &p_input, const uint32_t *p_pos_remap, uint32_t p_a, uint32_t p_b, uint32_t p_c) {
	if (p_a >= p_input.vertex_count || p_b >= p_input.vertex_count || p_c >= p_input.vertex_count) {
		return false;
	}
	if (p_a == p_b || p_b == p_c || p_c == p_a) {
		return false;
	}
	if (p_pos_remap != nullptr) {
		const uint32_t ra = p_pos_remap[p_a];
		const uint32_t rb = p_pos_remap[p_b];
		const uint32_t rc = p_pos_remap[p_c];
		if (ra == rb || rb == rc || rc == ra) {
			return false;
		}
	}
	const float *pa = vertex_pos_ptr(p_input, p_a);
	const float *pb = vertex_pos_ptr(p_input, p_b);
	const float *pc = vertex_pos_ptr(p_input, p_c);
	const float abx = pb[0] - pa[0];
	const float aby = pb[1] - pa[1];
	const float abz = pb[2] - pa[2];
	const float acx = pc[0] - pa[0];
	const float acy = pc[1] - pa[1];
	const float acz = pc[2] - pa[2];
	const float cx = aby * acz - abz * acy;
	const float cy = abz * acx - abx * acz;
	const float cz = abx * acy - aby * acx;
	const float area_sq = cx * cx + cy * cy + cz * cz;
	return std::isfinite(area_sq) && area_sq > 0.0f;
}

static void sanitize_triangles(const MeshletBuildInput &p_input, const uint32_t *p_indices, size_t p_index_count, const uint32_t *p_pos_remap, LocalVector<uint32_t> &r_clean) {
	r_clean.clear();
	r_clean.reserve(uint32_t(p_index_count));
	for (size_t i = 0; i + 2 < p_index_count; i += 3) {
		const uint32_t a = p_indices[i];
		const uint32_t b = p_indices[i + 1];
		const uint32_t c = p_indices[i + 2];
		if (is_valid_triangle(p_input, p_pos_remap, a, b, c)) {
			r_clean.push_back(a);
			r_clean.push_back(b);
			r_clean.push_back(c);
		}
	}
}

static float project_group_error(const float p_camera[3], float p_proj_scale, const float p_center[3], float p_radius, float p_error) {
	if (p_error >= FLT_MAX * 0.5f) {
		return FLT_MAX;
	}
	if (p_error <= 0.0f) {
		return 0.0f;
	}
	const float dx = p_camera[0] - p_center[0];
	const float dy = p_camera[1] - p_center[1];
	const float dz = p_camera[2] - p_center[2];
	const float dist = std::sqrt(dx * dx + dy * dy + dz * dz) - p_radius;
	const float clamped_dist = dist > 1e-4f ? dist : 1e-4f;
	return (p_error * p_proj_scale) / clamped_dist;
}

#ifdef MODULE_MESHOPTIMIZER_ENABLED

static void copy_bounds_to_node(const meshopt_Bounds &p_bounds, MeshletNode &r_node) {
	for (int i = 0; i < 3; i++) {
		r_node.center[i] = p_bounds.center[i];
		r_node.cone_apex[i] = p_bounds.cone_apex[i];
		r_node.cone_axis[i] = p_bounds.cone_axis[i];
		r_node.cone_axis_s8[i] = p_bounds.cone_axis_s8[i];
		r_node.self_group_center[i] = p_bounds.center[i];
		r_node.parent_group_center[i] = p_bounds.center[i];
	}
	r_node.radius = p_bounds.radius;
	r_node.cone_cutoff = p_bounds.cone_cutoff;
	r_node.cone_cutoff_s8 = p_bounds.cone_cutoff_s8;
	r_node.self_group_radius = p_bounds.radius;
	r_node.parent_group_radius = p_bounds.radius;
}

struct DagBuildContext {
	const MeshletBuildInput &input;
	const MeshletDagConfig &config;
	const LocalVector<uint32_t> &pos_remap;
	uint32_t next_group_id = 0u;
	MeshletDagData &dag;
};

struct GroupInfo {
	uint32_t lod_level = 0u;
	uint32_t group_id = MESHLET_INVALID_GROUP;
	float self_error = 0.0f;
	const float *center = nullptr;
	float radius = 0.0f;
};

static MeshletNode build_meshlet_node(const meshopt_Meshlet &p_m, const meshopt_Bounds &p_bounds, const GroupInfo &p_info, const MeshletDagData &p_dag) {
	MeshletNode node;
	node.vertex_offset = p_dag.meshlet_vertices.size();
	node.triangle_offset = p_dag.meshlet_triangles.size();
	node.vertex_count = p_m.vertex_count;
	node.triangle_count = p_m.triangle_count;
	node.lod_level = p_info.lod_level;
	node.group_id = p_info.group_id;
	node.parent_group_id = MESHLET_INVALID_GROUP;
	node.self_error = p_info.self_error;
	node.parent_error = FLT_MAX;
	copy_bounds_to_node(p_bounds, node);
	if (p_info.center != nullptr) {
		for (int k = 0; k < 3; k++) {
			node.self_group_center[k] = p_info.center[k];
			node.parent_group_center[k] = p_info.center[k];
		}
		node.self_group_radius = p_info.radius;
		node.parent_group_radius = p_info.radius;
	}
	return node;
}

static void append_meshlets_from_triangles(DagBuildContext &r_ctx, const LocalVector<uint32_t> &p_tris, const GroupInfo &p_info, LocalVector<uint32_t> &r_new_node_indices) {
	if (p_tris.is_empty()) {
		return;
	}
	const size_t max_meshlets = meshopt_buildMeshletsBound(p_tris.size(), r_ctx.config.max_vertices, r_ctx.config.max_triangles);
	LocalVector<meshopt_Meshlet> meshlets;
	LocalVector<unsigned int> m_verts;
	LocalVector<unsigned char> m_tris;
	meshlets.resize(uint32_t(max_meshlets));
	m_verts.resize(uint32_t(max_meshlets * r_ctx.config.max_vertices));
	m_tris.resize(uint32_t(max_meshlets * r_ctx.config.max_triangles * 3));

	const size_t count = meshopt_buildMeshlets(
			meshlets.ptr(), m_verts.ptr(), m_tris.ptr(), p_tris.ptr(), p_tris.size(),
			r_ctx.input.positions, r_ctx.input.vertex_count, r_ctx.input.position_stride,
			r_ctx.config.max_vertices, r_ctx.config.max_triangles, r_ctx.config.cone_weight);

	uint32_t total_new_verts = 0u;
	uint32_t total_new_tris = 0u;
	for (size_t i = 0; i < count; i++) {
		total_new_verts += meshlets[uint32_t(i)].vertex_count;
		total_new_tris += meshlets[uint32_t(i)].triangle_count * 3u;
	}
	r_ctx.dag.meshlet_vertices.reserve(r_ctx.dag.meshlet_vertices.size() + total_new_verts);
	r_ctx.dag.meshlet_triangles.reserve(r_ctx.dag.meshlet_triangles.size() + total_new_tris);
	r_ctx.dag.nodes.reserve(r_ctx.dag.nodes.size() + uint32_t(count));
	r_new_node_indices.reserve(r_new_node_indices.size() + uint32_t(count));

	for (size_t i = 0; i < count; i++) {
		const meshopt_Meshlet &m = meshlets[uint32_t(i)];
		unsigned int *mv = m_verts.ptr() + m.vertex_offset;
		unsigned char *mt = m_tris.ptr() + m.triangle_offset;
		meshopt_optimizeMeshlet(mv, mt, m.triangle_count, m.vertex_count);
		const meshopt_Bounds bounds = meshopt_computeMeshletBounds(
				mv, mt, m.triangle_count, r_ctx.input.positions, r_ctx.input.vertex_count, r_ctx.input.position_stride);

		MeshletNode node = build_meshlet_node(m, bounds, p_info, r_ctx.dag);
		if (m.vertex_count > 0u) {
			const uint32_t v_base = r_ctx.dag.meshlet_vertices.size();
			r_ctx.dag.meshlet_vertices.resize(v_base + m.vertex_count);
			std::memcpy(r_ctx.dag.meshlet_vertices.ptr() + v_base, mv, m.vertex_count * sizeof(uint32_t));
		}
		const uint32_t tri_bytes = m.triangle_count * 3u;
		if (tri_bytes > 0u) {
			const uint32_t t_base = r_ctx.dag.meshlet_triangles.size();
			r_ctx.dag.meshlet_triangles.resize(t_base + tri_bytes);
			std::memcpy(r_ctx.dag.meshlet_triangles.ptr() + t_base, mt, tri_bytes);
		}
		r_new_node_indices.push_back(r_ctx.dag.nodes.size());
		r_ctx.dag.nodes.push_back(node);
	}
}

static void partition_level_clusters(
		const MeshletBuildInput &p_input,
		const MeshletDagData &p_dag,
		const LocalVector<uint32_t> &p_level_nodes,
		const LocalVector<uint32_t> &p_pos_remap,
		uint32_t p_target_group_size,
		bool p_force_single_group,
		LocalVector<LocalVector<uint32_t>> &r_groups) {
	r_groups.clear();
	const uint32_t cluster_count = p_level_nodes.size();
	if (cluster_count == 0) {
		return;
	}
	if (p_force_single_group || cluster_count <= p_target_group_size) {
		r_groups.resize(1);
		r_groups[0] = p_level_nodes;
		return;
	}

	uint32_t total_cluster_verts = 0u;
	LocalVector<uint32_t> cluster_counts;
	cluster_counts.resize(cluster_count);
	for (uint32_t i = 0; i < cluster_count; i++) {
		const uint32_t vc = p_dag.nodes[p_level_nodes[i]].vertex_count;
		cluster_counts[i] = vc;
		total_cluster_verts += vc;
	}
	LocalVector<uint32_t> cluster_indices;
	cluster_indices.resize(total_cluster_verts);
	uint32_t ci_pos = 0u;
	for (uint32_t i = 0; i < cluster_count; i++) {
		const MeshletNode &n = p_dag.nodes[p_level_nodes[i]];
		for (uint32_t v = 0; v < n.vertex_count; v++) {
			cluster_indices[ci_pos++] = p_pos_remap[p_dag.meshlet_vertices[n.vertex_offset + v]];
		}
	}

	LocalVector<unsigned int> part_ids;
	part_ids.resize(cluster_count);
	const size_t part_count = meshopt_partitionClusters(
			part_ids.ptr(),
			cluster_indices.ptr(),
			cluster_indices.size(),
			cluster_counts.ptr(),
			cluster_count,
			p_input.positions,
			p_input.vertex_count,
			p_input.position_stride,
			p_target_group_size);

	r_groups.resize(uint32_t(part_count));
	for (uint32_t i = 0; i < cluster_count; i++) {
		r_groups[part_ids[i]].push_back(p_level_nodes[i]);
	}
}

static void compute_boundary_vertex_locks(
		const MeshletDagData &p_dag,
		const LocalVector<LocalVector<uint32_t>> &p_groups,
		const LocalVector<uint32_t> &p_pos_remap,
		size_t p_vertex_count,
		LocalVector<uint8_t> &r_locks) {
	LocalVector<uint32_t> pos_owner;
	pos_owner.resize(uint32_t(p_vertex_count));
	if (p_vertex_count > 0) {
		std::memset(pos_owner.ptr(), 0xFF, p_vertex_count * sizeof(uint32_t));
	}

	for (uint32_t g = 0; g < p_groups.size(); g++) {
		const LocalVector<uint32_t> &grp = p_groups[g];
		for (uint32_t ci = 0; ci < grp.size(); ci++) {
			const MeshletNode &n = p_dag.nodes[grp[ci]];
			for (uint32_t v = 0; v < n.vertex_count; v++) {
				const uint32_t pv = p_pos_remap[p_dag.meshlet_vertices[n.vertex_offset + v]];
				if (pos_owner[pv] == OWNER_UNSET) {
					pos_owner[pv] = g;
				} else if (pos_owner[pv] != g) {
					pos_owner[pv] = OWNER_SHARED;
				}
			}
		}
	}

	r_locks.resize(uint32_t(p_vertex_count));
	for (uint32_t v = 0; v < uint32_t(p_vertex_count); v++) {
		r_locks[v] = (pos_owner[p_pos_remap[v]] == OWNER_SHARED) ? uint8_t(meshopt_SimplifyVertex_Lock) : uint8_t(0);
	}
}

static void gather_group_triangles_and_bounds(
		const MeshletDagData &p_dag,
		const LocalVector<uint32_t> &p_group_nodes,
		LocalVector<uint32_t> &r_tris,
		float &r_max_child_error,
		meshopt_Bounds &r_group_bounds) {
	r_tris.clear();
	r_max_child_error = 0.0f;

	const uint32_t node_count = p_group_nodes.size();
	uint32_t total_tris = 0u;
	for (uint32_t i = 0; i < node_count; i++) {
		total_tris += p_dag.nodes[p_group_nodes[i]].triangle_count * 3u;
	}
	r_tris.reserve(total_tris);

	constexpr uint32_t STACK_NODES = 32u;
	float stack_centers[STACK_NODES * 3u];
	float stack_radii[STACK_NODES];
	LocalVector<float> heap_centers;
	LocalVector<float> heap_radii;
	float *centers = stack_centers;
	float *radii = stack_radii;
	if (node_count > STACK_NODES) {
		heap_centers.resize(node_count * 3u);
		heap_radii.resize(node_count);
		centers = heap_centers.ptr();
		radii = heap_radii.ptr();
	}

	for (uint32_t i = 0; i < node_count; i++) {
		const MeshletNode &n = p_dag.nodes[p_group_nodes[i]];
		if (n.self_error > r_max_child_error) {
			r_max_child_error = n.self_error;
		}
		centers[i * 3u + 0u] = n.self_group_center[0];
		centers[i * 3u + 1u] = n.self_group_center[1];
		centers[i * 3u + 2u] = n.self_group_center[2];
		radii[i] = n.self_group_radius;

		const uint32_t tri_bytes = n.triangle_count * 3u;
		for (uint32_t t = 0; t < tri_bytes; t++) {
			const uint8_t local_v = p_dag.meshlet_triangles[n.triangle_offset + t];
			r_tris.push_back(p_dag.meshlet_vertices[n.vertex_offset + local_v]);
		}
	}

	r_group_bounds = meshopt_computeSphereBounds(
			centers,
			node_count,
			3 * sizeof(float),
			radii,
			sizeof(float));
}

static void simplify_group_triangles(const DagBuildContext &p_ctx, const LocalVector<uint32_t> &p_group_tris, const LocalVector<uint8_t> &p_vertex_locks, LocalVector<uint32_t> &r_out_tris, float &r_simp_error) {
	r_simp_error = 0.0f;
	const uint32_t in_tris = p_group_tris.size() / 3u;
	uint32_t target_tris = uint32_t(double(in_tris) * double(p_ctx.config.simplify_ratio));
	if (target_tris < 1u) {
		target_tris = 1u;
	}
	LocalVector<uint32_t> dst;
	dst.resize(p_group_tris.size());
	const unsigned int opts = meshopt_SimplifyLockBorder | meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute;
	const float *attrs = (p_ctx.input.attribute_count > 0 && p_ctx.input.attributes != nullptr && p_ctx.input.attribute_weights != nullptr) ? p_ctx.input.attributes : nullptr;
	const size_t out_count = meshopt_simplifyWithAttributes(
			dst.ptr(), p_group_tris.ptr(), p_group_tris.size(),
			p_ctx.input.positions, p_ctx.input.vertex_count, p_ctx.input.position_stride,
			attrs, attrs ? p_ctx.input.attribute_stride : 0, attrs ? p_ctx.input.attribute_weights : nullptr, attrs ? p_ctx.input.attribute_count : 0,
			p_vertex_locks.ptr(), size_t(target_tris) * 3u, FLT_MAX, opts, &r_simp_error);
	sanitize_triangles(p_ctx.input, dst.ptr(), out_count, p_ctx.pos_remap.ptr(), r_out_tris);
	if (r_out_tris.is_empty()) {
		r_out_tris = p_group_tris;
	}
}

static void simplify_root_merge(const DagBuildContext &p_ctx, const LocalVector<uint32_t> &p_group_tris, LocalVector<uint32_t> &r_out_tris, float &r_simp_error) {
	r_simp_error = 0.0f;
	const uint32_t in_tris = p_group_tris.size() / 3u;
	uint32_t target_tris = uint32_t(double(in_tris) * double(p_ctx.config.simplify_ratio));
	if (target_tris < 1u) {
		target_tris = 1u;
	}
	if (target_tris > p_ctx.config.max_triangles) {
		target_tris = p_ctx.config.max_triangles;
	}
	LocalVector<uint32_t> dst;
	dst.resize(p_group_tris.size());
	const float *attrs = (p_ctx.input.attribute_count > 0 && p_ctx.input.attributes != nullptr && p_ctx.input.attribute_weights != nullptr) ? p_ctx.input.attributes : nullptr;
	size_t out_count = meshopt_simplifyWithAttributes(
			dst.ptr(), p_group_tris.ptr(), p_group_tris.size(),
			p_ctx.input.positions, p_ctx.input.vertex_count, p_ctx.input.position_stride,
			attrs, attrs ? p_ctx.input.attribute_stride : 0, attrs ? p_ctx.input.attribute_weights : nullptr, attrs ? p_ctx.input.attribute_count : 0,
			nullptr, size_t(target_tris) * 3u, FLT_MAX, meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute, &r_simp_error);
	if ((out_count / 3u) > p_ctx.config.max_triangles) {
		float sloppy_rel = 0.0f;
		const uint32_t root_cap = p_ctx.config.max_vertices / 3u;
		const uint32_t sloppy_target = (root_cap < p_ctx.config.max_triangles && root_cap >= 1u) ? root_cap : p_ctx.config.max_triangles;
		out_count = meshopt_simplifySloppy(
				dst.ptr(), p_group_tris.ptr(), p_group_tris.size(),
				p_ctx.input.positions, p_ctx.input.vertex_count, p_ctx.input.position_stride,
				nullptr, size_t(sloppy_target) * 3u, 1.0f, &sloppy_rel);
		r_simp_error = sloppy_rel * meshopt_simplifyScale(p_ctx.input.positions, p_ctx.input.vertex_count, p_ctx.input.position_stride);
	}
	sanitize_triangles(p_ctx.input, dst.ptr(), out_count, p_ctx.pos_remap.ptr(), r_out_tris);
	if (r_out_tris.is_empty()) {
		r_out_tris = p_group_tris;
	}
}

static void enforce_single_root_meshlet(
		const MeshletBuildInput &p_input,
		const MeshletDagConfig &p_config,
		const LocalVector<uint32_t> &p_pos_remap,
		LocalVector<uint32_t> &r_tris,
		float &r_simp_error) {
	const size_t max_m = meshopt_buildMeshletsBound(r_tris.size(), p_config.max_vertices, p_config.max_triangles);
	LocalVector<meshopt_Meshlet> probe;
	LocalVector<unsigned int> pv;
	LocalVector<unsigned char> pt;
	probe.resize(uint32_t(max_m));
	pv.resize(uint32_t(max_m * p_config.max_vertices));
	pt.resize(uint32_t(max_m * p_config.max_triangles * 3));
	const size_t cnt = meshopt_buildMeshlets(
			probe.ptr(), pv.ptr(), pt.ptr(), r_tris.ptr(), r_tris.size(),
			p_input.positions, p_input.vertex_count, p_input.position_stride,
			p_config.max_vertices, p_config.max_triangles, p_config.cone_weight);
	if (cnt <= 1) {
		return;
	}

	const uint32_t guaranteed_tris = p_config.max_vertices >= 3u ? (p_config.max_vertices / 3u) : 1u;
	LocalVector<uint32_t> dst;
	dst.resize(r_tris.size());
	float sloppy_rel = 0.0f;
	size_t out_count = meshopt_simplifySloppy(
			dst.ptr(), r_tris.ptr(), r_tris.size(),
			p_input.positions, p_input.vertex_count, p_input.position_stride,
			nullptr, size_t(guaranteed_tris) * 3u, 1.0f, &sloppy_rel);
	const float scale = meshopt_simplifyScale(p_input.positions, p_input.vertex_count, p_input.position_stride);
	const float abs_err = sloppy_rel * scale;
	if (abs_err > r_simp_error) {
		r_simp_error = abs_err;
	}
	LocalVector<uint32_t> cleaned;
	sanitize_triangles(p_input, dst.ptr(), out_count, p_pos_remap.ptr(), cleaned);
	if (!cleaned.is_empty()) {
		r_tris = cleaned;
	} else if (r_tris.size() > guaranteed_tris * 3u) {
		r_tris.resize(guaranteed_tris * 3u);
	}
}

static void build_dag_level(DagBuildContext &r_ctx, const LocalVector<uint32_t> &p_current_level, uint32_t p_lod_level, bool p_force_single_group, LocalVector<uint32_t> &r_next_level) {
	LocalVector<LocalVector<uint32_t>> groups;
	partition_level_clusters(r_ctx.input, r_ctx.dag, p_current_level, r_ctx.pos_remap, r_ctx.config.target_group_size, p_force_single_group, groups);

	LocalVector<uint8_t> vertex_locks;
	compute_boundary_vertex_locks(r_ctx.dag, groups, r_ctx.pos_remap, r_ctx.input.vertex_count, vertex_locks);

	r_next_level.clear();
	const bool is_root_merge = (groups.size() == 1u);
	LocalVector<uint32_t> grp_tris;
	LocalVector<uint32_t> simp_tris;

	for (uint32_t g = 0; g < groups.size(); g++) {
		const LocalVector<uint32_t> &grp_nodes = groups[g];
		if (grp_nodes.is_empty()) {
			continue;
		}
		float max_child_err = 0.0f;
		meshopt_Bounds grp_bounds = {};
		gather_group_triangles_and_bounds(r_ctx.dag, grp_nodes, grp_tris, max_child_err, grp_bounds);

		float simp_err = 0.0f;
		if (is_root_merge) {
			simplify_root_merge(r_ctx, grp_tris, simp_tris, simp_err);
			enforce_single_root_meshlet(r_ctx.input, r_ctx.config, r_ctx.pos_remap, simp_tris, simp_err);
		} else {
			simplify_group_triangles(r_ctx, grp_tris, vertex_locks, simp_tris, simp_err);
		}

		const float safe_err = (std::isfinite(simp_err) && simp_err >= 0.0f) ? simp_err : 0.0f;
		const float min_step = 1e-6f * (grp_bounds.radius > 1.0f ? grp_bounds.radius : 1.0f);
		const float parent_err = (max_child_err + safe_err > max_child_err + min_step) ? (max_child_err + safe_err) : (max_child_err + min_step);
		const uint32_t group_id = r_ctx.next_group_id++;

		for (uint32_t ci = 0; ci < grp_nodes.size(); ci++) {
			MeshletNode &child = r_ctx.dag.nodes[grp_nodes[ci]];
			child.parent_error = parent_err;
			child.parent_group_id = group_id;
			for (int k = 0; k < 3; k++) {
				child.parent_group_center[k] = grp_bounds.center[k];
			}
			child.parent_group_radius = grp_bounds.radius;
		}

		const GroupInfo info = { p_lod_level + 1u, group_id, parent_err, grp_bounds.center, grp_bounds.radius };
		append_meshlets_from_triangles(r_ctx, simp_tris, info, r_next_level);
	}
}

#endif

} // namespace

void MeshletDagData::clear() {
	content_hash = 0;
	vertex_count = 0;
	index_count = 0;
	group_count = 0;
	max_lod = 0;
	root_node_index = 0;
	max_vertices = MESHLET_DEFAULT_MAX_VERTICES;
	max_triangles = MESHLET_DEFAULT_MAX_TRIANGLES;
	nodes.clear();
	meshlet_vertices.clear();
	meshlet_triangles.clear();
}

void MeshletDagData::evaluate_cut_uniform(float p_error_threshold, LocalVector<uint32_t> &r_node_indices) const {
	r_node_indices.clear();
	const float thresh = p_error_threshold < 0.0f ? 0.0f : p_error_threshold;
	for (uint32_t i = 0; i < nodes.size(); i++) {
		const MeshletNode &n = nodes[i];
		if (n.self_error <= thresh && thresh < n.parent_error) {
			r_node_indices.push_back(i);
		}
	}
}

void MeshletDagData::evaluate_cut_projected(const float p_camera_pos[3], float p_proj_scale, float p_pixel_threshold, LocalVector<uint32_t> &r_node_indices) const {
	r_node_indices.clear();
	const float thresh = p_pixel_threshold < 0.0f ? 0.0f : p_pixel_threshold;
	for (uint32_t i = 0; i < nodes.size(); i++) {
		const MeshletNode &n = nodes[i];
		const float self_px = project_group_error(p_camera_pos, p_proj_scale, n.self_group_center, n.self_group_radius, n.self_error);
		const float parent_px = project_group_error(p_camera_pos, p_proj_scale, n.parent_group_center, n.parent_group_radius, n.parent_error);
		if (self_px <= thresh && thresh < parent_px) {
			r_node_indices.push_back(i);
		}
	}
}

bool MeshletDagData::serialize(PackedByteArray &r_blob) const {
	r_blob.clear();
	if (!is_valid()) {
		return false;
	}

	const uint64_t nodes_bytes = uint64_t(nodes.size()) * sizeof(MeshletNode);
	const uint64_t verts_bytes = uint64_t(meshlet_vertices.size()) * sizeof(uint32_t);
	const uint64_t tris_bytes = uint64_t(meshlet_triangles.size()) * sizeof(uint8_t);
	const uint64_t total_bytes = uint64_t(sizeof(MeshletDagHeader)) + nodes_bytes + verts_bytes + tris_bytes;
	if (total_bytes > uint64_t(INT32_MAX)) {
		return false;
	}

	r_blob.resize(int64_t(total_bytes));
	uint8_t *dst = r_blob.ptrw();

	uint8_t *payload = dst + sizeof(MeshletDagHeader);
	if (nodes_bytes > 0) {
		std::memcpy(payload, nodes.ptr(), size_t(nodes_bytes));
	}
	if (verts_bytes > 0) {
		std::memcpy(payload + nodes_bytes, meshlet_vertices.ptr(), size_t(verts_bytes));
	}
	if (tris_bytes > 0) {
		std::memcpy(payload + nodes_bytes + verts_bytes, meshlet_triangles.ptr(), size_t(tris_bytes));
	}

	const uint64_t payload_hash = MeshletDagBuilder::hash_bytes_fnv1a(payload, size_t(nodes_bytes + verts_bytes + tris_bytes));

	MeshletDagHeader hdr;
	hdr.magic = MESHLET_DAG_MAGIC;
	hdr.version = MESHLET_DAG_VERSION;
	hdr.content_hash = content_hash;
	hdr.vertex_count = vertex_count;
	hdr.index_count = index_count;
	hdr.node_count = nodes.size();
	hdr.group_count = group_count;
	hdr.meshlet_vertex_count = meshlet_vertices.size();
	hdr.meshlet_triangle_bytes = meshlet_triangles.size();
	hdr.max_lod = max_lod;
	hdr.root_node_index = root_node_index;
	hdr.max_vertices = max_vertices;
	hdr.max_triangles = max_triangles;
	hdr.payload_hash_lo = uint32_t(payload_hash & 0xFFFFFFFFULL);
	hdr.payload_hash_hi = uint32_t(payload_hash >> 32);

	std::memcpy(dst, &hdr, sizeof(MeshletDagHeader));
	return true;
}

bool MeshletDagData::deserialize(const PackedByteArray &p_blob, MeshletDagData &r_out) {
	r_out.clear();
	if (p_blob.size() < int64_t(sizeof(MeshletDagHeader))) {
		return false;
	}

	const uint8_t *src = p_blob.ptr();
	MeshletDagHeader hdr;
	std::memcpy(&hdr, src, sizeof(MeshletDagHeader));
	if (hdr.magic != MESHLET_DAG_MAGIC || hdr.version != MESHLET_DAG_VERSION || hdr.node_count == 0 || hdr.root_node_index >= hdr.node_count) {
		return false;
	}

	const uint64_t nodes_bytes = uint64_t(hdr.node_count) * sizeof(MeshletNode);
	const uint64_t verts_bytes = uint64_t(hdr.meshlet_vertex_count) * sizeof(uint32_t);
	const uint64_t tris_bytes = uint64_t(hdr.meshlet_triangle_bytes) * sizeof(uint8_t);
	const uint64_t expected_bytes = uint64_t(sizeof(MeshletDagHeader)) + nodes_bytes + verts_bytes + tris_bytes;
	if (uint64_t(p_blob.size()) != expected_bytes) {
		return false;
	}

	const uint8_t *payload = src + sizeof(MeshletDagHeader);
	const uint64_t expected_hash = uint64_t(hdr.payload_hash_lo) | (uint64_t(hdr.payload_hash_hi) << 32);
	const uint64_t actual_hash = MeshletDagBuilder::hash_bytes_fnv1a(payload, size_t(nodes_bytes + verts_bytes + tris_bytes));
	if (actual_hash != expected_hash) {
		return false;
	}

	r_out.content_hash = hdr.content_hash;
	r_out.vertex_count = hdr.vertex_count;
	r_out.index_count = hdr.index_count;
	r_out.group_count = hdr.group_count;
	r_out.max_lod = hdr.max_lod;
	r_out.root_node_index = hdr.root_node_index;
	r_out.max_vertices = hdr.max_vertices;
	r_out.max_triangles = hdr.max_triangles;

	r_out.nodes.resize(hdr.node_count);
	r_out.meshlet_vertices.resize(hdr.meshlet_vertex_count);
	r_out.meshlet_triangles.resize(hdr.meshlet_triangle_bytes);

	if (nodes_bytes > 0) {
		std::memcpy(r_out.nodes.ptr(), payload, size_t(nodes_bytes));
	}
	if (verts_bytes > 0) {
		std::memcpy(r_out.meshlet_vertices.ptr(), payload + nodes_bytes, size_t(verts_bytes));
	}
	if (tris_bytes > 0) {
		std::memcpy(r_out.meshlet_triangles.ptr(), payload + nodes_bytes + verts_bytes, size_t(tris_bytes));
	}

	for (uint32_t i = 0; i < r_out.nodes.size(); i++) {
		const MeshletNode &n = r_out.nodes[i];
		const uint64_t v_end = uint64_t(n.vertex_offset) + uint64_t(n.vertex_count);
		const uint64_t t_end = uint64_t(n.triangle_offset) + uint64_t(n.triangle_count) * 3ULL;
		if (v_end > uint64_t(r_out.meshlet_vertices.size()) || t_end > uint64_t(r_out.meshlet_triangles.size())) {
			r_out.clear();
			return false;
		}
	}
	return true;
}

bool MeshletDagBuilder::is_enabled() {
	String val;
	if (OS::get_singleton() != nullptr && OS::get_singleton()->has_environment("OPENCW_MESHLET_DAG")) {
		val = OS::get_singleton()->get_environment("OPENCW_MESHLET_DAG").strip_edges().to_lower();
	}
	if (val.is_empty()) {
		return true;
	}
	return !(val == "0" || val == "false" || val == "off" || val == "no");
}

uint64_t MeshletDagBuilder::hash_bytes_fnv1a(const void *p_data, size_t p_size, uint64_t p_seed) {
	uint64_t h = p_seed;
	const uint8_t *bytes = reinterpret_cast<const uint8_t *>(p_data);
	for (size_t i = 0; i < p_size; i++) {
		h ^= uint64_t(bytes[i]);
		h *= FNV1A_PRIME;
	}
	return h;
}

MeshletDagConfig MeshletDagBuilder::sanitize_config(const MeshletDagConfig &p_config) {
	MeshletDagConfig cfg = p_config;
	if (cfg.max_vertices < 3u) {
		cfg.max_vertices = 3u;
	} else if (cfg.max_vertices > 256u) {
		cfg.max_vertices = 256u;
	}
	if (cfg.max_triangles < 1u) {
		cfg.max_triangles = 1u;
	} else if (cfg.max_triangles > 512u) {
		cfg.max_triangles = 512u;
	}
	if (cfg.target_group_size < 2u) {
		cfg.target_group_size = 2u;
	} else if (cfg.target_group_size > 8u) {
		cfg.target_group_size = 8u;
	}
	if (!std::isfinite(cfg.cone_weight) || cfg.cone_weight < 0.0f) {
		cfg.cone_weight = 0.0f;
	} else if (cfg.cone_weight > 1.0f) {
		cfg.cone_weight = 1.0f;
	}
	if (!std::isfinite(cfg.simplify_ratio) || cfg.simplify_ratio < 0.25f) {
		cfg.simplify_ratio = 0.5f;
	} else if (cfg.simplify_ratio > 0.75f) {
		cfg.simplify_ratio = 0.75f;
	}
	return cfg;
}

uint64_t MeshletDagBuilder::compute_content_hash(const MeshletBuildInput &p_input, const MeshletDagConfig &p_config) {
	const MeshletDagConfig cfg = sanitize_config(p_config);
	uint64_t h = hash_bytes_fnv1a(&MESHLET_DAG_VERSION, sizeof(MESHLET_DAG_VERSION));
	h = hash_bytes_fnv1a(&cfg, sizeof(cfg), h);
	const uint64_t v_cnt = uint64_t(p_input.vertex_count);
	const uint64_t i_cnt = uint64_t(p_input.index_count);
	h = hash_bytes_fnv1a(&v_cnt, sizeof(v_cnt), h);
	h = hash_bytes_fnv1a(&i_cnt, sizeof(i_cnt), h);

	if (p_input.positions != nullptr && p_input.position_stride >= 3 * sizeof(float)) {
		for (size_t v = 0; v < p_input.vertex_count; v++) {
			const float *p = vertex_pos_ptr(p_input, uint32_t(v));
			h = hash_bytes_fnv1a(p, 3 * sizeof(float), h);
		}
	}
	if (p_input.indices != nullptr && p_input.index_count > 0) {
		h = hash_bytes_fnv1a(p_input.indices, p_input.index_count * sizeof(uint32_t), h);
	}
	return h;
}

bool MeshletDagBuilder::build(const MeshletBuildInput &p_input, const MeshletDagConfig &p_config, MeshletDagData &r_out) {
	r_out.clear();
	if (!is_enabled()) {
		return false;
	}
#ifndef MODULE_MESHOPTIMIZER_ENABLED
	return false;
#else
	if (p_input.positions == nullptr || p_input.indices == nullptr || p_input.vertex_count < 3 || p_input.index_count < 3 || (p_input.index_count % 3) != 0 || p_input.position_stride < 3 * sizeof(float)) {
		return false;
	}

	const MeshletDagConfig cfg = sanitize_config(p_config);
	LocalVector<uint32_t> pos_remap;
	pos_remap.resize(uint32_t(p_input.vertex_count));
	meshopt_generatePositionRemap(pos_remap.ptr(), p_input.positions, p_input.vertex_count, p_input.position_stride);

	LocalVector<uint32_t> clean_tris;
	sanitize_triangles(p_input, p_input.indices, p_input.index_count, pos_remap.ptr(), clean_tris);
	if (clean_tris.is_empty()) {
		return false;
	}

	r_out.content_hash = compute_content_hash(p_input, cfg);
	r_out.vertex_count = uint32_t(p_input.vertex_count);
	r_out.index_count = clean_tris.size();
	r_out.max_vertices = cfg.max_vertices;
	r_out.max_triangles = cfg.max_triangles;

	DagBuildContext ctx = { p_input, cfg, pos_remap, 0u, r_out };
	LocalVector<uint32_t> current_level;
	const GroupInfo lod0_info = { 0u, MESHLET_INVALID_GROUP, 0.0f, nullptr, 0.0f };
	append_meshlets_from_triangles(ctx, clean_tris, lod0_info, current_level);
	if (current_level.is_empty()) {
		r_out.clear();
		return false;
	}

	uint32_t lod_level = 0u;
	bool force_single_group = false;

	LocalVector<uint32_t> next_level;
	while (current_level.size() > 1u && lod_level < MAX_DAG_ITERATIONS) {
		build_dag_level(ctx, current_level, lod_level, force_single_group, next_level);
		lod_level++;
		force_single_group = (next_level.size() >= current_level.size());
		std::swap(current_level, next_level);
	}

	r_out.group_count = ctx.next_group_id;
	r_out.max_lod = lod_level;
	r_out.root_node_index = current_level.is_empty() ? 0u : current_level[0];
	return r_out.is_valid();
#endif
}

} // namespace VGeo
