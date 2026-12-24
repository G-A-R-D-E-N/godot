/**************************************************************************/
/*  rendering_device_cluster_rays.cpp                                     */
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

#include "core/os/thread.h"

struct ClusterRaysBuildCommand {
	ClusterRays::BuildInput input;
	ClusterRays::BuildAddresses addresses;

	static void execute(RenderingDeviceDriver *p_driver, RDD::CommandBufferID p_command_buffer, void *p_userdata) {
		ClusterRaysBuildCommand *command = static_cast<ClusterRaysBuildCommand *>(p_userdata);
		p_driver->command_cluster_rays_build(p_command_buffer, command->input, command->addresses);
		memdelete(command);
	}
};

struct ClusterRaysTopLevelCommand {
	ClusterRays::TopLevelInput input;
	ClusterRays::TopLevelAddresses addresses;

	static void execute(RenderingDeviceDriver *p_driver, RDD::CommandBufferID p_command_buffer, void *p_userdata) {
		ClusterRaysTopLevelCommand *command = static_cast<ClusterRaysTopLevelCommand *>(p_userdata);
		p_driver->command_cluster_rays_build_top_level(p_command_buffer, command->input, command->addresses);
		memdelete(command);
	}
};

void RenderingDevice::ClusterRaysUses::add(RDG::ResourceTracker *p_tracker, bool p_write) {
	if (p_tracker == nullptr) {
		return;
	}
	const RDG::ResourceUsage usage = p_write ? RDG::RESOURCE_USAGE_ACCELERATION_STRUCTURE_READ_WRITE : RDG::RESOURCE_USAGE_STORAGE_BUFFER_READ;
	for (uint32_t i = 0; i < trackers.size(); i++) {
		if (trackers[i] == p_tracker) {
			if (p_write) {
				usages[i] = usage;
			}
			return;
		}
	}
	trackers.push_back(p_tracker);
	usages.push_back(usage);
}

uint64_t RenderingDevice::_cluster_rays_use_range(const ClusterRaysBufferRange &p_range, uint64_t p_size, uint32_t p_alignment, bool p_structure, bool p_write, ClusterRaysUses &r_uses) {
	Buffer *buffer = _get_buffer_from_owner(p_range.buffer);
	ERR_FAIL_NULL_V_MSG(buffer, 0, "A buffer of the cluster rays build is not valid.");
	ERR_FAIL_COND_V_MSG(!buffer->usage.has_flag(RDD::BUFFER_USAGE_DEVICE_ADDRESS_BIT), 0, "A buffer of the cluster rays build was created without a device address.");
	ERR_FAIL_COND_V_MSG(p_structure && !buffer->usage.has_flag(RDD::BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT), 0, "Acceleration structures of a cluster rays build need a buffer made by cluster_rays_buffer_create.");
	ERR_FAIL_COND_V_MSG(uint64_t(p_range.offset) + p_size > buffer->size, 0, vformat("A buffer of the cluster rays build is too small: %d bytes are needed at offset %d, the buffer has %d.", p_size, p_range.offset, buffer->size));
	const uint64_t address = driver->buffer_get_device_address(buffer->driver_id) + p_range.offset;
	ERR_FAIL_COND_V_MSG(p_alignment > 1 && address % p_alignment != 0, 0, vformat("Offset %d in a buffer of the cluster rays build is not aligned to %d bytes.", p_range.offset, p_alignment));

	_check_transfer_worker_buffer(buffer);
	if (_buffer_make_mutable(buffer, p_range.buffer)) {
		draw_graph.add_synchronization();
	}
	r_uses.add(buffer->draw_tracker, p_write);
	return address;
}

bool RenderingDevice::_cluster_rays_use_sources(Span<RID> p_sources, ClusterRaysUses &r_uses) {
	for (const RID &source : p_sources) {
		const AccelerationStructure *acceleration_structure = acceleration_structure_owner.get_or_null(source);
		if (acceleration_structure != nullptr) {
			r_uses.add(acceleration_structure->draw_tracker, false);
			continue;
		}
		if (_cluster_rays_use_range({ source, 0 }, 0, 1, false, false, r_uses) == 0) {
			return false;
		}
	}
	return true;
}

