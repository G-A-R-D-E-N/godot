/**************************************************************************/
/*  pt_signals.cpp                                                        */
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

#include "pt_signals.h"

#include "GardenCore/rendering/pt_denoiser/shaders/pt_demod_pack.glsl.gen.h"
#include "GardenCore/rendering/pt_denoiser/shaders/pt_specular_mv.glsl.gen.h"

#include "core/config/project_settings.h"

namespace RendererRD {

PtSignals::~PtSignals() {
	release();
}

void PtSignals::_store_projection(const Projection &p_proj, float *r_out) {
	for (int c = 0; c < 4; c++) {
		for (int r = 0; r < 4; r++) {
			r_out[c * 4 + r] = float(p_proj.columns[c][r]);
		}
	}
}

void PtSignals::_store_transform(const Transform3D &p_xform, float *r_out) {
	r_out[0] = float(p_xform.basis.rows[0][0]);
	r_out[1] = float(p_xform.basis.rows[1][0]);
	r_out[2] = float(p_xform.basis.rows[2][0]);
	r_out[3] = 0.0f;
	r_out[4] = float(p_xform.basis.rows[0][1]);
	r_out[5] = float(p_xform.basis.rows[1][1]);
	r_out[6] = float(p_xform.basis.rows[2][1]);
	r_out[7] = 0.0f;
	r_out[8] = float(p_xform.basis.rows[0][2]);
	r_out[9] = float(p_xform.basis.rows[1][2]);
	r_out[10] = float(p_xform.basis.rows[2][2]);
	r_out[11] = 0.0f;
	r_out[12] = float(p_xform.origin.x);
	r_out[13] = float(p_xform.origin.y);
	r_out[14] = float(p_xform.origin.z);
	r_out[15] = 1.0f;
}

bool PtSignals::_ensure_shared_resources(RD *p_rd) {
	if (nearest_sampler.is_null()) {
		RD::SamplerState sstate;
		sstate.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		sstate.min_filter = RD::SAMPLER_FILTER_NEAREST;
		sstate.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		sstate.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		nearest_sampler = p_rd->sampler_create(sstate);
	}
	if (demod_params_ubo.is_null()) {
		demod_params_ubo = p_rd->uniform_buffer_create(sizeof(DemodPackParamsUbo));
	}
	if (params_ubo.is_null()) {
		params_ubo = p_rd->uniform_buffer_create(sizeof(SpecularMvParamsUbo));
	}
	if (dummy_hit_distance.is_null()) {
		RD::TextureFormat tf;
		tf.width = 1;
		tf.height = 1;
		tf.format = RD::DATA_FORMAT_R16_SFLOAT;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
		Vector<uint8_t> zero;
		zero.resize(2);
		memset(zero.ptrw(), 0, 2);
		Vector<Vector<uint8_t>> data;
		data.push_back(zero);
		dummy_hit_distance = p_rd->texture_create(tf, RD::TextureView(), data);
	}
	if (dummy_reactive.is_null()) {
		RD::TextureFormat tf;
		tf.width = 1;
		tf.height = 1;
		tf.format = RD::DATA_FORMAT_R8_UNORM;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
		Vector<uint8_t> zero;
		zero.resize(1);
		zero.write[0] = 0;
		Vector<Vector<uint8_t>> data;
		data.push_back(zero);
		dummy_reactive = p_rd->texture_create(tf, RD::TextureView(), data);
	}
	return nearest_sampler.is_valid() && demod_params_ubo.is_valid() && params_ubo.is_valid() && dummy_hit_distance.is_valid() && dummy_reactive.is_valid();
}

bool PtSignals::_ensure_pipelines() {
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	if (demod_pipeline.is_valid() && mv_pipeline.is_valid()) {
		return _ensure_shared_resources(rd);
	}
	if (demod_shader == nullptr) {
		demod_shader = memnew(PtDemodPackShaderRD);
		Vector<String> modes;
		modes.push_back("");
		demod_shader->initialize(modes);
		demod_version = demod_shader->version_create();
	}
	if (demod_pipeline.is_null()) {
		RID shader_rid = demod_shader->version_get_shader(demod_version, 0);
		if (shader_rid.is_valid()) {
			demod_pipeline = rd->compute_pipeline_create(shader_rid);
		}
	}
	if (mv_shader == nullptr) {
		mv_shader = memnew(PtSpecularMvShaderRD);
		Vector<String> modes;
		modes.push_back("");
		mv_shader->initialize(modes);
		mv_version = mv_shader->version_create();
	}
	if (mv_pipeline.is_null()) {
		RID shader_rid = mv_shader->version_get_shader(mv_version, 0);
		if (shader_rid.is_valid()) {
			mv_pipeline = rd->compute_pipeline_create(shader_rid);
		}
	}
	return demod_pipeline.is_valid() && mv_pipeline.is_valid() && _ensure_shared_resources(rd);
}

bool PtSignals::_allocate_textures(const Size2i &p_size) {
	release_textures();
	if (p_size.width <= 0 || p_size.height <= 0) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	RD::TextureFormat rgba_fmt;
	rgba_fmt.width = uint32_t(p_size.width);
	rgba_fmt.height = uint32_t(p_size.height);
	rgba_fmt.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
	rgba_fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;

	diffuse_albedo = rd->texture_create(rgba_fmt, RD::TextureView());
	specular_f0_rough = rd->texture_create(rgba_fmt, RD::TextureView());

	RD::TextureFormat gbuf_fmt = rgba_fmt;
	gbuf_fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;
	gbuf_albedo_metallic = rd->texture_create(gbuf_fmt, RD::TextureView());
	gbuf_specular_f0 = rd->texture_create(gbuf_fmt, RD::TextureView());

	RD::TextureFormat mv_fmt;
	mv_fmt.width = uint32_t(p_size.width);
	mv_fmt.height = uint32_t(p_size.height);
	mv_fmt.format = RD::DATA_FORMAT_R16G16_SFLOAT;
	mv_fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	specular_mv = rd->texture_create(mv_fmt, RD::TextureView());

	if (diffuse_albedo.is_null() || specular_f0_rough.is_null() || specular_mv.is_null() || gbuf_albedo_metallic.is_null() || gbuf_specular_f0.is_null()) {
		release_textures();
		return false;
	}
	allocated_size = p_size;
	return true;
}

bool PtSignals::warm_up_pipelines() {
	if (warm_up.is_done()) {
		return true;
	}
	if (!warm_up.is_running()) {
		warm_up.start(this, &PtSignals::_warm_up);
	}
	return false;
}

bool PtSignals::sync_buffers(const Size2i &p_size) {
	const bool want = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/signal_buffers");
	enabled = want;
	if (!want) {
		if (warm_up.is_running() || allocated_size != Size2i() || mv_pipeline.is_valid() || demod_pipeline.is_valid()) {
			release();
		}
		return false;
	}
	if (p_size.width <= 0 || p_size.height <= 0 || p_size.width > 16384 || p_size.height > 16384) {
		release_textures();
		return false;
	}
	if (allocated_size != p_size || !is_enabled()) {
		if (!_allocate_textures(p_size)) {
			return false;
		}
	}
	return _ensure_pipelines();
}

RID PtSignals::_build_demod_uniform_set(RD *p_rd, const DemodPackInputs &p_inputs) {
	if (!demod_pipeline.is_valid() || p_inputs.depth_texture.is_null() || p_inputs.normal_roughness_texture.is_null()) {
		return RID();
	}
	DemodPackParamsUbo ubo = {};
	ubo.inv_size[0] = 1.0f / float(allocated_size.width);
	ubo.inv_size[1] = 1.0f / float(allocated_size.height);
	ubo.width = uint32_t(allocated_size.width);
	ubo.height = uint32_t(allocated_size.height);
	const bool has_gbuf = p_inputs.gbuf_albedo_metallic_texture.is_valid() && p_inputs.gbuf_specular_f0_texture.is_valid();
	ubo.has_reactive = p_inputs.reactive_texture.is_valid() ? 1u : 0u;
	ubo.has_material_gbuffer = has_gbuf ? 1u : 0u;
	p_rd->buffer_update(demod_params_ubo, 0, sizeof(DemodPackParamsUbo), &ubo);

	Vector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_inputs.depth_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_inputs.normal_roughness_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, has_gbuf ? p_inputs.gbuf_albedo_metallic_texture : dummy_reactive));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, has_gbuf ? p_inputs.gbuf_specular_f0_texture : dummy_reactive));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, p_inputs.reactive_texture.is_valid() ? p_inputs.reactive_texture : dummy_reactive));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 5, nearest_sampler));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 6, diffuse_albedo));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 7, specular_f0_rough));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, demod_params_ubo));

	RID shader_rid = demod_shader->version_get_shader(demod_version, 0);
	return p_rd->uniform_set_create(uniforms, shader_rid, 0);
}

