/**************************************************************************/
/*  mesh_storage_surface_versions.cpp                                     */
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

#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"

using namespace RendererRD;

void MeshStorage::_mesh_surface_release_clusters(Mesh::Surface &r_surface) {
	if (r_surface.visbuf_meshlet_count > 0) {
		if (VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists()) {
			pool->unregister_surface(r_surface.visbuf_meshlet_offset, r_surface.visbuf_meshlet_count);
		}
		r_surface.visbuf_meshlet_count = 0;
	}
	r_surface.visbuf_meshlet_offset = 0;
}

void MeshStorage::_mesh_surface_clear(Mesh *p_mesh, int p_surface) {
	Mesh::Surface &s = *p_mesh->surfaces[p_surface];

	_mesh_surface_release_clusters(s);

	if (s.vertex_buffer.is_valid()) {
		RD::get_singleton()->free_rid(s.vertex_buffer);
	}
	if (s.attribute_buffer.is_valid()) {
		RD::get_singleton()->free_rid(s.attribute_buffer);
	}
	if (s.skin_buffer.is_valid()) {
		RD::get_singleton()->free_rid(s.skin_buffer);
	}
	s.inline_version_count.store(0, std::memory_order_relaxed);
	if (s.versions) {
		memfree(s.versions);
	}

	if (s.index_buffer.is_valid()) {
		RD::get_singleton()->free_rid(s.index_buffer);
	}

	if (s.lod_count) {
		for (uint32_t j = 0; j < s.lod_count; j++) {
			if (s.lods[j].index_buffer.is_valid()) {
				RD::get_singleton()->free_rid(s.lods[j].index_buffer);
			}
		}
		memdelete_arr(s.lods);
	}

	if (s.blend_shape_buffer.is_valid()) {
		RD::get_singleton()->free_rid(s.blend_shape_buffer);
	}

	memdelete(p_mesh->surfaces[p_surface]);
}

void MeshStorage::_mesh_surface_get_vertex_arrays_and_format_slow(Mesh::Surface *s, uint64_t p_input_mask, bool p_input_motion_vectors, bool p_point_size_emulated, RID &r_vertex_array_rd, RD::VertexFormatID &r_vertex_format) {
	s->version_lock.lock();

	uint32_t inline_count = s->inline_version_count.load(std::memory_order_relaxed);
	for (uint32_t i = 0; i < inline_count; i++) {
		const Mesh::Surface::Version &v = s->inline_versions[i];
		if (v.input_mask == p_input_mask && v.input_motion_vectors == p_input_motion_vectors && v.point_size_emulated == p_point_size_emulated) {
			r_vertex_format = v.vertex_format;
			r_vertex_array_rd = v.vertex_array;
			s->version_lock.unlock();
			return;
		}
	}

	for (uint32_t i = 0; i < s->version_count; i++) {
		if (s->versions[i].input_mask != p_input_mask || s->versions[i].input_motion_vectors != p_input_motion_vectors || s->versions[i].point_size_emulated != p_point_size_emulated) {
			continue;
		}
		r_vertex_format = s->versions[i].vertex_format;
		r_vertex_array_rd = s->versions[i].vertex_array;
		s->version_lock.unlock();
		return;
	}

	if (inline_count < Mesh::Surface::INLINE_VERSION_COUNT) {
		_mesh_surface_generate_version_for_input_mask(s->inline_versions[inline_count], s, p_input_mask, p_input_motion_vectors, p_point_size_emulated);
		r_vertex_format = s->inline_versions[inline_count].vertex_format;
		r_vertex_array_rd = s->inline_versions[inline_count].vertex_array;
		s->inline_version_count.store(inline_count + 1, std::memory_order_release);
	} else {
		uint32_t version = s->version_count;
		s->version_count++;
		s->versions = (Mesh::Surface::Version *)memrealloc(s->versions, sizeof(Mesh::Surface::Version) * s->version_count);
		_mesh_surface_generate_version_for_input_mask(s->versions[version], s, p_input_mask, p_input_motion_vectors, p_point_size_emulated);
		r_vertex_format = s->versions[version].vertex_format;
		r_vertex_array_rd = s->versions[version].vertex_array;
	}

	s->version_lock.unlock();
}

