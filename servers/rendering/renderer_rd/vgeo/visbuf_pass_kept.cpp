/**************************************************************************/
/*  visbuf_pass_kept.cpp                                                  */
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

#include "visbuf_pass.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_placement_tree.h"

using namespace RendererRD;

void VisbufPass::_count_kept_batch(const SurfaceBatchGpu &p_batch, bool p_added) {
	const uint64_t clusters = uint64_t(p_batch.placement_count) * p_batch.meshlet_count;
	if (kept_material_users.size() <= p_batch.material_id) {
		kept_material_users.resize_initialized(p_batch.material_id + 1u);
		kept_material_offsets.resize_initialized(p_batch.material_id + 1u);
		kept_material_cut_outs.resize_initialized(p_batch.material_id + 1u);
	}
	if (p_added) {
		kept_count++;
		kept_cluster_total += clusters;
		kept_placement_total += p_batch.placement_count;
		kept_material_users[p_batch.material_id]++;
		kept_material_offsets[p_batch.material_id] = (p_batch.draw_flags & 4u) != 0u;
		kept_material_cut_outs[p_batch.material_id] = (p_batch.draw_flags & 2u) != 0u;
	} else {
		kept_count--;
		kept_cluster_total -= clusters;
		kept_placement_total -= p_batch.placement_count;
		kept_material_users[p_batch.material_id]--;
	}
}

bool VisbufPass::keep_batches(KeptBatches &r_kept, uint32_t p_first_pending) {
	if (!singleton) {
		return false;
	}
	VisbufPass &pass = *singleton;
	const uint32_t end = pass.pending_batches.size();
	uint64_t clusters = 0;
	uint64_t placements = 0;
	for (uint32_t i = p_first_pending; i < end; i++) {
		placements += pass.pending_batches[i].placement_count;
		clusters += uint64_t(pass.pending_batches[i].placement_count) * pass.pending_batches[i].meshlet_count;
	}
	const uint64_t least = get_lod_error_px() > 0.0f ? placements : clusters;
	if (pass._get_least_kept() + least > pass._get_list_room() / 4u * 3u) {
		return false;
	}
	if (pass.kept_count == 0u) {
		MaterialStorage::get_singleton()->visbuf_note_changes(true);
	}
	for (uint32_t i = p_first_pending; i < end; i++) {
		uint32_t slot = pass.kept_batches.size();
		if (pass.free_kept_batches.is_empty()) {
			pass.kept_batches.push_back(pass.pending_batches[i]);
			pass.kept_next.push_back(r_kept.first);
		} else {
			slot = pass.free_kept_batches[pass.free_kept_batches.size() - 1u];
			pass.free_kept_batches.resize(pass.free_kept_batches.size() - 1u);
			pass.kept_batches[slot] = pass.pending_batches[i];
			pass.kept_next[slot] = r_kept.first;
		}
		r_kept.first = slot;
		r_kept.count++;
		pass.changed_kept_batches.push_back(slot);
		pass._count_kept_batch(pass.kept_batches[slot], true);
		if (packs_small_batches()) {
			if (pass.kept_order_places.size() <= slot) {
				pass.kept_order_places.resize(slot + 1u);
			}
			pass.kept_order_places[slot] = pass._add_to_batch_order(slot, pass.kept_batches[slot].placement_count);
		}
		if (pass.placement_tree) {
			pass._place_in_tree(slot);
		}
		pass._link_kept_batch(slot);
	}
	pass.pending_batches.resize(p_first_pending);
	pass.pending_cluster_total -= MIN(clusters, pass.pending_cluster_total);
	pass.pending_least_drawn -= MIN(least, pass.pending_least_drawn);
	return true;
}

void VisbufPass::release_batches(KeptBatches &r_kept) {
	if (singleton) {
		VisbufPass &pass = *singleton;
		uint32_t slot = r_kept.first;
		for (uint32_t i = 0; i < r_kept.count; i++) {
			pass._count_kept_batch(pass.kept_batches[slot], false);
			if (packs_small_batches()) {
				pass._remove_from_batch_order(slot);
			}
			if (pass.placement_tree) {
				pass.placement_tree->release(slot);
			}
			pass._unlink_kept_batch(slot);
			pass.kept_batches[slot] = SurfaceBatchGpu();
			pass.free_kept_batches.push_back(slot);
			pass.changed_kept_batches.push_back(slot);
			slot = pass.kept_next[slot];
		}
		if (pass.kept_count == 0u) {
			pass.kept_batches.clear();
			pass.kept_next.clear();
			pass.free_kept_batches.clear();
			pass.changed_kept_batches.clear();
			pass.kept_order_places.clear();
			pass.kept_links.clear();
			pass.kept_by_clusters.clear();
			MaterialStorage::get_singleton()->visbuf_note_changes(false);
		}
	}
	r_kept = KeptBatches();
}

