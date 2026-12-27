/**************************************************************************/
/*  test_upscale_vulkan_hook.h                                            */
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

#include "GardenCore/rendering/upscaling/sl_runtime_owner.h"
#include "GardenCore/rendering/upscaling/upscale_runtime.h"
#include "GardenCore/rendering/upscaling/upscale_vulkan_hook.h"

#ifdef VULKAN_ENABLED
#include "drivers/vulkan/vulkan_upscale_hooks.h"
#endif

#include "tests/test_macros.h"

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

namespace TestUpscaleVulkanHook {

using namespace RendererRD;

struct FakeSlState {
	int open_count = 0;
	int close_count = 0;
	int init_count = 0;
	int shutdown_count = 0;
	int set_vk_count = 0;
	bool vk_should_fail = false;
	bool feature_supported = true;
};

static FakeSlState *g_fake_sl = nullptr;

static SlUpscaleAbi::Result _fake_sl_init(const SlUpscaleAbi::Preferences &, uint64_t p_ver) {
	if (g_fake_sl == nullptr || p_ver != SlUpscaleAbi::SDK_VERSION_2_14_16) {
		return SlUpscaleAbi::Result::eErrorInvalidState;
	}
	++g_fake_sl->init_count;
	return SlUpscaleAbi::Result::eOk;
}

static SlUpscaleAbi::Result _fake_sl_shutdown() {
	if (g_fake_sl != nullptr) {
		++g_fake_sl->shutdown_count;
	}
	return SlUpscaleAbi::Result::eOk;
}

static SlUpscaleAbi::Result _fake_sl_set_vulkan_info(const SlUpscaleAbi::VulkanInfo &) {
	if (g_fake_sl == nullptr || g_fake_sl->vk_should_fail) {
		return SlUpscaleAbi::Result::eErrorVulkanAPI;
	}
	++g_fake_sl->set_vk_count;
	return SlUpscaleAbi::Result::eOk;
}

static SlUpscaleAbi::Result _fake_sl_is_feature_supported(SlUpscaleAbi::Feature, const SlUpscaleAbi::AdapterInfo &) {
	return (g_fake_sl != nullptr && g_fake_sl->feature_supported) ? SlUpscaleAbi::Result::eOk : SlUpscaleAbi::Result::eErrorFeatureNotSupported;
}

static SlUpscaleAbi::Result _fake_sl_get_feature_function(SlUpscaleAbi::Feature, const char *, void *&r_fn) {
	r_fn = reinterpret_cast<void *>(0x1234);
	return SlUpscaleAbi::Result::eOk;
}

static void *_fake_open_lib(void *p_user, String &r_plugin_dir) {
	FakeSlState *st = static_cast<FakeSlState *>(p_user);
	++st->open_count;
	r_plugin_dir = "/fake/sl";
	return reinterpret_cast<void *>(0xBEEF);
}

static void _fake_close_lib(void *p_user, void *) {
	FakeSlState *st = static_cast<FakeSlState *>(p_user);
	++st->close_count;
}

static void *_fake_get_sym(void *, void *, const char *p_name) {
	if (p_name == nullptr) {
		return nullptr;
	}
	if (std::strcmp(p_name, "slInit") == 0) {
		return reinterpret_cast<void *>(&_fake_sl_init);
	}
	if (std::strcmp(p_name, "slShutdown") == 0) {
		return reinterpret_cast<void *>(&_fake_sl_shutdown);
	}
	if (std::strcmp(p_name, "slSetVulkanInfo") == 0) {
		return reinterpret_cast<void *>(&_fake_sl_set_vulkan_info);
	}
	if (std::strcmp(p_name, "slIsFeatureSupported") == 0) {
		return reinterpret_cast<void *>(&_fake_sl_is_feature_supported);
	}
	if (std::strcmp(p_name, "slGetFeatureFunction") == 0) {
		return reinterpret_cast<void *>(&_fake_sl_get_feature_function);
	}
	return nullptr;
}

static SlRuntimeOwner::LoaderOps _make_fake_ops(FakeSlState *p_state) {
	g_fake_sl = p_state;
	SlRuntimeOwner::LoaderOps ops;
	ops.user_data = p_state;
	ops.open_library = &_fake_open_lib;
	ops.close_library = &_fake_close_lib;
	ops.get_symbol = &_fake_get_sym;
	return ops;
}

#ifdef VULKAN_ENABLED
struct FakeFgCapture {
	int create_count = 0;
	int destroy_count = 0;
	int lease_count = 0;
	int lease_active = 0;
	void *last_destroy_ctx = nullptr;
	const VkAllocationCallbacks *last_destroy_alloc = nullptr;
	VkSwapchainKHR next_handle = VkSwapchainKHR(0xABC0123400000042ULL);
	VkResult acquire_result = VK_SUCCESS;
	int32_t sl_present_result = int32_t(VK_SUCCESS);
};

static FakeFgCapture *g_fg_cap = nullptr;

static std::shared_ptr<void> _fake_lease_fn(void *p_user) {
	FakeFgCapture *c = static_cast<FakeFgCapture *>(p_user);
	++c->lease_count;
	++c->lease_active;
	return std::shared_ptr<void>(c, [](void *p) {
		--static_cast<FakeFgCapture *>(p)->lease_active;
	});
}

static VkResult _fake_fg_create(VkDevice, const VkSwapchainCreateInfoKHR *, const VkAllocationCallbacks *, VkSwapchainKHR *r_sc, void *) {
	++g_fg_cap->create_count;
	*r_sc = g_fg_cap->next_handle;
	return VK_SUCCESS;
}

static VkResult _fake_fg_create_fail(VkDevice, const VkSwapchainCreateInfoKHR *, const VkAllocationCallbacks *, VkSwapchainKHR *, void *) {
	++g_fg_cap->create_count;
	return VK_ERROR_INITIALIZATION_FAILED;
}

static void _fake_fg_destroy(VkDevice, VkSwapchainKHR, const VkAllocationCallbacks *p_alloc, void *p_ctx) {
	++g_fg_cap->destroy_count;
	g_fg_cap->last_destroy_alloc = p_alloc;
	g_fg_cap->last_destroy_ctx = p_ctx;
}

static VKAPI_ATTR VkResult VKAPI_CALL _fake_fg_get_images(VkDevice, VkSwapchainKHR, uint32_t *r_count, VkImage *) {
	if (r_count != nullptr) {
		*r_count = 3;
	}
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL _fake_fg_acquire(VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence, uint32_t *r_idx) {
	if (g_fg_cap->acquire_result != VK_SUCCESS) {
		return g_fg_cap->acquire_result;
	}
	if (r_idx != nullptr) {
		*r_idx = 2;
	}
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL _fake_fg_queue_present(VkQueue, const VkPresentInfoKHR *) {
	return VK_SUCCESS;
}

static VKAPI_ATTR VkResult VKAPI_CALL _fake_fg_queue_present_alt(VkQueue, const VkPresentInfoKHR *) {
	return VK_SUCCESS;
}

static int32_t _fake_sl_present(void *, const void *, bool &r_skip) {
	r_skip = true;
	return g_fg_cap->sl_present_result;
}

static int32_t _fake_sl_after_present() {
	return 0;
}

TEST_CASE("[Upscaling] VulkanUpscaleHooksRegistry deferred reentrant detach and transaction drain") {
	VulkanUpscaleHooksRegistry::detach();
	CHECK(!VulkanUpscaleHooksRegistry::is_installed());

	int dummy = 1;
	bool skip = false;
	std::mutex m;
	std::condition_variable cv;
	bool detach_entered = false;
	bool detach_done = false;

	VulkanUpscaleHooks hooks;
	hooks.before_present = [](void *, void *, void *, const void *, bool *r_skip) -> int32_t {
		VulkanUpscaleHooksRegistry::detach();
		if (r_skip != nullptr) {
			*r_skip = true;
		}
		return int32_t(VK_ERROR_OUT_OF_DATE_KHR);
	};
	VulkanUpscaleHooksRegistry::install(hooks);

	{
		VulkanUpscaleHooksRegistry::PresentTransaction tx;
		CHECK(tx.before_present(&dummy, &dummy, &skip) == int32_t(VK_ERROR_OUT_OF_DATE_KHR));
		CHECK(skip);
		// Reentrant detach marks draining until outermost transaction exits.
		CHECK(!VulkanUpscaleHooksRegistry::is_installed());
		CHECK(VulkanUpscaleHooksRegistry::is_draining());
		CHECK(!VulkanUpscaleHooksRegistry::install(hooks));
	}
	CHECK(!VulkanUpscaleHooksRegistry::is_installed());
	CHECK(!VulkanUpscaleHooksRegistry::is_draining());

	VulkanUpscaleHooksRegistry::install(hooks);
	std::thread detacher;
	{
		VulkanUpscaleHooksRegistry::PresentTransaction tx;
		detacher = std::thread([&]() {
			{
				std::lock_guard<std::mutex> lk(m);
				detach_entered = true;
			}
			cv.notify_all();
			VulkanUpscaleHooksRegistry::detach();
			{
				std::lock_guard<std::mutex> lk(m);
				detach_done = true;
			}
			cv.notify_all();
		});
		std::unique_lock<std::mutex> lk(m);
		cv.wait(lk, [&]() { return detach_entered; });
		CHECK(!detach_done);
	}
	detacher.join();
	CHECK(detach_done);
	CHECK(!VulkanUpscaleHooksRegistry::is_installed());
}

TEST_CASE("[Upscaling] UpscaleVulkanHook lease continuity, ownership retention, and mixed batch") {
	FakeFgCapture cap;
	g_fg_cap = &cap;

	int fake_ctx = 99;
	VkAllocationCallbacks fake_alloc = {};
	UpscaleVulkanHook hook;
	UpscaleVulkanHook::Config cfg;
	cfg.sl_hook_present = &_fake_sl_present;
	cfg.sl_hook_after_present = &_fake_sl_after_present;
	cfg.sl_owner_lease_fn = &_fake_lease_fn;
	cfg.sl_owner_lease_user_data = &cap;
	cfg.sl_dlssg_active = true;
	cfg.fsr_fg_swapchain_active = true;
	cfg.fsr_fg_swapchain_context = &fake_ctx;
	cfg.fsr_swapchain_fns.pOutCreateSwapchainFFXAPI = &_fake_fg_create;
	cfg.fsr_swapchain_fns.pOutDestroySwapchainFFXAPI = &_fake_fg_destroy;
	cfg.fsr_swapchain_fns.pOutGetSwapchainImagesKHR = &_fake_fg_get_images;
	cfg.fsr_swapchain_fns.pOutAcquireNextImageKHR = &_fake_fg_acquire;
	cfg.fsr_swapchain_fns.pOutQueuePresentKHR = &_fake_fg_queue_present;

	hook.attach(cfg);
	int dummy_dev = 1;
	uint64_t sc = 0;
	int32_t res = -99;
	uint32_t img_count = 0;
	uint32_t img_idx = 0;

	CHECK(VulkanUpscaleHooksRegistry::try_create_swapchain(&dummy_dev, &dummy_dev, &fake_alloc, &sc, &res));
	CHECK(hook.get_owned_swapchain_count() == 1);

	// Owned swapchain remains Handled even on VK_ERROR_OUT_OF_DATE_KHR.
	cap.acquire_result = VK_ERROR_OUT_OF_DATE_KHR;
	CHECK(VulkanUpscaleHooksRegistry::try_acquire_next_image(&dummy_dev, sc, 0, 0, 0, &img_idx, &res));
	CHECK(res == int32_t(VK_ERROR_OUT_OF_DATE_KHR));
	CHECK(!VulkanUpscaleHooksRegistry::try_get_swapchain_images(&dummy_dev, 0x1111ULL, &img_count, nullptr, &res));

	// Single lease spans full PresentTransaction.
	cap.sl_present_result = int32_t(VK_ERROR_OUT_OF_DATE_KHR);
	bool skip = false;
	{
		VulkanUpscaleHooksRegistry::PresentTransaction tx;
		CHECK(cap.lease_count == 1);
		CHECK(cap.lease_active == 1);
		CHECK(tx.before_present(&dummy_dev, &dummy_dev, &skip) == int32_t(VK_ERROR_OUT_OF_DATE_KHR));
		CHECK(skip);
		tx.after_present();
		CHECK(cap.lease_active == 1);
	}
	CHECK(cap.lease_active == 0);

	// Owners sharing ffx_context with distinct pOutQueuePresentKHR get distinct provider IDs.
	const uint64_t sc_pid_a = VulkanUpscaleHooksRegistry::get_swapchain_provider_id(sc);
	CHECK(sc_pid_a != 0);
	CHECK(VulkanUpscaleHooksRegistry::get_swapchain_provider_id(0x1111ULL) == 0);
	UpscaleVulkanHook::Config alt_cfg = cfg;
	alt_cfg.fsr_swapchain_fns.pOutQueuePresentKHR = &_fake_fg_queue_present_alt;
	hook.update_config(alt_cfg);
	cap.next_handle = VkSwapchainKHR(0xABC0123400000043ULL);
	uint64_t sc_alt = 0;
	CHECK(VulkanUpscaleHooksRegistry::try_create_swapchain(&dummy_dev, &dummy_dev, &fake_alloc, &sc_alt, &res));
	CHECK(VulkanUpscaleHooksRegistry::get_swapchain_provider_id(sc_alt) != sc_pid_a);
	CHECK(VulkanUpscaleHooksRegistry::try_destroy_swapchain(&dummy_dev, sc_alt, nullptr));
	hook.update_config(cfg);
	VkSemaphore wait_sem = VkSemaphore(0x5555ULL);
	VkSwapchainKHR batch[2] = { VkSwapchainKHR(sc), VkSwapchainKHR(0x1111ULL) };
	VkResult batch_results[2] = { VK_SUCCESS, VK_SUCCESS };
	VkPresentInfoKHR pi = {};
	pi.waitSemaphoreCount = 1;
	pi.pWaitSemaphores = &wait_sem;
	pi.swapchainCount = 2;
	pi.pSwapchains = batch;
	pi.pResults = batch_results;
	{
		VulkanUpscaleHooksRegistry::PresentTransaction tx;
		CHECK(tx.try_queue_present(&dummy_dev, &pi, &res));
		CHECK(res == int32_t(VK_ERROR_INITIALIZATION_FAILED));
		CHECK(batch_results[0] == VK_ERROR_INITIALIZATION_FAILED);
		CHECK(batch_results[1] == VK_ERROR_INITIALIZATION_FAILED);
	}

	// Ownership and registry routing are retained across detach() until the last owned swapchain is destroyed.
	hook.detach();
	CHECK(!hook.is_attached());
	CHECK(hook.get_owned_swapchain_count() == 1);
	CHECK(VulkanUpscaleHooksRegistry::is_installed());
	CHECK(VulkanUpscaleHooksRegistry::is_swapchain_owned(sc));
	const int destroys_before = cap.destroy_count;
	CHECK(VulkanUpscaleHooksRegistry::try_destroy_swapchain(&dummy_dev, sc, nullptr));
	CHECK(cap.destroy_count == destroys_before + 1);
	CHECK(cap.last_destroy_alloc == &fake_alloc);
	CHECK(cap.last_destroy_ctx == &fake_ctx);
	CHECK(hook.get_owned_swapchain_count() == 0);
	CHECK(!VulkanUpscaleHooksRegistry::is_installed());

	hook.attach(cfg);
	cfg.fsr_swapchain_fns.pOutCreateSwapchainFFXAPI = &_fake_fg_create_fail;
	hook.update_config(cfg);
	CHECK(!VulkanUpscaleHooksRegistry::try_create_swapchain(&dummy_dev, &dummy_dev, &fake_alloc, &sc, &res));
	CHECK(hook.get_owned_swapchain_count() == 0);

	hook.detach();
	g_fg_cap = nullptr;
}
#endif // VULKAN_ENABLED

TEST_CASE("[Upscaling] SlRuntimeOwner synchronized lease drain and rollback") {
	FakeSlState st;
	SlRuntimeOwner owner;
	int dummy = 1;
	SlRuntimeOwner::LoaderOps ops = _make_fake_ops(&st);

	CHECK(owner.ensure_initialized_with_ops(ops, &dummy, &dummy, &dummy, 0, 0));
	CHECK(owner.is_initialized());
	CHECK(owner.is_device_bound());

	std::shared_ptr<void> lease = owner.acquire_lease();
	CHECK(bool(lease));
	std::mutex m;
	std::condition_variable cv;
	bool entered = false;
	bool done = false;
	std::thread killer([&]() {
		{
			std::lock_guard<std::mutex> lk(m);
			entered = true;
		}
		cv.notify_all();
		owner.shutdown();
		{
			std::lock_guard<std::mutex> lk(m);
			done = true;
		}
		cv.notify_all();
	});
	{
		std::unique_lock<std::mutex> lk(m);
		cv.wait(lk, [&]() { return entered; });
		CHECK(!done);
	}
	lease.reset();
	killer.join();
	CHECK(done);
	CHECK(!owner.acquire_lease());
	CHECK(st.shutdown_count == 1);
	CHECK(st.close_count == 1);

	// Rollback test when Vulkan bind fails.
	FakeSlState fail_st;
	fail_st.vk_should_fail = true;
	SlRuntimeOwner fail_owner;
	SlRuntimeOwner::LoaderOps fail_ops = _make_fake_ops(&fail_st);
	CHECK(!fail_owner.ensure_initialized_with_ops(fail_ops, &dummy, &dummy, &dummy, 0, 0));
	CHECK(!fail_owner.is_initialized());
	CHECK(fail_st.init_count == 1);
	CHECK(fail_st.shutdown_count == 1);
	CHECK(fail_st.close_count == 1);
	g_fake_sl = nullptr;
}

TEST_CASE("[Upscaling] UpscaleRuntime honest inactive fallback and all-off handling") {
	UpscaleRuntime rt;
	GardenUpscaling::UpscaleRuntimeProbes empty_probes;
	rt.set_adapter_and_probes_for_test(0x10DEu, 0x2B85u, "NVIDIA GeForce RTX 5090", empty_probes);

	Dictionary off_req;
	const Dictionary off_res = rt.set_config_dict(off_req);
	CHECK(bool(off_res["configured"]) == true);
	CHECK(bool(off_res["active"]) == false);
	CHECK(bool(off_res["fallback_applied"]) == false);

	Dictionary req;
	req["upscaler"] = "dlss_4_5";
	req["frame_gen"] = "dlss_fg";
	req["frame_gen_multiplier"] = 99;
	req["neural_rendering"] = true;
	req["sharpness"] = 5.0;
	const Dictionary applied = rt.set_config_dict(req);
	CHECK(bool(applied["active"]) == false);
	CHECK(bool(applied["fallback_applied"]) == true);
	CHECK(String(applied["upscaler"]) == "none");
	CHECK(String(applied["frame_gen"]) == "none");
	CHECK(bool(applied["neural_rendering"]) == false);
	CHECK(double(applied["sharpness"]) <= 1.0);
}

} // namespace TestUpscaleVulkanHook
