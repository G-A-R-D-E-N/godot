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

#include "core/os/memory.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_device_driver.h"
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

#ifdef VULKAN_ENABLED
static uint32_t _rd_format_to_ffx(RD::DataFormat p_format) {
	switch (p_format) {
		case RD::DATA_FORMAT_R16G16B16A16_SFLOAT:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT;
		case RD::DATA_FORMAT_R8G8B8A8_UNORM:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
		case RD::DATA_FORMAT_R8G8B8A8_SRGB:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R8G8B8A8_SRGB;
		case RD::DATA_FORMAT_B8G8R8A8_UNORM:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_B8G8R8A8_UNORM;
		case RD::DATA_FORMAT_B8G8R8A8_SRGB:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_B8G8R8A8_SRGB;
		case RD::DATA_FORMAT_B10G11R11_UFLOAT_PACK32:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R11G11B10_FLOAT;
		case RD::DATA_FORMAT_R16G16_SFLOAT:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R16G16_FLOAT;
		case RD::DATA_FORMAT_R16_SFLOAT:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R16_FLOAT;
		case RD::DATA_FORMAT_R8_UNORM:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R8_UNORM;
		case RD::DATA_FORMAT_R32_SFLOAT:
		case RD::DATA_FORMAT_D32_SFLOAT:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R32_FLOAT;
		case RD::DATA_FORMAT_A2B10G10R10_UNORM_PACK32:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R10G10B10A2_UNORM;
		default:
			return 0;
	}
}

static bool _make_fsr_resource(RenderingDevice *p_rd, RID p_rid, uint32_t p_usage, uint32_t p_state, FfxUpscaleAbi::FfxApiResource &r_res) {
	if (p_rd == nullptr || !p_rid.is_valid() || !p_rd->texture_is_valid(p_rid)) {
		return false;
	}
	const uint64_t handle = p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid, 0);
	if (handle == 0) {
		return false;
	}
	const RD::TextureFormat tf = p_rd->texture_get_format(p_rid);
	const uint32_t format = _rd_format_to_ffx(tf.format);
	if (format == 0 || tf.width == 0 || tf.height == 0) {
		return false;
	}
	r_res = {};
	r_res.resource = reinterpret_cast<void *>(handle);
	r_res.description.type = FfxUpscaleAbi::FFX_API_RESOURCE_TYPE_TEXTURE2D;
	r_res.description.format = format;
	r_res.description.width = tf.width;
	r_res.description.height = tf.height;
	r_res.description.depth = 1;
	r_res.description.mipCount = 1;
	r_res.description.flags = 0;
	r_res.description.usage = p_usage;
	r_res.state = p_state;
	return true;
}

struct FsrUpscaleDispatchPayload {
	FsrFfxBackend *backend = nullptr;
	FfxUpscaleAbi::ffxDispatchDescUpscale desc;
};

static void _fsr_upscale_driver_callback(RDD *p_driver, RDD::CommandBufferID p_cmd_buf, void *p_userdata) {
	FsrUpscaleDispatchPayload *payload = static_cast<FsrUpscaleDispatchPayload *>(p_userdata);
	if (payload == nullptr) {
		return;
	}
	void *vk_cmd = p_driver != nullptr ? reinterpret_cast<void *>(p_driver->get_resource_native_handle(RDD::DRIVER_RESOURCE_COMMAND_BUFFER, p_cmd_buf)) : nullptr;
	if (vk_cmd != nullptr && payload->backend != nullptr) {
		FfxUpscaleAbi::ffxDispatchDescUpscale desc = payload->desc;
		desc.commandList = vk_cmd;
		payload->backend->dispatch_upscale(desc);
	}
	memdelete(payload);
}

struct DlssNrDispatchPayload {
	DlssStreamlineBackend *backend = nullptr;
	uint64_t generation = 0;
	uint32_t frame_index = 0;
	SlUpscaleAbi::Resource color;
	SlUpscaleAbi::Resource output;
	SlUpscaleAbi::Extent extent;
};

