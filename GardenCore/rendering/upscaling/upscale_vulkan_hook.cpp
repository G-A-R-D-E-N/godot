/**************************************************************************/
/*  upscale_vulkan_hook.cpp                                               */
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

#include "upscale_vulkan_hook.h"

#include <atomic>
#include <cstdio>

#ifdef VULKAN_ENABLED
#include "drivers/vulkan/vulkan_upscale_hooks.h"
static_assert(sizeof(VkSwapchainKHR) == sizeof(uint64_t), "VkSwapchainKHR must fit losslessly in uint64_t");
static_assert(sizeof(VkImage) == sizeof(uint64_t), "VkImage must fit losslessly in uint64_t");
static_assert(sizeof(VkSemaphore) == sizeof(uint64_t), "VkSemaphore must fit losslessly in uint64_t");
static_assert(sizeof(VkFence) == sizeof(uint64_t), "VkFence must fit losslessly in uint64_t");
#endif

namespace RendererRD {

UpscaleVulkanHook::~UpscaleVulkanHook() {
	detach();
#ifdef VULKAN_ENABLED
	uint64_t gen_to_detach = 0;
	{
		std::lock_guard<std::mutex> lock(config_mutex);
		if (!owned_swapchains.empty()) {
			std::fprintf(stderr, "ERROR: UpscaleVulkanHook destroyed with %zu live replacement swapchain(s)!\n", owned_swapchains.size());
		}
		if (registry_registered) {
			gen_to_detach = registered_gen;
			registry_registered = false;
			registered_gen = 0;
		}
	}
	if (gen_to_detach != 0) {
		VulkanUpscaleHooksRegistry::detach(gen_to_detach);
	}
#endif
}

bool UpscaleVulkanHook::_has_complete_fsr_fns(const FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK &p_fns) {
	return p_fns.pOutCreateSwapchainFFXAPI != nullptr &&
			p_fns.pOutDestroySwapchainFFXAPI != nullptr &&
			p_fns.pOutGetSwapchainImagesKHR != nullptr &&
			p_fns.pOutAcquireNextImageKHR != nullptr &&
			p_fns.pOutQueuePresentKHR != nullptr;
}

UpscaleVulkanHook::Config UpscaleVulkanHook::_snapshot_config() const {
	std::lock_guard<std::mutex> lock(config_mutex);
	return config;
}

bool UpscaleVulkanHook::_lookup_swapchain_owner(uint64_t p_swapchain, SwapchainOwner &r_owner) const {
	std::lock_guard<std::mutex> lock(config_mutex);
	auto it = owned_swapchains.find(p_swapchain);
	if (it == owned_swapchains.end()) {
		return false;
	}
	r_owner = it->second;
	return true;
}

uint64_t UpscaleVulkanHook::_maybe_detach_locked() {
#ifdef VULKAN_ENABLED
	if (!attached && owned_swapchains.empty() && in_flight_creates == 0 && in_flight_destroys == 0 && registry_registered) {
		const uint64_t gen = registered_gen;
		registry_registered = false;
		registered_gen = 0;
		return gen;
	}
#endif
	return 0;
}

bool UpscaleVulkanHook::_take_swapchain_owner(uint64_t p_swapchain, SwapchainOwner &r_owner) {
	std::lock_guard<std::mutex> lock(config_mutex);
	auto it = owned_swapchains.find(p_swapchain);
	if (it == owned_swapchains.end()) {
		return false;
	}
	r_owner = it->second;
	owned_swapchains.erase(it);
#ifdef VULKAN_ENABLED
	++in_flight_destroys;
#endif
	return true;
}

void UpscaleVulkanHook::_record_swapchain_owner(uint64_t p_swapchain, SwapchainOwner &r_owner) {
	std::lock_guard<std::mutex> lock(config_mutex);
	// Exact (ffx_context, pOutQueuePresentKHR) key avoids hash collisions and
	// distinguishes owners sharing a context with different present callbacks.
	const std::pair<void *, uint64_t> key(r_owner.ffx_context, uint64_t(uintptr_t(r_owner.fns.pOutQueuePresentKHR)));
	auto it = provider_ids.find(key);
	if (it == provider_ids.end()) {
		r_owner.provider_id = next_provider_id++;
		provider_ids[key] = r_owner.provider_id;
	} else {
		r_owner.provider_id = it->second;
	}
	owned_swapchains[p_swapchain] = r_owner;
}

size_t UpscaleVulkanHook::get_owned_swapchain_count() const {
	std::lock_guard<std::mutex> lock(config_mutex);
	return owned_swapchains.size();
}

bool UpscaleVulkanHook::has_owned_swapchains() const {
	std::lock_guard<std::mutex> lock(config_mutex);
	return !owned_swapchains.empty();
}

bool UpscaleVulkanHook::has_live_provider_activity() const {
	std::lock_guard<std::mutex> lock(config_mutex);
#ifdef VULKAN_ENABLED
	return !owned_swapchains.empty() || in_flight_creates > 0 || in_flight_destroys > 0;
#else
	return !owned_swapchains.empty();
#endif
}

void UpscaleVulkanHook::attach(const Config &p_config) {
#ifdef VULKAN_ENABLED
	bool need_install = false;
#endif
	{
		std::lock_guard<std::mutex> lock(config_mutex);
		config = p_config;
		attached = true;
#ifdef VULKAN_ENABLED
		if (!registry_registered) {
			need_install = true;
		}
#endif
	}
#ifdef VULKAN_ENABLED
	if (need_install) {
		VulkanUpscaleHooks hooks;
		hooks.user_data = this;
		hooks.create_swapchain = &_on_create_swapchain;
		hooks.destroy_swapchain = &_on_destroy_swapchain;
		hooks.get_swapchain_images = &_on_get_swapchain_images;
		hooks.acquire_next_image = &_on_acquire_next_image;
		hooks.is_swapchain_owned = &_on_is_swapchain_owned;
		hooks.get_swapchain_provider_id = &_on_get_swapchain_provider_id;
		hooks.begin_present_tx = &_on_begin_present_tx;
		hooks.end_present_tx = &_on_end_present_tx;
		hooks.before_present = &_on_before_present;
		hooks.queue_present = &_on_queue_present;
		hooks.after_present = &_on_after_present;
		uint64_t gen = 0;
		const bool ok = VulkanUpscaleHooksRegistry::install(hooks, &gen);
		std::lock_guard<std::mutex> lock(config_mutex);
		if (ok) {
			registry_registered = true;
			registered_gen = gen;
		} else {
			attached = false;
		}
	}
#endif
}

void UpscaleVulkanHook::update_config(const Config &p_config) {
	std::lock_guard<std::mutex> lock(config_mutex);
	config = p_config;
}

void UpscaleVulkanHook::detach() {
#ifdef VULKAN_ENABLED
	uint64_t detach_gen = 0;
	{
		std::lock_guard<std::mutex> lock(config_mutex);
		attached = false;
		config = Config();
		detach_gen = _maybe_detach_locked();
	}
	if (detach_gen != 0) {
		VulkanUpscaleHooksRegistry::detach(detach_gen);
	}
#else
	std::lock_guard<std::mutex> lock(config_mutex);
	attached = false;
	config = Config();
#endif
}

bool UpscaleVulkanHook::is_attached() const {
	std::lock_guard<std::mutex> lock(config_mutex);
	return attached;
}

void UpscaleVulkanHook::mark_input_stage(uint64_t p_frame_index) {
	frame_index.store(p_frame_index, std::memory_order_relaxed);
	const Config cfg = _snapshot_config();
	if (cfg.anti_lag_active && cfg.anti_lag != nullptr && cfg.anti_lag->is_available()) {
		cfg.anti_lag->update(AntiLagVk::Mode::ON, AntiLagVk::Stage::INPUT, p_frame_index);
	}
}

void *UpscaleVulkanHook::_on_begin_present_tx(void *p_user_data) {
	UpscaleVulkanHook *self = static_cast<UpscaleVulkanHook *>(p_user_data);
	if (self == nullptr) {
		return nullptr;
	}
	PresentTxState *tx = new PresentTxState();
	tx->cfg = self->_snapshot_config();
	tx->frame_index = self->frame_index.load(std::memory_order_relaxed);
	if (tx->cfg.sl_dlssg_active && tx->cfg.sl_owner_lease_fn != nullptr) {
		tx->sl_lease = tx->cfg.sl_owner_lease_fn(tx->cfg.sl_owner_lease_user_data);
	}
	return tx;
}

void UpscaleVulkanHook::_on_end_present_tx(void *, void *p_tx) {
	delete static_cast<PresentTxState *>(p_tx);
}

bool UpscaleVulkanHook::_on_create_swapchain(
		void *p_user_data,
		void *p_vk_device,
		const void *p_create_info,
		const void *p_allocator,
		uint64_t *r_vk_swapchain,
		int32_t *r_vk_result) {
#ifdef VULKAN_ENABLED
	UpscaleVulkanHook *self = static_cast<UpscaleVulkanHook *>(p_user_data);
	if (self == nullptr || p_vk_device == nullptr || p_create_info == nullptr || r_vk_swapchain == nullptr) {
		return false;
	}
	Config cfg;
	{
		std::lock_guard<std::mutex> lock(self->config_mutex);
		++self->in_flight_creates;
		cfg = self->config;
	}
	auto finish_create = [&]() {
		uint64_t detach_gen = 0;
		{
			std::lock_guard<std::mutex> lock(self->config_mutex);
			if (self->in_flight_creates > 0) {
				--self->in_flight_creates;
			}
			detach_gen = self->_maybe_detach_locked();
		}
		if (detach_gen != 0) {
			VulkanUpscaleHooksRegistry::detach(detach_gen);
		}
	};
	if ((!cfg.fsr_fg_swapchain_active || !_has_complete_fsr_fns(cfg.fsr_swapchain_fns)) && cfg.fsr_fg_setup_fn != nullptr) {
		uint64_t setup_swapchain = 0;
		void *setup_context = nullptr;
		FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK setup_fns = {};
		if (cfg.fsr_fg_setup_fn(cfg.fsr_fg_setup_user_data, p_vk_device, p_create_info, p_allocator, &setup_swapchain, &setup_context, &setup_fns) &&
				setup_swapchain != 0 && setup_context != nullptr && _has_complete_fsr_fns(setup_fns)) {
			SwapchainOwner owner;
			owner.device = p_vk_device;
			owner.allocator = p_allocator;
			owner.ffx_context = setup_context;
			owner.fns = setup_fns;
			self->_record_swapchain_owner(setup_swapchain, owner);
			finish_create();
			*r_vk_swapchain = setup_swapchain;
			if (r_vk_result != nullptr) {
				*r_vk_result = 0;
			}
			return true;
		}
	}
	if (!cfg.fsr_fg_swapchain_active || !_has_complete_fsr_fns(cfg.fsr_swapchain_fns)) {
		finish_create();
		return false;
	}
	VkSwapchainKHR created = VK_NULL_HANDLE;
	const VkResult res = cfg.fsr_swapchain_fns.pOutCreateSwapchainFFXAPI(
			static_cast<VkDevice>(p_vk_device),
			static_cast<const VkSwapchainCreateInfoKHR *>(p_create_info),
			static_cast<const VkAllocationCallbacks *>(p_allocator),
			&created,
			cfg.fsr_fg_swapchain_context);
	if (res != VK_SUCCESS || created == VK_NULL_HANDLE) {
		finish_create();
		return false;
	}
	const uint64_t handle = uint64_t(created);
	SwapchainOwner owner;
	owner.device = p_vk_device;
	owner.allocator = p_allocator;
	owner.ffx_context = cfg.fsr_fg_swapchain_context;
	owner.fns = cfg.fsr_swapchain_fns;
	self->_record_swapchain_owner(handle, owner);
	finish_create();

	*r_vk_swapchain = handle;
	if (r_vk_result != nullptr) {
		*r_vk_result = int32_t(res);
	}
	return true;
#else
	(void)p_user_data;
	(void)p_vk_device;
	(void)p_create_info;
	(void)p_allocator;
	(void)r_vk_swapchain;
	(void)r_vk_result;
	return false;
#endif
}

bool UpscaleVulkanHook::_on_destroy_swapchain(
		void *p_user_data,
		void *p_vk_device,
		uint64_t p_vk_swapchain,
		const void *p_allocator) {
#ifdef VULKAN_ENABLED
	UpscaleVulkanHook *self = static_cast<UpscaleVulkanHook *>(p_user_data);
	if (self == nullptr || p_vk_device == nullptr || p_vk_swapchain == 0) {
		return false;
	}
	SwapchainOwner owner;
	if (!self->_lookup_swapchain_owner(p_vk_swapchain, owner)) {
		return false;
	}
	if (owner.fns.pOutDestroySwapchainFFXAPI == nullptr) {
		return true;
	}
	if (!self->_take_swapchain_owner(p_vk_swapchain, owner)) {
		return false;
	}
	const void *alloc = owner.allocator != nullptr ? owner.allocator : p_allocator;
	owner.fns.pOutDestroySwapchainFFXAPI(
			static_cast<VkDevice>(owner.device != nullptr ? owner.device : p_vk_device),
			VkSwapchainKHR(p_vk_swapchain),
			static_cast<const VkAllocationCallbacks *>(alloc),
			owner.ffx_context);
	uint64_t detach_gen = 0;
	{
		std::lock_guard<std::mutex> lock(self->config_mutex);
		if (self->in_flight_destroys > 0) {
			--self->in_flight_destroys;
		}
		detach_gen = self->_maybe_detach_locked();
	}
	if (detach_gen != 0) {
		VulkanUpscaleHooksRegistry::detach(detach_gen);
	}
	return true;
#else
	(void)p_user_data;
	(void)p_vk_device;
	(void)p_vk_swapchain;
	(void)p_allocator;
	return false;
#endif
}

bool UpscaleVulkanHook::_on_get_swapchain_images(
		void *p_user_data,
		void *p_vk_device,
		uint64_t p_vk_swapchain,
		uint32_t *r_image_count,
		uint64_t *r_vk_images,
		int32_t *r_vk_result) {
#ifdef VULKAN_ENABLED
	UpscaleVulkanHook *self = static_cast<UpscaleVulkanHook *>(p_user_data);
	if (self == nullptr || p_vk_device == nullptr || p_vk_swapchain == 0 || r_image_count == nullptr) {
		return false;
	}
	SwapchainOwner owner;
	if (!self->_lookup_swapchain_owner(p_vk_swapchain, owner)) {
		return false;
	}
	if (owner.fns.pOutGetSwapchainImagesKHR == nullptr) {
		if (r_vk_result != nullptr) {
			*r_vk_result = int32_t(VK_ERROR_INITIALIZATION_FAILED);
		}
		return true;
	}
	const VkResult res = owner.fns.pOutGetSwapchainImagesKHR(
			static_cast<VkDevice>(p_vk_device),
			VkSwapchainKHR(p_vk_swapchain),
			r_image_count,
			reinterpret_cast<VkImage *>(r_vk_images));
	if (r_vk_result != nullptr) {
		*r_vk_result = int32_t(res);
	}
	return true;
#else
	(void)p_user_data;
	(void)p_vk_device;
	(void)p_vk_swapchain;
	(void)r_image_count;
	(void)r_vk_images;
	(void)r_vk_result;
	return false;
#endif
}

bool UpscaleVulkanHook::_on_acquire_next_image(
		void *p_user_data,
		void *p_vk_device,
		uint64_t p_vk_swapchain,
		uint64_t p_timeout,
		uint64_t p_semaphore,
		uint64_t p_fence,
		uint32_t *r_image_index,
		int32_t *r_vk_result) {
#ifdef VULKAN_ENABLED
	UpscaleVulkanHook *self = static_cast<UpscaleVulkanHook *>(p_user_data);
	if (self == nullptr || p_vk_device == nullptr || p_vk_swapchain == 0 || r_image_index == nullptr) {
		return false;
	}
	SwapchainOwner owner;
	if (!self->_lookup_swapchain_owner(p_vk_swapchain, owner)) {
		return false;
	}
	if (owner.fns.pOutAcquireNextImageKHR == nullptr) {
		if (r_vk_result != nullptr) {
			*r_vk_result = int32_t(VK_ERROR_INITIALIZATION_FAILED);
		}
		return true;
	}
	const VkResult res = owner.fns.pOutAcquireNextImageKHR(
			static_cast<VkDevice>(p_vk_device),
			VkSwapchainKHR(p_vk_swapchain),
			p_timeout,
			VkSemaphore(p_semaphore),
			VkFence(p_fence),
			r_image_index);
	if (r_vk_result != nullptr) {
		*r_vk_result = int32_t(res);
	}
	return true;
#else
	(void)p_user_data;
	(void)p_vk_device;
	(void)p_vk_swapchain;
	(void)p_timeout;
	(void)p_semaphore;
	(void)p_fence;
	(void)r_image_index;
	(void)r_vk_result;
	return false;
#endif
}

bool UpscaleVulkanHook::_on_is_swapchain_owned(void *p_user_data, uint64_t p_vk_swapchain) {
	UpscaleVulkanHook *self = static_cast<UpscaleVulkanHook *>(p_user_data);
	if (self == nullptr || p_vk_swapchain == 0) {
		return false;
	}
	SwapchainOwner owner;
	return self->_lookup_swapchain_owner(p_vk_swapchain, owner);
}

uint64_t UpscaleVulkanHook::_on_get_swapchain_provider_id(void *p_user_data, uint64_t p_vk_swapchain) {
	UpscaleVulkanHook *self = static_cast<UpscaleVulkanHook *>(p_user_data);
	if (self == nullptr || p_vk_swapchain == 0) {
		return 0;
	}
	SwapchainOwner owner;
	if (!self->_lookup_swapchain_owner(p_vk_swapchain, owner)) {
		return 0;
	}
	return owner.provider_id;
}

int32_t UpscaleVulkanHook::_on_before_present(
		void *,
		void *p_tx,
		void *p_present_queue,
		const void *p_present_info,
		bool *r_skip_present) {
	if (r_skip_present != nullptr) {
		*r_skip_present = false;
	}
	PresentTxState *tx = static_cast<PresentTxState *>(p_tx);
	if (tx == nullptr) {
		return 0;
	}
	if (tx->cfg.anti_lag_active && tx->cfg.anti_lag != nullptr && tx->cfg.anti_lag->is_available()) {
		tx->cfg.anti_lag->update(AntiLagVk::Mode::ON, AntiLagVk::Stage::PRESENT, tx->frame_index);
	}
	if (tx->cfg.sl_dlssg_active && tx->cfg.sl_hook_present != nullptr && tx->sl_lease != nullptr && p_present_queue != nullptr && p_present_info != nullptr) {
		bool skip = false;
		const int32_t res = tx->cfg.sl_hook_present(p_present_queue, p_present_info, skip);
		if (r_skip_present != nullptr) {
			*r_skip_present = skip;
		}
		return res;
	}
	return 0;
}

bool UpscaleVulkanHook::_on_queue_present(
		void *p_user_data,
		void *,
		void *p_present_queue,
		const void *p_present_info,
		int32_t *r_vk_result) {
#ifdef VULKAN_ENABLED
	UpscaleVulkanHook *self = static_cast<UpscaleVulkanHook *>(p_user_data);
	if (self == nullptr || p_present_queue == nullptr || p_present_info == nullptr) {
		return false;
	}
	const VkPresentInfoKHR *info = static_cast<const VkPresentInfoKHR *>(p_present_info);
	if (info->swapchainCount == 0 || info->pSwapchains == nullptr) {
		return false;
	}

	uint32_t owned_count = 0;
	SwapchainOwner owner;
	bool owner_loaded = false;
	bool mixed_provider = false;
	for (uint32_t i = 0; i < info->swapchainCount; i++) {
		SwapchainOwner item_owner;
		const bool is_owned = self->_lookup_swapchain_owner(uint64_t(info->pSwapchains[i]), item_owner);
		if (is_owned) {
			++owned_count;
			if (!owner_loaded) {
				owner = item_owner;
				owner_loaded = true;
			} else if (owner.ffx_context != item_owner.ffx_context || owner.fns.pOutQueuePresentKHR != item_owner.fns.pOutQueuePresentKHR) {
				mixed_provider = true;
			}
		}
	}
	if (owned_count == 0) {
		return false;
	}
	if (owned_count != info->swapchainCount || mixed_provider || owner.fns.pOutQueuePresentKHR == nullptr) {
		if (r_vk_result != nullptr) {
			*r_vk_result = int32_t(VK_ERROR_INITIALIZATION_FAILED);
		}
		if (info->pResults != nullptr) {
			for (uint32_t i = 0; i < info->swapchainCount; i++) {
				info->pResults[i] = VK_ERROR_INITIALIZATION_FAILED;
			}
		}
		return true;
	}
	const VkResult res = owner.fns.pOutQueuePresentKHR(static_cast<VkQueue>(p_present_queue), info);
	if (r_vk_result != nullptr) {
		*r_vk_result = int32_t(res);
	}
	return true;
#else
	(void)p_user_data;
	(void)p_present_queue;
	(void)p_present_info;
	(void)r_vk_result;
	return false;
#endif
}

void UpscaleVulkanHook::_on_after_present(void *, void *p_tx) {
	PresentTxState *tx = static_cast<PresentTxState *>(p_tx);
	if (tx == nullptr) {
		return;
	}
	if (tx->cfg.sl_dlssg_active && tx->cfg.sl_hook_after_present != nullptr && tx->sl_lease != nullptr) {
		tx->cfg.sl_hook_after_present();
	}
}

} // namespace RendererRD
