/**************************************************************************/
/*  test_pt_ser_denoiser.cpp                                              */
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

#include "tests/test_macros.h"

TEST_FORCE_LINK(test_pt_ser_denoiser)

#ifdef RD_ENABLED

#include "servers/rendering/renderer_rd/environment/pt_denoiser.h"
#include "servers/rendering/rendering_device.h"

#ifdef VULKAN_ENABLED
#include "drivers/vulkan/vulkan_ser_types.h"
#endif

namespace TestPtSerDenoiser {

using RendererRD::PtDenoiser;

struct DummyBackendState {
	int dispatch_calls = 0;
	int release_calls = 0;
	bool succeed = true;
};

static bool dummy_dispatch(const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config, void *p_user_data) {
	DummyBackendState *st = static_cast<DummyBackendState *>(p_user_data);
	st->dispatch_calls++;
	return st->succeed && p_inputs.size.x > 0 && p_config.atrous_iterations >= 1;
}

static void dummy_release(void *p_user_data) {
	DummyBackendState *st = static_cast<DummyBackendState *>(p_user_data);
	st->release_calls++;
}

#ifdef VULKAN_ENABLED
TEST_CASE("[PT SER] VulkanSerCapabilities prefers EXT over NV, falls back to NV, and rejects non-reordering hints") {
	VulkanSerCapabilities caps;
	CHECK(VulkanSerCapabilities::resolve_mode(caps) == RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_NONE);

	caps.ext_extension_enabled = true;
	caps.ext_feature_supported = true;
	caps.ext_reorder_hint = VK_RAY_TRACING_INVOCATION_REORDER_MODE_NONE_EXT;
	caps.nv_extension_enabled = true;
	caps.nv_feature_supported = true;
	caps.nv_reorder_hint = VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_EXT;
	CHECK(VulkanSerCapabilities::resolve_mode(caps) == RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_NV);

	caps.ext_reorder_hint = VK_RAY_TRACING_INVOCATION_REORDER_MODE_REORDER_EXT;
	CHECK(VulkanSerCapabilities::resolve_mode(caps) == RenderingDeviceCommons::RAY_TRACING_INVOCATION_REORDER_MODE_EXT);

	VulkanSerDeviceChain chain;
	void *pnext = nullptr;
	chain.attach_device_create_pnext(caps, pnext);
	CHECK(pnext == &chain.ext_features);
	CHECK(chain.ext_features.sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT);
	CHECK(chain.ext_features.rayTracingInvocationReorder == VK_TRUE);

	caps.ext_extension_enabled = false;
	pnext = nullptr;
	chain.attach_device_create_pnext(caps, pnext);
	CHECK(pnext == &chain.nv_features);
	CHECK(chain.nv_features.sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_NV);
	CHECK(chain.nv_features.rayTracingInvocationReorder == VK_TRUE);
}
#endif

TEST_CASE("[PT Denoiser] Config sanitization, FrameInputs validation, and NRD/DLSS-RR hook ABI") {
	PtDenoiser::Config bad;
	bad.backend = PtDenoiser::BACKEND_MAX;
	bad.atrous_iterations = 99;
	bad.max_accum_frames = 0.0f;
	bad.firefly_clamp_k = -5.0f;
	const PtDenoiser::Config clean = PtDenoiser::Config::sanitized(bad);
	CHECK(clean.backend == PtDenoiser::BACKEND_NATIVE_REBLUR);
	CHECK(clean.atrous_iterations == 5u);
	CHECK(clean.max_accum_frames == doctest::Approx(1.0f));
	CHECK(clean.firefly_clamp_k == doctest::Approx(0.5f));

	bad.max_accum_frames = NAN;
	bad.max_radiance = INFINITY;
	const PtDenoiser::Config finite = PtDenoiser::Config::sanitized(bad);
	CHECK(finite.max_accum_frames == doctest::Approx(32.0f));
	CHECK(finite.max_radiance == doctest::Approx(65000.0f));

	PtDenoiser::FrameInputs empty_inputs;
	CHECK_FALSE(empty_inputs.is_valid_for_dispatch());

	PtDenoiser denoiser;
	PtDenoiser::Config nrd_cfg;
	nrd_cfg.backend = PtDenoiser::BACKEND_EXTERNAL_NRD;
	CHECK(denoiser.resolve_active_backend(nrd_cfg) == PtDenoiser::BACKEND_NATIVE_REBLUR);

	DummyBackendState nrd_state;
	PtDenoiser::ExternalBackendHook hook{ dummy_dispatch, dummy_release, &nrd_state };
	denoiser.register_external_backend(PtDenoiser::BACKEND_EXTERNAL_NRD, hook);
	CHECK(denoiser.has_external_backend(PtDenoiser::BACKEND_EXTERNAL_NRD));
	CHECK(denoiser.resolve_active_backend(nrd_cfg) == PtDenoiser::BACKEND_EXTERNAL_NRD);

	PtDenoiser::FrameInputs valid_inputs;
	valid_inputs.size = Size2i(1280, 720);
	valid_inputs.raw_diffuse = RID::from_uint64(1);
	valid_inputs.raw_specular = RID::from_uint64(2);
	valid_inputs.diffuse_albedo = RID::from_uint64(3);
	valid_inputs.specular_f0_rough = RID::from_uint64(4);
	valid_inputs.normal_roughness = RID::from_uint64(5);
	valid_inputs.depth = RID::from_uint64(6);
	valid_inputs.primary_mv = RID::from_uint64(7);
	valid_inputs.specular_mv = RID::from_uint64(8);
	valid_inputs.output_hdr = RID::from_uint64(9);
	CHECK(valid_inputs.is_valid_for_dispatch());
	CHECK(denoiser.denoise(valid_inputs, nrd_cfg));
	CHECK(nrd_state.dispatch_calls == 1);

	denoiser.register_external_backend(PtDenoiser::BACKEND_EXTERNAL_NRD, hook);
	CHECK(nrd_state.release_calls == 0);

	if (RD::get_singleton() == nullptr) {
		nrd_state.succeed = false;
		CHECK_FALSE(denoiser.denoise(valid_inputs, nrd_cfg));
		CHECK(nrd_state.dispatch_calls == 2);
	}

	denoiser.unregister_external_backend(PtDenoiser::BACKEND_EXTERNAL_NRD);
	CHECK_FALSE(denoiser.has_external_backend(PtDenoiser::BACKEND_EXTERNAL_NRD));
	CHECK(nrd_state.release_calls == 1);
}

} // namespace TestPtSerDenoiser

#endif
