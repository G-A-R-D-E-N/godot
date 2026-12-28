/**************************************************************************/
/*  anti_lag_vk.h                                                         */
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

#include <cstdint>

namespace RendererRD {

// Dynamic wrapper for VK_AMD_anti_lag; enable VkPhysicalDeviceAntiLagFeaturesAMD::antiLag at device creation.
class AntiLagVk {
public:
	enum class Mode : uint32_t {
		DRIVER_CONTROL = 0,
		ON = 1,
		OFF = 2,
	};

	enum class Stage : uint32_t {
		INPUT = 0,
		PRESENT = 1,
	};

	AntiLagVk() = default;
	~AntiLagVk();

	AntiLagVk(const AntiLagVk &) = delete;
	AntiLagVk &operator=(const AntiLagVk &) = delete;
	AntiLagVk(AntiLagVk &&) = delete;
	AntiLagVk &operator=(AntiLagVk &&) = delete;

	bool initialize(void *p_vk_device, void *p_vk_get_device_proc_addr);
	void shutdown();
	bool is_available() const { return fn_anti_lag_update != nullptr && vk_device != nullptr; }

	void update(Mode p_mode, Stage p_stage, uint64_t p_frame_index, uint32_t p_max_fps = 0);

private:
	void *vk_device = nullptr;
	void *fn_anti_lag_update = nullptr;
};

} // namespace RendererRD
