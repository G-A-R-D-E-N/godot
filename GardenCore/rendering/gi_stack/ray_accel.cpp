/**************************************************************************/
/*  ray_accel.cpp                                                         */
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

#include "ray_accel.h"

#include "core/os/os.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

using namespace RendererRD;

BitField<RD::AccelerationStructureInstanceFlagBits> RayAccel::instance_flags(uint32_t p_class) {
	uint32_t flags = RD::ACCELERATION_STRUCTURE_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT;
	if (p_class == RayScene::INSTANCE_CLASS_CANDIDATE) {
		flags |= RD::ACCELERATION_STRUCTURE_INSTANCE_FORCE_NO_OPAQUE_BIT;
	} else if (p_class == RayScene::INSTANCE_CLASS_OPAQUE) {
		flags |= RD::ACCELERATION_STRUCTURE_INSTANCE_FORCE_OPAQUE_BIT;
	}
	return BitField<RD::AccelerationStructureInstanceFlagBits>(flags);
}

RayAccel::~RayAccel() {
	reset();
	if (gather_shader) {
		if (gather_pipeline.is_valid()) {
			RD::get_singleton()->free_rid(gather_pipeline);
		}
		gather_shader->version_free(gather_version);
		memdelete(gather_shader);
		gather_shader = nullptr;
	}
}

void RayAccel::_release(RID p_rid) {
	RD::get_singleton()->free_rid(p_rid);
	counters.rids_freed++;
}

void RayAccel::_free_blas(Blas &r_blas) {
	if (r_blas.blas.is_valid()) {
		_release(r_blas.blas);
		r_blas.blas = RID();
	}
	if (r_blas.soup.is_valid()) {
		_release(r_blas.soup);
		r_blas.soup = RID();
	}
	if (r_blas.omm.micromap.is_valid()) {
		counters.omm_storage_bytes -= MIN(counters.omm_storage_bytes, r_blas.omm.storage_bytes);
		RayOmm::free_micromap(r_blas.omm);
	}
	counters.soup_bytes -= MIN(counters.soup_bytes, uint64_t(r_blas.soup_bytes));
	r_blas.soup_bytes = 0;
	counters.blas_storage_bytes -= MIN(counters.blas_storage_bytes, r_blas.storage_bytes);
	r_blas.storage_bytes = 0;
	if (!r_blas.failed) {
		counters.triangles -= MIN(counters.triangles, uint64_t(r_blas.triangles));
	}
	if (r_blas.released) {
		counters.blas_released -= MIN(counters.blas_released, 1u);
		r_blas.released = false;
	}
	if (r_blas.compacting) {
		counters.blas_compacting -= MIN(counters.blas_compacting, 1u);
		r_blas.compacting = false;
	}
	if (r_blas.compacted) {
		counters.blas_compacted -= MIN(counters.blas_compacted, 1u);
		r_blas.compacted = false;
	}
	if (r_blas.geometries > 1) {
		counters.blas_split -= MIN(counters.blas_split, 1u);
	}
	counters.blas_geometries -= MIN(counters.blas_geometries, r_blas.geometries);
	r_blas.geometries = 0;
	counters.blas_freed_total++;
	counters.blas_freed_frame++;
	blas_changed = true;
	blas_topology_generation++;
}

void RayAccel::_free_tlas() {
	if (tlas.is_valid()) {
		_release(tlas);
		tlas = RID();
	}
	tlas_capacity = 0;
	tlas_built = false;
	counters.tlas_capacity = 0;
}

void RayAccel::reset() {
	_free_tlas();
	for (KeyValue<RID, Skinned> &entry : skinned) {
		_free_skinned(entry.value);
	}
	skinned.clear();
	for (KeyValue<RID, Gather> &entry : gathers) {
		if (entry.value.table.is_valid()) {
			_release(entry.value.table);
		}
	}
	gathers.clear();
	counters.skinned_count = 0;
	counters.skinned_soup_bytes = 0;
	counters.skinned_storage_bytes = 0;
	for (KeyValue<BlasKey, Blas> &entry : blases) {
		if (entry.value.blas.is_valid()) {
			_release(entry.value.blas);
		}
	}
	for (KeyValue<BlasKey, Blas> &entry : blases) {
		if (entry.value.soup.is_valid()) {
			_release(entry.value.soup);
		}
		if (entry.value.omm.micromap.is_valid()) {
			RayOmm::free_micromap(entry.value.omm);
		}
	}
	blases.clear();
	omm_alpha_cache.clear();
	counters.omm_storage_bytes = 0;
	counters.soup_bytes = 0;
	counters.blas_storage_bytes = 0;
	counters.triangles = 0;
	counters.blas_released = 0;
	counters.blas_compacted = 0;
	counters.blas_compacting = 0;
	compact_pending.clear();
	counters.blas_count = 0;
	counters.blas_split = 0;
	counters.blas_geometries = 0;
	counters.instances_in_tlas = 0;
	blas_changed = true;
	blas_topology_generation++;
}

