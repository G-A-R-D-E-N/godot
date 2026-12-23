/**************************************************************************/
/*  visbuf_tree_file.h                                                    */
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

#include "servers/rendering/renderer_rd/vgeo/visbuf_cluster_dag.h"

namespace RendererRD {

struct VisbufTreeHead {
	uint32_t magic;
	uint32_t version;
	uint32_t head_size;
	uint32_t total_size;
	uint8_t source_hash[16];
	uint8_t set_hash[16];
	uint64_t settings_hash;
	uint32_t mesh_surface;
	uint32_t set_index;
	uint32_t set_count;
	uint32_t source_vertices;
	uint32_t extra_vertices;
	uint32_t clusters;
	uint32_t levels;
	uint32_t vertex_numbers;
	uint32_t triangle_bytes;
	uint32_t vertex_number_size;
	float sphere[4];
	uint32_t cluster_start;
	uint32_t vertex_number_start;
	uint32_t triangle_start;
	uint32_t extra_start;
	uint32_t extra_source_start;
	uint32_t source_triangles;
	uint32_t reserved[2];
};

struct VisbufTreeCluster {
	float bound_sphere[4];
	float lod_bounds[4];
	float parent_lod_bounds[4];
	uint32_t vertex_start;
	uint32_t triangle_start;
	uint32_t vertex_count;
	uint32_t triangle_count;
	float lod_error;
	float parent_error;
	uint32_t mesh_surface;
	uint32_t reserved[5];
};

struct VisbufTreePackHead {
	uint32_t magic;
	uint32_t version;
	uint32_t head_size;
	uint32_t set_count;
	uint64_t index_start;
	uint64_t total_size;
};

struct VisbufTreePackEntry {
	uint8_t mesh_key[16];
	uint64_t start;
	uint32_t size;
	uint32_t block_count;
};

static_assert(sizeof(VisbufTreeHead) == 144, "VisbufTreeHead must be 144 bytes.");
static_assert(sizeof(VisbufTreeCluster) == 96, "VisbufTreeCluster must be 96 bytes.");
static_assert(sizeof(VisbufTreePackHead) == 32, "VisbufTreePackHead must be 32 bytes.");
static_assert(sizeof(VisbufTreePackEntry) == 32, "VisbufTreePackEntry must be 32 bytes.");

class VisbufTreeFile {
public:
	static constexpr uint32_t BLOCK_MAGIC = 0x31545647u;
	static constexpr uint32_t PACK_MAGIC = 0x31505647u;
	static constexpr uint32_t VERSION = 1u;

	struct SetSurface {
		uint32_t mesh_surface = 0u;
		uint32_t source_vertices = 0u;
		uint32_t source_triangles = 0u;
		uint32_t first_vertex = 0u;
		uint8_t source_hash[16] = {};
		LocalVector<VisbufResidentVertexGpu> extra;
		LocalVector<uint32_t> extra_source;
	};

	struct View {
		const VisbufTreeHead *head = nullptr;
		const VisbufTreeCluster *clusters = nullptr;
		const uint8_t *vertex_numbers = nullptr;
		const uint8_t *triangles = nullptr;
		const VisbufResidentVertexGpu *extra = nullptr;
		const uint32_t *extra_source = nullptr;

		uint32_t get_vertex(uint32_t p_index) const;
	};

	static uint64_t hash_settings(const VisbufClusterDag::Config &p_config);

	static bool write_set(const VisbufClusterDag::Result &p_tree, const LocalVector<SetSurface> &p_surfaces,
			const uint8_t p_set_hash[16], uint64_t p_settings_hash, LocalVector<uint8_t> &r_bytes);

	static bool open_block(const uint8_t *p_bytes, uint64_t p_size, View &r_view);
	static bool open_set(const uint8_t *p_bytes, uint64_t p_size, LocalVector<View> &r_blocks);

	static const char *check_set(const LocalVector<View> &p_blocks);

	static void write_pack_index(LocalVector<VisbufTreePackEntry> &r_entries, uint64_t p_index_start, uint64_t p_total_size, VisbufTreePackHead &r_head);
	static const VisbufTreePackEntry *find_set(const VisbufTreePackEntry *p_entries, uint32_t p_count, const uint8_t p_mesh_key[16]);
};

} // namespace RendererRD
