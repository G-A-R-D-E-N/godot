/**************************************************************************/
/*  visbuf_cluster_dag.cpp                                                */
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

#include "visbuf_cluster_dag.h"

#include "core/math/math_funcs.h"
#include "core/templates/hash_map.h"

#include <thirdparty/meshoptimizer/meshoptimizer.h>

#include <cmath>
#include <cstring>

using namespace RendererRD;

namespace {

constexpr uint32_t VERTEX_STRIDE = sizeof(VisbufResidentVertexGpu);
constexpr uint32_t BOUNDARY_SENTINEL = UINT32_MAX - 1u;

struct MeshView {
	const VisbufResidentVertexGpu *vertices = nullptr;
	uint32_t vertex_count = 0u;
};

struct SliceParams {
	uint32_t max_verts = 64u;
	uint32_t max_tris = 124u;
	uint32_t lod_level = 0u;
	uint32_t group_id = 0u;
	float lod_error = 0.0f;
	const float *shared_lod_bounds = nullptr;
	uint32_t surface = 0u;
	float source_area_scale = 1.0f;
	const std::atomic<bool> *stop = nullptr;
};

struct SimplifyGroupContext {
	const LocalVector<uint8_t> *vertex_lock = nullptr;
	const VisbufClusterDag::Config *config = nullptr;
	uint32_t next_level = 1u;
	uint32_t group_id = 1u;
};

static void _compute_cluster_bounds(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count,
		const LocalVector<uint32_t> &p_local_verts, const LocalVector<uint8_t> &p_local_tris, float r_sphere[4]) {
	constexpr uint32_t STACK_TRIS = 124u * 3u;
	uint32_t stack_tris[STACK_TRIS];
	LocalVector<uint32_t> heap_tris;
	uint32_t *global_tris = stack_tris;
	const uint32_t tri_count = p_local_tris.size();
	if (tri_count > STACK_TRIS) {
		heap_tris.resize(tri_count);
		global_tris = heap_tris.ptr();
	}
	for (uint32_t i = 0; i < tri_count; i++) {
		global_tris[i] = p_local_verts[p_local_tris[i]];
	}
	const meshopt_Bounds b = meshopt_computeClusterBounds(
			global_tris, tri_count,
			&p_vertices[0].px, p_vertex_count, VERTEX_STRIDE);
	r_sphere[0] = b.center[0];
	r_sphere[1] = b.center[1];
	r_sphere[2] = b.center[2];
	r_sphere[3] = MAX(b.radius, 0.01f);
}

static constexpr uint32_t ATTRIBUTE_COUNT = 9u;

static double _triangle_area(const VisbufResidentVertexGpu &p_a, const VisbufResidentVertexGpu &p_b, const VisbufResidentVertexGpu &p_c) {
	const Vector3 ab(p_b.px - p_a.px, p_b.py - p_a.py, p_b.pz - p_a.pz);
	const Vector3 ac(p_c.px - p_a.px, p_c.py - p_a.py, p_c.pz - p_a.pz);
	return 0.5 * ab.cross(ac).length();
}

static bool _is_stopped(const std::atomic<bool> *p_stop) {
	return p_stop && p_stop->load(std::memory_order_acquire);
}

static uint64_t _count_triangles(const LocalVector<VisbufClusterDag::Cluster> &p_clusters, uint32_t p_from) {
	uint64_t count = 0u;
	for (uint32_t i = p_from; i < p_clusters.size(); i++) {
		count += p_clusters[i].triangles.size() / 3u;
	}
	return count;
}

static bool _is_same_point(const VisbufResidentVertexGpu &p_a, const VisbufResidentVertexGpu &p_b) {
	return p_a.px == p_b.px && p_a.py == p_b.py && p_a.pz == p_b.pz;
}

static const char *_keep_visible_triangles(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count,
		const uint32_t *p_indices, uint32_t p_index_count, LocalVector<uint32_t> &r_kept, uint32_t &r_dropped) {
	r_dropped = 0u;
	for (uint32_t t = 0; t + 2u < p_index_count; t += 3u) {
		bool is_visible = true;
		for (uint32_t k = 0; k < 3u && is_visible; k++) {
			const uint32_t v = p_indices[t + k];
			if (v >= p_vertex_count) {
				return "a corner number is too large";
			}
			for (const float x : { p_vertices[v].px, p_vertices[v].py, p_vertices[v].pz }) {
				if (!Math::is_finite(x)) {
					is_visible = false;
				} else if (Math::abs(x) > VisbufClusterDag::MAX_POSITION) {
					return "a corner lies too far away";
				}
			}
		}
		is_visible = is_visible && !(_is_same_point(p_vertices[p_indices[t]], p_vertices[p_indices[t + 1u]]) && _is_same_point(p_vertices[p_indices[t]], p_vertices[p_indices[t + 2u]]));
		if (is_visible) {
			if (r_dropped > 0u) {
				r_kept.push_back(p_indices[t]);
				r_kept.push_back(p_indices[t + 1u]);
				r_kept.push_back(p_indices[t + 2u]);
			}
			continue;
		}
		if (r_dropped == 0u) {
			r_kept.reserve(p_index_count);
			r_kept.resize(t);
			if (t > 0u) {
				memcpy(r_kept.ptr(), p_indices, t * sizeof(uint32_t));
			}
		}
		r_dropped++;
	}
	return nullptr;
}

static uint32_t _slice_part(const MeshView &p_mesh, const uint32_t *p_indices, uint32_t p_index_count,
		const SliceParams &p_params, LocalVector<VisbufClusterDag::Cluster> &r_out_clusters) {
	const size_t max_meshlets = meshopt_buildMeshletsBound(p_index_count, p_params.max_verts, p_params.max_tris);
	LocalVector<meshopt_Meshlet> mlets;
	LocalVector<unsigned int> mlet_verts;
	LocalVector<unsigned char> mlet_tris;
	mlets.resize(max_meshlets);
	mlet_verts.resize(max_meshlets * p_params.max_verts);
	mlet_tris.resize(max_meshlets * p_params.max_tris * 3u);

	const size_t count = meshopt_buildMeshlets(
			mlets.ptr(), mlet_verts.ptr(), mlet_tris.ptr(),
			p_indices, p_index_count,
			&p_mesh.vertices[0].px, p_mesh.vertex_count, VERTEX_STRIDE,
			p_params.max_verts, p_params.max_tris, 0.25f);

	r_out_clusters.reserve(r_out_clusters.size() + uint32_t(count));
	uint32_t emitted = 0u;
	for (size_t i = 0; i < count; i++) {
		const meshopt_Meshlet &ml = mlets[i];
		if (ml.triangle_count == 0u || ml.vertex_count == 0u) {
			continue;
		}
		VisbufClusterDag::Cluster c;
		c.vertices.resize(ml.vertex_count);
		memcpy(c.vertices.ptr(), mlet_verts.ptr() + ml.vertex_offset, ml.vertex_count * sizeof(uint32_t));
		c.triangles.resize(ml.triangle_count * 3u);
		memcpy(c.triangles.ptr(), mlet_tris.ptr() + ml.triangle_offset, ml.triangle_count * 3u);

		_compute_cluster_bounds(p_mesh.vertices, p_mesh.vertex_count, c.vertices, c.triangles, c.bound_sphere);
		if (p_params.shared_lod_bounds) {
			memcpy(c.lod_bounds, p_params.shared_lod_bounds, 4u * sizeof(float));
		} else {
			memcpy(c.lod_bounds, c.bound_sphere, 4u * sizeof(float));
		}
		memcpy(c.parent_lod_bounds, c.lod_bounds, 4u * sizeof(float));
		c.lod_error = p_params.lod_error;
		c.parent_error = VisbufClusterDag::ROOT_PARENT_ERROR;
		c.lod_level = p_params.lod_level;
		c.group_id = p_params.group_id;
		c.parent_group_id = UINT32_MAX;
		c.surface = p_params.surface;
		double area = 0.0;
		for (uint32_t t = 0; t < c.triangles.size(); t += 3u) {
			area += _triangle_area(p_mesh.vertices[c.vertices[c.triangles[t]]], p_mesh.vertices[c.vertices[c.triangles[t + 1u]]], p_mesh.vertices[c.vertices[c.triangles[t + 2u]]]);
		}
		c.source_area = float(area) * p_params.source_area_scale;
		r_out_clusters.push_back(std::move(c));
		emitted++;
	}
	return emitted;
}

static uint32_t _slice_meshlets(const MeshView &p_mesh, const uint32_t *p_indices, uint32_t p_index_count,
		const SliceParams &p_params, LocalVector<VisbufClusterDag::Cluster> &r_out_clusters) {
	if (p_index_count < 3u) {
		return 0u;
	}
	if (p_index_count <= VisbufClusterDag::MAX_SLICE_TRIANGLES * 3u) {
		return _slice_part(p_mesh, p_indices, p_index_count, p_params, r_out_clusters);
	}
	LocalVector<uint32_t> sorted;
	sorted.resize(p_index_count);
	meshopt_spatialSortTriangles(sorted.ptr(), p_indices, p_index_count, &p_mesh.vertices[0].px, p_mesh.vertex_count, VERTEX_STRIDE);
	constexpr uint32_t part_indices = VisbufClusterDag::SLICE_PART_TRIANGLES * 3u;
	uint32_t emitted = 0u;
	for (uint32_t start = 0; start < p_index_count && !_is_stopped(p_params.stop); start += part_indices) {
		emitted += _slice_part(p_mesh, sorted.ptr() + start, MIN(part_indices, p_index_count - start), p_params, r_out_clusters);
	}
	return emitted;
}

static uint32_t _slice_surfaces(const MeshView &p_mesh, const uint32_t *p_indices, uint32_t p_index_count, const uint32_t *p_vertex_surface,
		const SliceParams &p_params, LocalVector<VisbufClusterDag::Cluster> &r_out_clusters) {
	if (!p_vertex_surface) {
		return _slice_meshlets(p_mesh, p_indices, p_index_count, p_params, r_out_clusters);
	}
	uint32_t surface_count = 0u;
	for (uint32_t i = 0; i < p_index_count; i++) {
		surface_count = MAX(surface_count, p_vertex_surface[p_indices[i]] + 1u);
	}
	LocalVector<LocalVector<uint32_t>> split;
	split.resize(surface_count);
	for (uint32_t i = 0; i + 2u < p_index_count; i += 3u) {
		LocalVector<uint32_t> &part = split[p_vertex_surface[p_indices[i]]];
		part.push_back(p_indices[i]);
		part.push_back(p_indices[i + 1u]);
		part.push_back(p_indices[i + 2u]);
	}
	uint32_t emitted = 0u;
	SliceParams params = p_params;
	for (uint32_t s = 0; s < surface_count; s++) {
		params.surface = s;
		emitted += _slice_meshlets(p_mesh, split[s].ptr(), split[s].size(), params, r_out_clusters);
	}
	return emitted;
}

static void _protect_surface_seams(const LocalVector<unsigned int> &p_same_position, const uint32_t *p_vertex_surface, LocalVector<uint8_t> &r_seam) {
	const uint32_t vertex_count = p_same_position.size();
	r_seam.resize(vertex_count);
	if (vertex_count > 0u) {
		memset(r_seam.ptr(), 0, vertex_count);
	}
	if (!p_vertex_surface) {
		return;
	}
	for (uint32_t v = 0; v < vertex_count; v++) {
		if (p_vertex_surface[v] != p_vertex_surface[p_same_position[v]]) {
			r_seam[p_same_position[v]] = uint8_t(meshopt_SimplifyVertex_Protect);
		}
	}
	for (uint32_t v = 0; v < vertex_count; v++) {
		r_seam[v] = r_seam[p_same_position[v]];
	}
}

static void _build_level_boundary_locks(const LocalVector<VisbufClusterDag::Cluster> &p_all_clusters,
		const LocalVector<uint32_t> &p_level_indices, const LocalVector<unsigned int> &p_part_ids,
		const LocalVector<unsigned int> &p_same_position, const LocalVector<uint8_t> &p_seam,
		LocalVector<uint32_t> &r_owner, LocalVector<uint8_t> &r_vertex_lock) {
	const uint32_t vertex_count = p_same_position.size();
	r_owner.resize(vertex_count);
	if (vertex_count > 0u) {
		memset(r_owner.ptr(), 0xFF, vertex_count * sizeof(uint32_t));
	}
	for (uint32_t li = 0; li < p_level_indices.size(); li++) {
		const VisbufClusterDag::Cluster &c = p_all_clusters[p_level_indices[li]];
		const uint32_t gid = p_part_ids[li];
		for (uint32_t vi = 0; vi < c.vertices.size(); vi++) {
			const uint32_t gv = p_same_position[c.vertices[vi]];
			if (r_owner[gv] == UINT32_MAX) {
				r_owner[gv] = gid;
			} else if (r_owner[gv] != gid) {
				r_owner[gv] = BOUNDARY_SENTINEL;
			}
		}
	}
	r_vertex_lock.resize(vertex_count);
	for (uint32_t v = 0; v < vertex_count; v++) {
		r_vertex_lock[v] = (r_owner[p_same_position[v]] == BOUNDARY_SENTINEL) ? uint8_t(meshopt_SimplifyVertex_Lock) : p_seam[v];
	}
}

static void _compute_group_sphere(const LocalVector<VisbufClusterDag::Cluster> &p_all_clusters,
		const LocalVector<uint32_t> &p_group_members, float r_sphere[4]) {
	constexpr uint32_t STACK_MEMBERS = 32u;
	float stack_centers[STACK_MEMBERS * 3u];
	float stack_radii[STACK_MEMBERS];
	LocalVector<float> heap_centers;
	LocalVector<float> heap_radii;
	const uint32_t member_count = p_group_members.size();
	float *centers = stack_centers;
	float *radii = stack_radii;
	if (member_count > STACK_MEMBERS) {
		heap_centers.resize(member_count * 3u);
		heap_radii.resize(member_count);
		centers = heap_centers.ptr();
		radii = heap_radii.ptr();
	}
	for (uint32_t i = 0; i < member_count; i++) {
		const VisbufClusterDag::Cluster &c = p_all_clusters[p_group_members[i]];
		centers[i * 3u + 0u] = c.lod_bounds[0];
		centers[i * 3u + 1u] = c.lod_bounds[1];
		centers[i * 3u + 2u] = c.lod_bounds[2];
		radii[i] = c.lod_bounds[3];
	}
	const meshopt_Bounds sb = meshopt_computeSphereBounds(
			centers, member_count, 3u * sizeof(float),
			radii, sizeof(float));
	r_sphere[0] = sb.center[0];
	r_sphere[1] = sb.center[1];
	r_sphere[2] = sb.center[2];
	r_sphere[3] = MAX(sb.radius, 0.01f);
}

static float _world_size_per_uv(const LocalVector<VisbufResidentVertexGpu> &p_vertices, const LocalVector<uint32_t> &p_indices) {
	double world_area = 0.0;
	double uv_area = 0.0;
	for (uint32_t i = 0; i + 2u < p_indices.size(); i += 3u) {
		const VisbufResidentVertexGpu &a = p_vertices[p_indices[i]];
		const VisbufResidentVertexGpu &b = p_vertices[p_indices[i + 1u]];
		const VisbufResidentVertexGpu &c = p_vertices[p_indices[i + 2u]];
		const Vector3 ab(b.px - a.px, b.py - a.py, b.pz - a.pz);
		const Vector3 ac(c.px - a.px, c.py - a.py, c.pz - a.pz);
		world_area += ab.cross(ac).length();
		uv_area += Math::abs(double(b.u - a.u) * double(c.v - a.v) - double(c.u - a.u) * double(b.v - a.v));
	}
	return (uv_area > 1e-12 && world_area > 1e-12) ? float(Math::sqrt(world_area / uv_area)) : 0.0f;
}

static double _area_of(const LocalVector<VisbufResidentVertexGpu> &p_vertices, const uint32_t *p_indices, size_t p_index_count) {
	double area = 0.0;
	for (size_t i = 0; i + 2u < p_index_count; i += 3u) {
		area += _triangle_area(p_vertices[p_indices[i]], p_vertices[p_indices[i + 1u]], p_vertices[p_indices[i + 2u]]);
	}
	return area;
}

static bool _simplify_group(const MeshView &p_mesh, const SimplifyGroupContext &p_ctx,
		const LocalVector<uint32_t> &p_members,
		LocalVector<VisbufClusterDag::Cluster> &r_all_clusters,
		LocalVector<uint32_t> &r_next_level_indices) {
	uint32_t total_group_tris = 0u;
	uint32_t total_group_verts = 0u;
	for (uint32_t i = 0; i < p_members.size(); i++) {
		const VisbufClusterDag::Cluster &c = r_all_clusters[p_members[i]];
		total_group_tris += c.triangles.size();
		total_group_verts += c.vertices.size();
	}
	LocalVector<VisbufResidentVertexGpu> local_verts;
	LocalVector<uint32_t> local_to_global;
	LocalVector<uint8_t> local_lock;
	LocalVector<uint32_t> group_local_indices;
	HashMap<uint32_t, uint32_t> global_to_local;
	float max_child_error = 0.0f;
	double source_area = 0.0;
	LocalVector<uint32_t> local_surface;
	local_verts.reserve(total_group_verts);
	local_to_global.reserve(total_group_verts);
	local_lock.reserve(total_group_verts);
	group_local_indices.reserve(total_group_tris);
	global_to_local.reserve(total_group_verts);
	if (p_ctx.config->vertex_surface) {
		local_surface.reserve(total_group_verts);
	}

	for (uint32_t i = 0; i < p_members.size(); i++) {
		const VisbufClusterDag::Cluster &c = r_all_clusters[p_members[i]];
		max_child_error = MAX(max_child_error, c.lod_error);
		source_area += c.source_area;
		const uint32_t base = group_local_indices.size();
		group_local_indices.resize(base + c.triangles.size());
		for (uint32_t ti = 0; ti < c.triangles.size(); ti++) {
			const uint32_t gv = c.vertices[c.triangles[ti]];
			if (const uint32_t *existing = global_to_local.getptr(gv)) {
				group_local_indices[base + ti] = *existing;
			} else {
				const uint32_t lv = local_verts.size();
				global_to_local.insert(gv, lv);
				local_verts.push_back(p_mesh.vertices[gv]);
				local_to_global.push_back(gv);
				local_lock.push_back((*p_ctx.vertex_lock)[gv]);
				if (p_ctx.config->vertex_surface) {
					local_surface.push_back(p_ctx.config->vertex_surface[gv]);
				}
				group_local_indices[base + ti] = lv;
			}
		}
	}
	if (group_local_indices.size() <= p_ctx.config->min_group_triangles * 3u || local_verts.size() < 3u) {
		return false;
	}

	const uint32_t target_tris = MAX(1u, uint32_t(float(group_local_indices.size() / 3u) * p_ctx.config->simplify_ratio));
	const size_t target_indices = size_t(target_tris) * 3u;
	LocalVector<uint32_t> simplified_local;
	simplified_local.resize(group_local_indices.size());
	const float local_scale = MAX(meshopt_simplifyScale(&local_verts[0].px, local_verts.size(), VERTEX_STRIDE), 1e-4f);
	float attr_weights[ATTRIBUTE_COUNT] = { 0.5f, 0.5f, 0.5f };
	attr_weights[3] = attr_weights[4] = _world_size_per_uv(local_verts, group_local_indices) / local_scale;
	float rel_error = 0.0f;

	LocalVector<float> local_attributes;
	local_attributes.resize(local_verts.size() * ATTRIBUTE_COUNT);
	for (uint32_t i = 0; i < local_verts.size(); i++) {
		float *attributes = &local_attributes[i * ATTRIBUTE_COUNT];
		const uint32_t packed = local_verts[i].normal_oct;
		const float ox = CLAMP(float(int16_t(packed & 0xFFFFu)) / 32767.0f, -1.0f, 1.0f);
		const float oy = CLAMP(float(int16_t(packed >> 16u)) / 32767.0f, -1.0f, 1.0f);
		float nx = ox;
		float ny = oy;
		const float nz = 1.0f - Math::abs(ox) - Math::abs(oy);
		if (nz < 0.0f) {
			nx = (1.0f - Math::abs(oy)) * (ox >= 0.0f ? 1.0f : -1.0f);
			ny = (1.0f - Math::abs(ox)) * (oy >= 0.0f ? 1.0f : -1.0f);
		}
		const float inv_len = 1.0f / MAX(Math::sqrt(nx * nx + ny * ny + nz * nz), 1e-6f);
		attributes[0] = nx * inv_len;
		attributes[1] = ny * inv_len;
		attributes[2] = nz * inv_len;
		attributes[3] = local_verts[i].u;
		attributes[4] = local_verts[i].v;
		for (uint32_t c = 0; c < 4u; c++) {
			attributes[5u + c] = float((local_verts[i].color_rgba8 >> (c * 8u)) & 0xFFu) / 255.0f;
		}
		if (local_verts[i].color_rgba8 != local_verts[0].color_rgba8) {
			attr_weights[5] = attr_weights[6] = attr_weights[7] = attr_weights[8] = 0.5f;
		}
	}

	const size_t enough_indices = (group_local_indices.size() * 85u) / 100u;
	const unsigned int edge_options = p_ctx.config->lock_open_edges ? meshopt_SimplifyLockBorder : 0;
	size_t out_indices = 0;
	for (const unsigned int seam_options : { 0u, unsigned(meshopt_SimplifyPermissive) }) {
		out_indices = meshopt_simplifyWithAttributes(
				simplified_local.ptr(), group_local_indices.ptr(), group_local_indices.size(),
				&local_verts[0].px, local_verts.size(), VERTEX_STRIDE,
				local_attributes.ptr(), sizeof(float) * ATTRIBUTE_COUNT, attr_weights, ATTRIBUTE_COUNT,
				local_lock.ptr(), target_indices, 1e6f, edge_options | seam_options, &rel_error);
		if (out_indices < enough_indices) {
			break;
		}
	}
	if (out_indices < 3u || out_indices >= enough_indices) {
		return false;
	}

	const double kept_area = _area_of(local_verts, simplified_local.ptr(), out_indices);
	const float lost_area_error = p_ctx.config->lost_area_weight * float(Math::sqrt(MAX(source_area - kept_area, 0.0)));
	const float world_err = MAX(rel_error * local_scale, lost_area_error);
	const float eps = MAX(1e-5f, max_child_error * 1e-4f);
	const float group_error = MAX(max_child_error, world_err) + eps;
	float group_sphere[4] = {};
	_compute_group_sphere(r_all_clusters, p_members, group_sphere);

	const MeshView local_mesh = { local_verts.ptr(), local_verts.size() };
	const SliceParams slice_params = {
		p_ctx.config->max_verts,
		p_ctx.config->max_tris,
		p_ctx.next_level,
		p_ctx.group_id,
		group_error,
		group_sphere,
		0u,
		kept_area > 0.0 ? float(source_area / kept_area) : 1.0f,
		p_ctx.config->stop,
	};
	const uint32_t parent_start = r_all_clusters.size();
	const uint32_t parent_count = _slice_surfaces(
			local_mesh, simplified_local.ptr(), uint32_t(out_indices), local_surface.is_empty() ? nullptr : local_surface.ptr(), slice_params, r_all_clusters);
	if (_count_triangles(r_all_clusters, parent_start) != out_indices / 3u) {
		r_all_clusters.resize(parent_start);
		return false;
	}
	for (uint32_t pi = 0; pi < parent_count; pi++) {
		VisbufClusterDag::Cluster &parent = r_all_clusters[parent_start + pi];
		for (uint32_t vi = 0; vi < parent.vertices.size(); vi++) {
			parent.vertices[vi] = local_to_global[parent.vertices[vi]];
		}
	}

	for (uint32_t i = 0; i < p_members.size(); i++) {
		VisbufClusterDag::Cluster &child = r_all_clusters[p_members[i]];
		child.parent_error = group_error;
		memcpy(child.parent_lod_bounds, group_sphere, 4u * sizeof(float));
		child.parent_group_id = p_ctx.group_id;
	}
	for (uint32_t pi = 0; pi < parent_count; pi++) {
		r_next_level_indices.push_back(parent_start + pi);
	}
	return true;
}

} // namespace