void RayAccel::begin_frame(const Limits &p_limits) {
	limits = p_limits;
	limits.max_instances = MAX(limits.max_instances, 1u);
	limits.blas_per_frame = MAX(limits.blas_per_frame, 1u);
	limits.blas_triangles_per_frame = MAX(limits.blas_triangles_per_frame, 1u);
	counters.frames++;
	counters.blas_built_frame = 0;
	counters.blas_frame_us = 0;
	counters.blas_deferred_frame = 0;
	counters.blas_freed_frame = 0;
	counters.triangles_built_frame = 0;
	counters.skinned_refit_frame = 0;
	counters.skinned_rebuilt_frame = 0;
	counters.skinned_waiting_frame = 0;
	deferred_seen.clear();
	if (!omm_alpha_cache.is_empty() && !RayOmm::is_hardware_omm_active()) {
		omm_alpha_cache.clear();
	}
	_finish_compactions();
	_retire_unused_omm_blases();
}

void RayAccel::_retire_unused_omm_blases() {
	const uint64_t render_frame = RSG::rasterizer ? RSG::rasterizer->get_frame_number() : counters.frames;
	LocalVector<BlasKey> to_erase;
	for (const KeyValue<BlasKey, Blas> &entry : blases) {
		if (entry.key.omm_signature != 0 && render_frame > entry.value.last_used_frame + OMM_BLAS_RETIRE_FRAMES) {
			to_erase.push_back(entry.key);
		}
	}
	if (to_erase.is_empty()) {
		return;
	}
	for (const BlasKey &key : to_erase) {
		Blas *blas = blases.getptr(key);
		if (blas != nullptr) {
			_free_blas(*blas);
			blases.erase(key);
		}
	}
	counters.blas_count = blases.size();
}

void RayAccel::_finish_compactions() {
	if (compact_pending.is_empty()) {
		return;
	}
	RD *rd = RD::get_singleton();
	uint32_t finished = 0;
	uint32_t kept = 0;
	for (uint32_t i = 0; i < compact_pending.size(); i++) {
		const CompactPending pending = compact_pending[i];
		Blas *blas = blases.getptr(pending.key);
		if (!blas || !blas->compacting || blas->blas != pending.blas) {
			continue;
		}
		if (finished < limits.blas_per_frame) {
			const Error err = rd->blas_compact_end(blas->blas);
			if (err != ERR_BUSY) {
				blas->compacting = false;
				counters.blas_compacting -= MIN(counters.blas_compacting, 1u);
				if (err == OK) {
					const uint64_t size = rd->acceleration_structure_get_size_bytes(blas->blas);
					const uint64_t saved = blas->storage_bytes > size ? blas->storage_bytes - size : 0;
					counters.blas_storage_bytes -= MIN(counters.blas_storage_bytes, saved);
					counters.compaction_saved_bytes += saved;
					blas->storage_bytes = size;
					blas->compacted = true;
					counters.blas_compacted++;
					blas_changed = true;
					tlas_built = false;
					finished++;
				}
				continue;
			}
		}
		compact_pending[kept++] = pending;
	}
	compact_pending.resize(kept);
}

RID RayAccel::_create_soup(const RayScene::Triangle *p_triangles, uint32_t p_count, const uint32_t *p_order, bool p_writable) {
	LocalVector<float> soup;
	soup.resize(size_t(p_count) * 9);
	for (uint32_t i = 0; i < p_count; i++) {
		const RayScene::Triangle &t = p_triangles[p_order ? p_order[i] : i];
		float *out = &soup[size_t(i) * 9];
		for (int k = 0; k < 3; k++) {
			out[k] = t.v0[k];
			out[3 + k] = t.v0[k] + t.e2[k];
			out[6 + k] = t.v0[k] + t.e1[k];
		}
	}
	const uint32_t bytes = p_count * SOUP_BYTES_PER_TRIANGLE;
	uint32_t bits = RD::BUFFER_CREATION_DEVICE_ADDRESS_BIT | RD::BUFFER_CREATION_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT;
	if (p_writable) {
		bits |= RD::BUFFER_CREATION_AS_STORAGE_BIT;
	}
	return RD::get_singleton()->vertex_buffer_create(bytes, Span<uint8_t>(reinterpret_cast<const uint8_t *>(soup.ptr()), bytes), BitField<RD::BufferCreationBits>(bits));
}

