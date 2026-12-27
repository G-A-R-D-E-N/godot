/**************************************************************************/
/*  pt_denoiser.cpp                                                       */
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

#include "GardenCore/rendering/pt_denoiser/pt_denoiser.h"

#include "GardenCore/rendering/pt_denoiser/shaders/pt_denoise_atrous.glsl.gen.h"
#include "GardenCore/rendering/pt_denoiser/shaders/pt_denoise_remodulate.glsl.gen.h"
#include "GardenCore/rendering/pt_denoiser/shaders/pt_denoise_temporal.glsl.gen.h"

#include "core/config/project_settings.h"
#include "core/math/math_funcs.h"
#include "core/math/projection.h"
#include "core/os/os.h"
#include "core/string/print_string.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

#include <cstring>

using namespace RendererRD;

static void _free_rid_if_valid(RD *p_rd, RID &r_rid) {
	if (r_rid.is_valid()) {
		p_rd->free_rid(r_rid);
		r_rid = RID();
	}
}

template <typename T>
static bool _ensure_compute_pipeline(RD *p_rd, T *&r_shader, RID &r_version, RID &r_pipeline) {
	if (r_shader == nullptr) {
		Vector<String> modes;
		modes.push_back("\n");
		r_shader = memnew(T);
		r_shader->initialize(modes);
		r_version = r_shader->version_create();
	}
	if (!r_pipeline.is_valid() && r_version.is_valid()) {
		const RID sh = r_shader->version_get_shader(r_version, 0);
		if (sh.is_valid()) {
			r_pipeline = p_rd->compute_pipeline_create(sh);
		}
	}
	return r_pipeline.is_valid();
}

PtDenoiser::Config PtDenoiser::Config::sanitized(const Config &p_cfg) {
	Config out = p_cfg;
	if (int(out.backend) < 0 || int(out.backend) >= BACKEND_MAX) {
		out.backend = BACKEND_NATIVE_REBLUR;
	}
	out.atrous_iterations = CLAMP(out.atrous_iterations, 1u, MAX_ATROUS_ITERS);
	const Config def;
	const auto clamp_finite = [](float &r_value, float p_default, float p_min, float p_max) {
		r_value = CLAMP(Math::is_finite(r_value) ? r_value : p_default, p_min, p_max);
	};
	clamp_finite(out.max_accum_frames, def.max_accum_frames, 1.0f, 128.0f);
	clamp_finite(out.disocclusion_normal_cos, def.disocclusion_normal_cos, 0.0f, 0.999f);
	clamp_finite(out.disocclusion_depth_rel, def.disocclusion_depth_rel, 0.001f, 0.5f);
	clamp_finite(out.firefly_clamp_k, def.firefly_clamp_k, 0.5f, 8.0f);
	clamp_finite(out.fast_history_weight, def.fast_history_weight, 0.02f, 1.0f);
	clamp_finite(out.phi_normal, def.phi_normal, 1.0f, 256.0f);
	clamp_finite(out.phi_depth, def.phi_depth, 0.1f, 32.0f);
	clamp_finite(out.phi_luma, def.phi_luma, 0.25f, 32.0f);
	clamp_finite(out.max_radiance, def.max_radiance, 1.0f, 65000.0f);
	return out;
}

bool PtDenoiser::FrameInputs::is_valid_for_dispatch() const {
	if (size.x <= 0 || size.y <= 0 || size.x > 16384 || size.y > 16384) {
		return false;
	}
	const bool core_ok = raw_diffuse.is_valid() && raw_specular.is_valid() &&
			diffuse_albedo.is_valid() && specular_f0_rough.is_valid();
	const bool guides_ok = normal_roughness.is_valid() && depth.is_valid() &&
			primary_mv.is_valid() && specular_mv.is_valid() && output_hdr.is_valid();
	return core_ok && guides_ok;
}

PtDenoiser::~PtDenoiser() {
	release();
}

void PtDenoiser::register_external_backend(Backend p_backend, const ExternalBackendHook &p_hook) {
	if (p_backend != BACKEND_EXTERNAL_NRD && p_backend != BACKEND_EXTERNAL_DLSS_RR) {
		return;
	}
	const ExternalBackendHook &current = external_hooks[p_backend];
	if (current.user_data != p_hook.user_data || current.release != p_hook.release) {
		unregister_external_backend(p_backend);
	}
	external_hooks[p_backend] = p_hook;
}

