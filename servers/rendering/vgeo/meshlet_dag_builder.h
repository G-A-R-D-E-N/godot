/**************************************************************************/
/*  meshlet_dag_builder.h                                                 */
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
#include "core/variant/variant.h"

#include <cstddef>
#include <cstdint>

namespace VGeo {

static constexpr uint32_t MESHLET_DAG_MAGIC = 0x4741444Du;
static constexpr uint32_t MESHLET_DAG_VERSION = 1u;
static constexpr uint32_t MESHLET_INVALID_GROUP = 0xFFFFFFFFu;
static constexpr uint32_t MESHLET_DEFAULT_MAX_VERTICES = 64u;
static constexpr uint32_t MESHLET_DEFAULT_MAX_TRIANGLES = 128u;
static constexpr uint32_t MESHLET_DEFAULT_GROUP_SIZE = 4u;

struct MeshletDagConfig {
	uint32_t max_vertices = MESHLET_DEFAULT_MAX_VERTICES;
	uint32_t max_triangles = MESHLET_DEFAULT_MAX_TRIANGLES;
	uint32_t target_group_size = MESHLET_DEFAULT_GROUP_SIZE;
	float cone_weight = 0.25f;
	float simplify_ratio = 0.5f;
};

struct MeshletNode {
	uint32_t vertex_offset = 0;
	uint32_t triangle_offset = 0;
	uint32_t vertex_count = 0;
	uint32_t triangle_count = 0;

	uint32_t lod_level = 0;
	uint32_t group_id = MESHLET_INVALID_GROUP;
	uint32_t parent_group_id = MESHLET_INVALID_GROUP;
	uint32_t flags = 0;

	float center[3] = { 0.0f, 0.0f, 0.0f };
	float radius = 0.0f;

	float cone_apex[3] = { 0.0f, 0.0f, 0.0f };
	float cone_cutoff = 1.0f;

	float cone_axis[3] = { 0.0f, 0.0f, 0.0f };
	int8_t cone_axis_s8[3] = { 0, 0, 0 };
	int8_t cone_cutoff_s8 = 127;

	float self_group_center[3] = { 0.0f, 0.0f, 0.0f };
	float self_group_radius = 0.0f;

	float parent_group_center[3] = { 0.0f, 0.0f, 0.0f };
	float parent_group_radius = 0.0f;

	float self_error = 0.0f;
	float parent_error = 0.0f;
	uint32_t child_offset = 0;
	uint32_t child_count = 0;
};

static_assert(sizeof(MeshletNode) == 128, "MeshletNode must stay 128 bytes for std430 and blob layout.");

struct MeshletDagHeader {
	uint32_t magic = MESHLET_DAG_MAGIC;
	uint32_t version = MESHLET_DAG_VERSION;
	uint64_t content_hash = 0;

	uint32_t vertex_count = 0;
	uint32_t index_count = 0;
	uint32_t node_count = 0;
	uint32_t group_count = 0;

	uint32_t meshlet_vertex_count = 0;
	uint32_t meshlet_triangle_bytes = 0;
	uint32_t max_lod = 0;
	uint32_t root_node_index = 0;

	uint32_t max_vertices = MESHLET_DEFAULT_MAX_VERTICES;
	uint32_t max_triangles = MESHLET_DEFAULT_MAX_TRIANGLES;
	uint32_t payload_hash_lo = 0;
	uint32_t payload_hash_hi = 0;
};

static_assert(sizeof(MeshletDagHeader) == 64, "MeshletDagHeader must stay 64 bytes.");

struct MeshletDagData {
	uint64_t content_hash = 0;
	uint32_t vertex_count = 0;
	uint32_t index_count = 0;
	uint32_t group_count = 0;
	uint32_t max_lod = 0;
	uint32_t root_node_index = 0;
	uint32_t max_vertices = MESHLET_DEFAULT_MAX_VERTICES;
	uint32_t max_triangles = MESHLET_DEFAULT_MAX_TRIANGLES;

	LocalVector<MeshletNode> nodes;
	LocalVector<uint32_t> meshlet_vertices;
	LocalVector<uint8_t> meshlet_triangles;

	bool is_valid() const { return !nodes.is_empty() && root_node_index < nodes.size(); }
	void clear();

	void evaluate_cut_uniform(float p_error_threshold, LocalVector<uint32_t> &r_node_indices) const;
	void evaluate_cut_projected(const float p_camera_pos[3], float p_proj_scale, float p_pixel_threshold, LocalVector<uint32_t> &r_node_indices) const;

	bool serialize(PackedByteArray &r_blob) const;
	static bool deserialize(const PackedByteArray &p_blob, MeshletDagData &r_out);
};

struct MeshletBuildInput {
	const float *positions = nullptr;
	size_t vertex_count = 0;
	size_t position_stride = 3 * sizeof(float);

	const uint32_t *indices = nullptr;
	size_t index_count = 0;

	const float *attributes = nullptr;
	size_t attribute_stride = 0;
	const float *attribute_weights = nullptr;
	size_t attribute_count = 0;
};

class MeshletDagBuilder {
public:
	static bool is_enabled();
	static uint64_t hash_bytes_fnv1a(const void *p_data, size_t p_size, uint64_t p_seed = 14695981039346656037ULL);
	static uint64_t compute_content_hash(const MeshletBuildInput &p_input, const MeshletDagConfig &p_config);
	static MeshletDagConfig sanitize_config(const MeshletDagConfig &p_config);

	static bool build(const MeshletBuildInput &p_input, const MeshletDagConfig &p_config, MeshletDagData &r_out);
};

} // namespace VGeo
