/**************************************************************************/
/*  vulkan_ser_types.h                                                    */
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

#include "servers/rendering/rendering_device_commons.h"

#include <drivers/vulkan/godot_vulkan.h>

#if !(defined(MACOS_ENABLED) || defined(IOS_ENABLED))
#define VULKAN_RAYTRACING_ENABLED 1
#else
#define VULKAN_RAYTRACING_ENABLED 0
#endif

struct VulkanSerCapabilities {
	bool ext_extension_enabled = false;
	bool nv_extension_enabled = false;
	bool ext_feature_supported = false;
	bool nv_feature_supported = false;
	VkRayTracingInvocationReorderModeEXT ext_reorder_hint = VK_RAY_TRACING_INVOCATION_REORDER_MODE_NONE_EXT;
	VkRayTracingInvocationReorderModeEXT nv_reorder_hint = VK_RAY_TRACING_INVOCATION_REORDER_MODE_NONE_EXT;

	static RenderingDeviceCommons::RayTracingInvocationReorderMode resolve_mode(const VulkanSerCapabilities &p_caps) {
		if (p_caps.ext_extension_enabled && p_caps.ext_feature_supported && p_caps.ext_reorder_hint == VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_EXT) {
			return RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_EXT;
		}
		if (p_caps.nv_extension_enabled && p_caps.nv_feature_supported && p_caps.nv_reorder_hint == VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_EXT) {
			return RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_NV;
		}
		return RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_NONE;
	}
};

struct VulkanSerDeviceChain {
	VkPhysicalDeviceRayTracingInvocationReorderFeaturesEXT ext_features = {};
	VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV nv_features = {};

	void attach_device_create_pnext(const VulkanSerCapabilities &p_caps, void *&r_pnext) {
		const RenderingDeviceCommons::RayTracingInvocationReorderMode mode = VulkanSerCapabilities::resolve_mode(p_caps);
		if (mode == RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_EXT) {
			ext_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT;
			ext_features.pNext = r_pnext;
			ext_features.rayTracingInvocationReorder = VK_TRUE;
			r_pnext = &ext_features;
			return;
		}
		if (mode == RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_NV) {
			nv_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_NV;
			nv_features.pNext = r_pnext;
			nv_features.rayTracingInvocationReorder = VK_TRUE;
			r_pnext = &nv_features;
		}
	}
};
