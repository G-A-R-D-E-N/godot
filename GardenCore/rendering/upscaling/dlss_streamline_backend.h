/**************************************************************************/
/*  dlss_streamline_backend.h                                             */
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
#include "upscale_backend.h"

#include "core/string/ustring.h"

#include <memory>
#include <mutex>

namespace RendererRD {

class DlssStreamlineBackend : public UpscaleBackend {
public:
	using FlushIdleFn = void (*)(void *p_user_data);
	using OwnerLeaseFn = std::shared_ptr<void> (*)(void *p_user_data);

	DlssStreamlineBackend() = default;
	~DlssStreamlineBackend() override;

	DlssStreamlineBackend(const DlssStreamlineBackend &) = delete;
	DlssStreamlineBackend &operator=(const DlssStreamlineBackend &) = delete;
	DlssStreamlineBackend(DlssStreamlineBackend &&) = delete;
	DlssStreamlineBackend &operator=(DlssStreamlineBackend &&) = delete;

	const char *get_name() const override { return "DLSS (Streamline 2.14.16)"; }
	bool initialize(const UpscaleVulkanHandles &p_vk, const GardenUpscaling::UpscaleCapabilities &p_caps) override;
	bool init_pre_device(const GardenUpscaling::UpscaleCapabilities &p_caps);
	bool bind_vulkan_device(const UpscaleVulkanHandles &p_vk, const GardenUpscaling::UpscaleCapabilities &p_caps);
	void shutdown() override;
	bool is_pre_device_initialized() const;
	bool is_initialized() const override;
	bool apply_config(const GardenUpscaling::UpscaleResolvedConfig &p_config, uint32_t p_output_width, uint32_t p_output_height) override;
	bool apply_config_with_rr_matrices(
			const GardenUpscaling::UpscaleResolvedConfig &p_config,
			uint32_t p_output_width,
			uint32_t p_output_height,
			const SlUpscaleAbi::Float4x4 *p_world_to_camera_view,
			const SlUpscaleAbi::Float4x4 *p_camera_view_to_world);
	bool query_optimal_render_size(
			GardenUpscaling::UpscaleQuality p_quality,
			uint32_t p_output_width,
			uint32_t p_output_height,
			uint32_t &r_render_width,
			uint32_t &r_render_height) const override;

	// Lock order: state_mutex -> s_sl_owner_mutex (never reverse).
	// Single-owner Streamline coordination; detach swapchain hooks before shutdown().
	static void set_external_owner(bool p_external);
	bool attach_initialized(
			void *p_dll_handle,
			const UpscaleVulkanHandles &p_vk,
			const GardenUpscaling::UpscaleCapabilities &p_caps,
			OwnerLeaseFn p_owner_lease_fn,
			void *p_owner_lease_user_data);
	// Callback must not re-enter this backend.
	void set_flush_idle_callback(FlushIdleFn p_fn, void *p_user_data);

	static bool probe_runtime_capabilities(void *p_vk_physical_device, GardenUpscaling::UpscaleRuntimeProbes &r_probes);

	bool apply_dlss_rr_options(
			bool p_enable,
			GardenUpscaling::UpscaleQuality p_quality,
			GardenUpscaling::DlssRrPresetKind p_preset,
			uint32_t p_output_width,
			uint32_t p_output_height,
			const SlUpscaleAbi::Float4x4 *p_world_to_camera_view = nullptr,
			const SlUpscaleAbi::Float4x4 *p_camera_view_to_world = nullptr);
	bool set_constants(const SlUpscaleAbi::Constants &p_constants, uint32_t p_frame_index, uint64_t p_expected_gen);
	bool evaluate_feature(
			SlUpscaleAbi::Feature p_feature,
			uint32_t p_frame_index,
			const SlUpscaleAbi::ResourceTag *p_tags,
			uint32_t p_num_tags,
			void *p_vk_cmd_buffer,
			uint64_t p_expected_gen);

	bool reflex_sleep(uint32_t p_frame_index, uint64_t p_expected_gen);
	bool set_pcl_marker(SlUpscaleAbi::PCLMarker p_marker, uint32_t p_frame_index, uint64_t p_expected_gen);
	uint64_t get_lifecycle_generation() const;

	// Render-thread only between initialize() and shutdown(); detach hooks before shutdown().
	SlUpscaleAbi::SlHookVkPresentFn get_hook_vk_present() const;
	SlUpscaleAbi::SlHookVkAfterPresentFn get_hook_vk_after_present() const;
	SlUpscaleAbi::SlDLSSGGetStateFn get_dlssg_state_fn() const;

	bool is_dlss_nr_active() const;
	const char *get_dlss_nr_status_reason() const;
	GardenUpscaling::UpscaleRuntimeProbes get_runtime_probes() const;