void RenderingDevice::_cluster_rays_use_top_levels(RID p_buffer, ClusterRaysUses &r_uses) {
	for (const RID &top_level : cluster_rays_top_levels) {
		const AccelerationStructure *tlas = acceleration_structure_owner.get_or_null(top_level);
		ERR_CONTINUE(tlas == nullptr);
		for (const RID &bottom_level_buffer : tlas->bottom_level_buffers) {
			const HashSet<RID> *cluster_buffers = cluster_rays_cluster_buffers.getptr(bottom_level_buffer);
			if (bottom_level_buffer == p_buffer || (cluster_buffers != nullptr && cluster_buffers->has(p_buffer))) {
				r_uses.add(tlas->draw_tracker, true);
				break;
			}
		}
	}
}

void RenderingDevice::_cluster_rays_forget_buffer(RID p_buffer) {
	for (const RID &top_level : cluster_rays_top_levels) {
		AccelerationStructure *tlas = acceleration_structure_owner.get_or_null(top_level);
		ERR_CONTINUE(tlas == nullptr);
		if (tlas->bottom_level_buffers.erase(p_buffer)) {
			tlas->invalidated = true;
		}
	}
	cluster_rays_cluster_buffers.erase(p_buffer);
	for (KeyValue<RID, HashSet<RID>> &E : cluster_rays_cluster_buffers) {
		E.value.erase(p_buffer);
	}
}

Error RenderingDevice::_cluster_rays_check_build(Features p_feature) {
	ERR_FAIL_COND_V_MSG(render_thread_id != Thread::get_caller_id(), ERR_UNAVAILABLE, "Cluster rays builds can only be recorded from the render thread.");
	ERR_FAIL_COND_V_MSG(!has_feature(p_feature), ERR_UNAVAILABLE, "Cluster rays builds are not supported by this device or are turned off.");
	ERR_FAIL_COND_V_MSG(draw_list.active || compute_list.active || raytracing_list.active, ERR_INVALID_PARAMETER, "Cluster rays builds are forbidden during creation of a draw, compute or raytracing list.");
	return OK;
}

ClusterRays::Limits RenderingDevice::cluster_rays_get_limits() const {
	return driver->cluster_rays_get_limits();
}

ClusterRays::BuildSizes RenderingDevice::cluster_rays_get_build_sizes(const ClusterRays::BuildInput &p_input) const {
	ERR_FAIL_COND_V_MSG(!has_feature(SUPPORTS_CLUSTER_ACCELERATION_STRUCTURE), ClusterRays::BuildSizes(), "Cluster acceleration structures are not supported by this device or are turned off.");
	return driver->cluster_rays_get_build_sizes(p_input);
}

ClusterRays::BuildSizes RenderingDevice::cluster_rays_get_top_level_sizes(const ClusterRays::TopLevelInput &p_input) const {
	ERR_FAIL_COND_V_MSG(!has_feature(SUPPORTS_PARTITIONED_ACCELERATION_STRUCTURE), ClusterRays::BuildSizes(), "Partitioned acceleration structures are not supported by this device or are turned off.");
	return driver->cluster_rays_get_top_level_sizes(p_input);
}

RID RenderingDevice::cluster_rays_buffer_create(uint32_t p_size_bytes, Span<uint8_t> p_data) {
	ERR_FAIL_COND_V_MSG(!has_feature(SUPPORTS_CLUSTER_ACCELERATION_STRUCTURE) && !has_feature(SUPPORTS_PARTITIONED_ACCELERATION_STRUCTURE), RID(), "Cluster rays are not supported by this device or are turned off.");
	ERR_FAIL_COND_V(p_data.size() && (uint32_t)p_data.size() != p_size_bytes, RID());

	Buffer buffer;
	buffer.size = p_size_bytes;
	buffer.usage = RDD::BUFFER_USAGE_TRANSFER_FROM_BIT | RDD::BUFFER_USAGE_TRANSFER_TO_BIT | RDD::BUFFER_USAGE_STORAGE_BIT | RDD::BUFFER_USAGE_INDIRECT_BIT | RDD::BUFFER_USAGE_DEVICE_ADDRESS_BIT | RDD::BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT | RDD::BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT;
	ERR_FAIL_COND_V(!_buffer_create_and_fill(&buffer, p_data, "cluster rays"), RID());

	buffer.draw_tracker = RDG::resource_tracker_create();
	buffer.draw_tracker->buffer_driver_id = buffer.driver_id;
	buffer_memory.add(buffer.size);

	RID id = storage_buffer_owner.make_rid(buffer);
#ifdef DEV_ENABLED
	set_resource_name(id, "RID:" + itos(id.get_id()));
#endif
	return id;
}