static bool _make_sl_resource(RenderingDevice *p_rd, RID p_rid, const Size2i &p_size, uint32_t p_vk_layout, SlUpscaleAbi::Resource &r_res) {
	if (p_rd == nullptr || !p_rid.is_valid() || !p_rd->texture_is_valid(p_rid)) {
		return false;
	}
	r_res = SlUpscaleAbi::Resource();
	r_res.type = SlUpscaleAbi::ResourceType::TEX2D;
	r_res.native = reinterpret_cast<void *>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE, p_rid, 0));
	r_res.view = reinterpret_cast<void *>(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_VIEW, p_rid, 0));
	r_res.nativeFormat = uint32_t(p_rd->get_driver_resource(RD::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, p_rid, 0));
	r_res.state = p_vk_layout;
	r_res.width = uint32_t(p_size.x);
	r_res.height = uint32_t(p_size.y);
	r_res.mipLevels = 1;
	r_res.arrayLayers = 1;
	return r_res.native != nullptr && r_res.view != nullptr && r_res.nativeFormat != 0;
}

static void _dlss_nr_driver_callback(RDD *p_driver, RDD::CommandBufferID p_cmd_buf, void *p_userdata) {
	DlssNrDispatchPayload *payload = static_cast<DlssNrDispatchPayload *>(p_userdata);
	if (payload != nullptr) {
		void *vk_cmd = p_driver != nullptr ? reinterpret_cast<void *>(p_driver->get_resource_native_handle(RDD::DRIVER_RESOURCE_COMMAND_BUFFER, p_cmd_buf)) : nullptr;
		if (vk_cmd != nullptr && payload->backend != nullptr) {
			SlUpscaleAbi::ResourceTag tags[2];
			tags[0].resource = &payload->color;
			tags[0].type = SlUpscaleAbi::BUFFER_SCALING_INPUT_COLOR;
			tags[0].lifecycle = SlUpscaleAbi::ResourceLifecycle::VALID_UNTIL_EVALUATE;
			tags[0].extent = payload->extent;
			tags[1].resource = &payload->output;
			tags[1].type = SlUpscaleAbi::BUFFER_SCALING_OUTPUT_COLOR;
			tags[1].lifecycle = SlUpscaleAbi::ResourceLifecycle::VALID_UNTIL_EVALUATE;
			tags[1].extent = payload->extent;
			payload->backend->evaluate_feature(SlUpscaleAbi::FEATURE_DLSS_NR, payload->frame_index, tags, 2, vk_cmd, payload->generation);
		}
		memdelete(payload);
	}
}
#endif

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

#ifdef VULKAN_ENABLED
static uint32_t _vk_format_to_ffx(uint32_t p_vk_format) {
	switch (VkFormat(p_vk_format)) {
		case VK_FORMAT_R8G8B8A8_UNORM:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
		case VK_FORMAT_R8G8B8A8_SRGB:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R8G8B8A8_SRGB;
		case VK_FORMAT_B8G8R8A8_UNORM:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_B8G8R8A8_UNORM;
		case VK_FORMAT_B8G8R8A8_SRGB:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_B8G8R8A8_SRGB;
		case VK_FORMAT_R16G16B16A16_SFLOAT:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R16G16B16A16_FLOAT;
		case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
			return FfxUpscaleAbi::FFX_API_SURFACE_FORMAT_R10G10B10A2_UNORM;
		default:
			return 0;
	}
}

static FfxUpscaleAbi::ffxReturnCode_t _fsr_fg_present_callback(
		FfxUpscaleAbi::ffxCallbackDescFrameGenerationPresent *p_params,
		void *p_userdata) {
	(void)p_params;
	(void)p_userdata;
	return FfxUpscaleAbi::FFX_API_RETURN_OK;
}

static FfxUpscaleAbi::ffxReturnCode_t _fsr_fg_dispatch_callback(
		FfxUpscaleAbi::ffxDispatchDescFrameGeneration *p_params,
		void *p_userdata) {
	(void)p_params;
	(void)p_userdata;
	return FfxUpscaleAbi::FFX_API_RETURN_OK;
}

static bool _fsr_fg_setup_hook_callback(
		void *p_user_data,
		void *p_vk_device,
		const void *p_create_info,
		const void *p_allocator,
		uint64_t *r_swapchain,
		void **r_context,
		FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK *r_fns) {
	UpscaleRuntime *self = static_cast<UpscaleRuntime *>(p_user_data);
	return self != nullptr && self->setup_fsr_fg_on_swapchain(p_vk_device, p_create_info, p_allocator, r_swapchain, r_context, r_fns);
}

