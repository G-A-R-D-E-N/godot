/**************************************************************************/
/*  visbuf_cluster_dag.h                                                  */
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
#include "servers/rendering/renderer_rd/vgeo/visbuf_geometry_pool.h"

#include <atomic>
#include <cfloat>
#include <cstdint>

namespace RendererRD {

struct VisbufClusterDagConfig {
	uint32_t max_verts = 64u;
	uint32_t max_tris = 124u;
	uint32_t target_group_size = 4u;
	uint32_t max_levels = 24u;
	uint32_t min_group_triangles = 8u;
	float simplify_ratio = 0.5f;
	bool lock_open_edges = true;
	float lost_share_weight = 0.0f;
	bool fills_groups = false;
	float lost_area_weight = 0.0f;
	const uint32_t *vertex_surface = nullptr;
	const VisbufResidentVertexGpu *layer_vertices = nullptr;
	const std::atomic<bool> *stop = nullptr;
};

class VisbufClusterDag {
public:
	static constexpr float ROOT_PARENT_ERROR = 1e30f;
	static constexpr uint32_t REDUCER_VERSION = 2u;
	static constexpr uint32_t MAX_SLICE_TRIANGLES = 65536u;
	static constexpr uint32_t SLICE_PART_TRIANGLES = 16384u;
	static constexpr float MAX_POSITION = 1e6f;
	static constexpr uint32_t MAX_GROUP_CLUSTERS = 32u;

	using Config = VisbufClusterDagConfig;

	struct Cluster {
		LocalVector<uint32_t> vertices;
		LocalVector<uint8_t> triangles;
		float bound_sphere[4] = {};
		float lod_bounds[4] = {};
		float parent_lod_bounds[4] = {};
		float lod_error = 0.0f;
		float parent_error = ROOT_PARENT_ERROR;
		uint32_t lod_level = 0u;
		uint32_t group_id = 0u;
		uint32_t parent_group_id = UINT32_MAX;
		uint32_t surface = 0u;
		float source_area = 0.0f;
	};

	struct Result {
		LocalVector<Cluster> clusters;
		uint32_t level_count = 0u;
		uint32_t lod0_count = 0u;
		uint32_t root_count = 0u;
		uint32_t dropped_triangles = 0u;
		const char *fault = nullptr;
	};

	static bool build(const VisbufResidentVertexGpu *p_vertices, uint32_t p_vertex_count,
			const uint32_t *p_indices, uint32_t p_index_count,
			Result &r_result, const Config &p_config = Config());

	static float project_lod_error(const float p_world_center[3], float p_world_radius,
			float p_world_error, const float p_cam_pos[3], float p_proj_scale_y);

	static bool is_cluster_active(const Cluster &p_cluster, const float p_cam_pos[3],
			float p_proj_scale_y, float p_lod_error_px);
};

} // namespace RendererRD
