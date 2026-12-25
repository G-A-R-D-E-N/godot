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

#include "core/os/os.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_surface_buffers.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"

#define XXH_INLINE_ALL
#include "thirdparty/zstd/common/xxhash.h"

using namespace RendererRD;

MeshStorage::BufferContent MeshStorage::_get_buffer_content(SurfaceBufferKind p_kind, const Vector<uint8_t> &p_data) {
	BufferContent content;
	content.part[0] = XXH64(p_data.ptr(), p_data.size(), 0);
	content.part[1] = XXH64(p_data.ptr(), p_data.size(), 0x9E3779B97F4A7C15ULL);
	content.size = p_data.size();
	content.kind = p_kind;
	return content;
}

RID MeshStorage::_create_buffer(SurfaceBufferKind p_kind, const Vector<uint8_t> &p_data, uint32_t p_size, BitField<RD::BufferCreationBits> p_flags) {
	if (p_kind == SURFACE_BUFFER_VERTEX) {
		return RD::get_singleton()->vertex_buffer_create(p_size, p_data, p_flags);
	}
	const bool wide = p_kind == SURFACE_BUFFER_INDEX_32;
	return RD::get_singleton()->index_buffer_create(p_size / (wide ? 4 : 2), wide ? RD::INDEX_BUFFER_FORMAT_UINT32 : RD::INDEX_BUFFER_FORMAT_UINT16, p_data, false, p_flags);
}

RID MeshStorage::_create_surface_buffer(SurfaceBufferKind p_kind, const Vector<uint8_t> &p_data, BitField<RD::BufferCreationBits> p_flags, bool p_share) {
	if (!p_share || p_data.is_empty()) {
		return _create_buffer(p_kind, p_data, p_data.size(), p_flags);
	}
	return _create_shared_buffer(_get_buffer_content(p_kind, p_data), p_data, p_flags);
}

RID MeshStorage::_create_shared_buffer(const BufferContent &p_content, const Vector<uint8_t> &p_data, BitField<RD::BufferCreationBits> p_flags) {
	{
		MutexLock lock(shared_buffers_mutex);
		if (const RID *held = buffers_by_content.getptr(p_content)) {
			shared_buffers[*held].users++;
			shared_buffer_uses++;
			shared_buffer_bytes += p_content.size;
			return *held;
		}
	}
	const RID made = _create_buffer(SurfaceBufferKind(p_content.kind), p_data, p_data.size(), p_flags);
	if (made.is_valid()) {
		MutexLock lock(shared_buffers_mutex);
		if (!buffers_by_content.has(p_content)) {
			buffers_by_content.insert(p_content, made);
			shared_buffers.insert(made, { p_content, 1u });
		}
	}
	return made;
}

MeshStorage::WaitingBuffer MeshStorage::_hold_buffer_bytes(SurfaceBufferKind p_kind, const Vector<uint8_t> &p_data) {
	WaitingBuffer waiting;
	if (p_data.is_empty()) {
		return waiting;
	}
	waiting.content = _get_buffer_content(p_kind, p_data);
	MutexLock lock(shared_buffers_mutex);
	HeldBytes *held = held_bytes_by_content.getptr(waiting.content);
	if (!held) {
		held = &held_bytes_by_content.insert(waiting.content, { p_data, 0u })->value;
	}
	held->users++;
	waiting.bytes = held->bytes;
	return waiting;
}

void MeshStorage::_hold_vertex_bytes(Mesh::Surface &r_surface, const Vector<uint8_t> &p_data) {
	uint32_t position_stride = 0;
	_mesh_surface_generate_vertex_format(r_surface.format, 0, false, false, false, position_stride);
	const int64_t position_bytes = int64_t(position_stride) * r_surface.vertex_count;
	if (!r_surface.waiting->makes_parts || !(r_surface.format & RSE::ARRAY_FORMAT_NORMAL) || position_bytes >= p_data.size()) {
		r_surface.waiting->vertex = _hold_buffer_bytes(SURFACE_BUFFER_VERTEX, p_data);
		return;
	}
	r_surface.waiting->vertex = _hold_buffer_bytes(SURFACE_BUFFER_VERTEX, p_data.slice(0, position_bytes));
	r_surface.waiting->normal = _hold_buffer_bytes(SURFACE_BUFFER_VERTEX, p_data.slice(position_bytes));
}

