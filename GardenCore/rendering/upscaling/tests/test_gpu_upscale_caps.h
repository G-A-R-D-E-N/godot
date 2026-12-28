/**************************************************************************/
/*  test_gpu_upscale_caps.h                                               */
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

#include "GardenCore/rendering/upscaling/gpu_upscale_caps.h"

#include "tests/test_macros.h"

namespace TestGpuUpscaleCaps {

using namespace GardenUpscaling;

static UpscaleRuntimeProbes make_all_probes_present(bool p_anti_lag = true) {
	UpscaleRuntimeProbes p;
	p.has_streamline_interposer = true;
	p.has_dlss_sr = true;
	p.has_dlss_rr = true;
	p.has_dlss_fg = true;
	p.has_dlss_nr = true;
	p.has_reflex = true;
	p.sl_dlssg_max_frames_to_generate = 3;
	p.sl_dlssg_dynamic_mfg = true;
	p.has_ffx_vk_loader = true;
	p.has_ffx_fsr3_sr = true;
	p.has_ffx_fsr4_sr = true;
	p.has_ffx_fsr3_fg = true;
	p.has_ffx_fsr4_fg = true;
	p.has_vk_amd_anti_lag = p_anti_lag;
	return p;
}

TEST_CASE("[GardenCore][Upscaling] Architecture matrix by exact PCI IDs") {
	const UpscaleRuntimeProbes all = make_all_probes_present(true);

	for (uint32_t dev_id : { 0x2C05u, 0x2B85u, 0x2D83u, 0x2F06u }) {
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x10DEu, dev_id, "Ignored Name", all);
		CHECK(c.vendor == GpuVendor::Nvidia);
		CHECK(c.architecture == GpuArchitecture::NvidiaBlackwell);
		CHECK_FALSE(c.used_name_fallback);
		CHECK(c.probe_dlss_nr_supported);
		CHECK_FALSE(c.supports_dlss_5_nr);
		CHECK(c.supports_dlss_mfg_3x_4x);
		CHECK(c.supports_dlss_fg_2x);
		CHECK(c.supports_dlss_4_5_sr);
		CHECK(c.supports_dlss_4_5_rr);
		CHECK(c.supports_reflex);
		CHECK(c.supports_fsr3_sr);
		CHECK(c.supports_fsr3_fg);
		CHECK_FALSE(c.supports_fsr4_sr);
		CHECK_FALSE(c.supports_fsr4_fg);
		CHECK_FALSE(c.supports_anti_lag_2);
		CHECK(c.max_frame_gen_multiplier == 4u);
		CHECK(resolve_dlss_rr_preset(c) == DlssRrPresetKind::PresetF);
	}