void PtDenoiser::unregister_external_backend(Backend p_backend) {
	if (p_backend != BACKEND_EXTERNAL_NRD && p_backend != BACKEND_EXTERNAL_DLSS_RR) {
		return;
	}
	ExternalBackendHook &hook = external_hooks[p_backend];
	if (hook.release != nullptr) {
		hook.release(hook.user_data);
	}
	hook = {};
}

bool PtDenoiser::has_external_backend(Backend p_backend) const {
	if (p_backend != BACKEND_EXTERNAL_NRD && p_backend != BACKEND_EXTERNAL_DLSS_RR) {
		return false;
	}
	return external_hooks[p_backend].is_valid();
}

PtDenoiser::Backend PtDenoiser::resolve_active_backend(const Config &p_config) const {
	if (has_external_backend(p_config.backend)) {
		return p_config.backend;
	}
	return BACKEND_NATIVE_REBLUR;
}

bool PtDenoiser::_ensure_pipelines() {
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	const bool temporal_ok = _ensure_compute_pipeline(rd, temporal_shader, temporal_version, temporal_pipeline);
	const bool atrous_ok = _ensure_compute_pipeline(rd, atrous_shader, atrous_version, atrous_pipeline);
	const bool remod_ok = _ensure_compute_pipeline(rd, remod_shader, remod_version, remod_pipeline);
	return temporal_ok && atrous_ok && remod_ok;
}

bool PtDenoiser::_ensure_shared_resources(RD *p_rd) {
	if (!linear_sampler.is_valid()) {
		RD::SamplerState st;
		st.min_filter = RD::SAMPLER_FILTER_LINEAR;
		st.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		st.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		st.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		linear_sampler = p_rd->sampler_create(st);
	}
	if (!nearest_sampler.is_valid()) {
		RD::SamplerState st;
		st.min_filter = RD::SAMPLER_FILTER_NEAREST;
		st.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		st.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		st.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		nearest_sampler = p_rd->sampler_create(st);
	}
	if (!dummy_black.is_valid()) {
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		tf.width = 1;
		tf.height = 1;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
		Vector<uint8_t> zeros;
		zeros.resize_initialized(8);
		Vector<Vector<uint8_t>> data;
		data.push_back(zeros);
		dummy_black = p_rd->texture_create(tf, RD::TextureView(), data);
	}
	if (!temporal_ubo.is_valid()) {
		temporal_ubo = p_rd->uniform_buffer_create(sizeof(TemporalParamsUbo));
	}
	bool atrous_ubos_ok = true;
	for (uint32_t i = 0; i < MAX_ATROUS_ITERS; i++) {
		if (!atrous_ubos[i].is_valid()) {
			atrous_ubos[i] = p_rd->uniform_buffer_create(sizeof(AtrousParamsUbo));
			cached_atrous_ubo_valid[i] = false;
		}
		atrous_ubos_ok = atrous_ubos_ok && atrous_ubos[i].is_valid();
	}
	if (!remod_ubo.is_valid()) {
		remod_ubo = p_rd->uniform_buffer_create(sizeof(RemodulateParamsUbo));
		cached_remod_ubo_valid = false;
	}
	return linear_sampler.is_valid() && nearest_sampler.is_valid() && dummy_black.is_valid() && temporal_ubo.is_valid() && atrous_ubos_ok && remod_ubo.is_valid();
}