void MeshStorage::_drop_waiting_buffers(Mesh::Surface &r_surface, uint32_t p_parts) {
	if (!r_surface.waiting) {
		return;
	}
	WaitingBuffers &waiting = *r_surface.waiting;
	{
		MutexLock lock(shared_buffers_mutex);
		const auto drop = [&](WaitingBuffer &r_waiting) {
			if (r_waiting.bytes.is_empty()) {
				return;
			}
			r_waiting.bytes = Vector<uint8_t>();
			HeldBytes *held = held_bytes_by_content.getptr(r_waiting.content);
			if (held && --held->users == 0u) {
				held_bytes_by_content.erase(r_waiting.content);
			}
		};
		if (p_parts & SURFACE_PART_SHAPE) {
			drop(waiting.vertex);
			drop(waiting.index);
			for (WaitingBuffer &lod : waiting.lods) {
				drop(lod);
			}
		}
		if (p_parts & SURFACE_PART_NORMAL) {
			drop(waiting.normal);
		}
		if (p_parts & SURFACE_PART_ATTRIBUTE) {
			drop(waiting.attribute);
		}
	}
	if ((r_surface.waiting_parts.load(std::memory_order_relaxed) & ~p_parts) == 0u) {
		memdelete(r_surface.waiting);
		r_surface.waiting = nullptr;
	}
}

uint32_t MeshStorage::_get_waiting_buffer_bytes(const Mesh::Surface &p_surface, RenderingServerTypes::SurfaceData &r_data, Vector<uint8_t> &r_normals) {
	if (!p_surface.waiting_parts.load(std::memory_order_acquire)) {
		return 0;
	}
	MutexLock lock(waiting_buffers_mutex);
	const uint32_t parts = p_surface.waiting_parts.load(std::memory_order_relaxed);
	if (parts & SURFACE_PART_SHAPE) {
		r_data.vertex_data = p_surface.waiting->vertex.bytes;
		r_data.index_data = p_surface.waiting->index.bytes;
		for (uint32_t i = 0; i < p_surface.lod_count; i++) {
			r_data.lods.write[i].index_data = p_surface.waiting->lods[i].bytes;
		}
	}
	if (parts & SURFACE_PART_NORMAL) {
		r_normals = p_surface.waiting->normal.bytes;
	}
	if (parts & SURFACE_PART_ATTRIBUTE) {
		r_data.attribute_data = p_surface.waiting->attribute.bytes;
	}
	return parts;
}

uint32_t MeshStorage::_get_parts_of_inputs(uint64_t p_input_mask) {
	constexpr uint64_t ATTRIBUTES = RSE::ARRAY_FORMAT_COLOR | RSE::ARRAY_FORMAT_TEX_UV | RSE::ARRAY_FORMAT_TEX_UV2 | RSE::ARRAY_FORMAT_CUSTOM0 | RSE::ARRAY_FORMAT_CUSTOM1 | RSE::ARRAY_FORMAT_CUSTOM2 | RSE::ARRAY_FORMAT_CUSTOM3;
	uint32_t parts = SURFACE_PART_SHAPE;
	parts |= (p_input_mask & RSE::ARRAY_FORMAT_NORMAL) ? uint32_t(SURFACE_PART_NORMAL) : 0u;
	parts |= (p_input_mask & ATTRIBUTES) ? uint32_t(SURFACE_PART_ATTRIBUTE) : 0u;
	return parts;
}

