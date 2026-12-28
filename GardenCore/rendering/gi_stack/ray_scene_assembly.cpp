/**************************************************************************/
/*  ray_scene_assembly.cpp                                                */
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

#include "GardenCore/rendering/gi_stack/ddgi_light_tracker.h"
#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "core/templates/hashfuncs.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_globals.h"

#include <cstring>

using namespace RendererRD;

void RayScene::_init_budget_settings() {
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, "rendering/global_illumination/ray_scene/cpu_blas_budget_ms", PROPERTY_HINT_RANGE, "0.0,16.0,0.1"), 1.5f);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/global_illumination/ray_scene/cpu_blas_per_frame", PROPERTY_HINT_RANGE, "0,256,1"), 16);
}

static bool _cpu_blas_budget_hit(uint32_t p_builds, uint32_t p_max_builds, uint64_t p_start_us, uint64_t p_budget_us) {
	if (p_builds == 0) {
		return false;
	}
	if (p_max_builds > 0 && p_builds >= p_max_builds) {
		return true;
	}
	return p_budget_us > 0 && (OS::get_singleton()->get_ticks_usec() - p_start_us) >= p_budget_us;
}

static bool _accept_mesh_instance(const RenderGeometryInstanceBase *p_geometry, const Vector3 &p_camera_position, uint32_t p_skinned_cap, real_t p_skinned_reach2, bool &r_skeletal, real_t &r_distance2) {
	if (!p_geometry->data || p_geometry->data->base_type != RSE::INSTANCE_MESH) {
		return false;
	}
	r_skeletal = p_geometry->data->skeleton.is_valid();
	if (!r_skeletal) {
		return true;
	}
	if (p_skinned_cap == 0 || p_geometry->mesh_instance.is_null() || p_geometry->data->cast_shadows == RSE::SHADOW_CASTING_SETTING_OFF) {
		return false;
	}
	r_distance2 = p_geometry->transform.origin.distance_squared_to(p_camera_position);
	return r_distance2 <= p_skinned_reach2;
}

void RayScene::_append_mesh_to_buffers(MeshEntry *p_mesh, LocalVector<Node> &r_nodes, LocalVector<Triangle> &r_triangles, LocalVector<TriangleUv> &r_uvs) {
	p_mesh->node_offset = r_nodes.size();
	p_mesh->triangle_offset = r_triangles.size();
	for (const Node &source : p_mesh->nodes) {
		Node node = source;
		node.left_first += node.count ? p_mesh->triangle_offset : p_mesh->node_offset;
		r_nodes.push_back(node);
	}
	for (const Triangle &triangle : p_mesh->bvh_triangles) {
		r_triangles.push_back(triangle);
	}
	for (uint32_t i = 0; i < p_mesh->bvh_triangles.size(); i++) {
		r_uvs.push_back(i < p_mesh->bvh_uvs.size() ? p_mesh->bvh_uvs[i] : TriangleUv());
	}
}

