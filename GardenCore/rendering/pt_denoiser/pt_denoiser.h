/**************************************************************************/
/*  pt_denoiser.h                                                         */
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

#include "core/math/vector2i.h"
#include "servers/rendering/rendering_device.h"

class PtDenoiseTemporalShaderRD;
class PtDenoiseAtrousShaderRD;
class PtDenoiseRemodulateShaderRD;

namespace RendererRD {

class PtDenoiser {
public:
	enum Backend {
		BACKEND_NATIVE_REBLUR = 0,
		BACKEND_EXTERNAL_NRD = 1,
		BACKEND_EXTERNAL_DLSS_RR = 2,
		BACKEND_MAX = 3,
	};

	struct Config {
		Backend backend = BACKEND_NATIVE_REBLUR;
		uint32_t atrous_iterations = 4;
		float max_accum_frames = 32.0f;
		float disocclusion_normal_cos = 0.85f;
		float disocclusion_depth_rel = 0.05f;
		float firefly_clamp_k = 2.5f;
		float fast_history_weight = 0.25f;
		float phi_normal = 64.0f;
		float phi_depth = 1.5f;
		float phi_luma = 4.0f;
		float max_radiance = 65000.0f;

		static Config sanitized(const Config &p_cfg);
	};

	struct FrameInputs {
		Size2i size;
		RID raw_diffuse;
		RID raw_specular;
		RID diffuse_albedo;
		RID specular_f0_rough;
		RID normal_roughness;
		RID depth;
		RID primary_mv;
		RID specular_mv;
		RID emission;
		RID output_hdr;
		RID luminance_texture;
		float auto_exposure_scale = 0.4f;
		float luminance_multiplier = 1.0f;
		bool history_reset = false;
		bool unified_direct = false;
		uint32_t frame_index = 0;
		bool matrices_valid = false;
		float view_to_clip[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		float view_to_clip_prev[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		float world_to_view[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		float world_to_view_prev[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
		float camera_jitter[2] = { 0.0f, 0.0f };
		float camera_jitter_prev[2] = { 0.0f, 0.0f };
		float camera_near = 0.05f;
		float camera_far = 4000.0f;
		float camera_fov = 1.0472f;
		float camera_pos[3] = { 0.0f, 0.0f, 0.0f };
		float camera_up[3] = { 0.0f, 1.0f, 0.0f };
		float camera_right[3] = { 1.0f, 0.0f, 0.0f };
		float camera_fwd[3] = { 0.0f, 0.0f, -1.0f };

		bool is_valid_for_dispatch() const;
	};

	struct ExternalBackendHook {
		typedef bool (*DispatchFn)(const FrameInputs &p_inputs, const Config &p_config, void *p_user_data);
		typedef void (*ReleaseFn)(void *p_user_data);

		DispatchFn dispatch = nullptr;
		ReleaseFn release = nullptr;
		void *user_data = nullptr;

		bool is_valid() const { return dispatch != nullptr; }
	};

	PtDenoiser() = default;
	PtDenoiser(const PtDenoiser &) = delete;
	PtDenoiser &operator=(const PtDenoiser &) = delete;
	~PtDenoiser();

	void register_external_backend(Backend p_backend, const ExternalBackendHook &p_hook);
	void unregister_external_backend(Backend p_backend);
	void register_default_external_backends();
	bool has_external_backend(Backend p_backend) const;
	Backend resolve_active_backend(const Config &p_config) const;
	static void register_project_settings();
	static Backend resolve_configured_backend();
	static const char *get_backend_name(Backend p_backend);
	bool dispatch_remodulate_external(RD *p_rd, const FrameInputs &p_inputs, const Config &p_cfg, RID p_diff, RID p_spec, bool p_decode_ycocg);

	bool sync_buffers(const Size2i &p_size, RD::DataFormat p_nr_format = RD::DATA_FORMAT_R8G8B8A8_UNORM);
	bool denoise(const FrameInputs &p_inputs, const Config &p_config);
	// Compiles the native pipelines. May run on a worker thread while nothing else uses the denoiser's pipelines.
	void warm_up_pipelines() { _ensure_pipelines(); }
	void release_textures();
	void release();

	Size2i get_size() const { return allocated_size; }
	bool has_valid_history() const { return history_valid; }
	RID get_last_denoised_diffuse() const { return diffuse_ping[history_index]; }
	RID get_last_denoised_specular() const { return specular_ping[history_index]; }

private:
	struct TemporalParamsUbo {
		float clip_to_prev_clip[16];
		float inv_size[2];
		uint32_t width;
		uint32_t height;
		uint32_t history_valid;
		float max_accum_frames;
		float disocclusion_normal_cos;
		float disocclusion_depth_rel;
		float firefly_clamp_k;
		float fast_history_weight;
		uint32_t use_matrices;
		float pad1;
	};

	struct AtrousParamsUbo {
		float inv_size[2];
		uint32_t width;
		uint32_t height;
		int32_t step_size;
		float phi_normal;
		float phi_depth;
		float phi_luma;
	};

	struct RemodulateParamsUbo {
		float inv_size[2];
		uint32_t width;
		uint32_t height;
		uint32_t has_emission;
		float max_radiance;
		uint32_t decode_ycocg;
		uint32_t additive;
	};

	static_assert(sizeof(TemporalParamsUbo) == 112);
	static_assert(sizeof(AtrousParamsUbo) == 32);
	static_assert(sizeof(RemodulateParamsUbo) == 32);

	static constexpr uint32_t MAX_ATROUS_ITERS = 5;

	Size2i allocated_size;
	RD::DataFormat allocated_nr_format = RD::DATA_FORMAT_MAX;
	uint32_t history_index = 0;
	bool history_valid = false;
	// Frame index of the last successful native frame; history is only reused
	// across consecutive frames.
	uint32_t last_native_frame_index = 0;
	RID diffuse_ping[2];
	RID specular_ping[2];
	RID moments_ping[2];
	RID atrous_diffuse_tmp;
	RID atrous_specular_tmp;
	RID prev_normal_roughness;
	RID dummy_black;
	RID linear_sampler;
	RID nearest_sampler;
	RID temporal_ubo;
	RID atrous_ubos[MAX_ATROUS_ITERS];
	RID remod_ubo;
	AtrousParamsUbo cached_atrous_ubos[MAX_ATROUS_ITERS] = {};
	bool cached_atrous_ubo_valid[MAX_ATROUS_ITERS] = {};
	RemodulateParamsUbo cached_remod_ubo = {};
	bool cached_remod_ubo_valid = false;

	PtDenoiseTemporalShaderRD *temporal_shader = nullptr;
	RID temporal_version;
	RID temporal_pipeline;
	PtDenoiseAtrousShaderRD *atrous_shader = nullptr;
	RID atrous_version;
	RID atrous_pipeline;
	PtDenoiseRemodulateShaderRD *remod_shader = nullptr;
	RID remod_version;
	RID remod_pipeline;

	ExternalBackendHook external_hooks[BACKEND_MAX];
	Backend last_logged_backend = BACKEND_MAX;
	bool default_backends_registered = false;

	bool _ensure_pipelines();
	bool _ensure_shared_resources(RD *p_rd);
	bool _allocate_textures(const Size2i &p_size, RD::DataFormat p_nr_format);
	bool _dispatch_temporal(RD *p_rd, const FrameInputs &p_inputs, const Config &p_cfg, uint32_t p_dst_slot);
	bool _dispatch_atrous(RD *p_rd, const FrameInputs &p_inputs, const Config &p_cfg, uint32_t p_slot, RID &r_final_diff, RID &r_final_spec);
	bool _dispatch_remodulate(RD *p_rd, const FrameInputs &p_inputs, const Config &p_cfg, RID p_diff, RID p_spec, bool p_decode_ycocg = false);
	bool _copy_prev_normal_roughness(RD *p_rd, const FrameInputs &p_inputs);
};

// Backend factories, defined in pt_denoiser_nrd.cpp and pt_denoiser_dlss_rr.cpp.
// Declared here so the base denoiser does not include the backend headers
// (which include this header).
PtDenoiser::ExternalBackendHook pt_denoiser_create_nrd_hook(PtDenoiser *p_owner);
PtDenoiser::ExternalBackendHook pt_denoiser_create_dlss_rr_hook();

} // namespace RendererRD
