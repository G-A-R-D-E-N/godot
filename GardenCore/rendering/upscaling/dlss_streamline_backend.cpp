/**************************************************************************/
/*  dlss_streamline_backend.cpp                                           */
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

#include "dlss_streamline_backend.h"

#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "core/templates/vector.h"

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace RendererRD {

static constexpr uint32_t SL_DEFAULT_APP_ID = 231313132u;
static constexpr const char *SL_DEFAULT_PROJ_ID = "a0f57b54-1daf-4934-90ae-c4035c19df04";
static constexpr const char *SL_NR_PENDING_REASON = "DLSS 5 Neural Rendering dispatch is not yet wired.";

static std::mutex s_sl_owner_mutex;
static bool s_sl_process_initialized = false;
static bool s_sl_external_owner = false;

static bool _matrix_is_finite(const SlUpscaleAbi::Float4x4 &p_m) {
	for (int r = 0; r < 4; r++) {
		const SlUpscaleAbi::Float4 &row = p_m.row[r];
		if (!std::isfinite(row.x) || !std::isfinite(row.y) || !std::isfinite(row.z) || !std::isfinite(row.w)) {
			return false;
		}
		if (row.x == SlUpscaleAbi::INVALID_FLOAT || row.y == SlUpscaleAbi::INVALID_FLOAT ||
				row.z == SlUpscaleAbi::INVALID_FLOAT || row.w == SlUpscaleAbi::INVALID_FLOAT) {
			return false;
		}
	}
	return true;
}

static Vector<wchar_t> _string_to_wide_path(const String &p_path) {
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

static String _read_sl_setting(const char *p_env, const char *p_setting, const String &p_default) {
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

static void _sl_upscale_log_cb(SlUpscaleAbi::LogType p_type, const char *p_msg) {
	if (uint32_t(p_type) >= uint32_t(SlUpscaleAbi::LogType::WARN) && p_msg != nullptr) {
		print_line(vformat("[SL-Upscale %d] %s", int(p_type), String::utf8(p_msg).strip_edges()));
	}
}

static void _collect_sl_candidates(Vector<String> &r_candidates) {
	OS *os = OS::get_singleton();
	if (os == nullptr) {
		return;
	}
#if defined(WINDOWS_ENABLED)
	const char *lib_name = "sl.interposer.dll";
#else
	const char *lib_name = "libsl.interposer.so";
#endif
	const String env_dir = os->get_environment("GARDEN_STREAMLINE_SDK_DIR");
	if (!env_dir.is_empty()) {
		r_candidates.push_back(env_dir.path_join(lib_name));
		r_candidates.push_back(env_dir.path_join("bin").path_join("x64").path_join(lib_name));
	}
	const String exe_dir = os->get_executable_path().get_base_dir();
	if (!exe_dir.is_empty()) {
		r_candidates.push_back(exe_dir.path_join(lib_name));
	}
}

static void _reset_sl_probes(GardenUpscaling::UpscaleRuntimeProbes &r_probes) {
	r_probes.has_streamline_interposer = false;
	r_probes.has_dlss_sr = false;
	r_probes.has_dlss_rr = false;
	r_probes.has_dlss_fg = false;
	r_probes.has_dlss_nr = false;
	r_probes.has_reflex = false;
	r_probes.sl_dlssg_max_frames_to_generate = 0;
	r_probes.sl_dlssg_dynamic_mfg = false;
}

DlssStreamlineBackend::~DlssStreamlineBackend() {
	shutdown();
}

bool DlssStreamlineBackend::_check_gen_locked(uint64_t p_expected_gen) const {
	return p_expected_gen != 0 && p_expected_gen == lifecycle_gen;
}

uint64_t DlssStreamlineBackend::get_lifecycle_generation() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return lifecycle_gen;
}

std::shared_ptr<void> DlssStreamlineBackend::_acquire_owner_lease_locked() const {
	if (owns_sl_lifetime) {
		static const std::shared_ptr<void> kSelfOwned = std::make_shared<int>(1);
		return kSelfOwned;
	}
	if (owner_lease_fn == nullptr) {
		return nullptr;
	}
	return owner_lease_fn(owner_lease_user_data);
}

bool DlssStreamlineBackend::is_pre_device_initialized() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return initialized;
}

bool DlssStreamlineBackend::is_initialized() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return initialized && device_bound && _acquire_owner_lease_locked() != nullptr;
}

void DlssStreamlineBackend::set_external_owner(bool p_external) {
	std::lock_guard<std::mutex> lock(s_sl_owner_mutex);
	s_sl_external_owner = p_external;
}

void DlssStreamlineBackend::set_flush_idle_callback(FlushIdleFn p_fn, void *p_user_data) {
	std::lock_guard<std::mutex> lock(state_mutex);
	flush_idle_fn = p_fn;
	flush_idle_user_data = p_user_data;
}

SlUpscaleAbi::SlHookVkPresentFn DlssStreamlineBackend::get_hook_vk_present() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return fn_hook_vk_present;
}

SlUpscaleAbi::SlHookVkAfterPresentFn DlssStreamlineBackend::get_hook_vk_after_present() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return fn_hook_vk_after_present;
}

SlUpscaleAbi::SlDLSSGGetStateFn DlssStreamlineBackend::get_dlssg_state_fn() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return fn_dlssg_get_state;
}

bool DlssStreamlineBackend::is_dlss_nr_active() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return active_dlss_nr;
}

const char *DlssStreamlineBackend::get_dlss_nr_status_reason() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return dlss_nr_status_reason;
}

GardenUpscaling::UpscaleRuntimeProbes DlssStreamlineBackend::get_runtime_probes() const {
	std::lock_guard<std::mutex> lock(state_mutex);
	return runtime_probes;
}

