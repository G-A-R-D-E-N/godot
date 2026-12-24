/**************************************************************************/
/*  rendering_device_cluster_rays.h                                       */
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

#include "core/math/aabb.h"
#include "core/math/transform_3d.h"
#include "servers/rendering/rendering_device_commons.h"

struct ClusterRays {
	enum BuildOp {
		BUILD_OP_CLUSTERS,
		BUILD_OP_BOTTOM_LEVELS,
	};

	enum BuildMode {
		BUILD_MODE_IMPLICIT_DESTINATIONS,
		BUILD_MODE_EXPLICIT_DESTINATIONS,
		BUILD_MODE_COMPUTE_SIZES,
	};

	enum ClusterIndexFormat {
		CLUSTER_INDEX_FORMAT_8_BIT = 1,
		CLUSTER_INDEX_FORMAT_16_BIT = 2,
		CLUSTER_INDEX_FORMAT_32_BIT = 4,
	};

	enum TopLevelOp {
		TOP_LEVEL_OP_WRITE_INSTANCE,
		TOP_LEVEL_OP_SET_BOTTOM_LEVEL,
		TOP_LEVEL_OP_SET_PARTITION_OFFSET,
	};

	static constexpr uint32_t GLOBAL_PARTITION = UINT32_MAX;

	struct Limits {
		uint32_t max_vertices_per_cluster = 0;
		uint32_t max_triangles_per_cluster = 0;
		uint32_t max_geometry_index = 0;
		uint32_t cluster_alignment = 0;
		uint32_t bottom_level_alignment = 0;
		uint32_t cluster_record_size = 0;
		uint32_t bottom_level_record_size = 0;

		uint32_t max_partition_count = 0;
		uint32_t top_level_alignment = 0;
		uint32_t instance_record_size = 0;
		uint32_t instance_bottom_level_record_size = 0;
		uint32_t partition_offset_record_size = 0;
		uint32_t top_level_command_size = 0;
	};

	struct BuildSizes {
		uint64_t structure = 0;
		uint64_t scratch = 0;
	};

	struct BuildInput {
		BuildOp op = BUILD_OP_CLUSTERS;
		BuildMode mode = BUILD_MODE_IMPLICIT_DESTINATIONS;
		BitField<RenderingDeviceCommons::AccelerationStructureFlagBits> flags = {};
		uint32_t max_count = 0;

		RenderingDeviceCommons::DataFormat vertex_format = RenderingDeviceCommons::DATA_FORMAT_R32G32B32_SFLOAT;
		uint32_t max_triangles_per_cluster = 0;
		uint32_t max_vertices_per_cluster = 0;
		uint32_t max_total_triangles = 0;
		uint32_t max_total_vertices = 0;
		uint32_t max_geometry_index = 0;
		uint32_t min_position_truncate_bits = 0;

		uint32_t max_total_clusters = 0;
		uint32_t max_clusters_per_bottom_level = 0;
	};

	struct BuildAddresses {
		uint64_t records = 0;
		uint32_t records_stride = 0;
		uint64_t count = 0;
		uint64_t destination = 0;
		uint64_t structure_addresses = 0;
		uint64_t structure_sizes = 0;
		uint64_t scratch = 0;
	};

	struct ClusterRecord {
		uint32_t cluster_id = 0;
		uint32_t triangle_count = 0;
		uint32_t vertex_count = 0;
		uint32_t position_truncate_bits = 0;
		uint32_t geometry_index = 0;
		BitField<RenderingDeviceCommons::AccelerationStructureGeometryFlagBits> geometry_flags = {};
		bool cull_disabled = false;
		ClusterIndexFormat index_format = CLUSTER_INDEX_FORMAT_8_BIT;
		uint32_t vertex_stride = 0;
		uint64_t index_address = 0;
		uint64_t vertex_address = 0;
	};

	struct BottomLevelRecord {
		uint32_t cluster_count = 0;
		uint32_t cluster_addresses_stride = sizeof(uint64_t);
		uint64_t cluster_addresses = 0;
	};

	struct TopLevelInput {
		BitField<RenderingDeviceCommons::AccelerationStructureFlagBits> flags = {};
		uint32_t max_instances = 0;
		uint32_t max_instances_per_partition = 0;
		uint32_t partition_count = 0;
		uint32_t max_instances_in_global_partition = 0;
		bool partition_offsets = false;
	};

	struct TopLevelAddresses {
		uint64_t source = 0;
		uint64_t destination = 0;
		uint64_t scratch = 0;
		uint64_t commands = 0;
		uint64_t command_count = 0;
	};

	struct InstanceRecord {
		Transform3D transform;
		uint32_t instance_index = 0;
		uint32_t partition_index = GLOBAL_PARTITION;
		uint32_t id = 0;
		uint8_t mask = 0xFF;
		uint32_t hit_sbt_offset = 0;
		BitField<RenderingDeviceCommons::AccelerationStructureInstanceFlagBits> flags = {};
		bool use_bounds = false;
		AABB bounds;
		uint64_t bottom_level_address = 0;
	};

	struct InstanceBottomLevelRecord {
		bool instance_uses_bounds = false;
		uint32_t instance_index = 0;
		uint32_t hit_sbt_offset = 0;
		uint64_t bottom_level_address = 0;
	};

	struct PartitionOffsetRecord {
		uint32_t partition_index = 0;
		Vector3 offset;
	};

	struct TopLevelCommand {
		TopLevelOp op = TOP_LEVEL_OP_WRITE_INSTANCE;
		uint32_t record_count = 0;
		uint32_t record_stride = 0;
		uint64_t records = 0;
	};
};
