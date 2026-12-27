/**************************************************************************/
/*  ray_scene_backend.cpp                                                 */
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

#include "GardenCore/rendering/gi_stack/ray_accel.h"
#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"

using namespace RendererRD;

void RayScene::collect_moved_instances(uint64_t &r_signature, Vector3 &r_anchor, HashMap<uint64_t, AABB> &r_known, LocalVector<AABB> &r_moved) const {
	r_moved.clear();
	MutexLock lock(mesh_mutex);
	for (const AABB &box : skinned_moved) {
		r_moved.push_back(box);
	}
	if (r_signature == instance_signature) {
		return;
	}
	const bool report = !r_known.is_empty() && r_anchor == anchor;
	HashMap<uint32_t, AABB> mesh_bounds;
	for (const RID &rid : assembled_meshes) {
		const MeshEntry *mesh = meshes.getptr(rid);
		if (mesh) {
			mesh_bounds.insert(uses_hardware() ? mesh->triangle_offset : mesh->node_offset, mesh->aabb);
		}
	}
	HashMap<uint64_t, AABB> current;
	current.reserve(instances.size());
	for (const Instance &instance : instances) {
		const AABB *mesh_box = mesh_bounds.getptr(instance.blas_root);
		const AABB box = mesh_box ? *mesh_box : AABB();
		const uint32_t seed = hash_murmur3_buffer(&box, sizeof(AABB));
		const uint64_t key = (uint64_t(hash_murmur3_buffer(instance.world_to_object, sizeof(instance.world_to_object), seed)) << 32) | hash_murmur3_buffer(instance.world_to_object, sizeof(instance.world_to_object), ~seed);
		if (current.has(key)) {
			continue;
		}
		const AABB *known = r_known.getptr(key);
		if (known) {
			current.insert(key, *known);
			continue;
		}
		const float *m = instance.world_to_object;
		const Transform3D world_to_object(m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[3], m[7], m[11]);
		AABB bounds = world_to_object.affine_inverse().xform(box);
		bounds.position += anchor;
		current.insert(key, bounds);
		if (report) {
			r_moved.push_back(bounds);
		}
	}
	if (report) {
		for (const KeyValue<uint64_t, AABB> &entry : r_known) {
			if (!current.has(entry.key)) {
				r_moved.push_back(entry.value);
			}
		}
	}
	r_known = current;
	r_anchor = anchor;
	r_signature = instance_signature;
}

uint64_t RayScene::surface_candidates(uint32_t p_surface, uint32_t p_flags) {
	if ((p_flags & CANDIDATE_FLAGS) == 0) {
		return 0;
	}
	return p_surface < 64 ? uint64_t(1) << p_surface : ~uint64_t(0);
}

uint32_t RayScene::instance_class(uint64_t p_candidates, uint64_t p_split) {
	if (p_candidates == 0) {
		return INSTANCE_CLASS_OPAQUE;
	}
	if (p_split != 0 && p_split != ~uint64_t(0) && (p_candidates & ~p_split) == 0) {
		return INSTANCE_CLASS_SPLIT;
	}
	return INSTANCE_CLASS_CANDIDATE;
}

uint32_t RayScene::hw_instance_mask(uint32_t p_layer_mask, const uint32_t *p_groups, uint32_t p_group_count) {
	uint32_t mask = HW_ALL_GROUPS;
	for (uint32_t g = 0; g < MIN(p_group_count, HW_GROUP_COUNT); g++) {
		if ((p_layer_mask & p_groups[g]) != 0) {
			mask |= 1u << g;
		}
	}
	return mask;
}