SlUpscaleAbi::DLSSMode DlssStreamlineBackend::to_sl_dlss_mode(GardenUpscaling::UpscaleQuality p_quality) {
	switch (p_quality) {
		case GardenUpscaling::UpscaleQuality::NativeAA:
			return SlUpscaleAbi::DLSSMode::DLAA;
		case GardenUpscaling::UpscaleQuality::Quality:
			return SlUpscaleAbi::DLSSMode::MAX_QUALITY;
		case GardenUpscaling::UpscaleQuality::Balanced:
			return SlUpscaleAbi::DLSSMode::BALANCED;
		case GardenUpscaling::UpscaleQuality::Performance:
			return SlUpscaleAbi::DLSSMode::MAX_PERFORMANCE;
		case GardenUpscaling::UpscaleQuality::UltraPerformance:
			return SlUpscaleAbi::DLSSMode::ULTRA_PERFORMANCE;
		default:
			return SlUpscaleAbi::DLSSMode::MAX_QUALITY;
	}
}

SlUpscaleAbi::DLSSDPreset DlssStreamlineBackend::to_sl_dlssd_preset(GardenUpscaling::DlssRrPresetKind p_preset) {
	switch (p_preset) {
		case GardenUpscaling::DlssRrPresetKind::PresetD:
			return SlUpscaleAbi::DLSSDPreset::PRESET_D;
		case GardenUpscaling::DlssRrPresetKind::PresetE:
			return SlUpscaleAbi::DLSSDPreset::PRESET_E;
		case GardenUpscaling::DlssRrPresetKind::PresetF:
			return SlUpscaleAbi::DLSSDPreset::PRESET_F;
		case GardenUpscaling::DlssRrPresetKind::Default:
		default:
			return SlUpscaleAbi::DLSSDPreset::DEFAULT;
	}
}

bool DlssStreamlineBackend::_load_library() {
	if (dll_handle != nullptr) {
		return true;
	}
	if (load_attempted) {
		return false;
	}
	load_attempted = true;

	OS *os = OS::get_singleton();
	if (os == nullptr) {
		return false;
	}
	Vector<String> candidates;
	_collect_sl_candidates(candidates);
	for (const String &path : candidates) {
		if (!path.is_absolute_path() || !FileAccess::exists(path)) {
			continue;
		}
		if (os->open_dynamic_library(path, dll_handle) == OK && dll_handle != nullptr) {
			plugin_dir = path.get_base_dir();
			owns_library_handle = true;
			break;
		}
		dll_handle = nullptr;
	}
	if (dll_handle == nullptr) {
		return false;
	}
	if (!_resolve_core_symbols()) {
		os->close_dynamic_library(dll_handle);
		dll_handle = nullptr;
		owns_library_handle = false;
		return false;
	}
	return true;
}

bool DlssStreamlineBackend::_resolve_core_symbols() {
	OS *os = OS::get_singleton();
	auto load_sym = [&](const char *p_name, auto &r_fn) -> bool {
		void *sym = nullptr;
		if (os->get_dynamic_library_symbol_handle(dll_handle, p_name, sym, true) != OK || sym == nullptr) {
			return false;
		}
		r_fn = reinterpret_cast<std::remove_reference_t<decltype(r_fn)>>(sym);
		return true;
	};
	const bool core_ok =
			load_sym("slInit", fn_sl_init) &&
			load_sym("slShutdown", fn_sl_shutdown) &&
			load_sym("slSetVulkanInfo", fn_sl_set_vulkan_info) &&
			load_sym("slIsFeatureSupported", fn_sl_is_feature_supported) &&
			load_sym("slGetNewFrameToken", fn_sl_get_new_frame_token) &&
			load_sym("slSetConstants", fn_sl_set_constants) &&
			load_sym("slSetTagForFrame", fn_sl_set_tag_for_frame) &&
			load_sym("slEvaluateFeature", fn_sl_evaluate_feature) &&
			load_sym("slGetFeatureFunction", fn_sl_get_feature_function);
	if (core_ok) {
		void *free_ptr = nullptr;
		if (os->get_dynamic_library_symbol_handle(dll_handle, "slFreeResources", free_ptr, true) == OK && free_ptr != nullptr) {
			fn_sl_free_resources = reinterpret_cast<SlUpscaleAbi::SlFreeResourcesFn>(free_ptr);
		}
	}
	return core_ok;
}

void DlssStreamlineBackend::_resolve_feature_functions() {
	auto load_feat_fn = [&](SlUpscaleAbi::Feature p_feat, const char *p_name, auto &r_fn) {
		void *ptr = nullptr;
		if (fn_sl_get_feature_function(p_feat, p_name, ptr) == SlUpscaleAbi::Result::eOk && ptr != nullptr) {
			r_fn = reinterpret_cast<std::remove_reference_t<decltype(r_fn)>>(ptr);
		}
	};
	if (runtime_probes.has_dlss_sr) {
		load_feat_fn(SlUpscaleAbi::FEATURE_DLSS, "slDLSSGetOptimalSettings", fn_dlss_get_optimal_settings);
		load_feat_fn(SlUpscaleAbi::FEATURE_DLSS, "slDLSSSetOptions", fn_dlss_set_options);
		if (fn_dlss_set_options == nullptr) {
			runtime_probes.has_dlss_sr = false;
		}
	}
	if (runtime_probes.has_dlss_rr) {
		load_feat_fn(SlUpscaleAbi::FEATURE_DLSS_RR, "slDLSSDSetOptions", fn_dlssd_set_options);
		if (fn_dlssd_set_options == nullptr) {
			runtime_probes.has_dlss_rr = false;
		}
	}
	if (runtime_probes.has_dlss_fg) {
		load_feat_fn(SlUpscaleAbi::FEATURE_DLSS_G, "slDLSSGGetState", fn_dlssg_get_state);
		load_feat_fn(SlUpscaleAbi::FEATURE_DLSS_G, "slDLSSGSetOptions", fn_dlssg_set_options);
		if (fn_dlssg_set_options == nullptr || fn_dlssg_get_state == nullptr) {
			runtime_probes.has_dlss_fg = false;
		}
	}
	if (runtime_probes.has_reflex) {
		load_feat_fn(SlUpscaleAbi::FEATURE_REFLEX, "slReflexGetState", fn_reflex_get_state);
		load_feat_fn(SlUpscaleAbi::FEATURE_REFLEX, "slReflexSleep", fn_reflex_sleep);
		load_feat_fn(SlUpscaleAbi::FEATURE_REFLEX, "slReflexSetOptions", fn_reflex_set_options);
		if (fn_reflex_set_options == nullptr) {
			runtime_probes.has_reflex = false;
		}
	}
	load_feat_fn(SlUpscaleAbi::FEATURE_PCL, "slPCLSetMarker", fn_pcl_set_marker);
	load_feat_fn(SlUpscaleAbi::FEATURE_COMMON, "slHookVkPresent", fn_hook_vk_present);
	load_feat_fn(SlUpscaleAbi::FEATURE_COMMON, "slHookVkAfterPresent", fn_hook_vk_after_present);
}

