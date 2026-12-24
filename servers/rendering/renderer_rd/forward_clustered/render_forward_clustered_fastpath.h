/**************************************************************************/
/*  render_forward_clustered_fastpath.h                                   */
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

#include "core/templates/local_vector.h"
#include "core/templates/sort_array.h"

#include <atomic>
#include <cstdint>

#if defined(_MSC_VER) && (defined(_M_IX86) || (defined(_M_X64) && !defined(_M_ARM64EC)))
#include <xmmintrin.h>
#define RFC_PREFETCH(ptr) _mm_prefetch(reinterpret_cast<const char *>(ptr), _MM_HINT_T0)
#elif defined(__GNUC__) || defined(__clang__)
#define RFC_PREFETCH(ptr) __builtin_prefetch((ptr), 0, 3)
#else
#define RFC_PREFETCH(ptr) ((void)0)
#endif

namespace RendererForwardClusteredFastPath {

template <typename TElement>
struct FlatSortEntry {
	uint64_t high_key;
	uint64_t mid_key;
	uint64_t low_key;
	uintptr_t owner;
	TElement *elem;
};

template <typename TElement>
struct FlatSortEntryComparator {
	_FORCE_INLINE_ bool operator()(const FlatSortEntry<TElement> &p_a, const FlatSortEntry<TElement> &p_b) const {
		if (p_a.high_key != p_b.high_key) {
			return p_a.high_key < p_b.high_key;
		}
		if (p_a.mid_key != p_b.mid_key) {
			return p_a.mid_key < p_b.mid_key;
		}
		if (p_a.low_key != p_b.low_key) {
			return p_a.low_key < p_b.low_key;
		}
		return p_a.owner < p_b.owner;
	}
};

template <typename TElement>
static _FORCE_INLINE_ void fill_flat_sort_entries(TElement *const *p_elements, uint32_t p_size, FlatSortEntry<TElement> *dst, bool p_depth_last) {
	for (uint32_t i = 0; i < p_size; i++) {
		if (i + 4 < p_size) {
			RFC_PREFETCH(p_elements[i + 4]);
		}
		TElement *e = p_elements[i];
		const auto *inst = e->owner;
		const uint64_t k2 = e->sort.sort_key2;
		const uint64_t k1 = e->sort.sort_key1;
		const uint64_t pipe_state =
				(uint64_t((inst->base_flags >> 12) & 0xFu)) |
				(uint64_t(inst->mirror != 0) << 4) |
				(uint64_t(inst->dithered_fade_cache != 0) << 5) |
				(uint64_t(inst->mesh_instance.is_valid()) << 6) |
				(uint64_t(e->primitive & 0xFu) << 7) |
				(uint64_t((k1 >> 8) & 0xFu) << 11) |
				(uint64_t(e->uses_lightmap_specular != 0) << 15) |
				(uint64_t(e->surface_format_hash) << 16);
		dst[i].high_key = (k2 & 0xFFFFFFFFFF000000ULL) | pipe_state;
		dst[i].mid_key = ((k2 & 0xFFFFFFULL) << 40) | ((k1 >> 24) & 0xFFFFFFFFFFULL);
		dst[i].low_key = p_depth_last ? (((k1 & 0xFF0FFFULL) << 4) | ((k1 >> 12) & 0xFULL)) : (k1 & 0xFFFFFFULL);
		dst[i].owner = reinterpret_cast<uintptr_t>(inst);
		dst[i].elem = e;
	}
}

template <typename TElement>
static _FORCE_INLINE_ void sort_by_key_flat(TElement **p_elements, uint32_t p_size, LocalVector<FlatSortEntry<TElement>> &p_scratch, bool p_depth_last = false) {
	if (p_size <= 1) {
		return;
	}
	p_scratch.resize_uninitialized(p_size);
	FlatSortEntry<TElement> *dst = p_scratch.ptr();
	fill_flat_sort_entries(p_elements, p_size, dst, p_depth_last);
	SortArray<FlatSortEntry<TElement>, FlatSortEntryComparator<TElement>> sorter;
	sorter.sort(dst, p_size);
	for (uint32_t i = 0; i < p_size; i++) {
		p_elements[i] = dst[i].elem;
	}
}

struct LastOrder {
	LocalVector<uint32_t> slots;
	LocalVector<uint32_t> kept;
	LocalVector<uint32_t> moved;
	uint32_t count = 0;
	uint64_t total = 0;
	uint64_t total_moved = 0;
	uint64_t full_sorts = 0;
};

template <typename TElement>
struct FlatSortIndexComparator {
	const FlatSortEntry<TElement> *entries = nullptr;
	_FORCE_INLINE_ bool operator()(uint32_t p_a, uint32_t p_b) const {
		return FlatSortEntryComparator<TElement>()(entries[p_a], entries[p_b]);
	}
};

template <typename TElement>
static void sort_by_key_from_last_order(TElement **p_elements, uint32_t p_size, LocalVector<FlatSortEntry<TElement>> &p_scratch, LastOrder &r_order, bool p_depth_last) {
	static constexpr uint32_t NONE = UINT32_MAX;
	p_scratch.resize_uninitialized(p_size);
	FlatSortEntry<TElement> *entries = p_scratch.ptr();
	fill_flat_sort_entries(p_elements, p_size, entries, p_depth_last);

	const uint32_t slot_count = r_order.count;
	r_order.slots.resize(slot_count);
	r_order.kept.resize(p_size);
	r_order.moved.resize(p_size);
	uint32_t *slots = r_order.slots.ptr();
	uint32_t *kept = r_order.kept.ptr();
	uint32_t *moved = r_order.moved.ptr();
	uint32_t kept_count = 0;
	uint32_t moved_count = 0;
	if (slot_count > 0) {
		memset(slots, 0xFF, sizeof(uint32_t) * slot_count);
	}
	for (uint32_t i = 0; i < p_size; i++) {
		const uint32_t position = entries[i].elem->sorted_position;
		if (position < slot_count && slots[position] == NONE) {
			slots[position] = i;
		} else {
			moved[moved_count++] = i;
		}
	}

	FlatSortIndexComparator<TElement> before;
	before.entries = entries;
	for (uint32_t s = 0; s < slot_count; s++) {
		const uint32_t i = slots[s];
		if (i == NONE) {
			continue;
		}
		if (kept_count == 0 || before(kept[kept_count - 1], i)) {
			kept[kept_count++] = i;
		} else if (kept_count == 1 || before(kept[kept_count - 2], i)) {
			moved[moved_count++] = kept[kept_count - 1];
			kept[kept_count - 1] = i;
		} else {
			moved[moved_count++] = i;
		}
	}

	r_order.count = p_size;
	r_order.total += p_size;
	r_order.total_moved += moved_count;
	if (moved_count > p_size / 4) {
		r_order.full_sorts++;
		SortArray<FlatSortEntry<TElement>, FlatSortEntryComparator<TElement>> sorter;
		sorter.sort(entries, p_size);
		for (uint32_t i = 0; i < p_size; i++) {
			p_elements[i] = entries[i].elem;
			p_elements[i]->sorted_position = i;
		}
		return;
	}

	SortArray<uint32_t, FlatSortIndexComparator<TElement>> sorter;
	sorter.compare = before;
	sorter.sort(moved, moved_count);
	uint32_t k = 0;
	uint32_t m = 0;
	for (uint32_t i = 0; i < p_size; i++) {
		const bool take_moved = k == kept_count || (m < moved_count && before(moved[m], kept[k]));
		TElement *e = entries[take_moved ? moved[m++] : kept[k++]].elem;
		p_elements[i] = e;
		e->sorted_position = i;
	}
}

template <typename TElement>
static uint32_t count_out_of_order(TElement *const *p_elements, uint32_t p_size, LocalVector<FlatSortEntry<TElement>> &p_scratch, bool p_depth_last) {
	p_scratch.resize_uninitialized(p_size);
	fill_flat_sort_entries(p_elements, p_size, p_scratch.ptr(), p_depth_last);
	uint32_t wrong = 0;
	for (uint32_t i = 1; i < p_size; i++) {
		wrong += FlatSortEntryComparator<TElement>()(p_scratch[i], p_scratch[i - 1]);
	}
	return wrong;
}

template <typename TElement>
struct FlatShadowEntry {
	uintptr_t shader_shadow;
	uint64_t material_uniform_set_shadow;
	uintptr_t surface_shadow;
	uint64_t packed;
	uintptr_t owner;
	TElement *elem;
};

template <typename TElement>
struct FlatShadowEntryComparator {
	_FORCE_INLINE_ bool operator()(const FlatShadowEntry<TElement> &p_a, const FlatShadowEntry<TElement> &p_b) const {
		if (p_a.shader_shadow != p_b.shader_shadow) {
			return p_a.shader_shadow < p_b.shader_shadow;
		}
		if (p_a.material_uniform_set_shadow != p_b.material_uniform_set_shadow) {
			return p_a.material_uniform_set_shadow < p_b.material_uniform_set_shadow;
		}
		if (p_a.packed != p_b.packed) {
			return p_a.packed < p_b.packed;
		}
		if (p_a.surface_shadow != p_b.surface_shadow) {
			return p_a.surface_shadow < p_b.surface_shadow;
		}
		return p_a.owner < p_b.owner;
	}
};

template <typename TElement, uint32_t DOUBLE_SIDED_FLAG, uint32_t BASE_FLAGS_MASK>
static _FORCE_INLINE_ void sort_by_shadow_key_flat(TElement **p_elements, uint32_t p_size, LocalVector<FlatShadowEntry<TElement>> &p_scratch) {
	if (p_size <= 1) {
		return;
	}
	p_scratch.resize_uninitialized(p_size);
	FlatShadowEntry<TElement> *dst = p_scratch.ptr();
	for (uint32_t i = 0; i < p_size; i++) {
		if (i + 4 < p_size) {
			RFC_PREFETCH(p_elements[i + 4]);
		}
		TElement *e = p_elements[i];
		const auto *inst = e->owner;
		uint64_t packed = (uint64_t(e->primitive) & 0xFu) |
				((uint64_t((e->flags & DOUBLE_SIDED_FLAG) != 0)) << 4) |
				((uint64_t(inst->mirror != 0)) << 5) |
				((uint64_t(inst->dithered_fade_cache != 0)) << 6) |
				((uint64_t(inst->base_flags & BASE_FLAGS_MASK)) << 8) |
				((uint64_t(e->sort.lod_index) & 0xFFu) << 40) |
				((uint64_t(e->surface_format_hash) & 0xFFu) << 48);
		dst[i].shader_shadow = reinterpret_cast<uintptr_t>(e->shader_shadow);
		dst[i].material_uniform_set_shadow = e->material_uniform_set_shadow.get_id();
		dst[i].surface_shadow = reinterpret_cast<uintptr_t>(e->surface_shadow);
		dst[i].packed = packed;
		dst[i].owner = reinterpret_cast<uintptr_t>(inst);
		dst[i].elem = e;
	}
	SortArray<FlatShadowEntry<TElement>, FlatShadowEntryComparator<TElement>> sorter;
	sorter.sort(dst, p_size);
	for (uint32_t i = 0; i < p_size; i++) {
		p_elements[i] = dst[i].elem;
	}
}

template <typename TElement, uint32_t DOUBLE_SIDED_FLAG, uint32_t PARTICLE_TRAILS_FLAG, uint32_t BASE_FLAGS_MASK>
static _FORCE_INLINE_ bool can_merge_shadow_surface(const TElement *p_prev, const TElement *p_curr, bool p_prev_dithered, bool p_curr_dithered, uint32_t p_repeats, uint32_t p_max_repeats) {
	if (p_prev == nullptr || p_repeats >= p_max_repeats) {
		return false;
	}
	const auto *prev_inst = p_prev->owner;
	const auto *curr_inst = p_curr->owner;
	if (prev_inst->instance_count != 1 || curr_inst->instance_count != 1) {
		return false;
	}
	if (((p_prev->flags | p_curr->flags) & PARTICLE_TRAILS_FLAG) != 0) {
		return false;
	}
	return p_prev->shader_shadow == p_curr->shader_shadow &&
			p_prev->material_uniform_set_shadow == p_curr->material_uniform_set_shadow &&
			p_prev->surface_shadow == p_curr->surface_shadow &&
			p_prev->primitive == p_curr->primitive &&
			(p_prev->flags & DOUBLE_SIDED_FLAG) == (p_curr->flags & DOUBLE_SIDED_FLAG) &&
			p_prev->sort.lod_index == p_curr->sort.lod_index &&
			prev_inst->mirror == curr_inst->mirror &&
			p_prev_dithered == p_curr_dithered &&
			prev_inst->transforms_uniform_set == curr_inst->transforms_uniform_set &&
			(prev_inst->base_flags & BASE_FLAGS_MASK) == (curr_inst->base_flags & BASE_FLAGS_MASK);
}

template <typename TShaderData, typename TSpec, typename TPrimitive, typename TCullMode, typename TVertexFormat>
struct PipelineLookupCache {
	TShaderData *mask_shader = nullptr;
	uint32_t mask_color_flags = UINT32_MAX;
	uint32_t mask_ubershader = UINT32_MAX;
	uint64_t mask_value = 0;

