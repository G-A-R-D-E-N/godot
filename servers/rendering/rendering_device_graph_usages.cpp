/**************************************************************************/
/*  rendering_device_graph_usages.cpp                                     */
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

#include "servers/rendering/rendering_device_graph.h"

#if defined(_MSC_VER) && (defined(_M_IX86) || (defined(_M_X64) && !defined(_M_ARM64EC)))
#include <xmmintrin.h>
#define RDG_PREFETCH(ptr) _mm_prefetch(reinterpret_cast<const char *>(ptr), _MM_HINT_T0)
#elif defined(__GNUC__) || defined(__clang__)
#define RDG_PREFETCH(ptr) __builtin_prefetch((ptr), 0, 3)
#else
#define RDG_PREFETCH(ptr) ((void)0)
#endif

static RenderingDeviceGraph::ResourceUsage _merge_buffer_usage(RenderingDeviceGraph::ResourceUsage p_a, RenderingDeviceGraph::ResourceUsage p_b) {
	bool rw_pair = (p_a == RenderingDeviceGraph::RESOURCE_USAGE_STORAGE_BUFFER_READ && p_b == RenderingDeviceGraph::RESOURCE_USAGE_STORAGE_BUFFER_READ_WRITE) || (p_a == RenderingDeviceGraph::RESOURCE_USAGE_STORAGE_BUFFER_READ_WRITE && p_b == RenderingDeviceGraph::RESOURCE_USAGE_STORAGE_BUFFER_READ);
	return rw_pair ? RenderingDeviceGraph::RESOURCE_USAGE_STORAGE_BUFFER_READ_WRITE : RenderingDeviceGraph::RESOURCE_USAGE_GENERAL;
}

static void _add_list_usage(RenderingDeviceGraph::ResourceTracker *p_tracker, RenderingDeviceGraph::ResourceUsage p_usage, int32_t &r_tracker_list_index, RenderingDeviceGraph::ResourceUsage &r_tracker_list_usage, int32_t p_list_index, LocalVector<RenderingDeviceGraph::ResourceTracker *> &r_trackers, LocalVector<RenderingDeviceGraph::ResourceUsage> &r_usages) {
	if (r_tracker_list_index != p_list_index) {
		r_trackers.push_back(p_tracker);
		r_usages.push_back(p_usage);
		r_tracker_list_index = p_list_index;
		r_tracker_list_usage = p_usage;
		return;
	}
	if (r_tracker_list_usage == p_usage) {
		return;
	}
	if (p_tracker->buffer_driver_id.id == 0) {
#ifdef DEV_ENABLED
		ERR_FAIL_MSG(vformat("Tracker can't have more than one type of usage in the same command list. List usage is %d and the requested usage is %d.", r_tracker_list_usage, p_usage));
#endif
		return;
	}
	RenderingDeviceGraph::ResourceUsage merged = _merge_buffer_usage(r_tracker_list_usage, p_usage);
	if (r_tracker_list_usage == merged) {
		return;
	}
	r_tracker_list_usage = merged;
	int64_t idx = r_trackers.find(p_tracker);
	if (idx >= 0) {
		r_usages[idx] = merged;
	}
}

void RenderingDeviceGraph::add_raytracing_list_usage(ResourceTracker *p_tracker, ResourceUsage p_usage) {
	DEV_ASSERT(p_tracker != nullptr);
	p_tracker->reset_if_outdated(tracking_frame);
	_add_list_usage(p_tracker, p_usage, p_tracker->raytracing_list_index, p_tracker->raytracing_list_usage, raytracing_instruction_list.index, raytracing_instruction_list.command_trackers, raytracing_instruction_list.command_tracker_usages);
}

void RenderingDeviceGraph::add_raytracing_list_usages(VectorView<ResourceTracker *> p_trackers, VectorView<ResourceUsage> p_usages) {
	DEV_ASSERT(p_trackers.size() == p_usages.size());

	const uint32_t count = p_trackers.size();
	ResourceTracker *const *trackers = p_trackers.ptr();
	const ResourceUsage *usages = p_usages.ptr();
	for (uint32_t i = 0; i < count; i++) {
		if (i + 4 < count) {
			RDG_PREFETCH(trackers[i + 4]);
		}
		add_raytracing_list_usage(trackers[i], usages[i]);
	}
}

void RenderingDeviceGraph::add_compute_list_usage(ResourceTracker *p_tracker, ResourceUsage p_usage) {
	DEV_ASSERT(p_tracker != nullptr);
	p_tracker->reset_if_outdated(tracking_frame);
	_add_list_usage(p_tracker, p_usage, p_tracker->compute_list_index, p_tracker->compute_list_usage, compute_instruction_list.index, compute_instruction_list.command_trackers, compute_instruction_list.command_tracker_usages);
}

void RenderingDeviceGraph::add_compute_list_usages(VectorView<ResourceTracker *> p_trackers, VectorView<ResourceUsage> p_usages) {
	DEV_ASSERT(p_trackers.size() == p_usages.size());

	const uint32_t count = p_trackers.size();
	ResourceTracker *const *trackers = p_trackers.ptr();
	const ResourceUsage *usages = p_usages.ptr();
	for (uint32_t i = 0; i < count; i++) {
		if (i + 4 < count) {
			RDG_PREFETCH(trackers[i + 4]);
		}
		add_compute_list_usage(trackers[i], usages[i]);
	}
}

void RenderingDeviceGraph::add_draw_list_usage(ResourceTracker *p_tracker, ResourceUsage p_usage) {
	DEV_ASSERT(p_tracker != nullptr);
	p_tracker->reset_if_outdated(tracking_frame);
	_add_list_usage(p_tracker, p_usage, p_tracker->draw_list_index, p_tracker->draw_list_usage, draw_instruction_list.index, draw_instruction_list.command_trackers, draw_instruction_list.command_tracker_usages);
}

void RenderingDeviceGraph::add_draw_list_usages(VectorView<ResourceTracker *> p_trackers, VectorView<ResourceUsage> p_usages) {
	DEV_ASSERT(p_trackers.size() == p_usages.size());

	const uint32_t count = p_trackers.size();
	ResourceTracker *const *trackers = p_trackers.ptr();
	const ResourceUsage *usages = p_usages.ptr();
	for (uint32_t i = 0; i < count; i++) {
		if (i + 4 < count) {
			RDG_PREFETCH(trackers[i + 4]);
		}
		add_draw_list_usage(trackers[i], usages[i]);
	}
}