void DlssStreamlineBackend::_probe_loaded_features(void *p_vk_physical_device, GardenUpscaling::UpscaleRuntimeProbes &r_probes) {
	SlUpscaleAbi::AdapterInfo adapter;
	adapter.vkPhysicalDevice = p_vk_physical_device;
	r_probes.has_dlss_sr = (fn_sl_is_feature_supported(SlUpscaleAbi::FEATURE_DLSS, adapter) == SlUpscaleAbi::Result::eOk);
	r_probes.has_dlss_rr = (fn_sl_is_feature_supported(SlUpscaleAbi::FEATURE_DLSS_RR, adapter) == SlUpscaleAbi::Result::eOk);
	r_probes.has_dlss_fg = (fn_sl_is_feature_supported(SlUpscaleAbi::FEATURE_DLSS_G, adapter) == SlUpscaleAbi::Result::eOk);
	r_probes.has_dlss_nr = (fn_sl_is_feature_supported(SlUpscaleAbi::FEATURE_DLSS_NR, adapter) == SlUpscaleAbi::Result::eOk);
	r_probes.has_reflex = (fn_sl_is_feature_supported(SlUpscaleAbi::FEATURE_REFLEX, adapter) == SlUpscaleAbi::Result::eOk);
	r_probes.sl_dlssg_max_frames_to_generate = 0;
	r_probes.sl_dlssg_dynamic_mfg = false;
}

bool DlssStreamlineBackend::probe_runtime_capabilities(void *p_vk_physical_device, GardenUpscaling::UpscaleRuntimeProbes &r_probes) {
	_reset_sl_probes(r_probes);

	{
		std::lock_guard<std::mutex> owner_lock(s_sl_owner_mutex);
		if (s_sl_external_owner || s_sl_process_initialized) {
			return false;
		}
		s_sl_process_initialized = true;
	}

	DlssStreamlineBackend temp;
	if (!temp._load_library()) {
		std::lock_guard<std::mutex> owner_lock(s_sl_owner_mutex);
		s_sl_process_initialized = false;
		return false;
	}
	r_probes.has_streamline_interposer = true;

	const Vector<wchar_t> dir_wide = _string_to_wide_path(temp.plugin_dir);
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
	prefs.logLevel = SlUpscaleAbi::LogLevel::OFF;
	prefs.pathsToPlugins = temp.plugin_dir.is_empty() ? nullptr : plugin_paths;
	prefs.numPathsToPlugins = temp.plugin_dir.is_empty() ? 0u : 1u;
	prefs.featuresToLoad = features;
	prefs.numFeaturesToLoad = uint32_t(sizeof(features) / sizeof(features[0]));
	prefs.applicationId = uint32_t(_read_sl_setting("GARDEN_STREAMLINE_APP_ID", "rendering/global_illumination/path_tracing/streamline_application_id", itos(SL_DEFAULT_APP_ID)).to_int());
	prefs.engine = SlUpscaleAbi::EngineType::CUSTOM;
	prefs.engineVersion = "1.0.0";
	const CharString project_id = _read_sl_setting("GARDEN_STREAMLINE_PROJECT_ID", "rendering/global_illumination/path_tracing/streamline_project_id", SL_DEFAULT_PROJ_ID).utf8();
	prefs.projectId = project_id.get_data();
	prefs.renderAPI = SlUpscaleAbi::RenderAPI::VULKAN;
	prefs.flags = SlUpscaleAbi::PREF_DISABLE_CL_STATE_TRACKING | SlUpscaleAbi::PREF_USE_MANUAL_HOOKING | SlUpscaleAbi::PREF_USE_FRAME_BASED_TAGGING;

	const bool init_ok = (temp.fn_sl_init(prefs, SlUpscaleAbi::SDK_VERSION_2_14_16) == SlUpscaleAbi::Result::eOk);
	if (init_ok) {
		temp.initialized = true;
		temp.owns_sl_lifetime = true;
		temp._probe_loaded_features(p_vk_physical_device, r_probes);
	}
	temp.shutdown();
	if (!init_ok) {
		std::lock_guard<std::mutex> owner_lock(s_sl_owner_mutex);
		s_sl_process_initialized = false;
	}
	return init_ok;
}