void RayScene::_backend_tick() {
	const int32_t requested = CLAMP(int32_t(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/backend")), int32_t(BACKEND_SOFTWARE), int32_t(BACKEND_AUTO));
	if (requested == backend_requested) {
		return;
	}
	backend_requested = requested;
	RD *rd = RD::get_singleton();
	const bool supported = rd->get_device_api_name() == "Vulkan" && rd->has_feature(RD::SUPPORTS_RAY_QUERY);
	if (requested == BACKEND_HARDWARE && !supported && !backend_warned) {
		backend_warned = true;
		WARN_PRINT("Ray scene: the hardware backend needs Vulkan ray queries, so the software backend is used.");
	}
	const bool hardware = requested != BACKEND_SOFTWARE && supported && !hardware_refused;
	if (hardware == (accel != nullptr)) {
		return;
	}
	_hw_free();
	if (hardware) {
		accel = memnew(RayAccel);
		_hw_assembled();
	} else {
		for (KeyValue<RID, MeshEntry> &entry : meshes) {
			if (entry.value.built && entry.value.nodes.is_empty()) {
				entry.value.built = false;
				assembly_dirty = true;
			}
		}
	}
	instance_signature = 0;
	structure_generation++;
	print_line(hardware ? "Ray scene backend: hardware." : "Ray scene backend: software.");
}

void RayScene::_hw_log_stats() const {
	if (accel) {
		print_line(accel->get_text());
	}
}

void RayScene::_hw_free() {
	if (accel) {
		memdelete(accel);
		accel = nullptr;
	}
	if (hw_remap_buffer.is_valid()) {
		RD::get_singleton()->free_rid(hw_remap_buffer);
		hw_remap_buffer = RID();
	}
	hw_remap_capacity = 0;
	hw_remap.clear();
	hw_order.clear();
	hw_transforms.clear();
	hw_meshes.clear();
	hw_omm_signatures.clear();
	hw_classes.clear();
	hw_usable.clear();
	hw_skinned_instances.clear();
	hw_group_count = 0;
	hw_omm_selection_signature = 0;
	memset(hw_groups, 0, sizeof(hw_groups));
	for (KeyValue<RID, MeshEntry> &entry : meshes) {
		entry.value.hw_generation = 0;
		entry.value.hw_region = 0;
		entry.value.hw_order.clear();
	}
}

void RayScene::_hw_assembled() {
	if (!accel) {
		return;
	}
	hw_remap.clear();
	hw_remap.resize(HW_HEADER_WORDS);
	memset(hw_remap.ptr(), 0, HW_HEADER_WORDS * sizeof(uint32_t));
	for (uint32_t g = 0; g < hw_group_count; g++) {
		hw_remap[g] = hw_groups[g];
	}
	hw_remap[HW_GROUP_COUNT] = hw_group_count;
	for (KeyValue<RID, MeshEntry> &entry : meshes) {
		entry.value.hw_region = 0;
	}
	hw_remap_dirty = true;
}

void RayScene::refuse_hardware(const String &p_reason) {
	MutexLock lock(mesh_mutex);
	if (hardware_refused) {
		return;
	}
	hardware_refused = true;
	backend_requested = -1;
	WARN_PRINT(vformat("Ray scene: the hardware backend was turned off (%s), so the software backend is used.", p_reason));
}

void RayScene::_hw_mesh_removed(RID p_mesh) {
	if (accel) {
		accel->mesh_removed(p_mesh);
	}
}

bool RayScene::_hw_ready() const {
	return accel && accel->is_ready() && hw_remap_buffer.is_valid();
}

RID RayScene::get_tlas() const {
	return accel ? accel->get_tlas() : RID();
}

void RayScene::append_uniforms(LocalVector<RD::Uniform> &r_uniforms) const {
	const bool hardware = accel != nullptr;
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, hardware ? hw_remap_buffer : blas_node_buffer));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, triangle_buffer));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, instance_buffer));
	if (!hardware) {
		r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, tlas_node_buffer));
	}
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, material_buffer));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, light_buffer));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 6, scene_data_buffer));
	if (hardware) {
		r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_ACCELERATION_STRUCTURE, 7, accel->get_tlas()));
	}
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, triangle_emitter_buffer));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, triangle_uv_buffer));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 10, Vector<RID>({ MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED), alpha_store.bind_mean_texture() })));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, light_grid_offset_buffer.is_valid() ? light_grid_offset_buffer : light_buffer));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 12, light_grid_entry_buffer.is_valid() ? light_grid_entry_buffer : light_buffer));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 13, alpha_store.get_table_buffer()));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 14, Vector<RID>({ MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED), alpha_store.bind_layer_texture() })));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 15, Vector<RID>({ MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED), get_emission_textures() })));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 16, Vector<RID>({ MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED), room_grid_texture.is_valid() ? room_grid_texture : room_grid_dummy })));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 17, sharc_cache.get_bind_resolved_buffer()));
	r_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 18, sharc_cache.get_bind_accum_buffer()));
}

