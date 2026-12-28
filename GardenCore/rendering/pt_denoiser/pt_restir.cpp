/**************************************************************************/
/*  pt_restir.cpp                                                         */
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

#include "pt_restir.h"

#include "GardenCore/rendering/gi_stack/ray_scene.h"
#include "GardenCore/rendering/pt_denoiser/shaders/pt_restir_spatial.glsl.gen.h"
#include "GardenCore/rendering/pt_denoiser/shaders/pt_restir_temporal.glsl.gen.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

namespace RendererRD {

PtRestir::~PtRestir() {
	release();
}

void PtRestir::_store_projection(const Projection &p_proj, float *r_out) {
	for (int c = 0; c < 4; c++) {
		for (int r = 0; r < 4; r++) {
			r_out[c * 4 + r] = float(p_proj.columns[c][r]);
		}
	}
}

void PtRestir::_store_transform(const Transform3D &p_xform, float *r_out) {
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

bool PtRestir::_ensure_shared_resources(RD *p_rd) {
	if (nearest_sampler.is_null()) {
		RD::SamplerState sstate;
		sstate.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		sstate.min_filter = RD::SAMPLER_FILTER_NEAREST;
		sstate.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		sstate.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		nearest_sampler = p_rd->sampler_create(sstate);
	}
	if (params_ubo.is_null()) {
		params_ubo = p_rd->uniform_buffer_create(sizeof(ParamsUbo));
	}
	return nearest_sampler.is_valid() && params_ubo.is_valid();
}

bool PtRestir::_ensure_pipelines() {
	if (temporal_pipeline.is_valid() && spatial_pipeline.is_valid()) {
		return true;
	}
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	if (temporal_shader == nullptr) {
		temporal_shader = memnew(PtRestirTemporalShaderRD);
		Vector<String> modes;
		modes.push_back("");
		temporal_shader->initialize(modes);
		temporal_version = temporal_shader->version_create();
	}
	if (temporal_pipeline.is_null()) {
		RID shader_rid = temporal_shader->version_get_shader(temporal_version, 0);
		if (shader_rid.is_valid()) {
			temporal_pipeline = rd->compute_pipeline_create(shader_rid);
		}
	}
	if (spatial_shader == nullptr) {
		spatial_shader = memnew(PtRestirSpatialShaderRD);
		Vector<String> modes;
		modes.push_back("");
		spatial_shader->initialize(modes);
		spatial_version = spatial_shader->version_create();
	}
	if (spatial_pipeline.is_null()) {
		RID shader_rid = spatial_shader->version_get_shader(spatial_version, 0);
		if (shader_rid.is_valid()) {
			spatial_pipeline = rd->compute_pipeline_create(shader_rid);
		}
	}
	return temporal_pipeline.is_valid() && spatial_pipeline.is_valid() && _ensure_shared_resources(rd);
}

void PtRestir::warm_up_pipelines(bool p_hardware, uint32_t p_alpha_gen) {
	_ensure_pipelines();
	if (p_hardware) {
		_ensure_spatial_hw_pipeline(p_alpha_gen);
	}
}

void PtRestir::drop_stale_pipelines(uint32_t p_alpha_gen) {
	if (!spatial_hw_attempted || spatial_hw_alpha_gen == p_alpha_gen) {
		return;
	}
	if (spatial_pipeline_hw.is_valid()) {
		RD::get_singleton()->free_rid(spatial_pipeline_hw);
		spatial_pipeline_hw = RID();
	}
	if (spatial_shader_hw != nullptr) {
		if (spatial_version_hw.is_valid()) {
			spatial_shader_hw->version_free(spatial_version_hw);
		}
		memdelete(spatial_shader_hw);
		spatial_shader_hw = nullptr;
		spatial_version_hw = RID();
	}
	spatial_hw_attempted = false;
}

bool PtRestir::_ensure_spatial_hw_pipeline(uint32_t p_alpha_gen) {
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	if (spatial_hw_attempted && spatial_hw_alpha_gen == p_alpha_gen) {
		return spatial_pipeline_hw.is_valid();
	}
	drop_stale_pipelines(p_alpha_gen);
	spatial_hw_attempted = true;
	spatial_hw_alpha_gen = p_alpha_gen;
	String defines = vformat("\n#define RAY_SCENE_BLAS_STACK_SIZE %d\n#define RAY_SCENE_TLAS_STACK_SIZE %d\n", RayScene::BLAS_MAX_DEPTH, RayScene::TLAS_MAX_DEPTH);
	defines += RayScene::alpha_shader_defines();
	defines += "\n#define SHADER_GLSL_VERSION_460\n#extension GL_EXT_ray_query : require\n#define RAY_SCENE_HW\n#define PT_RESTIR_VISIBILITY\n";
	defines += RayScene::position_fetch_shader_defines();
	spatial_shader_hw = memnew(PtRestirSpatialShaderRD);
	Vector<String> modes;
	modes.push_back("");
	spatial_shader_hw->initialize(modes, defines);
	spatial_version_hw = spatial_shader_hw->version_create();
	RID shader_rid = spatial_shader_hw->version_get_shader(spatial_version_hw, 0);
	if (shader_rid.is_valid()) {
		spatial_pipeline_hw = rd->compute_pipeline_create(shader_rid);
	}
	return spatial_pipeline_hw.is_valid();
}

bool PtRestir::_allocate_buffers(const Size2i &p_size) {
	release_buffers();
	if (p_size.width <= 0 || p_size.height <= 0) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		return false;
	}
	uint64_t byte_size = uint64_t(p_size.width) * uint64_t(p_size.height) * uint64_t(RESERVOIR_STRIDE_BYTES);
	if (byte_size == 0 || byte_size > UINT32_MAX) {
		return false;
	}
	uint32_t bytes32 = uint32_t(byte_size);
	initial_reservoirs = rd->storage_buffer_create(bytes32);
	temporal_reservoirs = rd->storage_buffer_create(bytes32);
	history_reservoirs[0] = rd->storage_buffer_create(bytes32);
	history_reservoirs[1] = rd->storage_buffer_create(bytes32);
	if (initial_reservoirs.is_null() || temporal_reservoirs.is_null() || history_reservoirs[0].is_null() || history_reservoirs[1].is_null()) {
		release_buffers();
		return false;
	}
	rd->buffer_clear(initial_reservoirs, 0, bytes32);
	rd->buffer_clear(temporal_reservoirs, 0, bytes32);
	rd->buffer_clear(history_reservoirs[0], 0, bytes32);
	rd->buffer_clear(history_reservoirs[1], 0, bytes32);
	allocated_size = p_size;
	history_valid = false;
	history_slot = 0;
	last_frame_index = 0;
	return true;
}

bool PtRestir::sync_buffers(const Size2i &p_size) {
	if (!_ensure_pipelines()) {
		return false;
	}
	if (allocated_size == p_size && initial_reservoirs.is_valid()) {
		return true;
	}
	return _allocate_buffers(p_size);
}

void PtRestir::reset_history() {
	history_valid = false;
	last_frame_index = 0;
}

bool PtRestir::_update_params(RD *p_rd, const RunInputs &p_inputs, bool p_use_history) {
	ParamsUbo ubo;
	_store_projection(p_inputs.inv_projection, ubo.inv_proj);
	_store_transform(p_inputs.inv_view, ubo.inv_view);
	_store_projection(p_inputs.prev_view_projection, ubo.prev_view_proj);
	ubo.inv_size[0] = 1.0f / float(allocated_size.width);
	ubo.inv_size[1] = 1.0f / float(allocated_size.height);
	ubo.width = uint32_t(allocated_size.width);
	ubo.height = uint32_t(allocated_size.height);
	ubo.frame_index = p_inputs.frame_index;
	ubo.has_initial_reservoirs = (p_inputs.has_initial_reservoirs ? 1u : 0u) | (p_inputs.unified_direct ? 2u : 0u);
	ubo.has_history = p_use_history ? 1u : 0u;
	ubo.spatial_radius = p_inputs.spatial_radius;
	ubo.max_temporal_m = p_inputs.max_temporal_m;
	ubo.max_spatial_m = p_inputs.max_spatial_m;
	ubo.depth_threshold = 0.05f;
	ubo.normal_threshold = 0.85f;
	return p_rd->buffer_update(params_ubo, 0, sizeof(ParamsUbo), &ubo) == OK;
}

RID PtRestir::_build_temporal_uniform_set(RD *p_rd, const RunInputs &p_inputs, RID p_prev_reservoirs) {
	RID prev_depth = p_inputs.prev_depth_texture.is_valid() ? p_inputs.prev_depth_texture : p_inputs.depth_texture;
	RID prev_nr = p_inputs.prev_normal_roughness_texture.is_valid() ? p_inputs.prev_normal_roughness_texture : p_inputs.normal_roughness_texture;

	LocalVector<RD::Uniform> &uniforms = uniforms_scratch;
	uniforms.clear();
	uniforms.reserve(11);
	RD::Uniform u0(RD::UNIFORM_TYPE_TEXTURE, 0, p_inputs.depth_texture);
	RD::Uniform u1(RD::UNIFORM_TYPE_TEXTURE, 1, p_inputs.normal_roughness_texture);
	RD::Uniform u2(RD::UNIFORM_TYPE_TEXTURE, 2, prev_depth);
	RD::Uniform u3(RD::UNIFORM_TYPE_TEXTURE, 3, prev_nr);
	RD::Uniform u4(RD::UNIFORM_TYPE_TEXTURE, 4, p_inputs.in_diffuse_rad_dist);
	RD::Uniform u5(RD::UNIFORM_TYPE_TEXTURE, 5, p_inputs.in_specular_rad_dist);
	RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER, 6, nearest_sampler);
	RD::Uniform u7(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, initial_reservoirs);
	RD::Uniform u8(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, p_prev_reservoirs);
	RD::Uniform u9(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, temporal_reservoirs);
	RD::Uniform u10(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 10, params_ubo);