bool DlssStreamlineBackend::attach_initialized(
		void *p_dll_handle,
		const UpscaleVulkanHandles &p_vk,
		const GardenUpscaling::UpscaleCapabilities &p_caps,
		OwnerLeaseFn p_owner_lease_fn,
		void *p_owner_lease_user_data) {
	std::lock_guard<std::mutex> lock(state_mutex);
	_shutdown_locked();
	if (p_dll_handle == nullptr || p_vk.vk_physical_device == nullptr || p_vk.vk_device == nullptr || p_owner_lease_fn == nullptr) {
		return false;
	}
	std::shared_ptr<void> lease = p_owner_lease_fn(p_owner_lease_user_data);
	if (lease == nullptr) {
		return false;
	}
	dll_handle = p_dll_handle;
	load_attempted = true;
	owns_library_handle = false;
	owns_sl_lifetime = false;
	owner_lease_fn = p_owner_lease_fn;
	owner_lease_user_data = p_owner_lease_user_data;
	if (!_resolve_core_symbols()) {
		_shutdown_locked();
		return false;
	}
	initialized = true;
	device_bound = true;
	max_hw_dlss_mfg_frames = p_caps.hw_dlss_mfg_3x_4x ? 3u : (p_caps.hw_dlss_fg_2x ? 1u : 0u);
	has_explicit_caps_ceiling = (p_caps.max_dlss_mfg_frames > 0u);
	explicit_caps_ceiling = std::min(p_caps.max_dlss_mfg_frames, max_hw_dlss_mfg_frames);
	caps_max_dlss_mfg_frames = 0;
	runtime_probes.has_streamline_interposer = true;
	_probe_loaded_features(p_vk.vk_physical_device, runtime_probes);
	_resolve_feature_functions();

	if (fn_dlssg_get_state != nullptr) {
		SlUpscaleAbi::DLSSGState state;
		SlUpscaleAbi::DLSSGOptions query_opts;
		if (fn_dlssg_get_state(SlUpscaleAbi::ViewportHandle(viewport_id), state, &query_opts) == SlUpscaleAbi::Result::eOk) {
			runtime_probes.sl_dlssg_max_frames_to_generate = std::min(state.numFramesToGenerateMax, 3u);
			runtime_probes.sl_dlssg_dynamic_mfg = (state.bIsDynamicMFGSupported == SlUpscaleAbi::Boolean::eTrue);
			const uint32_t ceiling = has_explicit_caps_ceiling ? explicit_caps_ceiling : max_hw_dlss_mfg_frames;
			caps_max_dlss_mfg_frames = std::min(runtime_probes.sl_dlssg_max_frames_to_generate, ceiling);
		}
	}
	++lifecycle_gen;
	return true;
}

// Caller must hold state_mutex and have already called _shutdown_locked().
bool DlssStreamlineBackend::_init_pre_device_locked(const GardenUpscaling::UpscaleCapabilities &p_caps) {
	{
		std::lock_guard<std::mutex> owner_lock(s_sl_owner_mutex);
		if (s_sl_external_owner || s_sl_process_initialized) {
			return false;
		}
		s_sl_process_initialized = true;
	}
	if (!_load_library()) {
		std::lock_guard<std::mutex> owner_lock(s_sl_owner_mutex);
		s_sl_process_initialized = false;
		return false;
	}
	runtime_probes.has_streamline_interposer = true;
	max_hw_dlss_mfg_frames = p_caps.hw_dlss_mfg_3x_4x ? 3u : (p_caps.hw_dlss_fg_2x ? 1u : 0u);
	has_explicit_caps_ceiling = (p_caps.max_dlss_mfg_frames > 0u);
	explicit_caps_ceiling = std::min(p_caps.max_dlss_mfg_frames, max_hw_dlss_mfg_frames);
	caps_max_dlss_mfg_frames = 0;

	const Vector<wchar_t> dir_wide = _string_to_wide_path(plugin_dir);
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
	prefs.logMessageCallback = &_sl_upscale_log_cb;
	prefs.pathsToPlugins = plugin_dir.is_empty() ? nullptr : plugin_paths;
	prefs.numPathsToPlugins = plugin_dir.is_empty() ? 0u : 1u;
	prefs.featuresToLoad = features;
	prefs.numFeaturesToLoad = uint32_t(sizeof(features) / sizeof(features[0]));
	prefs.applicationId = uint32_t(_read_sl_setting("GARDEN_STREAMLINE_APP_ID", "rendering/global_illumination/path_tracing/streamline_application_id", itos(SL_DEFAULT_APP_ID)).to_int());
	prefs.engine = SlUpscaleAbi::EngineType::CUSTOM;
	prefs.engineVersion = "1.0.0";
	const CharString project_id = _read_sl_setting("GARDEN_STREAMLINE_PROJECT_ID", "rendering/global_illumination/path_tracing/streamline_project_id", SL_DEFAULT_PROJ_ID).utf8();
	prefs.projectId = project_id.get_data();
	prefs.renderAPI = SlUpscaleAbi::RenderAPI::VULKAN;
	prefs.flags = SlUpscaleAbi::PREF_DISABLE_CL_STATE_TRACKING | SlUpscaleAbi::PREF_USE_MANUAL_HOOKING | SlUpscaleAbi::PREF_USE_FRAME_BASED_TAGGING;

	if (fn_sl_init(prefs, SlUpscaleAbi::SDK_VERSION_2_14_16) != SlUpscaleAbi::Result::eOk) {
		_shutdown_locked();
		std::lock_guard<std::mutex> owner_lock(s_sl_owner_mutex);
		s_sl_process_initialized = false;
		return false;
	}
	initialized = true;
	device_bound = false;
	owns_sl_lifetime = true;
	++lifecycle_gen;
	return true;
}