uint32_t RayAccel::_soup_geometries(RD::AccelerationStructureGeometry *r_geometries, RID p_soup, uint32_t p_count, uint32_t p_opaque_count) {
	const bool split = p_opaque_count > 0 && p_opaque_count < p_count;
	r_geometries[0].flags = BitField<RD::AccelerationStructureGeometryFlagBits>(RD::ACCELERATION_STRUCTURE_GEOMETRY_OPAQUE_BIT);
	r_geometries[0].vertex_buffer = p_soup;
	r_geometries[0].vertex_offset = 0;
	r_geometries[0].vertex_stride = 3 * sizeof(float);
	r_geometries[0].vertex_count = (split ? p_opaque_count : p_count) * 3;
	r_geometries[0].vertex_format = RD::DATA_FORMAT_R32G32B32_SFLOAT;
	if (!split) {
		return 1;
	}
	r_geometries[1].flags = BitField<RD::AccelerationStructureGeometryFlagBits>(0);
	r_geometries[1].vertex_buffer = p_soup;
	r_geometries[1].vertex_offset = p_opaque_count * SOUP_BYTES_PER_TRIANGLE;
	r_geometries[1].vertex_stride = 3 * sizeof(float);
	r_geometries[1].vertex_count = (p_count - p_opaque_count) * 3;
	r_geometries[1].vertex_format = RD::DATA_FORMAT_R32G32B32_SFLOAT;
	return 2;
}

void RayAccel::_free_skinned(Skinned &r_skinned) {
	if (r_skinned.blas.is_valid()) {
		_release(r_skinned.blas);
		r_skinned.blas = RID();
	}
	if (r_skinned.soup.is_valid()) {
		_release(r_skinned.soup);
		r_skinned.soup = RID();
	}
	counters.skinned_soup_bytes -= MIN(counters.skinned_soup_bytes, uint64_t(r_skinned.soup_bytes));
	counters.skinned_storage_bytes -= MIN(counters.skinned_storage_bytes, r_skinned.storage_bytes);
	r_skinned.soup_bytes = 0;
	r_skinned.storage_bytes = 0;
	r_skinned.built = false;
}

bool RayAccel::_ensure_gather_pipeline() {
	if (gather_created) {
		return gather_pipeline.is_valid();
	}
	gather_created = true;
	gather_shader = memnew(RayAccelGatherShaderRD);
	Vector<String> modes;
	modes.push_back("\n");
	gather_shader->initialize(modes, "");
	gather_version = gather_shader->version_create();
	const RID shader = gather_shader->version_get_shader(gather_version, 0);
	if (shader.is_valid()) {
		gather_pipeline = RD::get_singleton()->compute_pipeline_create(shader);
	}
	return gather_pipeline.is_valid();
}

