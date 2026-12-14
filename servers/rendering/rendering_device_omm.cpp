/**************************************************************************/
/*  rendering_device_omm.cpp                                              */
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

#include "servers/rendering/rendering_device.h"

bool RenderingDevice::_attach_blas_geometry_omm(const AccelerationStructureGeometry &p_rd_geometry, RDD::AccelerationStructureGeometry &r_rdd_geometry) {
	if (!p_rd_geometry.opacity_micromap.is_valid()) {
		return true;
	}
	ERR_FAIL_COND_V_MSG(!has_feature(SUPPORTS_OPACITY_MICROMAP), false, "The current rendering device does not support opacity micromaps.");
	OpacityMicromap *omm = opacity_micromap_owner.get_or_null(p_rd_geometry.opacity_micromap);
	ERR_FAIL_NULL_V(omm, false);
	r_rdd_geometry.opacity_micromap = omm->driver_id;
	r_rdd_geometry.opacity_micromap_usage_counts = VectorView<RDD::OpacityMicromapUsageCount>(p_rd_geometry.opacity_micromap_usage_counts.ptr(), p_rd_geometry.opacity_micromap_usage_counts.size());
	if (p_rd_geometry.opacity_micromap_index_buffer.is_valid()) {
		Buffer *omm_idx = storage_buffer_owner.get_or_null(p_rd_geometry.opacity_micromap_index_buffer);
		ERR_FAIL_NULL_V(omm_idx, false);
		r_rdd_geometry.opacity_micromap_index_buffer = omm_idx->driver_id;
		r_rdd_geometry.opacity_micromap_index_offset = p_rd_geometry.opacity_micromap_index_offset;
		r_rdd_geometry.opacity_micromap_index_stride = p_rd_geometry.opacity_micromap_index_stride;
		_check_transfer_worker_buffer(omm_idx);
	}
	return true;
}

RID RenderingDevice::opacity_micromap_create(Span<RDD::OpacityMicromapUsageCount> p_usage_counts, RID p_data_buffer, RID p_triangle_buffer) {
	ERR_FAIL_COND_V_MSG(!has_feature(SUPPORTS_OPACITY_MICROMAP), RID(), "The current rendering device does not support opacity micromaps.");
	ERR_FAIL_COND_V(p_usage_counts.is_empty(), RID());
	Buffer *data_buf = storage_buffer_owner.get_or_null(p_data_buffer);
	Buffer *tri_buf = storage_buffer_owner.get_or_null(p_triangle_buffer);
	ERR_FAIL_NULL_V(data_buf, RID());
	ERR_FAIL_NULL_V(tri_buf, RID());
	_check_transfer_worker_buffer(data_buf);
	_check_transfer_worker_buffer(tri_buf);

	OpacityMicromap omm;
	omm.driver_id = driver->opacity_micromap_create(VectorView<RDD::OpacityMicromapUsageCount>(p_usage_counts.ptr(), p_usage_counts.size()), data_buf->driver_id, tri_buf->driver_id);
	ERR_FAIL_COND_V_MSG(!omm.driver_id, RID(), "Failed to create opacity micromap.");
	RID id = opacity_micromap_owner.make_rid(omm);
	_add_dependency(id, p_data_buffer);
	_add_dependency(id, p_triangle_buffer);
	return id;
}

uint64_t RenderingDevice::opacity_micromap_get_size_bytes(RID p_micromap) {
	OpacityMicromap *omm = opacity_micromap_owner.get_or_null(p_micromap);
	ERR_FAIL_NULL_V(omm, 0);
	return driver->opacity_micromap_get_size_bytes(omm->driver_id);
}

RenderingDevice::RayTracingInvocationReorderMode RenderingDevice::get_ray_tracing_invocation_reorder_mode() const {
	ERR_FAIL_NULL_V(driver, RAY_TRACING_INVOCATION_REORDER_MODE_NONE);
	return driver->get_ray_tracing_invocation_reorder_mode();
}

String RenderingDevice::get_ser_shader_defines(RayTracingInvocationReorderMode p_mode) {
	if (p_mode == RAY_TRACING_INVOCATION_REORDER_MODE_EXT) {
		return "\n#define USE_SER_EXT 1\n";
	}
	if (p_mode == RAY_TRACING_INVOCATION_REORDER_MODE_NV) {
		return "\n#define USE_SER_NV 1\n";
	}
	return String();
}

