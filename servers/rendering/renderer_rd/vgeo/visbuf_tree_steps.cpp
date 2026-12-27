/**************************************************************************/
/*  visbuf_tree_steps.cpp                                                 */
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

#include "visbuf_tree_steps.h"

#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"

#include "core/templates/sort_array.h"

#include <cstring>

using namespace RendererRD;

namespace {

constexpr float STEP_ERRORS[] = { 1.7f, 0.85f, 0.43f, 0.21f, 0.11f, 0.05f, 0.0f };
constexpr uint32_t STEP_ERROR_COUNT = sizeof(STEP_ERRORS) / sizeof(STEP_ERRORS[0]);
constexpr uint32_t LEAST_STEP_BYTES = 16384u;

struct Cut {
	uint32_t meshlets = 0;
	uint32_t vertex_words = 0;
	uint32_t triangle_words = 0;

	uint64_t bytes_since(const Cut &p_from) const {
		return uint64_t(meshlets - p_from.meshlets) * sizeof(VisbufCompactMeshletGpu) + uint64_t(vertex_words - p_from.vertex_words + triangle_words - p_from.triangle_words) * sizeof(uint32_t);
	}
};

uint32_t _align(uint32_t p_bytes) {
	return (p_bytes + 15u) & ~15u;
}

uint32_t _get_triangle_words(const VisbufCompactMeshletGpu &p_meshlet) {
	return (VisbufCompactGeometry::get_vertex_count(p_meshlet) + 1u) / 2u + (VisbufCompactGeometry::get_triangle_count(p_meshlet) * 18u + 31u) / 32u;
}

uint32_t _get_vertex_end(const uint32_t *p_triangle_words, const VisbufCompactMeshletGpu &p_meshlet) {
	uint32_t end = 0;
	const uint32_t stride = VisbufCompactGeometry::has_color(p_meshlet) ? 5u : 4u;
	for (uint32_t i = 0; i < VisbufCompactGeometry::get_vertex_count(p_meshlet); i++) {
		end = MAX(end, VisbufCompactGeometry::find_vertex(p_triangle_words, p_meshlet, i) + stride);
	}
	return end;
}

template <typename T>
void _append(LocalVector<uint8_t> &r_bytes, const T *p_from, uint32_t p_count) {
	const uint32_t start = r_bytes.size();
	r_bytes.resize_initialized(start + p_count * uint32_t(sizeof(T)));
	if (p_count > 0u) {
		memcpy(r_bytes.ptr() + start, p_from, p_count * sizeof(T));
	}
}

struct Group {
	float values[5];

	bool operator<(const Group &p_other) const { return memcmp(values, p_other.values, sizeof(values)) < 0; }
};

struct ByMeshKey {
	bool operator()(const VisbufStepsPackEntry &p_a, const VisbufStepsPackEntry &p_b) const {
		return memcmp(p_a.mesh_key, p_b.mesh_key, sizeof(p_a.mesh_key)) < 0;
	}
};

}