struct FsrFgPreparePayload {
	FsrFfxBackend *backend = nullptr;
	FfxUpscaleAbi::ffxDispatchDescFrameGenerationPrepareV2 desc;
};

static void _fsr_fg_prepare_driver_callback(RDD *p_driver, RDD::CommandBufferID p_cmd_buf, void *p_userdata) {
	FsrFgPreparePayload *payload = static_cast<FsrFgPreparePayload *>(p_userdata);
	if (payload != nullptr) {
		void *vk_cmd = p_driver != nullptr ? reinterpret_cast<void *>(p_driver->get_resource_native_handle(RDD::DRIVER_RESOURCE_COMMAND_BUFFER, p_cmd_buf)) : nullptr;
		if (vk_cmd != nullptr && payload->backend != nullptr) {
			FfxUpscaleAbi::ffxDispatchDescFrameGenerationPrepareV2 desc = payload->desc;
			desc.commandList = vk_cmd;
			payload->backend->dispatch_fg_prepare(desc);
		}
		memdelete(payload);
	}
}
#endif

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
	hook_cfg.fsr_fg_swapchain_active = false;
#ifdef VULKAN_ENABLED
	if (fsr_backend.is_fg_active() && fsr_backend.get_fg_swapchain_functions(hook_cfg.fsr_swapchain_fns)) {
		hook_cfg.fsr_fg_swapchain_context = fsr_backend.get_fg_swapchain_context();
		hook_cfg.fsr_fg_swapchain_active = hook_cfg.fsr_fg_swapchain_context != nullptr;
	}
	if ((p_cfg.frame_gen == GardenUpscaling::FrameGenTech::Fsr3Fg || p_cfg.frame_gen == GardenUpscaling::FrameGenTech::Fsr4Fg) && fsr_backend.is_initialized()) {
		fsr_fg_wants_fsr4 = (p_cfg.frame_gen == GardenUpscaling::FrameGenTech::Fsr4Fg);
		hook_cfg.fsr_fg_setup_fn = &_fsr_fg_setup_hook_callback;
		hook_cfg.fsr_fg_setup_user_data = this;
	}
#endif

	const bool needs_hook = hook_cfg.sl_dlssg_active || hook_cfg.anti_lag_active || hook_cfg.fsr_fg_swapchain_active || hook_cfg.fsr_fg_setup_fn != nullptr;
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

bool UpscaleRuntime::is_fsr_upscale_ready() const {
	if (shutting_down.load(std::memory_order_acquire)) {
		return false;
	}
	return fsr_backend.is_initialized() && fsr_backend.is_upscale_active();
}

