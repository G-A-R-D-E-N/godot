/**************************************************************************/
/*  upscale_backend.h                                                     */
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

#include "gpu_upscale_caps.h"

namespace RendererRD {

struct UpscaleVulkanHandles {
	void *vk_instance = nullptr;
	void *vk_physical_device = nullptr;
	void *vk_device = nullptr;
	void *vk_device_proc_addr = nullptr;
	uint32_t graphics_queue_family = 0;
	uint32_t compute_queue_family = 0;
};

struct UpscaleFrameParams {
	uint32_t frame_index = 0;
	uint32_t render_width = 0;
	uint32_t render_height = 0;
	uint32_t output_width = 0;
	uint32_t output_height = 0;
	float jitter_x = 0.0f;
	float jitter_y = 0.0f;
	float mv_scale_x = 1.0f;
	float mv_scale_y = 1.0f;
	float frame_time_ms = 16.6667f;
	float pre_exposure = 1.0f;
	float sharpness = 0.0f;
	float camera_near = 0.05f;
	float camera_far = 1000.0f;
	float camera_fov_rad = 1.0471976f;
	bool depth_inverted = true;
	bool reset_history = false;
	bool hdr_color = true;
};

class UpscaleBackend {
public:
	virtual ~UpscaleBackend() = default;

	virtual const char *get_name() const = 0;
	virtual bool initialize(const UpscaleVulkanHandles &p_vk, const GardenUpscaling::UpscaleCapabilities &p_caps) = 0;
	virtual void shutdown() = 0;
	virtual bool is_initialized() const = 0;
	virtual bool apply_config(const GardenUpscaling::UpscaleResolvedConfig &p_config, uint32_t p_output_width, uint32_t p_output_height) = 0;
	virtual bool query_optimal_render_size(
			GardenUpscaling::UpscaleQuality p_quality,
			uint32_t p_output_width,
			uint32_t p_output_height,
			uint32_t &r_render_width,
			uint32_t &r_render_height) const = 0;
};

} // namespace RendererRD
