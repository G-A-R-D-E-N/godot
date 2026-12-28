/**************************************************************************/
/*  ray_accel.h                                                           */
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

#pragma once

#include "GardenCore/rendering/gi_stack/ray_omm.h"
#include "GardenCore/rendering/gi_stack/ray_scene.h"
#include "GardenCore/rendering/gi_stack/shaders/ray_accel_gather.glsl.gen.h"

#include "core/math/transform_3d.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "core/variant/dictionary.h"
#include "servers/rendering/rendering_device.h"

namespace RendererRD {

class RayAccel {
public:
	static constexpr uint32_t TLAS_MIN_CAPACITY = 1024;
	static constexpr uint32_t SOUP_BYTES_PER_TRIANGLE = 36;
	static constexpr uint64_t OMM_BLAS_RETIRE_FRAMES = 4u;

	enum BlasResult {
		BLAS_READY,
		BLAS_DEFERRED,
		BLAS_FAILED,
	};

	struct Limits {
		uint32_t max_instances = 262144;
		uint32_t blas_per_frame = 64;
		uint32_t blas_triangles_per_frame = 2000000;
		uint32_t blas_budget_us = 2000;
		bool release_build_data = true;
		bool compact = true;
		uint32_t skinned_rebuild_interval = 30;
		uint32_t skinned_refit_interval = 2;
		uint32_t skinned_rebuilds_per_frame = 4;
	};

	struct InstanceRecord {
		RID mesh;
		RID blas;
		RID skinned;
		uint64_t omm_signature = 0;
		Transform3D transform;
		uint32_t custom_index = 0;
		uint32_t mask = 0xFF;
		uint32_t instance_class = RayScene::INSTANCE_CLASS_OPAQUE;
	};

	struct Counters {
		uint64_t frames = 0;
		uint64_t blas_built_total = 0;
		uint64_t blas_freed_total = 0;
		uint64_t blas_failed_total = 0;
		uint64_t blas_deferred_total = 0;
		uint64_t blas_split_built_total = 0;
		uint64_t tlas_builds = 0;
		uint64_t tlas_creates = 0;
		uint64_t rids_created = 0;
		uint64_t rids_freed = 0;
		uint64_t blas_record_us = 0;
		uint64_t tlas_record_us = 0;
		uint64_t tlas_last_record_us = 0;
		uint64_t soup_bytes = 0;
		uint64_t blas_storage_bytes = 0;
		uint64_t triangles = 0;
		uint32_t blas_released = 0;
		uint32_t blas_compacted = 0;
		uint32_t blas_compacting = 0;
		uint64_t compaction_saved_bytes = 0;
		uint32_t skinned_count = 0;
		uint32_t skinned_refit_frame = 0;
		uint32_t skinned_rebuilt_frame = 0;
		uint32_t skinned_waiting_frame = 0;
		uint64_t skinned_soup_bytes = 0;
		uint64_t skinned_storage_bytes = 0;
		uint32_t blas_built_frame = 0;
		uint64_t blas_frame_us = 0;
		uint32_t blas_deferred_frame = 0;
		uint32_t blas_freed_frame = 0;
		uint32_t triangles_built_frame = 0;
		uint32_t instances_in_tlas = 0;
		uint32_t instances_skipped_cap = 0;
		uint32_t instances_skipped_unbuilt = 0;
		uint32_t tlas_capacity = 0;
		uint32_t blas_count = 0;
		uint32_t blas_split = 0;
		uint32_t blas_geometries = 0;
		uint64_t omm_built_total = 0;
		uint64_t omm_storage_bytes = 0;
	};

private:
	struct Blas {
		RID soup;
		RID blas;
		RayOmm::BuiltMicromap omm;
		uint64_t generation = 0;
		uint64_t split_key = 0;
		uint64_t last_used_frame = 0;
		uint32_t triangles = 0;
		uint32_t soup_bytes = 0;
		uint64_t storage_bytes = 0;
		uint32_t geometries = 1;
		bool failed = false;
		bool released = false;
		bool compacting = false;
		bool compacted = false;
	};

	struct BlasKey {
		RID mesh;
		uint64_t omm_signature = 0;

		bool operator==(const BlasKey &p_other) const {
			return mesh == p_other.mesh && omm_signature == p_other.omm_signature;
		}
	};