bool VisbufClusterDag::build(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count,
		const uint32_t *p_indices, uint32_t p_index_count,
		Result &r_result, const Config &p_config) {
	r_result.clusters.clear();
	r_result.level_count = 0u;
	r_result.lod0_count = 0u;
	r_result.root_count = 0u;
	r_result.dropped_triangles = 0u;
	r_result.fault = nullptr;

	if (!p_vertices || p_vertex_count < 3u || !p_indices || p_index_count < 3u) {
		return false;
	}
	LocalVector<uint32_t> kept_indices;
	r_result.fault = _keep_visible_triangles(p_vertices, p_vertex_count, p_indices, p_index_count, kept_indices, r_result.dropped_triangles);
	if (r_result.fault) {
		return false;
	}
	if (r_result.dropped_triangles > 0u) {
		p_indices = kept_indices.ptr();
		p_index_count = kept_indices.size();
		if (p_index_count == 0u) {
			r_result.fault = "every triangle is a single point or no number";
			return false;
		}
	}

	const uint32_t max_verts = CLAMP(p_config.max_verts, 3u, 64u);
	const uint32_t max_tris = CLAMP(p_config.max_tris, 1u, 124u);
	Config cfg = p_config;
	cfg.max_verts = max_verts;
	cfg.max_tris = max_tris;

	const MeshView full_mesh = { p_vertices, p_vertex_count };
	const SliceParams lod0_params = { max_verts, max_tris, 0u, 0u, 0.0f, nullptr, 0u, 1.0f, cfg.stop };
	const uint32_t lod0_count = _slice_surfaces(
			full_mesh, p_indices, p_index_count, cfg.vertex_surface, lod0_params, r_result.clusters);
	if (_count_triangles(r_result.clusters, 0u) != p_index_count / 3u) {
		r_result.fault = _is_stopped(cfg.stop) ? "stopped" : "triangles were lost";
		r_result.clusters.clear();
		return false;
	}

	r_result.lod0_count = lod0_count;
	r_result.level_count = 1u;

	LocalVector<uint32_t> current_level;
	current_level.resize(lod0_count);
	for (uint32_t i = 0; i < lod0_count; i++) {
		current_level[i] = i;
	}

	LocalVector<unsigned int> same_position;
	same_position.resize(p_vertex_count);
	meshopt_generatePositionRemap(same_position.ptr(), &p_vertices[0].px, p_vertex_count, VERTEX_STRIDE);
	LocalVector<uint8_t> seam;
	_protect_surface_seams(same_position, cfg.vertex_surface, seam);

	uint32_t next_group_id = 1u;
	LocalVector<uint32_t> flat_indices;
	LocalVector<unsigned int> cluster_counts;
	LocalVector<unsigned int> part_ids;
	LocalVector<uint32_t> owner;
	LocalVector<uint8_t> vertex_lock;
	LocalVector<uint32_t> next_level;
	for (uint32_t level = 0; level + 1u < cfg.max_levels; level++) {
		uint32_t total_flat = 0u;
		cluster_counts.resize(current_level.size());
		for (uint32_t li = 0; li < current_level.size(); li++) {
			const uint32_t tri_cnt = r_result.clusters[current_level[li]].triangles.size();
			cluster_counts[li] = tri_cnt;
			total_flat += tri_cnt;
		}
		flat_indices.resize(total_flat);
		uint32_t flat_pos = 0u;
		for (uint32_t li = 0; li < current_level.size(); li++) {
			const Cluster &c = r_result.clusters[current_level[li]];
			for (uint32_t ti = 0; ti < c.triangles.size(); ti++) {
				const uint32_t vertex = c.vertices[c.triangles[ti]];
				flat_indices[flat_pos++] = cfg.vertex_surface ? uint32_t(same_position[vertex]) : vertex;
			}
		}

		part_ids.resize(current_level.size());
		const size_t part_count = meshopt_partitionClusters(
				part_ids.ptr(), flat_indices.ptr(), flat_indices.size(),
				cluster_counts.ptr(), current_level.size(),
				&p_vertices[0].px, p_vertex_count, VERTEX_STRIDE,
				MAX(cfg.target_group_size, 2u));

		_build_level_boundary_locks(r_result.clusters, current_level, part_ids, same_position, seam, owner, vertex_lock);

		LocalVector<LocalVector<uint32_t>> groups;
		groups.resize(part_count);
		for (uint32_t li = 0; li < current_level.size(); li++) {
			groups[part_ids[li]].push_back(current_level[li]);
		}

		next_level.clear();
		next_level.reserve(current_level.size());
		bool any_simplified = false;
		for (size_t g = 0; g < part_count; g++) {
			if (_is_stopped(cfg.stop)) {
				r_result.fault = "stopped";
				r_result.clusters.clear();
				return false;
			}
			if (groups[g].is_empty()) {
				continue;
			}
			const SimplifyGroupContext ctx = { &vertex_lock, &cfg, level + 1u, next_group_id++ };
			if (_simplify_group(full_mesh, ctx, groups[g], r_result.clusters, next_level)) {
				any_simplified = true;
			} else {
				for (uint32_t stuck : groups[g]) {
					next_level.push_back(stuck);
				}
			}
		}

		if (!any_simplified) {
			break;
		}
		std::swap(current_level, next_level);
		r_result.level_count = level + 2u;
	}

	uint32_t roots = 0u;
	for (uint32_t i = 0; i < r_result.clusters.size(); i++) {
		if (r_result.clusters[i].parent_error >= ROOT_PARENT_ERROR * 0.5f) {
			roots++;
		}
	}
	r_result.root_count = roots;
	return true;
}