bool DlssStreamlineBackend::_bind_vulkan_device_locked(const UpscaleVulkanHandles &p_vk, const GardenUpscaling::UpscaleCapabilities &p_caps) {
	if (!initialized || !owns_sl_lifetime || device_bound) {
		return false;
	}
	if (p_vk.vk_instance == nullptr || p_vk.vk_physical_device == nullptr || p_vk.vk_device == nullptr) {
		return false;
	}
	max_hw_dlss_mfg_frames = p_caps.hw_dlss_mfg_3x_4x ? 3u : (p_caps.hw_dlss_fg_2x ? 1u : 0u);
	has_explicit_caps_ceiling = (p_caps.max_dlss_mfg_frames > 0u);
	explicit_caps_ceiling = std::min(p_caps.max_dlss_mfg_frames, max_hw_dlss_mfg_frames);
	caps_max_dlss_mfg_frames = 0;

	_probe_loaded_features(p_vk.vk_physical_device, runtime_probes);

	SlUpscaleAbi::VulkanInfo vk_info;
	vk_info.instance = p_vk.vk_instance;
	vk_info.physicalDevice = p_vk.vk_physical_device;
	vk_info.device = p_vk.vk_device;
	vk_info.graphicsQueueFamily = p_vk.graphics_queue_family;
	vk_info.computeQueueFamily = p_vk.compute_queue_family;
	if (fn_sl_set_vulkan_info(vk_info) != SlUpscaleAbi::Result::eOk) {
		_shutdown_locked();
		return false;
	}
	device_bound = true;

	_resolve_feature_functions();

	if (fn_dlssg_get_state != nullptr) {
		SlUpscaleAbi::DLSSGState state;
		SlUpscaleAbi::DLSSGOptions query_opts;
		if (fn_dlssg_get_state(SlUpscaleAbi::ViewportHandle(viewport_id), state, &query_opts) == SlUpscaleAbi::Result::eOk) {
			runtime_probes.sl_dlssg_max_frames_to_generate = std::min(state.numFramesToGenerateMax, 3u);
			runtime_probes.sl_dlssg_dynamic_mfg = (state.bIsDynamicMFGSupported == SlUpscaleAbi::Boolean::eTrue);
			const uint32_t ceiling = has_explicit_caps_ceiling ? explicit_caps_ceiling : max_hw_dlss_mfg_frames;
			caps_max_dlss_mfg_frames = std::min(runtime_probes.sl_dlssg_max_frames_to_generate, ceiling);
		}
	}
	++lifecycle_gen;
	return true;
}

bool DlssStreamlineBackend::init_pre_device(const GardenUpscaling::UpscaleCapabilities &p_caps) {
	std::lock_guard<std::mutex> lock(state_mutex);
	_shutdown_locked();
	return _init_pre_device_locked(p_caps);
}

bool DlssStreamlineBackend::bind_vulkan_device(const UpscaleVulkanHandles &p_vk, const GardenUpscaling::UpscaleCapabilities &p_caps) {
	std::lock_guard<std::mutex> lock(state_mutex);
	return _bind_vulkan_device_locked(p_vk, p_caps);
}

bool DlssStreamlineBackend::initialize(const UpscaleVulkanHandles &p_vk, const GardenUpscaling::UpscaleCapabilities &p_caps) {
	std::lock_guard<std::mutex> lock(state_mutex);
	_shutdown_locked();
	if (p_vk.vk_instance == nullptr || p_vk.vk_physical_device == nullptr || p_vk.vk_device == nullptr) {
		return false;
	}
	return _init_pre_device_locked(p_caps) && _bind_vulkan_device_locked(p_vk, p_caps);
}

void DlssStreamlineBackend::_shutdown_locked() {
	++lifecycle_gen;
	if (initialized && device_bound && flush_idle_fn != nullptr) {
		flush_idle_fn(flush_idle_user_data);
	}
	if (initialized && fn_sl_free_resources != nullptr && device_bound) {
		std::shared_ptr<void> lease = _acquire_owner_lease_locked();
		if (lease != nullptr) {
			const SlUpscaleAbi::ViewportHandle vp(viewport_id);
			fn_sl_free_resources(SlUpscaleAbi::FEATURE_DLSS, vp);
			fn_sl_free_resources(SlUpscaleAbi::FEATURE_DLSS_RR, vp);
			fn_sl_free_resources(SlUpscaleAbi::FEATURE_DLSS_G, vp);
		}
	}
	const bool release_sl = owns_sl_lifetime && initialized && fn_sl_shutdown != nullptr;
	if (release_sl) {
		fn_sl_shutdown();
		std::lock_guard<std::mutex> owner_lock(s_sl_owner_mutex);
		s_sl_process_initialized = false;
	}
	if (owns_library_handle && dll_handle != nullptr && OS::get_singleton() != nullptr) {
		OS::get_singleton()->close_dynamic_library(dll_handle);
	}
	dll_handle = nullptr;
	initialized = false;
	device_bound = false;
	owns_library_handle = false;
	owns_sl_lifetime = false;
	load_attempted = false;
	active_dlss_sr = false;
	active_dlss_rr = false;
	active_dlss_g = false;
	active_reflex = false;
	active_dlss_nr = false;
	dlss_nr_status_reason = "";
	owner_lease_fn = nullptr;
	owner_lease_user_data = nullptr;
	has_explicit_caps_ceiling = false;
	explicit_caps_ceiling = 0;
	caps_max_dlss_mfg_frames = 0;
	fn_sl_init = nullptr;
	fn_sl_shutdown = nullptr;
	fn_sl_set_vulkan_info = nullptr;
	fn_sl_is_feature_supported = nullptr;
	fn_sl_get_new_frame_token = nullptr;
	fn_sl_set_constants = nullptr;
	fn_sl_set_tag_for_frame = nullptr;
	fn_sl_evaluate_feature = nullptr;
	fn_sl_get_feature_function = nullptr;
	fn_sl_free_resources = nullptr;
	fn_dlss_get_optimal_settings = nullptr;
	fn_dlss_set_options = nullptr;
	fn_dlssd_set_options = nullptr;
	fn_dlssg_get_state = nullptr;
	fn_dlssg_set_options = nullptr;
	fn_reflex_get_state = nullptr;
	fn_reflex_sleep = nullptr;
	fn_reflex_set_options = nullptr;
	fn_pcl_set_marker = nullptr;
	fn_hook_vk_present = nullptr;
	fn_hook_vk_after_present = nullptr;
	_reset_sl_probes(runtime_probes);
}