void MeshStorage::_mesh_instance_surface_get_vertex_arrays_and_format_slow(Mesh::Surface *s, MeshInstance::Surface *mis, const SurfaceVersionKey &p_key, RID &r_vertex_array_rd, RD::VertexFormatID &r_vertex_format) {
	s->version_lock.lock();

	uint32_t inline_count = mis->inline_version_count.load(std::memory_order_relaxed);
	for (uint32_t i = 0; i < inline_count; i++) {
		const Mesh::Surface::Version &v = mis->inline_versions[i];
		if (v.input_mask == p_key.input_mask && v.input_motion_vectors == p_key.input_motion_vectors && v.point_size_emulated == p_key.point_size_emulated && v.current_buffer == p_key.current_buffer && v.previous_buffer == p_key.previous_buffer) {
			r_vertex_format = v.vertex_format;
			r_vertex_array_rd = v.vertex_array;
			s->version_lock.unlock();
			return;
		}
	}

	for (uint32_t i = 0; i < mis->version_count; i++) {
		const Mesh::Surface::Version &v = mis->versions[i];
		if (v.input_mask != p_key.input_mask || v.input_motion_vectors != p_key.input_motion_vectors || v.point_size_emulated != p_key.point_size_emulated || v.current_buffer != p_key.current_buffer || v.previous_buffer != p_key.previous_buffer) {
			continue;
		}
		r_vertex_format = v.vertex_format;
		r_vertex_array_rd = v.vertex_array;
		s->version_lock.unlock();
		return;
	}

	if (inline_count < Mesh::Surface::INLINE_VERSION_COUNT) {
		_mesh_surface_generate_version_for_input_mask(mis->inline_versions[inline_count], s, p_key.input_mask, p_key.input_motion_vectors, p_key.point_size_emulated, mis, p_key.current_buffer, p_key.previous_buffer);
		r_vertex_format = mis->inline_versions[inline_count].vertex_format;
		r_vertex_array_rd = mis->inline_versions[inline_count].vertex_array;
		mis->inline_version_count.store(inline_count + 1, std::memory_order_release);
	} else {
		uint32_t version = mis->version_count;
		mis->version_count++;
		mis->versions = (Mesh::Surface::Version *)memrealloc(mis->versions, sizeof(Mesh::Surface::Version) * mis->version_count);
		_mesh_surface_generate_version_for_input_mask(mis->versions[version], s, p_key.input_mask, p_key.input_motion_vectors, p_key.point_size_emulated, mis, p_key.current_buffer, p_key.previous_buffer);
		r_vertex_format = mis->versions[version].vertex_format;
		r_vertex_array_rd = mis->versions[version].vertex_array;
	}

	s->version_lock.unlock();
}

const float *MeshStorage::multimesh_get_visbuf_xforms(RID p_multimesh, uint32_t &r_count, uint32_t &r_stride) const {
	MultiMesh *mm = multimesh_owner.get_or_null(p_multimesh);
	if (!mm || mm->xform_format != RSE::MULTIMESH_TRANSFORM_3D || mm->indirect || mm->stride_cache < 12) {
		return nullptr;
	}
	r_count = mm->visible_instances >= 0 ? uint32_t(mm->visible_instances) : uint32_t(mm->instances);
	r_stride = mm->stride_cache;
	if (r_count == 0) {
		return nullptr;
	}
	if (!mm->data_cache.is_empty()) {
		const uint32_t need = (mm->motion_vectors_current_offset + r_count) * r_stride;
		return (uint32_t(mm->data_cache.size()) >= need) ? (mm->data_cache.ptr() + mm->motion_vectors_current_offset * r_stride) : nullptr;
	}
	return (mm->visbuf_buffer_copy.size() >= r_count * r_stride) ? mm->visbuf_buffer_copy.ptr() : nullptr;
}

bool MeshStorage::mesh_surface_waits_for_cluster_room(void *p_surface) {
	const Mesh::Surface *s = reinterpret_cast<const Mesh::Surface *>(p_surface);
	const VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists();
	return pool && s && s->visbuf_meshlet_count == 0 && s->visbuf_meshlet_offset != 0 && pool->waits_for_room(s->visbuf_meshlet_offset);
}

void MeshStorage::drain_visbuf_completed_builds() {
	VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists();
	MeshStorage *ms = get_singleton();
	if (!pool || !ms) {
		return;
	}
	VisbufGeometryPool::CommitTarget target;
	target.userdata = ms;
	target.is_token_valid = [](void *p_ud, RID p_mesh, uint32_t p_token) -> bool {
		if (p_token == 0) {
			return false;
		}
		MeshStorage *storage = static_cast<MeshStorage *>(p_ud);
		if (!storage->mesh_owner.owns(p_mesh)) {
			return false;
		}
		MutexLock lock(storage->mesh_surfaces_mutex);
		const Mesh *mesh = storage->mesh_owner.get_or_null(p_mesh);
		if (!mesh) {
			return false;
		}
		for (uint32_t i = 0; i < mesh->surface_count; i++) {
			const Mesh::Surface *s = mesh->surfaces[i];
			if (s && s->visbuf_meshlet_count == 0 && s->visbuf_meshlet_offset == p_token) {
				return true;
			}
		}
		return false;
	};
	target.commit = [](void *p_ud, RID p_mesh, uint32_t p_token, uint32_t p_offset, uint32_t p_count) -> bool {
		if (p_token == 0) {
			return false;
		}
		MeshStorage *storage = static_cast<MeshStorage *>(p_ud);
		if (!storage->mesh_owner.owns(p_mesh)) {
			return false;
		}
		MutexLock lock(storage->mesh_surfaces_mutex);
		Mesh *mesh = storage->mesh_owner.get_or_null(p_mesh);
		if (!mesh) {
			return false;
		}
		for (uint32_t i = 0; i < mesh->surface_count; i++) {
			Mesh::Surface *s = mesh->surfaces[i];
			if (s && s->visbuf_meshlet_count == 0 && s->visbuf_meshlet_offset == p_token) {
				s->visbuf_meshlet_offset = p_offset;
				s->visbuf_meshlet_count = p_count;
				return true;
			}
		}
		return false;
	};
	pool->drain_completed_builds(target);
}