bool PtDenoiser::_allocate_textures(const Size2i &p_size, RD::DataFormat p_nr_format, bool p_need_prev_nr) {
	RD *rd = RD::get_singleton();
	if (rd == nullptr || p_size.x <= 0 || p_size.y <= 0 || p_size.x > 16384 || p_size.y > 16384) {
		return false;
	}
	release_textures();

	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf.width = uint32_t(p_size.x);
	tf.height = uint32_t(p_size.y);
	tf.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;

	for (uint32_t i = 0; i < 2; i++) {
		diffuse_ping[i] = rd->texture_create(tf, RD::TextureView());
		specular_ping[i] = rd->texture_create(tf, RD::TextureView());
		moments_ping[i] = rd->texture_create(tf, RD::TextureView());
		if (!diffuse_ping[i].is_valid() || !specular_ping[i].is_valid() || !moments_ping[i].is_valid()) {
			release_textures();
			return false;
		}
	}
	atrous_diffuse_tmp = rd->texture_create(tf, RD::TextureView());
	atrous_specular_tmp = rd->texture_create(tf, RD::TextureView());
	if (!atrous_diffuse_tmp.is_valid() || !atrous_specular_tmp.is_valid()) {
		release_textures();
		return false;
	}

	if (p_need_prev_nr) {
		RD::TextureFormat nr_tf = tf;
		nr_tf.format = (p_nr_format != RD::DATA_FORMAT_MAX) ? p_nr_format : RD::DATA_FORMAT_R8G8B8A8_UNORM;
		nr_tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
		prev_normal_roughness = rd->texture_create(nr_tf, RD::TextureView());
		if (!prev_normal_roughness.is_valid()) {
			release_textures();
			return false;
		}
		allocated_nr_format = nr_tf.format;
	} else {
		allocated_nr_format = RD::DATA_FORMAT_MAX;
	}

	allocated_size = p_size;
	history_valid = false;
	history_index = 0;
	return true;
}

bool PtDenoiser::sync_buffers(const Size2i &p_size, RD::DataFormat p_nr_format, bool p_need_prev_nr) {
	if (p_size.x <= 0 || p_size.y <= 0 || p_size.x > 16384 || p_size.y > 16384) {
		return false;
	}
	const RD::DataFormat wanted_nr = (p_nr_format != RD::DATA_FORMAT_MAX) ? p_nr_format : RD::DATA_FORMAT_R8G8B8A8_UNORM;
	if (allocated_size == p_size && diffuse_ping[0].is_valid()) {
		if (!p_need_prev_nr) {
			if (prev_normal_roughness.is_valid()) {
				RD *rd = RD::get_singleton();
				if (rd != nullptr) {
					_free_rid_if_valid(rd, prev_normal_roughness);
				} else {
					prev_normal_roughness = RID();
				}
				allocated_nr_format = RD::DATA_FORMAT_MAX;
			}
			return true;
		}
		if (allocated_nr_format == wanted_nr && prev_normal_roughness.is_valid()) {
			return true;
		}
	}
	return _allocate_textures(p_size, wanted_nr, p_need_prev_nr);
}

bool PtDenoiser::_dispatch_temporal(RD *p_rd, const FrameInputs &p_inputs, const Config &p_cfg, uint32_t p_dst_slot) {
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	const RID sh = temporal_shader->version_get_shader(temporal_version, 0);
	if (usc == nullptr || !sh.is_valid()) {
		return false;
	}
	const uint32_t src_slot = p_dst_slot ^ 1u;
	TemporalParamsUbo ubo = {};
	ubo.inv_size[0] = 1.0f / float(p_inputs.size.x);
	ubo.inv_size[1] = 1.0f / float(p_inputs.size.y);
	ubo.width = uint32_t(p_inputs.size.x);
	ubo.height = uint32_t(p_inputs.size.y);
	const bool use_ext_prev_nr = p_inputs.prev_normal_roughness_external.is_valid();
	const bool effective_history_valid = history_valid && (!use_ext_prev_nr || p_inputs.prev_normal_roughness_external_valid);
	ubo.history_valid = effective_history_valid ? 1u : 0u;
	ubo.max_accum_frames = p_cfg.max_accum_frames;
	ubo.disocclusion_normal_cos = p_cfg.disocclusion_normal_cos;
	ubo.disocclusion_depth_rel = p_cfg.disocclusion_depth_rel;
	ubo.firefly_clamp_k = p_cfg.firefly_clamp_k;
	ubo.fast_history_weight = p_cfg.fast_history_weight;
	if (p_inputs.matrices_valid) {
		// Lets the shader rebuild camera motion where FSR2 left the (-1, -1) velocity sentinel.
		auto from_col_major = [](const float p_m[16]) {
			Projection p;
			for (int c = 0; c < 4; c++) {
				p.columns[c] = Vector4(p_m[c * 4 + 0], p_m[c * 4 + 1], p_m[c * 4 + 2], p_m[c * 4 + 3]);
			}
			return p;
		};
		const Projection v2c = from_col_major(p_inputs.view_to_clip);
		const Projection v2w = from_col_major(p_inputs.world_to_view).inverse();
		const Projection clip_to_prev = from_col_major(p_inputs.view_to_clip_prev) * from_col_major(p_inputs.world_to_view_prev) * v2w * v2c.inverse();
		for (int c = 0; c < 4; c++) {
			for (int r = 0; r < 4; r++) {
				ubo.clip_to_prev_clip[c * 4 + r] = float(clip_to_prev.columns[c][r]);
			}
		}
		ubo.use_matrices = 1u;
	}
	if (p_rd->buffer_update(temporal_ubo, 0, sizeof(ubo), &ubo) != OK) {
		return false;
	}

	const RID us = usc->get_cache(sh, 0,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, temporal_ubo),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, linear_sampler),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 2, nearest_sampler),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_inputs.raw_diffuse),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_inputs.raw_specular),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_inputs.depth),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_inputs.normal_roughness),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 7, p_inputs.primary_mv),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, p_inputs.specular_mv),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 9, diffuse_ping[src_slot]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 10, specular_ping[src_slot]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 11, moments_ping[src_slot]),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 12, use_ext_prev_nr ? p_inputs.prev_normal_roughness_external : prev_normal_roughness),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 13, diffuse_ping[p_dst_slot]),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 14, specular_ping[p_dst_slot]),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 15, moments_ping[p_dst_slot]));
	if (!us.is_valid()) {
		return false;
	}
	RD::ComputeListID cl = p_rd->compute_list_begin();
	if (cl == RD::INVALID_ID) {
		return false;
	}
	p_rd->compute_list_bind_compute_pipeline(cl, temporal_pipeline);
	p_rd->compute_list_bind_uniform_set(cl, us, 0);
	p_rd->compute_list_dispatch_threads(cl, uint32_t(p_inputs.size.x), uint32_t(p_inputs.size.y), 1);
	p_rd->compute_list_end();
	return true;
}

