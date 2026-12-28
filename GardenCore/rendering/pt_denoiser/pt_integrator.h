/**************************************************************************/
/*  pt_integrator.h                                                       */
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
#include "GardenCore/rendering/pt_denoiser/pt_restir.h"

#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/math/vector2i.h"
#include "core/math/vector3.h"
#include "servers/rendering/renderer_rd/pipeline_warm_up_rd.h"
#include "servers/rendering/rendering_device.h"

class PtTraceShaderRD;
class PtTraceSerShaderRD;

namespace RendererRD {

class RayScene;

class PtIntegrator {
public:
	static constexpr uint32_t MIN_BOUNCES = 1;
	static constexpr uint32_t MAX_BOUNCES = 6;
	static constexpr uint32_t DEFAULT_BOUNCES = 3;

	static constexpr uint32_t FLAG_SHARC = 1u << 0;
	static constexpr uint32_t FLAG_RESTIR = 1u << 1;
	static constexpr uint32_t FLAG_HAS_PT_SIGNALS = 1u << 2;
	static constexpr uint32_t FLAG_SKY_MODE_COLOR = 1u << 3;
	static constexpr uint32_t FLAG_SKY_MODE_SKY = 1u << 4;
	static constexpr uint32_t FLAG_SKY_ORIENTATION_SIGN = 1u << 5;
	static constexpr uint32_t FLAG_RADIANCE_OCTMAP_ARRAY = 1u << 6;
	static constexpr uint32_t FLAG_UNIFIED_DIRECT = 1u << 7;

	struct Config {
		bool enabled = false;
		uint32_t bounces = DEFAULT_BOUNCES;
		bool restir_pt = true;
		bool sharc = true;
		bool composite_fallback = true;
	};

	struct FrameInputs {
		RID depth_texture;
		RID normal_roughness_texture;
		RID color_texture;
		RID diffuse_albedo_texture;
		RID specular_f0_rough_texture;
		RID primary_mv_texture;
		RID specular_mv_texture;
		RID sky_radiance_texture;
		RID cloud_shadow_texture;
		RID luminance_texture;
		float auto_exposure_scale = 0.4f;
		float luminance_multiplier = 1.0f;
		float cloud_shadow_u[4] = {};
		float cloud_shadow_v[4] = {};
		float cloud_shadow_strength = 0.0f;
		float cloud_shadow_exponent = 1.0f;
		Vector3 sky_color_or_orientation;
		uint32_t sky_flags = 0;
		Vector2 sky_border_size;
		float sky_energy = 1.0f;
		float emission_exposure = 1.0f;
		float ray_bias = 0.015f;
		float max_distance = 512.0f;
		Projection inv_projection;
		Transform3D inv_view;
		Projection prev_view_projection;
		Projection cam_projection;
		Projection prev_cam_projection;
		Transform3D prev_inv_view;
		float camera_near = 0.05f;
		float camera_far = 4000.0f;
		float camera_fov = 1.0472f;
		uint32_t frame_index = 0;
		bool use_radiance_octmap_array = false;
		bool external_denoiser_active = false;
		bool history_reset = false;
		bool unified_direct = false;
	};

	static Config read_settings();

	PtIntegrator() = default;
	~PtIntegrator();

	// Compiles every pipeline the settings ask for on a worker thread. Returns false until they are ready.
	bool warm_up_pipelines(bool p_hardware, bool p_use_octmap_array, uint32_t p_alpha_gen);
	bool sync_buffers(const Size2i &p_size);
	void dispatch_frame(const FrameInputs &p_inputs, RayScene *p_ray_scene);
	void release_textures();
	// Frees what depends on the viewport size and keeps the pipelines.
	void release_sized_resources();
	void release();

	bool is_enabled() const { return config.enabled && raw_diffuse_rad_dist.is_valid() && raw_specular_rad_dist.is_valid(); }
	// False while a warm-up job runs: it owns the shaders, and releasing them would wait for it.
	bool has_resources() { return (!warm_up.is_running() || warm_up.is_done()) && (allocated_size != Size2i() || trace_shader != nullptr || trace_shader_hw != nullptr || trace_shader_ser != nullptr || restir.is_ready() || denoiser.get_size() != Size2i()); }
	Size2i get_size() const { return allocated_size; }
	RID get_diffuse_radiance() const { return active_diffuse_rad_dist.is_valid() ? active_diffuse_rad_dist : raw_diffuse_rad_dist; }
	RID get_specular_radiance() const { return active_specular_rad_dist.is_valid() ? active_specular_rad_dist : raw_specular_rad_dist; }
	RID get_raw_diffuse_radiance() const { return raw_diffuse_rad_dist; }
	RID get_raw_specular_radiance() const { return raw_specular_rad_dist; }
	PtRestir &get_restir() { return restir; }
	const PtRestir &get_restir() const { return restir; }
	PtDenoiser &get_denoiser() { return denoiser; }
	const PtDenoiser &get_denoiser() const { return denoiser; }

private:
	enum Mode {
		MODE_TRACE = 0,
		MODE_COMPOSITE = 1,
		MODE_TRACE_DIRECT = 2,
		MODE_TRACE_DIFFUSE = 3,
		MODE_TRACE_SPECULAR = 4,
		MODE_MAX = 5,
	};