	static SlUpscaleAbi::DLSSMode to_sl_dlss_mode(GardenUpscaling::UpscaleQuality p_quality);
	static SlUpscaleAbi::DLSSDPreset to_sl_dlssd_preset(GardenUpscaling::DlssRrPresetKind p_preset);

private:
	std::shared_ptr<void> _acquire_owner_lease_locked() const;
	bool _check_gen_locked(uint64_t p_expected_gen) const;
	bool _load_library();
	bool _resolve_core_symbols();
	void _resolve_feature_functions();
	void _probe_loaded_features(void *p_vk_physical_device, GardenUpscaling::UpscaleRuntimeProbes &r_probes);
	bool _apply_config_locked(
			const GardenUpscaling::UpscaleResolvedConfig &p_config,
			uint32_t p_output_width,
			uint32_t p_output_height,
			const SlUpscaleAbi::Float4x4 *p_world_to_camera_view,
			const SlUpscaleAbi::Float4x4 *p_camera_view_to_world);
	bool _apply_dlss_rr_options_locked(
			bool p_enable,
			GardenUpscaling::UpscaleQuality p_quality,
			GardenUpscaling::DlssRrPresetKind p_preset,
			uint32_t p_output_width,
			uint32_t p_output_height,
			const SlUpscaleAbi::Float4x4 *p_world_to_camera_view,
			const SlUpscaleAbi::Float4x4 *p_camera_view_to_world);
	bool _init_pre_device_locked(const GardenUpscaling::UpscaleCapabilities &p_caps);
	bool _bind_vulkan_device_locked(const UpscaleVulkanHandles &p_vk, const GardenUpscaling::UpscaleCapabilities &p_caps);
	void _shutdown_locked();

	mutable std::mutex state_mutex;
	uint64_t lifecycle_gen = 0;
	void *dll_handle = nullptr;
	String plugin_dir;
	bool load_attempted = false;
	bool initialized = false;
	bool device_bound = false;
	bool owns_library_handle = false;
	bool owns_sl_lifetime = false;
	bool active_dlss_sr = false;
	bool active_dlss_rr = false;
	bool active_dlss_g = false;
	bool active_reflex = false;
	bool active_dlss_nr = false;
	bool has_explicit_caps_ceiling = false;
	const char *dlss_nr_status_reason = "";
	uint32_t viewport_id = 1;
	uint32_t max_hw_dlss_mfg_frames = 0;
	uint32_t explicit_caps_ceiling = 0;
	uint32_t caps_max_dlss_mfg_frames = 0;

	FlushIdleFn flush_idle_fn = nullptr;
	void *flush_idle_user_data = nullptr;
	OwnerLeaseFn owner_lease_fn = nullptr;
	void *owner_lease_user_data = nullptr;

	GardenUpscaling::UpscaleRuntimeProbes runtime_probes;

	SlUpscaleAbi::SlInitFn fn_sl_init = nullptr;
	SlUpscaleAbi::SlShutdownFn fn_sl_shutdown = nullptr;
	SlUpscaleAbi::SlSetVulkanInfoFn fn_sl_set_vulkan_info = nullptr;
	SlUpscaleAbi::SlIsFeatureSupportedFn fn_sl_is_feature_supported = nullptr;
	SlUpscaleAbi::SlGetNewFrameTokenFn fn_sl_get_new_frame_token = nullptr;
	SlUpscaleAbi::SlSetConstantsFn fn_sl_set_constants = nullptr;
	SlUpscaleAbi::SlSetTagForFrameFn fn_sl_set_tag_for_frame = nullptr;
	SlUpscaleAbi::SlEvaluateFeatureFn fn_sl_evaluate_feature = nullptr;
	SlUpscaleAbi::SlGetFeatureFunctionFn fn_sl_get_feature_function = nullptr;
	SlUpscaleAbi::SlFreeResourcesFn fn_sl_free_resources = nullptr;

	SlUpscaleAbi::SlDLSSGetOptimalSettingsFn fn_dlss_get_optimal_settings = nullptr;
	SlUpscaleAbi::SlDLSSSetOptionsFn fn_dlss_set_options = nullptr;
	SlUpscaleAbi::SlDLSSDSetOptionsFn fn_dlssd_set_options = nullptr;
	SlUpscaleAbi::SlDLSSGGetStateFn fn_dlssg_get_state = nullptr;
	SlUpscaleAbi::SlDLSSGSetOptionsFn fn_dlssg_set_options = nullptr;
	SlUpscaleAbi::SlReflexGetStateFn fn_reflex_get_state = nullptr;
	SlUpscaleAbi::SlReflexSleepFn fn_reflex_sleep = nullptr;
	SlUpscaleAbi::SlReflexSetOptionsFn fn_reflex_set_options = nullptr;
	SlUpscaleAbi::SlPCLSetMarkerFn fn_pcl_set_marker = nullptr;
	SlUpscaleAbi::SlHookVkPresentFn fn_hook_vk_present = nullptr;
	SlUpscaleAbi::SlHookVkAfterPresentFn fn_hook_vk_after_present = nullptr;
};

} // namespace RendererRD