	uniforms.push_back(u0);
	uniforms.push_back(u1);
	uniforms.push_back(u2);
	uniforms.push_back(u3);
	uniforms.push_back(u4);
	uniforms.push_back(u5);
	uniforms.push_back(u6);
	uniforms.push_back(u7);
	uniforms.push_back(u8);
	uniforms.push_back(u9);
	uniforms.push_back(u10);

	RID shader_rid = temporal_shader->version_get_shader(temporal_version, 0);
	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	return cache ? cache->get_cache_vec(shader_rid, 0, uniforms) : RID();
}

RID PtRestir::_build_spatial_uniform_set(RD *p_rd, const RunInputs &p_inputs, RID p_out_reservoirs, RID p_shader_rid) {
	LocalVector<RD::Uniform> &uniforms = uniforms_scratch;
	uniforms.clear();
	uniforms.reserve(10);
	RD::Uniform u0(RD::UNIFORM_TYPE_TEXTURE, 0, p_inputs.depth_texture);
	RD::Uniform u1(RD::UNIFORM_TYPE_TEXTURE, 1, p_inputs.normal_roughness_texture);
	RD::Uniform u2(RD::UNIFORM_TYPE_TEXTURE, 2, p_inputs.in_diffuse_rad_dist);
	RD::Uniform u3(RD::UNIFORM_TYPE_TEXTURE, 3, p_inputs.in_specular_rad_dist);
	RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER, 4, nearest_sampler);
	RD::Uniform u5(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, temporal_reservoirs);
	RD::Uniform u6(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, p_out_reservoirs);
	RD::Uniform u7(RD::UNIFORM_TYPE_IMAGE, 7, p_inputs.out_diffuse_rad_dist);
	RD::Uniform u8(RD::UNIFORM_TYPE_IMAGE, 8, p_inputs.out_specular_rad_dist);
	RD::Uniform u9(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 9, params_ubo);

	uniforms.push_back(u0);
	uniforms.push_back(u1);
	uniforms.push_back(u2);
	uniforms.push_back(u3);
	uniforms.push_back(u4);
	uniforms.push_back(u5);
	uniforms.push_back(u6);
	uniforms.push_back(u7);
	uniforms.push_back(u8);
	uniforms.push_back(u9);

	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	return (cache && p_shader_rid.is_valid()) ? cache->get_cache_vec(p_shader_rid, 0, uniforms) : RID();
}

