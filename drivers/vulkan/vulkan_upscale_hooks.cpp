/**************************************************************************/
/*  vulkan_upscale_hooks.cpp                                              */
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

#include "vulkan_upscale_hooks.h"

#include <condition_variable>
#include <mutex>

namespace {

struct RegistryState {
	std::mutex mutex;
	std::condition_variable cv;
	VulkanUpscaleHooks hooks;
	void *device_proc_addr = nullptr;
	uint64_t reg_gen = 0;
	bool installed = false;
	bool pending_detach = false;
	bool draining = false;
	uint32_t in_flight = 0;
};

RegistryState &get_state() {
	static RegistryState *state = new RegistryState();
	return *state;
}

thread_local uint32_t tl_hook_depth = 0;

class ScopedHookCall {
	RegistryState &state;
	VulkanUpscaleHooks snapshot;
	bool active = false;

public:
	explicit ScopedHookCall(RegistryState &p_state) :
			state(p_state) {
		std::lock_guard<std::mutex> lock(state.mutex);
		if (state.installed && !state.pending_detach && !state.draining) {
			snapshot = state.hooks;
			++state.in_flight;
			++tl_hook_depth;
			active = true;
		}
	}

	~ScopedHookCall() {
		if (!active) {
			return;
		}
		if (tl_hook_depth > 0) {
			--tl_hook_depth;
		}
		std::lock_guard<std::mutex> lock(state.mutex);
		if (state.in_flight > 0) {
			--state.in_flight;
		}
		if (state.in_flight == 0) {
			if (state.pending_detach) {
				state.hooks = VulkanUpscaleHooks();
				state.installed = false;
				state.pending_detach = false;
				state.draining = false;
			}
			state.cv.notify_all();
		}
	}

	ScopedHookCall(const ScopedHookCall &) = delete;
	ScopedHookCall &operator=(const ScopedHookCall &) = delete;

	bool is_active() const { return active; }
	const VulkanUpscaleHooks &get() const { return snapshot; }
};

} // namespace

