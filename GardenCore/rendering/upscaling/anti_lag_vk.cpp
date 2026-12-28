/**************************************************************************/
/*  anti_lag_vk.cpp                                                       */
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

#include "anti_lag_vk.h"

#ifdef VULKAN_ENABLED
#include <vulkan/vulkan_core.h>
#endif

namespace RendererRD {

AntiLagVk::~AntiLagVk() {
	shutdown();
}

bool AntiLagVk::initialize(void *p_vk_device, void *p_vk_get_device_proc_addr) {
	shutdown();
#ifdef VULKAN_ENABLED
	if (p_vk_device == nullptr || p_vk_get_device_proc_addr == nullptr) {
		return false;
	}
	auto get_proc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(p_vk_get_device_proc_addr);
	auto proc = reinterpret_cast<PFN_vkAntiLagUpdateAMD>(get_proc(reinterpret_cast<VkDevice>(p_vk_device), "vkAntiLagUpdateAMD"));
	if (proc == nullptr) {
		return false;
	}
	vk_device = p_vk_device;
	fn_anti_lag_update = reinterpret_cast<void *>(proc);
	return true;
#else
	(void)p_vk_device;
	(void)p_vk_get_device_proc_addr;
	return false;
#endif
}

void AntiLagVk::shutdown() {
	vk_device = nullptr;
	fn_anti_lag_update = nullptr;
}

void AntiLagVk::update(Mode p_mode, Stage p_stage, uint64_t p_frame_index, uint32_t p_max_fps) {
#ifdef VULKAN_ENABLED
	if (!is_available()) {
		return;
	}
	VkAntiLagPresentationInfoAMD present_info = {};
	present_info.sType = VK_STRUCTURE_TYPE_ANTI_LAG_PRESENTATION_INFO_AMD;
	present_info.stage = (p_stage == Stage::PRESENT) ? VK_ANTI_LAG_STAGE_PRESENT_AMD : VK_ANTI_LAG_STAGE_INPUT_AMD;
	present_info.frameIndex = p_frame_index;

	VkAntiLagDataAMD data = {};
	data.sType = VK_STRUCTURE_TYPE_ANTI_LAG_DATA_AMD;
	switch (p_mode) {
		case Mode::ON:
			data.mode = VK_ANTI_LAG_MODE_ON_AMD;
			break;
		case Mode::OFF:
			data.mode = VK_ANTI_LAG_MODE_OFF_AMD;
			break;
		case Mode::DRIVER_CONTROL:
		default:
			data.mode = VK_ANTI_LAG_MODE_DRIVER_CONTROL_AMD;
			break;
	}
	data.maxFPS = p_max_fps;
	data.pPresentationInfo = &present_info;

	auto proc = reinterpret_cast<PFN_vkAntiLagUpdateAMD>(fn_anti_lag_update);
	proc(reinterpret_cast<VkDevice>(vk_device), &data);
#else
	(void)p_mode;
	(void)p_stage;
	(void)p_frame_index;
	(void)p_max_fps;
#endif
}

} // namespace RendererRD