bool VisbufTreeSteps::write_set(const LocalVector<Surface> &p_surfaces, const uint8_t p_set_hash[16], uint64_t p_settings_hash,
		LocalVector<uint8_t> &r_front, LocalVector<uint8_t> &r_back) {
	r_front.clear();
	r_back.clear();
	LocalVector<LocalVector<Cut>> cuts;
	cuts.resize(p_surfaces.size());
	uint64_t total = 0;
	for (uint32_t s = 0; s < p_surfaces.size(); s++) {
		const VisbufCompactGeometry::Packed &data = p_surfaces[s].data;
		if (data.meshlets.is_empty()) {
			return false;
		}
		cuts[s].resize(data.meshlets.size() + 1u);
		cuts[s][0] = Cut();
		for (uint32_t i = 0; i < data.meshlets.size(); i++) {
			const VisbufCompactMeshletGpu &meshlet = data.meshlets[i];
			Cut cut = cuts[s][i];
			if (meshlet.triangle_offset != cut.triangle_words || (i > 0u && meshlet.parent_error > data.meshlets[i - 1u].parent_error)) {
				return false;
			}
			cut.meshlets++;
			cut.triangle_words += _get_triangle_words(meshlet);
			cut.vertex_words = MAX(cut.vertex_words, _get_vertex_end(data.triangle_words.ptr(), meshlet));
			cuts[s][i + 1u] = cut;
		}
		const Cut &all = cuts[s][data.meshlets.size()];
		if (all.triangle_words != data.triangle_words.size() || all.vertex_words != data.vertex_words.size()) {
			return false;
		}
		total += all.bytes_since(Cut());
	}
	if (p_surfaces.is_empty() || total > UINT32_MAX / 2u) {
		return false;
	}

	const auto find_cut = [&](uint32_t p_surface, float p_error) {
		const LocalVector<VisbufCompactMeshletGpu> &meshlets = p_surfaces[p_surface].data.meshlets;
		uint32_t low = 0;
		uint32_t high = meshlets.size();
		while (low < high) {
			const uint32_t middle = (low + high) / 2u;
			if (meshlets[middle].parent_error > p_error) {
				low = middle + 1u;
			} else {
				high = middle;
			}
		}
		return cuts[p_surface][low];
	};
	LocalVector<float> errors;
	if (total > ONE_PIECE_BYTES) {
		uint64_t reached = 0;
		for (uint32_t e = 0; e + 1u < STEP_ERROR_COUNT; e++) {
			uint64_t bytes = 0;
			for (uint32_t s = 0; s < p_surfaces.size(); s++) {
				bytes += find_cut(s, STEP_ERRORS[e]).bytes_since(Cut());
			}
			if (bytes >= reached + LEAST_STEP_BYTES && total >= bytes + LEAST_STEP_BYTES) {
				errors.push_back(STEP_ERRORS[e]);
				reached = bytes;
			}
		}
	}
	errors.push_back(0.0f);

	LocalVector<VisbufStepsStep> steps;
	LocalVector<VisbufStepsPart> parts;
	LocalVector<Cut> reached;
	steps.reserve(errors.size());
	reached.resize(p_surfaces.size());
	for (const float error : errors) {
		VisbufStepsStep step = {};
		step.error = error;
		step.first_part = parts.size();
		for (uint32_t s = 0; s < p_surfaces.size(); s++) {
			const uint32_t meshlet_end = error > 0.0f ? find_cut(s, error).meshlets : p_surfaces[s].data.meshlets.size();
			while (reached[s].meshlets < meshlet_end) {
				const Cut from = reached[s];
				uint32_t end = from.meshlets + 1u;
				while (end < meshlet_end && cuts[s][end + 1u].bytes_since(from) <= LARGEST_PART_BYTES) {
					end++;
				}
				const Cut &to = cuts[s][end];
				VisbufStepsPart part = {};
				part.surface = s;
				part.first_meshlet = from.meshlets;
				part.meshlet_count = to.meshlets - from.meshlets;
				part.first_vertex_word = from.vertex_words;
				part.vertex_word_count = to.vertex_words - from.vertex_words;
				part.first_triangle_word = from.triangle_words;
				part.triangle_word_count = to.triangle_words - from.triangle_words;
				part.byte_count = _align(uint32_t(to.bytes_since(from)));
				parts.push_back(part);
				reached[s] = to;
			}
		}
		step.part_count = parts.size() - step.first_part;
		steps.push_back(step);
	}

	const uint32_t table_bytes = _align(uint32_t(sizeof(VisbufStepsHead) + p_surfaces.size() * sizeof(VisbufStepsSurface) + steps.size() * sizeof(VisbufStepsStep) + parts.size() * sizeof(VisbufStepsPart)));
	uint64_t front_end = table_bytes;
	uint64_t back_end = 0;
	for (uint32_t i = 0; i < steps.size(); i++) {
		uint64_t &end = i == 0u ? front_end : back_end;
		steps[i].start = end;
		for (uint32_t p = steps[i].first_part; p < steps[i].first_part + steps[i].part_count; p++) {
			parts[p].start = end;
			end += parts[p].byte_count;
		}
		steps[i].byte_count = uint32_t(end - steps[i].start);
	}

	VisbufStepsHead head = {};
	head.magic = SET_MAGIC;
	head.version = VERSION;
	head.table_bytes = table_bytes;
	head.surface_count = p_surfaces.size();
	head.step_count = steps.size();
	head.part_count = parts.size();
	head.meshlet_size = sizeof(VisbufCompactMeshletGpu);
	head.front_bytes = uint32_t(front_end);
	head.back_bytes = back_end;
	head.settings_hash = p_settings_hash;
	memcpy(head.set_hash, p_set_hash, sizeof(head.set_hash));
	r_front.reserve(uint32_t(front_end));
	if (back_end > 0u) {
		r_back.reserve(uint32_t(back_end));
	}
	_append(r_front, &head, 1u);
	for (uint32_t s = 0; s < p_surfaces.size(); s++) {
		const VisbufCompactGeometry::Packed &data = p_surfaces[s].data;
		VisbufStepsSurface about = p_surfaces[s].about;
		memcpy(about.sphere, data.meshlets[0].surface_sphere, sizeof(about.sphere));
		about.meshlet_count = data.meshlets.size();
		about.vertex_word_count = data.vertex_words.size();
		about.triangle_word_count = data.triangle_words.size();
		about.full_detail_meshlets = 0;
		about.root_triangles = 0;
		for (const VisbufCompactMeshletGpu &meshlet : data.meshlets) {
			about.full_detail_meshlets += meshlet.lod_error == 0.0f ? 1u : 0u;
			about.root_triangles += meshlet.parent_error >= VisbufClusterDag::ROOT_PARENT_ERROR ? VisbufCompactGeometry::get_triangle_count(meshlet) : 0u;
		}
		_append(r_front, &about, 1u);
	}
	_append(r_front, steps.ptr(), steps.size());
	_append(r_front, parts.ptr(), parts.size());
	r_front.resize_initialized(table_bytes);
	for (uint32_t i = 0; i < steps.size(); i++) {
		LocalVector<uint8_t> &bytes = i == 0u ? r_front : r_back;
		for (uint32_t p = steps[i].first_part; p < steps[i].first_part + steps[i].part_count; p++) {
			const VisbufStepsPart &part = parts[p];
			const VisbufCompactGeometry::Packed &data = p_surfaces[part.surface].data;
			_append(bytes, data.meshlets.ptr() + part.first_meshlet, part.meshlet_count);
			_append(bytes, data.vertex_words.ptr() + part.first_vertex_word, part.vertex_word_count);
			_append(bytes, data.triangle_words.ptr() + part.first_triangle_word, part.triangle_word_count);
			bytes.resize_initialized(uint32_t(part.start) + part.byte_count);
		}
	}
	return r_front.size() == front_end && r_back.size() == back_end;
}

