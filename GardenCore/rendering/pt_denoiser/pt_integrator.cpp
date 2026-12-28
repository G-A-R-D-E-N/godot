/**************************************************************************/
/*  pt_integrator.cpp                                                     */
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

#include "pt_integrator.h"

#include "GardenCore/rendering/gi_stack/ray_scene.h"
#include "GardenCore/rendering/pt_denoiser/shaders/pt_trace.glsl.gen.h"
#include "GardenCore/rendering/pt_denoiser/shaders/pt_trace_ser.glsl.gen.h"

#include "core/config/project_settings.h"
#include "core/math/math_funcs.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server.h"
#include "servers/rendering/rendering_server_globals.h"

namespace RendererRD {

static constexpr char PT_HW_DEFINES[] = "\n#define SHADER_GLSL_VERSION_460\n#extension GL_EXT_ray_query : require\n#define RAY_SCENE_HW\n";

static Vector<String> _pt_trace_modes() {
	Vector<String> modes;
	modes.push_back("\n#define MODE_TRACE\n");
	modes.push_back("\n#define MODE_COMPOSITE\n");
	modes.push_back("\n#define MODE_TRACE_DIRECT\n");
	modes.push_back("\n#define MODE_TRACE_DIFFUSE\n");
	modes.push_back("\n#define MODE_TRACE_SPECULAR\n");
	return modes;
}

static RID _create_dummy_texture_2d(RD *p_rd, RD::DataFormat p_format, uint32_t p_bytes_per_pixel, uint32_t p_layers) {
	RD::TextureFormat tf;
	tf.width = 1;
	tf.height = 1;
	tf.array_layers = p_layers;
	tf.texture_type = p_layers > 1 ? RD::TEXTURE_TYPE_2D_ARRAY : RD::TEXTURE_TYPE_2D;
	tf.format = p_format;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_UPDATE_BIT;
	Vector<uint8_t> zero;
	zero.resize(p_bytes_per_pixel);
	memset(zero.ptrw(), 0, p_bytes_per_pixel);
	Vector<Vector<uint8_t>> data;
	for (uint32_t i = 0; i < p_layers; i++) {
		data.push_back(zero);
	}
	return p_rd->texture_create(tf, RD::TextureView(), data);
}

PtIntegrator::Config PtIntegrator::read_settings() {
	Config cfg;
	cfg.enabled = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/enabled");
	const int raw_bounces = GLOBAL_GET_CACHED(int, "rendering/global_illumination/path_tracing/bounces");
	cfg.bounces = uint32_t(CLAMP(raw_bounces, int(MIN_BOUNCES), int(MAX_BOUNCES)));
	cfg.restir_pt = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/restir_pt");
	cfg.sharc = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/sharc");
	cfg.composite_fallback = GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/composite_fallback");
	return cfg;
}

PtIntegrator::~PtIntegrator() {
	release();
}

void PtIntegrator::_store_projection(const Projection &p_proj, float *r_out) {
	for (int c = 0; c < 4; c++) {
		for (int r = 0; r < 4; r++) {
			r_out[c * 4 + r] = float(p_proj.columns[c][r]);
		}
	}
}

void PtIntegrator::_store_transform(const Transform3D &p_xform, float *r_out) {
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

bool PtIntegrator::_ensure_shared_resources(RD *p_rd) {
	if (nearest_sampler.is_null()) {
		RD::SamplerState sstate;
		sstate.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		sstate.min_filter = RD::SAMPLER_FILTER_NEAREST;
		sstate.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		sstate.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		nearest_sampler = p_rd->sampler_create(sstate);
	}
	if (linear_sampler.is_null()) {
		RD::SamplerState sstate;
		sstate.mag_filter = RD::SAMPLER_FILTER_LINEAR;
		sstate.min_filter = RD::SAMPLER_FILTER_LINEAR;
		sstate.mip_filter = RD::SAMPLER_FILTER_LINEAR;
		sstate.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		sstate.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
		linear_sampler = p_rd->sampler_create(sstate);
	}
	if (params_ubo.is_null()) {
		params_ubo = p_rd->uniform_buffer_create(sizeof(TraceParamsUbo));
	}
	if (dummy_rgba8.is_null()) {
		dummy_rgba8 = _create_dummy_texture_2d(p_rd, RD::DATA_FORMAT_R8G8B8A8_UNORM, 4, 1);
	}
	if (dummy_rgba16f.is_null()) {
		dummy_rgba16f = _create_dummy_texture_2d(p_rd, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, 8, 1);
	}
	if (dummy_sky_2d.is_null()) {
		dummy_sky_2d = _create_dummy_texture_2d(p_rd, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, 8, 1);
	}
	if (dummy_sky_array.is_null()) {
		dummy_sky_array = _create_dummy_texture_2d(p_rd, RD::DATA_FORMAT_R16G16B16A16_SFLOAT, 8, 2);
	}
	if (dummy_reservoir_buffer.is_null()) {
		dummy_reservoir_buffer = p_rd->storage_buffer_create(64);
	}
	return nearest_sampler.is_valid() && linear_sampler.is_valid() && params_ubo.is_valid() &&
			dummy_rgba8.is_valid() && dummy_rgba16f.is_valid() && dummy_sky_2d.is_valid() &&
			dummy_sky_array.is_valid() && dummy_reservoir_buffer.is_valid();
}

void PtIntegrator::_release_shaders() {
	RD *rd = RD::get_singleton();
	for (int i = 0; i < MODE_MAX; i++) {
		if (trace_pipelines[i].is_valid() && rd) {
			rd->free_rid(trace_pipelines[i]);
		}
		trace_pipelines[i] = RID();
		if (trace_pipelines_hw[i].is_valid() && rd) {
			rd->free_rid(trace_pipelines_hw[i]);
		}
		trace_pipelines_hw[i] = RID();
	}
	if (trace_shader) {
		if (trace_version.is_valid()) {
			trace_shader->version_free(trace_version);
		}
		memdelete(trace_shader);
		trace_shader = nullptr;
		trace_version = RID();
	}
	if (trace_shader_hw) {
		if (trace_version_hw.is_valid()) {
			trace_shader_hw->version_free(trace_version_hw);
		}
		memdelete(trace_shader_hw);
		trace_shader_hw = nullptr;
		trace_version_hw = RID();
	}
	for (int i = 0; i < 2; i++) {
		if (ser_hit_sbts[i].is_valid() && rd) {
			rd->free_rid(ser_hit_sbts[i]);
		}
		ser_hit_sbts[i] = RID();
		if (ser_pipelines[i].is_valid() && rd) {
			rd->free_rid(ser_pipelines[i]);
		}
		ser_pipelines[i] = RID();
	}
	if (trace_shader_ser) {
		if (trace_version_ser.is_valid()) {
			trace_shader_ser->version_free(trace_version_ser);
		}
		memdelete(trace_shader_ser);
		trace_shader_ser = nullptr;
		trace_version_ser = RID();
	}
	sw_attempted = false;
	sw_valid = false;
	sw_pipeline_failures = 0;
	hw_attempted = false;
	hw_valid = false;
}

// A worker thread can't free the shaders of a failed attempt, so warm_up_pipelines() calls this again after the job.
void PtIntegrator::_drop_failed_sw_pipelines() {
	sw_attempted = true;
	sw_valid = false;
	if (!RenderingServer::get_singleton()->is_on_render_thread()) {
		return;
	}
	const uint8_t failures = sw_pipeline_failures;
	_release_shaders();
	sw_pipeline_failures = failures;
	sw_attempted = failures >= SW_PIPELINE_MAX_RETRIES;
}

bool PtIntegrator::_ensure_sw_pipelines(bool p_use_octmap_array, uint32_t p_alpha_gen) {
	if (radiance_octmap_array != p_use_octmap_array || alpha_generation != p_alpha_gen) {
		_release_shaders();
	}
	if (sw_attempted) {
		return sw_valid;
	}
	if (trace_pipelines[MODE_TRACE].is_valid() && trace_pipelines[MODE_COMPOSITE].is_valid()) {
		sw_attempted = true;
		sw_valid = true;
		sw_pipeline_failures = 0;
		return true;
	}
	RD *rd = RD::get_singleton();
	if (!rd || !_ensure_shared_resources(rd)) {
		return false;
	}
	const uint8_t prev_failures = sw_pipeline_failures;
	_release_shaders();
	sw_pipeline_failures = prev_failures;
	radiance_octmap_array = p_use_octmap_array;
	alpha_generation = p_alpha_gen;
	sw_attempted = true;
	sw_valid = false;
	String defines = vformat("\n#define RAY_SCENE_BLAS_STACK_SIZE %d\n#define RAY_SCENE_TLAS_STACK_SIZE %d\n", RayScene::BLAS_MAX_DEPTH, RayScene::TLAS_MAX_DEPTH);
	defines += RayScene::alpha_shader_defines();
	if (p_use_octmap_array) {
		defines += "\n#define USE_RADIANCE_OCTMAP_ARRAY\n";
	}
	trace_shader = memnew(PtTraceShaderRD);
	trace_shader->initialize(_pt_trace_modes(), defines);
	trace_version = trace_shader->version_create();
	if (!trace_shader->version_is_valid(trace_version)) {
		sw_pipeline_failures = SW_PIPELINE_MAX_RETRIES;
		_drop_failed_sw_pipelines();
		return false;
	}
	for (int i = 0; i < MODE_MAX; i++) {
		RID shader_rid = trace_shader->version_get_shader(trace_version, i);
		if (shader_rid.is_valid()) {
			trace_pipelines[i] = rd->compute_pipeline_create(shader_rid);
		}
	}
	if (!trace_pipelines[MODE_TRACE].is_valid() || !trace_pipelines[MODE_COMPOSITE].is_valid()) {
		sw_pipeline_failures++;
		_drop_failed_sw_pipelines();
		return false;
	}
	sw_pipeline_failures = 0;
	sw_valid = true;
	return true;
}

bool PtIntegrator::_ensure_hw_pipelines(bool p_use_octmap_array, uint32_t p_alpha_gen) {
	if (hw_attempted && radiance_octmap_array == p_use_octmap_array && alpha_generation == p_alpha_gen) {
		return hw_valid;
	}
	if (!_ensure_sw_pipelines(p_use_octmap_array, p_alpha_gen)) {
		return false;
	}
	RD *rd = RD::get_singleton();
	hw_attempted = true;
	hw_valid = false;
	String defines = vformat("\n#define RAY_SCENE_BLAS_STACK_SIZE %d\n#define RAY_SCENE_TLAS_STACK_SIZE %d\n", RayScene::BLAS_MAX_DEPTH, RayScene::TLAS_MAX_DEPTH);
	defines += RayScene::alpha_shader_defines() + String(PT_HW_DEFINES) + RayScene::position_fetch_shader_defines();
	if (p_use_octmap_array) {
		defines += "\n#define USE_RADIANCE_OCTMAP_ARRAY\n";
	}
	trace_shader_hw = memnew(PtTraceShaderRD);
	trace_shader_hw->initialize(_pt_trace_modes(), defines);
	trace_version_hw = trace_shader_hw->version_create();
	if (!trace_shader_hw->version_is_valid(trace_version_hw)) {
		return false;
	}
	bool all_ok = true;
	for (int i = 0; i < MODE_MAX; i++) {
		RID shader_rid = trace_shader_hw->version_get_shader(trace_version_hw, i);
		if (shader_rid.is_valid()) {
			trace_pipelines_hw[i] = rd->compute_pipeline_create(shader_rid);
		}
		all_ok = all_ok && trace_pipelines_hw[i].is_valid();
	}
	hw_valid = all_ok;
	const RD::RayTracingInvocationReorderMode ser_mode = rd->get_ray_tracing_invocation_reorder_mode();
	const bool ser_disabled = OS::get_singleton() && OS::get_singleton()->get_environment("GARDEN_PT_NO_SER") == "1";
	if (hw_valid && !ser_disabled && ser_mode != RD::RAY_TRACING_INVOCATION_REORDER_MODE_NONE && rd->has_feature(RD::SUPPORTS_RAYTRACING_PIPELINE)) {
		Vector<String> ser_modes;
		ser_modes.push_back("\n#define MODE_TRACE_DIFFUSE\n");
		ser_modes.push_back("\n#define MODE_TRACE_SPECULAR\n");
		trace_shader_ser = memnew(PtTraceSerShaderRD);
		const String ser_def = ser_mode == RD::RAY_TRACING_INVOCATION_REORDER_MODE_EXT ? "\n#define USE_SER_EXT 1\n" : (ser_mode == RD::RAY_TRACING_INVOCATION_REORDER_MODE_NV ? "\n#define USE_SER_NV 1\n" : String());
		trace_shader_ser->initialize(ser_modes, defines + ser_def);
		trace_version_ser = trace_shader_ser->version_create();
		if (trace_shader_ser->version_is_valid(trace_version_ser)) {
			for (int i = 0; i < 2; i++) {
				RID rgen_rid = trace_shader_ser->version_get_shader(trace_version_ser, i);
				if (rgen_rid.is_valid()) {
					RD::PipelineShader ps;
					ps.shader = rgen_rid;
					RID pipe = rd->raytracing_pipeline_create(Span<RD::PipelineShader>(&ps, 1), Span<RD::PipelineShader>(), Span<RD::HitGroup>(), 1);
					if (pipe.is_valid()) {
						// Without a table the pipeline stays unused and goes with the shaders.
						ser_pipelines[i] = pipe;
						ser_hit_sbts[i] = rd->hit_sbt_create(pipe, 1);
					}
				}
			}
			if (ser_hit_sbts[0].is_valid() && ser_hit_sbts[1].is_valid()) {
				print_line(vformat("PT_SER: hardware raygen enabled (mode=%s)", ser_mode == RD::RAY_TRACING_INVOCATION_REORDER_MODE_EXT ? "EXT" : "NV"));
			}
		}
	}
	return hw_valid;
}

void PtIntegrator::_warm_up() {
	if (!warm_up_key.hardware || !_ensure_hw_pipelines(warm_up_key.octmap_array, warm_up_key.alpha_gen)) {
		_ensure_sw_pipelines(warm_up_key.octmap_array, warm_up_key.alpha_gen);
	}
	if (warm_up_key.restir) {
		restir.warm_up_pipelines(warm_up_key.hardware, warm_up_key.alpha_gen);
	}
	denoiser.warm_up_pipelines();
}

bool PtIntegrator::warm_up_pipelines(bool p_hardware, bool p_use_octmap_array, uint32_t p_alpha_gen) {
	WarmUpKey key;
	key.hardware = p_hardware;
	key.octmap_array = p_use_octmap_array;
	key.restir = read_settings().restir_pt;
	key.alpha_gen = p_alpha_gen;
	if (warm_up.is_done() && trace_shader && !sw_valid) {
		_drop_failed_sw_pipelines();
	}
	if (warm_up.is_done() && warm_up_key == key) {
		return true;
	}
	if (warm_up.is_running()) {
		return false;
	}
	// Stale pipelines go here, because the worker thread must not free anything.
	if (trace_shader && (radiance_octmap_array != p_use_octmap_array || alpha_generation != p_alpha_gen)) {
		_release_shaders();
	}
	restir.drop_stale_pipelines(p_alpha_gen);
	warm_up_key = key;
	warm_up.start(this, &PtIntegrator::_warm_up);
	return false;
}

bool PtIntegrator::_allocate_textures(const Size2i &p_size) {
	release_textures();
	if (p_size.width <= 0 || p_size.height <= 0) {
		return false;
	}
	RD *rd = RD::get_singleton();
	if (!rd) {
		return false;
	}
	RD::TextureFormat rad_fmt;
	rad_fmt.width = uint32_t(p_size.width);
	rad_fmt.height = uint32_t(p_size.height);
	rad_fmt.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	rad_fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;

	raw_diffuse_rad_dist = rd->texture_create(rad_fmt, RD::TextureView());
	raw_specular_rad_dist = rd->texture_create(rad_fmt, RD::TextureView());
	restir_diffuse_rad_dist = rd->texture_create(rad_fmt, RD::TextureView());
	restir_specular_rad_dist = rd->texture_create(rad_fmt, RD::TextureView());

	if (raw_diffuse_rad_dist.is_null() || raw_specular_rad_dist.is_null() ||
			restir_diffuse_rad_dist.is_null() || restir_specular_rad_dist.is_null()) {
		release_textures();
		return false;
	}
	allocated_size = p_size;
	active_diffuse_rad_dist = raw_diffuse_rad_dist;
	active_specular_rad_dist = raw_specular_rad_dist;
	has_prev_gbuffer = false;
	return true;
}

bool PtIntegrator::sync_buffers(const Size2i &p_size) {
	config = read_settings();
	if (!config.enabled) {
		if (has_resources()) {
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
	if (config.restir_pt) {
		restir.sync_buffers(p_size);
	} else if (restir.is_ready()) {
		restir.release_buffers();
	}
	return true;
}

bool PtIntegrator::_upload_params(RD *p_rd, const FrameInputs &p_inputs, bool p_use_restir, bool p_has_pt_signals, bool p_allow_sharc) {
	TraceParamsUbo ubo = {};
	_store_projection(p_inputs.inv_projection, ubo.inv_proj);
	_store_transform(p_inputs.inv_view, ubo.inv_view);
	ubo.inv_size[0] = 1.0f / float(allocated_size.width);
	ubo.inv_size[1] = 1.0f / float(allocated_size.height);
	ubo.width = uint32_t(allocated_size.width);
	ubo.height = uint32_t(allocated_size.height);
	ubo.frame_index = p_inputs.frame_index;
	ubo.max_bounces = config.bounces;
	uint32_t flags = 0;
	if (config.sharc && p_allow_sharc) {
		flags |= FLAG_SHARC;
	}
	if (p_use_restir) {
		flags |= FLAG_RESTIR;
	}
	if (p_has_pt_signals) {
		flags |= FLAG_HAS_PT_SIGNALS;
	}
	flags |= p_inputs.sky_flags;
	if (p_inputs.use_radiance_octmap_array) {
		flags |= FLAG_RADIANCE_OCTMAP_ARRAY;
	}
	if (p_inputs.unified_direct) {
		flags |= FLAG_UNIFIED_DIRECT;
	}
	ubo.flags = flags;
	ubo.sky_energy = p_inputs.sky_energy;
	ubo.sky_color_or_orientation[0] = float(p_inputs.sky_color_or_orientation.x);
	ubo.sky_color_or_orientation[1] = float(p_inputs.sky_color_or_orientation.y);
	ubo.sky_color_or_orientation[2] = float(p_inputs.sky_color_or_orientation.z);
	ubo.emission_exposure = p_inputs.emission_exposure;
	ubo.sky_border_size[0] = float(p_inputs.sky_border_size.x);
	ubo.sky_border_size[1] = float(p_inputs.sky_border_size.y);
	ubo.ray_bias = p_inputs.ray_bias;
	ubo.max_distance = p_inputs.max_distance;
	for (int i = 0; i < 4; i++) {
		ubo.cloud_shadow_u[i] = p_inputs.cloud_shadow_u[i];
		ubo.cloud_shadow_v[i] = p_inputs.cloud_shadow_v[i];
	}
	ubo.cloud_shadow_params[0] = p_inputs.cloud_shadow_texture.is_valid() ? p_inputs.cloud_shadow_strength : 0.0f;
	ubo.cloud_shadow_params[1] = p_inputs.cloud_shadow_exponent;
	return p_rd->buffer_update(params_ubo, 0, sizeof(TraceParamsUbo), &ubo) == OK;
}

void PtIntegrator::_dispatch_trace(RD *p_rd, const FrameInputs &p_inputs, RayScene *p_ray_scene, bool p_hardware, bool p_use_restir) {
	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	PtTraceShaderRD *shader = p_hardware ? trace_shader_hw : trace_shader;
	RID version = p_hardware ? trace_version_hw : trace_version;
	RID pipeline = p_hardware ? trace_pipelines_hw[MODE_TRACE] : trace_pipelines[MODE_TRACE];
	RID shader_rid = shader->version_get_shader(version, MODE_TRACE);
	if (pipeline.is_null() || shader_rid.is_null()) {
		return;
	}

	const bool has_signals = p_inputs.diffuse_albedo_texture.is_valid() && p_inputs.specular_f0_rough_texture.is_valid();
	RID reservoir_buf = p_use_restir && restir.get_initial_reservoir_buffer().is_valid() ? restir.get_initial_reservoir_buffer() : dummy_reservoir_buffer;

	LocalVector<RD::Uniform> &uniforms = uniforms_scratch;
	uniforms.clear();
	uniforms.reserve(10);
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_inputs.depth_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_inputs.normal_roughness_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, has_signals ? p_inputs.diffuse_albedo_texture : dummy_rgba8));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, has_signals ? p_inputs.specular_f0_rough_texture : dummy_rgba8));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, nearest_sampler));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 5, raw_diffuse_rad_dist));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 6, raw_specular_rad_dist));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 7, params_ubo));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, reservoir_buf));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, p_inputs.color_texture.is_valid() ? p_inputs.color_texture : dummy_rgba16f));

	LocalVector<RD::Uniform> &scene_uniforms = scene_uniforms_scratch;
	scene_uniforms.clear();
	scene_uniforms.reserve(20);
	p_ray_scene->append_uniforms(scene_uniforms);

	RID sky_tex = p_inputs.sky_radiance_texture.is_valid() ? p_inputs.sky_radiance_texture : (p_inputs.use_radiance_octmap_array ? dummy_sky_array : dummy_sky_2d);
	RID direct_e_buf = p_ray_scene->get_direct_light_energy_buffer().is_valid() ? p_ray_scene->get_direct_light_energy_buffer() : dummy_reservoir_buffer;
	RID direct_x_buf = p_ray_scene->get_direct_light_exclude_buffer().is_valid() ? p_ray_scene->get_direct_light_exclude_buffer() : dummy_reservoir_buffer;
	RID emitter_cdf_buf = p_ray_scene->get_emitter_cdf_buffer().is_valid() ? p_ray_scene->get_emitter_cdf_buffer() : dummy_reservoir_buffer;
	RID cloud_tex = p_inputs.cloud_shadow_texture.is_valid() ? p_inputs.cloud_shadow_texture : dummy_rgba8;
	RID repeat_sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED);
	LocalVector<RD::Uniform> &sky_uniforms = sky_uniforms_scratch;
	sky_uniforms.clear();
	sky_uniforms.reserve(7);
	sky_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, sky_tex));
	sky_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 1, linear_sampler));
	sky_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, direct_e_buf));
	sky_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, direct_x_buf));
	sky_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, emitter_cdf_buf));
	sky_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, cloud_tex));
	sky_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 6, repeat_sampler));

	static const bool pt_profile = (OS::get_singleton() && OS::get_singleton()->get_environment("GARDEN_PT_PROFILE") == "1") ||
			(ProjectSettings::get_singleton() && ProjectSettings::get_singleton()->has_setting("rendering/global_illumination/path_tracing/profile") && bool(ProjectSettings::get_singleton()->get_setting("rendering/global_illumination/path_tracing/profile")));
	const uint32_t gx = Math::division_round_up(uint32_t(allocated_size.width), 8u);
	const uint32_t gy = Math::division_round_up(uint32_t(allocated_size.height), 8u);
	RID pipe_dir = p_hardware ? trace_pipelines_hw[MODE_TRACE_DIRECT] : trace_pipelines[MODE_TRACE_DIRECT];
	RID pipe_diff = p_hardware ? trace_pipelines_hw[MODE_TRACE_DIFFUSE] : trace_pipelines[MODE_TRACE_DIFFUSE];
	RID pipe_spec = p_hardware ? trace_pipelines_hw[MODE_TRACE_SPECULAR] : trace_pipelines[MODE_TRACE_SPECULAR];
	if (pipe_dir.is_valid() && pipe_diff.is_valid() && pipe_spec.is_valid()) {
		if (p_inputs.unified_direct) {
			RID sh_dir = shader->version_get_shader(version, MODE_TRACE_DIRECT);
			RD::ComputeListID list = p_rd->compute_list_begin();
			p_rd->compute_list_bind_compute_pipeline(list, pipe_dir);
			p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(sh_dir, 0, uniforms), 0);
			p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(sh_dir, 1, scene_uniforms), 1);
			p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(sh_dir, 2, sky_uniforms), 2);
			p_rd->compute_list_dispatch(list, gx, gy, 1);
			p_rd->compute_list_end();
			if (pt_profile) {
				p_rd->capture_timestamp("PT Direct End");
			}
		}
		{
			if (p_hardware && ser_pipelines[0].is_valid() && ser_hit_sbts[0].is_valid()) {
				RID sh_diff = trace_shader_ser->version_get_shader(trace_version_ser, 0);
				RD::RaytracingListID rt_list = p_rd->raytracing_list_begin();
				p_rd->raytracing_list_bind_raytracing_pipeline(rt_list, ser_pipelines[0]);
				p_rd->raytracing_list_bind_uniform_set(rt_list, cache->get_cache_vec(sh_diff, 0, uniforms), 0);
				p_rd->raytracing_list_bind_uniform_set(rt_list, cache->get_cache_vec(sh_diff, 1, scene_uniforms), 1);
				p_rd->raytracing_list_bind_uniform_set(rt_list, cache->get_cache_vec(sh_diff, 2, sky_uniforms), 2);
				p_rd->raytracing_list_trace_rays(rt_list, 0, ser_hit_sbts[0], uint32_t(allocated_size.width), uint32_t(allocated_size.height), 1);
				p_rd->raytracing_list_end();
			} else {
				RID sh_diff = shader->version_get_shader(version, MODE_TRACE_DIFFUSE);
				RD::ComputeListID list = p_rd->compute_list_begin();
				p_rd->compute_list_bind_compute_pipeline(list, pipe_diff);
				p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(sh_diff, 0, uniforms), 0);
				p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(sh_diff, 1, scene_uniforms), 1);
				p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(sh_diff, 2, sky_uniforms), 2);
				p_rd->compute_list_dispatch(list, gx, gy, 1);
				p_rd->compute_list_end();
			}
			if (pt_profile) {
				p_rd->capture_timestamp("PT Diffuse End");
			}
		}
		{
			if (p_hardware && ser_pipelines[1].is_valid() && ser_hit_sbts[1].is_valid()) {
				RID sh_spec = trace_shader_ser->version_get_shader(trace_version_ser, 1);
				RD::RaytracingListID rt_list = p_rd->raytracing_list_begin();
				p_rd->raytracing_list_bind_raytracing_pipeline(rt_list, ser_pipelines[1]);
				p_rd->raytracing_list_bind_uniform_set(rt_list, cache->get_cache_vec(sh_spec, 0, uniforms), 0);
				p_rd->raytracing_list_bind_uniform_set(rt_list, cache->get_cache_vec(sh_spec, 1, scene_uniforms), 1);
				p_rd->raytracing_list_bind_uniform_set(rt_list, cache->get_cache_vec(sh_spec, 2, sky_uniforms), 2);
				p_rd->raytracing_list_trace_rays(rt_list, 0, ser_hit_sbts[1], uint32_t(allocated_size.width), uint32_t(allocated_size.height), 1);
				p_rd->raytracing_list_end();
			} else {
				RID sh_spec = shader->version_get_shader(version, MODE_TRACE_SPECULAR);
				RD::ComputeListID list = p_rd->compute_list_begin();
				p_rd->compute_list_bind_compute_pipeline(list, pipe_spec);
				p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(sh_spec, 0, uniforms), 0);
				p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(sh_spec, 1, scene_uniforms), 1);
				p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(sh_spec, 2, sky_uniforms), 2);
				p_rd->compute_list_dispatch(list, gx, gy, 1);
				p_rd->compute_list_end();
			}
		}
		return;
	}
	RD::ComputeListID list = p_rd->compute_list_begin();
	p_rd->compute_list_bind_compute_pipeline(list, pipeline);
	p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(shader_rid, 0, uniforms), 0);
	p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(shader_rid, 1, scene_uniforms), 1);
	p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(shader_rid, 2, sky_uniforms), 2);
	p_rd->compute_list_dispatch(list, gx, gy, 1);
	p_rd->compute_list_end();
}