bool RayScene::_prepare_referenced_meshes(const Vector3 &p_camera_position, uint32_t p_skinned_cap, real_t p_skinned_reach2, LocalVector<RID> &r_referenced, LocalVector<SkinnedCandidate> &r_skinned_candidates) {
	const float budget_ms = MAX(0.0f, float(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ray_scene/cpu_blas_budget_ms")));
	const uint64_t budget_us = uint64_t(budget_ms * 1000.0f);
	const uint32_t max_builds = uint32_t(MAX(0, int(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/cpu_blas_per_frame"))));
	const uint64_t current_frame = RSG::rasterizer ? RSG::rasterizer->get_frame_number() : (cpu_blas_budget_frame + 1);
	if (current_frame != cpu_blas_budget_frame) {
		cpu_blas_budget_frame = current_frame;
		cpu_blas_frame_start_us = OS::get_singleton()->get_ticks_usec();
		cpu_blas_builds_frame = 0;
	}
	bool need_assembly = assembly_dirty || blas_node_buffer.is_null();

	for (uint32_t i = 0; i < sorted_instances.size(); i++) {
		RenderGeometryInstanceBase *geometry = static_cast<RenderGeometryInstanceBase *>(sorted_instances[i]);
		bool skeletal = false;
		real_t skinned_distance2 = 0.0;
		if (!_accept_mesh_instance(geometry, p_camera_position, p_skinned_cap, p_skinned_reach2, skeletal, skinned_distance2)) {
			continue;
		}
		MeshEntry *mesh = meshes.getptr(geometry->data->base);
		if ((!mesh || !mesh->built) && _cpu_blas_budget_hit(cpu_blas_builds_frame, max_builds, cpu_blas_frame_start_us, budget_us)) {
			continue;
		}
		bool captured = false;
		if (!mesh) {
			mesh = _capture_mesh(geometry->data->base);
			captured = true;
		}
		if (!mesh || mesh->triangle_surface.is_empty() || (skeletal && !mesh->skinned)) {
			if (captured) {
				cpu_blas_builds_frame++;
			}
			continue;
		}
		if (!mesh->built) {
			_build_blas(*mesh);
			cpu_blas_builds_frame++;
			need_assembly = true;
		} else if (captured) {
			cpu_blas_builds_frame++;
		}
		if (!mesh->assembled) {
			need_assembly = true;
		}
		r_referenced.push_back(geometry->data->base);
		if (skeletal) {
			r_skinned_candidates.push_back({ skinned_distance2, sorted_instances[i], geometry->data->skeleton });
		}
	}
	return need_assembly;
}

bool RayScene::_can_append_incremental() const {
	return !assembly_dirty && blas_node_buffer.is_valid() && triangle_buffer.is_valid() && triangle_uv_buffer.is_valid() && !assembled_meshes.is_empty();
}

bool RayScene::_try_assemble_incremental(const LocalVector<RID> &p_meshes) {
	if (!_can_append_incremental()) {
		return false;
	}
	LocalVector<MeshEntry *> added;
	LocalVector<RID> added_rids;
	HashSet<RID> seen_added;
	uint32_t add_nodes = 0;
	uint32_t add_tris = 0;
	for (const RID &rid : p_meshes) {
		if (assembled_meshes.has(rid) || seen_added.has(rid)) {
			continue;
		}
		MeshEntry *mesh = meshes.getptr(rid);
		if (!mesh || !mesh->built) {
			continue;
		}
		seen_added.insert(rid);
		added.push_back(mesh);
		added_rids.push_back(rid);
		add_nodes += mesh->nodes.size();
		add_tris += mesh->bvh_triangles.size();
	}
	if (added.is_empty()) {
		return true;
	}
	const uint32_t old_nodes = blas_nodes.size();
	const uint32_t old_tris = triangles.size();
	if (old_nodes + add_nodes > blas_node_capacity || old_tris + add_tris > triangle_capacity || old_tris + add_tris > triangle_uv_capacity) {
		return false;
	}

	blas_nodes.reserve(old_nodes + add_nodes);
	triangles.reserve(old_tris + add_tris);
	LocalVector<TriangleUv> delta_uvs;
	delta_uvs.reserve(add_tris);
	for (uint32_t m = 0; m < added.size(); m++) {
		assembled_meshes.insert(added_rids[m]);
		added[m]->assembled = true;
		_append_mesh_to_buffers(added[m], blas_nodes, triangles, delta_uvs);
	}

	RD *rd = RD::get_singleton();
	if (add_nodes > 0) {
		rd->buffer_update(blas_node_buffer, old_nodes * sizeof(Node), add_nodes * sizeof(Node), blas_nodes.ptr() + old_nodes);
	}
	if (add_tris > 0) {
		rd->buffer_update(triangle_buffer, old_tris * sizeof(Triangle), add_tris * sizeof(Triangle), triangles.ptr() + old_tris);
		rd->buffer_update(triangle_uv_buffer, old_tris * sizeof(TriangleUv), add_tris * sizeof(TriangleUv), delta_uvs.ptr());
	}
	return true;
}

void RayScene::_assemble(const LocalVector<RID> &p_meshes) {
	if (_try_assemble_incremental(p_meshes)) {
		return;
	}
	blas_nodes.clear();
	triangles.clear();
	assembled_meshes.clear();
	for (KeyValue<RID, MeshEntry> &entry : meshes) {
		entry.value.assembled = false;
	}
	dead_assembled_triangles = 0;
	LocalVector<MeshEntry *> unique;
	uint32_t node_total = 0;
	uint32_t triangle_total = 0;
	for (const RID &rid : p_meshes) {
		MeshEntry *mesh = meshes.getptr(rid);
		if (!mesh || !mesh->built || mesh->assembled) {
			continue;
		}
		assembled_meshes.insert(rid);
		mesh->assembled = true;
		unique.push_back(mesh);
		node_total += mesh->nodes.size();
		triangle_total += mesh->bvh_triangles.size();
	}
	blas_nodes.reserve(node_total);
	triangles.reserve(triangle_total);
	LocalVector<TriangleUv> triangle_uvs;
	triangle_uvs.reserve(triangle_total);
	for (MeshEntry *mesh : unique) {
		_append_mesh_to_buffers(mesh, blas_nodes, triangles, triangle_uvs);
	}
	if (blas_nodes.is_empty()) {
		LocalVector<BuildPrimitive> no_primitives;
		build_bvh(no_primitives, BLAS_LEAF_SIZE, BLAS_MAX_DEPTH, blas_nodes);
	}
	if (triangles.is_empty()) {
		triangles.push_back(Triangle());
	}
	_ensure_buffer(blas_node_buffer, blas_node_capacity, blas_nodes.size(), sizeof(Node), "Ray Scene BLAS Nodes");
	_ensure_buffer(triangle_buffer, triangle_capacity, triangles.size(), sizeof(Triangle), "Ray Scene Triangles");
	RD::get_singleton()->buffer_update(blas_node_buffer, 0, blas_nodes.size() * sizeof(Node), blas_nodes.ptr());
	RD::get_singleton()->buffer_update(triangle_buffer, 0, triangles.size() * sizeof(Triangle), triangles.ptr());
	if (triangle_uvs.is_empty()) {
		triangle_uvs.push_back(TriangleUv());
	}
	_ensure_buffer(triangle_uv_buffer, triangle_uv_capacity, triangle_uvs.size(), sizeof(TriangleUv), "Ray Scene Triangle UVs");
	RD::get_singleton()->buffer_update(triangle_uv_buffer, 0, triangle_uvs.size() * sizeof(TriangleUv), triangle_uvs.ptr());
	_hw_assembled();
	assembly_dirty = false;
}

bool RayScene::_upload_materials_if_changed() {
	if (materials.is_empty()) {
		materials.push_back(Material());
	}
	const size_t byte_size = materials.size() * sizeof(Material);
	const uint32_t mat_hash = hash_murmur3_buffer(materials.ptr(), byte_size);
	if (material_buffer.is_valid() && material_buffer_hash == mat_hash && material_buffer_uploaded.size() == materials.size() && memcmp(material_buffer_uploaded.ptr(), materials.ptr(), byte_size) == 0) {
		return false;
	}
	material_buffer_uploaded.clear();
	_ensure_buffer(material_buffer, material_capacity, materials.size(), sizeof(Material), "Ray Scene Materials");
	if (material_buffer.is_valid() && RD::get_singleton()->buffer_update(material_buffer, 0, byte_size, materials.ptr()) == OK) {
		material_buffer_hash = mat_hash;
		material_buffer_uploaded = materials;
	}
	return true;
}

uint32_t RayScene::_light_tracker_begin(bool p_reset_on, uint64_t p_frame) {
	DDGILightTracker::begin(p_reset_on, p_frame, MAX(GLOBAL_GET_CACHED(float, "rendering/global_illumination/ddgi/probe_spacing"), 0.1f), GLOBAL_GET_CACHED(bool, "rendering/global_illumination/rtgi/enabled"));
	return DDGILightTracker::stats().fired;
}

void RayScene::_light_tracker_observe(RID p_light_instance, const Light &p_packed, const Vector3 &p_anchor) {
	DDGILightTracker::observe(p_light_instance, p_packed, p_anchor);
}

void RayScene::_light_tracker_end(uint32_t p_fired_before, uint32_t &r_fired, uint32_t &r_pending) {
	DDGILightTracker::end();
	r_fired = DDGILightTracker::stats().fired - p_fired_before;
	r_pending = DDGILightTracker::pending_count();
}