	bool valid = false;
	bool ubershader = false;
	TPrimitive primitive = TPrimitive(0);
	TCullMode cull_mode = TCullMode(0);
	TVertexFormat vertex_format = -1;
	uint32_t color_pass_flags = 0;
	TSpec spec = {};

	template <typename TVersion>
	_FORCE_INLINE_ uint64_t get_input_mask(TShaderData *p_shader, TVersion p_version, uint32_t p_color_flags, uint32_t p_uber) {
		if (likely(p_shader == mask_shader && p_color_flags == mask_color_flags && p_uber == mask_ubershader)) {
			return mask_value;
		}
		mask_value = p_shader->get_vertex_input_mask(p_version, p_color_flags, p_uber);
		mask_shader = p_shader;
		mask_color_flags = p_color_flags;
		mask_ubershader = p_uber;
		return mask_value;
	}

	_FORCE_INLINE_ bool matches(TShaderData *p_shader, TShaderData *p_prev_shader, uint32_t p_uber, TPrimitive p_prim, TCullMode p_cull, TVertexFormat p_vf, uint32_t p_color_flags, const TSpec &p_spec) const {
		return valid && !ubershader && p_uber == 0 && p_shader == p_prev_shader &&
				p_prim == primitive && p_cull == cull_mode && p_vf == vertex_format &&
				p_color_flags == color_pass_flags &&
				p_spec.packed_0 == spec.packed_0 && p_spec.packed_1 == spec.packed_1 && p_spec.packed_2 == spec.packed_2;
	}