	for (uint32_t dev_id : { 0x2684u, 0x2689u, 0x2786u, 0x27BAu }) {
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x10DEu, dev_id, "RTX 5090 Spoof", all);
		CHECK(c.architecture == GpuArchitecture::NvidiaAda);
		CHECK_FALSE(c.used_name_fallback);
		CHECK_FALSE(c.probe_dlss_nr_supported);
		CHECK_FALSE(c.supports_dlss_5_nr);
		CHECK_FALSE(c.supports_dlss_mfg_3x_4x);
		CHECK(c.supports_dlss_fg_2x);
		CHECK(c.supports_dlss_4_5_sr);
		CHECK(c.supports_dlss_4_5_rr);
		CHECK(c.supports_reflex);
		CHECK(c.max_frame_gen_multiplier == 2u);
		CHECK(resolve_dlss_rr_preset(c) == DlssRrPresetKind::PresetF);
	}

	for (uint32_t dev_id : { 0x2206u, 0x28E3u }) {
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x10DEu, dev_id, "NVIDIA Ampere", all);
		CHECK(c.architecture == GpuArchitecture::NvidiaAmpere);
		CHECK_FALSE(c.supports_dlss_5_nr);
		CHECK_FALSE(c.supports_dlss_mfg_3x_4x);
		CHECK_FALSE(c.supports_dlss_fg_2x);
		CHECK(c.supports_dlss_4_5_sr);
		CHECK(c.supports_dlss_4_5_rr);
		CHECK(c.supports_reflex);
		CHECK(resolve_dlss_rr_preset(c) == DlssRrPresetKind::PresetF);
	}

	for (uint32_t dev_id : { 0x25A6u, 0x25AAu, 0x26B5u, 0x26B9u, 0x27B8u, 0x1EB8u, 0x1F09u, 0x2200u }) {
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x10DEu, dev_id, "NVIDIA Non-Gaming", all);
		CHECK(c.architecture == GpuArchitecture::NvidiaOlder);
		CHECK_FALSE(c.supports_dlss_4_5_sr);
		CHECK_FALSE(c.supports_dlss_4_5_rr);
		CHECK_FALSE(c.supports_reflex);
	}

	{
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x10DEu, 0x1E07u, "NVIDIA GeForce RTX 2080 Ti", all);
		CHECK(c.architecture == GpuArchitecture::NvidiaTuring);
		CHECK_FALSE(c.supports_dlss_fg_2x);
		CHECK(c.supports_dlss_4_5_sr);
		CHECK(c.supports_dlss_4_5_rr);
		CHECK(c.supports_reflex);
		CHECK(resolve_dlss_rr_preset(c) == DlssRrPresetKind::PresetF);
	}

	for (uint32_t dev_id : { 0x2182u, 0x1F0Au }) {
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x10DEu, dev_id, "NVIDIA GeForce GTX", all);
		CHECK(c.architecture == GpuArchitecture::NvidiaOlder);
		CHECK_FALSE(c.supports_dlss_4_5_sr);
		CHECK_FALSE(c.supports_dlss_4_5_rr);
		CHECK_FALSE(c.supports_dlss_fg_2x);
		CHECK_FALSE(c.supports_reflex);
		CHECK(c.supports_fsr3_sr);
		CHECK(c.supports_fsr3_fg);
		CHECK(resolve_dlss_rr_preset(c) == DlssRrPresetKind::Default);
	}

	for (uint32_t dev_id : { 0x7550u, 0x7590u }) {
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x1002u, dev_id, "AMD Radeon RX 9000", all);
		CHECK(c.vendor == GpuVendor::Amd);
		CHECK(c.architecture == GpuArchitecture::AmdRdna4);
		CHECK(c.supports_fsr4_sr);
		CHECK(c.supports_fsr4_fg);
		CHECK(c.supports_fsr3_sr);
		CHECK(c.supports_fsr3_fg);
		CHECK(c.supports_anti_lag_2);
		CHECK_FALSE(c.supports_dlss_4_5_sr);
		CHECK_FALSE(c.supports_dlss_5_nr);
		CHECK_FALSE(c.supports_reflex);

		const UpscaleCapabilities no_al = evaluate_upscale_capabilities(0x1002u, dev_id, "AMD Radeon RX 9000", make_all_probes_present(false));
		CHECK_FALSE(no_al.supports_anti_lag_2);
	}

	for (uint32_t dev_id : { 0x744Cu, 0x73F0u, 0x744Bu, 0x749Fu }) {
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x1002u, dev_id, "AMD Radeon RX 7000", all);
		CHECK(c.architecture == GpuArchitecture::AmdRdna3);
		CHECK_FALSE(c.supports_fsr4_sr);
		CHECK(c.supports_fsr3_sr);
		CHECK(c.supports_anti_lag_2);
	}

	for (uint32_t dev_id : { 0x73BFu, 0x7421u, 0x7424u, 0x743Fu }) {
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x1002u, dev_id, "AMD Radeon RX 6000", all);
		CHECK(c.architecture == GpuArchitecture::AmdRdna2);
		CHECK_FALSE(c.supports_fsr4_sr);
		CHECK_FALSE(c.supports_fsr4_fg);
		CHECK(c.supports_fsr3_sr);
		CHECK(c.supports_fsr3_fg);
		CHECK(c.supports_anti_lag_2);
	}

	{
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x1002u, 0x7591u, "AMD Unknown", all);
		CHECK(c.architecture == GpuArchitecture::AmdOlder);
		CHECK_FALSE(c.supports_fsr4_sr);
	}

	for (uint32_t dev_id : { 0xE20Bu, 0x5698u, 0x56BEu, 0x56BFu }) {
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x8086u, dev_id, "Intel Arc", all);
		CHECK(c.vendor == GpuVendor::Intel);
		CHECK(c.architecture == GpuArchitecture::IntelArc);
		CHECK(c.supports_fsr3_sr);
		CHECK_FALSE(c.supports_fsr4_sr);
		CHECK_FALSE(c.supports_anti_lag_2);
	}

	{
		const UpscaleCapabilities c = evaluate_upscale_capabilities(0x8086u, 0x56C0u, "Intel Data Center GPU Flex 170", all);
		CHECK(c.vendor == GpuVendor::Intel);
		CHECK(c.architecture == GpuArchitecture::IntelOther);
	}
}

