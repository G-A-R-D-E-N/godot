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

inline RenderingDeviceCommons::RayTracingInvocationReorderMode vulkan_ser_probe_capabilities(
		VkPhysicalDevice p_physical_device,
		PFN_vkGetPhysicalDeviceFeatures2 p_get_features2,
		PFN_vkGetPhysicalDeviceProperties2 p_get_properties2,
		bool p_ext_extension_enabled,
		bool p_nv_extension_enabled,
		VulkanSerCapabilities &r_caps) {
	r_caps = {};
#if VULKAN_RAYTRACING_ENABLED
	r_caps.ext_extension_enabled = p_ext_extension_enabled;
	r_caps.nv_extension_enabled = p_nv_extension_enabled;
	if (!r_caps.ext_extension_enabled && !r_caps.nv_extension_enabled) {
		return RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_NONE;
	}

	if (p_get_features2 != nullptr) {
		void *next_feat = nullptr;
		VkPhysicalDeviceRayTracingInvocationReorderFeaturesEXT ext_feat = {};
		VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV nv_feat = {};
		if (r_caps.ext_extension_enabled) {
			ext_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT;
			ext_feat.pNext = next_feat;
			next_feat = &ext_feat;
		}
		if (r_caps.nv_extension_enabled) {
			nv_feat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_NV;
			nv_feat.pNext = next_feat;
			next_feat = &nv_feat;
		}
		VkPhysicalDeviceFeatures2 feat2 = {};
		feat2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
		feat2.pNext = next_feat;
		p_get_features2(p_physical_device, &feat2);
		r_caps.ext_feature_supported = r_caps.ext_extension_enabled && (ext_feat.rayTracingInvocationReorder == VK_TRUE);
		r_caps.nv_feature_supported = r_caps.nv_extension_enabled && (nv_feat.rayTracingInvocationReorder == VK_TRUE);
	}

	if (p_get_properties2 != nullptr) {
		void *next_prop = nullptr;
		VkPhysicalDeviceRayTracingInvocationReorderPropertiesEXT ext_prop = {};
		VkPhysicalDeviceRayTracingInvocationReorderPropertiesNV nv_prop = {};
		if (r_caps.ext_extension_enabled) {
			ext_prop.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_PROPERTIES_EXT;
			ext_prop.pNext = next_prop;
			next_prop = &ext_prop;
		}
		if (r_caps.nv_extension_enabled) {
			nv_prop.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_PROPERTIES_NV;
			nv_prop.pNext = next_prop;
			next_prop = &nv_prop;
		}
		VkPhysicalDeviceProperties2 prop2 = {};
		prop2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		prop2.pNext = next_prop;
		p_get_properties2(p_physical_device, &prop2);
		r_caps.ext_reorder_hint = ext_prop.rayTracingInvocationReorderReorderingHint;
		r_caps.nv_reorder_hint = nv_prop.rayTracingInvocationReorderReorderingHint;
	}

	return VulkanSerCapabilities::resolve_mode(r_caps);
#else
	(void)p_physical_device;
	(void)p_get_features2;
	(void)p_get_properties2;
	(void)p_ext_extension_enabled;
	(void)p_nv_extension_enabled;
	return RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_NONE;
#endif
}