namespace VulkanUpscaleHooksRegistry {

void set_device_proc_addr(void *p_vk_get_device_proc_addr) {
	RegistryState &state = get_state();
	std::lock_guard<std::mutex> lock(state.mutex);
	state.device_proc_addr = p_vk_get_device_proc_addr;
}

void *get_device_proc_addr() {
	RegistryState &state = get_state();
	std::lock_guard<std::mutex> lock(state.mutex);
	return state.device_proc_addr;
}

bool install(const VulkanUpscaleHooks &p_hooks, uint64_t *r_reg_gen) {
	RegistryState &state = get_state();
	std::unique_lock<std::mutex> lock(state.mutex);
	if (tl_hook_depth > 0) {
		return false;
	}
	state.cv.wait(lock, [&state]() { return !state.draining; });
	state.hooks = p_hooks;
	state.installed = true;
	state.pending_detach = false;
	++state.reg_gen;
	if (r_reg_gen != nullptr) {
		*r_reg_gen = state.reg_gen;
	}
	return true;
}

void detach(uint64_t p_expected_gen) {
	RegistryState &state = get_state();
	std::unique_lock<std::mutex> lock(state.mutex);
	if (p_expected_gen != 0 && state.reg_gen != p_expected_gen) {
		return;
	}
	if (!state.installed) {
		return;
	}
	if (tl_hook_depth > 0) {
		// Prevent concurrent install() while the active callback is still running.
		state.draining = true;
		state.pending_detach = true;
		return;
	}
	const uint64_t target_gen = state.reg_gen;
	state.draining = true;
	state.pending_detach = true;
	state.cv.wait(lock, [&state]() { return state.in_flight == 0; });
	if (state.reg_gen == target_gen) {
		state.hooks = VulkanUpscaleHooks();
		state.installed = false;
		state.pending_detach = false;
	}
	state.draining = false;
	state.cv.notify_all();
}

bool is_installed() {
	RegistryState &state = get_state();
	std::lock_guard<std::mutex> lock(state.mutex);
	return state.installed && !state.pending_detach && !state.draining;
}

bool is_draining() {
	RegistryState &state = get_state();
	std::lock_guard<std::mutex> lock(state.mutex);
	return state.draining;
}

bool try_create_swapchain(
		void *p_vk_device,
		const void *p_create_info,
		const void *p_allocator,
		uint64_t *r_vk_swapchain,
		int32_t *r_vk_result) {
	ScopedHookCall call(get_state());
	if (!call.is_active() || call.get().create_swapchain == nullptr) {
		return false;
	}
	return call.get().create_swapchain(call.get().user_data, p_vk_device, p_create_info, p_allocator, r_vk_swapchain, r_vk_result);
}

bool try_destroy_swapchain(
		void *p_vk_device,
		uint64_t p_vk_swapchain,
		const void *p_allocator) {
	ScopedHookCall call(get_state());
	if (!call.is_active() || call.get().destroy_swapchain == nullptr) {
		return false;
	}
	return call.get().destroy_swapchain(call.get().user_data, p_vk_device, p_vk_swapchain, p_allocator);
}

bool try_get_swapchain_images(
		void *p_vk_device,
		uint64_t p_vk_swapchain,
		uint32_t *r_image_count,
		uint64_t *r_vk_images,
		int32_t *r_vk_result) {
	ScopedHookCall call(get_state());
	if (!call.is_active() || call.get().get_swapchain_images == nullptr) {
		return false;
	}
	return call.get().get_swapchain_images(call.get().user_data, p_vk_device, p_vk_swapchain, r_image_count, r_vk_images, r_vk_result);
}

bool try_acquire_next_image(
		void *p_vk_device,
		uint64_t p_vk_swapchain,
		uint64_t p_timeout,
		uint64_t p_semaphore,
		uint64_t p_fence,
		uint32_t *r_image_index,
		int32_t *r_vk_result) {
	ScopedHookCall call(get_state());
	if (!call.is_active() || call.get().acquire_next_image == nullptr) {
		return false;
	}
	return call.get().acquire_next_image(call.get().user_data, p_vk_device, p_vk_swapchain, p_timeout, p_semaphore, p_fence, r_image_index, r_vk_result);
}

bool is_swapchain_owned(uint64_t p_vk_swapchain) {
	ScopedHookCall call(get_state());
	if (!call.is_active() || call.get().is_swapchain_owned == nullptr) {
		return false;
	}
	return call.get().is_swapchain_owned(call.get().user_data, p_vk_swapchain);
}

uint64_t get_swapchain_provider_id(uint64_t p_vk_swapchain) {
	ScopedHookCall call(get_state());
	if (!call.is_active() || call.get().get_swapchain_provider_id == nullptr) {
		return 0;
	}
	return call.get().get_swapchain_provider_id(call.get().user_data, p_vk_swapchain);
}

PresentTransaction::PresentTransaction() {
	RegistryState &state = get_state();
	{
		std::lock_guard<std::mutex> lock(state.mutex);
		if (state.installed && !state.pending_detach && !state.draining) {
			snapshot = state.hooks;
			++state.in_flight;
			++tl_hook_depth;
			active = true;
		}
	}
	if (active && snapshot.begin_present_tx != nullptr) {
		tx_token = snapshot.begin_present_tx(snapshot.user_data);
	}
}

PresentTransaction::~PresentTransaction() {
	if (!active) {
		return;
	}
	if (snapshot.end_present_tx != nullptr) {
		snapshot.end_present_tx(snapshot.user_data, tx_token);
		tx_token = nullptr;
	}
	if (tl_hook_depth > 0) {
		--tl_hook_depth;
	}
	RegistryState &state = get_state();
	std::lock_guard<std::mutex> lock(state.mutex);
	if (state.in_flight > 0) {
		--state.in_flight;
	}
	if (state.in_flight == 0) {
		if (state.pending_detach) {
			state.hooks = VulkanUpscaleHooks();
			state.installed = false;
			state.pending_detach = false;
			state.draining = false;
		}
		state.cv.notify_all();
	}
}

int32_t PresentTransaction::before_present(void *p_present_queue, const void *p_present_info, bool *r_skip_present) const {
	if (r_skip_present != nullptr) {
		*r_skip_present = false;
	}
	if (!active || snapshot.before_present == nullptr) {
		return 0;
	}
	return snapshot.before_present(snapshot.user_data, tx_token, p_present_queue, p_present_info, r_skip_present);
}

bool PresentTransaction::try_queue_present(void *p_present_queue, const void *p_present_info, int32_t *r_vk_result) const {
	if (!active || snapshot.queue_present == nullptr) {
		return false;
	}
	return snapshot.queue_present(snapshot.user_data, tx_token, p_present_queue, p_present_info, r_vk_result);
}

void PresentTransaction::after_present() const {
	if (!active || snapshot.after_present == nullptr) {
		return;
	}
	snapshot.after_present(snapshot.user_data, tx_token);
}

} // namespace VulkanUpscaleHooksRegistry
