/**************************************************************************/
/*  upscale_runtime.h                                                     */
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

#include "anti_lag_vk.h"
#include "dlss_streamline_backend.h"
#include "fsr_ffx_backend.h"
#include "gpu_upscale_caps.h"
#include "upscale_vulkan_hook.h"

#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/templates/rid.h"
#include "core/variant/dictionary.h"

#include <atomic>
#include <mutex>

namespace RendererRD {

struct FsrUpscaleFrameInput {
	RID color;
	RID depth;
	RID motion_vectors;
	RID exposure;
	RID reactive;
	RID output;
	Size2i render_size;
	Size2i upscale_size;
	Vector2 jitter_offset;
	Vector2 motion_vector_scale = Vector2(1.0f, 1.0f);
	float sharpness = 0.0f;
	float frame_time_delta = 0.0f;
	float pre_exposure = 1.0f;
	bool reset = false;
	float camera_near = 0.0f;
	float camera_far = 0.0f;
	float camera_fov_vertical = 0.0f;
};

// Coordinates GPU capability evaluation, backend lifetimes, HUD-less/UI texture
// handles, and Vulkan present hooks behind RenderingServer's upscaling API.
// Lock order: runtime_mutex is NEVER held across flush_and_wait_idle() or SDK calls.
class UpscaleRuntime {
public:
	static UpscaleRuntime &get_singleton();

	UpscaleRuntime() = default;
	~UpscaleRuntime();

	UpscaleRuntime(const UpscaleRuntime &) = delete;
	UpscaleRuntime &operator=(const UpscaleRuntime &) = delete;
	UpscaleRuntime(UpscaleRuntime &&) = delete;
	UpscaleRuntime &operator=(UpscaleRuntime &&) = delete;

	void register_server_hooks();
	void unregister_server_hooks();

	void set_adapter_and_probes_for_test(
			uint32_t p_vendor_id,
			uint32_t p_device_id,
			const char *p_device_name,
			const GardenUpscaling::UpscaleRuntimeProbes &p_probes);

	Dictionary get_capabilities_dict() const;
	Dictionary set_config_dict(const Dictionary &p_config);
	void set_hudless_color(RID p_texture);
	void set_ui_texture(RID p_texture);
	RID get_hudless_color() const;
	RID get_ui_texture() const;

	void mark_frame_input(uint64_t p_frame_index);
	bool is_fsr_upscale_ready() const;
	bool dispatch_fsr_upscale(const FsrUpscaleFrameInput &p_input);
	bool is_fsr_fg_ready() const;
	bool dispatch_fsr_fg_prepare(const FsrUpscaleFrameInput &p_input);
	bool setup_fsr_fg_on_swapchain(
			void *p_vk_device,
			const void *p_create_info,
			const void *p_allocator,
			uint64_t *r_swapchain,
			void **r_context,
			FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK *r_fns);
	bool is_dlss_nr_ready() const;
	bool dispatch_dlss_neural_rendering(RID p_color, RID p_output, Size2i p_size);
	void shutdown();

	static GardenUpscaling::UpscaleRequest parse_request_dict(const Dictionary &p_dict);
	static Dictionary capabilities_to_dict(const GardenUpscaling::UpscaleCapabilities &p_caps);
	static Dictionary resolved_config_to_dict(
			const GardenUpscaling::UpscaleResolvedConfig &p_cfg,
			bool p_configured,
			bool p_active,
			bool p_pending_dispatch,
			const char *p_runtime_reason);

private:
	struct AdapterProbeInput {
		bool is_vulkan = false;
		uint32_t vendor_id = 0;
		uint32_t device_id = 0;
		bool anti_lag_feature_enabled = false;
		CharString device_name_utf8;
		UpscaleVulkanHandles vk;
	};

	AdapterProbeInput _collect_adapter_input() const;
	GardenUpscaling::UpscaleCapabilities _evaluate_capabilities(const AdapterProbeInput &p_input, bool p_allow_sl_init) const;
	void _merge_dlssg_probes(const AdapterProbeInput &p_input, GardenUpscaling::UpscaleCapabilities &r_caps);
	void _sync_vulkan_hook(const GardenUpscaling::UpscaleResolvedConfig &p_cfg);
	bool _is_valid_texture_rid(RID p_rid) const;

	mutable std::mutex runtime_mutex;
	mutable bool caps_evaluated = false;
	mutable bool caps_merged_sl_owner = false;
	mutable GardenUpscaling::UpscaleCapabilities cached_caps;
	bool has_test_override = false;
	std::atomic<bool> shutting_down{ false };

	mutable RID hudless_color_rid;
	mutable RID ui_texture_rid;

	DlssStreamlineBackend dlss_backend;
	FsrFfxBackend fsr_backend;
	bool fsr_fg_wants_fsr4 = false;
	AntiLagVk anti_lag;
	UpscaleVulkanHook vulkan_hook;
};

} // namespace RendererRD
