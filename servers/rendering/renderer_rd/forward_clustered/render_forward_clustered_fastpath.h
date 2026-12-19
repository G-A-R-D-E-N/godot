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

#include <cstdint>

namespace RendererForwardClusteredFastPath {

template <typename TElement>
struct FlatSortEntry {
	uint64_t sort_key2;
	uint64_t sort_key1;
	uintptr_t owner;
	TElement *elem;
};

template <typename TElement>
struct FlatSortEntryComparator {
	_FORCE_INLINE_ bool operator()(const FlatSortEntry<TElement> &p_a, const FlatSortEntry<TElement> &p_b) const {
		if (p_a.sort_key2 != p_b.sort_key2) {
			return p_a.sort_key2 < p_b.sort_key2;
		}
		if (p_a.sort_key1 != p_b.sort_key1) {
			return p_a.sort_key1 < p_b.sort_key1;
		}
		return p_a.owner < p_b.owner;
	}
};

template <typename TElement>
static _FORCE_INLINE_ void sort_by_key_flat(TElement **p_elements, uint32_t p_size, LocalVector<FlatSortEntry<TElement>> &p_scratch) {
	if (p_size <= 1) {
		return;
	}
	p_scratch.resize(p_size);
	FlatSortEntry<TElement> *dst = p_scratch.ptr();
	for (uint32_t i = 0; i < p_size; i++) {
		TElement *e = p_elements[i];
		dst[i].sort_key2 = e->sort.sort_key2;
		dst[i].sort_key1 = e->sort.sort_key1;
		dst[i].owner = reinterpret_cast<uintptr_t>(e->owner);
		dst[i].elem = e;
	}
	SortArray<FlatSortEntry<TElement>, FlatSortEntryComparator<TElement>> sorter;
	sorter.sort(dst, p_size);
	for (uint32_t i = 0; i < p_size; i++) {
		p_elements[i] = dst[i].elem;
	}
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
		if (p_a.surface_shadow != p_b.surface_shadow) {
			return p_a.surface_shadow < p_b.surface_shadow;
		}
		if (p_a.packed != p_b.packed) {
			return p_a.packed < p_b.packed;
		}
		return p_a.owner < p_b.owner;
	}
};

template <typename TElement, uint32_t DOUBLE_SIDED_FLAG, uint32_t BASE_FLAGS_MASK>
static _FORCE_INLINE_ void sort_by_shadow_key_flat(TElement **p_elements, uint32_t p_size, LocalVector<FlatShadowEntry<TElement>> &p_scratch) {
	if (p_size <= 1) {
		return;
	}
	p_scratch.resize(p_size);
	FlatShadowEntry<TElement> *dst = p_scratch.ptr();
	for (uint32_t i = 0; i < p_size; i++) {
		TElement *e = p_elements[i];
		const auto *inst = e->owner;
		uint64_t packed = (uint64_t(e->primitive) & 0xFu) |
				((uint64_t((e->flags & DOUBLE_SIDED_FLAG) != 0)) << 4) |
				((uint64_t(inst->mirror != 0)) << 5) |
				((uint64_t(inst->dithered_fade_cache != 0)) << 6) |
				((uint64_t(inst->base_flags & BASE_FLAGS_MASK)) << 8) |
				((uint64_t(e->sort.lod_index) & 0xFFu) << 40);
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

	_FORCE_INLINE_ void push(RID p_va, RID p_ia, RID p_pipe, RID p_xform, RID p_mat, const void *p_push, uint32_t p_push_size, uint32_t p_instances) {
		RenderingDevice::FastDrawItem item;
		item.vertex_array = p_va;
		item.index_array = p_ia;
		item.pipeline = p_pipe;
		item.xforms_uniform_set = p_xform;
		item.material_uniform_set = p_mat;
		memcpy(item.push_data, p_push, p_push_size);
		item.instance_count = p_instances;
		item.use_indices = p_ia.is_valid() ? 1 : 0;
		items.push_back(item);
	}

	_FORCE_INLINE_ void flush(RenderingDevice *p_rd, RenderingDevice::DrawListID p_dl, uint32_t p_xform_set, uint32_t p_mat_set, uint32_t p_push_size, RID &r_va, RID &r_ia, RID &r_pipe, RID &r_xform, RID &r_mat) {
		if (!items.is_empty()) {
			p_rd->draw_list_submit_fast_batch(p_dl, items.ptr(), items.size(), p_xform_set, p_mat_set, p_push_size);
			items.clear();
			r_va = RID();
			r_ia = RID();
			r_pipe = RID();
			r_xform = RID();
			r_mat = RID();
		}
	}
};

} // namespace RendererForwardClusteredFastPath