bool PtIntegrator::_dispatch_denoiser(const FrameInputs &p_inputs) {
	if (p_inputs.external_denoiser_active || p_inputs.color_texture.is_null()) {
		return false;
	}
	if (p_inputs.diffuse_albedo_texture.is_null() || p_inputs.specular_f0_rough_texture.is_null()) {
		return false;
	}
	if (p_inputs.primary_mv_texture.is_null() || p_inputs.specular_mv_texture.is_null()) {
		return false;
	}
	PtDenoiser::FrameInputs d_in;
	d_in.size = allocated_size;
	d_in.raw_diffuse = active_diffuse_rad_dist;
	d_in.raw_specular = active_specular_rad_dist;
	d_in.diffuse_albedo = p_inputs.diffuse_albedo_texture;
	d_in.specular_f0_rough = p_inputs.specular_f0_rough_texture;
	d_in.normal_roughness = p_inputs.normal_roughness_texture;
	d_in.depth = p_inputs.depth_texture;
	d_in.primary_mv = p_inputs.primary_mv_texture;
	d_in.specular_mv = p_inputs.specular_mv_texture;
	d_in.output_hdr = p_inputs.color_texture;
	d_in.luminance_texture = p_inputs.luminance_texture;
	d_in.auto_exposure_scale = p_inputs.auto_exposure_scale;
	d_in.luminance_multiplier = p_inputs.luminance_multiplier;
	d_in.history_reset = p_inputs.history_reset;
	d_in.unified_direct = p_inputs.unified_direct;
	d_in.frame_index = p_inputs.frame_index;
	d_in.matrices_valid = true;
	auto copy_proj = [](const Projection &p_p, float r_dst[16]) {
		for (int c = 0; c < 4; c++) {
			for (int r = 0; r < 4; r++) {
				r_dst[c * 4 + r] = float(p_p.columns[c][r]);
			}
		}
	};
	copy_proj(p_inputs.cam_projection, d_in.view_to_clip);
	copy_proj(p_inputs.prev_cam_projection, d_in.view_to_clip_prev);
	copy_proj(Projection(p_inputs.inv_view.affine_inverse()), d_in.world_to_view);
	copy_proj(Projection(p_inputs.prev_inv_view.affine_inverse()), d_in.world_to_view_prev);
	d_in.camera_near = p_inputs.camera_near;
	d_in.camera_far = p_inputs.camera_far;
	d_in.camera_fov = p_inputs.camera_fov;
	const Vector3 cam_p = p_inputs.inv_view.origin;
	const Vector3 cam_r = p_inputs.inv_view.basis.get_column(0);
	const Vector3 cam_u = p_inputs.inv_view.basis.get_column(1);
	const Vector3 cam_f = -p_inputs.inv_view.basis.get_column(2);
	d_in.camera_pos[0] = float(cam_p.x);
	d_in.camera_pos[1] = float(cam_p.y);
	d_in.camera_pos[2] = float(cam_p.z);
	d_in.camera_right[0] = float(cam_r.x);
	d_in.camera_right[1] = float(cam_r.y);
	d_in.camera_right[2] = float(cam_r.z);
	d_in.camera_up[0] = float(cam_u.x);
	d_in.camera_up[1] = float(cam_u.y);
	d_in.camera_up[2] = float(cam_u.z);
	d_in.camera_fwd[0] = float(cam_f.x);
	d_in.camera_fwd[1] = float(cam_f.y);
	d_in.camera_fwd[2] = float(cam_f.z);
	PtDenoiser::Config d_cfg;
	d_cfg.backend = PtDenoiser::resolve_configured_backend();
	return denoiser.denoise(d_in, d_cfg);
}