void MeshStorage::_make_waiting_buffers(Mesh::Surface &r_surface, uint32_t p_parts, bool p_for_draw) {
	MutexLock lock(waiting_buffers_mutex);
	const uint32_t waiting_parts = r_surface.waiting_parts.load(std::memory_order_relaxed);
	if (!(waiting_parts & p_parts)) {
		return;
	}
	constexpr uint64_t DRAW_RETRY_MSEC = 5000;
	const uint64_t now_msec = OS::get_singleton()->get_ticks_msec();
	if (p_for_draw && now_msec < r_surface.waiting->next_draw_try_msec) {
		p_parts &= ~r_surface.waiting->failed_parts;
		if (!(waiting_parts & p_parts)) {
			return;
		}
	} else {
		r_surface.waiting->failed_parts = 0;
	}
	const bool makes_parts = r_surface.waiting->makes_parts;
	const uint32_t parts = makes_parts ? waiting_parts & p_parts : waiting_parts;
	uint32_t made = parts;
	const auto make = [&](const WaitingBuffer &p_waiting) {
		return p_waiting.bytes.is_empty() ? RID() : _create_shared_buffer(p_waiting.content, p_waiting.bytes, 0);
	};
	const auto make_array = [](RID p_buffer, uint32_t p_count) {
		return p_buffer.is_valid() ? RD::get_singleton()->index_array_create(p_buffer, 0, p_count) : RID();
	};
	if (parts & SURFACE_PART_SHAPE) {
		r_surface.vertex_buffer = make(r_surface.waiting->vertex);
		r_surface.index_buffer = make(r_surface.waiting->index);
		r_surface.index_array = make_array(r_surface.index_buffer, r_surface.index_count);
		for (uint32_t i = 0; i < r_surface.lod_count; i++) {
			r_surface.lods[i].index_buffer = make(r_surface.waiting->lods[i]);
			r_surface.lods[i].index_array = make_array(r_surface.lods[i].index_buffer, r_surface.lods[i].index_count);
		}
	}
	if (parts & SURFACE_PART_NORMAL) {
		r_surface.normal_buffer = make(r_surface.waiting->normal);
		made &= r_surface.normal_buffer.is_null() ? ~uint32_t(SURFACE_PART_NORMAL) : UINT32_MAX;
	}
	if (parts & SURFACE_PART_ATTRIBUTE) {
		r_surface.attribute_buffer = make(r_surface.waiting->attribute);
		made &= makes_parts && r_surface.attribute_buffer.is_null() ? ~uint32_t(SURFACE_PART_ATTRIBUTE) : UINT32_MAX;
	}
	const uint32_t left = waiting_parts & ~made;
	_drop_waiting_buffers(r_surface, made);
	const MeshSurfaceBufferCheck buffers = mesh_surface_check_buffers(r_surface);
	const uint32_t not_wanted_yet = (left & SURFACE_PART_ATTRIBUTE) ? 1u : 0u;
	if (unlikely(buffers.made + not_wanted_yet != buffers.wanted)) {
		_free_surface_arrays(r_surface);
		r_surface.buffers_failed = true;
		ERR_PRINT_ONCE(vformat("The %s buffer of a mesh surface could not be created at its first use. The surface will not be drawn.", buffers.first_missing));
	} else if (unlikely(made != parts)) {
		r_surface.waiting->failed_parts |= parts & ~made;
		r_surface.waiting->next_draw_try_msec = now_msec + DRAW_RETRY_MSEC;
		ERR_PRINT_ONCE("The normals or the attributes of a mesh surface could not be created at their first use. The surface is not drawn by shaders that read them until there is room again.");
	}
	r_surface.waiting_parts.store(left, std::memory_order_release);
}

bool MeshStorage::_join_vertex_buffer(Mesh *p_mesh, Mesh::Surface &r_surface) {
	_need_surface_buffers(&r_surface, SURFACE_PARTS_ALL);
	if (r_surface.normal_buffer.is_null()) {
		return !(r_surface.waiting_parts.load(std::memory_order_relaxed) & SURFACE_PART_NORMAL);
	}
	uint32_t position_stride = 0;
	_mesh_surface_generate_vertex_format(r_surface.format, 0, false, false, false, position_stride);
	const uint32_t position_bytes = position_stride * r_surface.vertex_count;
	const RID joined = _create_buffer(SURFACE_BUFFER_VERTEX, Vector<uint8_t>(), r_surface.vertex_buffer_size, 0);
	ERR_FAIL_COND_V(joined.is_null(), false);
	if (RD::get_singleton()->buffer_copy(r_surface.vertex_buffer, joined, 0, 0, position_bytes) != OK || RD::get_singleton()->buffer_copy(r_surface.normal_buffer, joined, 0, position_bytes, r_surface.vertex_buffer_size - position_bytes) != OK) {
		RD::get_singleton()->free_rid(joined);
		return false;
	}
	_free_surface_arrays(r_surface);
	_free_surface_buffer(r_surface.vertex_buffer);
	_free_surface_buffer(r_surface.normal_buffer);
	r_surface.vertex_buffer = joined;
	r_surface.normal_buffer = RID();
	_note_surface_arrays_changed(p_mesh, r_surface);
	return true;
}