bool VisbufTreeSteps::open_front(const uint8_t *p_front, uint64_t p_size, View &r_view) {
	r_view = View();
	if (p_size < sizeof(VisbufStepsHead)) {
		return false;
	}
	const VisbufStepsHead &head = *reinterpret_cast<const VisbufStepsHead *>(p_front);
	if (head.magic != SET_MAGIC || head.version != VERSION || head.meshlet_size != sizeof(VisbufCompactMeshletGpu) || head.front_bytes != p_size ||
			head.surface_count == 0u || head.step_count == 0u || head.step_count > MOST_STEPS || head.table_bytes > p_size) {
		return false;
	}
	const uint64_t tables = sizeof(VisbufStepsHead) + uint64_t(head.surface_count) * sizeof(VisbufStepsSurface) + uint64_t(head.step_count) * sizeof(VisbufStepsStep) + uint64_t(head.part_count) * sizeof(VisbufStepsPart);
	if (tables > head.table_bytes) {
		return false;
	}
	r_view.head = &head;
	r_view.surfaces = reinterpret_cast<const VisbufStepsSurface *>(p_front + sizeof(VisbufStepsHead));
	r_view.steps = reinterpret_cast<const VisbufStepsStep *>(r_view.surfaces + head.surface_count);
	r_view.parts = reinterpret_cast<const VisbufStepsPart *>(r_view.steps + head.step_count);
	uint32_t next_part = 0;
	uint64_t next_back = 0;
	for (uint32_t i = 0; i < head.step_count; i++) {
		const VisbufStepsStep &step = r_view.steps[i];
		const uint64_t size = i == 0u ? p_size : head.back_bytes;
		if (step.first_part != next_part || step.part_count > head.part_count - next_part || step.start > size || step.byte_count > size - step.start || (i > 0u && step.start != next_back)) {
			return false;
		}
		next_back = i > 0u ? step.start + step.byte_count : 0u;
		next_part += step.part_count;
		uint64_t at = step.start;
		for (uint32_t p = step.first_part; p < next_part; p++) {
			const VisbufStepsPart &part = r_view.parts[p];
			const uint64_t needed = uint64_t(part.meshlet_count) * sizeof(VisbufCompactMeshletGpu) + (uint64_t(part.vertex_word_count) + part.triangle_word_count) * sizeof(uint32_t);
			if (part.surface >= head.surface_count || part.start != at || (part.start & 15u) != 0u || needed > part.byte_count || part.byte_count > step.start + step.byte_count - at) {
				return false;
			}
			const VisbufStepsSurface &surface = r_view.surfaces[part.surface];
			if (uint64_t(part.first_meshlet) + part.meshlet_count > surface.meshlet_count || uint64_t(part.first_vertex_word) + part.vertex_word_count > surface.vertex_word_count ||
					uint64_t(part.first_triangle_word) + part.triangle_word_count > surface.triangle_word_count) {
				return false;
			}
			at += part.byte_count;
		}
	}
	return next_part == head.part_count;
}

