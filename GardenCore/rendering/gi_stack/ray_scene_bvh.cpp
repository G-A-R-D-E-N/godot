/**************************************************************************/
/*  ray_scene_bvh.cpp                                                    */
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

#include "GardenCore/rendering/garden_render_hooks.h"
#include "GardenCore/rendering/gi_stack/gi_epochs.h"
#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/templates/hashfuncs.h"
#include "core/templates/sort_array.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_method.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

#include <cfloat>

using namespace RendererRD;

static float _surface_area(const float *p_min, const float *p_max) {
	const float dx = MAX(p_max[0] - p_min[0], 0.0f);
	const float dy = MAX(p_max[1] - p_min[1], 0.0f);
	const float dz = MAX(p_max[2] - p_min[2], 0.0f);
	return 2.0f * (dx * dy + dy * dz + dz * dx);
}

static void _grow(float *r_min, float *r_max, const float *p_min, const float *p_max) {
	for (int k = 0; k < 3; k++) {
		r_min[k] = MIN(r_min[k], p_min[k]);
		r_max[k] = MAX(r_max[k], p_max[k]);
	}
}

static bool _is_finite_float_vec3(const Vector3 &p_value) {
	return Math::is_finite(float(p_value.x)) && Math::is_finite(float(p_value.y)) && Math::is_finite(float(p_value.z));
}

static float _safe_midpoint(float p_min, float p_max) {
	const float half_sum = p_min * 0.5f + p_max * 0.5f;
	if (Math::is_finite(half_sum)) {
		return half_sum;
	}
	const float diff_mid = p_min + (p_max - p_min) * 0.5f;
	return Math::is_finite(diff_mid) ? diff_mid : 0.0f;
}

static int _bin_index(float p_value, float p_min, float p_scale, int p_bins) {
	const float scaled = (p_value - p_min) * p_scale;
	if (!Math::is_finite(scaled) || scaled <= 0.0f) {
		return 0;
	}
	const float max_bin = float(p_bins - 1);
	if (scaled >= max_bin) {
		return p_bins - 1;
	}
	return int(scaled);
}

struct CentroidLess {
	int axis = 0;
	bool operator()(const RayScene::BuildPrimitive &p_a, const RayScene::BuildPrimitive &p_b) const {
		return p_a.centroid[axis] < p_b.centroid[axis];
	}
};