void VisbufPass::_link_kept_batch(uint32_t p_slot) {
	const SurfaceBatchGpu &batch = kept_batches[p_slot];
	VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists();
	VisbufStepChooser::Copies copies;
	bool lacks_room = false;
	if (!pool || !pool->get_step_chooser() || !pool->find_step_tree(batch.meshlet_offset, copies, lacks_room)) {
		return;
	}
	copies.from = batch.placement_offset;
	copies.count = batch.placement_count;
	pool->get_step_chooser()->keep(p_slot, copies);
	if (kept_links.size() < kept_batches.size()) {
		kept_links.resize_initialized(kept_batches.size());
	}
	const uint32_t *first = kept_by_clusters.getptr(batch.meshlet_offset);
	KeptLink &link = kept_links[p_slot];
	link.is_linked = true;
	link.last = UINT32_MAX;
	link.next = first ? *first : UINT32_MAX;
	if (first) {
		kept_links[*first].last = p_slot;
	}
	kept_by_clusters.insert(batch.meshlet_offset, p_slot);
}

void VisbufPass::_unlink_kept_batch(uint32_t p_slot) {
	if (p_slot >= kept_links.size() || !kept_links[p_slot].is_linked) {
		return;
	}
	const KeptLink link = kept_links[p_slot];
	kept_links[p_slot] = KeptLink();
	if (link.next != UINT32_MAX) {
		kept_links[link.next].last = link.last;
	}
	if (link.last != UINT32_MAX) {
		kept_links[link.last].next = link.next;
	} else if (link.next != UINT32_MAX) {
		kept_by_clusters.insert(kept_batches[p_slot].meshlet_offset, link.next);
	} else {
		kept_by_clusters.erase(kept_batches[p_slot].meshlet_offset);
	}
	if (VisbufGeometryPool *pool = VisbufGeometryPool::get_singleton_if_exists()) {
		if (pool->get_step_chooser()) {
			pool->get_step_chooser()->release(p_slot);
		}
	}
}

void VisbufPass::change_kept_clusters(uint32_t p_old_offset, uint32_t p_offset, uint32_t p_count, float p_tree_error) {
	const uint32_t *found = singleton ? singleton->kept_by_clusters.getptr(p_old_offset) : nullptr;
	if (!found) {
		return;
	}
	VisbufPass &pass = *singleton;
	const uint32_t first = *found;
	uint32_t last = first;
	for (uint32_t slot = first; slot != UINT32_MAX; slot = pass.kept_links[slot].next) {
		SurfaceBatchGpu &batch = pass.kept_batches[slot];
		pass._count_kept_batch(batch, false);
		batch.meshlet_offset = p_offset;
		batch.meshlet_count = p_count;
		batch.tree_error = p_tree_error;
		pass._count_kept_batch(batch, true);
		pass.changed_kept_batches.push_back(slot);
		last = slot;
	}
	pass.kept_by_clusters.erase(p_old_offset);
	if (const uint32_t *others = pass.kept_by_clusters.getptr(p_offset)) {
		pass.kept_links[last].next = *others;
		pass.kept_links[*others].last = last;
	}
	pass.kept_by_clusters.insert(p_offset, first);
	pass.outside_from = UINT32_MAX;
}

bool VisbufPass::take_kept_lacks_room() {
	const bool lacks_room = singleton && singleton->kept_lacks_room;
	if (lacks_room) {
		singleton->kept_lacks_room = false;
	}
	return lacks_room;
}

void VisbufPass::draw_kept_batches(bool p_enabled) {
	if (singleton) {
		singleton->draws_kept = p_enabled;
	}
}

