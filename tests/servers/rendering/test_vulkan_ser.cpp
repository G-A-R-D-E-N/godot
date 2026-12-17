/**************************************************************************/
/*  test_vulkan_ser.cpp                                                   */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_vulkan_ser)

#if defined(RD_ENABLED) && defined(VULKAN_ENABLED)

#include "drivers/vulkan/vulkan_ser_types.h"
#include "servers/rendering/rendering_device_commons.h"

namespace TestVulkanSer {

TEST_CASE("[PT SER] VulkanSerCapabilities prefers EXT over NV, falls back to NV, and rejects non-reordering hints") {
	VulkanSerCapabilities caps;
	CHECK(VulkanSerCapabilities::resolve_mode(caps) == RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_NONE);

	caps.ext_extension_enabled = true;
	caps.ext_feature_supported = true;
	caps.ext_reorder_hint = VK_RAY_TRACING_INVOCATION_REORDER_MODE_NONE_EXT;
	caps.nv_extension_enabled = true;
	caps.nv_feature_supported = true;
	caps.nv_reorder_hint = VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_EXT;
	CHECK(VulkanSerCapabilities::resolve_mode(caps) == RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_NV);

	caps.ext_reorder_hint = VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_EXT;
	CHECK(VulkanSerCapabilities::resolve_mode(caps) == RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_EXT);

	VulkanSerDeviceChain chain;
	void *pnext = nullptr;
	chain.attach_device_create_pnext(caps, pnext);
	CHECK(pnext == &chain.ext_features);
	CHECK(chain.ext_features.sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT);
	CHECK(chain.ext_features.rayTracingInvocationReorder == VK_TRUE);

	caps.ext_extension_enabled = false;
	pnext = nullptr;
	chain.attach_device_create_pnext(caps, pnext);
	CHECK(pnext == &chain.nv_features);
	CHECK(chain.nv_features.sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_NV);
	CHECK(chain.nv_features.rayTracingInvocationReorder == VK_TRUE);
}

} // namespace TestVulkanSer

#endif // defined(RD_ENABLED) && defined(VULKAN_ENABLED)