RayAccel::BlasResult RayAccel::ensure_skinned(RID p_instance, RID p_mesh, uint64_t p_generation, uint64_t p_split_key, const RayScene::Triangle *p_triangles, uint32_t p_count, const uint32_t *p_order, uint32_t p_opaque_count, const LocalVector<uint32_t> &p_gather, const LocalVector<uint32_t> &p_ranges) {
	if (p_count == 0 || p_gather.is_empty()) {
		return BLAS_FAILED;
	}
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	bool posed = false;
	for (uint32_t s = 0; s * 2 + 1 < p_ranges.size() && !posed; s++) {
		uint64_t last_change = 0;
		posed = p_ranges[s * 2 + 1] != 0 && mesh_storage->mesh_instance_surface_get_deformed_buffer(p_instance, s, last_change).is_valid() && last_change != 0;
	}
	if (!posed) {
		counters.skinned_waiting_frame++;
		return BLAS_DEFERRED;
	}
	Skinned *existing = skinned.getptr(p_instance);
	if (existing && (existing->mesh != p_mesh || existing->generation != p_generation || existing->split_key != p_split_key)) {
		_free_skinned(*existing);
		skinned.erase(p_instance);
		existing = nullptr;
		blas_changed = true;
	}
	if (existing) {
		existing->seen = counters.frames;
		return existing->blas.is_valid() ? BLAS_READY : BLAS_FAILED;
	}
	if (counters.blas_built_frame >= limits.blas_per_frame) {
		counters.blas_deferred_frame++;
		return BLAS_DEFERRED;
	}
	RD *rd = RD::get_singleton();
	Gather *gather = gathers.getptr(p_mesh);
	if (gather && (gather->generation != p_generation || gather->split_key != p_split_key)) {
		_release(gather->table);
		gathers.erase(p_mesh);
		gather = nullptr;
	}
	if (!gather) {
		Gather entry;
		entry.generation = p_generation;
		entry.split_key = p_split_key;
		entry.ranges = p_ranges;
		const uint32_t table_bytes = p_gather.size() * sizeof(uint32_t);
		entry.table = rd->storage_buffer_create(table_bytes, Span<uint8_t>(reinterpret_cast<const uint8_t *>(p_gather.ptr()), table_bytes));
		if (entry.table.is_null()) {
			return BLAS_FAILED;
		}
		counters.rids_created++;
		rd->set_resource_name(entry.table, "Ray Accel Skin Gather");
		gathers.insert(p_mesh, entry);
	}
	const bool split = p_order != nullptr && p_opaque_count > 0 && p_opaque_count < p_count;
	Skinned entry;
	entry.mesh = p_mesh;
	entry.generation = p_generation;
	entry.split_key = p_split_key;
	entry.seen = counters.frames;
	entry.soup = _create_soup(p_triangles, p_count, split ? p_order : nullptr, true);
	if (entry.soup.is_valid()) {
		counters.rids_created++;
		entry.soup_bytes = p_count * SOUP_BYTES_PER_TRIANGLE;
		counters.skinned_soup_bytes += entry.soup_bytes;
		RD::AccelerationStructureGeometry geometries[2];
		const uint32_t geometry_count = _soup_geometries(geometries, entry.soup, p_count, split ? p_opaque_count : 0u);
		uint32_t skinned_flags = RD::ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT | RD::ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT;
		if (rd->has_feature(RD::SUPPORTS_RAY_TRACING_POSITION_FETCH)) {
			skinned_flags |= RD::ACCELERATION_STRUCTURE_ALLOW_DATA_ACCESS_BIT;
		}
		entry.blas = rd->blas_create(Span<RD::AccelerationStructureGeometry>(geometries, geometry_count), BitField<RD::AccelerationStructureFlagBits>(skinned_flags));
		if (entry.blas.is_valid()) {
			counters.rids_created++;
			rd->set_resource_name(entry.soup, "Ray Accel Skinned Soup");
			rd->set_resource_name(entry.blas, "Ray Accel Skinned BLAS");
		} else {
			_free_skinned(entry);
		}
	}
	counters.blas_built_frame++;
	skinned.insert(p_instance, entry);
	counters.skinned_count = skinned.size();
	return entry.blas.is_valid() ? BLAS_READY : BLAS_FAILED;
}