void DlssStreamlineBackend::shutdown() {
	std::lock_guard<std::mutex> lock(state_mutex);
	_shutdown_locked();
}

bool DlssStreamlineBackend::_apply_dlss_rr_options_locked(
		bool p_enable,
		GardenUpscaling::UpscaleQuality p_quality,
		GardenUpscaling::DlssRrPresetKind p_preset,
		uint32_t p_output_width,
		uint32_t p_output_height,
		const SlUpscaleAbi::Float4x4 *p_world_to_camera_view,
		const SlUpscaleAbi::Float4x4 *p_camera_view_to_world) {
	std::shared_ptr<void> lease = _acquire_owner_lease_locked();
	if (!initialized || !device_bound || lease == nullptr || fn_dlssd_set_options == nullptr) {
		return false;
	}
	if (p_enable) {
		if (p_world_to_camera_view == nullptr || p_camera_view_to_world == nullptr) {
			return false;
		}
		if (!_matrix_is_finite(*p_world_to_camera_view) || !_matrix_is_finite(*p_camera_view_to_world)) {
			return false;
		}
	}
	SlUpscaleAbi::DLSSDOptions rr_opts;
	rr_opts.mode = p_enable ? to_sl_dlss_mode(p_quality) : SlUpscaleAbi::DLSSMode::OFF;
	rr_opts.outputWidth = p_output_width;
	rr_opts.outputHeight = p_output_height;
	rr_opts.colorBuffersHDR = SlUpscaleAbi::Boolean::eTrue;
	rr_opts.normalRoughnessMode = SlUpscaleAbi::DLSSDNormalRoughnessMode::UNPACKED;
	if (p_enable) {
		rr_opts.worldToCameraView = *p_world_to_camera_view;
		rr_opts.cameraViewToWorld = *p_camera_view_to_world;
	}
	const SlUpscaleAbi::DLSSDPreset preset = to_sl_dlssd_preset(p_preset);
	rr_opts.dlaaPreset = preset;
	rr_opts.qualityPreset = preset;
	rr_opts.balancedPreset = preset;
	rr_opts.performancePreset = preset;
	rr_opts.ultraPerformancePreset = preset;
	rr_opts.ultraQualityPreset = preset;
	const bool rr_ok = fn_dlssd_set_options(SlUpscaleAbi::ViewportHandle(viewport_id), rr_opts) == SlUpscaleAbi::Result::eOk;
	if (rr_ok) {
		active_dlss_rr = p_enable;
	}
	return rr_ok;
}

bool DlssStreamlineBackend::apply_dlss_rr_options(
		bool p_enable,
		GardenUpscaling::UpscaleQuality p_quality,
		GardenUpscaling::DlssRrPresetKind p_preset,
		uint32_t p_output_width,
		uint32_t p_output_height,
		const SlUpscaleAbi::Float4x4 *p_world_to_camera_view,
		const SlUpscaleAbi::Float4x4 *p_camera_view_to_world) {
	std::lock_guard<std::mutex> lock(state_mutex);
	return _apply_dlss_rr_options_locked(p_enable, p_quality, p_preset, p_output_width, p_output_height, p_world_to_camera_view, p_camera_view_to_world);
}