bool PtDenoiser::_dispatch_atrous(RD *p_rd, const FrameInputs &p_inputs, const Config &p_cfg, uint32_t p_slot, RID &r_final_diff, RID &r_final_spec) {
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	const RID sh = atrous_shader->version_get_shader(atrous_version, 0);
	if (usc == nullptr || !sh.is_valid()) {
		return false;
	}
	// Ping-pong between the scratch pair and the other history slot. The other
	// slot held last frame's history, which the temporal pass already consumed
	// and next frame's temporal pass overwrites, so it is free scratch here.
	// The slot just written by the temporal pass (p_slot) stays untouched so it
	// carries un-blurred history into the next frame.
	const RID scratch_diff[2] = { atrous_diffuse_tmp, diffuse_ping[p_slot ^ 1u] };
	const RID scratch_spec[2] = { atrous_specular_tmp, specular_ping[p_slot ^ 1u] };
	RID cur_diff = diffuse_ping[p_slot];
	RID cur_spec = specular_ping[p_slot];

	for (uint32_t iter = 0; iter < p_cfg.atrous_iterations; iter++) {
		const RID dst_diff = scratch_diff[iter & 1u];
		const RID dst_spec = scratch_spec[iter & 1u];
		AtrousParamsUbo ubo = {};
		ubo.inv_size[0] = 1.0f / float(p_inputs.size.x);
		ubo.inv_size[1] = 1.0f / float(p_inputs.size.y);
		ubo.width = uint32_t(p_inputs.size.x);
		ubo.height = uint32_t(p_inputs.size.y);
		ubo.step_size = int32_t(1u << iter);
		ubo.phi_normal = p_cfg.phi_normal;
		ubo.phi_depth = p_cfg.phi_depth;
		ubo.phi_luma = p_cfg.phi_luma;
		if (!cached_atrous_ubo_valid[iter] || memcmp(&cached_atrous_ubos[iter], &ubo, sizeof(ubo)) != 0) {
			if (p_rd->buffer_update(atrous_ubos[iter], 0, sizeof(ubo), &ubo) != OK) {
				return false;
			}
			cached_atrous_ubos[iter] = ubo;
			cached_atrous_ubo_valid[iter] = true;
		}

		const RID us = usc->get_cache(sh, 0,
				RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, atrous_ubos[iter]),
				RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, nearest_sampler),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, cur_diff),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, cur_spec),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_inputs.depth),
				RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_inputs.normal_roughness),
				RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 6, dst_diff),
				RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, dst_spec));
		if (!us.is_valid()) {
			return false;
		}
		RD::ComputeListID cl = p_rd->compute_list_begin();
		if (cl == RD::INVALID_ID) {
			return false;
		}
		p_rd->compute_list_bind_compute_pipeline(cl, atrous_pipeline);
		p_rd->compute_list_bind_uniform_set(cl, us, 0);
		p_rd->compute_list_dispatch_threads(cl, uint32_t(p_inputs.size.x), uint32_t(p_inputs.size.y), 1);
		p_rd->compute_list_end();

		cur_diff = dst_diff;
		cur_spec = dst_spec;
	}
	r_final_diff = cur_diff;
	r_final_spec = cur_spec;
	return true;
}