void PtIntegrator::_dispatch_composite(RD *p_rd, const FrameInputs &p_inputs, bool p_hardware) {
	UniformSetCacheRD *cache = UniformSetCacheRD::get_singleton();
	PtTraceShaderRD *shader = p_hardware ? trace_shader_hw : trace_shader;
	RID version = p_hardware ? trace_version_hw : trace_version;
	RID pipeline = p_hardware ? trace_pipelines_hw[MODE_COMPOSITE] : trace_pipelines[MODE_COMPOSITE];
	RID shader_rid = shader->version_get_shader(version, MODE_COMPOSITE);
	if (pipeline.is_null() || shader_rid.is_null() || p_inputs.color_texture.is_null()) {
		return;
	}
	const bool has_signals = p_inputs.diffuse_albedo_texture.is_valid() && p_inputs.specular_f0_rough_texture.is_valid();
	LocalVector<RD::Uniform> &uniforms = uniforms_scratch;
	uniforms.clear();
	uniforms.reserve(10);
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, p_inputs.depth_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, p_inputs.normal_roughness_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, has_signals ? p_inputs.diffuse_albedo_texture : dummy_rgba8));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, has_signals ? p_inputs.specular_f0_rough_texture : dummy_rgba8));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 4, nearest_sampler));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 5, active_diffuse_rad_dist));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 6, active_specular_rad_dist));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 7, params_ubo));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, dummy_reservoir_buffer));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, p_inputs.color_texture));

	RD::ComputeListID list = p_rd->compute_list_begin();
	p_rd->compute_list_bind_compute_pipeline(list, pipeline);
	p_rd->compute_list_bind_uniform_set(list, cache->get_cache_vec(shader_rid, 0, uniforms), 0);
	p_rd->compute_list_dispatch(list, Math::division_round_up(uint32_t(allocated_size.width), 8u), Math::division_round_up(uint32_t(allocated_size.height), 8u), 1);
	p_rd->compute_list_end();
}