bool DlssStreamlineBackend::_apply_config_locked(
		const GardenUpscaling::UpscaleResolvedConfig &p_config,
		uint32_t p_output_width,
		uint32_t p_output_height,
		const SlUpscaleAbi::Float4x4 *p_world_to_camera_view,
		const SlUpscaleAbi::Float4x4 *p_camera_view_to_world) {
	std::shared_ptr<void> lease = _acquire_owner_lease_locked();
	if (!initialized || !device_bound || lease == nullptr) {
		return false;
	}
	const SlUpscaleAbi::ViewportHandle vp(viewport_id);
	bool ok = true;

	if (p_config.neural_rendering) {
		if (!runtime_probes.has_dlss_nr) {
			dlss_nr_status_reason = "DLSS 5 Neural Rendering is not supported on the active adapter.";
			active_dlss_nr = false;
			ok = false;
		} else {
			dlss_nr_status_reason = "";
			active_dlss_nr = true;
		}
	} else {
		if (active_dlss_nr && fn_sl_free_resources != nullptr) {
			fn_sl_free_resources(SlUpscaleAbi::FEATURE_DLSS_NR, vp);
		}
		active_dlss_nr = false;
		dlss_nr_status_reason = "";
	}

	const bool fg_requested = (p_config.frame_gen == GardenUpscaling::FrameGenTech::DlssFg);
	const bool reflex_requested = (p_config.low_latency == GardenUpscaling::LowLatencyTech::NvidiaReflex ||
			p_config.low_latency == GardenUpscaling::LowLatencyTech::NvidiaReflexBoost ||
			fg_requested);
	bool reflex_ok = false;
	if (fn_reflex_set_options != nullptr) {
		SlUpscaleAbi::ReflexOptions r_opts;
		if (p_config.low_latency == GardenUpscaling::LowLatencyTech::NvidiaReflexBoost) {
			r_opts.mode = SlUpscaleAbi::ReflexMode::REFLEX_MODE_LOW_LATENCY_WITH_BOOST;
		} else if (reflex_requested) {
			r_opts.mode = SlUpscaleAbi::ReflexMode::REFLEX_MODE_LOW_LATENCY;
		} else {
			r_opts.mode = SlUpscaleAbi::ReflexMode::REFLEX_MODE_OFF;
		}
		reflex_ok = (fn_reflex_set_options(r_opts) == SlUpscaleAbi::Result::eOk);
		if (reflex_ok) {
			active_reflex = reflex_requested;
		} else if (reflex_requested || active_reflex) {
			ok = false;
		}
	} else if (reflex_requested || active_reflex) {
		ok = false;
	}

	const bool sr_requested = (p_config.upscaler == GardenUpscaling::UpscalerTech::Dlss45);
	if (fn_dlss_set_options != nullptr) {
		SlUpscaleAbi::DLSSOptions d_opts;
		d_opts.mode = sr_requested ? to_sl_dlss_mode(p_config.quality) : SlUpscaleAbi::DLSSMode::OFF;
		d_opts.outputWidth = p_output_width;
		d_opts.outputHeight = p_output_height;
		d_opts.colorBuffersHDR = SlUpscaleAbi::Boolean::eTrue;
		d_opts.dlaaPreset = SlUpscaleAbi::DLSSPreset::PRESET_K;
		d_opts.qualityPreset = SlUpscaleAbi::DLSSPreset::PRESET_K;
		d_opts.balancedPreset = SlUpscaleAbi::DLSSPreset::PRESET_K;
		d_opts.performancePreset = SlUpscaleAbi::DLSSPreset::PRESET_M;
		d_opts.ultraPerformancePreset = SlUpscaleAbi::DLSSPreset::PRESET_L;
		const bool sr_ok = (fn_dlss_set_options(vp, d_opts) == SlUpscaleAbi::Result::eOk);
		if (sr_ok) {
			active_dlss_sr = sr_requested;
		} else if (sr_requested || active_dlss_sr) {
			ok = false;
		}
	} else if (sr_requested || active_dlss_sr) {
		ok = false;
	}

	if (p_config.ray_reconstruction) {
		const bool rr_ok = _apply_dlss_rr_options_locked(true, p_config.quality, p_config.dlss_rr_preset, p_output_width, p_output_height, p_world_to_camera_view, p_camera_view_to_world);
		ok = rr_ok && ok;
	} else if (active_dlss_rr) {
		const bool rr_off_ok = _apply_dlss_rr_options_locked(false, p_config.quality, p_config.dlss_rr_preset, p_output_width, p_output_height, nullptr, nullptr);
		ok = rr_off_ok && ok;
	}

	if (fn_dlssg_set_options != nullptr) {
		SlUpscaleAbi::DLSSGOptions g_opts;
		uint32_t queried_max = 0;
		if (fn_dlssg_get_state != nullptr) {
			SlUpscaleAbi::DLSSGState state;
			SlUpscaleAbi::DLSSGOptions query_opts;
			if (fn_dlssg_get_state(vp, state, &query_opts) == SlUpscaleAbi::Result::eOk) {
				queried_max = std::min(state.numFramesToGenerateMax, 3u);
				runtime_probes.sl_dlssg_max_frames_to_generate = queried_max;
				runtime_probes.sl_dlssg_dynamic_mfg = (state.bIsDynamicMFGSupported == SlUpscaleAbi::Boolean::eTrue);
				const uint32_t ceiling = has_explicit_caps_ceiling ? explicit_caps_ceiling : max_hw_dlss_mfg_frames;
				caps_max_dlss_mfg_frames = std::min(queried_max, ceiling);
			}
		}
		const uint32_t effective_max = std::min(caps_max_dlss_mfg_frames, queried_max);
		if (fg_requested && reflex_ok && effective_max >= 1u) {
			const uint32_t requested_frames = (p_config.frame_gen_multiplier > 1u) ? (p_config.frame_gen_multiplier - 1u) : 1u;
			g_opts.numFramesToGenerate = std::min(requested_frames, effective_max);
			const bool allow_dynamic = p_config.frame_gen_dynamic && runtime_probes.sl_dlssg_dynamic_mfg && effective_max >= 2u;
			g_opts.mode = allow_dynamic ? SlUpscaleAbi::DLSSGMode::DYNAMIC : SlUpscaleAbi::DLSSGMode::ON;
			g_opts.colorWidth = p_output_width;
			g_opts.colorHeight = p_output_height;
			const bool g_ok = (fn_dlssg_set_options(vp, g_opts) == SlUpscaleAbi::Result::eOk);
			if (g_ok) {
				active_dlss_g = true;
			} else {
				ok = false;
			}
		} else {
			g_opts.mode = SlUpscaleAbi::DLSSGMode::OFF;
			g_opts.numFramesToGenerate = 1;
			const bool g_off_ok = (fn_dlssg_set_options(vp, g_opts) == SlUpscaleAbi::Result::eOk);
			if (g_off_ok) {
				active_dlss_g = false;
			} else if (active_dlss_g) {
				ok = false;
			}
			if (fg_requested) {
				ok = false;
			}
		}
	} else if (fg_requested || active_dlss_g) {
		ok = false;
	}

	return ok;
}

bool DlssStreamlineBackend::apply_config(const GardenUpscaling::UpscaleResolvedConfig &p_config, uint32_t p_output_width, uint32_t p_output_height) {
	return apply_config_with_rr_matrices(p_config, p_output_width, p_output_height, nullptr, nullptr);
}