Error RenderingDevice::cluster_rays_build(const ClusterRays::BuildInput &p_input, const ClusterRaysBuildBuffers &p_buffers) {
	const Error check = _cluster_rays_check_build(SUPPORTS_CLUSTER_ACCELERATION_STRUCTURE);
	if (check != OK) {
		return check;
	}

	const ClusterRays::BuildSizes sizes = driver->cluster_rays_get_build_sizes(p_input);
	ERR_FAIL_COND_V_MSG(sizes.scratch == 0, ERR_INVALID_PARAMETER, "The input of the cluster rays build is not valid.");

	const ClusterRays::Limits limits = driver->cluster_rays_get_limits();
	const uint32_t record_size = p_input.op == ClusterRays::BUILD_OP_BOTTOM_LEVELS ? limits.bottom_level_record_size : limits.cluster_record_size;
	const uint32_t record_stride = p_buffers.records_stride != 0 ? p_buffers.records_stride : record_size;
	ERR_FAIL_COND_V_MSG(record_stride < record_size || record_stride % sizeof(uint64_t) != 0, ERR_INVALID_PARAMETER, vformat("The stride of the cluster rays build records must be a multiple of 8 and at least %d.", record_size));

	ClusterRaysUses uses;
	ClusterRays::BuildAddresses addresses;
	addresses.records_stride = record_stride;
	addresses.records = _cluster_rays_use_range(p_buffers.records, uint64_t(p_input.max_count) * record_stride, sizeof(uint64_t), false, false, uses);
	addresses.count = _cluster_rays_use_range(p_buffers.count, sizeof(uint32_t), sizeof(uint32_t), false, false, uses);
	addresses.scratch = _cluster_rays_use_range(p_buffers.scratch, sizes.scratch, 1, false, true, uses);
	if (addresses.records == 0 || addresses.count == 0 || addresses.scratch == 0) {
		return ERR_INVALID_PARAMETER;
	}

	if (p_input.mode != ClusterRays::BUILD_MODE_COMPUTE_SIZES) {
		const bool implicit_destinations = p_input.mode == ClusterRays::BUILD_MODE_IMPLICIT_DESTINATIONS;
		const uint32_t alignment = p_input.op == ClusterRays::BUILD_OP_BOTTOM_LEVELS ? limits.bottom_level_alignment : limits.cluster_alignment;
		addresses.destination = _cluster_rays_use_range(p_buffers.destination, implicit_destinations ? sizes.structure : 0, implicit_destinations ? alignment : 1, true, true, uses);
		addresses.structure_addresses = _cluster_rays_use_range(p_buffers.structure_addresses, uint64_t(p_input.max_count) * sizeof(uint64_t), sizeof(uint64_t), false, implicit_destinations, uses);
		if (addresses.destination == 0 || addresses.structure_addresses == 0) {
			return ERR_INVALID_PARAMETER;
		}
	}
	if (p_buffers.structure_sizes.buffer.is_valid()) {
		addresses.structure_sizes = _cluster_rays_use_range(p_buffers.structure_sizes, uint64_t(p_input.max_count) * sizeof(uint32_t), sizeof(uint32_t), false, true, uses);
		if (addresses.structure_sizes == 0) {
			return ERR_INVALID_PARAMETER;
		}
	}
	ERR_FAIL_COND_V_MSG(p_input.mode == ClusterRays::BUILD_MODE_COMPUTE_SIZES && addresses.structure_sizes == 0, ERR_INVALID_PARAMETER, "A cluster rays build that only computes sizes needs a buffer for the sizes.");
	if (!_cluster_rays_use_sources(p_buffers.sources, uses)) {
		return ERR_INVALID_PARAMETER;
	}
	if (p_input.mode != ClusterRays::BUILD_MODE_COMPUTE_SIZES) {
		_cluster_rays_use_top_levels(p_buffers.destination.buffer, uses);
		if (p_input.op == ClusterRays::BUILD_OP_BOTTOM_LEVELS) {
			HashSet<RID> &cluster_buffers = cluster_rays_cluster_buffers[p_buffers.destination.buffer];
			for (const RID &source : p_buffers.sources) {
				if (storage_buffer_owner.owns(source)) {
					cluster_buffers.insert(source);
				}
			}
		}
	}

	ClusterRaysBuildCommand *command = memnew(ClusterRaysBuildCommand);
	command->input = p_input;
	command->addresses = addresses;
	draw_graph.add_driver_callback(&ClusterRaysBuildCommand::execute, command, uses.trackers, uses.usages, RDD::PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT, true);
	return OK;
}