	struct TraceParamsUbo {
		float inv_proj[16];
		float inv_view[16];
		float inv_size[2];
		uint32_t width;
		uint32_t height;
		uint32_t frame_index;
		uint32_t max_bounces;
		uint32_t flags;
		float sky_energy;
		float sky_color_or_orientation[3];
		float emission_exposure;
		float sky_border_size[2];
		float ray_bias;
		float max_distance;
		float cloud_shadow_u[4];
		float cloud_shadow_v[4];
		float cloud_shadow_params[4];
	};

	static_assert(sizeof(TraceParamsUbo) == 240);

	Config config;
	Size2i allocated_size;
	RID raw_diffuse_rad_dist;
	RID raw_specular_rad_dist;
	RID restir_diffuse_rad_dist;
	RID restir_specular_rad_dist;
	RID active_diffuse_rad_dist;
	RID active_specular_rad_dist;
	RID prev_depth_texture;
	RID prev_normal_roughness_texture;
	bool has_prev_gbuffer = false;

	RID nearest_sampler;
	RID linear_sampler;
	RID params_ubo;
	RID dummy_rgba8;
	RID dummy_rgba16f;
	RID dummy_sky_2d;
	RID dummy_sky_array;
	RID dummy_reservoir_buffer;

	PtTraceShaderRD *trace_shader = nullptr;
	RID trace_version;
	RID trace_pipelines[MODE_MAX];
	PtTraceShaderRD *trace_shader_hw = nullptr;
	RID trace_version_hw;
	RID trace_pipelines_hw[MODE_MAX];
	PtTraceSerShaderRD *trace_shader_ser = nullptr;
	RID trace_version_ser;
	RID ser_pipelines[2];
	RID ser_hit_sbts[2];
	static constexpr uint8_t SW_PIPELINE_MAX_RETRIES = 3;

	bool sw_attempted = false;
	bool sw_valid = false;
	uint8_t sw_pipeline_failures = 0;
	bool hw_attempted = false;
	bool hw_valid = false;
	bool radiance_octmap_array = false;
	uint32_t alpha_generation = 0;

	PtRestir restir;
	PtDenoiser denoiser;
	LocalVector<RD::Uniform> uniforms_scratch;
	LocalVector<RD::Uniform> scene_uniforms_scratch;
	LocalVector<RD::Uniform> sky_uniforms_scratch;

	struct WarmUpKey {
		bool hardware = false;
		bool octmap_array = false;
		bool restir = false;
		uint32_t alpha_gen = 0;
		bool operator==(const WarmUpKey &p_other) const {
			return hardware == p_other.hardware && octmap_array == p_other.octmap_array && restir == p_other.restir && alpha_gen == p_other.alpha_gen;
		}
	};
	WarmUpKey warm_up_key;
	PipelineWarmUpRD warm_up;

	void _warm_up();

	bool _ensure_shared_resources(RD *p_rd);
	void _drop_failed_sw_pipelines();
	bool _ensure_sw_pipelines(bool p_use_octmap_array, uint32_t p_alpha_gen);
	bool _ensure_hw_pipelines(bool p_use_octmap_array, uint32_t p_alpha_gen);
	void _release_shaders();
	bool _allocate_textures(const Size2i &p_size);
	bool _upload_params(RD *p_rd, const FrameInputs &p_inputs, bool p_use_restir, bool p_has_pt_signals, bool p_allow_sharc = true);
	void _dispatch_trace(RD *p_rd, const FrameInputs &p_inputs, RayScene *p_ray_scene, bool p_hardware, bool p_use_restir);
	bool _dispatch_denoiser(const FrameInputs &p_inputs);
	void _dispatch_composite(RD *p_rd, const FrameInputs &p_inputs, bool p_hardware);
	void _copy_prev_gbuffer(RD *p_rd, const FrameInputs &p_inputs);
	static void _store_projection(const Projection &p_proj, float *r_out);
	static void _store_transform(const Transform3D &p_xform, float *r_out);
};

} // namespace RendererRD
