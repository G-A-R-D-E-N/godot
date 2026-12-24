/**************************************************************************/
/*  visbuf_tree_steps.h                                                   */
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

#include "servers/rendering/renderer_rd/vgeo/visbuf_compact_geometry.h"

namespace RendererRD {

struct VisbufStepsHead {
	uint32_t magic;
	uint32_t version;
	uint32_t table_bytes;
	uint32_t surface_count;
	uint32_t step_count;
	uint32_t part_count;
	uint32_t meshlet_size;
	uint32_t front_bytes;
	uint64_t back_bytes;
	uint64_t settings_hash;
	uint8_t set_hash[16];
};

struct VisbufStepsSurface {
	uint8_t source_hash[16];
	float sphere[4];
	uint32_t mesh_surface;
	uint32_t source_vertices;
	uint32_t source_triangles;
	uint32_t meshlet_count;
	uint32_t vertex_word_count;
	uint32_t triangle_word_count;
	uint32_t full_detail_meshlets;
	uint32_t root_triangles;
};

struct VisbufStepsStep {
	float error;
	uint32_t first_part;
	uint32_t part_count;
	uint32_t byte_count;
	uint64_t start;
};

struct VisbufStepsPart {
	uint32_t surface;
	uint32_t first_meshlet;
	uint32_t meshlet_count;
	uint32_t first_vertex_word;
	uint32_t vertex_word_count;
	uint32_t first_triangle_word;
	uint32_t triangle_word_count;
	uint32_t byte_count;
	uint64_t start;
};

struct VisbufStepsPackHead {
	uint32_t magic;
	uint32_t version;
	uint32_t head_size;
	uint32_t name_count;
	uint64_t index_start;
	uint64_t front_start;
	uint64_t back_start;
	uint64_t total_size;
	uint32_t tree_count;
	uint32_t largest_front;
	uint64_t reserved;
};

struct VisbufStepsPackEntry {
	uint8_t mesh_key[16];
	uint64_t front;
	uint64_t back;
	uint32_t front_bytes;
	uint32_t back_bytes;
};

static_assert(sizeof(VisbufStepsHead) == 64, "VisbufStepsHead must be 64 bytes.");
static_assert(sizeof(VisbufStepsSurface) == 64, "VisbufStepsSurface must be 64 bytes.");
static_assert(sizeof(VisbufStepsStep) == 24, "VisbufStepsStep must be 24 bytes.");
static_assert(sizeof(VisbufStepsPart) == 40, "VisbufStepsPart must be 40 bytes.");
static_assert(sizeof(VisbufStepsPackHead) == 64, "VisbufStepsPackHead must be 64 bytes.");
static_assert(sizeof(VisbufStepsPackEntry) == 40, "VisbufStepsPackEntry must be 40 bytes.");

class VisbufTreeSteps {
public:
	static constexpr uint32_t SET_MAGIC = 0x32545647u;
	static constexpr uint32_t PACK_MAGIC = 0x32505647u;
	static constexpr uint32_t VERSION = 2u;
	static constexpr uint32_t ONE_PIECE_BYTES = 65536u;
	static constexpr uint32_t LARGEST_PART_BYTES = 1048576u;
	static constexpr uint32_t MOST_STEPS = 8u;

	struct Surface {
		VisbufStepsSurface about = {};
		VisbufCompactGeometry::Packed data;
	};

	struct View {
		const VisbufStepsHead *head = nullptr;
		const VisbufStepsSurface *surfaces = nullptr;
		const VisbufStepsStep *steps = nullptr;
		const VisbufStepsPart *parts = nullptr;
	};

	static bool write_set(const LocalVector<Surface> &p_surfaces, const uint8_t p_set_hash[16], uint64_t p_settings_hash,
			LocalVector<uint8_t> &r_front, LocalVector<uint8_t> &r_back);

	static bool open_front(const uint8_t *p_front, uint64_t p_size, View &r_view);

	static const VisbufCompactMeshletGpu *get_meshlets(const uint8_t *p_part) { return reinterpret_cast<const VisbufCompactMeshletGpu *>(p_part); }
	static const uint32_t *get_vertex_words(const uint8_t *p_part, const VisbufStepsPart &p_about) { return reinterpret_cast<const uint32_t *>(p_part + uint64_t(p_about.meshlet_count) * sizeof(VisbufCompactMeshletGpu)); }
	static const uint32_t *get_triangle_words(const uint8_t *p_part, const VisbufStepsPart &p_about) { return get_vertex_words(p_part, p_about) + p_about.vertex_word_count; }

	static bool join_steps(const View &p_view, const uint8_t *p_front, const uint8_t *p_back, uint32_t p_step_count, LocalVector<VisbufCompactGeometry::Packed> &r_surfaces);
	static const char *check_set(const View &p_view, const uint8_t *p_front, const uint8_t *p_back);

	static void sort_names(LocalVector<VisbufStepsPackEntry> &r_entries);
	static const VisbufStepsPackEntry *find_set(const VisbufStepsPackEntry *p_entries, uint32_t p_count, const uint8_t p_mesh_key[16]);
};

} // namespace RendererRD