void RayScene::build_bvh(LocalVector<BuildPrimitive> &p_primitives, uint32_t p_max_leaf, uint32_t p_max_depth, LocalVector<Node> &r_nodes) {
	constexpr int BINS = 12;
	struct Task {
		uint32_t node;
		uint32_t start;
		uint32_t count;
		uint32_t depth;
	};
	struct Bin {
		float bmin[3];
		float bmax[3];
		uint32_t count;
	};

	r_nodes.clear();
	Node root = {};
	for (int k = 0; k < 3; k++) {
		root.bmin[k] = FLT_MAX;
		root.bmax[k] = -FLT_MAX;
	}
	r_nodes.push_back(root);
	const uint32_t total = p_primitives.size();
	if (total == 0) {
		r_nodes[0].count = 1;
		return;
	}
	r_nodes.reserve(total * 2);

	thread_local LocalVector<Task> stack;
	stack.clear();
	stack.push_back({ 0, 0, total, 0 });
	while (!stack.is_empty()) {
		const Task task = stack[stack.size() - 1];
		stack.resize(stack.size() - 1);

		float bmin[3] = { FLT_MAX, FLT_MAX, FLT_MAX };
		float bmax[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
		float cmin[3] = { FLT_MAX, FLT_MAX, FLT_MAX };
		float cmax[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
		for (uint32_t i = task.start; i < task.start + task.count; i++) {
			const BuildPrimitive &p = p_primitives[i];
			_grow(bmin, bmax, p.bmin, p.bmax);
			_grow(cmin, cmax, p.centroid, p.centroid);
		}
		Node &node = r_nodes[task.node];
		for (int k = 0; k < 3; k++) {
			node.bmin[k] = bmin[k];
			node.bmax[k] = bmax[k];
		}

		if (task.count <= p_max_leaf) {
			node.left_first = task.start;
			node.count = task.count;
			continue;
		}

		int best_axis = -1;
		int best_split = 0;
		float best_cost = FLT_MAX;
		for (int axis = 0; axis < 3; axis++) {
			if (!Math::is_finite(cmin[axis]) || !Math::is_finite(cmax[axis])) {
				continue;
			}
			const float extent = cmax[axis] - cmin[axis];
			if (!Math::is_finite(extent) || extent <= 1e-12f) {
				continue;
			}
			const float scale = float(BINS) / extent;
			if (!Math::is_finite(scale) || scale <= 0.0f) {
				continue;
			}
			Bin bins[BINS];
			for (Bin &bin : bins) {
				bin.bmin[0] = bin.bmin[1] = bin.bmin[2] = FLT_MAX;
				bin.bmax[0] = bin.bmax[1] = bin.bmax[2] = -FLT_MAX;
				bin.count = 0;
			}
			for (uint32_t i = task.start; i < task.start + task.count; i++) {
				const BuildPrimitive &p = p_primitives[i];
				const int b = _bin_index(p.centroid[axis], cmin[axis], scale, BINS);
				_grow(bins[b].bmin, bins[b].bmax, p.bmin, p.bmax);
				bins[b].count++;
			}
			float left_area[BINS - 1];
			uint32_t left_count[BINS - 1];
			float lmin[3] = { FLT_MAX, FLT_MAX, FLT_MAX };
			float lmax[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
			uint32_t lcount = 0;
			for (int b = 0; b < BINS - 1; b++) {
				if (bins[b].count) {
					_grow(lmin, lmax, bins[b].bmin, bins[b].bmax);
				}
				lcount += bins[b].count;
				left_count[b] = lcount;
				left_area[b] = lcount ? _surface_area(lmin, lmax) : 0.0f;
			}
			float rmin[3] = { FLT_MAX, FLT_MAX, FLT_MAX };
			float rmax[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
			uint32_t rcount = 0;
			for (int b = BINS - 1; b > 0; b--) {
				if (bins[b].count) {
					_grow(rmin, rmax, bins[b].bmin, bins[b].bmax);
				}
				rcount += bins[b].count;
				if (rcount == 0 || left_count[b - 1] == 0) {
					continue;
				}
				const float cost = float(left_count[b - 1]) * left_area[b - 1] + float(rcount) * _surface_area(rmin, rmax);
				if (cost < best_cost) {
					best_cost = cost;
					best_axis = axis;
					best_split = b;
				}
			}
		}

		uint32_t mid = task.start + task.count / 2;
		if (best_axis >= 0) {
			const float extent = cmax[best_axis] - cmin[best_axis];
			const float scale = float(BINS) / extent;
			uint32_t i = task.start;
			uint32_t j = task.start + task.count;
			while (i < j) {
				const int b = _bin_index(p_primitives[i].centroid[best_axis], cmin[best_axis], scale, BINS);
				if (b < best_split) {
					i++;
				} else {
					j--;
					SWAP(p_primitives[i], p_primitives[j]);
				}
			}
			if (i > task.start && i < task.start + task.count) {
				mid = i;
			}
		}

		const uint32_t child_depth = task.depth + 1;
		const uint32_t child_count = MAX(mid - task.start, task.start + task.count - mid);
		if (child_depth > p_max_depth || child_count > (uint64_t(p_max_leaf) << (p_max_depth - child_depth))) {
			int axis = 0;
			for (int k = 1; k < 3; k++) {
				if (cmax[k] - cmin[k] > cmax[axis] - cmin[axis]) {
					axis = k;
				}
			}
			mid = task.start + task.count / 2;
			SortArray<BuildPrimitive, CentroidLess> sorter;
			sorter.compare.axis = axis;
			sorter.nth_element(task.start, task.start + task.count, mid, p_primitives.ptr());
		}

		const uint32_t left = r_nodes.size();
		r_nodes.push_back(Node());
		r_nodes.push_back(Node());
		r_nodes[task.node].left_first = left;
		r_nodes[task.node].count = 0;
		stack.push_back({ left, task.start, mid - task.start, child_depth });
		stack.push_back({ left + 1, mid, task.start + task.count - mid, child_depth });
	}
}

uint32_t RayScene::float_to_half(float p_value) {
	uint32_t bits;
	memcpy(&bits, &p_value, sizeof(uint32_t));
	const uint32_t sign = (bits >> 16) & 0x8000u;
	const uint32_t magnitude = bits & 0x7FFFFFFFu;
	if (magnitude >= 0x7F800000u) {
		return sign | (magnitude > 0x7F800000u ? 0x7E00u : 0x7C00u);
	}
	if (magnitude >= 0x477FF000u) {
		return sign | 0x7BFFu;
	}
	if (magnitude <= 0x33000000u) {
		return sign;
	}
	const uint32_t exponent = magnitude >> 23;
	if (exponent < 113u) {
		const uint32_t mantissa = (magnitude & 0x007FFFFFu) | 0x00800000u;
		const uint32_t shift = 126u - exponent;
		uint32_t half = mantissa >> shift;
		const uint32_t remainder = mantissa & ((1u << shift) - 1u);
		const uint32_t halfway = 1u << (shift - 1u);
		if (remainder > halfway || (remainder == halfway && (half & 1u))) {
			half++;
		}
		return sign | half;
	}
	uint32_t half = ((exponent - 112u) << 10) | ((magnitude & 0x007FFFFFu) >> 13);
	const uint32_t remainder = magnitude & 0x1FFFu;
	if (remainder > 0x1000u || (remainder == 0x1000u && (half & 1u))) {
		half++;
	}
	return sign | half;
}

uint32_t RayScene::pack_half2(float p_x, float p_y) {
	return float_to_half(p_x) | (float_to_half(p_y) << 16);
}

void RayScene::mesh_surface_added(RID p_mesh, uint32_t p_surface, const RenderingServerTypes::SurfaceData &p_surface_data) {
	MutexLock lock(mesh_mutex);
	if (!meshes.has(p_mesh) && (p_surface != 0 || !is_needed())) {
		return;
	}
	_capture_surface(meshes[p_mesh], p_surface, p_surface_data);
}

RayScene::MeshEntry *RayScene::_capture_mesh(RID p_mesh) {
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	if (!mesh_storage->owns_mesh(p_mesh)) {
		return nullptr;
	}
	MeshEntry &mesh = meshes[p_mesh];
	const int surface_count = mesh_storage->mesh_get_surface_count(p_mesh);
	for (int s = 0; s < surface_count; s++) {
		_capture_surface(mesh, s, RSG::mesh_storage->mesh_get_surface(p_mesh, s));
	}
	return &mesh;
}

void RayScene::_capture_surface(MeshEntry &r_mesh, uint32_t p_surface, const RenderingServerTypes::SurfaceData &p_surface_data) {
	r_mesh.surface_count = MAX(r_mesh.surface_count, p_surface + 1);
	if (p_surface_data.vertex_count == 0 && p_surface_data.index_count == 0) {
		return;
	}
	if (r_mesh.built) {
		r_mesh.built = false;
		r_mesh.nodes.clear();
		r_mesh.bvh_triangles.clear();
		r_mesh.bvh_uvs.clear();
		r_mesh.hw_generation = 0;
		assembly_dirty = true;
	}

	if (p_surface_data.primitive != RSE::PRIMITIVE_TRIANGLES || (p_surface_data.format & RSE::ARRAY_FLAG_USE_2D_VERTICES)) {
		return;
	}

	const Array arrays = RenderingServer::get_singleton()->mesh_create_arrays_from_surface_data(p_surface_data);
	const PackedVector3Array vertices = arrays[RSE::ARRAY_VERTEX];
	const PackedInt32Array index_array = arrays[RSE::ARRAY_INDEX];
	if (vertices.is_empty()) {
		return;
	}

	const uint32_t base = r_mesh.positions.size();
	while (r_mesh.surface_vertex_base.size() <= p_surface) {
		r_mesh.surface_vertex_base.push_back(0);
	}
	r_mesh.surface_vertex_base[p_surface] = base;
	if (p_surface_data.format & RSE::ARRAY_FORMAT_BONES) {
		r_mesh.skinned = true;
	}
	for (const Vector3 &v : vertices) {
		r_mesh.positions.push_back(v);
	}
	for (const Vector3 &v : vertices) {
		if (!_is_finite_float_vec3(v)) {
			continue;
		}
		if (!r_mesh.has_aabb) {
			r_mesh.aabb = AABB(v, Vector3());
			r_mesh.has_aabb = true;
		} else {
			r_mesh.aabb.expand_to(v);
		}
	}

	const uint32_t vertex_count = vertices.size();
	const PackedVector2Array uv_array = arrays[RSE::ARRAY_TEX_UV];
	float uv_extent = 0.0f;
	for (uint32_t v = 0; v < vertex_count; v++) {
		const Vector2 uv = v < uint32_t(uv_array.size()) ? uv_array[v] : Vector2();
		uv_extent = MAX(uv_extent, MAX(Math::abs(float(uv.x)), Math::abs(float(uv.y))));
		r_mesh.uvs.push_back(pack_half2(float(uv.x), float(uv.y)));
	}
	while (r_mesh.surface_uv_extent.size() <= p_surface) {
		r_mesh.surface_uv_extent.push_back(0.0f);
	}
	r_mesh.surface_uv_extent[p_surface] = uv_extent;
	const uint32_t index_count = index_array.is_empty() ? vertex_count : uint32_t(index_array.size());
	for (uint32_t i = 0; i + 2 < index_count; i += 3) {
		uint32_t tri_indices[3];
		bool finite = true;
		for (uint32_t k = 0; k < 3; k++) {
			const uint32_t index = index_array.is_empty() ? i + k : uint32_t(index_array[i + k]);
			const uint32_t local_index = MIN(index, vertex_count - 1);
			if (!_is_finite_float_vec3(vertices[local_index])) {
				finite = false;
				break;
			}
			tri_indices[k] = base + local_index;
		}
		if (!finite) {
			continue;
		}
		for (uint32_t k = 0; k < 3; k++) {
			r_mesh.indices.push_back(tri_indices[k]);
		}
		r_mesh.triangle_surface.push_back(p_surface);
	}
}

bool RayScene::should_compact_assembled_triangles(uint32_t p_dead, uint32_t p_total) {
	return p_dead > 0 && (p_total == 0 || uint64_t(p_dead) * 4ull >= uint64_t(p_total) || p_dead >= 4000000u);
}

void RayScene::mesh_cleared(RID p_mesh) {
	MutexLock lock(mesh_mutex);
	const MeshEntry *mesh = meshes.getptr(p_mesh);
	const uint32_t freed_tris = mesh ? mesh->bvh_triangles.size() : 0u;
	if (meshes.erase(p_mesh) && assembled_meshes.erase(p_mesh)) {
		dead_assembled_triangles += freed_tris;
		if (should_compact_assembled_triangles(dead_assembled_triangles, triangles.size())) {
			assembly_dirty = true;
		}
	}
	_hw_mesh_removed(p_mesh);
}

void RayScene::_build_blas(MeshEntry &p_mesh) {
	const uint32_t triangle_count = MIN(uint32_t(p_mesh.triangle_surface.size()), BLAS_LEAF_SIZE << BLAS_MAX_DEPTH);
	thread_local LocalVector<BuildPrimitive> primitives;
	primitives.clear();
	const bool build_sw_bvh = accel == nullptr;
	if (build_sw_bvh) {
		primitives.reserve(triangle_count);
		for (uint32_t t = 0; t < triangle_count; t++) {
			BuildPrimitive p = {};
			p.index = t;
			bool finite = true;
			for (int k = 0; k < 3; k++) {
				p.bmin[k] = FLT_MAX;
				p.bmax[k] = -FLT_MAX;
			}
			for (uint32_t v = 0; v < 3; v++) {
				const Vector3 &position = p_mesh.positions[p_mesh.indices[t * 3 + v]];
				if (!_is_finite_float_vec3(position)) {
					finite = false;
					break;
				}
				for (int k = 0; k < 3; k++) {
					const float value = float(position[k]);
					p.bmin[k] = MIN(p.bmin[k], value);
					p.bmax[k] = MAX(p.bmax[k], value);
				}
			}
			if (!finite) {
				continue;
			}
			for (int k = 0; k < 3; k++) {
				p.centroid[k] = _safe_midpoint(p.bmin[k], p.bmax[k]);
			}
			primitives.push_back(p);
		}
		build_bvh(primitives, BLAS_LEAF_SIZE, BLAS_MAX_DEPTH, p_mesh.nodes);
	} else {
		p_mesh.nodes.clear();
	}
	const uint32_t output_triangle_count = build_sw_bvh ? uint32_t(primitives.size()) : triangle_count;
	p_mesh.bvh_source.clear();
	if (p_mesh.skinned) {
		p_mesh.bvh_source.resize(output_triangle_count);
		for (uint32_t i = 0; i < output_triangle_count; i++) {
			p_mesh.bvh_source[i] = build_sw_bvh ? primitives[i].index : i;
		}
	}

	p_mesh.bvh_triangles.resize(output_triangle_count);
	p_mesh.bvh_uvs.clear();
	p_mesh.bvh_uvs.resize(output_triangle_count);
	for (uint32_t i = 0; i < output_triangle_count; i++) {
		const uint32_t t = build_sw_bvh ? primitives[i].index : i;
		const Vector3 p0 = p_mesh.positions[p_mesh.indices[t * 3 + 0]];
		const Vector3 e1 = p_mesh.positions[p_mesh.indices[t * 3 + 1]] - p0;
		const Vector3 e2 = p_mesh.positions[p_mesh.indices[t * 3 + 2]] - p0;
		Triangle &triangle = p_mesh.bvh_triangles[i];
		for (int k = 0; k < 3; k++) {
			triangle.v0[k] = p0[k];
			triangle.e1[k] = e1[k];
			triangle.e2[k] = e2[k];
		}
		triangle.e1[3] = 0.0f;
		triangle.e2[3] = 0.0f;
		triangle.surface = p_mesh.triangle_surface[t];
		for (uint32_t v = 0; v < 3; v++) {
			const uint32_t index = p_mesh.indices[t * 3 + v];
			p_mesh.bvh_uvs[i].uv[v] = index < p_mesh.uvs.size() ? p_mesh.uvs[index] : 0u;
		}
	}
	p_mesh.built = true;
	p_mesh.build_serial = ++next_build_serial;
}

void RayScene::_rebuild_tlas(LocalVector<BuildPrimitive> &r_primitives, uint32_t p_signature) {
	instance_signature = p_signature;
	tlas_rebuilds++;
	if (memcmp(albedo_sources, reported_albedo_sources, sizeof(albedo_sources)) != 0) {
		memcpy(reported_albedo_sources, albedo_sources, sizeof(albedo_sources));
		print_verbose(vformat("Ray scene albedo: gi_albedo %d (%d capped at 0.9), textured fallback %d, untextured %d, standard %d, default %d.", albedo_sources[ALBEDO_GI], albedo_sources[ALBEDO_GI_CAPPED], albedo_sources[ALBEDO_TEXTURED], albedo_sources[ALBEDO_UNTEXTURED], albedo_sources[ALBEDO_STANDARD], albedo_sources[ALBEDO_DEFAULT]));
	}
	if (!accel) {
		build_bvh(r_primitives, TLAS_LEAF_SIZE, TLAS_MAX_DEPTH, tlas_nodes);
	} else if (tlas_node_buffer.is_null()) {
		tlas_nodes.resize(1);
		tlas_nodes[0] = Node();
	}
	tlas_instance_order.resize(instances.size());
	thread_local LocalVector<Instance> ordered;
	ordered.clear();
	ordered.resize(MAX(1u, instances.size()));
	for (uint32_t i = 0; i < r_primitives.size(); i++) {
		const uint32_t idx = r_primitives[i].index;
		tlas_instance_order[idx] = i;
		ordered[i] = instances[idx];
	}
	if (!ray_scene_instance_table_printed && GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/print_instances")) {
		ray_scene_instance_table_printed = true;
		for (uint32_t order_index = 0; order_index < r_primitives.size(); order_index++) {
			const uint32_t source_index = r_primitives[order_index].index;
			if (source_index < instance_mesh_names.size()) {
				const Vector3 origin = instance_mesh_positions[source_index];
				print_line(vformat("Ray scene instance table: %d mesh \"%s\" position %.2f %.2f %.2f", int(order_index), instance_mesh_names[source_index], origin.x, origin.y, origin.z));
			}
		}
	}
	if (instances.is_empty()) {
		ordered[0] = Instance();
	}
	if (!accel || tlas_node_buffer.is_null()) {
		_ensure_buffer(tlas_node_buffer, tlas_node_capacity, tlas_nodes.size(), sizeof(Node), "Ray Scene TLAS Nodes");
		RD::get_singleton()->buffer_update(tlas_node_buffer, 0, tlas_nodes.size() * sizeof(Node), tlas_nodes.ptr());
	}
	_ensure_buffer(instance_buffer, instance_capacity, ordered.size(), sizeof(Instance), "Ray Scene Instances");
	RD::get_singleton()->buffer_update(instance_buffer, 0, ordered.size() * sizeof(Instance), ordered.ptr());
}

void RayScene::_ensure_buffer(RID &r_buffer, uint32_t &r_capacity, uint32_t p_count, uint32_t p_stride, const char *p_name) {
	if (r_buffer.is_valid() && r_capacity >= p_count) {
		return;
	}
	if (r_buffer.is_valid()) {
		RD::get_singleton()->free_rid(r_buffer);
	}
	r_capacity = MAX(MAX(p_count, r_capacity * 2), 64u);
	r_buffer = RD::get_singleton()->storage_buffer_create(r_capacity * p_stride);
	RD::get_singleton()->set_resource_name(r_buffer, p_name);
}