void MeshStorage::_note_surface_arrays_changed(Mesh *p_mesh, Mesh::Surface &r_surface) {
	if (r_surface.index_buffer.is_valid()) {
		r_surface.index_array = RD::get_singleton()->index_array_create(r_surface.index_buffer, 0, r_surface.index_count);
		for (uint32_t i = 0; i < r_surface.lod_count; i++) {
			r_surface.lods[i].index_array = RD::get_singleton()->index_array_create(r_surface.lods[i].index_buffer, 0, r_surface.lods[i].index_count);
		}
	}
	p_mesh->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_MESH);
	for (Mesh *owner : p_mesh->shadow_owners) {
		owner->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_MESH);
	}
}

void MeshStorage::_log_surface_bytes() {
	static uint64_t next_msec = 0;
	const uint64_t now_msec = OS::get_singleton()->get_ticks_msec();
	if (now_msec < next_msec) {
		return;
	}
	next_msec = now_msec + 15000;
	enum { DRAWN, SHAPE_ONLY, NOT_ON_CARD, WITH_BONES, WITH_STORAGE, CHANGED_OFTEN, OTHER, KIND_MAX };
	static const char *names[KIND_MAX] = { "drawn", "shape_only", "not_on_card", "bones", "storage", "changed_often", "other" };
	uint32_t counts[KIND_MAX] = {};
	uint64_t bytes[KIND_MAX] = {};
	HashSet<RID> seen;
	uint64_t kind_bytes = 0;
	const auto add = [&](RID p_buffer, uint64_t p_bytes) {
		if (p_buffer.is_valid() && !seen.has(p_buffer)) {
			seen.insert(p_buffer);
			kind_bytes += p_bytes;
		}
	};
	for (const RID &rid : mesh_owner.get_owned_list()) {
		const Mesh *mesh = mesh_owner.get_or_null(rid);
		for (uint32_t i = 0; mesh != nullptr && i < mesh->surface_count; i++) {
			const Mesh::Surface &s = *mesh->surfaces[i];
			const uint32_t waiting = s.waiting_parts.load(std::memory_order_relaxed);
			uint32_t kind = OTHER;
			if (s.skin_buffer.is_valid() || mesh->blend_shape_count > 0) {
				kind = WITH_BONES;
			} else if (s.format & RSE::ARRAY_FLAG_USE_STORAGE_BUFFER) {
				kind = WITH_STORAGE;
			} else if (s.format & RSE::ARRAY_FLAG_USE_DYNAMIC_UPDATE) {
				kind = CHANGED_OFTEN;
			} else if (s.shares_buffers) {
				kind = (waiting & SURFACE_PART_SHAPE) ? NOT_ON_CARD : (waiting != 0u ? SHAPE_ONLY : DRAWN);
			}
			kind_bytes = 0;
			add(s.vertex_buffer, s.vertex_buffer_size);
			add(s.attribute_buffer, s.attribute_buffer_size);
			add(s.skin_buffer, s.skin_buffer_size);
			add(s.index_buffer, s.index_buffer_size);
			for (uint32_t j = 0; j < s.lod_count; j++) {
				add(s.lods[j].index_buffer, s.lods[j].index_buffer_size);
			}
			counts[kind]++;
			bytes[kind] += kind == NOT_ON_CARD ? uint64_t(s.vertex_buffer_size) + s.attribute_buffer_size + s.index_buffer_size : kind_bytes;
		}
	}
	uint32_t instance_buffers = 0;
	uint64_t instance_bytes = 0;
	for (const RID &rid : mesh_instance_owner.get_owned_list()) {
		const MeshInstance *mi = mesh_instance_owner.get_or_null(rid);
		for (uint32_t i = 0; mi != nullptr && i < mi->surfaces.size(); i++) {
			for (const RID &buffer : mi->surfaces[i].vertex_buffer) {
				if (buffer.is_valid()) {
					instance_buffers++;
					instance_bytes += mi->mesh->surfaces[i]->vertex_buffer_size;
				}
			}
		}
	}
	String line;
	for (uint32_t i = 0; i < KIND_MAX; i++) {
		line += vformat(" %s=%d/%.1fMB", names[i], counts[i], double(bytes[i]) / 1048576.0);
	}
	print_line(vformat("[GARDEN_MESH_BYTES] at_ms=%d", now_msec) + line + vformat(" moving_copies=%d/%.1fMB", instance_buffers, double(instance_bytes) / 1048576.0));
}