bool VisbufTreeSteps::join_steps(const View &p_view, const uint8_t *p_front, const uint8_t *p_back, uint32_t p_step_count, LocalVector<VisbufCompactGeometry::Packed> &r_surfaces) {
	r_surfaces.clear();
	const uint32_t surface_count = p_view.head->surface_count;
	r_surfaces.resize(surface_count);
	LocalVector<Cut> totals;
	totals.resize(surface_count);
	for (uint32_t i = 0; i < p_step_count; i++) {
		const VisbufStepsStep &step = p_view.steps[i];
		for (uint32_t p = step.first_part; p < step.first_part + step.part_count; p++) {
			const VisbufStepsPart &part = p_view.parts[p];
			if (part.surface >= surface_count) {
				return false;
			}
			Cut &t = totals[part.surface];
			if (t.meshlets != part.first_meshlet || t.vertex_words != part.first_vertex_word || t.triangle_words != part.first_triangle_word) {
				return false;
			}
			if (part.meshlet_count > UINT32_MAX - t.meshlets || part.vertex_word_count > UINT32_MAX - t.vertex_words || part.triangle_word_count > UINT32_MAX - t.triangle_words) {
				return false;
			}
			t.meshlets += part.meshlet_count;
			t.vertex_words += part.vertex_word_count;
			t.triangle_words += part.triangle_word_count;
		}
	}
	for (uint32_t s = 0; s < surface_count; s++) {
		r_surfaces[s].meshlets.reserve(totals[s].meshlets);
		r_surfaces[s].vertex_words.reserve(totals[s].vertex_words);
		r_surfaces[s].triangle_words.reserve(totals[s].triangle_words);
	}
	for (uint32_t i = 0; i < p_step_count; i++) {
		const VisbufStepsStep &step = p_view.steps[i];
		for (uint32_t p = step.first_part; p < step.first_part + step.part_count; p++) {
			const VisbufStepsPart &part = p_view.parts[p];
			const uint8_t *bytes = (i == 0u ? p_front : p_back) + part.start;
			VisbufCompactGeometry::Packed &out = r_surfaces[part.surface];
			if (out.meshlets.size() != part.first_meshlet || out.vertex_words.size() != part.first_vertex_word || out.triangle_words.size() != part.first_triangle_word) {
				return false;
			}
			out.meshlets.resize(part.first_meshlet + part.meshlet_count);
			out.vertex_words.resize(part.first_vertex_word + part.vertex_word_count);
			out.triangle_words.resize(part.first_triangle_word + part.triangle_word_count);
			memcpy(out.meshlets.ptr() + part.first_meshlet, get_meshlets(bytes), part.meshlet_count * sizeof(VisbufCompactMeshletGpu));
			memcpy(out.vertex_words.ptr() + part.first_vertex_word, get_vertex_words(bytes, part), part.vertex_word_count * sizeof(uint32_t));
			memcpy(out.triangle_words.ptr() + part.first_triangle_word, get_triangle_words(bytes, part), part.triangle_word_count * sizeof(uint32_t));
		}
	}
	return true;
}

