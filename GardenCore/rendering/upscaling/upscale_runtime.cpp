/**************************************************************************/
/*  upscale_runtime.cpp                                                   */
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

#include "upscale_runtime.h"

#include "sl_runtime_owner.h"

#include "servers/rendering/rendering_device.h"
#include "servers/rendering/storage/utilities.h"

#ifdef VULKAN_ENABLED
#include "drivers/vulkan/vulkan_upscale_hooks.h"
#endif

#include <algorithm>
#include <cmath>

namespace RendererRD {

static Dictionary _hook_get_upscale_capabilities() {
	return UpscaleRuntime::get_singleton().get_capabilities_dict();
}
static Dictionary _hook_set_upscale_config(const Dictionary &p_cfg) {
	return UpscaleRuntime::get_singleton().set_config_dict(p_cfg);
}
static void _hook_set_upscale_hudless_color(RID p_tex) {
	UpscaleRuntime::get_singleton().set_hudless_color(p_tex);
}
static void _hook_set_upscale_ui_texture(RID p_tex) {
	UpscaleRuntime::get_singleton().set_ui_texture(p_tex);
}

static void _rd_flush_idle(void *) {
	if (RenderingDevice *rd = RenderingDevice::get_singleton(); rd != nullptr) {
		rd->flush_and_wait_idle();
	}
}

static uint32_t _clamp_u32(int64_t p_val, int64_t p_min, int64_t p_max) {
	return uint32_t(std::clamp(p_val, p_min, p_max));
}

static const char *_upscaler_tech_name(GardenUpscaling::UpscalerTech p_tech) {
	switch (p_tech) {
		case GardenUpscaling::UpscalerTech::Fsr3:
			return "fsr3";
		case GardenUpscaling::UpscalerTech::Fsr4:
			return "fsr4";
		case GardenUpscaling::UpscalerTech::Dlss45:
			return "dlss_4_5";
		default:
			return "none";
	}
}

static const char *_frame_gen_tech_name(GardenUpscaling::FrameGenTech p_tech) {
	switch (p_tech) {
		case GardenUpscaling::FrameGenTech::Fsr3Fg:
			return "fsr3_fg";
		case GardenUpscaling::FrameGenTech::Fsr4Fg:
			return "fsr4_fg";
		case GardenUpscaling::FrameGenTech::DlssFg:
			return "dlss_fg";
		default:
			return "none";
	}
}

static const char *_low_latency_tech_name(GardenUpscaling::LowLatencyTech p_tech) {
	switch (p_tech) {
		case GardenUpscaling::LowLatencyTech::NvidiaReflex:
			return "reflex";
		case GardenUpscaling::LowLatencyTech::NvidiaReflexBoost:
			return "reflex_boost";
		case GardenUpscaling::LowLatencyTech::AmdAntiLag2:
			return "anti_lag_2";
		default:
			return "none";
	}
}

static GardenUpscaling::UpscalerTech _parse_upscaler_tech(const Variant &p_val) {
	if (p_val.get_type() == Variant::INT) {
		const int64_t v = int64_t(p_val);
		return (v >= 0 && v <= int64_t(GardenUpscaling::UpscalerTech::Dlss45)) ? static_cast<GardenUpscaling::UpscalerTech>(v) : GardenUpscaling::UpscalerTech::None;
	}
	const String s = String(p_val).to_lower().strip_edges();
	if (s == "fsr3") {
		return GardenUpscaling::UpscalerTech::Fsr3;
	}
	if (s == "fsr4") {
		return GardenUpscaling::UpscalerTech::Fsr4;
	}
	if (s == "dlss" || s == "dlss4" || s == "dlss_4_5" || s == "dlss45") {
		return GardenUpscaling::UpscalerTech::Dlss45;
	}
	return GardenUpscaling::UpscalerTech::None;
}

static GardenUpscaling::UpscaleQuality _parse_quality(const Variant &p_val) {
	if (p_val.get_type() == Variant::INT) {
		const int64_t v = int64_t(p_val);
		return (v >= 0 && v <= int64_t(GardenUpscaling::UpscaleQuality::UltraPerformance)) ? static_cast<GardenUpscaling::UpscaleQuality>(v) : GardenUpscaling::UpscaleQuality::Quality;
	}
	const String s = String(p_val).to_lower().strip_edges();
	if (s == "native" || s == "native_aa" || s == "dlaa") {
		return GardenUpscaling::UpscaleQuality::NativeAA;
	}
	if (s == "balanced") {
		return GardenUpscaling::UpscaleQuality::Balanced;
	}
	if (s == "performance") {
		return GardenUpscaling::UpscaleQuality::Performance;
	}
	if (s == "ultra_performance") {
		return GardenUpscaling::UpscaleQuality::UltraPerformance;
	}
	return GardenUpscaling::UpscaleQuality::Quality;
}

static GardenUpscaling::FrameGenTech _parse_frame_gen(const Variant &p_val) {
	if (p_val.get_type() == Variant::INT) {
		const int64_t v = int64_t(p_val);
		return (v >= 0 && v <= int64_t(GardenUpscaling::FrameGenTech::DlssFg)) ? static_cast<GardenUpscaling::FrameGenTech>(v) : GardenUpscaling::FrameGenTech::None;
	}
	const String s = String(p_val).to_lower().strip_edges();
	if (s == "fsr3_fg" || s == "fsr3") {
		return GardenUpscaling::FrameGenTech::Fsr3Fg;
	}
	if (s == "fsr4_fg" || s == "fsr4") {
		return GardenUpscaling::FrameGenTech::Fsr4Fg;
	}
	if (s == "dlss_fg" || s == "dlss") {
		return GardenUpscaling::FrameGenTech::DlssFg;
	}
	return GardenUpscaling::FrameGenTech::None;
}

static GardenUpscaling::LowLatencyTech _parse_low_latency(const Variant &p_val) {
	if (p_val.get_type() == Variant::INT) {
		const int64_t v = int64_t(p_val);
		return (v >= 0 && v <= int64_t(GardenUpscaling::LowLatencyTech::AmdAntiLag2)) ? static_cast<GardenUpscaling::LowLatencyTech>(v) : GardenUpscaling::LowLatencyTech::None;
	}
	const String s = String(p_val).to_lower().strip_edges();
	if (s == "reflex") {
		return GardenUpscaling::LowLatencyTech::NvidiaReflex;
	}
	if (s == "reflex_boost") {
		return GardenUpscaling::LowLatencyTech::NvidiaReflexBoost;
	}
	if (s == "anti_lag_2" || s == "antilag2") {
		return GardenUpscaling::LowLatencyTech::AmdAntiLag2;
	}
	return GardenUpscaling::LowLatencyTech::None;
}

static bool _is_all_off(const GardenUpscaling::UpscaleResolvedConfig &p_cfg) {
	return p_cfg.upscaler == GardenUpscaling::UpscalerTech::None && p_cfg.frame_gen == GardenUpscaling::FrameGenTech::None &&
			p_cfg.low_latency == GardenUpscaling::LowLatencyTech::None && !p_cfg.ray_reconstruction && !p_cfg.neural_rendering;
}

UpscaleRuntime &UpscaleRuntime::get_singleton() {
	static UpscaleRuntime *instance = new UpscaleRuntime();
	return *instance;
}

UpscaleRuntime::~UpscaleRuntime() {
	shutdown();
}

void UpscaleRuntime::register_server_hooks() {
	RendererUtilities::UpscaleHooks hooks;
	hooks.get_capabilities = &_hook_get_upscale_capabilities;
	hooks.set_config = &_hook_set_upscale_config;
	hooks.set_hudless_color = &_hook_set_upscale_hudless_color;
	hooks.set_ui_texture = &_hook_set_upscale_ui_texture;
	RendererUtilities::set_upscale_hooks(hooks);
}

void UpscaleRuntime::unregister_server_hooks() {
	RendererUtilities::set_upscale_hooks(RendererUtilities::UpscaleHooks());
}

void UpscaleRuntime::set_adapter_and_probes_for_test(
		uint32_t p_vendor_id,
		uint32_t p_device_id,
		const char *p_device_name,
		const GardenUpscaling::UpscaleRuntimeProbes &p_probes) {
	std::lock_guard<std::mutex> lock(runtime_mutex);
	has_test_override = true;
	caps_evaluated = true;
	cached_caps = GardenUpscaling::evaluate_upscale_capabilities(
			p_vendor_id, p_device_id, p_device_name != nullptr ? p_device_name : "", p_probes);
}

GardenUpscaling::UpscaleRequest UpscaleRuntime::parse_request_dict(const Dictionary &p_dict) {
	GardenUpscaling::UpscaleRequest req;
	if (p_dict.has("upscaler")) {
		req.upscaler = _parse_upscaler_tech(p_dict["upscaler"]);
	}
	if (p_dict.has("quality")) {
		req.quality = _parse_quality(p_dict["quality"]);
	}
	if (p_dict.has("frame_gen")) {
		req.frame_gen = _parse_frame_gen(p_dict["frame_gen"]);
	}
	if (p_dict.has("frame_gen_multiplier")) {
		req.frame_gen_multiplier = _clamp_u32(int64_t(p_dict["frame_gen_multiplier"]), 1, 4);
	}
	if (p_dict.has("frame_gen_dynamic")) {
		req.frame_gen_dynamic = bool(p_dict["frame_gen_dynamic"]);
	}
	if (p_dict.has("low_latency")) {
		req.low_latency = _parse_low_latency(p_dict["low_latency"]);
	}
	if (p_dict.has("neural_rendering")) {
		req.neural_rendering = bool(p_dict["neural_rendering"]);
	}
	if (p_dict.has("ray_reconstruction")) {
		req.ray_reconstruction = bool(p_dict["ray_reconstruction"]);
	}
	if (p_dict.has("sharpness")) {
		const double s = double(p_dict["sharpness"]);
		req.sharpness = std::isfinite(s) ? float(std::clamp(s, 0.0, 1.0)) : 0.0f;
	}
	return req;
}

Dictionary UpscaleRuntime::capabilities_to_dict(const GardenUpscaling::UpscaleCapabilities &p_caps) {
	Dictionary d;
	d["vendor"] = String::utf8(GardenUpscaling::gpu_vendor_name(p_caps.vendor));
	d["architecture"] = String::utf8(GardenUpscaling::gpu_architecture_name(p_caps.architecture));
	d["vendor_id"] = int64_t(p_caps.vendor_id);
	d["device_id"] = int64_t(p_caps.device_id);
	d["used_name_fallback"] = p_caps.used_name_fallback;
	d["supports_dlss_4_5_sr"] = p_caps.supports_dlss_4_5_sr;
	d["supports_dlss_4_5_rr"] = p_caps.supports_dlss_4_5_rr;
	d["supports_dlss_fg_2x"] = p_caps.supports_dlss_fg_2x;
	d["supports_dlss_mfg_3x_4x"] = p_caps.supports_dlss_mfg_3x_4x;
	d["supports_dlss_5_nr"] = p_caps.supports_dlss_5_nr;
	d["supports_reflex"] = p_caps.supports_reflex;
	d["supports_fsr3_sr"] = p_caps.supports_fsr3_sr;
	d["supports_fsr3_fg"] = p_caps.supports_fsr3_fg;
	d["supports_fsr4_sr"] = p_caps.supports_fsr4_sr;
	d["supports_fsr4_fg"] = p_caps.supports_fsr4_fg;
	d["supports_anti_lag_2"] = p_caps.supports_anti_lag_2;
	d["max_dlss_mfg_frames"] = int64_t(p_caps.max_dlss_mfg_frames);
	d["max_frame_gen_multiplier"] = int64_t(p_caps.max_frame_gen_multiplier);
	d["dynamic_mfg_supported"] = p_caps.dynamic_mfg_supported;
	d["dlss_sr_reason"] = String::utf8(p_caps.dlss_sr_reason);
	d["dlss_rr_reason"] = String::utf8(p_caps.dlss_rr_reason);
	d["dlss_fg_reason"] = String::utf8(p_caps.dlss_fg_reason);
	d["dlss_mfg_reason"] = String::utf8(p_caps.dlss_mfg_reason);
	d["dlss_nr_reason"] = String::utf8(p_caps.dlss_nr_reason);
	d["reflex_reason"] = String::utf8(p_caps.reflex_reason);
	d["fsr3_sr_reason"] = String::utf8(p_caps.fsr3_sr_reason);
	d["fsr3_fg_reason"] = String::utf8(p_caps.fsr3_fg_reason);
	d["fsr4_sr_reason"] = String::utf8(p_caps.fsr4_sr_reason);
	d["fsr4_fg_reason"] = String::utf8(p_caps.fsr4_fg_reason);
	d["anti_lag_2_reason"] = String::utf8(p_caps.anti_lag_2_reason);
	return d;
}

Dictionary UpscaleRuntime::resolved_config_to_dict(
		const GardenUpscaling::UpscaleResolvedConfig &p_cfg,
		bool p_configured,
		bool p_active,
		bool p_pending_dispatch,
		const char *p_runtime_reason) {
	Dictionary d;
	d["configured"] = p_configured;
	d["active"] = p_active;
	d["pending_dispatch"] = p_pending_dispatch;
	d["upscaler"] = String::utf8(_upscaler_tech_name(p_cfg.upscaler));
	d["quality"] = int64_t(p_cfg.quality);
	d["frame_gen"] = String::utf8(_frame_gen_tech_name(p_cfg.frame_gen));
	d["frame_gen_multiplier"] = int64_t(p_cfg.frame_gen_multiplier);
	d["frame_gen_dynamic"] = p_cfg.frame_gen_dynamic;
	d["low_latency"] = String::utf8(_low_latency_tech_name(p_cfg.low_latency));
	d["neural_rendering"] = p_cfg.neural_rendering;
	d["ray_reconstruction"] = p_cfg.ray_reconstruction;
	d["dlss_rr_preset"] = int64_t(p_cfg.dlss_rr_preset);
	d["sharpness"] = double(p_cfg.sharpness);
	d["fallback_applied"] = p_cfg.fallback_applied || (!p_configured && !_is_all_off(p_cfg));
	const char *reason = (p_cfg.fallback_reason != nullptr && p_cfg.fallback_reason[0] != '\0')
			? p_cfg.fallback_reason
			: (p_runtime_reason != nullptr ? p_runtime_reason : "");
	d["fallback_reason"] = String::utf8(reason);
	return d;
}

UpscaleRuntime::AdapterProbeInput UpscaleRuntime::_collect_adapter_input() const {
	AdapterProbeInput out;
	RenderingDevice *rd = RenderingDevice::get_singleton();
	if (rd == nullptr || rd->get_device_api_name() != "Vulkan") {
		return out;
	}
	out.is_vulkan = true;
	const Dictionary info = rd->get_video_adapter_info();
	if (info.has("vendor_id")) {
		out.vendor_id = uint32_t(int64_t(info["vendor_id"]));
	}
	if (info.has("device_id")) {
		out.device_id = uint32_t(int64_t(info["device_id"]));
	}
	if (info.has("device_name")) {
		out.device_name_utf8 = String(info["device_name"]).utf8();
	}
	if (info.has("anti_lag_feature_enabled")) {
		out.anti_lag_feature_enabled = bool(info["anti_lag_feature_enabled"]);
	}
	out.vk.vk_instance = reinterpret_cast<void *>(rd->get_driver_resource(RD::DRIVER_RESOURCE_TOPMOST_OBJECT, RID(), 0));
	out.vk.vk_physical_device = reinterpret_cast<void *>(rd->get_driver_resource(RD::DRIVER_RESOURCE_PHYSICAL_DEVICE, RID(), 0));
	out.vk.vk_device = reinterpret_cast<void *>(rd->get_driver_resource(RD::DRIVER_RESOURCE_LOGICAL_DEVICE, RID(), 0));
	out.vk.graphics_queue_family = uint32_t(rd->get_driver_resource(RD::DRIVER_RESOURCE_QUEUE_FAMILY, RID(), 0));
	out.vk.compute_queue_family = out.vk.graphics_queue_family;
#ifdef VULKAN_ENABLED
	out.vk.vk_device_proc_addr = VulkanUpscaleHooksRegistry::get_device_proc_addr();
#endif
	return out;
}

GardenUpscaling::UpscaleCapabilities UpscaleRuntime::_evaluate_capabilities(const AdapterProbeInput &p_input, bool p_allow_sl_init) const {
	GardenUpscaling::UpscaleRuntimeProbes probes;
	if (p_input.is_vulkan) {
		probes.has_vk_amd_anti_lag = p_input.anti_lag_feature_enabled && p_input.vk.vk_device_proc_addr != nullptr;
		if (p_input.vk.vk_physical_device != nullptr) {
			GardenUpscaling::UpscaleRuntimeProbes ffx_probes;
			if (FsrFfxBackend::probe_runtime_capabilities(p_input.vk, ffx_probes)) {
				probes.has_ffx_vk_loader = ffx_probes.has_ffx_vk_loader;
				probes.has_ffx_fsr3_sr = ffx_probes.has_ffx_fsr3_sr;
				probes.has_ffx_fsr4_sr = ffx_probes.has_ffx_fsr4_sr;
				probes.has_ffx_fsr3_fg = ffx_probes.has_ffx_fsr3_fg;
				probes.has_ffx_fsr4_fg = ffx_probes.has_ffx_fsr4_fg;
			}
			SlRuntimeOwner &owner = SlRuntimeOwner::get_singleton();
			DlssStreamlineBackend::set_external_owner(true);
			if (p_allow_sl_init && (!owner.is_initialized() || !owner.is_device_bound()) && !shutting_down.load(std::memory_order_acquire)) {
				owner.set_flush_idle_callback(&_rd_flush_idle, nullptr);
				owner.ensure_initialized(p_input.vk.vk_instance, p_input.vk.vk_physical_device, p_input.vk.vk_device, p_input.vk.graphics_queue_family, p_input.vk.compute_queue_family);
			}
			if (owner.is_initialized()) {
				probes.has_streamline_interposer = true;
				probes.has_dlss_sr = owner.is_feature_supported(SlUpscaleAbi::FEATURE_DLSS, p_input.vk.vk_physical_device);
				probes.has_dlss_rr = owner.is_feature_supported(SlUpscaleAbi::FEATURE_DLSS_RR, p_input.vk.vk_physical_device);
				probes.has_dlss_fg = owner.is_feature_supported(SlUpscaleAbi::FEATURE_DLSS_G, p_input.vk.vk_physical_device);
				probes.has_dlss_nr = owner.is_feature_supported(SlUpscaleAbi::FEATURE_DLSS_NR, p_input.vk.vk_physical_device);
				probes.has_reflex = owner.is_feature_supported(SlUpscaleAbi::FEATURE_REFLEX, p_input.vk.vk_physical_device);
			}
		}
	}
	return GardenUpscaling::evaluate_upscale_capabilities(
			p_input.vendor_id, p_input.device_id, p_input.device_name_utf8.get_data() != nullptr ? p_input.device_name_utf8.get_data() : "", probes);
}

void UpscaleRuntime::_merge_dlssg_probes(const AdapterProbeInput &p_input, GardenUpscaling::UpscaleCapabilities &r_caps) {
	if (!p_input.is_vulkan || !SlRuntimeOwner::get_singleton().is_initialized() || !SlRuntimeOwner::get_singleton().is_device_bound()) {
		return;
	}
	if (!dlss_backend.is_initialized()) {
		dlss_backend.set_flush_idle_callback(&_rd_flush_idle, nullptr);
		dlss_backend.attach_initialized(
				SlRuntimeOwner::get_singleton().get_library_handle(),
				p_input.vk,
				r_caps,
				&SlRuntimeOwner::acquire_lease_callback,
				&SlRuntimeOwner::get_singleton());
	}
	const GardenUpscaling::UpscaleRuntimeProbes sl = dlss_backend.get_runtime_probes();
	GardenUpscaling::UpscaleRuntimeProbes merged;
	merged.has_streamline_interposer = sl.has_streamline_interposer;
	merged.has_dlss_sr = sl.has_dlss_sr;
	merged.has_dlss_rr = sl.has_dlss_rr;
	merged.has_dlss_fg = sl.has_dlss_fg;
	merged.has_dlss_nr = sl.has_dlss_nr;
	merged.has_reflex = sl.has_reflex;
	merged.sl_dlssg_max_frames_to_generate = sl.sl_dlssg_max_frames_to_generate;
	merged.sl_dlssg_dynamic_mfg = sl.sl_dlssg_dynamic_mfg;
	merged.has_ffx_vk_loader = r_caps.supports_fsr3_sr || r_caps.supports_fsr4_sr || r_caps.supports_fsr3_fg || r_caps.supports_fsr4_fg;
	merged.has_ffx_fsr3_sr = r_caps.supports_fsr3_sr;
	merged.has_ffx_fsr4_sr = r_caps.supports_fsr4_sr;
	merged.has_ffx_fsr3_fg = r_caps.supports_fsr3_fg;
	merged.has_ffx_fsr4_fg = r_caps.supports_fsr4_fg;
	merged.has_vk_amd_anti_lag = p_input.anti_lag_feature_enabled && p_input.vk.vk_device_proc_addr != nullptr;
	r_caps = GardenUpscaling::evaluate_upscale_capabilities(
			p_input.vendor_id, p_input.device_id, p_input.device_name_utf8.get_data() != nullptr ? p_input.device_name_utf8.get_data() : "", merged);
}

bool UpscaleRuntime::_is_valid_texture_rid(RID p_rid) const {
	RenderingDevice *rd = RenderingDevice::get_singleton();
	return p_rid.is_valid() && rd != nullptr && rd->texture_is_valid(p_rid);
}

void UpscaleRuntime::_sync_vulkan_hook(const GardenUpscaling::UpscaleResolvedConfig &p_cfg) {
	UpscaleVulkanHook::Config hook_cfg;
	hook_cfg.sl_hook_present = dlss_backend.get_hook_vk_present();
	hook_cfg.sl_hook_after_present = dlss_backend.get_hook_vk_after_present();
	hook_cfg.sl_owner_lease_fn = &SlRuntimeOwner::acquire_lease_callback;
	hook_cfg.sl_owner_lease_user_data = &SlRuntimeOwner::get_singleton();
	hook_cfg.sl_dlssg_active = (p_cfg.frame_gen == GardenUpscaling::FrameGenTech::DlssFg) &&
			dlss_backend.is_initialized() && hook_cfg.sl_hook_present != nullptr && hook_cfg.sl_hook_after_present != nullptr;
	hook_cfg.anti_lag = &anti_lag;
	hook_cfg.anti_lag_active = (p_cfg.low_latency == GardenUpscaling::LowLatencyTech::AmdAntiLag2) && anti_lag.is_available();
	hook_cfg.fsr_fg_swapchain_active = fsr_backend.is_fg_active();

	const bool needs_hook = hook_cfg.sl_dlssg_active || hook_cfg.anti_lag_active || hook_cfg.fsr_fg_swapchain_active;
	if (needs_hook) {
		if (vulkan_hook.is_attached()) {
			vulkan_hook.update_config(hook_cfg);
		} else {
			vulkan_hook.attach(hook_cfg);
		}
	} else if (vulkan_hook.is_attached()) {
		vulkan_hook.detach();
	}
}

Dictionary UpscaleRuntime::get_capabilities_dict() const {
	bool need_eval = false;
	bool sl_now_ready = false;
	{
		std::lock_guard<std::mutex> lock(runtime_mutex);
		sl_now_ready = SlRuntimeOwner::get_singleton().is_initialized() && SlRuntimeOwner::get_singleton().is_device_bound();
		if (caps_evaluated && (has_test_override || caps_merged_sl_owner || !sl_now_ready)) {
			return capabilities_to_dict(cached_caps);
		}
		need_eval = true;
	}
	if (need_eval) {
		const AdapterProbeInput input = _collect_adapter_input();
		GardenUpscaling::UpscaleCapabilities evaluated = _evaluate_capabilities(input, false);
		const bool merged_sl = input.is_vulkan && SlRuntimeOwner::get_singleton().is_initialized() && SlRuntimeOwner::get_singleton().is_device_bound();
		if (merged_sl) {
			const_cast<UpscaleRuntime *>(this)->_merge_dlssg_probes(input, evaluated);
		}
		std::lock_guard<std::mutex> lock(runtime_mutex);
		if (!has_test_override && (!caps_evaluated || (merged_sl && !caps_merged_sl_owner))) {
			cached_caps = evaluated;
			caps_evaluated = true;
			caps_merged_sl_owner = merged_sl;
		}
	}
	std::lock_guard<std::mutex> lock(runtime_mutex);
	return capabilities_to_dict(cached_caps);
}

Dictionary UpscaleRuntime::set_config_dict(const Dictionary &p_config) {
	if (shutting_down.load(std::memory_order_acquire)) {
		return resolved_config_to_dict(GardenUpscaling::UpscaleResolvedConfig(), false, false, false, "Upscaling runtime is shutting down.");
	}

	const GardenUpscaling::UpscaleRequest req = parse_request_dict(p_config);
	const uint32_t out_w = p_config.has("output_width") ? _clamp_u32(int64_t(p_config["output_width"]), 0, 16384) : 0;
	const uint32_t out_h = p_config.has("output_height") ? _clamp_u32(int64_t(p_config["output_height"]), 0, 16384) : 0;

	bool use_test_override = false;
	GardenUpscaling::UpscaleCapabilities caps;
	{
		std::lock_guard<std::mutex> lock(runtime_mutex);
		use_test_override = has_test_override;
		if (use_test_override) {
			caps = cached_caps;
		}
	}

	AdapterProbeInput input;
	if (!use_test_override) {
		input = _collect_adapter_input();
		caps = _evaluate_capabilities(input, true);
		const bool merged_sl = input.is_vulkan && SlRuntimeOwner::get_singleton().is_initialized() && SlRuntimeOwner::get_singleton().is_device_bound();
		if (merged_sl) {
			_merge_dlssg_probes(input, caps);
		}
		std::lock_guard<std::mutex> lock(runtime_mutex);
		cached_caps = caps;
		caps_evaluated = true;
		caps_merged_sl_owner = merged_sl;
	}

	const GardenUpscaling::UpscaleResolvedConfig resolved = GardenUpscaling::clamp_request(caps, req);
	const bool all_off = _is_all_off(resolved);

	bool configured = false;
	bool active = false;
	bool pending_dispatch = false;
	const char *reason = "";

	if (all_off) {
		bool ok = true;
		// Detach/update hooks BEFORE clearing Anti-Lag device pointers so no present callback races shutdown.
		_sync_vulkan_hook(resolved);
		if (anti_lag.is_available()) {
			anti_lag.update(AntiLagVk::Mode::OFF, AntiLagVk::Stage::PRESENT, vulkan_hook.get_frame_index());
			anti_lag.shutdown();
		}
		if (dlss_backend.is_initialized() && !dlss_backend.apply_config(resolved, out_w, out_h)) {
			ok = false;
			reason = "Failed to disable DLSS runtime options.";
		}
		if (fsr_backend.is_initialized()) {
			const bool cfg_ok = fsr_backend.apply_config(resolved, out_w, out_h);
			const bool fg_ok = fsr_backend.try_destroy_fg_contexts();
			if (!cfg_ok || !fg_ok) {
				ok = false;
				if (reason[0] == '\0') {
					reason = !fg_ok ? "Failed to destroy FSR FG contexts." : "Failed to disable FSR runtime options.";
				}
			}
		}
		configured = ok;
		active = false;
		pending_dispatch = false;
	} else if (use_test_override || !input.is_vulkan) {
		_sync_vulkan_hook(GardenUpscaling::UpscaleResolvedConfig());
		configured = false;
		active = false;
		pending_dispatch = false;
		reason = "No active Vulkan RenderingDevice is bound.";
	} else {
		const bool wants_dlss =
				resolved.upscaler == GardenUpscaling::UpscalerTech::Dlss45 ||
				resolved.frame_gen == GardenUpscaling::FrameGenTech::DlssFg ||
				resolved.low_latency == GardenUpscaling::LowLatencyTech::NvidiaReflex ||
				resolved.low_latency == GardenUpscaling::LowLatencyTech::NvidiaReflexBoost ||
				resolved.ray_reconstruction || resolved.neural_rendering;
		const bool wants_fsr =
				resolved.upscaler == GardenUpscaling::UpscalerTech::Fsr3 ||
				resolved.upscaler == GardenUpscaling::UpscalerTech::Fsr4 ||
				resolved.frame_gen == GardenUpscaling::FrameGenTech::Fsr3Fg ||
				resolved.frame_gen == GardenUpscaling::FrameGenTech::Fsr4Fg;
		const bool wants_anti_lag = (resolved.low_latency == GardenUpscaling::LowLatencyTech::AmdAntiLag2);

		bool dlss_ok = true;
		bool fsr_ok = true;
		bool anti_lag_ok = true;

		if (wants_dlss) {
			if (!dlss_backend.is_initialized()) {
				dlss_ok = false;
				reason = "Streamline runtime library is not installed or failed to initialize.";
			} else {
				// Apply non-RR DLSS/Reflex settings even when RR camera matrices are not yet provided.
				GardenUpscaling::UpscaleResolvedConfig apply_cfg = resolved;
				if (resolved.ray_reconstruction) {
					apply_cfg.ray_reconstruction = false;
					pending_dispatch = true;
					reason = "DLSS Ray Reconstruction is pending per-frame camera matrices.";
				}
				dlss_ok = dlss_backend.apply_config(apply_cfg, out_w, out_h);
				if (!dlss_ok) {
					const char *nr_reason = dlss_backend.get_dlss_nr_status_reason();
					reason = (nr_reason != nullptr && nr_reason[0] != '\0') ? nr_reason : "DLSS configuration could not be applied on the active runtime.";
				}
			}
		} else if (dlss_backend.is_initialized() && !dlss_backend.apply_config(GardenUpscaling::UpscaleResolvedConfig(), out_w, out_h)) {
			dlss_ok = false;
			reason = "Failed to disable previously active DLSS options.";
		}

		if (wants_fsr) {
			fsr_backend.set_flush_idle_callback(&_rd_flush_idle, nullptr);
			if (!fsr_backend.is_initialized() && !fsr_backend.initialize(input.vk, caps)) {
				fsr_ok = false;
				if (reason[0] == '\0') {
					reason = "FidelityFX Vulkan runtime library is not installed or failed to initialize.";
				}
			} else {
				const bool wants_fsr_fg = resolved.frame_gen == GardenUpscaling::FrameGenTech::Fsr3Fg || resolved.frame_gen == GardenUpscaling::FrameGenTech::Fsr4Fg;
				if (wants_fsr_fg && !fsr_backend.is_fg_active()) {
					GardenUpscaling::UpscaleResolvedConfig sr_only = resolved;
					sr_only.frame_gen = GardenUpscaling::FrameGenTech::None;
					fsr_ok = fsr_backend.apply_config(sr_only, out_w, out_h);
					pending_dispatch = true;
					if (reason[0] == '\0') {
						reason = "Swapchain FG context not yet created.";
					}
				} else {
					fsr_ok = fsr_backend.apply_config(resolved, out_w, out_h);
					if (!fsr_ok && reason[0] == '\0') {
						reason = "FSR configuration could not be applied on the active runtime.";
					}
				}
			}
		} else if (fsr_backend.is_initialized()) {
			const bool cfg_ok = fsr_backend.apply_config(GardenUpscaling::UpscaleResolvedConfig(), out_w, out_h);
			const bool fg_ok = fsr_backend.try_destroy_fg_contexts();
			if (!cfg_ok || !fg_ok) {
				fsr_ok = false;
				if (reason[0] == '\0') {
					reason = !fg_ok ? "Failed to destroy FSR FG contexts." : "Failed to disable previously active FSR options.";
				}
			}
		}

		// Sync hooks before shutting down Anti-Lag so active PresentTransactions drain first.
		if (!wants_anti_lag) {
			_sync_vulkan_hook(resolved);
			if (anti_lag.is_available()) {
				anti_lag.update(AntiLagVk::Mode::OFF, AntiLagVk::Stage::PRESENT, vulkan_hook.get_frame_index());
				anti_lag.shutdown();
			}
		} else {
			if (!anti_lag.is_available() && input.anti_lag_feature_enabled && input.vk.vk_device_proc_addr != nullptr) {
				anti_lag.initialize(input.vk.vk_device, input.vk.vk_device_proc_addr);
			}
			anti_lag_ok = anti_lag.is_available();
			if (!anti_lag_ok && reason[0] == '\0') {
				reason = "VK_AMD_anti_lag is not enabled or vkAntiLagUpdateAMD could not be resolved.";
			}
			_sync_vulkan_hook(resolved);
		}

		configured = dlss_ok && fsr_ok && anti_lag_ok;
		const bool reflex_only = (resolved.low_latency == GardenUpscaling::LowLatencyTech::NvidiaReflex ||
										 resolved.low_latency == GardenUpscaling::LowLatencyTech::NvidiaReflexBoost) &&
				resolved.upscaler == GardenUpscaling::UpscalerTech::None &&
				resolved.frame_gen == GardenUpscaling::FrameGenTech::None &&
				!resolved.ray_reconstruction && !resolved.neural_rendering;
		const bool dlssg_hooks_ready = dlss_backend.get_hook_vk_present() != nullptr && dlss_backend.get_hook_vk_after_present() != nullptr;
		if (resolved.upscaler != GardenUpscaling::UpscalerTech::None || resolved.ray_reconstruction || resolved.neural_rendering) {
			pending_dispatch = true;
			active = false;
			if (configured && reason[0] == '\0') {
				reason = "Backend configured; waiting for live render-pass dispatch.";
			}
		} else if (resolved.frame_gen == GardenUpscaling::FrameGenTech::Fsr3Fg || resolved.frame_gen == GardenUpscaling::FrameGenTech::Fsr4Fg) {
			pending_dispatch = !fsr_backend.is_fg_active();
			active = configured && fsr_backend.is_fg_active();
		} else if (resolved.frame_gen == GardenUpscaling::FrameGenTech::DlssFg) {
			pending_dispatch = !dlssg_hooks_ready;
			active = configured && dlssg_hooks_ready;
			if (!dlssg_hooks_ready && reason[0] == '\0') {
				reason = "DLSS Frame Generation present hooks are not available.";
			}
		} else if (wants_anti_lag) {
			// Input-stage markers are not yet wired into the engine main loop.
			pending_dispatch = true;
			active = false;
			if (configured && reason[0] == '\0') {
				reason = "Anti-Lag 2 present marker configured; awaiting input-stage marker integration.";
			}
		} else if (reflex_only) {
			active = false;
			pending_dispatch = true;
			if (reason[0] == '\0') {
				reason = configured ? "Reflex sleep/PCL markers pending frame-loop wiring." : "NVIDIA Reflex could not be configured on the active runtime.";
			}
		}
	}

	return resolved_config_to_dict(resolved, configured, active, pending_dispatch, reason);
}

void UpscaleRuntime::set_hudless_color(RID p_texture) {
	RID v = (p_texture.is_valid() && _is_valid_texture_rid(p_texture)) ? p_texture : RID();
	std::lock_guard<std::mutex> lock(runtime_mutex);
	hudless_color_rid = v;
}

void UpscaleRuntime::set_ui_texture(RID p_texture) {
	RID v = (p_texture.is_valid() && _is_valid_texture_rid(p_texture)) ? p_texture : RID();
	std::lock_guard<std::mutex> lock(runtime_mutex);
	ui_texture_rid = v;
}

static RID _get_validated_rid(std::mutex &p_mutex, RID &r_slot, RenderingDevice *p_rd) {
	RID rid;
	{
		std::lock_guard<std::mutex> lock(p_mutex);
		rid = r_slot;
	}
	if (rid.is_valid() && (p_rd == nullptr || !p_rd->texture_is_valid(rid))) {
		std::lock_guard<std::mutex> lock(p_mutex);
		if (r_slot == rid) {
			r_slot = RID();
		}
		return RID();
	}
	return rid;
}

RID UpscaleRuntime::get_hudless_color() const {
	return _get_validated_rid(runtime_mutex, hudless_color_rid, RenderingDevice::get_singleton());
}
RID UpscaleRuntime::get_ui_texture() const {
	return _get_validated_rid(runtime_mutex, ui_texture_rid, RenderingDevice::get_singleton());
}

void UpscaleRuntime::mark_frame_input(uint64_t p_frame_index) {
	vulkan_hook.mark_input_stage(p_frame_index);
}

void UpscaleRuntime::shutdown() {
	bool expected = false;
	if (!shutting_down.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
		return;
	}
	// Detach hooks first so active PresentTransactions drain before backend teardown.
	vulkan_hook.detach();
	if (anti_lag.is_available()) {
		anti_lag.update(AntiLagVk::Mode::OFF, AntiLagVk::Stage::PRESENT, vulkan_hook.get_frame_index());
	}
	anti_lag.shutdown();
	if (vulkan_hook.has_live_provider_activity()) {
		ERR_PRINT("UpscaleRuntime::shutdown() keeping FsrFfxBackend loaded while replacement swapchains are active.");
	} else if (!fsr_backend.try_shutdown()) {
		ERR_PRINT("UpscaleRuntime::shutdown() keeping FsrFfxBackend loaded because context teardown failed.");
	}
	dlss_backend.shutdown();
	SlRuntimeOwner::get_singleton().shutdown();

	std::lock_guard<std::mutex> lock(runtime_mutex);
	hudless_color_rid = RID();
	ui_texture_rid = RID();
	caps_evaluated = false;
	caps_merged_sl_owner = false;
	has_test_override = false;
	shutting_down.store(false, std::memory_order_release);
}

} // namespace RendererRD
