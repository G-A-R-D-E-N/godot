/**************************************************************************/
/*  ss_effects.h                                                          */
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

#include "servers/rendering/renderer_rd/pipeline_deferred_rd.h"
#include "servers/rendering/renderer_rd/shaders/effects/cortao_filter.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/cortao_main.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/cortao_prepass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/gtao.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_contact_shadows.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_contact_shadows_combine.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_gi.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection_downsample.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection_filter.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection_hiz.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection_resolve.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/screen_space_reflection_stochastic.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ss_effects_downsample.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssao.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssao_blur.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssao_importance_map.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssao_interleave.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssil.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssil_blur.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssil_importance_map.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/ssil_interleave.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/subsurface_scattering.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/subsurface_scattering_tiles.glsl.gen.h"

#define RB_SCOPE_SSLF SNAME("rb_sslf")
#define RB_SCOPE_SSDS SNAME("rb_ssds")
#define RB_SCOPE_SSIL SNAME("rb_ssil")
#define RB_SCOPE_SSGI SNAME("rb_ssgi")
#define RB_SSGI_FAST_0 SNAME("ssgi_fast_0")
#define RB_SSGI_FAST_1 SNAME("ssgi_fast_1")
#define RB_SCOPE_SSAO SNAME("rb_ssao")
#define RB_SCOPE_SSR SNAME("rb_ssr")
#define RB_SCOPE_SSCS SNAME("rb_sscs")
#define RB_SCOPE_GTAO SNAME("rb_gtao")
#define RB_SCOPE_CORTAO SNAME("rb_cortao")
#define RB_SCOPE_BOUNCE_SOURCE SNAME("rb_bounce_source")
#define RB_SCOPE_REFLECTION_SOURCE SNAME("rb_reflection_source")

#define RB_LINEAR_DEPTH SNAME("linear_depth")
#define RB_LINEAR_DEPTH_PREVIOUS SNAME("linear_depth_previous")
#define RB_SOURCE SNAME("source")
#define RB_FINAL SNAME("final")
#define RB_LAST_FRAME SNAME("last_frame")
#define RB_DEINTERLEAVED SNAME("deinterleaved")
#define RB_DEINTERLEAVED_PONG SNAME("deinterleaved_pong")
#define RB_EDGES SNAME("edges")
#define RB_IMPORTANCE_MAP SNAME("importance_map")
#define RB_IMPORTANCE_PONG SNAME("importance_pong")

#define RB_NORMAL_ROUGHNESS SNAME("normal_roughness")
#define RB_HIZ SNAME("hiz")
#define RB_SSR SNAME("ssr")
#define RB_MIP_LEVEL SNAME("mip_level")
#define RB_SSR_RAY_RADIANCE SNAME("ray_radiance")
#define RB_SSR_RAY_HIT SNAME("ray_hit")
#define RB_SSR_HIT_DISTANCE SNAME("hit_distance")
#define RB_SSR_RESOLVED SNAME("resolved")
#define RB_SSR_RESOLVED_INFO SNAME("resolved_info")
#define RB_SSR_OUTPUT_0 SNAME("output_0")
#define RB_SSR_OUTPUT_1 SNAME("output_1")
#define RB_SSR_HISTORY_LENGTH_0 SNAME("history_length_0")
#define RB_SSR_HISTORY_LENGTH_1 SNAME("history_length_1")

#define RB_SSCS SNAME("sscs")
#define RB_SSCS_COMBINED SNAME("sscs_combined")

#define RB_GTAO_DEPTH SNAME("working_depth")
#define RB_GTAO_NORMAL SNAME("working_normal")
#define RB_GTAO_TERM SNAME("ao_term")
#define RB_GTAO_TERM_PONG SNAME("ao_term_pong")
#define RB_GTAO_BENT_NORMAL SNAME("bent_normal")
#define RB_CORTAO_PACKED SNAME("packed_data")
#define RB_CORTAO_RAW SNAME("ao_raw")

class RenderSceneBuffersRD;

namespace RendererRD {

class CopyEffects;
struct DepthPyramidBinding;

class SSEffects {
private:
	static SSEffects *singleton;

public:
	static SSEffects *get_singleton() { return singleton; }

	SSEffects();
	~SSEffects();

	/* Last Frame */

	void allocate_last_frame_buffer(Ref<RenderSceneBuffersRD> p_render_buffers, bool p_use_ssil, bool p_use_ssr);
	void copy_internal_texture_to_last_frame(Ref<RenderSceneBuffersRD> p_render_buffers, CopyEffects &p_copy_effects);

	static constexpr RD::DataFormat LIGHTING_SOURCE_FORMAT = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	static constexpr uint32_t LIGHTING_SOURCE_USAGE_BITS = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	void allocate_lighting_sources(Ref<RenderSceneBuffersRD> p_render_buffers, bool p_bounce, bool p_reflection);
	void clear_lighting_sources(Ref<RenderSceneBuffersRD> p_render_buffers);
	void build_lighting_source_mipmaps(Ref<RenderSceneBuffersRD> p_render_buffers, CopyEffects &p_copy_effects);