void RayScene::_hw_begin() {
	RayAccel::Limits limits;
	limits.release_build_data = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/release_blas_build_data");
	limits.compact = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/compact_blas");
	limits.skinned_rebuild_interval = uint32_t(MAX(1, int(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/skinned_rebuild_interval"))));
	limits.skinned_refit_interval = uint32_t(MAX(1, int(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/skinned_refit_interval"))));
	accel->begin_frame(limits);
	hw_transforms.clear();
	hw_meshes.clear();
	hw_omm_signatures.clear();
	hw_classes.clear();
	hw_usable.clear();
	hw_skinned_instances.clear();
	hw_skipped_unbuilt = 0;
	hw_skipped_cap = 0;
}

void RayScene::_hw_gather(MeshEntry &r_mesh) {
	if (r_mesh.hw_gather_generation == r_mesh.hw_generation) {
		return;
	}
	r_mesh.hw_gather_generation = r_mesh.hw_generation;
	r_mesh.hw_gather.clear();
	r_mesh.hw_gather_ranges.clear();
	const uint32_t total = r_mesh.bvh_triangles.size();
	if (r_mesh.bvh_source.size() != total) {
		return;
	}
	const uint32_t surfaces = r_mesh.surface_count;
	const bool ordered = !r_mesh.hw_order.is_empty();
	r_mesh.hw_gather_ranges.resize(surfaces * 2);
	for (uint32_t s = 0; s < surfaces * 2; s++) {
		r_mesh.hw_gather_ranges[s] = 0;
	}
	for (uint32_t i = 0; i < total; i++) {
		const uint32_t t = r_mesh.bvh_source[ordered ? r_mesh.hw_order[i] : i];
		r_mesh.hw_gather_ranges[r_mesh.triangle_surface[t] * 2 + 1] += 3;
	}
	LocalVector<uint32_t> cursor;
	cursor.resize(surfaces);
	uint32_t offset = 0;
	for (uint32_t s = 0; s < surfaces; s++) {
		r_mesh.hw_gather_ranges[s * 2] = offset;
		cursor[s] = offset;
		offset += r_mesh.hw_gather_ranges[s * 2 + 1];
	}
	r_mesh.hw_gather.resize(offset * 2);
	static const uint32_t corners[3] = { 0, 2, 1 };
	for (uint32_t i = 0; i < total; i++) {
		const uint32_t t = r_mesh.bvh_source[ordered ? r_mesh.hw_order[i] : i];
		const uint32_t surface = r_mesh.triangle_surface[t];
		const uint32_t base = surface < r_mesh.surface_vertex_base.size() ? r_mesh.surface_vertex_base[surface] : 0u;
		for (uint32_t k = 0; k < 3; k++) {
			const uint32_t slot = cursor[surface]++;
			r_mesh.hw_gather[slot * 2] = i * 3 + k;
			r_mesh.hw_gather[slot * 2 + 1] = r_mesh.indices[t * 3 + corners[k]] - base;
		}
	}
}

static void _omm_hash_u64(uint64_t &r_hash, uint64_t p_val) {
	r_hash ^= p_val;
	r_hash *= 0x100000001b3ull;
}

static uint64_t _compute_omm_signature(uint32_t p_surface_count, uint32_t p_material_offset, const LocalVector<RayScene::Material> &p_materials, const RayAlphaStore &p_alpha_store) {
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	uint64_t sig = 0xcbf29ce484222325ull;
	bool any_alpha = false;
	for (uint32_t s = 0; s < p_surface_count; s++) {
		const uint32_t mat_idx = p_material_offset + s;
		if (mat_idx >= p_materials.size()) {
			_omm_hash_u64(sig, 0u);
			continue;
		}
		const uint32_t alpha_entry = p_materials[mat_idx].flags >> RayScene::MATERIAL_ALPHA_SHIFT;
		if (alpha_entry == 0 || alpha_entry >= p_alpha_store.get_entry_count()) {
			_omm_hash_u64(sig, 0u);
			continue;
		}
		const RayAlphaStore::TableEntry &te = p_alpha_store.get_entry(alpha_entry);
		if (te.state != RayAlphaStore::LAYER_READY || te.layer >= p_alpha_store.get_layer_count()) {
			_omm_hash_u64(sig, 0u);
			continue;
		}
		any_alpha = true;
		const RID source_rid = p_alpha_store.get_layer_source(te.layer);
		if (texture_storage == nullptr || texture_storage->texture_has_external_writes(source_rid)) {
			return 0u;
		}
		const RID backing_rd = texture_storage->texture_get_rd_texture(source_rid, false);
		if (backing_rd.is_null()) {
			return 0u;
		}
		const uint64_t data_version = texture_storage->texture_get_data_version(source_rid);
		_omm_hash_u64(sig, source_rid.get_id());
		_omm_hash_u64(sig, backing_rd.get_id());
		_omm_hash_u64(sig, data_version);
		_omm_hash_u64(sig, uint64_t(p_alpha_store.get_layer_cutoff(te.layer)) | (uint64_t(te.bits & RayAlphaStore::ENTRY_ALPHA_INVERT_MASK) << 8u));
		uint32_t uv_bits[4];
		memcpy(uv_bits, te.scale, sizeof(float) * 2u);
		memcpy(uv_bits + 2, te.offset, sizeof(float) * 2u);
		_omm_hash_u64(sig, uint64_t(uv_bits[0]) | (uint64_t(uv_bits[1]) << 32u));
		_omm_hash_u64(sig, uint64_t(uv_bits[2]) | (uint64_t(uv_bits[3]) << 32u));
	}
	return any_alpha ? (sig == 0u ? 1u : sig) : 0u;
}

struct OmmBuildSource {
	const LocalVector<RayScene::Triangle> *bvh_triangles = nullptr;
	const LocalVector<RayScene::TriangleUv> *bvh_uvs = nullptr;
	const LocalVector<uint32_t> *hw_order = nullptr;
	uint32_t hw_opaque = 0;
	uint32_t surface_count = 0;
	uint32_t material_offset = 0;
	const LocalVector<RayScene::Material> *materials = nullptr;
	const RayAlphaStore *alpha_store = nullptr;
	RayOmm::AlphaCache *alpha_cache = nullptr;
};

struct OmmBuildBuffers {
	LocalVector<float> uvs;
	LocalVector<uint32_t> alpha_ids;
	LocalVector<RayOmm::AlphaSource> sources;
};

static bool _build_omm_input(const OmmBuildSource &p_src, OmmBuildBuffers &r_bufs, RayOmm::BakeInput &r_out) {
	const LocalVector<RayScene::Triangle> &bvh_triangles = *p_src.bvh_triangles;
	const LocalVector<RayScene::TriangleUv> &bvh_uvs = *p_src.bvh_uvs;
	const LocalVector<uint32_t> &hw_order = *p_src.hw_order;
	const LocalVector<RayScene::Material> &materials = *p_src.materials;
	const RayAlphaStore &alpha_store = *p_src.alpha_store;
	const uint32_t total = bvh_triangles.size();
	const bool split = !hw_order.is_empty() && p_src.hw_opaque > 0 && p_src.hw_opaque < total;
	const uint32_t start = split ? p_src.hw_opaque : 0u;
	const uint32_t tri_count = total - start;
	if (tri_count == 0) {
		return false;
	}
	r_bufs.sources.resize(p_src.surface_count);
	bool any_alpha = false;
	for (uint32_t s = 0; s < p_src.surface_count; s++) {
		const uint32_t mat_idx = p_src.material_offset + s;
		if (mat_idx >= materials.size()) {
			continue;
		}
		const uint32_t alpha_entry = materials[mat_idx].flags >> RayScene::MATERIAL_ALPHA_SHIFT;
		if (alpha_entry == 0 || alpha_entry >= alpha_store.get_entry_count()) {
			continue;
		}
		const RayAlphaStore::TableEntry &te = alpha_store.get_entry(alpha_entry);
		if (te.state != RayAlphaStore::LAYER_READY || te.layer >= alpha_store.get_layer_count()) {
			continue;
		}
		const RayOmm::AlphaCache::Entry *cached = p_src.alpha_cache->get_or_extract(alpha_store.get_layer_source(te.layer));
		if (cached == nullptr) {
			continue;
		}
		RayOmm::AlphaSource &src = r_bufs.sources[s];
		src.alpha_bytes = cached->alpha_bytes;
		src.width = cached->width;
		src.height = cached->height;
		src.alpha_cut = float(alpha_store.get_layer_cutoff(te.layer)) * (1.0f / 255.0f);
		src.uv_scale[0] = te.scale[0];
		src.uv_scale[1] = te.scale[1];
		src.uv_offset[0] = te.offset[0];
		src.uv_offset[1] = te.offset[1];
		src.invert_alpha = (te.bits & RayAlphaStore::ENTRY_ALPHA_INVERT_MASK) != 0;
		any_alpha = true;
	}
	if (!any_alpha) {
		return false;
	}
	r_bufs.uvs.resize(tri_count * 6u);
	r_bufs.alpha_ids.resize(tri_count);
	for (uint32_t i = 0; i < tri_count; i++) {
		const uint32_t tri = split ? hw_order[start + i] : i;
		const uint32_t surf = bvh_triangles[tri].surface;
		r_bufs.alpha_ids[i] = (surf < r_bufs.sources.size() && !r_bufs.sources[surf].alpha_bytes.is_empty()) ? surf : RayOmm::INVALID_ALPHA_SOURCE;
		const RayScene::TriangleUv &tuv = bvh_uvs[tri];
		for (uint32_t v = 0; v < 3u; v++) {
			r_bufs.uvs[i * 6u + v * 2u + 0u] = Math::half_to_float(uint16_t(tuv.uv[v] & 0xFFFFu));
			r_bufs.uvs[i * 6u + v * 2u + 1u] = Math::half_to_float(uint16_t(tuv.uv[v] >> 16u));
		}
	}
	r_out.triangle_uvs = r_bufs.uvs.ptr();
	r_out.triangle_alpha_ids = r_bufs.alpha_ids.ptr();
	r_out.alpha_sources = r_bufs.sources.ptr();
	r_out.alpha_source_count = r_bufs.sources.size();
	r_out.triangle_count = tri_count;
	return true;
}

void RayScene::_hw_instance(RID p_mesh_rid, MeshEntry &r_mesh, uint64_t p_material_candidates, uint64_t p_candidates, const Transform3D &p_transform, Instance &r_instance, RID p_mesh_instance) {
	const uint32_t total = r_mesh.bvh_triangles.size();
	if (r_mesh.hw_generation == 0) {
		r_mesh.hw_generation = ++hw_mesh_generation;
		uint32_t opaque = 0;
		for (const Triangle &triangle : r_mesh.bvh_triangles) {
			opaque += (surface_candidates(triangle.surface, CANDIDATE_FLAGS) & p_material_candidates) == 0 ? 1u : 0u;
		}
		const bool split = p_material_candidates != 0 && p_material_candidates != ~uint64_t(0) && opaque > 0 && opaque < total;
		r_mesh.hw_split = split ? p_material_candidates : 0;
		r_mesh.hw_opaque = split ? opaque : 0;
		r_mesh.hw_order.clear();
		if (split) {
			r_mesh.hw_order.resize(total);
			uint32_t next_opaque = 0;
			uint32_t next_candidate = opaque;
			for (uint32_t i = 0; i < total; i++) {
				const bool candidate = (surface_candidates(r_mesh.bvh_triangles[i].surface, CANDIDATE_FLAGS) & p_material_candidates) != 0;
				r_mesh.hw_order[candidate ? next_candidate++ : next_opaque++] = i;
			}
		}
	}
	if (r_mesh.hw_split != 0 && r_mesh.hw_region == 0) {
		r_mesh.hw_region = hw_remap.size() + 1;
		hw_remap.push_back(r_mesh.hw_opaque);
		for (const uint32_t leaf : r_mesh.hw_order) {
			hw_remap.push_back(leaf);
		}
		hw_remap_dirty = true;
	}

	const uint32_t instance_class_value = p_mesh_instance.is_valid() ? uint32_t(INSTANCE_CLASS_CANDIDATE) : instance_class(p_candidates, r_mesh.hw_split);
	r_instance.blas_root = r_mesh.triangle_offset;
	r_instance.pad = instance_class_value | (p_mesh_instance.is_valid() ? INSTANCE_POSED : 0u) | (r_mesh.hw_region << INSTANCE_REMAP_SHIFT);

	bool usable = false;
	uint64_t omm_signature = 0;
	if (hw_meshes.size() >= accel->get_max_instances()) {
		hw_skipped_cap++;
	} else if (p_mesh_instance.is_valid()) {
		_hw_gather(r_mesh);
		const RayAccel::BlasResult result = accel->ensure_skinned(p_mesh_instance, p_mesh_rid, r_mesh.hw_generation, r_mesh.hw_split, r_mesh.bvh_triangles.ptr(), total, r_mesh.hw_order.is_empty() ? nullptr : r_mesh.hw_order.ptr(), r_mesh.hw_opaque, r_mesh.hw_gather, r_mesh.hw_gather_ranges);
		usable = result == RayAccel::BLAS_READY;
		hw_skipped_unbuilt += usable ? 0 : 1;
	} else {
		const RayOmm::BakeInput *omm_ptr = nullptr;
		RayOmm::BakeInput omm_input;
		OmmBuildBuffers omm_bufs;
		if (p_candidates != 0 && !r_mesh.bvh_uvs.is_empty() && RayOmm::is_hardware_omm_active()) {
			omm_signature = _compute_omm_signature(r_mesh.surface_count, r_instance.material_offset, materials, alpha_store);
			if (omm_signature != 0 && !accel->has_blas(p_mesh_rid, r_mesh.hw_generation, r_mesh.hw_split, omm_signature) && accel->can_build_blas(total)) {
				const OmmBuildSource omm_src{ &r_mesh.bvh_triangles, &r_mesh.bvh_uvs, &r_mesh.hw_order, r_mesh.hw_opaque, r_mesh.surface_count, r_instance.material_offset, &materials, &alpha_store, &accel->get_omm_alpha_cache() };
				if (_build_omm_input(omm_src, omm_bufs, omm_input)) {
					omm_ptr = &omm_input;
				}
			}
		}
		const RayAccel::BlasResult result = accel->ensure_blas(p_mesh_rid, r_mesh.hw_generation, r_mesh.hw_split, omm_signature, r_mesh.bvh_triangles.ptr(), total, r_mesh.hw_order.is_empty() ? nullptr : r_mesh.hw_order.ptr(), r_mesh.hw_opaque, omm_ptr);
		usable = result == RayAccel::BLAS_READY;
		hw_skipped_unbuilt += usable ? 0 : 1;
	}
	hw_transforms.push_back(p_transform);
	hw_meshes.push_back(p_mesh_rid);
	hw_omm_signatures.push_back(omm_signature);
	hw_skinned_instances.push_back(p_mesh_instance);
	hw_classes.push_back(instance_class_value);
	hw_usable.push_back(usable ? 1 : 0);
}

void RayScene::_hw_update(const LocalVector<BuildPrimitive> &p_primitives, bool p_rebuilt) {
	if (p_rebuilt) {
		hw_order.resize(p_primitives.size());
		for (uint32_t j = 0; j < p_primitives.size(); j++) {
			hw_order[j] = p_primitives[j].index;
		}
	}

	uint32_t groups[HW_GROUP_COUNT] = {};
	uint32_t group_count = 0;
	for (const Light &light : lights) {
		if (light.caster_mask == ALL_CASTERS) {
			continue;
		}
		bool known = false;
		for (uint32_t g = 0; g < group_count; g++) {
			known = known || groups[g] == light.caster_mask;
		}
		if (!known && group_count < HW_GROUP_COUNT) {
			groups[group_count++] = light.caster_mask;
		}
	}
	const bool groups_changed = group_count != hw_group_count || memcmp(groups, hw_groups, sizeof(groups)) != 0;
	if (groups_changed) {
		memcpy(hw_groups, groups, sizeof(groups));
		hw_group_count = group_count;
		for (uint32_t g = 0; g < HW_GROUP_COUNT; g++) {
			hw_remap[g] = groups[g];
		}
		hw_remap[HW_GROUP_COUNT] = group_count;
		hw_remap_dirty = true;
	}

	uint32_t blend_instances = 0;
	for (uint32_t i = 0; i < instances.size(); i++) {
		const uint32_t end = i + 1 < instances.size() ? instances[i + 1].material_offset : materials.size();
		for (uint32_t m = instances[i].material_offset; m < end; m++) {
			if (materials[m].flags & MATERIAL_FLAG_BLEND) {
				blend_instances++;
				break;
			}
		}
	}
	if (hw_remap[HW_BLEND_INSTANCES] != blend_instances) {
		hw_remap[HW_BLEND_INSTANCES] = blend_instances;
		hw_remap_dirty = true;
	}

	if (hw_remap_dirty) {
		_ensure_buffer(hw_remap_buffer, hw_remap_capacity, hw_remap.size(), sizeof(uint32_t), "Ray Scene HW Remap");
		RD::get_singleton()->buffer_update(hw_remap_buffer, 0, hw_remap.size() * sizeof(uint32_t), hw_remap.ptr());
		hw_remap_dirty = false;
	}

	accel->update_skinned();
	uint64_t omm_selection_sig = 0xcbf29ce484222325ull;
	for (uint32_t j = 0; j < hw_order.size(); j++) {
		const uint32_t i = hw_order[j];
		_omm_hash_u64(omm_selection_sig, uint64_t(j));
		if (i >= hw_usable.size() || !hw_usable[i]) {
			_omm_hash_u64(omm_selection_sig, 0xffffffffffffffffull);
			continue;
		}
		_omm_hash_u64(omm_selection_sig, i < hw_meshes.size() ? hw_meshes[i].get_id() : 0u);
		_omm_hash_u64(omm_selection_sig, i < hw_skinned_instances.size() ? hw_skinned_instances[i].get_id() : 0u);
		_omm_hash_u64(omm_selection_sig, i < hw_omm_signatures.size() ? hw_omm_signatures[i] : 0u);
	}
	const bool omm_selection_changed = omm_selection_sig != hw_omm_selection_signature;
	if (!p_rebuilt && !groups_changed && !omm_selection_changed && !accel->blas_changed_this_frame() && accel->is_ready()) {
		return;
	}
	thread_local LocalVector<RayAccel::InstanceRecord> records;
	records.clear();
	for (uint32_t j = 0; j < hw_order.size(); j++) {
		const uint32_t i = hw_order[j];
		if (i >= hw_usable.size() || !hw_usable[i]) {
			continue;
		}
		RayAccel::InstanceRecord record;
		record.mesh = hw_meshes[i];
		record.skinned = i < hw_skinned_instances.size() ? hw_skinned_instances[i] : RID();
		record.omm_signature = i < hw_omm_signatures.size() ? hw_omm_signatures[i] : 0u;
		record.transform = hw_transforms[i];
		record.custom_index = j;
		record.mask = hw_instance_mask(instances[i].layer_mask, hw_groups, hw_group_count);
		record.instance_class = hw_classes[i];
		records.push_back(record);
	}
	if (accel->update_tlas(records, p_rebuilt || groups_changed || omm_selection_changed, hw_skipped_cap, hw_skipped_unbuilt)) {
		hw_tlas_builds++;
		hw_omm_selection_signature = omm_selection_sig;
	} else if (accel->is_ready()) {
		hw_omm_selection_signature = omm_selection_sig;
	}
	if (!accel->is_ready()) {
		refuse_hardware("the TLAS could not be built");
	}
}