	_FORCE_INLINE_ void record(uint32_t p_uber, TPrimitive p_prim, TCullMode p_cull, TVertexFormat p_vf, uint32_t p_color_flags, const TSpec &p_spec) {
		valid = true;
		ubershader = p_uber != 0;
		primitive = p_prim;
		cull_mode = p_cull;
		vertex_format = p_vf;
		color_pass_flags = p_color_flags;
		spec = p_spec;
	}
};

struct FastDrawBatch {
	LocalVector<RenderingDevice::FastDrawItem> items;
	uint32_t xform_set = 0;
	uint32_t mat_set = 0;
	uint32_t push_size = 0;

	template <uint32_t PUSH_SIZE>
	_FORCE_INLINE_ void begin(uint32_t p_xform_set, uint32_t p_mat_set, uint32_t p_reserve = 0) {
		static_assert(PUSH_SIZE <= sizeof(RenderingDevice::FastDrawItem::push_data), "FastDrawItem::push_data too small for PUSH_SIZE");
		items.clear();
		if (p_reserve > items.get_capacity()) {
			items.reserve(p_reserve);
		}
		xform_set = p_xform_set;
		mat_set = p_mat_set;
		push_size = PUSH_SIZE;
	}

	_FORCE_INLINE_ void push(const RenderingDevice::FastDrawItem &p_item, const void *p_push) {
		const uint32_t n = items.size();
		items.resize_uninitialized(n + 1);
		RenderingDevice::FastDrawItem &dst = items[n];
		dst.vertex_array = p_item.vertex_array;
		dst.index_array = p_item.index_array;
		dst.pipeline = p_item.pipeline;
		dst.xforms_uniform_set = p_item.xforms_uniform_set;
		dst.material_uniform_set = p_item.material_uniform_set;
		dst.instance_count = p_item.instance_count;
		dst.use_indices = p_item.use_indices;
		memcpy(dst.push_data, p_push, push_size);
	}