	static bool is_unified_hiz_enabled();
	bool build_unified_hiz(Ref<RenderSceneBuffersRD> p_render_buffers, bool p_force_rebuild = false, bool p_depth_is_finished = true, bool p_without_full_size = false);

	/* SS Downsampler */

	void downsample_depth(Ref<RenderSceneBuffersRD> p_render_buffers, uint32_t p_view, const Projection &p_projection);

	/* SSIL */
	void ssil_set_quality(RSE::EnvironmentSSILQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to);

	struct SSILRenderBuffers {
		bool half_size = false;
		int buffer_width;
		int buffer_height;
		int half_buffer_width;
		int half_buffer_height;
	};

	struct SSILSettings {
		float radius = 1.0;
		float intensity = 2.0;
		float sharpness = 0.98;
		float normal_rejection = 1.0;
		float exposure = 1.0;
		RID exposure_texture;
		Vector2 depth_ndc;

		Size2i full_screen_size;
	};

	void ssil_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSILRenderBuffers &p_ssil_buffers, const SSILSettings &p_settings);
	void screen_space_indirect_lighting(Ref<RenderSceneBuffersRD> p_render_buffers, SSILRenderBuffers &p_ssil_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const Projection &p_last_projection, const SSILSettings &p_settings);
	void ssil_store_previous_depth(Ref<RenderSceneBuffersRD> p_render_buffers);
	RID ssil_get_output(Ref<RenderSceneBuffersRD> p_render_buffers, const SSILRenderBuffers &p_ssil_buffers, int p_view = -1) const;

	struct SSGIRenderBuffers {
		bool half_size = true;
		bool unified_hiz = false;
		bool output_valid = false;
		uint32_t rays = 1;
		uint32_t mipmaps = 1;
		Size2i trace_size;
		uint32_t history_index = 0;
	};

	struct SSGISettings {
		float max_distance = 5.0;
		float intensity = 1.0;
		float exposure = 1.0;
		RID exposure_texture;
		const Projection *projections = nullptr;
		const Projection *reprojections = nullptr;
		const Projection *prev_projections = nullptr;
		const Vector3 *eye_offsets = nullptr;
		Transform3D cur_to_prev;
		Basis view_to_world;
		uint32_t frame = 0;
		bool history_valid = false;
		uint32_t debug_mode = 0;
	};

