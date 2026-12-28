/**************************************************************************/
/*  vulkan_upscale_hooks.h                                                */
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

// Pure C-callback bridge keeping drivers/vulkan decoupled from GardenCore/.
// Dispatchable handles use void *; non-dispatchable handles use uint64_t.
// Lock order: registry mutex -> NEVER held while invoking callbacks.
struct VulkanUpscaleHooks {
	void *user_data = nullptr;

	bool (*create_swapchain)(
			void *p_user_data,
			void *p_vk_device,
			const void *p_create_info,
			const void *p_allocator,
			uint64_t *r_vk_swapchain,
			int32_t *r_vk_result) = nullptr;

	bool (*destroy_swapchain)(
			void *p_user_data,
			void *p_vk_device,
			uint64_t p_vk_swapchain,
			const void *p_allocator) = nullptr;

	bool (*get_swapchain_images)(
			void *p_user_data,
			void *p_vk_device,
			uint64_t p_vk_swapchain,
			uint32_t *r_image_count,
			uint64_t *r_vk_images,
			int32_t *r_vk_result) = nullptr;

	bool (*acquire_next_image)(
			void *p_user_data,
			void *p_vk_device,
			uint64_t p_vk_swapchain,
			uint64_t p_timeout,
			uint64_t p_semaphore,
			uint64_t p_fence,
			uint32_t *r_image_index,
			int32_t *r_vk_result) = nullptr;

	bool (*is_swapchain_owned)(void *p_user_data, uint64_t p_vk_swapchain) = nullptr;
	uint64_t (*get_swapchain_provider_id)(void *p_user_data, uint64_t p_vk_swapchain) = nullptr;

	void *(*begin_present_tx)(void *p_user_data) = nullptr;
	void (*end_present_tx)(void *p_user_data, void *p_tx) = nullptr;

	int32_t (*before_present)(
			void *p_user_data,
			void *p_tx,
			void *p_present_queue,
			const void *p_present_info,
			bool *r_skip_present) = nullptr;

	bool (*queue_present)(
			void *p_user_data,
			void *p_tx,
			void *p_present_queue,
			const void *p_present_info,
			int32_t *r_vk_result) = nullptr;

	void (*after_present)(void *p_user_data, void *p_tx) = nullptr;
};

namespace VulkanUpscaleHooksRegistry {

void set_device_proc_addr(void *p_vk_get_device_proc_addr);
void *get_device_proc_addr();

// Waits for any in-progress drain before installing; returns false if called reentrantly during a callback.
// When r_reg_gen is non-null, receives the unique registration generation for matching detach(expected_gen).
bool install(const VulkanUpscaleHooks &p_hooks, uint64_t *r_reg_gen = nullptr);
// Clears hooks when p_expected_gen == 0 or matches the active registration generation.
// If called reentrantly inside a hook callback, sets draining + pending_detach so clearing runs on exit.
void detach(uint64_t p_expected_gen = 0);
bool is_installed();
bool is_draining();

bool try_create_swapchain(
		void *p_vk_device,
		const void *p_create_info,
		const void *p_allocator,
		uint64_t *r_vk_swapchain,
		int32_t *r_vk_result);

bool try_destroy_swapchain(
		void *p_vk_device,
		uint64_t p_vk_swapchain,
		const void *p_allocator);

bool try_get_swapchain_images(
		void *p_vk_device,
		uint64_t p_vk_swapchain,
		uint32_t *r_image_count,
		uint64_t *r_vk_images,
		int32_t *r_vk_result);

bool try_acquire_next_image(
		void *p_vk_device,
		uint64_t p_vk_swapchain,
		uint64_t p_timeout,
		uint64_t p_semaphore,
		uint64_t p_fence,
		uint32_t *r_image_index,
		int32_t *r_vk_result);

bool is_swapchain_owned(uint64_t p_vk_swapchain);
// Returns 0 for native Vulkan swapchains, nonzero provider ID for replacement swapchains.
uint64_t get_swapchain_provider_id(uint64_t p_vk_swapchain);

// Holds one hook snapshot and one consumer transaction token across the full
// before_present -> queue_present -> after_present cycle.
class PresentTransaction {
	VulkanUpscaleHooks snapshot;
	void *tx_token = nullptr;
	bool active = false;

public:
	PresentTransaction();
	~PresentTransaction();

	PresentTransaction(const PresentTransaction &) = delete;
	PresentTransaction &operator=(const PresentTransaction &) = delete;

	int32_t before_present(void *p_present_queue, const void *p_present_info, bool *r_skip_present) const;
	bool try_queue_present(void *p_present_queue, const void *p_present_info, int32_t *r_vk_result) const;
	void after_present() const;
};

} // namespace VulkanUpscaleHooksRegistry