bool UpscaleRuntime::dispatch_fsr_upscale(const FsrUpscaleFrameInput &p_input) {
#ifdef VULKAN_ENABLED
	if (!is_fsr_upscale_ready()) {
		return false;
	}
	RenderingDevice *rd = RenderingDevice::get_singleton();
	if (rd == nullptr || p_input.render_size.x <= 0 || p_input.render_size.y <= 0 || p_input.upscale_size.x <= 0 || p_input.upscale_size.y <= 0) {
		return false;
	}

	FsrUpscaleDispatchPayload *payload = memnew(FsrUpscaleDispatchPayload);
	payload->backend = &fsr_backend;
	payload->desc.header.type = FfxUpscaleAbi::FFX_API_DISPATCH_DESC_TYPE_UPSCALE;

	const uint32_t input_usage = FfxUpscaleAbi::FFX_API_RESOURCE_USAGE_READ_ONLY;
	const uint32_t input_state = FfxUpscaleAbi::FFX_API_RESOURCE_STATE_COMPUTE_READ;
	const uint32_t output_usage = FfxUpscaleAbi::FFX_API_RESOURCE_USAGE_UAV;
	const uint32_t output_state = FfxUpscaleAbi::FFX_API_RESOURCE_STATE_UNORDERED_ACCESS;

	const bool has_color = _make_fsr_resource(rd, p_input.color, input_usage, input_state, payload->desc.color);
	const bool has_depth = _make_fsr_resource(rd, p_input.depth, input_usage, input_state, payload->desc.depth);
	const bool has_mv = _make_fsr_resource(rd, p_input.motion_vectors, input_usage, input_state, payload->desc.motionVectors);
	const bool has_output = _make_fsr_resource(rd, p_input.output, output_usage, output_state, payload->desc.output);
	if (!has_color || !has_depth || !has_mv || !has_output) {
		memdelete(payload);
		return false;
	}
	const bool has_exposure = _make_fsr_resource(rd, p_input.exposure, input_usage, input_state, payload->desc.exposure);
	const bool has_reactive = _make_fsr_resource(rd, p_input.reactive, input_usage, input_state, payload->desc.reactive);
	(void)has_exposure;
	(void)has_reactive;

	payload->desc.jitterOffset.x = p_input.jitter_offset.x;
	payload->desc.jitterOffset.y = p_input.jitter_offset.y;
	payload->desc.motionVectorScale.x = p_input.motion_vector_scale.x;
	payload->desc.motionVectorScale.y = p_input.motion_vector_scale.y;
	payload->desc.renderSize.width = uint32_t(p_input.render_size.x);
	payload->desc.renderSize.height = uint32_t(p_input.render_size.y);
	payload->desc.upscaleSize.width = uint32_t(p_input.upscale_size.x);
	payload->desc.upscaleSize.height = uint32_t(p_input.upscale_size.y);
	payload->desc.enableSharpening = p_input.sharpness > 0.0f;
	payload->desc.sharpness = p_input.sharpness;
	payload->desc.frameTimeDelta = p_input.frame_time_delta;
	payload->desc.preExposure = p_input.pre_exposure;
	payload->desc.reset = p_input.reset;
	payload->desc.cameraNear = p_input.camera_near;
	payload->desc.cameraFar = p_input.camera_far;
	payload->desc.cameraFovAngleVertical = p_input.camera_fov_vertical;
	payload->desc.viewSpaceToMetersFactor = 0.0f;
	payload->desc.flags = 0;

	RD::CallbackResource cb_res[6];
	int cb_count = 0;
	cb_res[cb_count++] = { p_input.color, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
	cb_res[cb_count++] = { p_input.depth, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
	cb_res[cb_count++] = { p_input.motion_vectors, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
	if (has_exposure) {
		cb_res[cb_count++] = { p_input.exposure, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
	}
	if (has_reactive) {
		cb_res[cb_count++] = { p_input.reactive, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE };
	}
	cb_res[cb_count++] = { p_input.output, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE };

	if (rd->driver_callback_add(&_fsr_upscale_driver_callback, payload, VectorView<RD::CallbackResource>(cb_res, cb_count)) != OK) {
		memdelete(payload);
		return false;
	}
	return true;
#else
	(void)p_input;
	return false;
#endif
}

bool UpscaleRuntime::is_fsr_fg_ready() const {
#ifdef VULKAN_ENABLED
	if (shutting_down.load(std::memory_order_acquire)) {
		return false;
	}
	return fsr_backend.is_initialized() && fsr_backend.is_fg_active();
#else
	return false;
#endif
}

bool UpscaleRuntime::setup_fsr_fg_on_swapchain(
		void *p_vk_device,
		const void *p_create_info,
		const void *p_allocator,
		uint64_t *r_swapchain,
		void **r_context,
		FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK *r_fns) {
#ifdef VULKAN_ENABLED
	if (p_vk_device == nullptr || p_create_info == nullptr || r_swapchain == nullptr || r_context == nullptr || r_fns == nullptr || !fsr_backend.is_initialized()) {
		return false;
	}
	RenderingDevice *rd = RenderingDevice::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	const uint64_t queue_handle = rd->get_driver_resource(RD::DRIVER_RESOURCE_COMMAND_QUEUE, RID(), 0);
	const uint32_t queue_family = uint32_t(rd->get_driver_resource(RD::DRIVER_RESOURCE_QUEUE_FAMILY, RID(), 0));
	if (queue_handle == 0) {
		return false;
	}
	const UpscaleVulkanHandles vk = fsr_backend.get_vulkan_handles();

	FfxUpscaleAbi::VkQueueInfoFFXAPI queue_info = {};
	queue_info.queue = reinterpret_cast<FfxUpscaleAbi::FfxVkQueue>(uintptr_t(queue_handle));
	queue_info.familyIndex = queue_family;

	VkSwapchainKHR created_swapchain = VK_NULL_HANDLE;
	FfxUpscaleAbi::ffxCreateContextDescFrameGenerationSwapChainVK swap_desc = {};
	swap_desc.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_FGSWAPCHAIN_VK;
	swap_desc.physicalDevice = reinterpret_cast<FfxUpscaleAbi::FfxVkPhysicalDevice>(vk.vk_physical_device);
	swap_desc.device = reinterpret_cast<FfxUpscaleAbi::FfxVkDevice>(p_vk_device);
	swap_desc.swapchain = &created_swapchain;
	swap_desc.allocator = reinterpret_cast<FfxUpscaleAbi::FfxVkAllocationCallbacks *>(const_cast<void *>(p_allocator));
	swap_desc.createInfo = *reinterpret_cast<const VkSwapchainCreateInfoKHR *>(p_create_info);
	swap_desc.gameQueue = queue_info;
	swap_desc.asyncComputeQueue = queue_info;
	swap_desc.presentQueue = queue_info;
	swap_desc.imageAcquireQueue = queue_info;

	FfxUpscaleAbi::ffxQueryDescSwapchainReplacementFunctionsVK fns = {};
	if (!fsr_backend.create_fg_swapchain_context(swap_desc, fns)) {
		return false;
	}
	const uint32_t back_buffer_format = _vk_format_to_ffx(uint32_t(swap_desc.createInfo.imageFormat));
	if (back_buffer_format == 0 || swap_desc.createInfo.imageExtent.width == 0 || swap_desc.createInfo.imageExtent.height == 0) {
		return false;
	}

	FfxUpscaleAbi::ffxCreateContextDescFrameGeneration create_desc = {};
	create_desc.header.type = FfxUpscaleAbi::FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
	create_desc.flags = FfxUpscaleAbi::FFX_FRAMEGENERATION_ENABLE_HIGH_DYNAMIC_RANGE |
			FfxUpscaleAbi::FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED |
			FfxUpscaleAbi::FFX_FRAMEGENERATION_ENABLE_DEPTH_INFINITE;
	create_desc.displaySize.width = swap_desc.createInfo.imageExtent.width;
	create_desc.displaySize.height = swap_desc.createInfo.imageExtent.height;
	create_desc.maxRenderSize = create_desc.displaySize;
	create_desc.backBufferFormat = back_buffer_format;
	if (!fsr_backend.create_fg_context(create_desc, fsr_fg_wants_fsr4)) {
		return false;
	}

	FfxUpscaleAbi::ffxConfigureDescFrameGeneration cfg = {};
	cfg.header.type = FfxUpscaleAbi::FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
	cfg.swapChain = reinterpret_cast<void *>(created_swapchain);
	cfg.presentCallback = &_fsr_fg_present_callback;
	cfg.presentCallbackUserContext = this;
	cfg.frameGenerationCallback = &_fsr_fg_dispatch_callback;
	cfg.frameGenerationCallbackUserContext = this;
	cfg.frameGenerationEnabled = true;
	cfg.allowAsyncWorkloads = true;
	if (!fsr_backend.configure_fg(cfg)) {
		return false;
	}

	*r_swapchain = uint64_t(created_swapchain);
	*r_context = fsr_backend.get_fg_swapchain_context();
	*r_fns = fns;
	return *r_swapchain != 0 && *r_context != nullptr;
#else
	(void)p_vk_device;
	(void)p_create_info;
	(void)p_allocator;
	(void)r_swapchain;
	(void)r_context;
	(void)r_fns;
	return false;
#endif
}

bool UpscaleRuntime::dispatch_fsr_fg_prepare(const FsrUpscaleFrameInput &p_input) {
#ifdef VULKAN_ENABLED
	if (!is_fsr_fg_ready() || p_input.render_size.x <= 0 || p_input.render_size.y <= 0) {
		return false;
	}
	RenderingDevice *rd = RenderingDevice::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	FsrFgPreparePayload *payload = memnew(FsrFgPreparePayload);
	payload->backend = &fsr_backend;
	payload->desc.header.type = FfxUpscaleAbi::FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
	payload->desc.frameID = vulkan_hook.get_frame_index();
	payload->desc.renderSize.width = uint32_t(p_input.render_size.x);
	payload->desc.renderSize.height = uint32_t(p_input.render_size.y);
	payload->desc.jitterOffset.x = p_input.jitter_offset.x;
	payload->desc.jitterOffset.y = p_input.jitter_offset.y;
	payload->desc.motionVectorScale.x = p_input.motion_vector_scale.x;
	payload->desc.motionVectorScale.y = p_input.motion_vector_scale.y;
	payload->desc.frameTimeDelta = p_input.frame_time_delta;
	payload->desc.reset = p_input.reset;
	payload->desc.cameraNear = p_input.camera_near;
	payload->desc.cameraFar = p_input.camera_far;
	payload->desc.cameraFovAngleVertical = p_input.camera_fov_vertical;
	payload->desc.viewSpaceToMetersFactor = 0.0f;

	const bool has_depth = _make_fsr_resource(rd, p_input.depth, FfxUpscaleAbi::FFX_API_RESOURCE_USAGE_READ_ONLY, FfxUpscaleAbi::FFX_API_RESOURCE_STATE_COMPUTE_READ, payload->desc.depth);
	const bool has_mv = _make_fsr_resource(rd, p_input.motion_vectors, FfxUpscaleAbi::FFX_API_RESOURCE_USAGE_READ_ONLY, FfxUpscaleAbi::FFX_API_RESOURCE_STATE_COMPUTE_READ, payload->desc.motionVectors);
	if (!has_depth || !has_mv) {
		memdelete(payload);
		return false;
	}
	RD::CallbackResource cb_res[2] = {
		{ p_input.depth, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ p_input.motion_vectors, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE }
	};
	if (rd->driver_callback_add(&_fsr_fg_prepare_driver_callback, payload, VectorView<RD::CallbackResource>(cb_res, 2)) != OK) {
		memdelete(payload);
		return false;
	}
	return true;
#else
	(void)p_input;
	return false;
#endif
}

bool UpscaleRuntime::is_dlss_nr_ready() const {
	if (shutting_down.load(std::memory_order_acquire)) {
		return false;
	}
	return dlss_backend.is_initialized() && dlss_backend.is_dlss_nr_active();
}

bool UpscaleRuntime::dispatch_dlss_neural_rendering(RID p_color, RID p_output, Size2i p_size) {
#ifdef VULKAN_ENABLED
	if (!is_dlss_nr_ready() || p_size.x <= 0 || p_size.y <= 0) {
		return false;
	}
	RenderingDevice *rd = RenderingDevice::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	DlssNrDispatchPayload *payload = memnew(DlssNrDispatchPayload);
	payload->backend = &dlss_backend;
	payload->generation = dlss_backend.get_lifecycle_generation();
	payload->frame_index = uint32_t(vulkan_hook.get_frame_index());
	payload->extent.left = 0;
	payload->extent.top = 0;
	payload->extent.width = uint32_t(p_size.x);
	payload->extent.height = uint32_t(p_size.y);
	if (payload->generation == 0 || !_make_sl_resource(rd, p_color, p_size, 1u, payload->color) || !_make_sl_resource(rd, p_output, p_size, 1u, payload->output)) {
		memdelete(payload);
		return false;
	}
	RD::CallbackResource cb_res[2] = {
		{ p_color, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE },
		{ p_output, RD::CALLBACK_RESOURCE_TYPE_TEXTURE, RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE }
	};
	if (rd->driver_callback_add(&_dlss_nr_driver_callback, payload, VectorView<RD::CallbackResource>(cb_res, 2)) != OK) {
		memdelete(payload);
		return false;
	}
	return true;
#else
	(void)p_color;
	(void)p_output;
	(void)p_size;
	return false;
#endif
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
		if (resolved.frame_gen == GardenUpscaling::FrameGenTech::Fsr3Fg || resolved.frame_gen == GardenUpscaling::FrameGenTech::Fsr4Fg) {
			pending_dispatch = !fsr_backend.is_fg_active();
			active = configured && fsr_backend.is_fg_active();
			if (pending_dispatch && reason[0] == '\0') {
				reason = "Swapchain FG context not yet created.";
			}
		} else if (resolved.neural_rendering) {
			pending_dispatch = !dlss_backend.is_dlss_nr_active();
			active = configured && dlss_backend.is_dlss_nr_active();
			if (pending_dispatch && reason[0] == '\0') {
				reason = "DLSS 5 Neural Rendering is pending dispatch.";
			}
		} else if (resolved.upscaler != GardenUpscaling::UpscalerTech::None || resolved.ray_reconstruction) {
			pending_dispatch = true;
			active = false;
			if (configured && reason[0] == '\0') {
				reason = "Backend configured; waiting for live render-pass dispatch.";
			}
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