void RayAccel::update_skinned() {
	if (skinned.is_empty()) {
		return;
	}
	RD *rd = RD::get_singleton();
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	LocalVector<RID> gone;
	LocalVector<RID> work;
	for (KeyValue<RID, Skinned> &entry : skinned) {
		if (entry.value.seen != counters.frames) {
			gone.push_back(entry.key);
			continue;
		}
		const Gather *gather = gathers.getptr(entry.value.mesh);
		if (entry.value.blas.is_null() || !gather) {
			continue;
		}
		bool moved = !entry.value.built;
		if (!moved && (frame - entry.value.last_refit_frame) >= uint64_t(limits.skinned_refit_interval)) {
			for (uint32_t s = 0; s * 2 + 1 < gather->ranges.size() && !moved; s++) {
				uint64_t last_change = 0;
				moved = gather->ranges[s * 2 + 1] != 0 && mesh_storage->mesh_instance_surface_get_deformed_buffer(entry.key, s, last_change).is_valid() && last_change > entry.value.last_refit_frame;
			}
		}
		if (moved) {
			work.push_back(entry.key);
		}
	}
	for (const RID &instance : gone) {
		_free_skinned(*skinned.getptr(instance));
		skinned.erase(instance);
		blas_changed = true;
	}
	if (!gone.is_empty()) {
		HashSet<RID> used;
		for (const KeyValue<RID, Skinned> &entry : skinned) {
			used.insert(entry.value.mesh);
		}
		LocalVector<RID> unused;
		for (const KeyValue<RID, Gather> &entry : gathers) {
			if (!used.has(entry.key)) {
				unused.push_back(entry.key);
			}
		}
		for (const RID &mesh : unused) {
			_release(gathers[mesh].table);
			gathers.erase(mesh);
		}
	}
	counters.skinned_count = skinned.size();
	if (work.is_empty() || !_ensure_gather_pipeline()) {
		return;
	}
	const RID shader = gather_shader->version_get_shader(gather_version, 0);
	RD::ComputeListID list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, gather_pipeline);
	for (const RID &instance : work) {
		const Skinned *entry = skinned.getptr(instance);
		const Gather *gather = gathers.getptr(entry->mesh);
		for (uint32_t s = 0; s * 2 + 1 < gather->ranges.size(); s++) {
			const uint32_t count = gather->ranges[s * 2 + 1];
			uint64_t last_change = 0;
			const RID source = count != 0 ? mesh_storage->mesh_instance_surface_get_deformed_buffer(instance, s, last_change) : RID();
			if (source.is_null() || last_change == 0) {
				continue;
			}
			RD::Uniform u_table(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, gather->table);
			RD::Uniform u_source(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, source);
			RD::Uniform u_soup(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, entry->soup);
			const RID set = UniformSetCacheRD::get_singleton()->get_cache(shader, 0, u_table, u_source, u_soup);
			rd->compute_list_bind_uniform_set(list, set, 0);
			const uint32_t params[4] = { gather->ranges[s * 2], count, 0, 0 };
			rd->compute_list_set_push_constant(list, params, sizeof(params));
			rd->compute_list_dispatch_threads(list, count, 1, 1);
		}
	}
	rd->compute_list_end();
	for (const RID &instance : work) {
		Skinned *entry = skinned.getptr(instance);
		const bool want_rebuild = !entry->built || entry->refits >= limits.skinned_rebuild_interval;
		const bool rebuild = want_rebuild && (!entry->built || limits.skinned_rebuilds_per_frame == 0 || counters.skinned_rebuilt_frame < limits.skinned_rebuilds_per_frame);
		if ((rebuild ? rd->blas_build(entry->blas) : rd->blas_update(entry->blas)) != OK) {
			continue;
		}
		if (!entry->built) {
			entry->storage_bytes = rd->acceleration_structure_get_size_bytes(entry->blas);
			counters.skinned_storage_bytes += entry->storage_bytes;
		}
		entry->built = true;
		entry->last_refit_frame = frame;
		if (rebuild) {
			entry->refits = 0;
			counters.skinned_rebuilt_frame++;
		} else {
			entry->refits++;
			counters.skinned_refit_frame++;
		}
		blas_changed = true;
	}
}

bool RayAccel::has_blas(RID p_mesh, uint64_t p_generation, uint64_t p_split_key, uint64_t p_omm_signature) const {
	const Blas *existing = blases.getptr(BlasKey{ p_mesh, p_omm_signature });
	return existing != nullptr && existing->generation == p_generation && existing->split_key == p_split_key;
}

bool RayAccel::can_build_blas(uint32_t p_count) const {
	const bool over_count = counters.blas_built_frame >= limits.blas_per_frame;
	const bool over_triangles = counters.triangles_built_frame > 0 && uint64_t(counters.triangles_built_frame) + p_count > limits.blas_triangles_per_frame;
	const bool over_time = limits.blas_budget_us > 0 && counters.blas_built_frame > 0 && counters.blas_frame_us >= limits.blas_budget_us;
	return !(over_count || over_triangles || over_time);
}

