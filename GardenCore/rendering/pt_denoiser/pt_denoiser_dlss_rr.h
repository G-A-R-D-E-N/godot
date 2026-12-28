/**************************************************************************/
/*  pt_denoiser_dlss_rr.h                                                 */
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

#include "GardenCore/rendering/pt_denoiser/pt_denoiser.h"
#include "GardenCore/rendering/pt_denoiser/pt_denoiser_sl_abi.h"

#include "core/math/projection.h"
#include "core/math/vector2i.h"
#include "core/string/ustring.h"
#include "servers/rendering/rendering_device.h"

class PtDlssRrPackShaderRD;

namespace RendererRD {

class PtDenoiserDlssRr {
public:
	static PtDenoiser::ExternalBackendHook create_hook();
	static void shutdown_process();

	PtDenoiserDlssRr();
	~PtDenoiserDlssRr();
	PtDenoiserDlssRr(const PtDenoiserDlssRr &) = delete;
	PtDenoiserDlssRr &operator=(const PtDenoiserDlssRr &) = delete;

	bool dispatch(const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config);
	void release();

private:
	struct PackParamsUbo {
		float clip_to_prev_clip[16];
		float inv_size[2];
		uint32_t width;
		uint32_t height;
		uint32_t has_emission;
		float max_radiance;
		uint32_t use_matrices;
		uint32_t additive;
	};

	static_assert(sizeof(PackParamsUbo) == 96);

	void *dll_handle = nullptr;
	String plugin_dir;
	bool load_attempted = false;
	bool sl_initialized = false;
	bool sl_device_bound = false;
	bool banner_printed = false;
	bool viewport_failed = false;
	uint32_t frame_counter = 0;
	// Streamline keys DLSS-RR history and options by viewport, so each render
	// buffer's denoiser gets its own handle for its whole lifetime.
	uint32_t viewport_id = 0;

	SlAbi::SlInitFn fn_sl_init = nullptr;
	SlAbi::SlShutdownFn fn_sl_shutdown = nullptr;
	SlAbi::SlSetVulkanInfoFn fn_sl_set_vulkan_info = nullptr;
	SlAbi::SlIsFeatureSupportedFn fn_sl_is_feature_supported = nullptr;
	SlAbi::SlGetNewFrameTokenFn fn_sl_get_new_frame_token = nullptr;
	SlAbi::SlSetConstantsFn fn_sl_set_constants = nullptr;
	SlAbi::SlSetTagForFrameFn fn_sl_set_tag_for_frame = nullptr;
	SlAbi::SlEvaluateFeatureFn fn_sl_evaluate_feature = nullptr;
	SlAbi::SlGetFeatureFunctionFn fn_sl_get_feature_function = nullptr;
	SlAbi::SlDLSSDSetOptionsFn fn_sl_dlssd_set_options = nullptr;
	SlAbi::SlHookVkPresentFn fn_sl_hook_vk_present = nullptr;
	SlAbi::SlHookVkAfterPresentFn fn_sl_hook_vk_after_present = nullptr;
	SlAbi::SlFreeResourcesFn fn_sl_free_resources = nullptr;

	Size2i allocated_size;
	PtDlssRrPackShaderRD *pack_shader = nullptr;
	RID pack_version;
	RID pack_pipeline;
	RID add_emission_pipeline;
	RID pack_ubo;
	RID sampler_nearest;
	RID in_color;
	RID in_normals;
	RID in_roughness;
	RID in_spec_hit_dist;
	RID in_mv;
	SlAbi::Resource res_in_mv;
	SlAbi::Resource res_in_color;
	SlAbi::Resource res_in_normals;
	SlAbi::Resource res_in_roughness;
	SlAbi::Resource res_in_spec_hit_dist;
	RID out_color;
	RID dummy_black;
	RID eval_status_buf;
	RID eval_ok_src_buf;

	bool _load_library();
	bool _resolve_symbols();
	bool _init_streamline(RD *p_rd);
	bool _ensure_pack_pipeline(RD *p_rd);
	bool _sync_textures(RD *p_rd, const Size2i &p_size);
	void _release_textures(RD *p_rd);
	bool _dispatch_pack(RD *p_rd, const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config, const Projection &p_clip_to_prev);
	RID _prepare_add_emission_set(const PtDenoiser::FrameInputs &p_inputs);
	void _dispatch_add_emission(RD *p_rd, const PtDenoiser::FrameInputs &p_inputs, RID p_set);
	SlAbi::Resource _make_vk_resource(RD *p_rd, RID p_tex, const Size2i &p_size, uint32_t p_vk_layout) const;
	static bool _hook_dispatch(const PtDenoiser::FrameInputs &p_inputs, const PtDenoiser::Config &p_config, void *p_user_data);
	static void _hook_release(void *p_user_data);
};

} // namespace RendererRD