bool PtDenoiser::_dispatch_remodulate(RD *p_rd, const FrameInputs &p_inputs, const Config &p_cfg, RID p_diff, RID p_spec, bool p_decode_ycocg) {
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	const RID sh = remod_shader->version_get_shader(remod_version, 0);
	if (usc == nullptr || !sh.is_valid()) {
		return false;
	}
	RemodulateParamsUbo ubo = {};
	ubo.inv_size[0] = 1.0f / float(p_inputs.size.x);
	ubo.inv_size[1] = 1.0f / float(p_inputs.size.y);
	ubo.width = uint32_t(p_inputs.size.x);
	ubo.height = uint32_t(p_inputs.size.y);
	ubo.has_emission = p_inputs.emission.is_valid() ? 1u : 0u;
	ubo.max_radiance = p_cfg.max_radiance;
	ubo.decode_ycocg = p_decode_ycocg ? 1u : 0u;
	if (!cached_remod_ubo_valid || memcmp(&cached_remod_ubo, &ubo, sizeof(ubo)) != 0) {
		if (p_rd->buffer_update(remod_ubo, 0, sizeof(ubo), &ubo) != OK) {
			return false;
		}
		cached_remod_ubo = ubo;
		cached_remod_ubo_valid = true;
	}

	const RID us = usc->get_cache(sh, 0,
			RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, remod_ubo),
			RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, nearest_sampler),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_diff),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, p_spec),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_inputs.diffuse_albedo),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, p_inputs.specular_f0_rough),
			RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, p_inputs.emission.is_valid() ? p_inputs.emission : dummy_black),
			RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, p_inputs.output_hdr));
	if (!us.is_valid()) {
		return false;
	}
	RD::ComputeListID cl = p_rd->compute_list_begin();
	if (cl == RD::INVALID_ID) {
		return false;
	}
	p_rd->compute_list_bind_compute_pipeline(cl, remod_pipeline);
	p_rd->compute_list_bind_uniform_set(cl, us, 0);
	p_rd->compute_list_dispatch_threads(cl, uint32_t(p_inputs.size.x), uint32_t(p_inputs.size.y), 1);
	p_rd->compute_list_end();
	return true;
}

bool PtDenoiser::_copy_prev_normal_roughness(RD *p_rd, const FrameInputs &p_inputs) {
	if (!prev_normal_roughness.is_valid() || !p_inputs.normal_roughness.is_valid()) {
		return false;
	}
	const RD::TextureFormat src_fmt = p_rd->texture_get_format(p_inputs.normal_roughness);
	const RD::TextureFormat dst_fmt = p_rd->texture_get_format(prev_normal_roughness);
	if (src_fmt.format != dst_fmt.format || src_fmt.width != dst_fmt.width || src_fmt.height != dst_fmt.height) {
		return false;
	}
	return p_rd->texture_copy(p_inputs.normal_roughness, prev_normal_roughness, Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(float(p_inputs.size.x), float(p_inputs.size.y), 1.0f), 0, 0, 0, 0) == OK;
}

bool PtDenoiser::dispatch_remodulate_external(RD *p_rd, const FrameInputs &p_inputs, const Config &p_cfg, RID p_diff, RID p_spec, bool p_decode_ycocg) {
	if (p_rd == nullptr || !_ensure_pipelines() || !_ensure_shared_resources(p_rd)) {
		return false;
	}
	return _dispatch_remodulate(p_rd, p_inputs, p_cfg, p_diff, p_spec, p_decode_ycocg);
}

