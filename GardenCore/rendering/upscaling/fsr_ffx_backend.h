/**************************************************************************/
/*  fsr_ffx_backend.h                                                     */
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

#include "ffx_upscale_abi.h"
#include "upscale_backend.h"

#include <mutex>

namespace RendererRD {

class FsrFfxBackend : public UpscaleBackend {
public:
	using FlushIdleFn = void (*)(void *p_user_data);

	struct UpscaleContextKey {
		uint64_t provider_version_id = 0;
		uint32_t max_render_w = 0;
		uint32_t max_render_h = 0;
		uint32_t output_w = 0;
		uint32_t output_h = 0;
		bool hdr = false;
		bool depth_inverted = false;
		bool depth_infinite = false;
		bool auto_exposure = false;
		bool mv_jittered = false;

		bool operator==(const UpscaleContextKey &p_rhs) const {
			return provider_version_id == p_rhs.provider_version_id &&
					max_render_w == p_rhs.max_render_w &&
					max_render_h == p_rhs.max_render_h &&
					output_w == p_rhs.output_w &&
					output_h == p_rhs.output_h &&
					hdr == p_rhs.hdr &&
					depth_inverted == p_rhs.depth_inverted &&
					depth_infinite == p_rhs.depth_infinite &&
					auto_exposure == p_rhs.auto_exposure &&
					mv_jittered == p_rhs.mv_jittered;
		}
	};

	FsrFfxBackend() = default;
	~FsrFfxBackend() override;

	FsrFfxBackend(const FsrFfxBackend &) = delete;
	FsrFfxBackend &operator=(const FsrFfxBackend &) = delete;
	FsrFfxBackend(FsrFfxBackend &&) = delete;
	FsrFfxBackend &operator=(FsrFfxBackend &&) = delete;

	const char *get_name() const override;
	bool initialize(const UpscaleVulkanHandles &p_vk, const GardenUpscaling::UpscaleCapabilities &p_caps) override;
	void shutdown() override;
	// Prefer try_shutdown() / try_destroy_fg_contexts() to detect retained resources when teardown fails safely.
	bool try_shutdown();
	bool is_initialized() const override;
	bool apply_config(const GardenUpscaling::UpscaleResolvedConfig &p_config, uint32_t p_output_width, uint32_t p_output_height) override;
	bool query_optimal_render_size(
			GardenUpscaling::UpscaleQuality p_quality,
			uint32_t p_output_width,
			uint32_t p_output_height,
			uint32_t &r_render_width,
			uint32_t &r_render_height) const override;

	// Callback must not re-enter this backend.
	void set_flush_idle_callback(FlushIdleFn p_fn, void *p_user_data);

	static bool probe_runtime_capabilities(const UpscaleVulkanHandles &p_vk, GardenUpscaling::UpscaleRuntimeProbes &r_probes);
	static uint32_t parse_provider_major_version(const char *p_name);

	bool ensure_upscale_context(const UpscaleContextKey &p_key);
	void destroy_upscale_context();
	bool dispatch_upscale(const FfxUpscaleAbi::ffxDispatchDescUpscale &p_desc);

#ifdef VULKAN_ENABLED
	bool create_fg_swapchain_context(
			const FfxUpscaleAbi::ffxCreateContextDescFrameGenerationSwapChainVK &p_desc,
			FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK &r_functions);
#endif
	bool create_fg_context(const FfxUpscaleAbi::ffxCreateContextDescFrameGeneration &p_desc, bool p_request_fsr4);
	bool configure_fg(const FfxUpscaleAbi::ffxConfigureDescFrameGeneration &p_desc);
	void destroy_fg_contexts();
	bool try_destroy_fg_contexts();
	bool dispatch_fg_prepare(const FfxUpscaleAbi::ffxDispatchDescFrameGenerationPrepareV2 &p_desc);
	bool register_fg_ui_resource(const FfxUpscaleAbi::FfxApiResource &p_ui_resource, uint32_t p_flags);

	GardenUpscaling::UpscaleRuntimeProbes get_runtime_probes() const;
	bool is_fsr4_active() const;
	bool is_fsr4_fg_active() const;
	bool is_upscale_active() const;
#ifdef VULKAN_ENABLED
	bool get_fg_swapchain_functions(FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK &r_functions) const;
	FfxUpscaleAbi::ffxContext get_fg_swapchain_context() const;
#endif
	UpscaleVulkanHandles get_vulkan_handles() const;
	bool is_fg_swapchain_ready() const;
#ifdef VULKAN_ENABLED
#endif
	bool is_fg_context_allocated() const;
	bool is_fg_configured() const;
	bool is_fg_active() const;
	bool is_fg_swapchain_degraded() const;

private:
	bool _load_library();
	bool _resolve_symbols();
	void _probe_providers(const UpscaleVulkanHandles &p_vk, GardenUpscaling::UpscaleRuntimeProbes &r_probes);
	bool _verify_provider_version(FfxUpscaleAbi::ffxContext p_ctx, uint64_t p_expected_id, uint32_t p_expected_major) const;
	bool _configure_fg_locked(const FfxUpscaleAbi::ffxConfigureDescFrameGeneration &p_desc);
	bool _wait_fg_presents_locked();
	bool _ensure_upscale_context_locked(const UpscaleContextKey &p_key);
	bool _destroy_upscale_context_locked();
	bool _destroy_fg_context_only_locked();
	bool _destroy_fg_contexts_locked();
	bool _shutdown_locked();

	mutable std::mutex lifecycle_mutex; // Lock order: lifecycle_mutex -> state_mutex.
	mutable std::mutex state_mutex;
	uint64_t lifecycle_gen = 0;
	void *dll_handle = nullptr;
	bool load_attempted = false;
	bool initialized = false;
	bool allow_fsr4_sr = false;
	bool allow_fsr4_fg = false;
	bool active_fsr4 = false;
	bool upscale_verified = false;
	bool active_fsr4_fg = false;
	bool fg_ctx_verified = false;
	bool fg_configured = false;
	bool fg_swapchain_degraded = false;

	uint64_t fsr3_sr_version_id = 0;
	uint64_t fsr4_sr_version_id = 0;
	uint64_t fsr3_fg_version_id = 0;
	uint64_t fsr4_fg_version_id = 0;

	FlushIdleFn flush_idle_fn = nullptr;
	void *flush_idle_user_data = nullptr;

	UpscaleVulkanHandles vk_handles;
	GardenUpscaling::UpscaleRuntimeProbes runtime_probes;

	FfxUpscaleAbi::ffxContext upscale_ctx = nullptr;
	FfxUpscaleAbi::ffxContext fg_ctx = nullptr;
	FfxUpscaleAbi::ffxContext fg_swapchain_ctx = nullptr;
	FfxUpscaleAbi::FfxVkSwapchainKHR fg_swapchain_handle = {};
#ifdef VULKAN_ENABLED
	FfxUpscaleAbi::FfxVkAllocationCallbacks fg_swapchain_allocator_storage = {};
	bool has_fg_swapchain_allocator = false;
#endif
	FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK fg_swapchain_fns = {};
	UpscaleContextKey active_upscale_key;

	FfxUpscaleAbi::PfnFfxCreateContext fn_create_context = nullptr;
	FfxUpscaleAbi::PfnFfxDestroyContext fn_destroy_context = nullptr;
	FfxUpscaleAbi::PfnFfxConfigure fn_configure = nullptr;
	FfxUpscaleAbi::PfnFfxQuery fn_query = nullptr;
	FfxUpscaleAbi::PfnFfxDispatch fn_dispatch = nullptr;
};

} // namespace RendererRD