RayAccel::BlasResult RayAccel::ensure_blas(RID p_mesh, uint64_t p_generation, uint64_t p_split_key, uint64_t p_omm_signature, const RayScene::Triangle *p_triangles, uint32_t p_count, const uint32_t *p_order, uint32_t p_opaque_count, const RayOmm::BakeInput *p_omm_input, RID *r_blas_out) {
	if (r_blas_out) {
		*r_blas_out = RID();
	}
	const BlasKey blas_key{ p_mesh, p_omm_signature };
	Blas *existing = blases.getptr(blas_key);
	const uint64_t render_frame = RSG::rasterizer ? RSG::rasterizer->get_frame_number() : counters.frames;
	if (existing && existing->generation == p_generation && existing->split_key == p_split_key) {
		existing->last_used_frame = render_frame;
		if (!existing->failed && r_blas_out) {
			*r_blas_out = existing->blas;
		}
		return existing->failed ? BLAS_FAILED : BLAS_READY;
	}
	if (p_count == 0) {
		return BLAS_FAILED;
	}
	if (existing) {
		_free_blas(*existing);
		blases.erase(blas_key);
		counters.blas_count = blases.size();
		blas_changed = true;
	}
	if (!can_build_blas(p_count)) {
		if (!deferred_seen.has(blas_key)) {
			deferred_seen.insert(blas_key);
			counters.blas_deferred_frame++;
			counters.blas_deferred_total++;
		}
		return BLAS_DEFERRED;
	}

	const uint64_t start = OS::get_singleton()->get_ticks_usec();
	RD *rd = RD::get_singleton();
	Blas blas;
	blas.generation = p_generation;
	blas.split_key = p_split_key;
	blas.last_used_frame = render_frame;
	blas.triangles = p_count;
	const bool split = p_order != nullptr && p_opaque_count > 0 && p_opaque_count < p_count;
	const uint32_t bytes = p_count * SOUP_BYTES_PER_TRIANGLE;
	blas.soup = _create_soup(p_triangles, p_count, split ? p_order : nullptr, false);
	if (blas.soup.is_valid()) {
		counters.rids_created++;
		blas.soup_bytes = bytes;
		counters.soup_bytes += bytes;
		RD::AccelerationStructureGeometry geometries[2];
		const uint32_t geometry_count = _soup_geometries(geometries, blas.soup, p_count, split ? p_opaque_count : 0u);
		blas.geometries = geometry_count;
		if (p_omm_input != nullptr && RayOmm::is_hardware_omm_active()) {
			const uint32_t omm_geom = (split && geometry_count == 2) ? 1u : 0u;
			if (RayOmm::bake_and_create(*p_omm_input, blas.omm)) {
				if (omm_geom == 0u) {
					geometries[0].flags = BitField<RD::AccelerationStructureGeometryFlagBits>(0);
				}
				geometries[omm_geom].opacity_micromap = blas.omm.micromap;
				geometries[omm_geom].opacity_micromap_index_buffer = blas.omm.index_buffer;
				geometries[omm_geom].opacity_micromap_index_offset = 0;
				geometries[omm_geom].opacity_micromap_index_stride = sizeof(int32_t);
				geometries[omm_geom].opacity_micromap_usage_counts = Span<RDD::OpacityMicromapUsageCount>(blas.omm.usage_counts.ptr(), blas.omm.usage_counts.size());
				counters.omm_built_total++;
				counters.omm_storage_bytes += blas.omm.storage_bytes;
			}
		}
		uint32_t flags = RD::ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT;
		if (limits.compact) {
			flags |= RD::ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT;
		}
		blas.blas = rd->blas_create(Span<RD::AccelerationStructureGeometry>(geometries, geometry_count), BitField<RD::AccelerationStructureFlagBits>(flags));
		if (blas.blas.is_valid()) {
			counters.rids_created++;
			if (rd->blas_build(blas.blas) != OK) {
				_release(blas.blas);
				blas.blas = RID();
			}
		}
	}
	if (blas.blas.is_null()) {
		blas.failed = true;
		blas.geometries = 0;
		counters.blas_failed_total++;
		if (blas.soup.is_valid()) {
			_release(blas.soup);
			blas.soup = RID();
			counters.soup_bytes -= MIN(counters.soup_bytes, uint64_t(blas.soup_bytes));
			blas.soup_bytes = 0;
		}
		if (blas.omm.micromap.is_valid()) {
			counters.omm_storage_bytes -= MIN(counters.omm_storage_bytes, blas.omm.storage_bytes);
			RayOmm::free_micromap(blas.omm);
		}
		blases.insert(blas_key, blas);
		counters.blas_count = blases.size();
		return BLAS_FAILED;
	}
	rd->set_resource_name(blas.soup, "Ray Accel Soup");
	rd->set_resource_name(blas.blas, "Ray Accel BLAS");
	blas.storage_bytes = rd->acceleration_structure_get_size_bytes(blas.blas);
	counters.blas_storage_bytes += blas.storage_bytes;
	counters.triangles += p_count;
	if (limits.compact && rd->blas_compact_begin(blas.blas) == OK) {
		blas.compacting = true;
		counters.blas_compacting++;
		CompactPending pending;
		pending.key = blas_key;
		pending.blas = blas.blas;
		compact_pending.push_back(pending);
	}
	if (limits.release_build_data && rd->blas_release_build_data(blas.blas) == OK) {
		_release(blas.soup);
		blas.soup = RID();
		counters.soup_bytes -= MIN(counters.soup_bytes, uint64_t(blas.soup_bytes));
		blas.soup_bytes = 0;
		blas.released = true;
		counters.blas_released++;
	}

	blases.insert(blas_key, blas);
	counters.blas_count = blases.size();
	counters.blas_geometries += blas.geometries;
	if (split) {
		counters.blas_split++;
		counters.blas_split_built_total++;
	}
	counters.blas_built_total++;
	counters.blas_built_frame++;
	counters.triangles_built_frame += p_count;
	const uint64_t elapsed_us = OS::get_singleton()->get_ticks_usec() - start;
	counters.blas_record_us += elapsed_us;
	counters.blas_frame_us += elapsed_us;
	if (r_blas_out) {
		*r_blas_out = blas.blas;
	}
	blas_changed = true;
	return BLAS_READY;
}