bool DlssStreamlineBackend::apply_config_with_rr_matrices(
		const GardenUpscaling::UpscaleResolvedConfig &p_config,
		uint32_t p_output_width,
		uint32_t p_output_height,
		const SlUpscaleAbi::Float4x4 *p_world_to_camera_view,
		const SlUpscaleAbi::Float4x4 *p_camera_view_to_world) {
	std::lock_guard<std::mutex> lock(state_mutex);
	return _apply_config_locked(p_config, p_output_width, p_output_height, p_world_to_camera_view, p_camera_view_to_world);
}

bool DlssStreamlineBackend::set_constants(const SlUpscaleAbi::Constants &p_constants, uint32_t p_frame_index, uint64_t p_expected_gen) {
	std::lock_guard<std::mutex> lock(state_mutex);
	std::shared_ptr<void> lease = _acquire_owner_lease_locked();
	if (!initialized || !device_bound || !_check_gen_locked(p_expected_gen) || lease == nullptr || fn_sl_set_constants == nullptr || fn_sl_get_new_frame_token == nullptr) {
		return false;
	}
	SlUpscaleAbi::FrameToken *token = nullptr;
	if (fn_sl_get_new_frame_token(token, &p_frame_index) != SlUpscaleAbi::Result::eOk || token == nullptr) {
		return false;
	}
	return fn_sl_set_constants(p_constants, *token, SlUpscaleAbi::ViewportHandle(viewport_id)) == SlUpscaleAbi::Result::eOk;
}

bool DlssStreamlineBackend::evaluate_feature(
		SlUpscaleAbi::Feature p_feature,
		uint32_t p_frame_index,
		const SlUpscaleAbi::ResourceTag *p_tags,
		uint32_t p_num_tags,
		void *p_vk_cmd_buffer,
		uint64_t p_expected_gen) {
	std::lock_guard<std::mutex> lock(state_mutex);
	std::shared_ptr<void> lease = _acquire_owner_lease_locked();
	if (!initialized || !device_bound || !_check_gen_locked(p_expected_gen) || lease == nullptr || fn_sl_evaluate_feature == nullptr || fn_sl_get_new_frame_token == nullptr || p_vk_cmd_buffer == nullptr) {
		return false;
	}
	SlUpscaleAbi::FrameToken *token = nullptr;
	if (fn_sl_get_new_frame_token(token, &p_frame_index) != SlUpscaleAbi::Result::eOk || token == nullptr) {
		return false;
	}
	const SlUpscaleAbi::ViewportHandle vp(viewport_id);
	if (p_tags != nullptr && p_num_tags > 0 && fn_sl_set_tag_for_frame != nullptr) {
		if (fn_sl_set_tag_for_frame(*token, vp, p_tags, p_num_tags, p_vk_cmd_buffer) != SlUpscaleAbi::Result::eOk) {
			return false;
		}
	}
	const SlUpscaleAbi::BaseStructure *inputs[1] = { &vp };
	const SlUpscaleAbi::Result res = fn_sl_evaluate_feature(p_feature, *token, inputs, 1, p_vk_cmd_buffer);
	return res == SlUpscaleAbi::Result::eOk || res == SlUpscaleAbi::Result::eWarnOutOfVRAM;
}

bool DlssStreamlineBackend::query_optimal_render_size(
		GardenUpscaling::UpscaleQuality p_quality,
		uint32_t p_output_width,
		uint32_t p_output_height,
		uint32_t &r_render_width,
		uint32_t &r_render_height) const {
	std::lock_guard<std::mutex> lock(state_mutex);
	std::shared_ptr<void> lease = _acquire_owner_lease_locked();
	if (!initialized || !device_bound || lease == nullptr || fn_dlss_get_optimal_settings == nullptr) {
		return false;
	}
	SlUpscaleAbi::DLSSOptions opts;
	opts.mode = to_sl_dlss_mode(p_quality);
	opts.outputWidth = p_output_width;
	opts.outputHeight = p_output_height;
	SlUpscaleAbi::DLSSOptimalSettings settings;
	if (fn_dlss_get_optimal_settings(opts, settings) != SlUpscaleAbi::Result::eOk) {
		return false;
	}
	r_render_width = settings.optimalRenderWidth;
	r_render_height = settings.optimalRenderHeight;
	return r_render_width > 0 && r_render_height > 0;
}

bool DlssStreamlineBackend::reflex_sleep(uint32_t p_frame_index, uint64_t p_expected_gen) {
	std::lock_guard<std::mutex> lock(state_mutex);
	std::shared_ptr<void> lease = _acquire_owner_lease_locked();
	if (!initialized || !device_bound || !_check_gen_locked(p_expected_gen) || lease == nullptr || fn_reflex_sleep == nullptr || fn_sl_get_new_frame_token == nullptr) {
		return false;
	}
	SlUpscaleAbi::FrameToken *token = nullptr;
	if (fn_sl_get_new_frame_token(token, &p_frame_index) != SlUpscaleAbi::Result::eOk || token == nullptr) {
		return false;
	}
	return fn_reflex_sleep(*token) == SlUpscaleAbi::Result::eOk;
}

bool DlssStreamlineBackend::set_pcl_marker(SlUpscaleAbi::PCLMarker p_marker, uint32_t p_frame_index, uint64_t p_expected_gen) {
	std::lock_guard<std::mutex> lock(state_mutex);
	std::shared_ptr<void> lease = _acquire_owner_lease_locked();
	if (!initialized || !device_bound || !_check_gen_locked(p_expected_gen) || lease == nullptr || fn_pcl_set_marker == nullptr || fn_sl_get_new_frame_token == nullptr) {
		return false;
	}
	SlUpscaleAbi::FrameToken *token = nullptr;
	if (fn_sl_get_new_frame_token(token, &p_frame_index) != SlUpscaleAbi::Result::eOk || token == nullptr) {
		return false;
	}
	return fn_pcl_set_marker(p_marker, *token) == SlUpscaleAbi::Result::eOk;
}

} // namespace RendererRD
