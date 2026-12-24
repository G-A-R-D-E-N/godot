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

void RayScene::_check_emitters(const LocalVector<TriangleEmitterSource> &p_sources, const LocalVector<uint32_t> &p_order) {
	const LocalVector<TriangleEmitter> kept(triangle_emitters);
	const LocalVector<uint32_t> kept_rooms(emitter_room_starts);
	const uint32_t kept_count = triangle_emitter_count;
	_update_triangle_emitters(p_sources, p_order);
	change_checks++;
	const bool same = kept_count == triangle_emitter_count && kept.size() == triangle_emitters.size() && kept_rooms.size() == emitter_room_starts.size() &&
			memcmp(kept.ptr(), triangle_emitters.ptr(), kept.size() * sizeof(TriangleEmitter)) == 0 &&
			(kept_rooms.is_empty() || memcmp(kept_rooms.ptr(), emitter_room_starts.ptr(), kept_rooms.size() * sizeof(uint32_t)) == 0);
	if (!same) {
		change_check_errors++;
		print_line(vformat("RAYSCENE_CHECK glowing triangles differ: kept %d, full pass %d", kept_count, triangle_emitter_count));
	}
	if (change_checks % 500 < 2) {
		print_line(vformat("RAYSCENE_CHECK checks %d differences %d lists built %d kept %d", change_checks, change_check_errors, emitter_builds, emitter_builds_skipped));
	}
}

bool RayScene::_emitter_inputs_changed(const LocalVector<TriangleEmitterSource> &p_sources, const LocalVector<uint32_t> &p_order) {
	if (!_only_changes()) {
		return true;
	}
	_gather_emitter_inputs(p_sources, p_order, emitter_inputs_scratch);
	if (triangle_emitters_built && triangle_emitter_buffer.is_valid() && emitter_inputs_scratch == emitter_inputs) {
		emitter_builds_skipped++;
		if (GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/debug_check_changes")) {
			_check_emitters(p_sources, p_order);
		}
		return false;
	}
	SWAP(emitter_inputs, emitter_inputs_scratch);
	emitter_builds++;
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

static void _count_boxes(const LocalVector<AABB> &p_boxes, uint32_t p_from, HashMap<uint32_t, int32_t> &r_counts, int32_t p_step) {
	for (uint32_t i = p_from; i < p_boxes.size(); i++) {
		r_counts[hash_murmur3_buffer(&p_boxes[i], sizeof(AABB))] += p_step;
	}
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
	const bool only_changes = _only_changes();
	const bool check = only_changes && GLOBAL_GET_CACHED(bool, "rendering/global_illumination/ray_scene/debug_check_changes");
	const uint32_t first = r_moved.size();
	if (only_changes) {
		if (!moved_state.placed.is_empty() && moved_state.anchor == anchor) {
			diff_placed_instances(moved_state.placed, placed_instances, anchor, r_moved);
		}
		moved_state.placed = placed_instances;
	} else {
		moved_state.placed.clear();
	}
	if (!only_changes || check) {
		LocalVector<AABB> full;
		diff_all_instances(placed_instances, anchor, !moved_state.known.is_empty() && moved_state.anchor == anchor, moved_state.known, check ? full : r_moved);
		if (check) {
			HashMap<uint32_t, int32_t> counts;
			_count_boxes(r_moved, first, counts, 1);
			_count_boxes(full, 0, counts, -1);
			change_checks++;
			for (const KeyValue<uint32_t, int32_t> &entry : counts) {
				if (entry.value != 0) {
					change_check_errors++;
					print_line(vformat("RAYSCENE_CHECK moved objects differ: %d boxes against %d of the full pass", r_moved.size() - first, full.size()));
					break;
				}
			}
		}
	} else {
		moved_state.known.clear();
	}
	moved_state.anchor = anchor;
	moved_state.signature = instance_signature;
}