	void ssgi_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSGIRenderBuffers &p_ssgi_buffers);
	void screen_space_gi(Ref<RenderSceneBuffersRD> p_render_buffers, SSGIRenderBuffers &p_ssgi_buffers, const RID *p_normal_roughness_slices, RendererRD::CopyEffects &p_copy_effects, const SSGISettings &p_settings);
	RID ssgi_get_output(Ref<RenderSceneBuffersRD> p_render_buffers, const SSGIRenderBuffers &p_ssgi_buffers, int p_view = -1) const;

	/* SSAO */
	void ssao_set_quality(RSE::EnvironmentAOQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to);

	struct SSAORenderBuffers {
		bool half_size = false;
		int buffer_width;
		int buffer_height;
		int half_buffer_width;
		int half_buffer_height;
	};

	struct SSAOSettings {
		float radius = 1.0;
		float intensity = 2.0;
		float power = 1.5;
		float detail = 0.5;
		float horizon = 0.06;
		float sharpness = 0.98;

		Size2i full_screen_size;
	};

	void ssao_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSAORenderBuffers &p_ssao_buffers, const SSAOSettings &p_settings);
	void generate_ssao(Ref<RenderSceneBuffersRD> p_render_buffers, SSAORenderBuffers &p_ssao_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const SSAOSettings &p_settings);

	struct GTAORenderBuffers {
		bool half_size = false;
		bool bent_normals = false;
		bool normals_from_depth = false;
		Size2i work_size;
	};

	struct GTAOSettings {
		float radius = 1.0;
		float intensity = 2.0;
		float power = 1.5;
		int slices = 3;
		int steps = 3;
		int denoise_passes = 2;
		bool half_size = true;
		bool bent_normals = false;
		bool normals_from_depth = false;
		uint32_t noise_index = 0;

		Size2i full_screen_size;
	};

	static constexpr int GTAO_DEPTH_MIPMAPS = 5;
	bool gtao_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, GTAORenderBuffers &p_gtao_buffers, const GTAOSettings &p_settings);
	void generate_gtao(Ref<RenderSceneBuffersRD> p_render_buffers, GTAORenderBuffers &p_gtao_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const GTAOSettings &p_settings);

	struct CORTAORenderBuffers {
		Size2i size;
		uint32_t mipmaps = 0;
		bool filter = false;
	};

	struct CORTAOSettings {
		float radius = 1.0;
		float intensity = 2.0;
		float power = 1.5;
		int quality = 2;
		float screen_radius = 0.2;
		float mip_bias = -4.0;
		float max_slope_compensation = 4.0;
		float backface_threshold = 0.5;
		float backface_boost = 0.0;
		int filter = 2;
		bool filter_symmetry = true;
		float filter_depth_sensitivity = 512.0;
		float filter_normal_sensitivity = 128.0;
		uint32_t random_seed = 0;

		Size2i full_screen_size;
	};

	static constexpr uint32_t CORTAO_MAX_MIPMAPS = 8;
	bool cortao_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, CORTAORenderBuffers &p_cortao_buffers, const CORTAOSettings &p_settings);
	void generate_cortao(Ref<RenderSceneBuffersRD> p_render_buffers, CORTAORenderBuffers &p_cortao_buffers, uint32_t p_view, RID p_normal_buffer, const Projection &p_projection, const CORTAOSettings &p_settings);

	/* Screen Space Reflection */
	void ssr_set_half_size(bool p_half_size);
	bool ssr_is_half_size() const { return ssr_half_size; }

	struct SSRRenderBuffers {
		Size2i size;
		uint32_t mipmaps = 1;
		bool half_size = false;
		bool stochastic = false;
		bool unified_hiz = false;
		bool output_valid = false;
		uint32_t rays = 1;
		uint32_t history_index = 0;
		StringName hiz_scope;
		StringName normal_scope;
		uint32_t hiz_base_mip = 0;
		uint32_t source_depth_mip = 0;
	};

	struct SSRTemporalData {
		const Projection *prev_projections = nullptr;
		Transform3D cur_to_prev;
		uint32_t frame = 0;
		bool validate_source = false;
		bool history_valid = false;
		bool write_hit_distance = false;
	};

	struct SSRFillInputs {
		RID scene_ubo;
		RID hiz;
		RID normal_roughness;
		RID ray_radiance;
		RID ray_hit;
		Size2i trace_size;
		uint32_t rays = 1;
		uint32_t view = 0;
		float roughness_cutoff = 1.0;
	};

	class SSRFill {
	public:
		virtual void fill(const SSRFillInputs &p_inputs) = 0;
		virtual ~SSRFill() {}
	};

	void ssr_set_fill(SSRFill *p_fill) { ssr_fill = p_fill; }

	void ssr_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSRRenderBuffers &p_ssr_buffers, const RD::DataFormat p_color_format);
	void screen_space_reflection(Ref<RenderSceneBuffersRD> p_render_buffers, SSRRenderBuffers &p_ssr_buffers, const RID *p_normal_roughness_slices, int p_max_steps, float p_fade_in, float p_fade_out, float p_tolerance, const Projection *p_projections, const Projection *p_reprojections, const Vector3 *p_eye_offsets, RendererRD::CopyEffects &p_copy_effects, float p_exposure, RID p_exposure_texture, const SSRTemporalData &p_temporal);
	RID ssr_get_output(Ref<RenderSceneBuffersRD> p_render_buffers, const SSRRenderBuffers &p_ssr_buffers) const;

	/* subsurface scattering */
	void sss_set_quality(RSE::SubSurfaceScatteringQuality p_quality);
	RSE::SubSurfaceScatteringQuality sss_get_quality() const;
	void sss_set_scale(float p_scale, float p_depth_scale);

	void sub_surface_scattering(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_diffuse, RID p_depth, RID p_radius, const Projection &p_camera, const Size2i &p_screen_size, uint32_t p_taa_frame, RID p_specular = RID());

	/* Screen Space Shadows */
	struct SSCSRenderBuffers {
		Size2i size;
		uint32_t light_count = 0;
		uint32_t layer_count = 0;
	};

	struct SSCSSettings {
		RSE::ScreenSpaceContactShadowsLength quality = RSE::SCREEN_SPACE_CONTACT_SHADOWS_LENGTH_MEDIUM;
		float surface_thickness = 0.01f;
		bool ray_confidence = true;
		bool plane_rejection = true;
		bool half_size = false;
	};

	void sscs_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, SSCSRenderBuffers &p_sscs_buffers, uint32_t p_contact_shadow_count);
	void screen_space_contact_shadows(Ref<RenderSceneBuffersRD> p_render_buffers, SSCSRenderBuffers &p_sscs_buffers, const SSCSSettings &p_settings, const Projection *p_projections, const Vector4 &p_light_vector, uint32_t p_light_index, float p_blur, float p_taa_frame_count);
	RID sscs_combine_for_debug(Ref<RenderSceneBuffersRD> p_render_buffers, const SSCSRenderBuffers &p_sscs_buffers);