void VisbufPass::find_changed_kept_materials(LocalVector<uint32_t> &r_materials) {
	r_materials.clear();
	if (!has_kept_batches()) {
		return;
	}
	VisbufPass &pass = *singleton;
	MaterialStorage::get_singleton()->visbuf_take_changed_materials(pass.changed_materials);
	const auto check = [&](uint32_t p_id) {
		if (p_id < pass.kept_material_users.size() && pass.kept_material_users[p_id] > 0u && (!pass.material_table.refresh_material(p_id) || pass.material_table.material_has_depth_offset(p_id) != pass.kept_material_offsets[p_id] || pass.material_table.material_is_cut_out(p_id) != pass.kept_material_cut_outs[p_id])) {
			r_materials.push_back(p_id);
		}
	};
	const bool knows_holes = GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_solid_without_holes");
	if (pass.kept_know_holes != knows_holes) {
		pass.kept_know_holes = knows_holes;
		for (uint32_t id = 0; id < pass.kept_material_users.size(); id++) {
			check(id);
		}
		return;
	}
	for (const RID &material : pass.changed_materials) {
		check(pass.material_table.find_material(material, false));
		check(pass.material_table.find_material(material, true));
	}
}

bool VisbufPass::uses_material(const KeptBatches &p_kept, const LocalVector<uint32_t> &p_materials) {
	uint32_t slot = p_kept.first;
	for (uint32_t i = 0; i < p_kept.count; i++) {
		if (p_materials.has(singleton->kept_batches[slot].material_id)) {
			return true;
		}
		slot = singleton->kept_next[slot];
	}
	return false;
}

void VisbufPass::_place_in_tree(uint32_t p_slot) {
	const SurfaceBatchGpu &batch = kept_batches[p_slot];
	float sphere[4] = {};
	const bool can_hide = (batch.draw_flags & 4u) == 0u;
	const bool fits = can_hide && VisbufGeometryPool::get_singleton()->get_surface_sphere(batch.meshlet_offset, sphere);
	placement_tree->keep(p_slot, fits ? sphere : nullptr, batch.placement_offset, batch.placement_count);
}

void VisbufPass::_prepare_placement_tree() {
	if (placement_tree && !GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_keep_surfaces")) {
		WARN_PRINT_ONCE("rendering/occlusion/visbuf_placement_tree needs rendering/occlusion/visbuf_keep_surfaces. Every placed copy is tested on its own.");
	}
	placement_tree_used = placement_tree && draws_kept && placement_tree->prepare();
	if (!placement_tree_used) {
		outside_batches.clear();
		outside_from = UINT32_MAX;
		return;
	}
	if (placement_tree->take_outside_changed() || outside_from == UINT32_MAX) {
		outside_batches.clear();
		for (const uint32_t slot : placement_tree->get_outside()) {
			outside_batches.push_back(kept_batches[slot]);
		}
		outside_from = UINT32_MAX;
	}
}

void VisbufPass::_cull_placement_tree(const SceneInputs &p_inputs, const FrameParams &p_frame, bool p_second_look, ClassifyPushConstant p_push_constant) {
	VisbufPlacementTree::CullInputs cull;
	cull.view_ubo = classify_hiz_ubo[p_second_look];
	cull.pyramid = p_frame.hiz_mipmaps > 0 ? p_frame.hiz_texture : dummy_rg16f_tex;
	cull.pyramid_sampler = nearest_hiz_sampler;
	cull.counters_buffer = hw_draw_count_buffer;
	cull.hidden_objects_buffer = hidden_objects_buffer;
	cull.hidden_objects_dispatch_buffer = hidden_objects_dispatch_buffer;
	cull.view_proj = p_push_constant.view_proj;
	cull.viewport_size[0] = p_push_constant.viewport_and_thresh[0];
	cull.viewport_size[1] = p_push_constant.viewport_and_thresh[1];
	cull.proj_scale_y = p_push_constant.viewport_and_thresh[3];
	for (int axis = 0; axis < 3; axis++) {
		cull.camera_pos[axis] = p_push_constant.camera_pos[axis];
	}
	cull.max_copies = p_push_constant.max_clusters;
	cull.collects_stats = (p_push_constant.flags & 8u) != 0u;
	placement_tree->cull(cull, p_second_look);
	if (!p_second_look) {
		p_push_constant.flags |= CLASSIFY_LISTED_COPIES;
		_run_classify_step(p_inputs, p_frame, STEP_OBJECTS, false, p_push_constant);
	}
}

VisbufPass::BatchOrder &VisbufPass::_get_batch_order(uint32_t p_copies) {
	uint32_t order = 0;
	while (order < BATCH_ORDERS - 1u && p_copies > (1u << (order * BATCH_ORDER_COPY_BITS))) {
		order++;
	}
	return batch_orders[order];
}