bool PtDenoiser::denoise(const FrameInputs &p_inputs, const Config &p_config) {
	// Apply a requested reset even if this frame cannot be dispatched, so it is not lost.
	if (p_inputs.history_reset) {
		history_valid = false;
	}
	if (!p_inputs.is_valid_for_dispatch()) {
		return false;
	}
	const Config cfg = Config::sanitized(p_config);
	if (!default_backends_registered && (cfg.backend == BACKEND_EXTERNAL_NRD || cfg.backend == BACKEND_EXTERNAL_DLSS_RR) && !external_hooks[cfg.backend].is_valid()) {
		register_default_external_backends();
	}
	const Backend active = resolve_active_backend(cfg);
	if (active != BACKEND_NATIVE_REBLUR && external_hooks[active].dispatch(p_inputs, cfg, external_hooks[active].user_data)) {
		last_logged_backend = active;
		history_valid = false;
		return true;
	}

	RD *rd = RD::get_singleton();
	if (rd == nullptr || !_ensure_pipelines() || !_ensure_shared_resources(rd)) {
		return false;
	}
	const bool use_ext_prev_nr = p_inputs.prev_normal_roughness_external.is_valid();
	const RD::DataFormat nr_format = use_ext_prev_nr ? RD::DATA_FORMAT_MAX : rd->texture_get_format(p_inputs.normal_roughness).format;
	if (!sync_buffers(p_inputs.size, nr_format, !use_ext_prev_nr)) {
		return false;
	}
	// Skipped frames (e.g. signal buffers briefly disabled) leave history from an
	// older frame that the current motion vectors do not address.
	if (p_inputs.frame_index != 0 && last_native_frame_index != 0 && p_inputs.frame_index != last_native_frame_index + 1u) {
		history_valid = false;
	}

	const uint32_t dst_slot = history_index ^ 1u;
	RID final_diff;
	RID final_spec;
	if (!_dispatch_temporal(rd, p_inputs, cfg, dst_slot)) {
		return false;
	}
	if (!_dispatch_atrous(rd, p_inputs, cfg, dst_slot, final_diff, final_spec)) {
		// The a-trous pass may have overwritten the previous history slot.
		history_valid = false;
		return false;
	}
	if (!_dispatch_remodulate(rd, p_inputs, cfg, final_diff, final_spec, false)) {
		// The a-trous pass may already have overwritten the previous history slot.
		history_valid = false;
		return false;
	}

	history_valid = use_ext_prev_nr ? true : _copy_prev_normal_roughness(rd, p_inputs);
	history_index = dst_slot;
	last_native_frame_index = p_inputs.frame_index;
	if (last_logged_backend != BACKEND_NATIVE_REBLUR) {
		last_logged_backend = BACKEND_NATIVE_REBLUR;
		print_line(vformat("PT_DENOISER backend=NATIVE_REBLUR atrous=%d size=%dx%d", int(cfg.atrous_iterations), p_inputs.size.x, p_inputs.size.y));
	}
	return true;
}

void PtDenoiser::release_textures() {
	RD *rd = RD::get_singleton();
	if (rd != nullptr) {
		for (uint32_t i = 0; i < 2; i++) {
			_free_rid_if_valid(rd, diffuse_ping[i]);
			_free_rid_if_valid(rd, specular_ping[i]);
			_free_rid_if_valid(rd, moments_ping[i]);
		}
		_free_rid_if_valid(rd, atrous_diffuse_tmp);
		_free_rid_if_valid(rd, atrous_specular_tmp);
		_free_rid_if_valid(rd, prev_normal_roughness);
	}
	allocated_size = Size2i();
	allocated_nr_format = RD::DATA_FORMAT_MAX;
	history_valid = false;
	history_index = 0;
	last_native_frame_index = 0;
}