void PtIntegrator::_copy_prev_gbuffer(RD *p_rd, const FrameInputs &p_inputs) {
	if (p_inputs.depth_texture.is_null() || p_inputs.normal_roughness_texture.is_null()) {
		return;
	}
	RD::TextureFormat d_fmt = p_rd->texture_get_format(p_inputs.depth_texture);
	RD::TextureFormat nr_fmt = p_rd->texture_get_format(p_inputs.normal_roughness_texture);
	const bool d_copyable = (d_fmt.usage_bits & RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT) != 0;
	const bool nr_copyable = (nr_fmt.usage_bits & RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT) != 0;
	if (!d_copyable || !nr_copyable) {
		has_prev_gbuffer = false;
		return;
	}
	const uint32_t wanted_depth_usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT | (d_fmt.usage_bits & RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
	if (prev_depth_texture.is_valid()) {
		const RD::TextureFormat prev_d_fmt = p_rd->texture_get_format(prev_depth_texture);
		if (prev_d_fmt.format != d_fmt.format || prev_d_fmt.width != d_fmt.width || prev_d_fmt.height != d_fmt.height || prev_d_fmt.usage_bits != wanted_depth_usage) {
			p_rd->free_rid(prev_depth_texture);
			prev_depth_texture = RID();
		}
	}
	if (prev_depth_texture.is_null()) {
		d_fmt.usage_bits = wanted_depth_usage;
		d_fmt.mipmaps = 1;
		d_fmt.array_layers = 1;
		d_fmt.samples = RD::TEXTURE_SAMPLES_1;
		prev_depth_texture = p_rd->texture_create(d_fmt, RD::TextureView());
	}
	if (prev_normal_roughness_texture.is_null()) {
		nr_fmt.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
		nr_fmt.mipmaps = 1;
		nr_fmt.array_layers = 1;
		nr_fmt.samples = RD::TEXTURE_SAMPLES_1;
		prev_normal_roughness_texture = p_rd->texture_create(nr_fmt, RD::TextureView());
	}
	const bool can_copy_depth = (p_rd->texture_get_format(p_inputs.depth_texture).usage_bits & RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT) != 0;
	const bool can_copy_nr = (p_rd->texture_get_format(p_inputs.normal_roughness_texture).usage_bits & RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT) != 0;
	if (can_copy_depth && can_copy_nr && prev_depth_texture.is_valid() && prev_normal_roughness_texture.is_valid()) {
		const Vector3 size_v(float(allocated_size.width), float(allocated_size.height), 1.0f);
		const Error err_depth = p_rd->texture_copy(p_inputs.depth_texture, prev_depth_texture, Vector3(), Vector3(), size_v, 0, 0, 0, 0);
		const Error err_nr = p_rd->texture_copy(p_inputs.normal_roughness_texture, prev_normal_roughness_texture, Vector3(), Vector3(), size_v, 0, 0, 0, 0);
		has_prev_gbuffer = (err_depth == OK && err_nr == OK);
	} else {
		has_prev_gbuffer = false;
	}
}

void PtIntegrator::dispatch_frame(const FrameInputs &p_inputs, RayScene *p_ray_scene) {
	if (!is_enabled()) {
		return;
	}
	if (p_inputs.history_reset || !p_ray_scene || !p_ray_scene->is_ready() ||
			p_inputs.depth_texture.is_null() || p_inputs.normal_roughness_texture.is_null()) {
		restir.reset_history();
		has_prev_gbuffer = false;
	}
	if (!p_ray_scene || !p_ray_scene->is_ready()) {
		return;
	}
	if (p_inputs.depth_texture.is_null() || p_inputs.normal_roughness_texture.is_null()) {
		return;
	}
	RD *rd = RD::get_singleton();
	if (!rd) {
		restir.reset_history();
		has_prev_gbuffer = false;
		return;
	}
	const uint32_t alpha_gen = p_ray_scene->get_alpha_generation();
	bool use_hw = p_ray_scene->uses_hardware();
	if (use_hw && !_ensure_hw_pipelines(p_inputs.use_radiance_octmap_array, alpha_gen)) {
		p_ray_scene->refuse_hardware("the path tracing hardware shader or its pipelines could not be made");
		use_hw = false;
	}
	if (!use_hw && !_ensure_sw_pipelines(p_inputs.use_radiance_octmap_array, alpha_gen)) {
		restir.reset_history();
		has_prev_gbuffer = false;
		return;
	}

	static const bool pt_profile = (OS::get_singleton() && OS::get_singleton()->get_environment("GARDEN_PT_PROFILE") == "1") ||
			(ProjectSettings::get_singleton() && ProjectSettings::get_singleton()->has_setting("rendering/global_illumination/path_tracing/profile") && bool(ProjectSettings::get_singleton()->get_setting("rendering/global_illumination/path_tracing/profile")));
	if (pt_profile && RSG::utilities) {
		RSG::utilities->capturing_timestamps = true;
	}
	if (pt_profile && p_inputs.frame_index > 0 && (p_inputs.frame_index % 120u) == 0u) {
		const uint32_t ts_count = rd->get_captured_timestamps_count();
		if (ts_count >= 2u) {
			const uint64_t t0 = rd->get_captured_timestamp_gpu_time(0);
			const uint64_t t_end = rd->get_captured_timestamp_gpu_time(ts_count - 1u);
			const double total_ms = double(t_end - t0) / 1000000.0;
			String line = vformat("PT_GPU_PROFILE frame=%d gpu_total=%.2fms", uint64_t(rd->get_captured_timestamps_frame()), total_ms);
			for (uint32_t i = 1u; i < ts_count; i++) {
				const uint64_t prev_t = rd->get_captured_timestamp_gpu_time(i - 1u);
				const uint64_t cur_t = rd->get_captured_timestamp_gpu_time(i);
				const double dt = (cur_t >= prev_t) ? (double(cur_t - prev_t) / 1000000.0) : 0.0;
				if (dt >= 0.05) {
					line += vformat(" | %s=%.2f", rd->get_captured_timestamp_name(i - 1u), dt);
				}
			}
			print_line(line);
		}
	}

	const bool use_restir = config.restir_pt && restir.sync_buffers(allocated_size);
	const bool has_signals = p_inputs.diffuse_albedo_texture.is_valid() && p_inputs.specular_f0_rough_texture.is_valid();
	if (!_upload_params(rd, p_inputs, use_restir, has_signals)) {
		restir.reset_history();
		has_prev_gbuffer = false;
		return;
	}
	if (pt_profile) {
		rd->capture_timestamp("PT Trace Begin");
	}
	_dispatch_trace(rd, p_inputs, p_ray_scene, use_hw, use_restir);
	if (pt_profile) {
		rd->capture_timestamp("PT Trace End");
	}

	if (use_restir) {
		PtRestir::RunInputs r_in;
		r_in.depth_texture = p_inputs.depth_texture;
		r_in.normal_roughness_texture = p_inputs.normal_roughness_texture;
		r_in.prev_depth_texture = has_prev_gbuffer ? prev_depth_texture : p_inputs.depth_texture;
		r_in.prev_normal_roughness_texture = has_prev_gbuffer ? prev_normal_roughness_texture : p_inputs.normal_roughness_texture;
		r_in.in_diffuse_rad_dist = raw_diffuse_rad_dist;
		r_in.in_specular_rad_dist = raw_specular_rad_dist;
		r_in.out_diffuse_rad_dist = restir_diffuse_rad_dist;
		r_in.out_specular_rad_dist = restir_specular_rad_dist;
		r_in.inv_projection = p_inputs.inv_projection;
		r_in.inv_view = p_inputs.inv_view;
		r_in.prev_view_projection = p_inputs.prev_view_projection;
		r_in.frame_index = p_inputs.frame_index;
		r_in.has_initial_reservoirs = true;
		r_in.has_prev_gbuffer = has_prev_gbuffer;
		r_in.unified_direct = p_inputs.unified_direct;
		r_in.ray_scene = p_ray_scene;
		if (restir.run(r_in)) {
			active_diffuse_rad_dist = restir_diffuse_rad_dist;
			active_specular_rad_dist = restir_specular_rad_dist;
			_copy_prev_gbuffer(rd, p_inputs);
			if (pt_profile) {
				rd->capture_timestamp("PT CopyPrevGBuf End");
			}
		} else {
			if (p_inputs.unified_direct) {
				// Trace skipped writing indirect diffuse on reconnectable pixels while
				// expecting ReSTIR to resolve it; re-trace without ReSTIR or SHARC
				// updates so fallback radiance is complete with zero double-counting.
				if (!_upload_params(rd, p_inputs, false, has_signals, false)) {
					has_prev_gbuffer = false;
					return;
				}
				_dispatch_trace(rd, p_inputs, p_ray_scene, use_hw, false);
			}
			active_diffuse_rad_dist = raw_diffuse_rad_dist;
			active_specular_rad_dist = raw_specular_rad_dist;
			has_prev_gbuffer = false;
		}
	} else {
		restir.reset_history();
		has_prev_gbuffer = false;
		active_diffuse_rad_dist = raw_diffuse_rad_dist;
		active_specular_rad_dist = raw_specular_rad_dist;
	}

	const bool denoised = _dispatch_denoiser(p_inputs);
	if (!denoised && config.composite_fallback && !p_inputs.external_denoiser_active && p_inputs.color_texture.is_valid()) {
		_dispatch_composite(rd, p_inputs, use_hw);
	}
	if (pt_profile) {
		rd->capture_timestamp("PT Denoiser End");
	}
}

void PtIntegrator::release_textures() {
	RD *rd = RD::get_singleton();
	auto free_tex = [rd](RID &r_rid) {
		if (r_rid.is_valid() && rd) {
			rd->free_rid(r_rid);
		}
		r_rid = RID();
	};
	free_tex(raw_diffuse_rad_dist);
	free_tex(raw_specular_rad_dist);
	free_tex(restir_diffuse_rad_dist);
	free_tex(restir_specular_rad_dist);
	free_tex(prev_depth_texture);
	free_tex(prev_normal_roughness_texture);
	active_diffuse_rad_dist = RID();
	active_specular_rad_dist = RID();
	allocated_size = Size2i();
	has_prev_gbuffer = false;
	denoiser.release_textures();
}

void PtIntegrator::release_sized_resources() {
	release_textures();
	restir.release_buffers();
}

void PtIntegrator::release() {
	warm_up.reset();
	release_textures();
	restir.release();
	denoiser.release();
	_release_shaders();
	RD *rd = RD::get_singleton();
	auto free_rid = [rd](RID &r_rid) {
		if (r_rid.is_valid() && rd) {
			rd->free_rid(r_rid);
		}
		r_rid = RID();
	};
	free_rid(nearest_sampler);
	free_rid(linear_sampler);
	free_rid(params_ubo);
	free_rid(dummy_rgba8);
	free_rid(dummy_rgba16f);
	free_rid(dummy_sky_2d);
	free_rid(dummy_sky_array);
	free_rid(dummy_reservoir_buffer);
}

} // namespace RendererRD