TEST_CASE("[GardenCore][Upscaling] Fallback scoping, workstation names, Reflex gating, and clamping") {
	const UpscaleRuntimeProbes all = make_all_probes_present(true);

	const UpscaleCapabilities cross = evaluate_upscale_capabilities(0x10DEu, 0, "AMD Radeon RX 9070 XT", all);
	CHECK(cross.used_name_fallback);
	CHECK(cross.vendor == GpuVendor::Nvidia);
	CHECK(cross.architecture == GpuArchitecture::Unknown);
	CHECK_FALSE(cross.supports_fsr4_sr);
	CHECK_FALSE(cross.supports_anti_lag_2);

	CHECK(classify_gpu_architecture(0x10DEu, 0, "NVIDIA Quadro RTX 5000") == GpuArchitecture::NvidiaTuring);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "NVIDIA Quadro RTX 4000") == GpuArchitecture::NvidiaTuring);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 6000 Ada Generation") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "NVIDIA RTX 5000 Ada Generation") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 4500 Ada") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 4000 SFF Ada Generation") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 3500 Ada Laptop GPU") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 2000 Ada") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 1000 Ada") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 500 Ada") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 5000 (Ada)") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 5000-Ada") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 6000 (Ada)") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 4000-Ada") == GpuArchitecture::NvidiaAda);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 5000 Blackwell") == GpuArchitecture::NvidiaBlackwell);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 5090 Adapter") == GpuArchitecture::NvidiaBlackwell);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "Quadro RTX 5000") == GpuArchitecture::NvidiaTuring);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "L40 Ada") == GpuArchitecture::NvidiaOlder);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 6000") == GpuArchitecture::Unknown);
	{
		bool used_fb = false;
		CHECK(classify_gpu_architecture(0x10DEu, 0u, "RTX 6000 Ada Generation", &used_fb) == GpuArchitecture::NvidiaAda);
		CHECK(used_fb);
	}
	CHECK(classify_gpu_architecture(0x10DEu, 0, "NVIDIA RTX A6000") == GpuArchitecture::NvidiaAmpere);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "NVIDIA RTX 3050Ti Laptop GPU") == GpuArchitecture::NvidiaAmpere);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "Microsoft Basic Render Adapter") == GpuArchitecture::Unknown);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "NVIDIA GeForce MX570") == GpuArchitecture::NvidiaOlder);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 50") == GpuArchitecture::Unknown);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 50000") == GpuArchitecture::Unknown);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "Turing GTX1650") == GpuArchitecture::NvidiaOlder);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "NVIDIA L40S Ada") == GpuArchitecture::NvidiaOlder);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "NVIDIA GB200") == GpuArchitecture::NvidiaOlder);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX 3050 A Laptop GPU (AD107M)") == GpuArchitecture::NvidiaAmpere);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "NVIDIA TITAN RTX") == GpuArchitecture::NvidiaTuring);
	CHECK(classify_gpu_architecture(0x10DEu, 0, "RTX5090XTX") == GpuArchitecture::Unknown);
	CHECK(classify_gpu_architecture(0x1002u, 0, "RX 90000") == GpuArchitecture::Unknown);
	CHECK(classify_gpu_architecture(0x1002u, 0, "RX9070Ti") == GpuArchitecture::Unknown);

	UpscaleRuntimeProbes max_overflow = all;
	max_overflow.sl_dlssg_max_frames_to_generate = 0xFFFFFFFFu;
	const UpscaleCapabilities ovf = evaluate_upscale_capabilities(0x10DEu, 0x2C05u, "RTX 5070 Ti", max_overflow);
	CHECK(ovf.max_dlss_mfg_frames == 3u);
	CHECK(ovf.max_frame_gen_multiplier == 4u);

	UpscaleRuntimeProbes no_reflex = all;
	no_reflex.has_reflex = false;
	const UpscaleCapabilities fg_no_reflex = evaluate_upscale_capabilities(0x10DEu, 0x2C05u, "RTX 5070 Ti", no_reflex);
	CHECK_FALSE(fg_no_reflex.supports_dlss_fg_2x);
	CHECK_FALSE(fg_no_reflex.supports_dlss_mfg_3x_4x);
	CHECK(fg_no_reflex.dlss_fg_reason[0] != '\0');

	UpscaleRuntimeProbes zero_fg = all;
	zero_fg.sl_dlssg_max_frames_to_generate = 0;
	const UpscaleCapabilities fg_zero = evaluate_upscale_capabilities(0x10DEu, 0x2C05u, "RTX 5070 Ti", zero_fg);
	CHECK_FALSE(fg_zero.supports_dlss_fg_2x);
	CHECK_FALSE(fg_zero.supports_dlss_mfg_3x_4x);

	UpscaleRuntimeProbes cap_3x = all;
	cap_3x.sl_dlssg_max_frames_to_generate = 2;
	const UpscaleCapabilities bw_3x = evaluate_upscale_capabilities(0x10DEu, 0x2C05u, "RTX 5070 Ti", cap_3x);
	CHECK(bw_3x.supports_dlss_mfg_3x_4x);
	UpscaleRequest req_4x;
	req_4x.frame_gen = FrameGenTech::DlssFg;
	req_4x.frame_gen_multiplier = 4;
	const UpscaleResolvedConfig clamped_3x = clamp_request(bw_3x, req_4x);
	CHECK(clamped_3x.fallback_applied);
	CHECK(clamped_3x.frame_gen_multiplier == 3u);
	CHECK(clamped_3x.fallback_reason[0] != '\0');

	const UpscaleRuntimeProbes none;
	const UpscaleCapabilities no_dll = evaluate_upscale_capabilities(0x10DEu, 0x2C05u, "RTX 5070 Ti", none);
	UpscaleRequest req;
	req.upscaler = UpscalerTech::Dlss45;
	req.frame_gen = FrameGenTech::DlssFg;
	req.frame_gen_multiplier = 4;
	req.neural_rendering = true;
	req.ray_reconstruction = true;
	req.low_latency = LowLatencyTech::NvidiaReflexBoost;

	const UpscaleResolvedConfig clamped = clamp_request(no_dll, req);
	CHECK(clamped.fallback_applied);
	CHECK(clamped.upscaler == UpscalerTech::None);
	CHECK(clamped.frame_gen == FrameGenTech::None);
	CHECK(clamped.frame_gen_multiplier == 1u);
	CHECK_FALSE(clamped.neural_rendering);
	CHECK_FALSE(clamped.ray_reconstruction);
	CHECK(clamped.low_latency == LowLatencyTech::None);

	const UpscaleCapabilities bw_all = evaluate_upscale_capabilities(0x10DEu, 0x2C05u, "RTX 5070 Ti", all);
	const UpscaleCapabilities rdna4_all = evaluate_upscale_capabilities(0x1002u, 0x7550u, "AMD Radeon RX 9070", all);
	for (uint32_t off_mult : { 0u, 1u }) {
		UpscaleRequest off_dlss;
		off_dlss.frame_gen = FrameGenTech::DlssFg;
		off_dlss.frame_gen_multiplier = off_mult;
		off_dlss.frame_gen_dynamic = true;
		const UpscaleResolvedConfig res_dlss = clamp_request(bw_all, off_dlss);
		CHECK(res_dlss.frame_gen == FrameGenTech::None);
		CHECK(res_dlss.frame_gen_multiplier == 1u);
		CHECK_FALSE(res_dlss.frame_gen_dynamic);
		CHECK_FALSE(res_dlss.fallback_applied);

		UpscaleRequest off_fsr4;
		off_fsr4.frame_gen = FrameGenTech::Fsr4Fg;
		off_fsr4.frame_gen_multiplier = off_mult;
		const UpscaleResolvedConfig res_fsr4 = clamp_request(rdna4_all, off_fsr4);
		CHECK(res_fsr4.frame_gen == FrameGenTech::None);
		CHECK(res_fsr4.frame_gen_multiplier == 1u);
		CHECK_FALSE(res_fsr4.fallback_applied);

		UpscaleRequest off_fsr3;
		off_fsr3.frame_gen = FrameGenTech::Fsr3Fg;
		off_fsr3.frame_gen_multiplier = off_mult;
		const UpscaleResolvedConfig res_fsr3 = clamp_request(bw_all, off_fsr3);
		CHECK(res_fsr3.frame_gen == FrameGenTech::None);
		CHECK(res_fsr3.frame_gen_multiplier == 1u);
		CHECK_FALSE(res_fsr3.fallback_applied);
	}
	{
		UpscaleRequest req_2x;
		req_2x.frame_gen = FrameGenTech::DlssFg;
		req_2x.frame_gen_multiplier = 2u;
		const UpscaleResolvedConfig res_2x = clamp_request(bw_all, req_2x);
		CHECK(res_2x.frame_gen == FrameGenTech::DlssFg);
		CHECK(res_2x.frame_gen_multiplier == 2u);
		CHECK_FALSE(res_2x.fallback_applied);
	}
}

} // namespace TestGpuUpscaleCaps