private:
	/* Settings */

	RSE::EnvironmentAOQuality ssao_quality = RSE::ENV_AO_QUALITY_MEDIUM;
	bool ssao_half_size = false;
	float ssao_adaptive_target = 0.5;
	int ssao_blur_passes = 2;
	float ssao_fadeout_from = 50.0;
	float ssao_fadeout_to = 300.0;

	RSE::EnvironmentSSILQuality ssil_quality = RSE::ENV_SSIL_QUALITY_MEDIUM;
	bool ssil_half_size = false;
	float ssil_adaptive_target = 0.5;
	int ssil_blur_passes = 4;
	float ssil_fadeout_from = 50.0;
	float ssil_fadeout_to = 300.0;

	bool ssr_half_size = false;

	RSE::SubSurfaceScatteringQuality sss_quality = RSE::SUB_SURFACE_SCATTERING_QUALITY_MEDIUM;
	float sss_scale = 0.05;
	float sss_depth_scale = 0.01;

	/* SS Downsampler */

	struct SSEffectsDownsamplePushConstant {
		float pixel_size[2];
		float z_far;
		float z_near;
		uint32_t orthogonal;
		float radius_sq;
		uint32_t pad[2];
	};

	enum SSEffectsMode {
		SS_EFFECTS_DOWNSAMPLE,
		SS_EFFECTS_DOWNSAMPLE_HALF_RES,
		SS_EFFECTS_DOWNSAMPLE_MIPMAP,
		SS_EFFECTS_DOWNSAMPLE_MIPMAP_HALF_RES,
		SS_EFFECTS_DOWNSAMPLE_HALF,
		SS_EFFECTS_DOWNSAMPLE_HALF_RES_HALF,
		SS_EFFECTS_DOWNSAMPLE_FULL_MIPS,
		SS_EFFECTS_MAX
	};

	struct SSEffectsGatherConstants {
		float rotation_matrices[80]; //5 vec4s * 4
	};

	struct SSEffectsShader {
		SSEffectsDownsamplePushConstant downsample_push_constant;
		SsEffectsDownsampleShaderRD downsample_shader;
		RID downsample_shader_version;
		bool used_half_size_last_frame = false;
		bool used_mips_last_frame = false;
		bool used_full_mips_last_frame = false;

		RID gather_constants_buffer;

		RID mirror_sampler;

		PipelineDeferredRD pipelines[SS_EFFECTS_MAX];
	} ss_effects;

	/* SSIL */

	enum SSILMode {
		SSIL_GATHER,
		SSIL_GATHER_BASE,
		SSIL_GATHER_ADAPTIVE,
		SSIL_GENERATE_IMPORTANCE_MAP,
		SSIL_PROCESS_IMPORTANCE_MAPA,
		SSIL_PROCESS_IMPORTANCE_MAPB,
		SSIL_BLUR_PASS,
		SSIL_BLUR_PASS_SMART,
		SSIL_BLUR_PASS_WIDE,
		SSIL_INTERLEAVE,
		SSIL_INTERLEAVE_SMART,
		SSIL_INTERLEAVE_HALF,
		SSIL_GATHER_VALIDATE,
		SSIL_GATHER_BASE_VALIDATE,
		SSIL_GATHER_ADAPTIVE_VALIDATE,
		SSIL_MAX
	};

	static constexpr int SSIL_VALIDATE_VARIANT = 3;

	struct SSILGatherPushConstant {
		int32_t screen_size[2];
		int pass;
		int quality;

		float half_screen_pixel_size[2];
		float half_screen_pixel_size_x025[2];

		float NDC_to_view_mul[2];
		float NDC_to_view_add[2];

		float depth_ndc[2];
		float z_near;
		float z_far;

		float radius;
		float intensity;
		int size_multiplier;
		float exposure;

		float fade_out_mul;
		float fade_out_add;
		float normal_rejection_amount;
		float inv_radius_near_limit;

		uint32_t is_orthogonal;
		float neg_inv_radius;
		float load_counter_avg_div;
		float adaptive_sample_limit;

		int32_t pass_coord_offset[2];
		float pass_uv_offset[2];
	};

	struct SSILImportanceMapPushConstant {
		float half_screen_pixel_size[2];
		float intensity;
		float pad;
	};

	struct SSILBlurPushConstant {
		float edge_sharpness;
		float pad;
		float half_screen_pixel_size[2];
	};

	struct SSILInterleavePushConstant {
		float inv_sharpness;
		uint32_t size_modifier;
		float pixel_size[2];
	};

	struct SSILProjectionUniforms {
		float inv_last_frame_projection_matrix[16];
	};

	struct SSIL {
		SSILGatherPushConstant gather_push_constant;
		SsilShaderRD gather_shader;
		RID gather_shader_version;
		RID projection_uniform_buffer;

		SSILImportanceMapPushConstant importance_map_push_constant;
		SsilImportanceMapShaderRD importance_map_shader;
		RID importance_map_shader_version;
		RID importance_map_load_counter;
		RID counter_uniform_set;

		SSILBlurPushConstant blur_push_constant;
		SsilBlurShaderRD blur_shader;
		RID blur_shader_version;

		SSILInterleavePushConstant interleave_push_constant;
		SsilInterleaveShaderRD interleave_shader;
		RID interleave_shader_version;

		PipelineDeferredRD pipelines[SSIL_MAX];
	} ssil;

	void gather_ssil(RD::ComputeListID p_compute_list, const RID *p_ssil_slices, const RID *p_edges_slices, const SSILSettings &p_settings, bool p_adaptive_base_pass, RID p_gather_uniform_set, RID p_importance_map_uniform_set, RID p_projection_uniform_set);

	/* SSAO */

	enum SSAOMode {
		SSAO_GATHER,
		SSAO_GATHER_BASE,
		SSAO_GATHER_ADAPTIVE,
		SSAO_GENERATE_IMPORTANCE_MAP,
		SSAO_PROCESS_IMPORTANCE_MAPA,
		SSAO_PROCESS_IMPORTANCE_MAPB,
		SSAO_BLUR_PASS,
		SSAO_BLUR_PASS_SMART,
		SSAO_BLUR_PASS_WIDE,
		SSAO_INTERLEAVE,
		SSAO_INTERLEAVE_SMART,
		SSAO_INTERLEAVE_HALF,
		SSAO_MAX
	};

	struct SSAOGatherPushConstant {
		int32_t screen_size[2];
		int pass;
		int quality;

		float half_screen_pixel_size[2];
		int size_multiplier;
		float detail_intensity;

		float NDC_to_view_mul[2];
		float NDC_to_view_add[2];

		float pad[2];
		float half_screen_pixel_size_x025[2];

		float radius;
		float intensity;
		float shadow_power;
		float shadow_clamp;

		float fade_out_mul;
		float fade_out_add;
		float horizon_angle_threshold;
		float inv_radius_near_limit;

		uint32_t is_orthogonal;
		float neg_inv_radius;
		float load_counter_avg_div;
		float adaptive_sample_limit;

		int32_t pass_coord_offset[2];
		float pass_uv_offset[2];
	};

	struct SSAOImportanceMapPushConstant {
		float half_screen_pixel_size[2];
		float intensity;
		float power;
	};

	struct SSAOBlurPushConstant {
		float edge_sharpness;
		float pad;
		float half_screen_pixel_size[2];
	};

	struct SSAOInterleavePushConstant {
		float inv_sharpness;
		uint32_t size_modifier;
		float pixel_size[2];
	};

	struct SSAO {
		SSAOGatherPushConstant gather_push_constant;
		SsaoShaderRD gather_shader;
		RID gather_shader_version;

		SSAOImportanceMapPushConstant importance_map_push_constant;
		SsaoImportanceMapShaderRD importance_map_shader;
		RID importance_map_shader_version;
		RID importance_map_load_counter;
		RID counter_uniform_set;

		SSAOBlurPushConstant blur_push_constant;
		SsaoBlurShaderRD blur_shader;
		RID blur_shader_version;

		SSAOInterleavePushConstant interleave_push_constant;
		SsaoInterleaveShaderRD interleave_shader;
		RID interleave_shader_version;

		PipelineDeferredRD pipelines[SSAO_MAX];
	} ssao;

	void gather_ssao(RD::ComputeListID p_compute_list, const RID *p_ao_slices, const SSAOSettings &p_settings, bool p_adaptive_base_pass, RID p_gather_uniform_set, RID p_importance_map_uniform_set);

	enum GTAOMode {
		GTAO_PREFILTER,
		GTAO_PREFILTER_HALF,
		GTAO_MAIN,
		GTAO_MAIN_BENT,
		GTAO_DENOISE,
		GTAO_DENOISE_BENT,
		GTAO_DENOISE_FINAL,
		GTAO_RESOLVE_HALF,
		GTAO_DENOISE_FINAL_BENT,
		GTAO_RESOLVE_HALF_BENT,
		GTAO_PREFILTER_DEPTH_NORMALS,
		GTAO_PREFILTER_HALF_DEPTH_NORMALS,
		GTAO_MAIN_DEPTH_NORMALS,
		GTAO_RESOLVE_HALF_DEPTH_NORMALS,
		GTAO_MAX
	};

	struct GTAOPushConstant {
		int32_t viewport_size[2];
		float viewport_pixel_size[2];

		float depth_unpack_consts[2];
		float camera_tan_half_fov[2];

		float ndc_to_view_mul[2];
		float ndc_to_view_add[2];

		float ndc_to_view_mul_x_pixel_size[2];
		float effect_radius;
		float effect_falloff_range;

		float radius_multiplier;
		float thin_surface_relief;
		float final_value_power;
		float denoise_blur_beta;

		float sample_distribution_power;
		float thin_occluder_compensation;
		float depth_mip_sampling_offset;
		int32_t noise_index;

		float slice_count;
		float steps_per_slice;
		int32_t full_size[2];

		float full_pixel_size[2];
		uint32_t final_apply;
		uint32_t pad1;
	};

	struct GTAO {
		GtaoShaderRD shader;
		RID shader_version;
		PipelineDeferredRD pipelines[GTAO_MAX];
		RID point_sampler;
	} gtao;

	enum CORTAOMainMode {
		CORTAO_MAIN_8_SAMPLES,
		CORTAO_MAIN_12_SAMPLES,
		CORTAO_MAIN_16_SAMPLES,
		CORTAO_MAIN_24_SAMPLES,
		CORTAO_MAIN_MAX
	};

	enum CORTAOFilterMode {
		CORTAO_FILTER_SMALL,
		CORTAO_FILTER_SMALL_SYMMETRY,
		CORTAO_FILTER_LARGE,
		CORTAO_FILTER_LARGE_SYMMETRY,
		CORTAO_FILTER_MAX
	};

	struct CORTAOPrepassPushConstant {
		uint32_t packed_resolution;
		float depth_scale;
		float depth_offset;
		uint32_t random_seed;

		uint32_t mip_count;
		uint32_t pad[3];
	};

	struct CORTAOMainPushConstant {
		uint32_t packed_resolution;
		uint32_t random_seed;
		float normal_bias;
		float radius;

		float unproject_params[4];
		float projection_params[4];

		float max_apparent_circle_radius_coefficient;
		float mip_bias;
		float inverse_max_slope_compensation;
		float backface_threshold;

		float backface_boost;
		uint32_t pad0[3];

		float final_power;
		uint32_t apply_power;
		uint32_t pad1[2];
	};

	struct CORTAOFilterPushConstant {
		uint32_t packed_resolution;
		float depth_sensitivity;
		float normal_sensitivity;
		uint32_t pad0;

		float final_power;
		uint32_t pad1[3];
	};

	struct CORTAO {
		CortaoPrepassShaderRD prepass_shader;
		RID prepass_shader_version;
		PipelineDeferredRD prepass_pipeline;
		CortaoMainShaderRD main_shader;
		RID main_shader_version;
		PipelineDeferredRD main_pipelines[CORTAO_MAIN_MAX];
		CortaoFilterShaderRD filter_shader;
		RID filter_shader_version;
		PipelineDeferredRD filter_pipelines[CORTAO_FILTER_MAX];
		RID border_uint_sampler;
		RID occluder_table;
	} cortao;

	/* Screen Space Reflection */

	enum ScreenSpaceReflectionDownsampleMode {
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_DEFAULT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_HEIGHT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_ODD_WIDTH_AND_HEIGHT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_NORMAL_ONLY_DEFAULT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_NORMAL_ONLY_ODD_WIDTH,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_NORMAL_ONLY_ODD_HEIGHT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_NORMAL_ONLY_ODD_WIDTH_AND_HEIGHT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MINMAX_DEFAULT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MINMAX_ODD_WIDTH,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MINMAX_ODD_HEIGHT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MINMAX_ODD_WIDTH_AND_HEIGHT,
		SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MAX
	};

	struct ScreenSpaceReflectionDownsamplePushConstant {
		int32_t screen_size[2];
		int32_t pad[2];
	};

	enum ScreenSpaceReflectionHizMode {
		SCREEN_SPACE_REFLECTION_HIZ_DEFAULT,
		SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH,
		SCREEN_SPACE_REFLECTION_HIZ_ODD_HEIGHT,
		SCREEN_SPACE_REFLECTION_HIZ_ODD_WIDTH_AND_HEIGHT,
		SCREEN_SPACE_REFLECTION_HIZ_DUAL,
		SCREEN_SPACE_REFLECTION_HIZ_MINMAX_COPY,
		SCREEN_SPACE_REFLECTION_HIZ_MINMAX_DEFAULT,
		SCREEN_SPACE_REFLECTION_HIZ_MINMAX_ODD_WIDTH,
		SCREEN_SPACE_REFLECTION_HIZ_MINMAX_ODD_HEIGHT,
		SCREEN_SPACE_REFLECTION_HIZ_MINMAX_ODD_WIDTH_AND_HEIGHT,
		SCREEN_SPACE_REFLECTION_HIZ_MINMAX_DUAL,
		SCREEN_SPACE_REFLECTION_HIZ_MINMAX_TAIL,
		SCREEN_SPACE_REFLECTION_HIZ_MINMAX_TILES,
		SCREEN_SPACE_REFLECTION_HIZ_FROM_DEPTH_DEFAULT,
		SCREEN_SPACE_REFLECTION_HIZ_FROM_DEPTH_ODD_WIDTH,
		SCREEN_SPACE_REFLECTION_HIZ_FROM_DEPTH_ODD_HEIGHT,
		SCREEN_SPACE_REFLECTION_HIZ_FROM_DEPTH_ODD_WIDTH_AND_HEIGHT,
		SCREEN_SPACE_REFLECTION_HIZ_FROM_DEPTH_DUAL,
		SCREEN_SPACE_REFLECTION_HIZ_MAX
	};

	struct ScreenSpaceReflectionHizPushConstant {
		int32_t screen_size[2];
		int32_t pad[2];
	};

	struct ScreenSpaceReflectionSceneData {
		float projection[2][16];
		float inv_projection[2][16];
		float reprojection[2][16];
		float eye_offset[2][4];
		float prev_inv_projection[2][16];
		float cur_to_prev[16];
	};

	struct ScreenSpaceReflectionPushConstant {
		int32_t screen_size[2];
		int32_t mipmaps;
		int32_t num_steps;
		float distance_fade;
		float curve_fade_in;
		float depth_tolerance;
		int32_t orthogonal;
		uint32_t view_index;
		float exposure;
		int32_t pad[2];
	};

	struct ScreenSpaceReflectionTracePushConstant {
		int32_t screen_size[2];
		int32_t mipmaps;
		int32_t num_steps;
		float distance_fade;
		float curve_fade_in;
		float depth_tolerance;
		int32_t orthogonal;
		uint32_t view_index;
		uint32_t frame;
		int32_t rays;
		float roughness_cutoff;
		uint32_t validate_source;
		float source_mip;
		int32_t pad[2];
	};

	struct ScreenSpaceReflectionResolvePushConstantStochastic {
		int32_t screen_size[2];
		int32_t trace_size[2];
		int32_t rays;
		uint32_t frame;
		float roughness_cutoff;
		uint32_t temporal;
		uint32_t history_valid;
		uint32_t orthogonal;
		uint32_t view_index;
		float exposure;
	};

	enum ScreenSpaceReflectionStochasticMode {
		SCREEN_SPACE_REFLECTION_STOCHASTIC_TRACE,
		SCREEN_SPACE_REFLECTION_STOCHASTIC_RESOLVE,
		SCREEN_SPACE_REFLECTION_STOCHASTIC_RESOLVE_HIT_DISTANCE,
		SCREEN_SPACE_REFLECTION_STOCHASTIC_TEMPORAL,
		SCREEN_SPACE_REFLECTION_STOCHASTIC_MAX
	};

	struct ScreenSpaceReflectionFilterPushConstant {
		int32_t screen_size[2];
		uint32_t mip_level;
		int32_t pad;
	};

	struct ScreenSpaceReflectionResolvePushConstant {
		int32_t screen_size[2];
		float exposure;
		int32_t pad;
	};

	struct ScreenSpaceReflection {
		ScreenSpaceReflectionDownsampleShaderRD downsample_shader;
		RID downsample_shader_version;
		PipelineDeferredRD downsample_pipelines[SCREEN_SPACE_REFLECTION_DOWNSAMPLE_MAX];

		ScreenSpaceReflectionHizShaderRD hiz_shader;
		RID hiz_shader_version;
		PipelineDeferredRD hiz_pipelines[SCREEN_SPACE_REFLECTION_HIZ_MAX];

		ScreenSpaceReflectionShaderRD ssr_shader;
		RID ssr_shader_version;
		PipelineDeferredRD ssr_pipeline;
		PipelineDeferredRD ssr_validate_pipeline;
		RID ubo;

		ScreenSpaceReflectionFilterShaderRD filter_shader;
		RID filter_shader_version;
		PipelineDeferredRD filter_pipeline;

		ScreenSpaceReflectionResolveShaderRD resolve_shader;
		RID resolve_shader_version;
		PipelineDeferredRD resolve_pipeline;

		ScreenSpaceReflectionStochasticShaderRD stochastic_shader;
		RID stochastic_shader_version;
		PipelineDeferredRD stochastic_pipelines[SCREEN_SPACE_REFLECTION_STOCHASTIC_MAX];
	} ssr;

	SSRFill *ssr_fill = nullptr;

	void screen_space_reflection_stochastic(Ref<RenderSceneBuffersRD> p_render_buffers, SSRRenderBuffers &p_ssr_buffers, const RID *p_normal_roughness_slices, int p_max_steps, float p_fade_in, float p_fade_out, float p_tolerance, const Projection *p_projections, float p_exposure, RID p_exposure_texture, const SSRTemporalData &p_temporal);

	static uint32_t _depth_pyramid_mipmaps(const Size2i &p_size);
	static uint32_t _unified_hiz_mipmaps(const Size2i &p_size);
	static void _register_hiz_callback(bool p_register);
	bool _dispatch_hiz_mip_chain(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_context, const Size2i &p_size, uint32_t p_mipmaps, bool p_half_size, bool p_minmax, RID p_nearest_sampler, bool p_from_depth = false);
	void _ensure_unified_half_normal_roughness(Ref<RenderSceneBuffersRD> p_render_buffers, const Size2i &p_size, const RID *p_normal_roughness_slices, RID p_nearest_sampler, bool p_write_depth, const char *p_label);
	void _build_legacy_depth_pyramid_mip0(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_context, const Size2i &p_size, bool p_half_size, const RID *p_normal_roughness_slices, RendererRD::CopyEffects &p_copy_effects, RID p_nearest_sampler, const char *p_label);
	DepthPyramidBinding _build_depth_pyramid(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_context, const Size2i &p_size, uint32_t p_mipmaps, bool p_half_size, const RID *p_normal_roughness_slices, RendererRD::CopyEffects &p_copy_effects, const char *p_label);
	void _update_scene_data_ubo(RID &r_ubo, uint32_t p_view_count, const Projection *p_projections, const Projection *p_reprojections, const Vector3 *p_eye_offsets, const Projection *p_prev_projections, const Transform3D &p_cur_to_prev);

	struct ScreenSpaceGITracePushConstant {
		int32_t screen_size[2];
		int32_t mipmaps;
		int32_t num_steps;
		float max_distance;
		float thickness;
		uint32_t orthogonal;
		uint32_t view_index;
		uint32_t frame;
		int32_t rays;
		uint32_t validate_source;
		float source_mip;
		float view_to_world[12];
	};

	struct ScreenSpaceGIResolvePushConstant {
		int32_t screen_size[2];
		int32_t trace_size[2];
		int32_t rays;
		uint32_t frame;
		uint32_t temporal;
		uint32_t history_valid;
		uint32_t orthogonal;
		uint32_t view_index;
		float exposure;
		float firefly_luminance;
		int32_t history_frames;
		uint32_t debug_mode;
		float intensity;
		int32_t pad;
	};

	enum ScreenSpaceGIMode {
		SCREEN_SPACE_GI_TRACE,
		SCREEN_SPACE_GI_RESOLVE,
		SCREEN_SPACE_GI_TEMPORAL,
		SCREEN_SPACE_GI_FAST,
		SCREEN_SPACE_GI_TRACE_DDGI,
		SCREEN_SPACE_GI_MAX
	};

	struct ScreenSpaceGI {
		ScreenSpaceGiShaderRD shader;
		RID shader_version;
		PipelineDeferredRD pipelines[SCREEN_SPACE_GI_MAX];
		RID ubo;
	} ssgi;

	/* Screen Space Shadows */

	enum ScreenSpaceContactShadowsMode {
		SCREEN_SPACE_CONTACT_SHADOWS_LOW_QUALITY,
		SCREEN_SPACE_CONTACT_SHADOWS_MEDIUM_QUALITY,
		SCREEN_SPACE_CONTACT_SHADOWS_HIGH_QUALITY,
		SCREEN_SPACE_CONTACT_SHADOWS_MAX
	};

	struct ScreenSpaceContactShadows {
		ScreenSpaceContactShadowsShaderRD sscs_shader;
		RID sscs_shader_version;
		PipelineDeferredRD sscs_pipelines[SCREEN_SPACE_CONTACT_SHADOWS_MAX];
		RID border_sampler;

		ScreenSpaceContactShadowsCombineShaderRD combine_shader;
		RID combine_shader_version;
		PipelineDeferredRD combine_pipeline;
		PipelineDeferredRD upsample_pipeline;
	} sscs;

	struct ScreenSpaceContactShadowsPushConstant {
		int32_t screen_size[2];
		int32_t light_offset[2];
		float light_coordinates[4];
		float surface_thickness;
		float blur;
		float taa_frame_count;
		uint32_t ray_confidence;
		uint32_t plane_rejection;
		uint32_t pad[3];
	};

	struct ScreenSpaceContactShadowsCombinePushConstant {
		int32_t screen_size[2];
		uint32_t layer_count;
		uint32_t layer_stride;
	};

	/* Subsurface scattering */

	enum SSSMode {
		SUBSURFACE_SCATTERING_MODE_LOW_QUALITY,
		SUBSURFACE_SCATTERING_MODE_MEDIUM_QUALITY,
		SUBSURFACE_SCATTERING_MODE_HIGH_QUALITY,
		SUBSURFACE_SCATTERING_MODE_MAX
	};

	struct SubSurfaceScatteringPushConstant {
		int32_t screen_size[2];
		float camera_z_far;
		float camera_z_near;

		uint32_t vertical;
		uint32_t orthogonal;
		float unit_size;
		float scale;

		float depth_scale;
		float unit_uv_x;
		float unit_uv_y;
		uint32_t frame;
		uint32_t add_specular;
		uint32_t pad[3];
	};

	struct SubSurfaceScatteringTilesPushConstant {
		int32_t screen_size[2];
		uint32_t row_groups;
		uint32_t pad;
	};

	static constexpr uint32_t SSS_TILE_ROW_GROUPS = 32768;

	struct SubSurfaceScattering {
		SubSurfaceScatteringPushConstant push_constant;
		SubsurfaceScatteringShaderRD shader;
		RID shader_version;
		PipelineDeferredRD pipelines[SUBSURFACE_SCATTERING_MODE_MAX * 2];

		SubsurfaceScatteringTilesShaderRD tiles_shader;
		RID tiles_shader_version;
		PipelineDeferredRD tiles_pipelines[2];
		RID tiles_buffer;
		RID tiles_groups_buffer;
		uint32_t tiles_buffer_tiles = 0;
		bool tiles_ready = false;
	} sss;

	void _sss_create_tile_pipelines();
	void _sss_reset_tiles(const Size2i &p_tiles);
};

} // namespace RendererRD