void RayAccel::mesh_removed(RID p_mesh) {
	Gather *gather = gathers.getptr(p_mesh);
	if (gather) {
		if (gather->table.is_valid()) {
			_release(gather->table);
		}
		gathers.erase(p_mesh);
	}
	LocalVector<BlasKey> to_erase;
	for (const KeyValue<BlasKey, Blas> &entry : blases) {
		if (entry.key.mesh == p_mesh) {
			to_erase.push_back(entry.key);
		}
	}
	if (to_erase.is_empty()) {
		return;
	}
	for (const BlasKey &key : to_erase) {
		Blas *blas = blases.getptr(key);
		if (blas != nullptr) {
			_free_blas(*blas);
			blases.erase(key);
		}
	}
	counters.blas_count = blases.size();
	blas_changed = true;
}

bool RayAccel::update_tlas(const LocalVector<InstanceRecord> &p_records, bool p_force, uint32_t p_skipped_cap, uint32_t p_skipped_unbuilt) {
	counters.instances_skipped_cap = p_skipped_cap;
	counters.instances_skipped_unbuilt = p_skipped_unbuilt;
	if (p_skipped_cap > 0 && !cap_logged) {
		cap_logged = true;
		WARN_PRINT(vformat("Ray scene: %d instances were left out of the hardware scene, over the cap of %d.", p_skipped_cap, limits.max_instances));
	}

	uint32_t wanted = TLAS_MIN_CAPACITY;
	while (wanted < p_records.size()) {
		wanted <<= 1;
	}
	wanted = MIN(wanted, MAX(limits.max_instances, uint32_t(p_records.size())));

	bool needs_build = p_force || blas_changed || !tlas_built;
	if (tlas.is_null() || wanted > tlas_capacity) {
		_free_tlas();
		RD *rd = RD::get_singleton();
		tlas = rd->tlas_create(wanted, BitField<RD::AccelerationStructureFlagBits>(RD::ACCELERATION_STRUCTURE_RAY_QUERY_ONLY_BIT | RD::ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT));
		if (tlas.is_null()) {
			return false;
		}
		counters.rids_created++;
		rd->set_resource_name(tlas, "Ray Accel TLAS");
		tlas_capacity = wanted;
		counters.tlas_capacity = wanted;
		counters.tlas_creates++;
		needs_build = true;
	}
	if (!needs_build) {
		return false;
	}

	const uint64_t start = OS::get_singleton()->get_ticks_usec();
	const uint64_t render_frame = RSG::rasterizer ? RSG::rasterizer->get_frame_number() : counters.frames;
	thread_local LocalVector<RD::AccelerationStructureInstance> instances;
	instances.clear();
	for (const InstanceRecord &record : p_records) {
		RID blas_rid;
		bool omm_active = false;
		if (record.skinned.is_valid()) {
			const Skinned *entry = skinned.getptr(record.skinned);
			if (!entry || !entry->built) {
				continue;
			}
			blas_rid = entry->blas;
		} else if (record.blas.is_valid() && record.omm_signature == 0) {
			blas_rid = record.blas;
		} else {
			Blas *blas = blases.getptr(BlasKey{ record.mesh, record.omm_signature });
			if (!blas || blas->failed) {
				continue;
			}
			blas->last_used_frame = render_frame;
			blas_rid = blas->blas;
			omm_active = blas->omm.micromap.is_valid();
		}
		RD::AccelerationStructureInstance instance;
		instance.transform = record.transform;
		instance.id = record.custom_index;
		instance.mask = record.mask;
		instance.hit_sbt_range = 0;
		const uint32_t effective_class = (omm_active && record.instance_class == RayScene::INSTANCE_CLASS_CANDIDATE) ? uint32_t(RayScene::INSTANCE_CLASS_SPLIT) : record.instance_class;
		instance.flags = instance_flags(effective_class);
		instance.blas = blas_rid;
		instances.push_back(instance);
	}
	counters.instances_in_tlas = instances.size();
	const Error err = RD::get_singleton()->tlas_build(tlas, Span<RD::AccelerationStructureInstance>(instances.ptr(), instances.size()));
	if (err != OK) {
		tlas_built = false;
		return false;
	}
	tlas_built = true;
	blas_changed = false;
	counters.tlas_builds++;
	counters.tlas_last_record_us = OS::get_singleton()->get_ticks_usec() - start;
	counters.tlas_record_us += counters.tlas_last_record_us;
	return true;
}