	_FORCE_INLINE_ bool flush(RenderingDevice *p_rd, RenderingDevice::DrawListID p_dl) {
		if (items.is_empty()) {
			return false;
		}
		p_rd->draw_list_submit_fast_batch(p_dl, items.ptr(), items.size(), xform_set, mat_set, push_size);
		items.clear();
		return true;
	}
};

struct VertexCacheKey {
	void *mesh_surface;
	uint64_t input_mask;
	uint32_t slot;
	bool mv;
	bool pt;
};

template <typename TVertexFormat>
struct VertexCacheResult {
	RID vertex_array_rd;
	TVertexFormat vertex_format;
};

template <typename TVertexFormat, typename TMeshStorage, typename TSurf>
_FORCE_INLINE_ VertexCacheResult<TVertexFormat> resolve_cached_va(TMeshStorage *p_ms, TSurf *p_surf, const VertexCacheKey &p_key) {
	const uint8_t flags = (p_key.mv ? 1u : 0u) | (p_key.pt ? 2u : 0u);
	auto &fva = p_surf->fast_va[p_key.slot];
	if (likely(fva.surface == p_key.mesh_surface && fva.input_mask == p_key.input_mask && fva.flags == flags)) {
		return { fva.vertex_array_rd, fva.vertex_format };
	}
	RID va;
	TVertexFormat vf;
	p_ms->mesh_surface_get_vertex_arrays_and_format(p_key.mesh_surface, p_key.input_mask, p_key.mv, p_key.pt, va, vf);
	fva.surface = likely(va.is_valid()) ? p_key.mesh_surface : nullptr;
	fva.input_mask = p_key.input_mask;
	fva.flags = flags;
	fva.vertex_array_rd = va;
	fva.vertex_format = vf;
	return { va, vf };
}

template <typename TMeshStorage, typename TSurf>
_FORCE_INLINE_ bool resolve_surface_indirect(TMeshStorage *p_ms, TSurf *p_surf, uint32_t p_gen, bool p_shadow_pass, bool p_pass2_only) {
	if (unlikely(p_surf->indirect_gen != p_gen)) {
		p_surf->indirect_flags = (p_ms->mesh_surface_has_indirect_draw(p_surf->surface) ? 1u : 0u) |
				(p_ms->mesh_surface_has_indirect_draw_pass2(p_surf->surface) ? 2u : 0u) |
				((p_surf->surface_shadow && p_ms->mesh_surface_has_indirect_draw_shadow(p_surf->surface_shadow)) ? 4u : 0u);
		std::atomic_thread_fence(std::memory_order_release);
		p_surf->indirect_gen = p_gen;
	}
	if (p_shadow_pass) {
		return (p_surf->indirect_flags & 4u) != 0;
	}
	return (p_surf->indirect_flags & 1u) != 0 || (p_pass2_only && (p_surf->indirect_flags & 2u) != 0);
}

template <typename TMeshStorage, typename TSurf>
_FORCE_INLINE_ void init_surface_fast_fields(TMeshStorage *p_ms, TSurf *p_sd) {
	const uint64_t f = p_ms->mesh_surface_get_format(p_sd->surface);
	const uint64_t h = f ^ (f >> 16) ^ (f >> 32) ^ (f >> 48);
	p_sd->surface_format_hash = uint8_t((h ^ (h >> 8)) & 0xFFu);
	p_sd->index_array_lod0 = p_ms->mesh_surface_waits_for_buffers(p_sd->surface) ? RID() : p_ms->mesh_surface_get_index_array(p_sd->surface, 0);
	p_sd->index_array_shadow_lod0 = p_ms->mesh_surface_waits_for_buffers(p_sd->surface_shadow) ? RID() : p_ms->mesh_surface_get_index_array(p_sd->surface_shadow, 0);
}

template <typename TMeshStorage, typename TSurf>
_FORCE_INLINE_ RID get_lod0_index_array(TMeshStorage *p_ms, const TSurf *p_surf, bool p_shadow) {
	const RID index_array = p_shadow ? p_surf->index_array_shadow_lod0 : p_surf->index_array_lod0;
	return likely(index_array.is_valid()) ? index_array : p_ms->mesh_surface_get_index_array(p_shadow ? p_surf->surface_shadow : p_surf->surface, 0);
}

template <typename TParticlesStorage, typename TMeshStorage, typename TSurf, typename TPush>
_FORCE_INLINE_ void fill_motion_vector_offsets(TParticlesStorage *p_ps, TMeshStorage *p_ms, TSurf *p_surf, bool p_any_mm_mv, uint32_t p_particles_flag, uint32_t p_mm_flag, TPush &r_pc) {
	if (unlikely(p_surf->owner->base_flags & p_particles_flag)) {
		p_ps->particles_get_instance_buffer_motion_vectors_offsets(p_surf->owner->data->base, r_pc.multimesh_motion_vectors_current_offset, r_pc.multimesh_motion_vectors_previous_offset);
	} else if (unlikely(p_any_mm_mv && (p_surf->owner->base_flags & p_mm_flag))) {
		p_ms->_multimesh_get_motion_vectors_offsets(p_surf->owner->data->base, r_pc.multimesh_motion_vectors_current_offset, r_pc.multimesh_motion_vectors_previous_offset);
	} else {
		r_pc.multimesh_motion_vectors_current_offset = 0;
		r_pc.multimesh_motion_vectors_previous_offset = 0;
	}
}

} // namespace RendererForwardClusteredFastPath