BitField<RDD::BufferUsageBits> RenderingDevice::_creation_to_usage_bits(BitField<RD::BufferCreationBits> p_creation_bits) {
	BitField<RDD::BufferUsageBits> usage = 0;

	if (p_creation_bits.has_flag(BUFFER_CREATION_AS_STORAGE_BIT)) {
		usage.set_flag(RDD::BUFFER_USAGE_STORAGE_BIT);
	}

	if (p_creation_bits.has_flag(BUFFER_CREATION_DEVICE_ADDRESS_BIT)) {
#ifdef DEBUG_ENABLED
		ERR_FAIL_COND_V_MSG(!has_feature(SUPPORTS_BUFFER_DEVICE_ADDRESS), 0,
				"The GPU doesn't support buffer address flag.");
#endif
		usage.set_flag(RDD::BUFFER_USAGE_DEVICE_ADDRESS_BIT);
	}

	if (p_creation_bits.has_flag(BUFFER_CREATION_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT)) {
#ifdef DEBUG_ENABLED
		ERR_FAIL_COND_V_MSG(!has_feature(SUPPORTS_RAYTRACING_PIPELINE) && !has_feature(SUPPORTS_RAY_QUERY), 0,
				"The GPU doesn't support acceleration structure build input flag.");
#endif
		usage.set_flag(RDD::BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT);
	}

	if (p_creation_bits.has_flag(BUFFER_CREATION_MICROMAP_BUILD_INPUT_READ_ONLY_BIT)) {
#ifdef DEBUG_ENABLED
		ERR_FAIL_COND_V_MSG(!has_feature(SUPPORTS_OPACITY_MICROMAP), 0,
				"The GPU doesn't support opacity micromap build input flag.");
#endif
		usage.set_flag(RDD::BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT);
	}

	return usage;
}

RID RenderingDevice::tlas_create(uint32_t p_max_instance_count, BitField<AccelerationStructureFlagBits> p_flags) {
	ERR_FAIL_COND_V_MSG(!has_feature(SUPPORTS_RAYTRACING_PIPELINE) && !has_feature(SUPPORTS_RAY_QUERY), RID(), "The current rendering device has neither raytracing pipeline nor ray query support.");
	ERR_FAIL_COND_V_MSG(p_flags.has_flag(ACCELERATION_STRUCTURE_RAY_QUERY_ONLY_BIT) && !has_feature(SUPPORTS_RAY_QUERY), RID(), "ACCELERATION_STRUCTURE_RAY_QUERY_ONLY_BIT needs ray query support.");

	AccelerationStructure acceleration_structure;
	acceleration_structure.type = RDD::ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
	acceleration_structure.ray_query_only = p_flags.has_flag(ACCELERATION_STRUCTURE_RAY_QUERY_ONLY_BIT);
	BitField<AccelerationStructureFlagBits> driver_flags = p_flags;
	driver_flags.clear_flag(ACCELERATION_STRUCTURE_RAY_QUERY_ONLY_BIT);
	acceleration_structure.driver_id = driver->tlas_create(p_max_instance_count, driver_flags);
	ERR_FAIL_COND_V_MSG(!acceleration_structure.driver_id, RID(), "Failed to create TLAS.");

	acceleration_structure.draw_tracker = RDG::resource_tracker_create();
	acceleration_structure.draw_tracker->acceleration_structure_driver_id = acceleration_structure.driver_id;
	acceleration_structure.draw_tracker->usage = RDG::RESOURCE_USAGE_ACCELERATION_STRUCTURE_READ_WRITE;

	acceleration_structure.max_instance_count = p_max_instance_count;

	RID id = acceleration_structure_owner.make_rid(acceleration_structure);
#ifdef DEV_ENABLED
	set_resource_name(id, "RID:" + itos(id.get_id()));
#endif
	return id;
}

void RenderingDevice::flush_and_wait_idle() {
	if (driver != nullptr && !frames.is_empty()) {
		_flush_and_stall_for_all_frames(true);
	}
}
