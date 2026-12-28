/**************************************************************************/
/*  sl_runtime_owner.h                                                    */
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

#include "sl_upscale_abi.h"

#include "core/string/ustring.h"
#include "core/templates/vector.h"

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>

namespace RendererRD {

// Single process-wide owner for sl.interposer.dll / libsl.interposer.so.
// Consumers acquire an RAII lease before calling Streamline entry points.
// shutdown() rejects new leases, drains active leases, flushes GPU idle,
// calls slShutdown(), and closes the dynamic library exactly once.
class SlRuntimeOwner {
public:
	using FlushIdleFn = void (*)(void *p_user_data);

	// Injectable loader ops for deterministic unit tests.
	struct LoaderOps {
		void *user_data = nullptr;
		void *(*open_library)(void *p_user_data, String &r_plugin_dir) = nullptr;
		void (*close_library)(void *p_user_data, void *p_handle) = nullptr;
		void *(*get_symbol)(void *p_user_data, void *p_handle, const char *p_name) = nullptr;
	};

	static SlRuntimeOwner &get_singleton();

	static Vector<wchar_t> string_to_wide_path(const String &p_path);
	static std::shared_ptr<void> acquire_lease_callback(void *p_user_data);

	SlRuntimeOwner() = default;
	~SlRuntimeOwner();

	SlRuntimeOwner(const SlRuntimeOwner &) = delete;
	SlRuntimeOwner &operator=(const SlRuntimeOwner &) = delete;
	SlRuntimeOwner(SlRuntimeOwner &&) = delete;
	SlRuntimeOwner &operator=(SlRuntimeOwner &&) = delete;

	void set_flush_idle_callback(FlushIdleFn p_fn, void *p_user_data);

	bool ensure_initialized(
			void *p_vk_instance,
			void *p_vk_physical_device,
			void *p_vk_device,
			uint32_t p_graphics_queue_family,
			uint32_t p_compute_queue_family);

	bool ensure_initialized_with_ops(
			const LoaderOps &p_ops,
			void *p_vk_instance,
			void *p_vk_physical_device,
			void *p_vk_device,
			uint32_t p_graphics_queue_family,
			uint32_t p_compute_queue_family);

	// Returns an RAII keep-alive lease, or nullptr if uninitialized or shutting down.
	std::shared_ptr<void> acquire_lease();

	bool is_initialized() const;
	bool is_device_bound() const;
	bool is_shutting_down() const;
	void *get_library_handle() const;
	void *get_symbol(const char *p_name) const;
	SlUpscaleAbi::Result get_feature_function(SlUpscaleAbi::Feature p_feature, const char *p_name, void *&r_fn) const;
	bool is_feature_supported(SlUpscaleAbi::Feature p_feature, void *p_vk_physical_device) const;
	String get_plugin_dir() const;

	void shutdown();

private:
	bool _resolve_core_symbols_locked();
	bool _bind_vulkan_locked(
			void *p_vk_instance,
			void *p_vk_physical_device,
			void *p_vk_device,
			uint32_t p_graphics_queue_family,
			uint32_t p_compute_queue_family);

	mutable std::mutex owner_mutex;
	std::condition_variable lease_cv;
	uint32_t active_leases = 0;
	bool shutting_down = false;

	LoaderOps ops;
	void *dll_handle = nullptr;
	String plugin_dir;
	bool initialized = false;
	bool device_bound = false;
	void *bound_vk_device = nullptr;

	FlushIdleFn flush_idle_fn = nullptr;
	void *flush_idle_user_data = nullptr;

	SlUpscaleAbi::SlInitFn fn_sl_init = nullptr;
	SlUpscaleAbi::SlShutdownFn fn_sl_shutdown = nullptr;
	SlUpscaleAbi::SlSetVulkanInfoFn fn_sl_set_vulkan_info = nullptr;
	SlUpscaleAbi::SlIsFeatureSupportedFn fn_sl_is_feature_supported = nullptr;
	SlUpscaleAbi::SlGetFeatureFunctionFn fn_sl_get_feature_function = nullptr;
};

} // namespace RendererRD