	struct BlasKeyHasher {
		static uint32_t hash(const BlasKey &p_key) {
			return hash_one_uint64(p_key.mesh.get_id() ^ (p_key.omm_signature * 0x9e3779b97f4a7c15ull));
		}
	};

	HashMap<BlasKey, Blas, BlasKeyHasher> blases;
	RayOmm::AlphaCache omm_alpha_cache;
	RID tlas;
	uint32_t tlas_capacity = 0;
	bool tlas_built = false;
	bool blas_changed = false;
	uint64_t blas_topology_generation = 1;
	bool cap_logged = false;
	HashSet<BlasKey, BlasKeyHasher> deferred_seen;
	struct CompactPending {
		BlasKey key;
		RID blas;
	};
	LocalVector<CompactPending> compact_pending;

	struct Skinned {
		RID mesh;
		uint64_t generation = 0;
		uint64_t split_key = 0;
		uint64_t last_used_frame = 0;
		RID soup;
		RID blas;
		uint32_t soup_bytes = 0;
		uint64_t storage_bytes = 0;
		uint32_t refits = 0;
		uint64_t seen = 0;
		uint64_t last_refit_frame = 0;
		bool built = false;
	};

	struct Gather {
		uint64_t generation = 0;
		uint64_t split_key = 0;
		uint64_t last_used_frame = 0;
		RID table;
		LocalVector<uint32_t> ranges;
	};

	HashMap<RID, Skinned> skinned;
	HashMap<RID, Gather> gathers;
	RayAccelGatherShaderRD *gather_shader = nullptr;
	RID gather_version;
	RID gather_pipeline;
	bool gather_created = false;
	Limits limits;
	Counters counters;

	void _free_blas(Blas &r_blas);
	void _free_tlas();
	void _finish_compactions();
	void _retire_unused_omm_blases();
	void _release(RID p_rid);
	void _free_skinned(Skinned &r_skinned);
	bool _ensure_gather_pipeline();
	static RID _create_soup(const RayScene::Triangle *p_triangles, uint32_t p_count, const uint32_t *p_order, bool p_writable);
	static uint32_t _soup_geometries(RD::AccelerationStructureGeometry *r_geometries, RID p_soup, uint32_t p_count, uint32_t p_opaque_count);

public:
	RayAccel() {}
	~RayAccel();

	void begin_frame(const Limits &p_limits);
	RayOmm::AlphaCache &get_omm_alpha_cache() { return omm_alpha_cache; }
	bool has_blas(RID p_mesh, uint64_t p_generation, uint64_t p_split_key, uint64_t p_omm_signature = 0) const;
	bool can_build_blas(uint32_t p_count) const;
	BlasResult ensure_blas(RID p_mesh, uint64_t p_generation, uint64_t p_split_key, uint64_t p_omm_signature, const RayScene::Triangle *p_triangles, uint32_t p_count, const uint32_t *p_order, uint32_t p_opaque_count, const RayOmm::BakeInput *p_omm_input = nullptr, RID *r_blas_out = nullptr);
	BlasResult ensure_skinned(RID p_instance, RID p_mesh, uint64_t p_generation, uint64_t p_split_key, const RayScene::Triangle *p_triangles, uint32_t p_count, const uint32_t *p_order, uint32_t p_opaque_count, const LocalVector<uint32_t> &p_gather, const LocalVector<uint32_t> &p_ranges);
	void update_skinned();
	void mesh_removed(RID p_mesh);
	void reset();
	bool update_tlas(const LocalVector<InstanceRecord> &p_records, bool p_force, uint32_t p_skipped_cap, uint32_t p_skipped_unbuilt);

	bool blas_changed_this_frame() const { return blas_changed; }
	uint64_t get_blas_topology_generation() const { return blas_topology_generation; }
	RID get_tlas() const { return tlas; }
	bool is_ready() const { return tlas.is_valid() && tlas_built; }
	const Counters &get_counters() const { return counters; }
	uint32_t get_max_instances() const { return limits.max_instances; }
	String get_text() const;
	Dictionary get_dictionary() const;

	static BitField<RD::AccelerationStructureInstanceFlagBits> instance_flags(uint32_t p_class);
};

} // namespace RendererRD