Error RenderingDevice::cluster_rays_build_top_level(const ClusterRays::TopLevelInput &p_input, const ClusterRaysTopLevelBuffers &p_buffers) {
	const Error check = _cluster_rays_check_build(SUPPORTS_PARTITIONED_ACCELERATION_STRUCTURE);
	if (check != OK) {
		return check;
	}

	const ClusterRays::BuildSizes sizes = driver->cluster_rays_get_top_level_sizes(p_input);
	ERR_FAIL_COND_V_MSG(sizes.scratch == 0, ERR_INVALID_PARAMETER, "The input of the partitioned top level build is not valid.");
	ERR_FAIL_COND_V_MSG(p_buffers.max_commands == 0, ERR_INVALID_PARAMETER, "A partitioned top level build needs at least one command.");
	const ClusterRays::Limits limits = driver->cluster_rays_get_limits();

	ClusterRaysUses uses;
	ClusterRays::TopLevelAddresses addresses;
	addresses.destination = _cluster_rays_use_range(p_buffers.destination, sizes.structure, limits.top_level_alignment, true, true, uses);
	addresses.scratch = _cluster_rays_use_range(p_buffers.scratch, sizes.scratch, 1, false, true, uses);
	addresses.commands = _cluster_rays_use_range(p_buffers.commands, uint64_t(p_buffers.max_commands) * limits.top_level_command_size, sizeof(uint64_t), false, false, uses);
	addresses.command_count = _cluster_rays_use_range(p_buffers.command_count, sizeof(uint32_t), sizeof(uint32_t), false, false, uses);
	if (addresses.destination == 0 || addresses.scratch == 0 || addresses.commands == 0 || addresses.command_count == 0) {
		return ERR_INVALID_PARAMETER;
	}
	if (p_buffers.source.buffer.is_valid()) {
		addresses.source = _cluster_rays_use_range(p_buffers.source, sizes.structure, limits.top_level_alignment, true, false, uses);
		if (addresses.source == 0) {
			return ERR_INVALID_PARAMETER;
		}
	}
	if (!_cluster_rays_use_sources(p_buffers.sources, uses)) {
		return ERR_INVALID_PARAMETER;
	}
	if (!p_buffers.command_count_from_buffer) {
		const Error count_error = buffer_update(p_buffers.command_count.buffer, p_buffers.command_count.offset, sizeof(uint32_t), &p_buffers.max_commands);
		ERR_FAIL_COND_V(count_error != OK, count_error);
	}

	ClusterRaysTopLevelCommand *command = memnew(ClusterRaysTopLevelCommand);
	command->input = p_input;
	command->addresses = addresses;
	draw_graph.add_driver_callback(&ClusterRaysTopLevelCommand::execute, command, uses.trackers, uses.usages, RDD::PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT, true);
	return OK;
}

uint64_t RenderingDevice::acceleration_structure_get_device_address(RID p_acceleration_structure) {
	const AccelerationStructure *acceleration_structure = acceleration_structure_owner.get_or_null(p_acceleration_structure);
	ERR_FAIL_NULL_V_MSG(acceleration_structure, 0, "Acceleration structure argument is not valid.");
	return driver->acceleration_structure_get_device_address(acceleration_structure->driver_id);
}