RID PtSignals::_build_mv_uniform_set(RD *p_rd, const SpecularMvInputs &p_inputs) {
	if (!mv_pipeline.is_valid() || p_inputs.depth_texture.is_null() || p_inputs.normal_roughness_texture.is_null()) {
		return RID();
	}
	SpecularMvParamsUbo ubo = {};
	_store_projection(p_inputs.inv_projection, ubo.inv_proj);
	_store_transform(p_inputs.inv_view, ubo.inv_view);
	_store_projection(p_inputs.prev_view_projection, ubo.prev_view_proj);
	ubo.inv_size[0] = 1.0f / float(allocated_size.width);
	ubo.inv_size[1] = 1.0f / float(allocated_size.height);
	ubo.width = uint32_t(allocated_size.width);
	ubo.height = uint32_t(allocated_size.height);
	ubo.has_hit_distance = p_inputs.hit_distance_texture.is_valid() ? 1u : 0u;
	p_rd->buffer_update(params_ubo, 0, sizeof(SpecularMvParamsUbo), &ubo);

	Vector<RD::Uniform> uniforms;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_inputs.depth_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_inputs.normal_roughness_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, p_inputs.hit_distance_texture.is_valid() ? p_inputs.hit_distance_texture : dummy_hit_distance));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 3, nearest_sampler));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 4, specular_mv));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 5, params_ubo));

	RID shader_rid = mv_shader->version_get_shader(mv_version, 0);
	return p_rd->uniform_set_create(uniforms, shader_rid, 0);
}