float VisbufClusterDag::project_lod_error(const float p_world_center[3], float p_world_radius,
		float p_world_error, const float p_cam_pos[3], float p_proj_scale_y) {
	if (p_world_error <= 0.0f) {
		return 0.0f;
	}
	if (p_world_error >= ROOT_PARENT_ERROR * 0.5f) {
		return ROOT_PARENT_ERROR;
	}
	const float dx = p_world_center[0] - p_cam_pos[0];
	const float dy = p_world_center[1] - p_cam_pos[1];
	const float dz = p_world_center[2] - p_cam_pos[2];
	const float dist = std::sqrt(dx * dx + dy * dy + dz * dz) - p_world_radius;
	if (dist <= 1e-4f) {
		return ROOT_PARENT_ERROR;
	}
	return (p_world_error * p_proj_scale_y) / dist;
}

bool VisbufClusterDag::is_cluster_active(const Cluster &p_cluster, const float p_cam_pos[3],
		float p_proj_scale_y, float p_lod_error_px) {
	if (p_lod_error_px <= 0.0f) {
		return p_cluster.lod_error <= 0.0f;
	}
	const float self_px = project_lod_error(p_cluster.lod_bounds, p_cluster.lod_bounds[3],
			p_cluster.lod_error, p_cam_pos, p_proj_scale_y);
	const float parent_px = project_lod_error(p_cluster.parent_lod_bounds, p_cluster.parent_lod_bounds[3],
			p_cluster.parent_error, p_cam_pos, p_proj_scale_y);
	return self_px <= p_lod_error_px && parent_px > p_lod_error_px;
}
