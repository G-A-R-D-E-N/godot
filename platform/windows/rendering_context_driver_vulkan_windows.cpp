/**************************************************************************/
/*  rendering_context_driver_vulkan_windows.cpp                           */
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

#if defined(WINDOWS_ENABLED) && defined(VULKAN_ENABLED)

#include "rendering_context_driver_vulkan_windows.h"

#include "core/os/os.h"

#include <drivers/vulkan/godot_vulkan.h>

#include <dwmapi.h>

const char *RenderingContextDriverVulkanWindows::_get_platform_surface_extension() const {
	return VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
}

RenderingContextDriverVulkanWindows::RenderingContextDriverVulkanWindows() {
	// Workaround for Vulkan not working on setups with AMD integrated graphics + NVIDIA dedicated GPU (GH-57708).
	// This prevents using AMD integrated graphics with Vulkan entirely, but it allows the engine to start
	// even on outdated/broken driver setups.
	OS::get_singleton()->set_environment("DISABLE_LAYER_AMD_SWITCHABLE_GRAPHICS_1", "1");
}

RenderingContextDriverVulkanWindows::~RenderingContextDriverVulkanWindows() {
	// Does nothing.
}

RenderingContextDriver::SurfaceID RenderingContextDriverVulkanWindows::surface_create(const void *p_platform_data) {
	const WindowPlatformData *wpd = (const WindowPlatformData *)(p_platform_data);

	VkWin32SurfaceCreateInfoKHR create_info = {};
	create_info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
	create_info.hinstance = wpd->instance;
	create_info.hwnd = wpd->window;

	VkSurfaceKHR vk_surface = VK_NULL_HANDLE;
	VkResult err = vkCreateWin32SurfaceKHR(instance_get(), &create_info, get_allocation_callbacks(VK_OBJECT_TYPE_SURFACE_KHR), &vk_surface);
	ERR_FAIL_COND_V(err != VK_SUCCESS, SurfaceID());

	Surface *surface = memnew(Surface);
	surface->vk_surface = vk_surface;
	surface->window = wpd->window;
	return SurfaceID(surface);
}

bool RenderingContextDriverVulkanWindows::surface_get_refresh_timing(SurfaceID p_surface, double &r_last_usec, double &r_period_usec) const {
	DWM_TIMING_INFO info = {};
	info.cbSize = sizeof(info);
	LARGE_INTEGER frequency;
	LARGE_INTEGER counter;
	if (FAILED(DwmGetCompositionTimingInfo(nullptr, &info)) || !QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&counter) || info.qpcRefreshPeriod == 0) {
		return false;
	}
	const double to_usec = 1000000.0 / double(frequency.QuadPart);
	const double rate = double(frequency.QuadPart) / double(info.qpcRefreshPeriod);
	const HMONITOR monitor = MonitorFromWindow(HWND(reinterpret_cast<const Surface *>(p_surface)->window), MONITOR_DEFAULTTONEAREST);
	if (monitor != timing_monitor || Math::abs(rate - timing_rate) > rate * 0.01) {
		MONITORINFOEXW monitor_info = {};
		monitor_info.cbSize = sizeof(monitor_info);
		DEVMODEW mode = {};
		mode.dmSize = sizeof(mode);
		timing_fits = GetMonitorInfoW(monitor, &monitor_info) && EnumDisplaySettingsW(monitor_info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && Math::abs(double(mode.dmDisplayFrequency) - rate) < rate * 0.02;
		timing_monitor = monitor;
		timing_rate = rate;
	}
	if (!timing_fits) {
		return false;
	}
	r_last_usec = double(OS::get_singleton()->get_ticks_usec()) - double(counter.QuadPart - int64_t(info.qpcVBlank)) * to_usec;
	r_period_usec = double(info.qpcRefreshPeriod) * to_usec;
	return true;
}

#endif // WINDOWS_ENABLED && VULKAN_ENABLED
