/**************************************************************************/
/*  upscale_vulkan_hook.h                                                 */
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
#include "ffx_upscale_abi.h"
#include "sl_upscale_abi.h"

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace RendererRD {

// Connects DLSS Frame Generation present hooks, FSR Frame Generation swapchain
// replacement functions, and AMD Anti-Lag 2 markers to VulkanUpscaleHooksRegistry.
// Tracks per-swapchain ownership until each live swapchain is destroyed.
class UpscaleVulkanHook {
public:
	using OwnerLeaseFn = std::shared_ptr<void> (*)(void *p_user_data);

	using FsrFgSetupFn = bool (*)(
			void *p_user_data,
			void *p_vk_device,
			const void *p_create_info,
			const void *p_allocator,
			uint64_t *r_swapchain,
			void **r_context,
			FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK *r_fns);

	struct Config {
		SlUpscaleAbi::SlHookVkPresentFn sl_hook_present = nullptr;
		SlUpscaleAbi::SlHookVkAfterPresentFn sl_hook_after_present = nullptr;
		OwnerLeaseFn sl_owner_lease_fn = nullptr;
		void *sl_owner_lease_user_data = nullptr;
		bool sl_dlssg_active = false;

		FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK fsr_swapchain_fns = {};
		void *fsr_fg_swapchain_context = nullptr;
		bool fsr_fg_swapchain_active = false;
		FsrFgSetupFn fsr_fg_setup_fn = nullptr;
		void *fsr_fg_setup_user_data = nullptr;

		AntiLagVk *anti_lag = nullptr;
		bool anti_lag_active = false;
	};

	struct SwapchainOwner {
		void *device = nullptr;
		const void *allocator = nullptr;
		void *ffx_context = nullptr;
		uint64_t provider_id = 0;
		FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK fns = {};
	};

	struct PresentTxState {
		Config cfg;
		std::shared_ptr<void> sl_lease;
		uint64_t frame_index = 0;
	};

	UpscaleVulkanHook() = default;
	~UpscaleVulkanHook();

	UpscaleVulkanHook(const UpscaleVulkanHook &) = delete;
	UpscaleVulkanHook &operator=(const UpscaleVulkanHook &) = delete;
	UpscaleVulkanHook(UpscaleVulkanHook &&) = delete;
	UpscaleVulkanHook &operator=(UpscaleVulkanHook &&) = delete;

	void attach(const Config &p_config);
	void update_config(const Config &p_config);
	void detach();
	bool is_attached() const;

	void set_frame_index(uint64_t p_frame_index) { frame_index.store(p_frame_index, std::memory_order_relaxed); }
	uint64_t get_frame_index() const { return frame_index.load(std::memory_order_relaxed); }
	uint64_t advance_frame_index() { return frame_index.fetch_add(1, std::memory_order_relaxed) + 1; }
	void mark_input_stage(uint64_t p_frame_index);
	size_t get_owned_swapchain_count() const;
	bool has_owned_swapchains() const;
	bool has_live_provider_activity() const;

private:
	static bool _on_create_swapchain(
			void *p_user_data,
			void *p_vk_device,
			const void *p_create_info,
			const void *p_allocator,
			uint64_t *r_vk_swapchain,
			int32_t *r_vk_result);
	static bool _on_destroy_swapchain(
			void *p_user_data,
			void *p_vk_device,
			uint64_t p_vk_swapchain,
			const void *p_allocator);
	static bool _on_get_swapchain_images(
			void *p_user_data,
			void *p_vk_device,
			uint64_t p_vk_swapchain,
			uint32_t *r_image_count,
			uint64_t *r_vk_images,
			int32_t *r_vk_result);
	static bool _on_acquire_next_image(
			void *p_user_data,
			void *p_vk_device,
			uint64_t p_vk_swapchain,
			uint64_t p_timeout,
			uint64_t p_semaphore,
			uint64_t p_fence,
			uint32_t *r_image_index,
			int32_t *r_vk_result);
	static bool _on_is_swapchain_owned(void *p_user_data, uint64_t p_vk_swapchain);
	static uint64_t _on_get_swapchain_provider_id(void *p_user_data, uint64_t p_vk_swapchain);
	static void *_on_begin_present_tx(void *p_user_data);
	static void _on_end_present_tx(void *p_user_data, void *p_tx);
	static int32_t _on_before_present(
			void *p_user_data,
			void *p_tx,
			void *p_present_queue,
			const void *p_present_info,
			bool *r_skip_present);
	static bool _on_queue_present(
			void *p_user_data,
			void *p_tx,
			void *p_present_queue,
			const void *p_present_info,
			int32_t *r_vk_result);
	static void _on_after_present(void *p_user_data, void *p_tx);

	Config _snapshot_config() const;
	bool _lookup_swapchain_owner(uint64_t p_swapchain, SwapchainOwner &r_owner) const;
	bool _take_swapchain_owner(uint64_t p_swapchain, SwapchainOwner &r_owner);
	uint64_t _maybe_detach_locked();
	void _record_swapchain_owner(uint64_t p_swapchain, SwapchainOwner &r_owner);
	static bool _has_complete_fsr_fns(const FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK &p_fns);

	mutable std::mutex config_mutex;
	Config config;
	std::unordered_map<uint64_t, SwapchainOwner> owned_swapchains;
	std::map<std::pair<void *, uint64_t>, uint64_t> provider_ids;
	uint64_t next_provider_id = 1;
	bool attached = false;
#ifdef VULKAN_ENABLED
	bool registry_registered = false;
	uint64_t registered_gen = 0;
	uint32_t in_flight_creates = 0;
	uint32_t in_flight_destroys = 0;
#endif
	std::atomic<uint64_t> frame_index{ 0 };
};

} // namespace RendererRD