void MeshStorage::_free_surface_buffer(RID p_buffer) {
	{
		MutexLock lock(shared_buffers_mutex);
		if (SharedBuffer *held = shared_buffers.getptr(p_buffer)) {
			if (held->users > 1u) {
				held->users--;
				shared_buffer_uses--;
				shared_buffer_bytes -= held->content.size;
				return;
			}
			buffers_by_content.erase(held->content);
			shared_buffers.erase(p_buffer);
		}
	}
	RD::get_singleton()->free_rid(p_buffer);
}

bool MeshStorage::_own_surface_buffer(Mesh *p_mesh, Mesh::Surface &r_surface, RID &r_buffer, SurfaceBufferKind p_kind) {
	uint32_t size = 0;
	{
		MutexLock lock(shared_buffers_mutex);
		SharedBuffer *held = shared_buffers.getptr(r_buffer);
		if (!held) {
			return true;
		}
		if (held->users == 1u) {
			buffers_by_content.erase(held->content);
			shared_buffers.erase(r_buffer);
			return true;
		}
		size = held->content.size;
	}
	const RID own = _create_buffer(p_kind, Vector<uint8_t>(), size, 0);
	ERR_FAIL_COND_V(own.is_null(), false);
	if (RD::get_singleton()->buffer_copy(r_buffer, own, 0, 0, size) != OK) {
		RD::get_singleton()->free_rid(own);
		return false;
	}
	_free_surface_arrays(r_surface);
	const RID before = r_buffer;
	r_buffer = own;
	_free_surface_buffer(before);
	_note_surface_arrays_changed(p_mesh, r_surface);
	return true;
}

void MeshStorage::_free_surface_arrays(Mesh::Surface &r_surface) {
	if (!r_surface.shares_buffers) {
		return;
	}
	const auto free_array = [](RID &r_array) {
		if (r_array.is_valid()) {
			RD::get_singleton()->free_rid(r_array);
			r_array = RID();
		}
	};
	r_surface.version_lock.lock();
	const uint32_t inline_count = r_surface.inline_version_count.load(std::memory_order_relaxed);
	r_surface.inline_version_count.store(0, std::memory_order_release);
	for (uint32_t i = 0; i < inline_count; i++) {
		free_array(r_surface.inline_versions[i].vertex_array);
	}
	for (uint32_t i = 0; i < r_surface.version_count; i++) {
		free_array(r_surface.versions[i].vertex_array);
	}
	r_surface.version_count = 0;
	if (r_surface.versions) {
		memfree(r_surface.versions);
		r_surface.versions = nullptr;
	}
	r_surface.version_lock.unlock();
	free_array(r_surface.index_array);
	for (uint32_t i = 0; i < r_surface.lod_count; i++) {
		free_array(r_surface.lods[i].index_array);
	}
}

