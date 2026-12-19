/**************************************************************************/
/*  vulkan_atomic64_ext.h                                                 */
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

#include "core/string/ustring.h"
#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"

#include <vulkan/vulkan_core.h>

namespace VulkanAtomic64Ext {

struct Capabilities {
	bool buffer_int64_atomics = false;
	bool shared_int64_atomics = false;
	bool image_int64_atomics = false;

	bool supports_image_atomic_64(const VkPhysicalDeviceFeatures &p_features) const {
		return p_features.shaderInt64 && image_int64_atomics;
	}
};

struct QueryState {
	VkPhysicalDeviceShaderAtomicInt64FeaturesKHR buffer_features = {};
	VkPhysicalDeviceShaderImageAtomicInt64FeaturesEXT image_features = {};

	void chain(const HashSet<CharString> &p_enabled, bool p_use_1_2, void *&r_next) {
		if (!p_use_1_2 && p_enabled.has(VK_KHR_SHADER_ATOMIC_INT64_EXTENSION_NAME)) {
			buffer_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES_KHR;
			buffer_features.pNext = r_next;
			r_next = &buffer_features;
		}
		if (p_enabled.has(VK_EXT_SHADER_IMAGE_ATOMIC_INT64_EXTENSION_NAME)) {
			image_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_IMAGE_ATOMIC_INT64_FEATURES_EXT;
			image_features.pNext = r_next;
			r_next = &image_features;
		}
	}

	void read_into(const HashSet<CharString> &p_enabled, bool p_use_1_2, const VkPhysicalDeviceVulkan12Features &p_vk12, Capabilities &r_caps) const {
		if (p_enabled.has(VK_KHR_SHADER_ATOMIC_INT64_EXTENSION_NAME)) {
			r_caps.buffer_int64_atomics = p_use_1_2 ? p_vk12.shaderBufferInt64Atomics : buffer_features.shaderBufferInt64Atomics;
			r_caps.shared_int64_atomics = p_use_1_2 ? p_vk12.shaderSharedInt64Atomics : buffer_features.shaderSharedInt64Atomics;
		}
		if (p_enabled.has(VK_EXT_SHADER_IMAGE_ATOMIC_INT64_EXTENSION_NAME)) {
			r_caps.image_int64_atomics = image_features.shaderImageInt64Atomics;
		}
	}
};

struct EnableState {
	VkPhysicalDeviceShaderAtomicInt64FeaturesKHR buffer_features = {};
	VkPhysicalDeviceShaderImageAtomicInt64FeaturesEXT image_features = {};

	void apply(const Capabilities &p_caps, bool p_enable_1_2, VkPhysicalDeviceVulkan12Features &r_vk12, void *&r_next) {
		if (p_enable_1_2) {
			r_vk12.shaderBufferInt64Atomics = p_caps.buffer_int64_atomics;
			r_vk12.shaderSharedInt64Atomics = p_caps.shared_int64_atomics;
		} else if (p_caps.buffer_int64_atomics || p_caps.shared_int64_atomics) {
			buffer_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES_KHR;
			buffer_features.pNext = r_next;
			buffer_features.shaderBufferInt64Atomics = p_caps.buffer_int64_atomics;
			buffer_features.shaderSharedInt64Atomics = p_caps.shared_int64_atomics;
			r_next = &buffer_features;
		}
		if (p_caps.image_int64_atomics) {
			image_features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_IMAGE_ATOMIC_INT64_FEATURES_EXT;
			image_features.pNext = r_next;
			image_features.shaderImageInt64Atomics = VK_TRUE;
			r_next = &image_features;
		}
	}
};

inline void register_extensions(HashMap<CharString, bool> &r_requested) {
	r_requested[VK_KHR_SHADER_ATOMIC_INT64_EXTENSION_NAME] = false;
	r_requested[VK_EXT_SHADER_IMAGE_ATOMIC_INT64_EXTENSION_NAME] = false;
}

}
