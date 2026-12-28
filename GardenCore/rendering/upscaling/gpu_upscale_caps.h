/**************************************************************************/
/*  gpu_upscale_caps.h                                                    */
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
#include <string_view>

namespace GardenUpscaling {

enum class GpuVendor : uint32_t {
	Unknown = 0,
	Nvidia = 0x10DEu,
	Amd = 0x1002u,
	Intel = 0x8086u,
	Other = 0xFFFFFFFFu,
};

enum class GpuArchitecture : uint32_t {
	Unknown = 0,
	NvidiaBlackwell,
	NvidiaAda,
	NvidiaAmpere,
	NvidiaTuring,
	NvidiaOlder,
	AmdRdna4,
	AmdRdna3,
	AmdRdna2,
	AmdOlder,
	IntelArc,
	IntelOther,
};

enum class UpscalerTech : uint32_t {
	None = 0,
	Fsr3,
	Fsr4,
	Dlss45,
};

enum class UpscaleQuality : uint32_t {
	NativeAA = 0,
	Quality = 1,
	Balanced = 2,
	Performance = 3,
	UltraPerformance = 4,
};

enum class FrameGenTech : uint32_t {
	None = 0,
	Fsr3Fg,
	Fsr4Fg,
	DlssFg,
};

enum class LowLatencyTech : uint32_t {
	None = 0,
	NvidiaReflex,
	NvidiaReflexBoost,
	AmdAntiLag2,
};

enum class DlssRrPresetKind : uint32_t {
	Default = 0,
	PresetD = 4,
	PresetE = 5,
	PresetF = 6,
};

struct UpscaleRuntimeProbes {
	bool has_streamline_interposer = false;
	bool has_dlss_sr = false;
	bool has_dlss_rr = false;
	bool has_dlss_fg = false;
	bool has_dlss_nr = false;
	bool has_reflex = false;
	uint32_t sl_dlssg_max_frames_to_generate = 0; // 1 -> 2x, 2 -> 3x, 3 -> 4x
	bool sl_dlssg_dynamic_mfg = false;

	bool has_ffx_vk_loader = false;
	bool has_ffx_fsr3_sr = false;
	bool has_ffx_fsr4_sr = false;
	bool has_ffx_fsr3_fg = false;
	bool has_ffx_fsr4_fg = false;
	bool has_vk_amd_anti_lag = false;
};

struct UpscaleCapabilities {
	GpuVendor vendor = GpuVendor::Unknown;
	GpuArchitecture architecture = GpuArchitecture::Unknown;
	uint32_t vendor_id = 0;
	uint32_t device_id = 0;
	bool used_name_fallback = false;

	// Hardware eligibility (architecture matrix).
	bool hw_dlss_4_5_sr = false;
	bool hw_dlss_4_5_rr = false;
	bool hw_dlss_fg_2x = false;
	bool hw_dlss_mfg_3x_4x = false;
	bool hw_dlss_5_nr = false;
	bool hw_reflex = false;
	bool hw_fsr3_sr = true;
	bool hw_fsr3_fg = true;
	bool hw_fsr4_sr = false;
	bool hw_fsr4_fg = false;
	bool hw_anti_lag_2 = false;

	// Runtime availability (hardware eligible AND probed runtime/driver present).
	bool supports_dlss_4_5_sr = false;
	bool supports_dlss_4_5_rr = false;
	bool supports_dlss_fg_2x = false;
	bool supports_dlss_mfg_3x_4x = false;
	bool supports_dlss_5_nr = false;
	bool probe_dlss_nr_supported = false;
	bool supports_reflex = false;
	bool supports_fsr3_sr = false;
	bool supports_fsr3_fg = false;
	bool supports_fsr4_sr = false;
	bool supports_fsr4_fg = false;
	bool supports_anti_lag_2 = false;

	uint32_t max_dlss_mfg_frames = 0; // max numFramesToGenerate (1=2x, 3=4x)
	uint32_t max_frame_gen_multiplier = 1; // 1=off, 2=2x, 3=3x, 4=4x
	bool dynamic_mfg_supported = false;

	// Human-readable tooltip reasons when a feature is locked or unavailable.
	const char *dlss_sr_reason = "";
	const char *dlss_rr_reason = "";
	const char *dlss_fg_reason = "";
	const char *dlss_mfg_reason = "";
	const char *dlss_nr_reason = "";
	const char *reflex_reason = "";
	const char *fsr3_sr_reason = "";
	const char *fsr3_fg_reason = "";
	const char *fsr4_sr_reason = "";
	const char *fsr4_fg_reason = "";
	const char *anti_lag_2_reason = "";
};

struct UpscaleRequest {
	UpscalerTech upscaler = UpscalerTech::None;
	UpscaleQuality quality = UpscaleQuality::Quality;
	FrameGenTech frame_gen = FrameGenTech::None;
	uint32_t frame_gen_multiplier = 1; // 1=off, 2=2x, 3=3x, 4=4x
	bool frame_gen_dynamic = false;
	LowLatencyTech low_latency = LowLatencyTech::None;
	bool neural_rendering = false; // DLSS 5 NR (RTX 50-series + runtime plugin)
	bool ray_reconstruction = false; // DLSS 4.5 RR (Preset F on RTX 20/30/40/50)
	float sharpness = 0.0f;
};

struct UpscaleResolvedConfig {
	UpscalerTech upscaler = UpscalerTech::None;
	UpscaleQuality quality = UpscaleQuality::Quality;
	FrameGenTech frame_gen = FrameGenTech::None;
	uint32_t frame_gen_multiplier = 1;
	bool frame_gen_dynamic = false;
	LowLatencyTech low_latency = LowLatencyTech::None;
	bool neural_rendering = false;
	bool ray_reconstruction = false;
	DlssRrPresetKind dlss_rr_preset = DlssRrPresetKind::Default;
	float sharpness = 0.0f;
	bool fallback_applied = false;
	const char *fallback_reason = "";
};

GpuVendor classify_gpu_vendor(uint32_t p_vendor_id);
GpuArchitecture classify_gpu_architecture(uint32_t p_vendor_id, uint32_t p_device_id, std::string_view p_device_name, bool *r_used_name_fallback = nullptr);

UpscaleCapabilities evaluate_upscale_capabilities(
		uint32_t p_vendor_id,
		uint32_t p_device_id,
		std::string_view p_device_name,
		const UpscaleRuntimeProbes &p_probes);

DlssRrPresetKind resolve_dlss_rr_preset(const UpscaleCapabilities &p_caps, DlssRrPresetKind p_requested = DlssRrPresetKind::PresetF);

UpscaleResolvedConfig clamp_request(const UpscaleCapabilities &p_caps, const UpscaleRequest &p_request);

const char *gpu_vendor_name(GpuVendor p_vendor);
const char *gpu_architecture_name(GpuArchitecture p_arch);

} // namespace GardenUpscaling