bool PtRestir::run(const RunInputs &p_inputs) {
	if (!is_ready() || temporal_pipeline.is_null() || spatial_pipeline.is_null()) {
		history_valid = false;
		last_frame_index = 0;
		return false;
	}
	if (p_inputs.depth_texture.is_null() || p_inputs.normal_roughness_texture.is_null() ||
			p_inputs.in_diffuse_rad_dist.is_null() || p_inputs.in_specular_rad_dist.is_null() ||
			p_inputs.out_diffuse_rad_dist.is_null() || p_inputs.out_specular_rad_dist.is_null()) {
		history_valid = false;
		last_frame_index = 0;
		return false;
	}
	RD *rd = RD::get_singleton();
	if (rd == nullptr) {
		history_valid = false;
		last_frame_index = 0;
		return false;
	}

	if (history_valid && p_inputs.frame_index != last_frame_index + 1u) {
		history_valid = false;
	}

	uint32_t read_slot = history_slot;
	uint32_t write_slot = 1u - history_slot;
	bool use_history = history_valid && p_inputs.has_prev_gbuffer && p_inputs.prev_depth_texture.is_valid() && p_inputs.prev_normal_roughness_texture.is_valid();
	if (!_update_params(rd, p_inputs, use_history)) {
		history_valid = false;
		last_frame_index = 0;
		return false;
	}

	uint32_t gx = uint32_t((allocated_size.width + 7) / 8);
	uint32_t gy = uint32_t((allocated_size.height + 7) / 8);

	static const bool pt_profile = (OS::get_singleton() && OS::get_singleton()->get_environment("GARDEN_PT_PROFILE") == "1") ||
			(ProjectSettings::get_singleton() && ProjectSettings::get_singleton()->has_setting("rendering/global_illumination/path_tracing/profile") && bool(ProjectSettings::get_singleton()->get_setting("rendering/global_illumination/path_tracing/profile")));
	RID temp_set = _build_temporal_uniform_set(rd, p_inputs, history_reservoirs[read_slot]);
	if (temp_set.is_null()) {
		history_valid = false;
		last_frame_index = 0;
		return false;
	}
	RD::ComputeListID temp_cl = rd->compute_list_begin();
	if (temp_cl == RD::INVALID_ID) {
		history_valid = false;
		last_frame_index = 0;
		return false;
	}
	rd->compute_list_bind_compute_pipeline(temp_cl, temporal_pipeline);
	rd->compute_list_bind_uniform_set(temp_cl, temp_set, 0);
	rd->compute_list_dispatch(temp_cl, gx, gy, 1);
	rd->compute_list_end();
	if (pt_profile) {
		rd->capture_timestamp("PT ReSTIR Temporal End");
	}

	bool use_vis = p_inputs.ray_scene != nullptr && p_inputs.ray_scene->is_ready() && p_inputs.ray_scene->uses_hardware() && _ensure_spatial_hw_pipeline(p_inputs.ray_scene->get_alpha_generation());
	RID active_spatial_pipe = use_vis ? spatial_pipeline_hw : spatial_pipeline;
	RID active_spatial_shader = use_vis ? spatial_shader_hw->version_get_shader(spatial_version_hw, 0) : spatial_shader->version_get_shader(spatial_version, 0);
	RID scene_set;
	if (use_vis) {
		UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
		LocalVector<RD::Uniform> &scene_uniforms = scene_uniforms_scratch;
		scene_uniforms.clear();
		scene_uniforms.reserve(20);
		p_inputs.ray_scene->append_uniforms(scene_uniforms);
		scene_set = cache ? cache->get_cache_vec(active_spatial_shader, 1, scene_uniforms) : RID();
		if (scene_set.is_null()) {
			use_vis = false;
			active_spatial_pipe = spatial_pipeline;
			active_spatial_shader = spatial_shader->version_get_shader(spatial_version, 0);
		}
	}
	RID spat_set = _build_spatial_uniform_set(rd, p_inputs, history_reservoirs[write_slot], active_spatial_shader);
	if (spat_set.is_null()) {
		history_valid = false;
		last_frame_index = 0;
		return false;
	}
	RD::ComputeListID spat_cl = rd->compute_list_begin();
	if (spat_cl == RD::INVALID_ID) {
		history_valid = false;
		last_frame_index = 0;
		return false;
	}
	rd->compute_list_bind_compute_pipeline(spat_cl, active_spatial_pipe);
	rd->compute_list_bind_uniform_set(spat_cl, spat_set, 0);
	if (use_vis) {
		rd->compute_list_bind_uniform_set(spat_cl, scene_set, 1);
	}
	rd->compute_list_dispatch(spat_cl, gx, gy, 1);
	rd->compute_list_end();
	if (pt_profile) {
		rd->capture_timestamp("PT ReSTIR Spatial End");
	}

	history_slot = write_slot;
	history_valid = true;
	last_frame_index = p_inputs.frame_index;
	return true;
}