void PtSignals::dispatch_frame(const DemodPackInputs &p_demod, const SpecularMvInputs &p_mv) {
	if (!is_enabled()) {
		return;
	}
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return;
	}
	RID demod_set = _build_demod_uniform_set(rd, p_demod);
	RID mv_set = _build_mv_uniform_set(rd, p_mv);
	if (demod_set.is_null() && mv_set.is_null()) {
		return;
	}
	const uint32_t gx = (uint32_t(allocated_size.width) + 7u) / 8u;
	const uint32_t gy = (uint32_t(allocated_size.height) + 7u) / 8u;
	RD::ComputeListID cl = rd->compute_list_begin();
	if (demod_set.is_valid()) {
		rd->compute_list_bind_compute_pipeline(cl, demod_pipeline);
		rd->compute_list_bind_uniform_set(cl, demod_set, 0);
		rd->compute_list_dispatch(cl, gx, gy, 1u);
	}
	if (demod_set.is_valid() && mv_set.is_valid()) {
		rd->compute_list_add_barrier(cl);
	}
	if (mv_set.is_valid()) {
		rd->compute_list_bind_compute_pipeline(cl, mv_pipeline);
		rd->compute_list_bind_uniform_set(cl, mv_set, 0);
		rd->compute_list_dispatch(cl, gx, gy, 1u);
	}
	rd->compute_list_end();
	if (demod_set.is_valid()) {
		rd->free_rid(demod_set);
	}
	if (mv_set.is_valid()) {
		rd->free_rid(mv_set);
	}
}

void PtSignals::compute_specular_mv(const SpecularMvInputs &p_inputs) {
	if (!is_enabled()) {
		return;
	}
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return;
	}
	RID uniform_set = _build_mv_uniform_set(rd, p_inputs);
	if (uniform_set.is_null()) {
		return;
	}
	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, mv_pipeline);
	rd->compute_list_bind_uniform_set(cl, uniform_set, 0);
	rd->compute_list_dispatch(cl, (uint32_t(allocated_size.width) + 7u) / 8u, (uint32_t(allocated_size.height) + 7u) / 8u, 1u);
	rd->compute_list_end();
	rd->free_rid(uniform_set);
}

void PtSignals::release_textures() {
	RD *rd = RD::get_singleton();
	if (rd != nullptr) {
		if (diffuse_albedo.is_valid()) {
			rd->free_rid(diffuse_albedo);
		}
		if (specular_f0_rough.is_valid()) {
			rd->free_rid(specular_f0_rough);
		}
		if (specular_mv.is_valid()) {
			rd->free_rid(specular_mv);
		}
		if (gbuf_albedo_metallic.is_valid()) {
			rd->free_rid(gbuf_albedo_metallic);
		}
		if (gbuf_specular_f0.is_valid()) {
			rd->free_rid(gbuf_specular_f0);
		}
	}
	diffuse_albedo = RID();
	specular_f0_rough = RID();
	specular_mv = RID();
	gbuf_albedo_metallic = RID();
	gbuf_specular_f0 = RID();
	allocated_size = Size2i();
}

void PtSignals::release() {
	warm_up.reset();
	release_textures();
	RD *rd = RD::get_singleton();
	if (rd != nullptr) {
		if (demod_pipeline.is_valid()) {
			rd->free_rid(demod_pipeline);
		}
		if (mv_pipeline.is_valid()) {
			rd->free_rid(mv_pipeline);
		}
		if (demod_params_ubo.is_valid()) {
			rd->free_rid(demod_params_ubo);
		}
		if (params_ubo.is_valid()) {
			rd->free_rid(params_ubo);
		}
		if (nearest_sampler.is_valid()) {
			rd->free_rid(nearest_sampler);
		}
		if (dummy_hit_distance.is_valid()) {
			rd->free_rid(dummy_hit_distance);
		}
		if (dummy_reactive.is_valid()) {
			rd->free_rid(dummy_reactive);
		}
	}
	demod_pipeline = RID();
	mv_pipeline = RID();
	demod_params_ubo = RID();
	params_ubo = RID();
	nearest_sampler = RID();
	dummy_hit_distance = RID();
	dummy_reactive = RID();
	if (demod_shader != nullptr) {
		if (demod_version.is_valid()) {
			demod_shader->version_free(demod_version);
		}
		memdelete(demod_shader);
		demod_shader = nullptr;
	}
	demod_version = RID();
	if (mv_shader != nullptr) {
		if (mv_version.is_valid()) {
			mv_shader->version_free(mv_version);
		}
		memdelete(mv_shader);
		mv_shader = nullptr;
	}
	mv_version = RID();
	enabled = false;
}

} // namespace RendererRD