void PtDenoiser::release() {
	unregister_external_backend(BACKEND_EXTERNAL_NRD);
	unregister_external_backend(BACKEND_EXTERNAL_DLSS_RR);
	default_backends_registered = false;
	release_textures();

	RD *rd = RD::get_singleton();
	if (rd != nullptr) {
		_free_rid_if_valid(rd, dummy_black);
		_free_rid_if_valid(rd, linear_sampler);
		_free_rid_if_valid(rd, nearest_sampler);
		_free_rid_if_valid(rd, temporal_ubo);
		for (uint32_t i = 0; i < MAX_ATROUS_ITERS; i++) {
			_free_rid_if_valid(rd, atrous_ubos[i]);
		}
		_free_rid_if_valid(rd, remod_ubo);
		_free_rid_if_valid(rd, temporal_pipeline);
		_free_rid_if_valid(rd, atrous_pipeline);
		_free_rid_if_valid(rd, remod_pipeline);

		// Shader versions free RD RIDs, including from ~ShaderRD, so only tear down while RD exists.
		if (temporal_shader != nullptr) {
			if (temporal_version.is_valid()) {
				temporal_shader->version_free(temporal_version);
				temporal_version = RID();
			}
			memdelete(temporal_shader);
			temporal_shader = nullptr;
		}
		if (atrous_shader != nullptr) {
			if (atrous_version.is_valid()) {
				atrous_shader->version_free(atrous_version);
				atrous_version = RID();
			}
			memdelete(atrous_shader);
			atrous_shader = nullptr;
		}
		if (remod_shader != nullptr) {
			if (remod_version.is_valid()) {
				remod_shader->version_free(remod_version);
				remod_version = RID();
			}
			memdelete(remod_shader);
			remod_shader = nullptr;
		}
	}
	for (uint32_t i = 0; i < MAX_ATROUS_ITERS; i++) {
		cached_atrous_ubo_valid[i] = false;
	}
	cached_remod_ubo_valid = false;
}

void PtDenoiser::register_project_settings() {
	GLOBAL_DEF("rendering/global_illumination/path_tracing/enabled", false);
	GLOBAL_DEF("rendering/global_illumination/path_tracing/unified_direct", false);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/global_illumination/path_tracing/bounces", PROPERTY_HINT_RANGE, "1,6,1"), 3);
	GLOBAL_DEF("rendering/global_illumination/path_tracing/restir_pt", true);
	GLOBAL_DEF("rendering/global_illumination/path_tracing/sharc", true);
	GLOBAL_DEF("rendering/global_illumination/path_tracing/composite_fallback", true);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/global_illumination/path_tracing/denoiser_backend", PROPERTY_HINT_ENUM, "Native,NRD,DLSS-RR"), 0);
}

const char *PtDenoiser::get_backend_name(Backend p_backend) {
	switch (p_backend) {
		case BACKEND_EXTERNAL_NRD:
			return "NRD";
		case BACKEND_EXTERNAL_DLSS_RR:
			return "DLSS-RR";
		default:
			return "Native";
	}
}

PtDenoiser::Backend PtDenoiser::resolve_configured_backend() {
	OS *os = OS::get_singleton();
	if (os != nullptr) {
		// Read once; the environment does not change while the engine runs.
		static const String env = os->get_environment("GARDEN_PT_DENOISER_BACKEND").strip_edges().to_lower();
		if (env == "nrd") {
			return BACKEND_EXTERNAL_NRD;
		}
		if (env == "dlss_rr" || env == "dlss-rr" || env == "dlssrr") {
			return BACKEND_EXTERNAL_DLSS_RR;
		}
		if (env == "native") {
			return BACKEND_NATIVE_REBLUR;
		}
	}
	const int setting = int(GLOBAL_GET_CACHED(int, "rendering/global_illumination/path_tracing/denoiser_backend"));
	if (setting == int(BACKEND_EXTERNAL_NRD)) {
		return BACKEND_EXTERNAL_NRD;
	}
	if (setting == int(BACKEND_EXTERNAL_DLSS_RR)) {
		return BACKEND_EXTERNAL_DLSS_RR;
	}
	return BACKEND_NATIVE_REBLUR;
}

void PtDenoiser::register_default_external_backends() {
	default_backends_registered = true;
	if (!external_hooks[BACKEND_EXTERNAL_NRD].is_valid()) {
		register_external_backend(BACKEND_EXTERNAL_NRD, pt_denoiser_create_nrd_hook(this));
	}
	if (!external_hooks[BACKEND_EXTERNAL_DLSS_RR].is_valid()) {
		register_external_backend(BACKEND_EXTERNAL_DLSS_RR, pt_denoiser_create_dlss_rr_hook());
	}
}
