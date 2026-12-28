/**************************************************************************/
/*  ray_scene_changes.cpp                                                 */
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

#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/config/project_settings.h"
#include "core/templates/hashfuncs.h"

using namespace RendererRD;

bool RayScene::EmitterInputs::operator==(const EmitterInputs &p_other) const {
	return anchor == p_other.anchor && filter == p_other.filter && sources.size() == p_other.sources.size() && surfaces.size() == p_other.surfaces.size() &&
			(sources.is_empty() || memcmp(sources.ptr(), p_other.sources.ptr(), sources.size() * sizeof(Source)) == 0) &&
			(surfaces.is_empty() || memcmp(surfaces.ptr(), p_other.surfaces.ptr(), surfaces.size()) == 0);
}

void RayScene::_gather_emitter_inputs(const LocalVector<TriangleEmitterSource> &p_sources, const LocalVector<uint32_t> &p_order, EmitterInputs &r_inputs) const {
	r_inputs.anchor = anchor;
	r_inputs.filter = int64_t(GLOBAL_GET_CACHED(int, "rendering/global_illumination/ray_scene/emitter_instance"));
	r_inputs.sources.resize(p_sources.size());
	r_inputs.surfaces.clear();
	for (uint32_t i = 0; i < p_sources.size(); i++) {
		const TriangleEmitterSource &source = p_sources[i];
		const MeshEntry *mesh = meshes.getptr(source.mesh);
		EmitterInputs::Source &input = r_inputs.sources[i];
		memset(&input, 0, sizeof(input));
		input.mesh = source.mesh.get_id();
		for (int k = 0; k < 3; k++) {
			for (int j = 0; j < 3; j++) {
				input.transform[k * 4 + j] = source.transform.basis.rows[k][j];
			}
			input.transform[k * 4 + 3] = source.transform.origin[k];
		}
		input.order = source.instance < p_order.size() ? p_order[source.instance] : UINT32_MAX;
		input.material_offset = source.material_offset;
		input.surface_count = source.surface_count;
		input.build_serial = mesh && mesh->built ? mesh->build_serial : 0;
		input.triangle_offset = mesh ? mesh->triangle_offset : 0;
		input.window_range = source.window_range;
		input.proxied = source.proxied ? 1u : 0u;
		for (uint32_t s = source.material_offset; s < source.material_offset + source.surface_count; s++) {
			uint8_t state = 0;
			if (s < materials.size()) {
				const Material &material = materials[s];
				const bool emissive = material.emission[0] > 0.0f || material.emission[1] > 0.0f || material.emission[2] > 0.0f || material.emission_texture != 0;
				state = emissive && (material.flags & MATERIAL_FLAG_SKIP) == 0 ? 2 : 1;
			}
			r_inputs.surfaces.push_back(state);
		}
	}
}

bool RayScene::_only_changes() const {
	return GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/update_only_changes");
}

bool RayScene::_emitter_inputs_changed(const LocalVector<TriangleEmitterSource> &p_sources, const LocalVector<uint32_t> &p_order) {
	if (!_only_changes()) {
		emitter_inputs = EmitterInputs();
		return true;
	}
	_gather_emitter_inputs(p_sources, p_order, emitter_inputs_scratch);
	if (triangle_emitters_built && triangle_emitter_buffer.is_valid() && emitter_inputs_scratch == emitter_inputs) {
		return false;
	}
	SWAP(emitter_inputs, emitter_inputs_scratch);
	return true;
}

static uint32_t _placed_bit(const RayScene::PlacedInstance &p_placed) {
	return hash_murmur3_buffer(&p_placed.world_to_object[0], sizeof(float) * 4) & 4095u;
}

uint64_t RayScene::PlacedInstance::key() const {
	const uint32_t seed = hash_murmur3_buffer(&box, sizeof(AABB));
	return (uint64_t(hash_murmur3_buffer(world_to_object, sizeof(world_to_object), seed)) << 32) | hash_murmur3_buffer(world_to_object, sizeof(world_to_object), ~seed);
}

AABB RayScene::PlacedInstance::world_bounds(const Vector3 &p_anchor) const {
	const float *m = world_to_object;
	const Transform3D transform(m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[3], m[7], m[11]);
	AABB bounds = transform.affine_inverse().xform(box);
	bounds.position += p_anchor;
	return bounds;
}

