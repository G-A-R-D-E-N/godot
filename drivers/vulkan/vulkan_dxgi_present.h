/**************************************************************************/
/*  vulkan_dxgi_present.h                                                 */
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

#include "core/math/vector2i.h"

#include <drivers/vulkan/godot_vulkan.h>

class VulkanDxgiPresent {
public:
	struct Data;

private:
	Data *data = nullptr;

	VulkanDxgiPresent() {}
	bool _initialize(VkPhysicalDevice p_physical_device, VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc, PFN_vkGetPhysicalDeviceProperties2 p_get_properties, void *p_window);
	bool _create_image(uint32_t p_width, uint32_t p_height, VkFormat p_format);
	void _wait_for_copies();
	void _print_how_it_is_shown() const;

public:
	static constexpr const char *MEMORY_EXTENSION = "VK_KHR_external_memory_win32";
	static constexpr const char *SEMAPHORE_EXTENSION = "VK_KHR_external_semaphore_win32";

	static bool is_wanted(VkPhysicalDevice p_physical_device = VK_NULL_HANDLE);
	static Size2i get_largest_size();
	static bool fits(VkFormat p_format, VkColorSpaceKHR p_color_space);
	static VulkanDxgiPresent *create(VkPhysicalDevice p_physical_device, VkDevice p_device, PFN_vkGetDeviceProcAddr p_get_device_proc, PFN_vkGetPhysicalDeviceProperties2 p_get_properties, void *p_window);

	bool resize(const Size2i &p_size, const Size2i &p_window_size, VkFormat p_format, uint32_t p_images, VkPresentModeKHR p_present_mode);
	void release_images();
	uint32_t get_image_count() const;
	VkImage get_image(uint32_t p_image) const;
	uint32_t take_next_image();

	bool fits_window() const;
	VkSemaphore get_drawn_semaphore() const;
	VkSemaphore get_copied_semaphore() const;
	uint64_t get_picture_to_wait_for(uint32_t p_image) const;
	uint64_t get_next_picture() const;
	bool present(uint32_t p_image);

	~VulkanDxgiPresent();
};