void PtRestir::release_buffers() {
	RD *rd = RD::get_singleton();
	if (rd != nullptr) {
		if (initial_reservoirs.is_valid()) {
			rd->free_rid(initial_reservoirs);
		}
		if (temporal_reservoirs.is_valid()) {
			rd->free_rid(temporal_reservoirs);
		}
		for (int i = 0; i < 2; i++) {
			if (history_reservoirs[i].is_valid()) {
				rd->free_rid(history_reservoirs[i]);
			}
		}
	}
	initial_reservoirs = RID();
	temporal_reservoirs = RID();
	history_reservoirs[0] = RID();
	history_reservoirs[1] = RID();
	allocated_size = Size2i();
	history_valid = false;
	last_frame_index = 0;
}

void PtRestir::release() {
	release_buffers();
	RD *rd = RD::get_singleton();
	if (rd != nullptr) {
		if (temporal_pipeline.is_valid()) {
			rd->free_rid(temporal_pipeline);
		}
		if (spatial_pipeline.is_valid()) {
			rd->free_rid(spatial_pipeline);
		}
		if (spatial_pipeline_hw.is_valid()) {
			rd->free_rid(spatial_pipeline_hw);
		}
		if (nearest_sampler.is_valid()) {
			rd->free_rid(nearest_sampler);
		}
		if (params_ubo.is_valid()) {
			rd->free_rid(params_ubo);
		}
	}
	if (temporal_shader != nullptr) {
		if (temporal_version.is_valid()) {
			temporal_shader->version_free(temporal_version);
		}
		memdelete(temporal_shader);
		temporal_shader = nullptr;
	}
	if (spatial_shader != nullptr) {
		if (spatial_version.is_valid()) {
			spatial_shader->version_free(spatial_version);
		}
		memdelete(spatial_shader);
		spatial_shader = nullptr;
	}
	if (spatial_shader_hw != nullptr) {
		if (spatial_version_hw.is_valid()) {
			spatial_shader_hw->version_free(spatial_version_hw);
		}
		memdelete(spatial_shader_hw);
		spatial_shader_hw = nullptr;
	}
	temporal_version = RID();
	spatial_version = RID();
	spatial_version_hw = RID();
	temporal_pipeline = RID();
	spatial_pipeline = RID();
	spatial_pipeline_hw = RID();
	spatial_hw_attempted = false;
	spatial_hw_alpha_gen = 0;
	nearest_sampler = RID();
	params_ubo = RID();
}

} // namespace RendererRD