const char *VisbufTreeSteps::check_set(const View &p_view, const uint8_t *p_front, const uint8_t *p_back) {
	const VisbufStepsHead &head = *p_view.head;
	LocalVector<VisbufCompactGeometry::Packed> all;
	if (!join_steps(p_view, p_front, p_back, head.step_count, all)) {
		return "the parts of a surface do not follow each other";
	}
	for (uint32_t s = 0; s < head.surface_count; s++) {
		const VisbufStepsSurface &surface = p_view.surfaces[s];
		if (all[s].meshlets.size() != surface.meshlet_count || all[s].vertex_words.size() != surface.vertex_word_count || all[s].triangle_words.size() != surface.triangle_word_count) {
			return "a surface is not complete after the last step";
		}
	}
	for (uint32_t i = 0; i < head.step_count; i++) {
		const VisbufStepsStep &step = p_view.steps[i];
		if ((i > 0u && !(step.error < p_view.steps[i - 1u].error)) || (i + 1u == head.step_count) != (step.error == 0.0f)) {
			return "the errors of the steps do not fall to zero";
		}
		for (uint32_t p = step.first_part; p < step.first_part + step.part_count; p++) {
			const VisbufStepsPart &part = p_view.parts[p];
			const VisbufCompactGeometry::Packed &data = all[part.surface];
			if (part.meshlet_count == 0u || (part.meshlet_count > 1u && part.byte_count > _align(LARGEST_PART_BYTES))) {
				return "a part is empty or too large";
			}
			const uint32_t vertex_end = part.first_vertex_word + part.vertex_word_count;
			uint32_t triangle_at = part.first_triangle_word;
			for (uint32_t m = part.first_meshlet; m < part.first_meshlet + part.meshlet_count; m++) {
				const VisbufCompactMeshletGpu &meshlet = data.meshlets[m];
				const uint32_t vertex_count = VisbufCompactGeometry::get_vertex_count(meshlet);
				const uint32_t triangle_count = VisbufCompactGeometry::get_triangle_count(meshlet);
				if (vertex_count < 3u || vertex_count > VisbufCompactGeometry::MAX_VERTICES || triangle_count == 0u || triangle_count > VisbufCompactGeometry::MAX_TRIANGLES) {
					return "a cluster has a wrong number of corners or triangles";
				}
				if (meshlet.triangle_offset != triangle_at || uint64_t(triangle_at) + _get_triangle_words(meshlet) > uint64_t(part.first_triangle_word) + part.triangle_word_count) {
					return "the triangles of a cluster are not in its part";
				}
				triangle_at += _get_triangle_words(meshlet);
				if (_get_vertex_end(data.triangle_words.ptr(), meshlet) > vertex_end) {
					return "a cluster needs a corner that a later step brings";
				}
				for (uint32_t t = 0; t < triangle_count; t++) {
					for (uint32_t c = 0; c < 3u; c++) {
						if (VisbufCompactGeometry::unpack_corner(data.triangle_words.ptr(), meshlet, t, c) >= vertex_count) {
							return "a triangle points outside its cluster";
						}
					}
				}
				if (!(meshlet.lod_error >= 0.0f) || !(meshlet.parent_error > meshlet.lod_error) || !(meshlet.parent_error > step.error) || (i > 0u && meshlet.parent_error > p_view.steps[i - 1u].error)) {
					return "a cluster lies in the wrong step";
				}
				if (memcmp(meshlet.surface_sphere, p_view.surfaces[part.surface].sphere, sizeof(meshlet.surface_sphere)) != 0) {
					return "a cluster has another surface sphere";
				}
			}
			if (triangle_at != part.first_triangle_word + part.triangle_word_count) {
				return "a part holds triangles of no cluster";
			}
		}
	}
	uint32_t total_meshlets = 0;
	for (const VisbufCompactGeometry::Packed &data : all) {
		total_meshlets += data.meshlets.size();
	}
	LocalVector<Group> made;
	LocalVector<Group> replaced;
	made.reserve(total_meshlets);
	replaced.reserve(total_meshlets);
	for (const VisbufCompactGeometry::Packed &data : all) {
		for (const VisbufCompactMeshletGpu &meshlet : data.meshlets) {
			if (meshlet.lod_error > 0.0f) {
				made.push_back({ { meshlet.lod_error, meshlet.lod_bounds[0], meshlet.lod_bounds[1], meshlet.lod_bounds[2], meshlet.lod_bounds[3] } });
			}
			if (meshlet.parent_error < VisbufClusterDag::ROOT_PARENT_ERROR) {
				replaced.push_back({ { meshlet.parent_error, meshlet.parent_lod_bounds[0], meshlet.parent_lod_bounds[1], meshlet.parent_lod_bounds[2], meshlet.parent_lod_bounds[3] } });
			}
		}
	}
	made.sort();
	replaced.sort();
	uint32_t at = 0;
	for (uint32_t i = 0; i < made.size(); i++) {
		while (at < replaced.size() && replaced[at] < made[i]) {
			at++;
		}
		if (at == replaced.size() || made[i] < replaced[at]) {
			return "a coarse group replaces nothing";
		}
	}
	return nullptr;
}

void VisbufTreeSteps::sort_names(LocalVector<VisbufStepsPackEntry> &r_entries) {
	SortArray<VisbufStepsPackEntry, ByMeshKey> sorter;
	sorter.sort(r_entries.ptr(), r_entries.size());
}

const VisbufStepsPackEntry *VisbufTreeSteps::find_set(const VisbufStepsPackEntry *p_entries, uint32_t p_count, const uint8_t p_mesh_key[16]) {
	uint32_t low = 0;
	uint32_t high = p_count;
	while (low < high) {
		const uint32_t middle = (low + high) / 2u;
		const int order = memcmp(p_entries[middle].mesh_key, p_mesh_key, 16u);
		if (order == 0) {
			return p_entries + middle;
		}
		if (order < 0) {
			low = middle + 1u;
		} else {
			high = middle;
		}
	}
	return nullptr;
}