uint32_t VisbufPass::_add_to_batch_order(uint32_t p_batch, uint32_t p_copies) {
	BatchOrder &order = _get_batch_order(p_copies);
	const uint32_t place = order.batches.size();
	order.batches.push_back(p_batch);
	order.note_change(place);
	return place;
}

void VisbufPass::_remove_from_batch_order(uint32_t p_slot) {
	BatchOrder &order = _get_batch_order(kept_batches[p_slot].placement_count);
	const uint32_t place = kept_order_places[p_slot];
	const uint32_t last_slot = order.batches[order.batches.size() - 1u];
	order.batches[place] = last_slot;
	kept_order_places[last_slot] = place;
	order.batches.resize(order.batches.size() - 1u);
	order.note_change(place);
}

bool VisbufPass::_upload_batch_orders(uint32_t p_kept_end) {
	uint32_t kept_counts[BATCH_ORDERS];
	uint32_t most_kept = 0;
	for (uint32_t i = 0; i < BATCH_ORDERS; i++) {
		kept_counts[i] = batch_orders[i].batches.size();
		most_kept = MAX(most_kept, kept_counts[i]);
	}
	const uint32_t last_capacity = batch_order_capacity;
	if (!VisbufGeometryPool::ensure_gpu_buffer(batch_order_buffer, batch_order_capacity, most_kept + outside_batches.size() + pending_batches.size(), BATCH_ORDERS * sizeof(uint32_t), 32768u)) {
		return false;
	}
	uint32_t batch = p_kept_end;
	for (const SurfaceBatchGpu &outside : outside_batches) {
		_add_to_batch_order(batch++, outside.placement_count);
	}
	for (const SurfaceBatchGpu &pending : pending_batches) {
		_add_to_batch_order(batch++, pending.placement_count);
	}
	const bool lists_kept = draws_kept && !placement_tree_used;
	for (uint32_t i = 0; i < BATCH_ORDERS; i++) {
		BatchOrder &order = batch_orders[i];
		const uint32_t skipped = lists_kept ? 0u : kept_counts[i];
		order.first = i * batch_order_capacity + skipped;
		order.count = order.batches.size() - skipped;
		const uint32_t from = batch_order_capacity != last_capacity ? 0u : order.changed_from;
		const uint32_t end = batch_order_capacity != last_capacity ? order.batches.size() : MIN(order.changed_end, order.batches.size());
		if (from < end) {
			RD::get_singleton()->buffer_update(batch_order_buffer, (i * batch_order_capacity + from) * uint32_t(sizeof(uint32_t)), (end - from) * uint32_t(sizeof(uint32_t)), order.batches.ptr() + from);
		}
		order.batches.resize(kept_counts[i]);
		order.changed_from = UINT32_MAX;
		order.changed_end = 0;
	}
	return true;
}

bool VisbufPass::_upload_batches() {
	_prepare_placement_tree();
	const uint32_t kept_end = kept_batches.size();
	const uint32_t pending_from = kept_end + outside_batches.size();
	if (!VisbufGeometryPool::ensure_gpu_buffer(batches_buffer, batches_capacity, pending_from + pending_batches.size(), sizeof(SurfaceBatchGpu), 32768u)) {
		return false;
	}
	RD *rd = RD::get_singleton();
	changed_kept_batches.sort();
	for (uint32_t i = 0; i < changed_kept_batches.size();) {
		const uint32_t from = changed_kept_batches[i];
		uint32_t to = from;
		while (i < changed_kept_batches.size() && changed_kept_batches[i] <= to + 64u) {
			to = changed_kept_batches[i++];
		}
		rd->buffer_update(batches_buffer, from * uint32_t(sizeof(SurfaceBatchGpu)), (to - from + 1u) * uint32_t(sizeof(SurfaceBatchGpu)), kept_batches.ptr() + from);
	}
	changed_kept_batches.clear();
	if (outside_from != kept_end && !outside_batches.is_empty()) {
		rd->buffer_update(batches_buffer, kept_end * uint32_t(sizeof(SurfaceBatchGpu)), outside_batches.size() * uint32_t(sizeof(SurfaceBatchGpu)), outside_batches.ptr());
	}
	outside_from = placement_tree_used ? kept_end : UINT32_MAX;
	if (!pending_batches.is_empty()) {
		rd->buffer_update(batches_buffer, pending_from * uint32_t(sizeof(SurfaceBatchGpu)), pending_batches.size() * uint32_t(sizeof(SurfaceBatchGpu)), pending_batches.ptr());
	}
	return !packs_small_batches() || _upload_batch_orders(kept_end);
}
