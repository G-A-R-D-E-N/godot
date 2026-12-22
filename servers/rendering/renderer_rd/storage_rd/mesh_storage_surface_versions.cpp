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

void MeshStorage::_mesh_surface_clear(Mesh *p_mesh, int p_surface) {
	Mesh::Surface &s = *p_mesh->surfaces[p_surface];

	if (s.visbuf_meshlet_count > 0) {
		if (VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists()) {
			pool->unregister_surface(s.visbuf_meshlet_offset, s.visbuf_meshlet_count);
		}
		s.visbuf_meshlet_count = 0;
	}
	s.visbuf_meshlet_offset = 0;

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

const float *MeshStorage::multimesh_get_visbuf_baked_descs(RID p_multimesh, const Transform3D &p_parent_xform, float p_ds_flag, float p_fade, float p_clip_flag, uint32_t p_key, uint32_t &r_count) const {
	MultiMesh *mm = multimesh_owner.get_or_null(p_multimesh);
	if (!mm || mm->xform_format != RSE::MULTIMESH_TRANSFORM_3D || mm->indirect || mm->stride_cache < 12) {
		return nullptr;
	}
	r_count = mm->visible_instances >= 0 ? uint32_t(mm->visible_instances) : uint32_t(mm->instances);
	if (r_count == 0 || r_count > 2048u) {
		return nullptr;
	}
	if (mm->visbuf_baked_version == mm->visbuf_xform_version &&
			mm->visbuf_baked_count == r_count &&
			mm->visbuf_baked_key == p_key &&
			mm->visbuf_baked_fade == p_fade &&
			mm->visbuf_baked_parent == p_parent_xform &&
			mm->visbuf_baked_descs.size() == r_count * 20u) {
		return mm->visbuf_baked_descs.ptr();
	}
	const uint32_t stride = mm->stride_cache;
	const float *xform_data = nullptr;
	if (!mm->data_cache.is_empty()) {
		const uint32_t need = (mm->motion_vectors_current_offset + r_count) * stride;
		xform_data = (uint32_t(mm->data_cache.size()) >= need) ? (mm->data_cache.ptr() + mm->motion_vectors_current_offset * stride) : nullptr;
	} else {
		xform_data = (mm->visbuf_buffer_copy.size() >= r_count * stride) ? mm->visbuf_buffer_copy.ptr() : nullptr;
	}
	if (!xform_data) {
		return nullptr;
	}
	mm->visbuf_baked_descs.resize(r_count * 20u);
	float *dst = mm->visbuf_baked_descs.ptr();
	const Basis &pb = p_parent_xform.basis;
	const float pb00 = float(pb.rows[0][0]), pb01 = float(pb.rows[0][1]), pb02 = float(pb.rows[0][2]);
	const float pb10 = float(pb.rows[1][0]), pb11 = float(pb.rows[1][1]), pb12 = float(pb.rows[1][2]);
	const float pb20 = float(pb.rows[2][0]), pb21 = float(pb.rows[2][1]), pb22 = float(pb.rows[2][2]);
	const float pox = float(p_parent_xform.origin.x), poy = float(p_parent_xform.origin.y), poz = float(p_parent_xform.origin.z);
	const bool ident_basis = (pb00 == 1.0f && pb01 == 0.0f && pb02 == 0.0f && pb10 == 0.0f && pb11 == 1.0f && pb12 == 0.0f && pb20 == 0.0f && pb21 == 0.0f && pb22 == 1.0f);
	for (uint32_t i = 0; i < r_count; i++) {
		const float *d = xform_data + i * stride;
		float *m = dst + i * 20u;
		if (ident_basis) {
			m[0] = d[0];
			m[1] = d[4];
			m[2] = d[8];
			m[3] = 0.0f;
			m[4] = d[1];
			m[5] = d[5];
			m[6] = d[9];
			m[7] = 0.0f;
			m[8] = d[2];
			m[9] = d[6];
			m[10] = d[10];
			m[11] = 0.0f;
			m[12] = pox + d[3];
			m[13] = poy + d[7];
			m[14] = poz + d[11];
			m[15] = 1.0f;
		} else {
			m[0] = pb00 * d[0] + pb01 * d[4] + pb02 * d[8];
			m[1] = pb10 * d[0] + pb11 * d[4] + pb12 * d[8];
			m[2] = pb20 * d[0] + pb21 * d[4] + pb22 * d[8];
			m[3] = 0.0f;
			m[4] = pb00 * d[1] + pb01 * d[5] + pb02 * d[9];
			m[5] = pb10 * d[1] + pb11 * d[5] + pb12 * d[9];
			m[6] = pb20 * d[1] + pb21 * d[5] + pb22 * d[9];
			m[7] = 0.0f;
			m[8] = pb00 * d[2] + pb01 * d[6] + pb02 * d[10];
			m[9] = pb10 * d[2] + pb11 * d[6] + pb12 * d[10];
			m[10] = pb20 * d[2] + pb21 * d[6] + pb22 * d[10];
			m[11] = 0.0f;
			m[12] = pox + pb00 * d[3] + pb01 * d[7] + pb02 * d[11];
			m[13] = poy + pb10 * d[3] + pb11 * d[7] + pb12 * d[11];
			m[14] = poz + pb20 * d[3] + pb21 * d[7] + pb22 * d[11];
			m[15] = 1.0f;
		}
		const float sx2 = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
		const float sy2 = m[4] * m[4] + m[5] * m[5] + m[6] * m[6];
		const float sz2 = m[8] * m[8] + m[9] * m[9] + m[10] * m[10];
		const float max_s2 = MAX(MAX(sx2, sy2), sz2);
		m[16] = (Math::abs(max_s2 - 1.0f) < 1e-4f) ? 1.0f : MAX(Math::sqrt(max_s2), 1e-4f);
		m[17] = p_ds_flag;
		m[18] = p_fade;
		m[19] = p_clip_flag;
	}
	mm->visbuf_baked_parent = p_parent_xform;
	mm->visbuf_baked_count = r_count;
	mm->visbuf_baked_key = p_key;
	mm->visbuf_baked_fade = p_fade;
	mm->visbuf_baked_version = mm->visbuf_xform_version;
	return mm->visbuf_baked_descs.ptr();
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
		const Mesh *mesh = static_cast<MeshStorage *>(p_ud)->mesh_owner.get_or_null(p_mesh);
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
		if (p_token == 0 || p_count == 0) {
			return false;
		}
		Mesh *mesh = static_cast<MeshStorage *>(p_ud)->mesh_owner.get_or_null(p_mesh);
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