static void _drop_present(const LocalVector<RayScene::PlacedInstance> &p_all, HashMap<uint64_t, const RayScene::PlacedInstance *> &r_candidates) {
	if (r_candidates.is_empty()) {
		return;
	}
	uint64_t bits[64] = {};
	for (const KeyValue<uint64_t, const RayScene::PlacedInstance *> &entry : r_candidates) {
		const uint32_t bit = _placed_bit(*entry.value);
		bits[bit >> 6] |= uint64_t(1) << (bit & 63u);
	}
	for (const RayScene::PlacedInstance &placed : p_all) {
		const uint32_t bit = _placed_bit(placed);
		if ((bits[bit >> 6] >> (bit & 63u)) & 1u) {
			r_candidates.erase(placed.key());
		}
	}
}

void RayScene::diff_placed_instances(const LocalVector<PlacedInstance> &p_before, const LocalVector<PlacedInstance> &p_now, const Vector3 &p_anchor, LocalVector<AABB> &r_moved) {
	HashMap<uint64_t, const PlacedInstance *> came;
	HashMap<uint64_t, const PlacedInstance *> gone;
	uint32_t b = 0;
	uint32_t n = 0;
	while (b < p_before.size() || n < p_now.size()) {
		if (n >= p_now.size() || (b < p_before.size() && p_before[b].owner < p_now[n].owner)) {
			gone.insert(p_before[b].key(), &p_before[b]);
			b++;
		} else if (b >= p_before.size() || p_now[n].owner < p_before[b].owner) {
			came.insert(p_now[n].key(), &p_now[n]);
			n++;
		} else {
			if (memcmp(p_before[b].world_to_object, p_now[n].world_to_object, sizeof(PlacedInstance::world_to_object)) != 0 || p_before[b].box != p_now[n].box) {
				gone.insert(p_before[b].key(), &p_before[b]);
				came.insert(p_now[n].key(), &p_now[n]);
			}
			b++;
			n++;
		}
	}
	_drop_present(p_before, came);
	_drop_present(p_now, gone);
	for (const KeyValue<uint64_t, const PlacedInstance *> &entry : came) {
		r_moved.push_back(entry.value->world_bounds(p_anchor));
	}
	for (const KeyValue<uint64_t, const PlacedInstance *> &entry : gone) {
		r_moved.push_back(entry.value->world_bounds(p_anchor));
	}
}

void RayScene::diff_all_instances(const LocalVector<PlacedInstance> &p_now, const Vector3 &p_anchor, bool p_report, HashMap<uint64_t, AABB> &r_known, LocalVector<AABB> &r_moved) {
	HashMap<uint64_t, AABB> current;
	current.reserve(p_now.size());
	for (const PlacedInstance &placed : p_now) {
		const uint64_t key = placed.key();
		if (current.has(key)) {
			continue;
		}
		const AABB *known = r_known.getptr(key);
		if (known) {
			current.insert(key, *known);
			continue;
		}
		const AABB bounds = placed.world_bounds(p_anchor);
		current.insert(key, bounds);
		if (p_report) {
			r_moved.push_back(bounds);
		}
	}
	if (p_report) {
		for (const KeyValue<uint64_t, AABB> &entry : r_known) {
			if (!current.has(entry.key)) {
				r_moved.push_back(entry.value);
			}
		}
	}
	r_known = current;
}

void RayScene::collect_moved_instances(LocalVector<AABB> &r_moved) {
	r_moved.clear();
	MutexLock lock(mesh_mutex);
	for (const AABB &box : skinned_moved) {
		r_moved.push_back(box);
	}
	if (moved_state.signature == instance_signature) {
		return;
	}
	const bool has_before = moved_state.anchor == anchor;
	if (_only_changes()) {
		if (!moved_state.placed.is_empty() && has_before) {
			diff_placed_instances(moved_state.placed, placed_instances, anchor, r_moved);
		}
		moved_state.known.clear();
	} else {
		if (moved_state.known.is_empty()) {
			diff_all_instances(moved_state.placed, anchor, false, moved_state.known, r_moved);
		}
		diff_all_instances(placed_instances, anchor, !moved_state.known.is_empty() && has_before, moved_state.known, r_moved);
	}
	moved_state.placed = placed_instances;
	moved_state.anchor = anchor;
	moved_state.signature = instance_signature;
}