void MeshStorage::print_shared_buffers() {
	MutexLock lock(shared_buffers_mutex);
	uint64_t held_bytes = 0;
	for (const KeyValue<RID, SharedBuffer> &held : shared_buffers) {
		held_bytes += held.value.content.size;
	}
	uint64_t waiting_bytes = 0;
	for (const KeyValue<BufferContent, HeldBytes> &held : held_bytes_by_content) {
		waiting_bytes += held.key.size;
	}
	print_line(vformat("[GARDEN_MESH_SHARE] buffers=%d held_mb=%.1f more_uses=%d saved_mb=%.1f waiting=%d waiting_mb=%.1f", shared_buffers.size(), double(held_bytes) / 1048576.0, shared_buffer_uses, double(shared_buffer_bytes) / 1048576.0, held_bytes_by_content.size(), double(waiting_bytes) / 1048576.0));
}

void MeshStorage::_mesh_surface_release_clusters(Mesh::Surface &r_surface) {
	if (r_surface.visbuf_meshlet_count > 0) {
		if (VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists()) {
			pool->unregister_surface(r_surface.visbuf_meshlet_offset, r_surface.visbuf_meshlet_count, &r_surface);
		}
		r_surface.visbuf_meshlet_count = 0;
	}
	r_surface.visbuf_meshlet_offset = 0;
	r_surface.visbuf_tree_error = 0.0f;
}

void MeshStorage::_mesh_surface_clear(Mesh *p_mesh, int p_surface) {
	Mesh::Surface &s = *p_mesh->surfaces[p_surface];

	_mesh_surface_release_clusters(s);
	_drop_waiting_buffers(s);
	_free_surface_arrays(s);

	if (s.vertex_buffer.is_valid()) {
		_free_surface_buffer(s.vertex_buffer);
	}
	if (s.normal_buffer.is_valid()) {
		_free_surface_buffer(s.normal_buffer);
	}
	if (s.attribute_buffer.is_valid()) {
		_free_surface_buffer(s.attribute_buffer);
	}
	if (s.skin_buffer.is_valid()) {
		RD::get_singleton()->free_rid(s.skin_buffer);
	}
	s.inline_version_count.store(0, std::memory_order_relaxed);
	if (s.versions) {
		memfree(s.versions);
	}

	if (s.index_buffer.is_valid()) {
		_free_surface_buffer(s.index_buffer);
	}

	if (s.lod_count) {
		for (uint32_t j = 0; j < s.lod_count; j++) {
			if (s.lods[j].index_buffer.is_valid()) {
				_free_surface_buffer(s.lods[j].index_buffer);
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
	if (unlikely(mesh_surface_lacks_inputs(s, p_input_mask))) {
		_make_waiting_buffers(*s, _get_parts_of_inputs(p_input_mask), true);
	}
	if (unlikely(mesh_surface_lacks_inputs(s, p_input_mask))) {
		uint32_t position_stride = 0;
		r_vertex_format = _mesh_surface_generate_vertex_format(s->format, p_input_mask, false, p_input_motion_vectors, p_point_size_emulated, position_stride);
		r_vertex_array_rd = RID();
		return;
	}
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
	_need_surface_buffers(s, _get_parts_of_inputs(p_key.input_mask));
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
	const VisbufGeometryPool::SetClusters set_clusters = [](void *p_surface, uint32_t p_offset, uint32_t p_count, float p_tree_error) {
		Mesh::Surface *s = static_cast<Mesh::Surface *>(p_surface);
		s->visbuf_meshlet_offset = p_offset;
		s->visbuf_meshlet_count = p_count;
		s->visbuf_tree_error = p_tree_error;
	};
	if (pool->prepare_steps()) {
		MutexLock lock(ms->mesh_surfaces_mutex);
		pool->apply_steps(set_clusters);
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
				s->visbuf_tree_error = p_count > 0 ? VisbufGeometryPool::get_singleton()->add_step_user(p_offset, s) : 0.0f;
				return true;
			}
		}
		return false;
	};
	const bool locks_once = VisbufGeometryPool::spreads_new_trees() && pool->has_finished_trees();
	if (locks_once) {
		ms->mesh_surfaces_mutex.lock();
	}
	pool->drain_completed_builds(target);
	if (locks_once) {
		ms->mesh_surfaces_mutex.unlock();
	}
	if (pool->has_new_tree_errors()) {
		MutexLock lock(ms->mesh_surfaces_mutex);
		pool->even_tree_errors(set_clusters);
	}
}