String RayAccel::get_text() const {
	const double mib = 1.0 / (1024.0 * 1024.0);
	RD *rd = RD::get_singleton();
	const double rd_buffers = rd ? double(rd->get_memory_usage(RD::MEMORY_BUFFERS)) * mib : 0.0;
	const double rd_total = rd ? double(rd->get_memory_usage(RD::MEMORY_TOTAL)) * mib : 0.0;
	return vformat("RAY_HW blas %d tris %d storage %.2f MiB soup %.2f MiB released %d compacted %d saved %.2f MiB pending %d skinned %d (refit %d rebuilt %d waiting %d, soup %.2f MiB storage %.2f MiB, position fetch %s) (built %d, deferred %d this frame) tlas %d/%d instances (left out: %d over cap, %d unbuilt), %d tlas builds, record blas %.1f ms tlas %.1f ms, rd buffers %.1f MiB total %.1f MiB",
			counters.blas_count, counters.triangles, double(counters.blas_storage_bytes) * mib, double(counters.soup_bytes) * mib, counters.blas_released,
			counters.blas_compacted, double(counters.compaction_saved_bytes) * mib, counters.blas_compacting,
			counters.skinned_count, counters.skinned_refit_frame, counters.skinned_rebuilt_frame, counters.skinned_waiting_frame,
			double(counters.skinned_soup_bytes) * mib, double(counters.skinned_storage_bytes) * mib, (rd && rd->has_feature(RD::SUPPORTS_RAY_TRACING_POSITION_FETCH)) ? "on" : "off", counters.blas_built_frame, counters.blas_deferred_frame,
			counters.instances_in_tlas, counters.tlas_capacity, counters.instances_skipped_cap, counters.instances_skipped_unbuilt, counters.tlas_builds,
			double(counters.blas_record_us) / 1000.0, double(counters.tlas_record_us) / 1000.0, rd_buffers, rd_total);
}

Dictionary RayAccel::get_dictionary() const {
	Dictionary d;
	d["frames"] = String::num_uint64(counters.frames);
	d["blas_count"] = int64_t(counters.blas_count);
	d["blas_split"] = int64_t(counters.blas_split);
	d["blas_geometries"] = int64_t(counters.blas_geometries);
	d["blas_built_total"] = String::num_uint64(counters.blas_built_total);
	d["blas_split_built_total"] = String::num_uint64(counters.blas_split_built_total);
	d["blas_freed_total"] = String::num_uint64(counters.blas_freed_total);
	d["blas_failed_total"] = String::num_uint64(counters.blas_failed_total);
	d["blas_deferred_total"] = String::num_uint64(counters.blas_deferred_total);
	d["blas_built_frame"] = int64_t(counters.blas_built_frame);
	d["blas_deferred_frame"] = int64_t(counters.blas_deferred_frame);
	d["tlas_builds"] = String::num_uint64(counters.tlas_builds);
	d["tlas_creates"] = String::num_uint64(counters.tlas_creates);
	d["tlas_capacity"] = int64_t(counters.tlas_capacity);
	d["instances_in_tlas"] = int64_t(counters.instances_in_tlas);
	d["instances_skipped_cap"] = int64_t(counters.instances_skipped_cap);
	d["instances_skipped_unbuilt"] = int64_t(counters.instances_skipped_unbuilt);
	d["rids_created"] = String::num_uint64(counters.rids_created);
	d["rids_freed"] = String::num_uint64(counters.rids_freed);
	d["soup_bytes"] = String::num_uint64(counters.soup_bytes);
	d["blas_record_us"] = String::num_uint64(counters.blas_record_us);
	d["tlas_record_us"] = String::num_uint64(counters.tlas_record_us);
	d["tlas_last_record_us"] = String::num_uint64(counters.tlas_last_record_us);
	d["tlas_built"] = tlas_built;
	return d;
}
