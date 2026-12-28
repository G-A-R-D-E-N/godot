/**************************************************************************/
/*  sl_runtime_owner.cpp                                                  */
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

#include "sl_runtime_owner.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/string/print_string.h"

#include <type_traits>

namespace RendererRD {

static constexpr uint32_t SL_OWNER_DEFAULT_APP_ID = 231313132u;
static constexpr const char *SL_OWNER_DEFAULT_PROJ_ID = "a0f57b54-1daf-4934-90ae-c4035c19df04";

static String _read_owner_sl_setting(const char *p_env, const char *p_setting, const String &p_default) {
	if (OS *os = OS::get_singleton(); os != nullptr) {
		const String env = os->get_environment(p_env).strip_edges();
		if (!env.is_empty()) {
			return env;
		}
	}
	if (ProjectSettings *ps = ProjectSettings::get_singleton(); ps != nullptr) {
		const String val = String(ps->get_setting(p_setting, p_default)).strip_edges();
		if (!val.is_empty()) {
			return val;
		}
	}
	return p_default;
}

static void _sl_owner_log_cb(SlUpscaleAbi::LogType p_type, const char *p_msg) {
	if (uint32_t(p_type) >= uint32_t(SlUpscaleAbi::LogType::WARN) && p_msg != nullptr) {
		print_line(vformat("[SL-Owner %d] %s", int(p_type), String::utf8(p_msg).strip_edges()));
	}
}

static void *_default_open_library(void *, String &r_plugin_dir) {
	OS *os = OS::get_singleton();
	if (os == nullptr) {
		return nullptr;
	}
#if defined(WINDOWS_ENABLED)
	const char *lib_name = "sl.interposer.dll";
#else
	const char *lib_name = "libsl.interposer.so";
#endif
	Vector<String> candidates;
	const String env_dir = os->get_environment("GARDEN_STREAMLINE_SDK_DIR");
	if (!env_dir.is_empty()) {
		candidates.push_back(env_dir.path_join(lib_name));
		candidates.push_back(env_dir.path_join("bin").path_join("x64").path_join(lib_name));
	}
	const String exe_dir = os->get_executable_path().get_base_dir();
	if (!exe_dir.is_empty()) {
		candidates.push_back(exe_dir.path_join(lib_name));
	}
	// Only trusted absolute locations; a bare name could load from the working directory.
	for (const String &path : candidates) {
		if (!path.is_absolute_path() || !FileAccess::exists(path)) {
			continue;
		}
		void *handle = nullptr;
		if (os->open_dynamic_library(path, handle) == OK && handle != nullptr) {
			r_plugin_dir = path.get_base_dir();
			return handle;
		}
	}
	return nullptr;
}

static void _default_close_library(void *, void *p_handle) {
	if (p_handle != nullptr && OS::get_singleton() != nullptr) {
		OS::get_singleton()->close_dynamic_library(p_handle);
	}
}

static void *_default_get_symbol(void *, void *p_handle, const char *p_name) {
	if (p_handle == nullptr || p_name == nullptr || OS::get_singleton() == nullptr) {
		return nullptr;
	}
	void *sym = nullptr;
	if (OS::get_singleton()->get_dynamic_library_symbol_handle(p_handle, p_name, sym, true) != OK) {
		return nullptr;
	}
	return sym;
}

SlRuntimeOwner &SlRuntimeOwner::get_singleton() {
	// Immortal singleton avoids static destruction order hazards with engine teardown.
	static SlRuntimeOwner *instance = new SlRuntimeOwner();
	return *instance;
}

Vector<wchar_t> SlRuntimeOwner::string_to_wide_path(const String &p_path) {
	Vector<wchar_t> out;
	if constexpr (sizeof(wchar_t) == 2) {
		const Char16String u16 = p_path.utf16();
		const int64_t len = u16.length();
		out.resize(len + 1);
		for (int64_t i = 0; i < len; i++) {
			out.write[i] = static_cast<wchar_t>(u16.get_data()[i]);
		}
		out.write[len] = L'\0';
	} else {
		const int64_t len = p_path.length();
		const char32_t *ptr = p_path.ptr();
		out.resize(len + 1);
		for (int64_t i = 0; i < len; i++) {
			out.write[i] = static_cast<wchar_t>(ptr[i]);
		}
		out.write[len] = L'\0';
	}
	return out;
}

std::shared_ptr<void> SlRuntimeOwner::acquire_lease_callback(void *p_user_data) {
	SlRuntimeOwner *owner = static_cast<SlRuntimeOwner *>(p_user_data);
	return owner != nullptr ? owner->acquire_lease() : nullptr;
}

SlRuntimeOwner::~SlRuntimeOwner() {
	shutdown();
}

void SlRuntimeOwner::set_flush_idle_callback(FlushIdleFn p_fn, void *p_user_data) {
	std::lock_guard<std::mutex> lock(owner_mutex);
	flush_idle_fn = p_fn;
	flush_idle_user_data = p_user_data;
}

bool SlRuntimeOwner::_resolve_core_symbols_locked() {
	auto load_sym = [&](const char *p_name, auto &r_fn) -> bool {
		if (ops.get_symbol == nullptr) {
			return false;
		}
		void *sym = ops.get_symbol(ops.user_data, dll_handle, p_name);
		if (sym == nullptr) {
			return false;
		}
		r_fn = reinterpret_cast<std::remove_reference_t<decltype(r_fn)>>(sym);
		return true;
	};
	return load_sym("slInit", fn_sl_init) &&
			load_sym("slShutdown", fn_sl_shutdown) &&
			load_sym("slSetVulkanInfo", fn_sl_set_vulkan_info) &&
			load_sym("slIsFeatureSupported", fn_sl_is_feature_supported) &&
			load_sym("slGetFeatureFunction", fn_sl_get_feature_function);
}

bool SlRuntimeOwner::_bind_vulkan_locked(
		void *p_vk_instance,
		void *p_vk_physical_device,
		void *p_vk_device,
		uint32_t p_graphics_queue_family,
		uint32_t p_compute_queue_family) {
	if (p_vk_instance == nullptr || p_vk_physical_device == nullptr || p_vk_device == nullptr || fn_sl_set_vulkan_info == nullptr) {
		return false;
	}
	if (device_bound && bound_vk_device == p_vk_device) {
		return true;
	}
	SlUpscaleAbi::VulkanInfo vk_info;
	vk_info.instance = p_vk_instance;
	vk_info.physicalDevice = p_vk_physical_device;
	vk_info.device = p_vk_device;
	vk_info.graphicsQueueFamily = p_graphics_queue_family;
	vk_info.computeQueueFamily = p_compute_queue_family;
	if (fn_sl_set_vulkan_info(vk_info) != SlUpscaleAbi::Result::eOk) {
		return false;
	}
	device_bound = true;
	bound_vk_device = p_vk_device;
	return true;
}

bool SlRuntimeOwner::ensure_initialized(
		void *p_vk_instance,
		void *p_vk_physical_device,
		void *p_vk_device,
		uint32_t p_graphics_queue_family,
		uint32_t p_compute_queue_family) {
	LoaderOps default_ops;
	default_ops.open_library = &_default_open_library;
	default_ops.close_library = &_default_close_library;
	default_ops.get_symbol = &_default_get_symbol;
	return ensure_initialized_with_ops(default_ops, p_vk_instance, p_vk_physical_device, p_vk_device, p_graphics_queue_family, p_compute_queue_family);
}

bool SlRuntimeOwner::ensure_initialized_with_ops(
		const LoaderOps &p_ops,
		void *p_vk_instance,
		void *p_vk_physical_device,
		void *p_vk_device,
		uint32_t p_graphics_queue_family,
		uint32_t p_compute_queue_family) {
	std::lock_guard<std::mutex> lock(owner_mutex);
	if (shutting_down) {
		return false;
	}
	if (initialized) {
		if (p_vk_instance != nullptr && p_vk_physical_device != nullptr && p_vk_device != nullptr) {
			return _bind_vulkan_locked(p_vk_instance, p_vk_physical_device, p_vk_device, p_graphics_queue_family, p_compute_queue_family);
		}
		return true;
	}
	if (p_ops.open_library == nullptr || p_ops.get_symbol == nullptr) {
		return false;
	}
	ops = p_ops;
	plugin_dir = String();
	dll_handle = ops.open_library(ops.user_data, plugin_dir);
	if (dll_handle == nullptr) {
		ops = LoaderOps();
		return false;
	}
	if (!_resolve_core_symbols_locked()) {
		if (ops.close_library != nullptr) {
			ops.close_library(ops.user_data, dll_handle);
		}
		dll_handle = nullptr;
		plugin_dir = String();
		ops = LoaderOps();
		return false;
	}

	const Vector<wchar_t> dir_wide = string_to_wide_path(plugin_dir);
	const wchar_t *plugin_paths[1] = { dir_wide.ptr() };
	const SlUpscaleAbi::Feature features[] = {
		SlUpscaleAbi::FEATURE_DLSS,
		SlUpscaleAbi::FEATURE_DLSS_RR,
		SlUpscaleAbi::FEATURE_DLSS_G,
		SlUpscaleAbi::FEATURE_DLSS_NR,
		SlUpscaleAbi::FEATURE_REFLEX,
		SlUpscaleAbi::FEATURE_PCL,
	};
	SlUpscaleAbi::Preferences prefs;
	prefs.logLevel = SlUpscaleAbi::LogLevel::DEFAULT;
	prefs.logMessageCallback = &_sl_owner_log_cb;
	prefs.pathsToPlugins = plugin_dir.is_empty() ? nullptr : plugin_paths;
	prefs.numPathsToPlugins = plugin_dir.is_empty() ? 0u : 1u;
	prefs.featuresToLoad = features;
	prefs.numFeaturesToLoad = uint32_t(sizeof(features) / sizeof(features[0]));
	prefs.applicationId = uint32_t(_read_owner_sl_setting("GARDEN_STREAMLINE_APP_ID", "rendering/global_illumination/path_tracing/streamline_application_id", itos(SL_OWNER_DEFAULT_APP_ID)).to_int());
	prefs.engine = SlUpscaleAbi::EngineType::CUSTOM;
	prefs.engineVersion = "1.0.0";
	const CharString project_id = _read_owner_sl_setting("GARDEN_STREAMLINE_PROJECT_ID", "rendering/global_illumination/path_tracing/streamline_project_id", SL_OWNER_DEFAULT_PROJ_ID).utf8();
	prefs.projectId = project_id.get_data();
	prefs.renderAPI = SlUpscaleAbi::RenderAPI::VULKAN;
	prefs.flags = SlUpscaleAbi::PREF_DISABLE_CL_STATE_TRACKING | SlUpscaleAbi::PREF_USE_MANUAL_HOOKING | SlUpscaleAbi::PREF_USE_FRAME_BASED_TAGGING;

	if (fn_sl_init(prefs, SlUpscaleAbi::SDK_VERSION_2_14_16) != SlUpscaleAbi::Result::eOk) {
		if (ops.close_library != nullptr) {
			ops.close_library(ops.user_data, dll_handle);
		}
		dll_handle = nullptr;
		plugin_dir = String();
		ops = LoaderOps();
		fn_sl_init = nullptr;
		fn_sl_shutdown = nullptr;
		fn_sl_set_vulkan_info = nullptr;
		fn_sl_is_feature_supported = nullptr;
		fn_sl_get_feature_function = nullptr;
		return false;
	}
	initialized = true;

	if (p_vk_instance != nullptr && p_vk_physical_device != nullptr && p_vk_device != nullptr) {
		if (!_bind_vulkan_locked(p_vk_instance, p_vk_physical_device, p_vk_device, p_graphics_queue_family, p_compute_queue_family)) {
			// Keep owner initialized? No — roll back cleanly so a future call can retry.
			if (fn_sl_shutdown != nullptr) {
				fn_sl_shutdown();
			}
			if (ops.close_library != nullptr) {
				ops.close_library(ops.user_data, dll_handle);
			}
			dll_handle = nullptr;
			plugin_dir = String();
			ops = LoaderOps();
			initialized = false;
			fn_sl_init = nullptr;
			fn_sl_shutdown = nullptr;
			fn_sl_set_vulkan_info = nullptr;
			fn_sl_is_feature_supported = nullptr;
			fn_sl_get_feature_function = nullptr;
			return false;
		}
	}
	return true;
}

std::shared_ptr<void> SlRuntimeOwner::acquire_lease() {
	std::lock_guard<std::mutex> lock(owner_mutex);
	if (!initialized || shutting_down) {
		return nullptr;
	}
	++active_leases;
	SlRuntimeOwner *self = this;
	return std::shared_ptr<void>(this, [self](void *) {
		std::lock_guard<std::mutex> release_lock(self->owner_mutex);
		if (self->active_leases > 0) {
			--self->active_leases;
		}
		if (self->active_leases == 0) {
			self->lease_cv.notify_all();
		}
	});
}

bool SlRuntimeOwner::is_initialized() const {
	std::lock_guard<std::mutex> lock(owner_mutex);
	return initialized && !shutting_down;
}

bool SlRuntimeOwner::is_device_bound() const {
	std::lock_guard<std::mutex> lock(owner_mutex);
	return device_bound && !shutting_down;
}

bool SlRuntimeOwner::is_shutting_down() const {
	std::lock_guard<std::mutex> lock(owner_mutex);
	return shutting_down;
}

void *SlRuntimeOwner::get_library_handle() const {
	std::lock_guard<std::mutex> lock(owner_mutex);
	return (!shutting_down && initialized) ? dll_handle : nullptr;
}

void *SlRuntimeOwner::get_symbol(const char *p_name) const {
	std::lock_guard<std::mutex> lock(owner_mutex);
	if (shutting_down || !initialized || dll_handle == nullptr || ops.get_symbol == nullptr || p_name == nullptr) {
		return nullptr;
	}
	return ops.get_symbol(ops.user_data, dll_handle, p_name);
}

SlUpscaleAbi::Result SlRuntimeOwner::get_feature_function(SlUpscaleAbi::Feature p_feature, const char *p_name, void *&r_fn) const {
	r_fn = nullptr;
	std::lock_guard<std::mutex> lock(owner_mutex);
	if (shutting_down || !initialized || fn_sl_get_feature_function == nullptr || p_name == nullptr) {
		return SlUpscaleAbi::Result::eErrorNotInitialized;
	}
	return fn_sl_get_feature_function(p_feature, p_name, r_fn);
}

bool SlRuntimeOwner::is_feature_supported(SlUpscaleAbi::Feature p_feature, void *p_vk_physical_device) const {
	std::lock_guard<std::mutex> lock(owner_mutex);
	if (shutting_down || !initialized || fn_sl_is_feature_supported == nullptr || p_vk_physical_device == nullptr) {
		return false;
	}
	SlUpscaleAbi::AdapterInfo adapter;
	adapter.vkPhysicalDevice = p_vk_physical_device;
	return fn_sl_is_feature_supported(p_feature, adapter) == SlUpscaleAbi::Result::eOk;
}

String SlRuntimeOwner::get_plugin_dir() const {
	std::lock_guard<std::mutex> lock(owner_mutex);
	return plugin_dir;
}

void SlRuntimeOwner::shutdown() {
	FlushIdleFn idle_fn = nullptr;
	void *idle_user = nullptr;
	SlUpscaleAbi::SlShutdownFn sl_shutdown_fn = nullptr;
	LoaderOps close_ops;
	void *handle_to_close = nullptr;
	bool was_initialized = false;
	bool was_device_bound = false;

	{
		std::unique_lock<std::mutex> lock(owner_mutex);
		if (shutting_down) {
			return;
		}
		shutting_down = true;
		lease_cv.wait(lock, [this]() { return active_leases == 0; });

		was_initialized = initialized;
		was_device_bound = device_bound;
		idle_fn = flush_idle_fn;
		idle_user = flush_idle_user_data;
		sl_shutdown_fn = fn_sl_shutdown;
		close_ops = ops;
		handle_to_close = dll_handle;

		initialized = false;
		device_bound = false;
		bound_vk_device = nullptr;
		dll_handle = nullptr;
		plugin_dir = String();
		ops = LoaderOps();
		fn_sl_init = nullptr;
		fn_sl_shutdown = nullptr;
		fn_sl_set_vulkan_info = nullptr;
		fn_sl_is_feature_supported = nullptr;
		fn_sl_get_feature_function = nullptr;
	}

	// Execute GPU flush and library teardown outside owner_mutex.
	if (was_device_bound && idle_fn != nullptr) {
		idle_fn(idle_user);
	}
	if (was_initialized && sl_shutdown_fn != nullptr) {
		sl_shutdown_fn();
	}
	if (handle_to_close != nullptr && close_ops.close_library != nullptr) {
		close_ops.close_library(close_ops.user_data, handle_to_close);
	}

	{
		std::lock_guard<std::mutex> lock(owner_mutex);
		shutting_down = false;
	}
}

} // namespace RendererRD
