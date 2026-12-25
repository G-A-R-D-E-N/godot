/**************************************************************************/
/*  render_forward_clustered.cpp                                          */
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

#include "render_forward_clustered.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/io/file_access.h"
#include "servers/rendering/renderer_rd/environment/fog.h"
#ifdef MODULE_GARDENCORE_ENABLED
#include "GardenCore/rendering/gi_stack/ray_scene.h"
#include "GardenCore/rendering/gi_stack/rtgi.h"
#endif
#include "GardenCore/rendering/gi_stack/positional_shadow_static_cache.h"
#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/particles_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_seen_depth.h"
#include "servers/rendering/renderer_rd/vgeo/visbuf_shadow_view.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_default.h"
#include "servers/rendering/storage/ltc_lut.gen.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_TEXTURE_STREAMING_ENABLED
#include "modules/texture_streaming/texture_streaming.h"
#endif

using namespace RendererSceneRenderImplementation;

#define PRELOAD_PIPELINES_ON_SURFACE_CACHE_CONSTRUCTION 1

#define FADE_ALPHA_PASS_THRESHOLD 0.999

void RenderForwardClustered::RenderBufferDataForwardClustered::ensure_specular() {
	ERR_FAIL_NULL(render_buffers);

	if (!render_buffers->has_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SPECULAR)) {
		bool msaa = render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;
		render_buffers->create_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SPECULAR, get_specular_format(), get_specular_usage_bits(msaa, false, render_buffers->get_can_be_storage()));
		if (msaa) {
			render_buffers->create_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SPECULAR_MSAA, get_specular_format(), get_specular_usage_bits(false, msaa, render_buffers->get_can_be_storage()), render_buffers->get_texture_samples());
		}
	}
}

void RenderForwardClustered::RenderBufferDataForwardClustered::ensure_sss_radius() {
	ERR_FAIL_NULL(render_buffers);

	if (!render_buffers->has_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SSS_RADIUS)) {
		bool msaa = render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;
		render_buffers->create_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SSS_RADIUS, get_specular_format(), get_specular_usage_bits(msaa, false, render_buffers->get_can_be_storage()));
		if (msaa) {
			render_buffers->create_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_SSS_RADIUS_MSAA, get_specular_format(), get_specular_usage_bits(false, msaa, render_buffers->get_can_be_storage()), render_buffers->get_texture_samples());
		}
	}
}

void RenderForwardClustered::RenderBufferDataForwardClustered::ensure_normal_roughness_texture() {
	ERR_FAIL_NULL(render_buffers);

	if (!render_buffers->has_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_NORMAL_ROUGHNESS)) {
		bool msaa = render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;
		render_buffers->create_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_NORMAL_ROUGHNESS, get_normal_roughness_format(), get_normal_roughness_usage_bits(msaa, false, render_buffers->get_can_be_storage()));
		if (msaa) {
			render_buffers->create_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_NORMAL_ROUGHNESS_MSAA, get_normal_roughness_format(), get_normal_roughness_usage_bits(false, msaa, render_buffers->get_can_be_storage()), render_buffers->get_texture_samples());
		}
	}
}

void RenderForwardClustered::RenderBufferDataForwardClustered::ensure_voxelgi() {
	ERR_FAIL_NULL(render_buffers);

	if (!render_buffers->has_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_VOXEL_GI)) {
		bool msaa = render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;
		render_buffers->create_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_VOXEL_GI, get_voxelgi_format(), get_voxelgi_usage_bits(msaa, false, render_buffers->get_can_be_storage()));
		if (msaa) {
			render_buffers->create_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_VOXEL_GI_MSAA, get_voxelgi_format(), get_voxelgi_usage_bits(false, msaa, render_buffers->get_can_be_storage()), render_buffers->get_texture_samples());
		}
	}
}

void RenderForwardClustered::RenderBufferDataForwardClustered::ensure_fsr2(RendererRD::FSR2Effect *p_effect) {
	if (fsr2_context == nullptr) {
		fsr2_context = p_effect->create_context(render_buffers->get_internal_size(), render_buffers->get_target_size());
	}
}

#ifdef METAL_MFXTEMPORAL_ENABLED
bool RenderForwardClustered::RenderBufferDataForwardClustered::ensure_mfx_temporal(RendererRD::MFXTemporalEffect *p_effect) {
	if (mfx_temporal_context == nullptr) {
		RendererRD::MFXTemporalEffect::CreateParams params;
		params.input_size = render_buffers->get_internal_size();
		params.output_size = render_buffers->get_target_size();
		params.input_format = render_buffers->get_base_data_format();
		params.depth_format = render_buffers->get_depth_format(false, false, render_buffers->get_can_be_storage());
		params.motion_format = render_buffers->get_velocity_format();
		params.reactive_format = render_buffers->get_base_data_format(); // Reactive is derived from input.
		params.output_format = render_buffers->get_base_data_format();
		params.motion_vector_scale = render_buffers->get_internal_size();
		mfx_temporal_context = p_effect->create_context(params);
		return true;
	}
	return false;
}
#endif

void RenderForwardClustered::RenderBufferDataForwardClustered::free_data() {
	// JIC, should already have been cleared
	if (render_buffers) {
		render_buffers->clear_context(RB_SCOPE_FORWARD_CLUSTERED);
		render_buffers->clear_context(RB_SCOPE_SSDS);
		render_buffers->clear_context(RB_SCOPE_SSIL);
		render_buffers->clear_context(RB_SCOPE_SSAO);
		render_buffers->clear_context(RB_SCOPE_GTAO);
		render_buffers->clear_context(RB_SCOPE_CORTAO);
		render_buffers->clear_context(RB_SCOPE_SSR);
		render_buffers->clear_context(RB_SCOPE_SSCS);
	}

	if (cluster_builder) {
		if (RenderForwardClustered::get_singleton() && RenderForwardClustered::get_singleton()->current_cluster_builder == cluster_builder) {
			RenderForwardClustered::get_singleton()->current_cluster_builder = nullptr;
		}
		memdelete(cluster_builder);
		cluster_builder = nullptr;
	}

	if (fsr2_context) {
		memdelete(fsr2_context);
		fsr2_context = nullptr;
	}

#ifdef MODULE_GARDENCORE_ENABLED
	pt_signals.release();
	pt_denoiser.release_textures();
#endif

#ifdef METAL_MFXTEMPORAL_ENABLED
	if (mfx_temporal_context) {
		memdelete(mfx_temporal_context);
		mfx_temporal_context = nullptr;
	}
#endif

	if (!render_sdfgi_uniform_set.is_null() && RD::get_singleton()->uniform_set_is_valid(render_sdfgi_uniform_set)) {
		RD::get_singleton()->free_rid(render_sdfgi_uniform_set);
	}
}

void RenderForwardClustered::RenderBufferDataForwardClustered::configure(RenderSceneBuffersRD *p_render_buffers) {
	if (render_buffers) {
		// JIC
		free_data();
	}

	render_buffers = p_render_buffers;
	ERR_FAIL_NULL(render_buffers);

	if (cluster_builder == nullptr) {
		cluster_builder = memnew(ClusterBuilderRD);
	}
	cluster_builder->set_shared(RenderForwardClustered::get_singleton()->get_cluster_builder_shared());

	RID sampler = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	// Note: Color and depth buffer is only used for our debug mode, we don't support stereo rendering for this.
	cluster_builder->setup(p_render_buffers->get_internal_size(), p_render_buffers->get_max_cluster_elements(), p_render_buffers->get_depth_texture(0), sampler, p_render_buffers->get_internal_texture(0));
}

RID RenderForwardClustered::RenderBufferDataForwardClustered::get_color_only_fb() {
	ERR_FAIL_NULL_V(render_buffers, RID());

	bool use_msaa = render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;

	RID color = use_msaa ? render_buffers->get_texture(RB_SCOPE_BUFFERS, RB_TEX_COLOR_MSAA) : render_buffers->get_internal_texture();
	RID depth = use_msaa ? render_buffers->get_texture(RB_SCOPE_BUFFERS, RB_TEX_DEPTH_MSAA) : render_buffers->get_depth_texture();

	if (render_buffers->has_texture(RB_SCOPE_VRS, RB_TEXTURE)) {
		RID vrs_texture = render_buffers->get_texture(RB_SCOPE_VRS, RB_TEXTURE);
		return FramebufferCacheRD::get_singleton()->get_cache_multiview(render_buffers->get_view_count(), color, depth, vrs_texture);
	} else {
		return FramebufferCacheRD::get_singleton()->get_cache_multiview(render_buffers->get_view_count(), color, depth);
	}
}

RID RenderForwardClustered::RenderBufferDataForwardClustered::get_fade_layer_fb() {
	ERR_FAIL_NULL_V(render_buffers, RID());
	if (!render_buffers->has_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_FADE_LAYER)) {
		render_buffers->create_texture_from_format(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_FADE_LAYER, render_buffers->get_texture_format(RB_SCOPE_BUFFERS, RB_TEX_COLOR));
	}
	return FramebufferCacheRD::get_singleton()->get_cache_multiview(1, render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_FADE_LAYER), RID(), RID(), render_buffers->get_depth_texture());
}

RID RenderForwardClustered::RenderBufferDataForwardClustered::get_color_pass_fb(uint32_t p_color_pass_flags, uint32_t *r_color_attachments) {
	ERR_FAIL_NULL_V(render_buffers, RID());
	bool use_msaa = render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;

	int v_count = (p_color_pass_flags & COLOR_PASS_FLAG_MULTIVIEW) ? render_buffers->get_view_count() : 1;
	RID color = use_msaa ? render_buffers->get_texture(RB_SCOPE_BUFFERS, RB_TEX_COLOR_MSAA) : render_buffers->get_internal_texture();

	RID specular;
	RID sss_radius;
	if (p_color_pass_flags & COLOR_PASS_FLAG_SEPARATE_SPECULAR) {
		ensure_specular();
		specular = render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, use_msaa ? RB_TEX_SPECULAR_MSAA : RB_TEX_SPECULAR);
		if (p_color_pass_flags & COLOR_PASS_FLAG_SSS_RADIUS) {
			ensure_sss_radius();
			sss_radius = render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, use_msaa ? RB_TEX_SSS_RADIUS_MSAA : RB_TEX_SSS_RADIUS);
		}
	}

	RID velocity_buffer;
	RID reactive;
	if (p_color_pass_flags & COLOR_PASS_FLAG_MOTION_VECTORS) {
		render_buffers->ensure_velocity();
		velocity_buffer = render_buffers->get_velocity_buffer(use_msaa);
		reactive = render_buffers->get_reactive_buffer(use_msaa, 0, v_count);
	}

	RID depth = use_msaa ? render_buffers->get_texture(RB_SCOPE_BUFFERS, RB_TEX_DEPTH_MSAA) : render_buffers->get_depth_texture();

	const bool sources_or_velocity = p_color_pass_flags & (COLOR_PASS_FLAG_BOUNCE_SOURCE | COLOR_PASS_FLAG_REFLECTION_SOURCE | COLOR_PASS_FLAG_MOTION_VECTORS);
	if (r_color_attachments) {
		*r_color_attachments = sss_radius.is_valid() ? 7 : (sources_or_velocity ? 6 : 3);
	}

	if (sss_radius.is_valid()) {
		RID bounce = (p_color_pass_flags & COLOR_PASS_FLAG_BOUNCE_SOURCE) ? render_buffers->get_texture_slice(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE, 0, 0, v_count) : RID();
		RID reflection = (p_color_pass_flags & COLOR_PASS_FLAG_REFLECTION_SOURCE) ? render_buffers->get_texture_slice(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE, 0, 0, v_count) : RID();
		if (render_buffers->has_texture(RB_SCOPE_VRS, RB_TEXTURE)) {
			return FramebufferCacheRD::get_singleton()->get_cache_multiview(v_count, color, specular, velocity_buffer, bounce, reflection, reactive, sss_radius, depth, render_buffers->get_texture(RB_SCOPE_VRS, RB_TEXTURE));
		}
		return FramebufferCacheRD::get_singleton()->get_cache_multiview(v_count, color, specular, velocity_buffer, bounce, reflection, reactive, sss_radius, depth);
	}

	if (sources_or_velocity) {
		RID bounce = (p_color_pass_flags & COLOR_PASS_FLAG_BOUNCE_SOURCE) ? render_buffers->get_texture_slice(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE, 0, 0, v_count) : RID();
		RID reflection = (p_color_pass_flags & COLOR_PASS_FLAG_REFLECTION_SOURCE) ? render_buffers->get_texture_slice(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE, 0, 0, v_count) : RID();
		if (render_buffers->has_texture(RB_SCOPE_VRS, RB_TEXTURE)) {
			return FramebufferCacheRD::get_singleton()->get_cache_multiview(v_count, color, specular, velocity_buffer, bounce, reflection, reactive, depth, render_buffers->get_texture(RB_SCOPE_VRS, RB_TEXTURE));
		}
		return FramebufferCacheRD::get_singleton()->get_cache_multiview(v_count, color, specular, velocity_buffer, bounce, reflection, reactive, depth);
	}

	if (render_buffers->has_texture(RB_SCOPE_VRS, RB_TEXTURE)) {
		RID vrs_texture = render_buffers->get_texture(RB_SCOPE_VRS, RB_TEXTURE);
		return FramebufferCacheRD::get_singleton()->get_cache_multiview(v_count, color, specular, velocity_buffer, depth, vrs_texture);
	} else {
		return FramebufferCacheRD::get_singleton()->get_cache_multiview(v_count, color, specular, velocity_buffer, depth);
	}
}

RID RenderForwardClustered::RenderBufferDataForwardClustered::get_depth_fb(DepthFrameBufferType p_type) {
	ERR_FAIL_NULL_V(render_buffers, RID());
	bool use_msaa = render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;

	RID depth = use_msaa ? render_buffers->get_texture(RB_SCOPE_BUFFERS, RB_TEX_DEPTH_MSAA) : render_buffers->get_depth_texture();

	switch (p_type) {
		case DEPTH_FB: {
			return FramebufferCacheRD::get_singleton()->get_cache_multiview(render_buffers->get_view_count(), depth);
		} break;
		case DEPTH_FB_ROUGHNESS: {
			ensure_normal_roughness_texture();

			RID normal_roughness_buffer = render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, use_msaa ? RB_TEX_NORMAL_ROUGHNESS_MSAA : RB_TEX_NORMAL_ROUGHNESS);

			return FramebufferCacheRD::get_singleton()->get_cache_multiview(render_buffers->get_view_count(), depth, normal_roughness_buffer);
		} break;
		case DEPTH_FB_ROUGHNESS_VOXELGI: {
			ensure_normal_roughness_texture();
			ensure_voxelgi();

			RID normal_roughness_buffer = render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, use_msaa ? RB_TEX_NORMAL_ROUGHNESS_MSAA : RB_TEX_NORMAL_ROUGHNESS);
			RID voxelgi_buffer = render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, use_msaa ? RB_TEX_VOXEL_GI_MSAA : RB_TEX_VOXEL_GI);

			return FramebufferCacheRD::get_singleton()->get_cache_multiview(render_buffers->get_view_count(), depth, normal_roughness_buffer, voxelgi_buffer);
		} break;
		case DEPTH_FB_ROUGHNESS_PT_SIGNALS: {
			ensure_normal_roughness_texture();
			RID normal_roughness_buffer = render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_NORMAL_ROUGHNESS);
#ifdef MODULE_GARDENCORE_ENABLED
			if (use_msaa || render_buffers->get_view_count() > 1 || !pt_signals.get_gbuf_albedo_metallic().is_valid() || !pt_signals.get_gbuf_specular_f0().is_valid()) {
				return FramebufferCacheRD::get_singleton()->get_cache_multiview(render_buffers->get_view_count(), depth, normal_roughness_buffer);
			}
			return FramebufferCacheRD::get_singleton()->get_cache_multiview(1, depth, normal_roughness_buffer, pt_signals.get_gbuf_albedo_metallic(), pt_signals.get_gbuf_specular_f0());
#else
			return FramebufferCacheRD::get_singleton()->get_cache_multiview(render_buffers->get_view_count(), depth, normal_roughness_buffer);
#endif
		} break;
		default: {
			ERR_FAIL_V(RID());
		} break;
	}
}

RID RenderForwardClustered::RenderBufferDataForwardClustered::get_specular_only_fb() {
	bool use_msaa = render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;

	RID specular = render_buffers->get_texture(RB_SCOPE_FORWARD_CLUSTERED, use_msaa ? RB_TEX_SPECULAR_MSAA : RB_TEX_SPECULAR);

	return FramebufferCacheRD::get_singleton()->get_cache_multiview(render_buffers->get_view_count(), specular);
}

RID RenderForwardClustered::RenderBufferDataForwardClustered::get_velocity_only_fb() {
	bool use_msaa = render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;

	RID velocity = render_buffers->get_texture(RB_SCOPE_BUFFERS, use_msaa ? RB_TEX_VELOCITY_MSAA : RB_TEX_VELOCITY);

	return FramebufferCacheRD::get_singleton()->get_cache_multiview(render_buffers->get_view_count(), velocity);
}

RD::DataFormat RenderForwardClustered::RenderBufferDataForwardClustered::get_specular_format() {
	return RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
}

uint32_t RenderForwardClustered::RenderBufferDataForwardClustered::get_specular_usage_bits(bool p_resolve, bool p_msaa, bool p_storage) {
	return RenderSceneBuffersRD::get_color_usage_bits(p_resolve, p_msaa, p_storage);
}

RD::DataFormat RenderForwardClustered::RenderBufferDataForwardClustered::get_normal_roughness_format() {
	return RD::DATA_FORMAT_R8G8B8A8_UNORM;
}

uint32_t RenderForwardClustered::RenderBufferDataForwardClustered::get_normal_roughness_usage_bits(bool p_resolve, bool p_msaa, bool p_storage) {
	return RenderSceneBuffersRD::get_color_usage_bits(p_resolve, p_msaa, p_storage) | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT; // PtDenoiser copies it into its history guide.
}

RD::DataFormat RenderForwardClustered::RenderBufferDataForwardClustered::get_voxelgi_format() {
	return RD::DATA_FORMAT_R8G8_UINT;
}

uint32_t RenderForwardClustered::RenderBufferDataForwardClustered::get_voxelgi_usage_bits(bool p_resolve, bool p_msaa, bool p_storage) {
	return RenderSceneBuffersRD::get_color_usage_bits(p_resolve, p_msaa, p_storage);
}

void RenderForwardClustered::setup_render_buffer_data(Ref<RenderSceneBuffersRD> p_render_buffers) {
	Ref<RenderBufferDataForwardClustered> data;
	data.instantiate();
	p_render_buffers->set_custom_data(RB_SCOPE_FORWARD_CLUSTERED, data);

	Ref<RendererRD::GI::RenderBuffersGI> rbgi;
	rbgi.instantiate();
	p_render_buffers->set_custom_data(RB_SCOPE_GI, rbgi);
}

bool RenderForwardClustered::free(RID p_rid) {
	if (RendererSceneRenderRD::free(p_rid)) {
		return true;
	}
	return false;
}

void RenderForwardClustered::update() {
	RendererSceneRenderRD::update();
	_update_global_pipeline_data_requirements_from_project();
	_update_global_pipeline_data_requirements_from_light_storage();
	RendererRD::VisbufPass::take_builds_without_live_frame();
}

/// RENDERING ///

template <RenderForwardClustered::PassMode p_pass_mode, uint32_t p_color_pass_flags>
void RenderForwardClustered::_render_list_template(RenderingDevice::DrawListID p_draw_list, RenderingDevice::FramebufferFormatID p_framebuffer_Format, RenderListParameters *p_params, uint32_t p_from_element, uint32_t p_to_element) {
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	RendererRD::ParticlesStorage *particles_storage = RendererRD::ParticlesStorage::get_singleton();
	RD::DrawListID draw_list = p_draw_list;
	RD::FramebufferFormatID framebuffer_format = p_framebuffer_Format;

	//global scope bindings
	RD::get_singleton()->draw_list_bind_uniform_set(draw_list, render_base_uniform_set, SCENE_UNIFORM_SET);
	RD::get_singleton()->draw_list_bind_uniform_set(draw_list, p_params->render_pass_uniform_set, RENDER_PASS_UNIFORM_SET);
	RD::get_singleton()->draw_list_bind_uniform_set(draw_list, scene_shader.default_vec4_xform_uniform_set, TRANSFORMS_UNIFORM_SET);

	RID prev_material_uniform_set;

	RID prev_vertex_array_rd;
	RID prev_index_array_rd;
	RID prev_xforms_uniform_set;

	SceneShaderForwardClustered::ShaderData *shader = nullptr;
	SceneShaderForwardClustered::ShaderData *prev_shader = nullptr;
	SceneShaderForwardClustered::MaterialData *prev_material = nullptr;
	SceneShaderForwardClustered::ShaderData::PipelineKey pipeline_key;
	uint32_t pipeline_hash = 0;
	uint32_t prev_pipeline_hash = 0;

	constexpr bool shadow_pass = (p_pass_mode == PASS_MODE_SHADOW) || (p_pass_mode == PASS_MODE_SHADOW_DP);

	SceneState::PushConstant push_constant;

	if constexpr (p_pass_mode == PASS_MODE_DEPTH_MATERIAL) {
		push_constant.uv_offset = Math::make_half_float(p_params->uv_offset.y) << 16;
		push_constant.uv_offset |= Math::make_half_float(p_params->uv_offset.x);
	} else {
		push_constant.uv_offset = 0;
	}

	bool should_request_redraw = false;
	RD *rd = RD::get_singleton();
	RID prev_pipeline_rd;
	RID active_pipeline_rd;
	constexpr uint32_t FAST_PUSH_SIZE = sizeof(SceneState::PushConstant) - sizeof(SceneState::PushConstantUbershader);
	thread_local RendererForwardClusteredFastPath::FastDrawBatch fast_batch;
	fast_batch.begin<FAST_PUSH_SIZE>(TRANSFORMS_UNIFORM_SET, MATERIAL_UNIFORM_SET, p_to_element - p_from_element);
	const bool any_mm_mv = mesh_storage->has_any_multimesh_motion_vectors();
	const uint32_t indirect_gen = mesh_storage->get_indirect_draw_generation();
#ifdef DEBUG_ENABLED
	const RSE::ViewportDebugDraw debug_draw_mode = get_debug_draw_mode();
#endif
	void *prev_mesh_surface = nullptr;
	uint64_t prev_input_mask = UINT64_MAX;
	RD::VertexFormatID prev_vertex_format = -1;
	RID prev_cached_va_rd;
	bool prev_emulate_point_size = false;
	RendererForwardClusteredFastPath::PipelineLookupCache<SceneShaderForwardClustered::ShaderData, SceneShaderForwardClustered::ShaderSpecialization, RSE::PrimitiveType, RD::PolygonCullMode, RD::VertexFormatID> pipe_cache;
	pipeline_key.framebuffer_format_id = framebuffer_format;
	pipeline_key.wireframe = p_params->force_wireframe;
	const bool read_ahead = GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/read_ahead");
	const bool start_variants_in_background = GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/add_objects_when_pipelines_ready");
	static const bool live_switches = !OS::get_singleton()->get_environment("GARDEN_LIVE_SWITCHES").is_empty();
	const int ubershader_test = unlikely(live_switches) ? int(ProjectSettings::get_singleton()->get_setting("garden_test/draw_with_ubershader", 0)) : 0;
	const bool draw_with_ubershader = ubershader_test == 1 || (ubershader_test == 2 && p_pass_mode == PASS_MODE_COLOR) || (ubershader_test == 3 && p_pass_mode != PASS_MODE_COLOR);

	SceneShaderForwardClustered::ShaderSpecialization base_specialization = p_params->base_specialization;
	if constexpr (p_pass_mode == PASS_MODE_COLOR) {
		base_specialization.use_directional_soft_shadows = p_params->use_directional_soft_shadow;
	}
	uint32_t base_color_pass_flags = 0;
	switch (p_pass_mode) {
		case PASS_MODE_COLOR: {
			if constexpr ((p_color_pass_flags & COLOR_PASS_FLAG_SEPARATE_SPECULAR) != 0) {
				base_color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_SEPARATE_SPECULAR;
			}
			if constexpr ((p_color_pass_flags & COLOR_PASS_FLAG_SSS_RADIUS) != 0) {
				base_color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_SSS_RADIUS;
			}
			if constexpr ((p_color_pass_flags & COLOR_PASS_FLAG_MOTION_VECTORS) != 0) {
				base_color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_MOTION_VECTORS;
			}
			if constexpr ((p_color_pass_flags & COLOR_PASS_FLAG_TRANSPARENT) != 0) {
				base_color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_TRANSPARENT;
			}
			if constexpr ((p_color_pass_flags & COLOR_PASS_FLAG_MULTIVIEW) != 0) {
				base_color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_MULTIVIEW;
			}
			if (p_params->color_pass_flags & COLOR_PASS_FLAG_BOUNCE_SOURCE) {
				base_color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_BOUNCE_SOURCE;
			}
			if (p_params->color_pass_flags & COLOR_PASS_FLAG_REFLECTION_SOURCE) {
				base_color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_REFLECTION_SOURCE;
			}
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_COLOR_PASS;
		} break;
		case PASS_MODE_SHADOW:
		case PASS_MODE_DEPTH: {
			pipeline_key.version = p_params->view_count > 1 ? SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_MULTIVIEW : SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS;
		} break;
		case PASS_MODE_SHADOW_DP: {
			ERR_FAIL_COND_MSG(p_params->view_count > 1, "Multiview not supported for shadow DP pass");
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_DP;
		} break;
		case PASS_MODE_DEPTH_NORMAL_ROUGHNESS: {
			pipeline_key.version = p_params->view_count > 1 ? SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS_MULTIVIEW : SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS;
		} break;
		case PASS_MODE_DEPTH_NORMAL_ROUGHNESS_VOXEL_GI: {
			pipeline_key.version = p_params->view_count > 1 ? SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS_AND_VOXEL_GI_MULTIVIEW : SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS_AND_VOXEL_GI;
		} break;
		case PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS: {
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS_AND_PT_SIGNALS;
		} break;
		case PASS_MODE_BACK_DEPTH: {
			pipeline_key.version = p_params->view_count > 1 ? SceneShaderForwardClustered::PIPELINE_VERSION_BACK_DEPTH_MULTIVIEW : SceneShaderForwardClustered::PIPELINE_VERSION_BACK_DEPTH;
		} break;
		case PASS_MODE_DEPTH_MATERIAL: {
			ERR_FAIL_COND_MSG(p_params->view_count > 1, "Multiview not supported for material pass");
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_MATERIAL;
		} break;
		case PASS_MODE_SDF: {
			ERR_FAIL_COND_MSG(p_params->view_count > 1, "Multiview not supported for SDF pass");
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_SDF;
		} break;
	}
	const bool pipeline_motion_vectors = (base_color_pass_flags & SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_MOTION_VECTORS) != 0;
	const uint64_t frame_number = RSG::rasterizer->get_frame_number();
	const bool skips_left_out = !shadow_pass && p_pass_mode != PASS_MODE_COLOR && p_params->leave_out_unready && _was_left_out(last_color_left_out_frame.get(), frame_number);

	for (uint32_t i = p_from_element; i < p_to_element; i++) {
		if (read_ahead) {
			if (i + 10 < p_to_element) {
				prefetch_read(p_params->elements[i + 10], offsetof(GeometryInstanceSurfaceDataCache, compilation_dirty_element));
			}
			if (i + 5 < p_to_element) {
				const GeometryInstanceSurfaceDataCache *next = p_params->elements[i + 5];
				prefetch_read(&next->owner->base_flags, 24);
				prefetch_read(&next->owner->mirror);
				prefetch_read(&next->owner->transforms_uniform_set, 24);
				if (next->material) {
					prefetch_read(&next->material->material_feedback_rid);
				}
			}
		}
		const GeometryInstanceSurfaceDataCache *surf = p_params->elements[i];
		const RenderElementInfo &element_info = p_params->element_info[i];

		if (p_pass_mode == PASS_MODE_COLOR && surf->color_pass_inclusion_mask && (p_color_pass_flags & surf->color_pass_inclusion_mask) == 0) {
			// Some surfaces can be repeated in multiple render lists. We exclude them from being rendered on the color pass based on the
			// features supported by the pass compared to the exclusion mask.
			continue;
		}

		if (surf->owner->instance_count == 0) {
			continue;
		}

		if (unlikely(skips_left_out && _was_left_out(surf->color_left_out_frame, frame_number))) {
			i += element_info.repeat - 1;
			continue;
		}

		if (p_pass_mode == PASS_MODE_BACK_DEPTH && !(surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_BACK_DEPTH_TEXTURE)) {
			continue;
		}

		push_constant.base_index = i + p_params->element_offset;

		RID material_uniform_set;
		void *mesh_surface;

		if (shadow_pass || p_pass_mode == PASS_MODE_DEPTH) { //regular depth pass can use these too
			material_uniform_set = surf->material_uniform_set_shadow;
			shader = surf->shader_shadow;
			mesh_surface = surf->surface_shadow;

		} else {
#ifdef DEBUG_ENABLED
			if (unlikely(debug_draw_mode == RSE::VIEWPORT_DEBUG_DRAW_LIGHTING)) {
				material_uniform_set = scene_shader.default_material_uniform_set;
				shader = scene_shader.default_material_shader_ptr;
			} else if (unlikely(debug_draw_mode == RSE::VIEWPORT_DEBUG_DRAW_OVERDRAW)) {
				material_uniform_set = scene_shader.overdraw_material_uniform_set;
				shader = scene_shader.overdraw_material_shader_ptr;
			} else if (unlikely(debug_draw_mode == RSE::VIEWPORT_DEBUG_DRAW_PSSM_SPLITS)) {
				material_uniform_set = scene_shader.debug_shadow_splits_material_uniform_set;
				shader = scene_shader.debug_shadow_splits_material_shader_ptr;
			} else {
#endif
				material_uniform_set = surf->material_uniform_set;
				shader = surf->shader;
				if (surf->material != prev_material) { surf->material->set_as_used(); prev_material = surf->material; }
#ifdef DEBUG_ENABLED
			}
#endif
			mesh_surface = surf->surface;
		}

		if (!mesh_surface) {
			continue;
		}
		if (p_params->indirect_pass2_only && (shadow_pass || !mesh_storage->mesh_surface_has_indirect_draw_pass2(mesh_surface))) {
			i += element_info.repeat - 1;
			continue;
		}

		//request a redraw if one of the shaders uses TIME
		if (shader->uses_time) {
			should_request_redraw = true;
		}

		// Determine the cull variant.
		SceneShaderForwardClustered::ShaderData::CullVariant cull_variant = SceneShaderForwardClustered::ShaderData::CULL_VARIANT_MAX;
		if constexpr (p_pass_mode == PASS_MODE_DEPTH_MATERIAL || p_pass_mode == PASS_MODE_SDF) {
			cull_variant = SceneShaderForwardClustered::ShaderData::CULL_VARIANT_DOUBLE_SIDED;
		} else {
			if constexpr (p_pass_mode == PASS_MODE_SHADOW || p_pass_mode == PASS_MODE_SHADOW_DP) {
				if (surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_DOUBLE_SIDED_SHADOWS) {
					cull_variant = SceneShaderForwardClustered::ShaderData::CULL_VARIANT_DOUBLE_SIDED;
				}
			}

			if (cull_variant == SceneShaderForwardClustered::ShaderData::CULL_VARIANT_MAX) {
				bool mirror = surf->owner->mirror;
				if (p_params->reverse_cull) {
					mirror = !mirror;
				}

				cull_variant = mirror ? SceneShaderForwardClustered::ShaderData::CULL_VARIANT_REVERSED : SceneShaderForwardClustered::ShaderData::CULL_VARIANT_NORMAL;
			}
		}

		pipeline_key.primitive_type = surf->primitive;

		RID xforms_uniform_set = surf->owner->transforms_uniform_set;

		SceneShaderForwardClustered::ShaderSpecialization pipeline_specialization = base_specialization;
		pipeline_specialization.multimesh = bool(surf->owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH);
		pipeline_specialization.multimesh_format_2d = bool(surf->owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH_FORMAT_2D);
		pipeline_specialization.multimesh_has_color = bool(surf->owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH_HAS_COLOR);
		pipeline_specialization.multimesh_has_custom_data = bool(surf->owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH_HAS_CUSTOM_DATA);
		pipeline_specialization.material_feedback = p_params->use_material_feedback && surf->material->material_feedback_rid.is_valid();
		pipeline_specialization.dithered_instance_fade = element_info.uses_dithered_fade;

		pipeline_key.color_pass_flags = base_color_pass_flags;
		if constexpr (p_pass_mode == PASS_MODE_COLOR) {
			pipeline_specialization.use_light_soft_shadows = element_info.uses_softshadow;
			pipeline_specialization.use_light_projector = element_info.uses_projector;
			pipeline_specialization.out_of_lamp_reach = element_info.out_of_lamp_reach;
			pipeline_specialization.use_lightmap_specular = element_info.uses_lightmap_specular;
			if (element_info.uses_lightmap) {
				pipeline_key.color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_LIGHTMAP;
			} else {
				pipeline_specialization.use_forward_gi = element_info.uses_forward_gi;
			}
		}

		const bool specialized_variant_missing = start_variants_in_background ? !shader->poll_or_start_variant(pipeline_key.version, pipeline_key.color_pass_flags, false) : shader->is_shader_variant_precompiling(pipeline_key.version, pipeline_key.color_pass_flags, false);
		pipeline_key.ubershader = specialized_variant_missing || draw_with_ubershader ? 1 : 0;

		bool emulate_point_size = shader->uses_point_size && scene_shader.emulate_point_size;

		RD::PolygonCullMode cull_mode = shader->get_cull_mode_from_cull_variant(cull_variant);
		if constexpr (p_pass_mode == PASS_MODE_BACK_DEPTH) {
			cull_mode = cull_variant == SceneShaderForwardClustered::ShaderData::CULL_VARIANT_REVERSED ? RD::POLYGON_CULL_BACK : RD::POLYGON_CULL_FRONT;
		}
		RID vertex_array_rd;
		RID index_array_rd;
		RID pipeline_rd;
		const uint32_t ubershader_iterations = 2;
		bool pipeline_valid = false;
		while (pipeline_key.ubershader < ubershader_iterations) {
			RD::VertexFormatID vertex_format = -1;
			uint64_t input_mask = pipe_cache.get_input_mask(shader, pipeline_key.version, pipeline_key.color_pass_flags, pipeline_key.ubershader);
			if (surf->owner->mesh_instance.is_valid()) {
				mesh_storage->mesh_instance_surface_get_vertex_arrays_and_format(surf->owner->mesh_instance, surf->surface_index, input_mask, pipeline_motion_vectors, emulate_point_size, vertex_array_rd, vertex_format);
				prev_mesh_surface = nullptr;
			} else if (mesh_surface == prev_mesh_surface && input_mask == prev_input_mask && emulate_point_size == prev_emulate_point_size) {
				vertex_array_rd = prev_cached_va_rd;
				vertex_format = prev_vertex_format;
			} else {
				const auto va_res = RendererForwardClusteredFastPath::resolve_cached_va<RD::VertexFormatID>(mesh_storage, surf, { mesh_surface, input_mask, (p_pass_mode == PASS_MODE_COLOR) ? 1u : 0u, pipeline_motion_vectors, emulate_point_size });
				vertex_array_rd = va_res.vertex_array_rd;
				vertex_format = va_res.vertex_format;
				prev_mesh_surface = mesh_surface;
				prev_input_mask = input_mask;
				prev_emulate_point_size = emulate_point_size;
				prev_cached_va_rd = vertex_array_rd;
				prev_vertex_format = vertex_format;
			}

			if (likely(pipe_cache.matches(shader, prev_shader, pipeline_key.ubershader, pipeline_key.primitive_type, cull_mode, vertex_format, pipeline_key.color_pass_flags, pipeline_specialization))) {
				pipeline_valid = true;
				break;
			}

			pipeline_key.vertex_format_id = vertex_format;
			pipeline_key.shader_specialization = pipeline_key.ubershader ? SceneShaderForwardClustered::ShaderSpecialization{} : pipeline_specialization;
			pipeline_key.cull_mode = pipeline_key.ubershader ? RD::POLYGON_CULL_DISABLED : cull_mode;
			pipeline_hash = pipeline_key.hash();

			if (shader != prev_shader || pipeline_hash != prev_pipeline_hash) {
				RSE::PipelineSource pipeline_source = pipeline_key.ubershader ? RSE::PIPELINE_SOURCE_DRAW : RSE::PIPELINE_SOURCE_SPECIALIZATION;
				static const bool log_late = OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0;
				if (unlikely(log_late) && pipeline_key.ubershader && !shader->pipeline_hash_map.was_requested(pipeline_hash)) {
					print_line(vformat("[GARDEN_PIPE_LATE] hash=%d version=%d color_flags=%d fb=%d vf=%d prim=%d global=%d precompiling=%s shader=%s", (int64_t)pipeline_hash, (int)pipeline_key.version, (int64_t)pipeline_key.color_pass_flags, (int64_t)pipeline_key.framebuffer_format_id, (int64_t)pipeline_key.vertex_format_id, (int)pipeline_key.primitive_type, (int64_t)global_pipeline_data_compiled.key, shader->is_shader_variant_precompiling(pipeline_key.version, pipeline_key.color_pass_flags, true), shader->path));
				}
				pipeline_rd = shader->pipeline_hash_map.get_pipeline(pipeline_key, pipeline_hash, pipeline_key.ubershader && !p_params->leave_out_unready, pipeline_source, pipeline_key.ubershader);
				if (!pipeline_rd.is_valid()) {
					if (pipeline_specialization.out_of_lamp_reach && !pipeline_key.ubershader) {
						pipeline_specialization.out_of_lamp_reach = false;
						pipeline_key.shader_specialization = pipeline_specialization;
						if (shader->pipeline_hash_map.was_requested(pipeline_key.hash())) {
							continue;
						}
						pipeline_specialization.out_of_lamp_reach = true;
					}
					if (p_params->leave_out_unready && pipeline_key.ubershader) {
						shader->pipeline_hash_map.move_pipeline_to_front(pipeline_hash);
						should_request_redraw = true;
						if (covered_by_loading_screen) {
							left_out_frame.set(RSG::rasterizer->get_frame_number());
						}
						if constexpr (p_pass_mode == PASS_MODE_COLOR && (p_color_pass_flags & COLOR_PASS_FLAG_TRANSPARENT) == 0) {
							const uint32_t group_end = MIN(i + element_info.repeat, p_to_element);
							for (uint32_t j = i; j < group_end; j++) {
								p_params->elements[j]->color_left_out_frame = frame_number;
							}
							last_color_left_out_frame.set(frame_number);
						}
					}
					pipeline_key.ubershader++;
					continue;
				}
				prev_shader = shader;
				prev_pipeline_hash = pipeline_hash;
				active_pipeline_rd = pipeline_rd;
				if (p_params->prepared && !pipeline_key.ubershader) {
					p_params->prepared->learn(shader->pipeline_generation, pipeline_hash, pipeline_rd);
				}
			}
			pipeline_valid = true;
			pipe_cache.record(pipeline_key.ubershader, pipeline_key.primitive_type, cull_mode, vertex_format, pipeline_key.color_pass_flags, pipeline_specialization);
			break;
		}

		if (pipeline_valid) {
			if (unlikely(vertex_array_rd.is_null()) && surf->owner->mesh_instance.is_null()) {
				i += element_info.repeat - 1;
				continue;
			}
			if (!emulate_point_size) {
				index_array_rd = likely(element_info.lod_index == 0) ? RendererForwardClusteredFastPath::get_lod0_index_array(mesh_storage, surf, shadow_pass || p_pass_mode == PASS_MODE_DEPTH) : mesh_storage->mesh_surface_get_index_array(mesh_surface, element_info.lod_index);
				if (unlikely(index_array_rd.is_null()) && !mesh_storage->mesh_surface_has_buffers(mesh_surface)) {
					i += element_info.repeat - 1;
					continue;
				}
			} else {
				index_array_rd = RID();
			}

			RendererForwardClusteredFastPath::fill_motion_vector_offsets(particles_storage, mesh_storage, surf, any_mm_mv, INSTANCE_DATA_FLAG_PARTICLES, INSTANCE_DATA_FLAG_MULTIMESH, push_constant);

			uint32_t instance_count = surf->owner->instance_count > 1 ? surf->owner->instance_count : element_info.repeat;
			if (unlikely(surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_PARTICLE_TRAILS)) {
				instance_count /= surf->owner->trail_steps;
			}

			bool indirect = bool(surf->owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH_INDIRECT);
			const bool has_mesh_indirect = RendererForwardClusteredFastPath::resolve_surface_indirect(mesh_storage, surf, indirect_gen, shadow_pass, p_params->indirect_pass2_only);

			if (likely(!emulate_point_size && !indirect && !has_mesh_indirect && !pipeline_key.ubershader)) {
				if (unlikely(p_params->prepared && p_params->prepared->comparing)) {
					p_params->prepared->check(i, { vertex_array_rd, index_array_rd, active_pipeline_rd, xforms_uniform_set, material_uniform_set, {}, instance_count, uint8_t(index_array_rd.is_valid() ? 1 : 0) }, &push_constant);
				}
				fast_batch.push({ vertex_array_rd, index_array_rd, active_pipeline_rd, xforms_uniform_set, material_uniform_set, {}, instance_count, uint8_t(index_array_rd.is_valid() ? 1 : 0) }, &push_constant);
			} else {
				if (fast_batch.flush(rd, draw_list)) { prev_vertex_array_rd = prev_index_array_rd = prev_pipeline_rd = prev_xforms_uniform_set = prev_material_uniform_set = RID(); }

				if (prev_vertex_array_rd != vertex_array_rd) {
					rd->draw_list_bind_vertex_array(draw_list, vertex_array_rd);
					prev_vertex_array_rd = vertex_array_rd;
				}
				if (prev_index_array_rd != index_array_rd) {
					if (index_array_rd.is_valid()) {
						rd->draw_list_bind_index_array(draw_list, index_array_rd);
					}
					prev_index_array_rd = index_array_rd;
				}
				if (!active_pipeline_rd.is_null() && active_pipeline_rd != prev_pipeline_rd) {
					rd->draw_list_bind_render_pipeline(draw_list, active_pipeline_rd);
					prev_pipeline_rd = active_pipeline_rd;
				}
				if (xforms_uniform_set.is_valid() && prev_xforms_uniform_set != xforms_uniform_set) {
					rd->draw_list_bind_uniform_set(draw_list, xforms_uniform_set, TRANSFORMS_UNIFORM_SET);
					prev_xforms_uniform_set = xforms_uniform_set;
				}
				if (material_uniform_set != prev_material_uniform_set) {
					if (material_uniform_set.is_valid()) {
						rd->draw_list_try_bind_uniform_set(draw_list, material_uniform_set, MATERIAL_UNIFORM_SET);
					}
					prev_material_uniform_set = material_uniform_set;
				}

				size_t push_constant_size = FAST_PUSH_SIZE;
				if (pipeline_key.ubershader) {
					push_constant_size = sizeof(SceneState::PushConstant);
					push_constant.ubershader.specialization = pipeline_specialization;
					push_constant.ubershader.constants = {};
					push_constant.ubershader.constants.cull_mode = cull_mode;
				}
				rd->draw_list_set_push_constant(draw_list, &push_constant, push_constant_size);

				if (emulate_point_size) {
					if (indirect) {
						WARN_PRINT("Indirect draws are not supported when emulating point size.");
					}
					rd->draw_list_draw(draw_list, false, mesh_storage->mesh_surface_get_vertex_count(mesh_surface), instance_count * 6);
				} else if (indirect) {
					rd->draw_list_draw_indirect(draw_list, index_array_rd.is_valid(), mesh_storage->_multimesh_get_command_buffer_rd_rid(surf->owner->data->base), surf->surface_index * sizeof(uint32_t) * mesh_storage->INDIRECT_MULTIMESH_COMMAND_STRIDE, 1, 0);
				} else if (_try_emit_indirect_draw(draw_list, index_array_rd.is_valid(), mesh_surface, shadow_pass, p_params->indirect_pass2_only, p_pass_mode == PASS_MODE_COLOR)) {
				} else {
					rd->draw_list_draw(draw_list, index_array_rd.is_valid(), instance_count);
				}
			}
		}

		i += element_info.repeat - 1;
	}

	fast_batch.flush(rd, draw_list);

	// Make the actual redraw request
	if (should_request_redraw) {
		RenderingServerDefault::redraw_request();
	}
}

void RenderForwardClustered::_render_list(RenderingDevice::DrawListID p_draw_list, RenderingDevice::FramebufferFormatID p_framebuffer_Format, RenderListParameters *p_params, uint32_t p_from_element, uint32_t p_to_element) {
	//use template for faster performance (pass mode comparisons are inlined)

	switch (p_params->pass_mode) {
#define VALID_FLAG_COMBINATION(f) \
	case f: { \
		_render_list_template<PASS_MODE_COLOR, f>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element); \
	} break;

		case PASS_MODE_COLOR: {
			switch (p_params->color_pass_flags & ~uint32_t(COLOR_PASS_FLAG_BOUNCE_SOURCE | COLOR_PASS_FLAG_REFLECTION_SOURCE)) {
				VALID_FLAG_COMBINATION(0);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_TRANSPARENT);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_TRANSPARENT | COLOR_PASS_FLAG_MULTIVIEW);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_TRANSPARENT | COLOR_PASS_FLAG_MOTION_VECTORS);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_SEPARATE_SPECULAR);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_MULTIVIEW);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_MOTION_VECTORS);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_MULTIVIEW);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_MULTIVIEW | COLOR_PASS_FLAG_MOTION_VECTORS);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_MOTION_VECTORS);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_MULTIVIEW | COLOR_PASS_FLAG_MOTION_VECTORS);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_TRANSPARENT | COLOR_PASS_FLAG_MULTIVIEW | COLOR_PASS_FLAG_MOTION_VECTORS);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_SSS_RADIUS);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_SSS_RADIUS | COLOR_PASS_FLAG_MULTIVIEW);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_SSS_RADIUS | COLOR_PASS_FLAG_MOTION_VECTORS);
				VALID_FLAG_COMBINATION(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_SSS_RADIUS | COLOR_PASS_FLAG_MULTIVIEW | COLOR_PASS_FLAG_MOTION_VECTORS);
				default: {
					ERR_FAIL_MSG("Invalid color pass flag combination " + itos(p_params->color_pass_flags));
				}
			}

		} break;
		case PASS_MODE_SHADOW: {
			_render_list_template<PASS_MODE_SHADOW>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element);
		} break;
		case PASS_MODE_SHADOW_DP: {
			_render_list_template<PASS_MODE_SHADOW_DP>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element);
		} break;
		case PASS_MODE_DEPTH: {
			_render_list_template<PASS_MODE_DEPTH>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element);
		} break;
		case PASS_MODE_DEPTH_NORMAL_ROUGHNESS: {
			_render_list_template<PASS_MODE_DEPTH_NORMAL_ROUGHNESS>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element);
		} break;
		case PASS_MODE_DEPTH_NORMAL_ROUGHNESS_VOXEL_GI: {
			_render_list_template<PASS_MODE_DEPTH_NORMAL_ROUGHNESS_VOXEL_GI>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element);
		} break;
		case PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS: {
			_render_list_template<PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element);
		} break;
		case PASS_MODE_BACK_DEPTH: {
			_render_list_template<PASS_MODE_BACK_DEPTH>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element);
		} break;
		case PASS_MODE_DEPTH_MATERIAL: {
			_render_list_template<PASS_MODE_DEPTH_MATERIAL>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element);
		} break;
		case PASS_MODE_SDF: {
			_render_list_template<PASS_MODE_SDF>(p_draw_list, p_framebuffer_Format, p_params, p_from_element, p_to_element);
		} break;
		default: {
			// Unknown pass mode.
		} break;
	}
}

RD::DrawListID RenderForwardClustered::_begin_render_list(RenderListParameters *p_params, RID p_framebuffer, BitField<RD::DrawFlags> p_draw_flags, const Vector<Color> &p_clear_color_values, float p_clear_depth_value, uint32_t p_clear_stencil_value, const Rect2 &p_region, const Rect2i &p_viewport) {
	RD::FramebufferFormatID fb_format = RD::get_singleton()->framebuffer_get_format(p_framebuffer);
	p_params->framebuffer_format = fb_format;

	RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(p_framebuffer, p_draw_flags, p_clear_color_values, p_clear_depth_value, p_clear_stencil_value, p_region);
	RD::get_singleton()->draw_list_set_viewport(draw_list, p_viewport);
	if (p_params->element_count > 0 && !(p_params->prepared && _render_prepared_list(draw_list, fb_format, p_params))) {
		_render_list(draw_list, fb_format, p_params, 0, p_params->element_count);
	}
	return draw_list;
}

void RenderForwardClustered::_render_list_with_draw_list(RenderListParameters *p_params, RID p_framebuffer, BitField<RD::DrawFlags> p_draw_flags, const Vector<Color> &p_clear_color_values, float p_clear_depth_value, uint32_t p_clear_stencil_value, const Rect2 &p_region, const Rect2i &p_viewport) {
	_begin_render_list(p_params, p_framebuffer, p_draw_flags, p_clear_color_values, p_clear_depth_value, p_clear_stencil_value, p_region, p_viewport);
	RD::get_singleton()->draw_list_end();
}

void RenderForwardClustered::_render_back_depth_pass(const RenderDataRD *p_render_data, bool p_reverse_cull, bool p_is_multiview, RID p_radiance_texture, const RendererRD::MaterialStorage::Samplers &p_samplers, uint32_t p_uniform_buffer_index, const SceneShaderForwardClustered::ShaderSpecialization &p_base_specialization) {
	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	ERR_FAIL_COND(rb.is_null());

	if (!rb->has_depth_texture()) {
		return;
	}

	const bool can_be_storage = _render_buffers_can_be_storage();
	rb->create_texture(RB_SCOPE_BUFFERS, RB_TEX_SURFACE_BACK_DEPTH, RenderSceneBuffersRD::get_depth_format(false, false, can_be_storage), RenderSceneBuffersRD::get_depth_usage_bits(false, false, can_be_storage), RD::TEXTURE_SAMPLES_1);

	RENDER_TIMESTAMP("Render Back Faces Depth");
	RD::get_singleton()->draw_command_begin_label("Render Back Faces Depth");

	RID framebuffer = FramebufferCacheRD::get_singleton()->get_cache_multiview(rb->get_view_count(), rb->get_texture(RB_SCOPE_BUFFERS, RB_TEX_SURFACE_BACK_DEPTH));
	RID rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_ALPHA, p_render_data, p_is_multiview, p_radiance_texture, p_samplers, p_uniform_buffer_index, true, false);

	RenderListParameters render_list_params(render_list[RENDER_LIST_ALPHA].elements.ptr(), render_list[RENDER_LIST_ALPHA].element_info.ptr(), render_list[RENDER_LIST_ALPHA].elements.size(), p_reverse_cull, PASS_MODE_BACK_DEPTH, 0, true, p_render_data->directional_light_soft_shadows, rp_uniform_set, get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_WIREFRAME, Vector2(), p_render_data->scene_data->lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, p_render_data->scene_data->view_count, 0, p_base_specialization, false);
	_render_list_with_draw_list(&render_list_params, framebuffer, RD::DRAW_CLEAR_ALL, Vector<Color>(), 0.0f, 0u, p_render_data->render_region);

	RD::get_singleton()->draw_command_end_label();
}

uint32_t RenderForwardClustered::_setup_environment(const RenderDataRD *p_render_data, bool p_no_fog, const Size2i &p_screen_size, const Size2 &p_viewport_size, const Color &p_default_bg_color, bool p_opaque_render_buffers, bool p_apply_alpha_multiplier, bool p_pancake_shadows) {
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();

	Ref<RenderSceneBuffersRD> rd = p_render_data->render_buffers;
	RID env = is_environment(p_render_data->environment) ? p_render_data->environment : RID();
	RID reflection_probe_instance = p_render_data->reflection_probe.is_valid() ? light_storage->reflection_probe_instance_get_probe(p_render_data->reflection_probe) : RID();

	// May do this earlier in RenderSceneRenderRD::render_scene
	uint32_t uniform_buffer_index = scene_state.used_uniform_buffer_count;
	++scene_state.used_uniform_buffer_count;

	if (uniform_buffer_index >= scene_state.uniform_buffers.size()) {
		uint32_t from = scene_state.uniform_buffers.size();
		scene_state.uniform_buffers.resize(uniform_buffer_index + 1);
		for (uint32_t i = from; i < scene_state.uniform_buffers.size(); i++) {
			scene_state.uniform_buffers[i] = p_render_data->scene_data->create_uniform_buffer();
		}
	}

	float luminance_multiplier = rd.is_valid() ? rd->get_luminance_multiplier() : 1.0;

	p_render_data->scene_data->update_ubo(scene_state.uniform_buffers[uniform_buffer_index], get_debug_draw_mode(), env, reflection_probe_instance, p_render_data->camera_attributes, p_pancake_shadows, p_screen_size, p_viewport_size, p_default_bg_color, luminance_multiplier, p_opaque_render_buffers, p_apply_alpha_multiplier);

	// now do implementation UBO

	scene_state.ubo.cluster_shift = Math::get_shift_from_power_of_2(p_render_data->cluster_size);
	scene_state.ubo.max_cluster_element_count_div_32 = p_render_data->cluster_max_elements / 32;
	{
		uint32_t cluster_screen_width = Math::division_round_up((uint32_t)p_screen_size.width, p_render_data->cluster_size);
		uint32_t cluster_screen_height = Math::division_round_up((uint32_t)p_screen_size.height, p_render_data->cluster_size);
		scene_state.ubo.cluster_type_size = cluster_screen_width * cluster_screen_height * (scene_state.ubo.max_cluster_element_count_div_32 + 32);
		scene_state.ubo.cluster_width = cluster_screen_width;
	}

	scene_state.ubo.gi_upscale_for_msaa = false;
	scene_state.ubo.volumetric_fog_enabled = false;
	scene_state.ubo.aerial_perspective_enabled = env.is_valid() && p_render_data->reflection_probe.is_null() && _get_aerial_perspective_texture(env).is_valid();
	scene_state.ubo.aerial_perspective_inv_distance = scene_state.ubo.aerial_perspective_enabled ? 1.0f / environment_get_aerial_perspective_max_distance(env) : 0.0f;
	scene_state.ubo.aerial_perspective_exposure = is_using_physical_light_units() && p_render_data->camera_attributes.is_valid() ? RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes) : 1.0f;

	scene_state.ubo.shading_flags = 0;
	scene_state.ubo.aerial_perspective_slices = 0.0f;
	if (!p_opaque_render_buffers) {
		scene_state.ubo.shading_flags |= uint32_t(CLAMP(GLOBAL_GET_CACHED(float, "rendering/lights_and_shadows/skip_clear_pixels_below"), 0.0f, 1.0f) * 65535.0f) << SceneState::SHADING_FLAGS_CLEAR_ALPHA_SHIFT;
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/skip_unlit_surfaces")) {
		scene_state.ubo.shading_flags |= SceneState::SHADING_FLAGS_SKIP_UNLIT_SURFACES;
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/blend_only_existing_splits") || GLOBAL_GET_CACHED(float, "rendering/lights_and_shadows/directional_shadow/split_blend_part") > 0.1f) {
		scene_state.ubo.shading_flags |= SceneState::SHADING_FLAGS_BLEND_ONLY_EXISTING_SPLITS;
	}
	if (GLOBAL_GET_CACHED(bool, "rendering/environment/fog/avoid_unneeded_lookups")) {
		if (p_render_data->water_fog_mask.is_null() || !RD::get_singleton()->texture_is_valid(p_render_data->water_fog_mask)) {
			scene_state.ubo.shading_flags |= SceneState::SHADING_FLAGS_NO_WATER_FOG_MASK;
		}
		if (scene_state.ubo.aerial_perspective_enabled) {
			scene_state.ubo.aerial_perspective_slices = RD::get_singleton()->texture_get_format(_get_aerial_perspective_texture(env)).depth;
		}
	}

	if (rd.is_valid()) {
		if (rd->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED) {
			scene_state.ubo.gi_upscale_for_msaa = true;
		}

		if (rd->has_custom_data(RB_SCOPE_FOG) && !get_gi_hold()) {
			Ref<RendererRD::Fog::VolumetricFog> fog = rd->get_custom_data(RB_SCOPE_FOG);

			scene_state.ubo.volumetric_fog_enabled = true;
			float fog_end = fog->length;
			if (fog_end > 0.0) {
				scene_state.ubo.volumetric_fog_inv_length = 1.0 / fog_end;
			} else {
				scene_state.ubo.volumetric_fog_inv_length = 1.0;
			}

			float fog_detail_spread = fog->spread; //reverse lookup
			if (fog_detail_spread > 0.0) {
				scene_state.ubo.volumetric_fog_detail_spread = 1.0 / fog_detail_spread;
			} else {
				scene_state.ubo.volumetric_fog_detail_spread = 1.0;
			}
		}
	}

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_UNSHADED) {
		scene_state.ubo.ss_effects_flags = 0;
	} else if (p_render_data->reflection_probe.is_null() && is_environment(p_render_data->environment)) {
		scene_state.ubo.ssao_ao_affect = environment_get_ssao_ao_channel_affect(p_render_data->environment);
		scene_state.ubo.ssao_light_affect = environment_get_ssao_direct_light_affect(p_render_data->environment);
		uint32_t ss_flags = 0;
		if (p_opaque_render_buffers) {
			ss_flags |= environment_get_ssao_enabled(p_render_data->environment) && (rd.is_null() || rd->has_texture(RB_SCOPE_SSAO, RB_FINAL)) ? SCREEN_SPACE_EFFECTS_FLAGS_USE_SSAO : 0;
			bool last_frame_valid = rd.is_null() || !rd->get_history_cut();
			ss_flags |= environment_get_ssil_enabled(p_render_data->environment) && last_frame_valid ? SCREEN_SPACE_EFFECTS_FLAGS_USE_SSIL : 0;
			ss_flags |= environment_get_ssr_enabled(p_render_data->environment) && last_frame_valid ? SCREEN_SPACE_EFFECTS_FLAGS_USE_SSR : 0;
			ss_flags |= bool(GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/contact_shadow/enabled")) ? SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS : 0;

			if (rd.is_valid()) {
				ss_flags |= (!GLOBAL_GET_CACHED(bool, "rendering/environment/screen_space_lighting/legacy_last_frame_source") && rd->get_msaa_3d() == RSE::VIEWPORT_MSAA_DISABLED) ? SCREEN_SPACE_EFFECTS_FLAGS_LIGHTING_SOURCES : 0;
				Ref<RenderBufferDataForwardClustered> rb_data;
				if (rd->has_custom_data(RB_SCOPE_FORWARD_CLUSTERED)) {
					rb_data = rd->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
					ss_flags |= (rb_data.is_valid() && !rb_data->ss_effects_data.ssr.half_size && !rb_data->ss_effects_data.ssr.stochastic) ? SCREEN_SPACE_EFFECTS_FLAGS_RESOLVE_SSR : 0;
					ss_flags |= (rb_data.is_valid() && rb_data->ss_effects_data.ssr.stochastic) ? SCREEN_SPACE_EFFECTS_FLAGS_STOCHASTIC_SSR : 0;
				}
			}
		}
		scene_state.ubo.ss_effects_flags = ss_flags;
	} else {
		scene_state.ubo.ss_effects_flags = 0;
	}
	const uint32_t reflection_provider_mask = p_render_data->reflection_probe.is_null() ? (uint32_t)CLAMP((int)GLOBAL_GET_CACHED(int, "rendering/reflections/provider_mask"), 0, 31) : 31u;
	scene_state.ubo.ss_effects_flags |= reflection_provider_mask << SCREEN_SPACE_EFFECTS_FLAGS_REFLECT_SHIFT;
	scene_state.ubo.ss_effects_flags |= bool(GLOBAL_GET_CACHED(bool, "rendering/reflections/unified_lookup")) ? SCREEN_SPACE_EFFECTS_FLAGS_UNIFIED_LOOKUP : 0;
	scene_state.ubo.ss_effects_flags |= bool(GLOBAL_GET_CACHED(bool, "rendering/reflections/horizon_geometric")) ? SCREEN_SPACE_EFFECTS_FLAGS_HORIZON_GEOMETRIC : 0;
	scene_state.ubo.ss_effects_flags |= bool(GLOBAL_GET_CACHED(bool, "rendering/reflections/ssr_coat_match")) ? SCREEN_SPACE_EFFECTS_FLAGS_COAT_MATCH : 0;
	scene_state.ubo.ss_effects_flags |= bool(GLOBAL_GET_CACHED(bool, "rendering/reflections/blend_fill_skip")) ? SCREEN_SPACE_EFFECTS_FLAGS_BLEND_FILL_SKIP : 0;
	scene_state.ubo.ss_effects_flags |= !p_opaque_render_buffers ? SCREEN_SPACE_EFFECTS_FLAGS_TRANSPARENT_PASS : 0;
	scene_state.ubo.ss_effects_flags |= (!p_opaque_render_buffers && scene_state.transparent_ssr) ? SCREEN_SPACE_EFFECTS_FLAGS_TRANSPARENT_SSR : 0;
	RID ss_exposure_texture;
	scene_state.ubo.ss_exposure = _get_screen_space_exposure(p_render_data, ss_exposure_texture);
	RID display_luminance_texture;
	scene_state.ubo.display_exposure = _get_display_exposure(p_render_data, display_luminance_texture);

	if ((scene_state.ubo.ss_effects_flags & SCREEN_SPACE_EFFECTS_FLAGS_USE_SSAO) && rd.is_valid() && rd->has_texture(RB_SCOPE_GTAO, RB_GTAO_BENT_NORMAL)) {
		scene_state.ubo.ss_effects_flags |= SCREEN_SPACE_EFFECTS_FLAGS_USE_BENT_NORMALS;
	}
	if (rd.is_valid() && current_cluster_builder != nullptr) {
		scene_state.ubo.ss_effects_flags |= current_cluster_builder->get_cluster_count_by_type(ClusterBuilderRD::ELEMENT_TYPE_OMNI_LIGHT) != 0 ? SCREEN_SPACE_EFFECTS_FLAGS_HAS_OMNI_LIGHTS : 0;
		scene_state.ubo.ss_effects_flags |= current_cluster_builder->get_cluster_count_by_type(ClusterBuilderRD::ELEMENT_TYPE_SPOT_LIGHT) != 0 ? SCREEN_SPACE_EFFECTS_FLAGS_HAS_SPOT_LIGHTS : 0;
		scene_state.ubo.ss_effects_flags |= current_cluster_builder->get_cluster_count_by_type(ClusterBuilderRD::ELEMENT_TYPE_DECAL) != 0 ? SCREEN_SPACE_EFFECTS_FLAGS_HAS_DECALS : 0;
		scene_state.ubo.ss_effects_flags |= current_cluster_builder->get_cluster_count_by_type(ClusterBuilderRD::ELEMENT_TYPE_REFLECTION_PROBE) != 0 ? SCREEN_SPACE_EFFECTS_FLAGS_HAS_REFLECTION_PROBES : 0;
	}

	if (uniform_buffer_index >= scene_state.implementation_uniform_buffers.size()) {
		uint32_t from = scene_state.implementation_uniform_buffers.size();
		scene_state.implementation_uniform_buffers.resize(uniform_buffer_index + 1);
		for (uint32_t i = from; i < scene_state.implementation_uniform_buffers.size(); i++) {
			scene_state.implementation_uniform_buffers[i] = RD::get_singleton()->uniform_buffer_create(sizeof(SceneState::UBO));
		}
	}

	RD::get_singleton()->buffer_update(scene_state.implementation_uniform_buffers[uniform_buffer_index], 0, sizeof(SceneState::UBO), &scene_state.ubo);

	return uniform_buffer_index;
}

_FORCE_INLINE_ static uint32_t _indices_to_primitives(RSE::PrimitiveType p_primitive, uint32_t p_indices) {
	static const uint32_t divisor[RSE::PRIMITIVE_MAX] = { 1, 2, 1, 3, 1 };
	static const uint32_t subtractor[RSE::PRIMITIVE_MAX] = { 0, 0, 1, 0, 2 };
	return (p_indices - subtractor[p_primitive]) / divisor[p_primitive];
}
bool RenderForwardClustered::_is_left_out(const GeometryInstanceSurfaceDataCache *p_surf, const Vector<String> &p_kinds) {
	for (const String &kind : p_kinds) {
		const bool matches = kind == "skinned" ? p_surf->owner->mesh_instance.is_valid()
				: kind == "multimesh"		   ? (p_surf->owner->base_flags & INSTANCE_DATA_FLAG_MULTIMESH) != 0
				: kind == "cutout"			   ? p_surf->shader && (p_surf->shader->uses_alpha_clip || p_surf->shader->uses_discard)
				: kind == "seethrough"		   ? (p_surf->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA) != 0
											   : p_surf->shader && p_surf->shader->path.contains(kind);
		if (matches) {
			return true;
		}
	}
	return false;
}

static uint8_t get_blended_edge_fade(float p_width_px, float p_smallest_px) {
	constexpr float FADE_PART = 0.5f;
	return uint8_t(CLAMP((p_width_px / p_smallest_px - 1.0f) / FADE_PART, 0.0f, 1.0f) * 255.0f);
}

void RenderForwardClustered::_fill_render_list(RenderListType p_render_list, const RenderDataRD *p_render_data, PassMode p_pass_mode, bool p_using_sdfgi, bool p_using_opaque_gi, bool p_using_motion_pass, bool p_append, ShadowFade p_shadow_fade) {
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	uint64_t frame = RSG::rasterizer->get_frame_number();
	RD::get_singleton()->buffer_write_tasks_wait();

	if (p_render_list == RENDER_LIST_OPAQUE) {
		scene_state.used_sss = false;
		scene_state.used_sss_radius = false;
		scene_state.used_screen_texture = false;
		scene_state.used_normal_texture = false;
		scene_state.used_depth_texture = false;
		scene_state.used_back_depth_texture = false;
		scene_state.used_lightmap = false;
		scene_state.used_opaque_stencil = false;
	}
	if (p_render_list == RENDER_LIST_OPAQUE && !p_append) {
		visbuf_submitted_surfaces.clear();
	}
	const bool visbuf_live = (p_render_list == RENDER_LIST_OPAQUE && !p_append && p_pass_mode == PASS_MODE_COLOR && p_render_data->reflection_probe.is_null() && p_render_data->scene_data->view_count == 1 && scene_shader.depth_prepass_enabled && cluster_draw.mode != CLUSTERS_OFF && RendererRD::VisbufPass::can_run_live_frame(p_render_data->render_buffers));
	if (visbuf_live) {
		RendererRD::VisbufPass::begin_live_frame(p_render_data, cluster_list.in_view);
	} else if (p_render_list == RENDER_LIST_OPAQUE && !p_append) {
		RendererRD::VisbufPass::drop_live_submissions();
	}
	uint32_t lightmap_captures_used = 0;

	const RenderSceneDataRD *scene_data = p_render_data->scene_data;
	const bool cam_orthogonal = scene_data->cam_orthogonal;
	const Vector3 cam_origin = scene_data->cam_transform.origin;
	Plane near_plane = Plane(-scene_data->cam_transform.basis.get_column(Vector3::AXIS_Z), cam_origin);
	near_plane.d += scene_data->cam_projection.get_z_near();
	float z_max = scene_data->cam_projection.get_z_far() - scene_data->cam_projection.get_z_near();
	const float inv_z_max_16 = z_max > 0.0f ? (16.0f / z_max) : 0.0f;
	const bool need_lod = scene_data->screen_mesh_lod_threshold > 0.0;
	const bool track_dynamic = p_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS || p_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS_VOXEL_GI || p_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS || p_pass_mode == PASS_MODE_COLOR;
	const bool needs_motion = p_using_motion_pass || (visbuf_live && p_render_data->scene_data->calculate_motion_vectors);
#ifdef DEBUG_ENABLED
	const bool debug_overdraw = unlikely(get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_OVERDRAW);
#else
	const bool debug_overdraw = false;
#endif

	const bool shadow_fill = p_pass_mode == PASS_MODE_SHADOW || p_pass_mode == PASS_MODE_SHADOW_DP;
	const bool dither_fill = dithered_instance_fade && (p_pass_mode == PASS_MODE_COLOR || (shadow_fill && p_shadow_fade != SHADOW_FADE_NONE));
	const bool range_fade = !dither_fill || !shadow_fill || p_shadow_fade == SHADOW_FADE_FULL;
	const bool change_fade = dither_fill && !shadow_fill && !p_render_data->reflection_probe.is_valid();
	const bool dots_move = GLOBAL_GET_CACHED(bool, "rendering/visibility/dithered_fade_without_taa");
	const Vector3 &fade_origin = dither_fill ? scene_data->main_cam_transform.origin : cam_origin;
	const float fade_scale = shadow_fill && !dither_fill ? 1.0f : scene_data->visibility_range_scale;

	RenderList *rl = &render_list[p_render_list];
	_update_dirty_geometry_instances();
	const bool motion_comes_later = _do_motion_pipelines_come_later();
	const bool needs_motion_pipelines = motion_comes_later && p_pass_mode == PASS_MODE_COLOR && !p_using_motion_pass && p_render_data->scene_data->calculate_motion_vectors;
	const uint32_t own_motion_flags = GeometryInstanceSurfaceDataCache::FLAG_USES_MOTION_VECTOR | (scene_state.motion_from_depth ? GeometryInstanceSurfaceDataCache::FLAG_USES_TEMPORAL_REACTIVE : 0);
	const uint64_t visbuf_epoch = visbuf_live ? RendererRD::VisbufPass::get_live_material_epoch() * 2 + (cluster_draw.mode == CLUSTERS_NORMAL_SHADER ? 1 : 0) : 0;
	const uint32_t cluster_features = (p_using_opaque_gi ? uint32_t(INSTANCE_DATA_FLAG_USE_GI_BUFFERS) : 0u) | (p_using_sdfgi ? uint32_t(INSTANCE_DATA_FLAG_USE_SDFGI) : 0u) | (needs_motion ? uint32_t(INSTANCE_DATA_FLAGS_DYNAMIC) : 0u);
	const uint64_t kept_from_usec = unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() : 0;
	const uint32_t kept_before = cluster_list.instances.size();
	const bool keeps_clusters = p_render_list == RENDER_LIST_OPAQUE && !p_append && _use_cluster_list(visbuf_live && !debug_overdraw, cluster_features);
	const uint64_t loop_from_usec = unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() : 0;
	fill_times.left_kept += kept_before - cluster_list.instances.size();
	fill_times.kept_usec += loop_from_usec - kept_from_usec;
	const bool notes_normal_draws = visbuf_live && unlikely(RendererRD::VisbufPass::is_stats_enabled()) && OS::get_singleton()->get_ticks_usec() - normal_draw_notes.printed_usec >= 1000000u;

	if (!p_append) {
		rl->clear();
		if (p_render_list == RENDER_LIST_OPAQUE) {
			// Opaque fills motion and alpha lists.
			render_list[RENDER_LIST_MOTION].clear();
			render_list[RENDER_LIST_FADE].clear();
			render_list[RENDER_LIST_ALPHA].clear();
		}
	}

	static const bool live_switches = !OS::get_singleton()->get_environment("GARDEN_LIVE_SWITCHES").is_empty();
	const Vector<String> left_out = unlikely(live_switches) && p_pass_mode == PASS_MODE_COLOR ? String(ProjectSettings::get_singleton()->get_setting("garden_test/leave_out", "")).split(",", false) : Vector<String>();
	const uint64_t cluster_list_primitives = keeps_clusters ? cluster_list.primitives : 0u;

	const int culled_count = (int)p_render_data->instances->size();
	const int instance_count = culled_count + (p_render_list == RENDER_LIST_OPAQUE && !p_append ? (int)cluster_list.missed_in_cull.size() : 0);
	auto get_instance = [&](int p_index) {
		return likely(p_index < culled_count) ? static_cast<GeometryInstanceForwardClustered *>((*p_render_data->instances)[p_index]) : cluster_list.missed_in_cull[p_index - culled_count];
	};
	const bool read_ahead = GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/read_ahead");
	const auto read_next = [&](int i) {
		if (read_ahead) {
			if (i + 8 < instance_count) {
				const GeometryInstanceForwardClustered *next = get_instance(i + 8);
				prefetch_read(next, uint32_t(reinterpret_cast<uintptr_t>(&next->dirty_list_element) - reinterpret_cast<uintptr_t>(next)));
			}
			if (i + 5 < instance_count) {
				const GeometryInstanceSurfaceDataCache *first = get_instance(i + 5)->surface_caches;
				if (first) {
					prefetch_read(first, offsetof(GeometryInstanceSurfaceDataCache, compilation_dirty_element));
				}
			}
			if (i + 2 < instance_count) {
				const GeometryInstanceSurfaceDataCache *first = get_instance(i + 2)->surface_caches;
				if (first) {
					mesh_storage->mesh_surface_read_ahead(first->surface);
					if (first->next) {
						prefetch_read(first->next, offsetof(GeometryInstanceSurfaceDataCache, compilation_dirty_element));
					}
				}
			}
		}
	};
	const float smallest_edges_px = visbuf_live && !cam_orthogonal ? GLOBAL_GET_CACHED(float, "rendering/limits/forward_renderer/blended_edges_smallest_px") : 0.0f;
	const float px_per_meter = smallest_edges_px > 0.0f ? float(p_render_data->render_buffers->get_internal_size().height) * 0.5f * Math::abs(scene_data->cam_projection.columns[1][1]) : 0.0f;
	FillPart whole;
	const auto add_surface = [&](FillPart *p_part, RenderListType p_list, GeometryInstanceSurfaceDataCache *p_surface) {
		(p_part ? p_part->surfaces[p_list] : render_list[p_list].elements).push_back(p_surface);
	};
	static constexpr uint32_t VB_SKIP = GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA | GeometryInstanceSurfaceDataCache::FLAG_USES_SUBSURFACE_SCATTERING | GeometryInstanceSurfaceDataCache::FLAG_USES_SSS_RADIUS | GeometryInstanceSurfaceDataCache::FLAG_USES_SCREEN_TEXTURE | GeometryInstanceSurfaceDataCache::FLAG_USES_NORMAL_TEXTURE | GeometryInstanceSurfaceDataCache::FLAG_USES_DEPTH_TEXTURE | GeometryInstanceSurfaceDataCache::FLAG_USES_BACK_DEPTH_TEXTURE | GeometryInstanceSurfaceDataCache::FLAG_USES_STENCIL;
	const auto fill_instance = [&](GeometryInstanceForwardClustered *inst, FillPart *p_part) {
		FillPart &fill = p_part ? *p_part : whole;
		Vector3 center = inst->transform.origin;
		if (cam_orthogonal) {
			if (inst->use_aabb_center) {
				center = inst->transformed_aabb.get_support(-near_plane.normal);
			}
			inst->depth = near_plane.distance_to(center) - inst->sorting_offset;
		} else {
			if (inst->use_aabb_center) {
				center = inst->transformed_aabb.position + (inst->transformed_aabb.size * 0.5);
			}
			inst->depth = cam_origin.distance_to(center) - inst->sorting_offset;
		}
		uint32_t depth_layer = CLAMP(int(inst->depth * inv_z_max_16), 0, 15);

		uint32_t flags = inst->base_flags; //fill flags if appropriate

		if (inst->non_uniform_scale) {
			flags |= INSTANCE_DATA_FLAGS_NON_UNIFORM_SCALE;
		}
		bool uses_lightmap = false;
		bool uses_lightmap_specular = false;
		bool uses_gi = false;
		bool uses_motion = false;
		bool is_dynamic = false;
		const float fade_alpha = inst->get_fade_alpha(fade_origin, fade_scale, range_fade, change_fade);

		const uint32_t fade_byte = uint32_t(fade_alpha * 255.0);
		if (dither_fill && fade_byte == 0) {
			return;
		}
		flags = (flags & ~INSTANCE_DATA_FLAGS_FADE_MASK) | (fade_byte << INSTANCE_DATA_FLAGS_FADE_SHIFT);
		inst->dithered_fade_cache = dither_fill && fade_byte < 255;
		if (inst->dithered_fade_cache && blends_fades && p_render_list == RENDER_LIST_OPAQUE) {
			flags |= INSTANCE_DATA_FLAG_FADE_BLENDED;
		}

		if (p_render_list == RENDER_LIST_OPAQUE) {
			// Setup GI
			if (inst->lightmap_instance.is_valid()) {
				// find index of the lightmap_instance of the instance being rendered
				int32_t lightmap_cull_index = -1;
				for (uint32_t j = 0; j < scene_state.lightmaps_used; j++) {
					if (scene_state.lightmap_ids[j] == inst->lightmap_instance) {
						lightmap_cull_index = j;
						break;
					}
				}
				if (lightmap_cull_index >= 0) {
					inst->gi_offset_cache = inst->lightmap_slice_index << 16;
					inst->gi_offset_cache |= lightmap_cull_index;
					flags |= INSTANCE_DATA_FLAG_USE_LIGHTMAP;
					if (scene_state.lightmap_has_sh[lightmap_cull_index]) {
						flags |= INSTANCE_DATA_FLAG_USE_SH_LIGHTMAP;
						uses_lightmap_specular = scene_state.lightmap_has_specular[lightmap_cull_index];
					}
					uses_lightmap = true;
				} else {
					inst->gi_offset_cache = 0xFFFFFFFF;
				}

			} else if (inst->lightmap_sh) {
				if (lightmap_captures_used < scene_state.max_lightmap_captures) {
					const Color *src_capture = inst->lightmap_sh->sh;
					LightmapCaptureData &lcd = scene_state.lightmap_captures[lightmap_captures_used];
					for (int j = 0; j < 9; j++) {
						lcd.sh[j * 4 + 0] = src_capture[j].r;
						lcd.sh[j * 4 + 1] = src_capture[j].g;
						lcd.sh[j * 4 + 2] = src_capture[j].b;
						lcd.sh[j * 4 + 3] = src_capture[j].a;
					}
					flags |= INSTANCE_DATA_FLAG_USE_LIGHTMAP_CAPTURE;
					inst->gi_offset_cache = lightmap_captures_used;
					lightmap_captures_used++;
					uses_lightmap = true;
				}

			} else {
				if (p_using_opaque_gi) {
					flags |= INSTANCE_DATA_FLAG_USE_GI_BUFFERS;
				}

				if (inst->voxel_gi_instances[0].is_valid()) {
					uint32_t probe0_index = 0xFFFF;
					uint32_t probe1_index = 0xFFFF;

					for (uint32_t j = 0; j < scene_state.voxelgis_used; j++) {
						if (scene_state.voxelgi_ids[j] == inst->voxel_gi_instances[0]) {
							probe0_index = j;
						} else if (scene_state.voxelgi_ids[j] == inst->voxel_gi_instances[1]) {
							probe1_index = j;
						}
					}

					if (probe0_index == 0xFFFF && probe1_index != 0xFFFF) {
						//0 must always exist if a probe exists
						SWAP(probe0_index, probe1_index);
					}

					inst->gi_offset_cache = probe0_index | (probe1_index << 16);
					flags |= INSTANCE_DATA_FLAG_USE_VOXEL_GI;
					uses_gi = true;
				} else {
					if (p_using_sdfgi && inst->can_sdfgi) {
						flags |= INSTANCE_DATA_FLAG_USE_SDFGI;
						uses_gi = true;
					}
					inst->gi_offset_cache = 0xFFFFFFFF;
				}
			}
			if (track_dynamic) {
				bool transform_changed = inst->transform_status == GeometryInstanceForwardClustered::TransformStatus::MOVED;
				bool has_mesh_instance = inst->mesh_instance.is_valid();
				bool uses_particles = inst->base_flags & INSTANCE_DATA_FLAG_PARTICLES;
				bool is_multimesh_with_motion = !uses_particles && (inst->base_flags & INSTANCE_DATA_FLAG_MULTIMESH) && mesh_storage->_multimesh_uses_motion_vectors_offsets(inst->data->base);
				is_dynamic = transform_changed || has_mesh_instance || uses_particles || is_multimesh_with_motion;
				uses_motion = is_dynamic && p_pass_mode == PASS_MODE_COLOR && p_using_motion_pass;
				if (is_dynamic) {
					flags |= INSTANCE_DATA_FLAGS_DYNAMIC;
				}
			}
		}
		inst->flags_cache = flags;

		GeometryInstanceSurfaceDataCache *surf = inst->surface_caches;

		float lod_distance = -1.0f;
		if (unlikely(inst->prev_transform_change_frame == 0xFFFFFFFF)) {
			inst->prev_transform_change_frame = frame;
		} else if (unlikely(inst->transform_status != GeometryInstanceForwardClustered::TransformStatus::NONE && frame > inst->prev_transform_change_frame && inst->prev_transform_change_frame)) {
			inst->prev_transform = inst->transform;
			inst->transform_status = GeometryInstanceForwardClustered::TransformStatus::NONE;
		}
		const bool vb_inst_ok = visbuf_live && !debug_overdraw && !uses_lightmap && !(needs_motion && is_dynamic) && (fade_alpha >= FADE_ALPHA_PASS_THRESHOLD || (inst->dithered_fade_cache && !dots_move));

		const uint32_t first_cluster_surface = visbuf_submitted_surfaces.size();
		const uint32_t first_cluster_batch = keeps_clusters ? RendererRD::VisbufPass::get_pending_batch_count() : 0u;
		uint64_t cluster_primitives = 0;

		while (surf) {
			if (keeps_clusters && surf->in_cluster_list) {
				surf = surf->next;
				continue;
			}
			surf->sort.uses_forward_gi = 0;
			surf->sort.uses_lightmap = 0;
			surf->uses_lightmap_specular = false;

			if (vb_inst_ok && (surf->flags & (GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH | GeometryInstanceSurfaceDataCache::FLAG_PASS_OPAQUE)) && (surf->flags & (VB_SKIP | (needs_motion ? own_motion_flags : 0u))) == 0) {
				if (_try_submit_visbuf_surface(inst, surf, fade_alpha, mesh_storage, visbuf_epoch)) {
					surf->sort.lod_index = 0;
					surf->sort.depth_layer = depth_layer;
					surf->color_pass_inclusion_mask = 0;
					if (p_render_data->render_info) {
						const uint32_t primitives = _indices_to_primitives(surf->primitive, mesh_storage->mesh_surface_get_vertices_drawn_count(surf->surface)) * inst->instance_count;
						fill.primitives += primitives;
						cluster_primitives += primitives;
					}
					surf = surf->next;
					continue;
				}
			}

			if (p_pass_mode == PASS_MODE_COLOR && surf->edge_size > 0.0f) {
				surf->edge_fade = 255;
				if (px_per_meter > 0.0f && inst->visbuf_placements.count > 0) {
					const float scale = (inst->base_flags & INSTANCE_DATA_FLAG_MULTIMESH) ? inst->visbuf_placements.largest_scale : inst->lod_model_scale;
					const float distance = MAX(float(inst->transformed_aabb.distance_to(scene_data->main_cam_transform.origin)), 0.01f);
					surf->edge_fade = get_blended_edge_fade(surf->edge_size * scale * px_per_meter / distance, smallest_edges_px);
				}
				if (surf->edge_fade == 0) {
					surf = surf->next;
					continue;
				}
			}

			if (unlikely(notes_normal_draws)) {
				_note_normal_draw(inst, surf, vb_inst_ok, (surf->flags & (VB_SKIP | (needs_motion ? own_motion_flags : 0u))) == 0);
			}
			if (unlikely(!left_out.is_empty()) && _is_left_out(surf, left_out)) {
				surf = surf->next;
				continue;
			}
			if (unlikely(needs_motion_pipelines) && !surf->motion_pipelines_ready) {
				surf = surf->next;
				continue;
			}

			// LOD
			if (need_lod && mesh_storage->mesh_surface_has_lod(surf->surface)) {
				if (lod_distance < 0.0f) {
					lod_distance = p_render_data->scene_data->cam_orthogonal || p_render_data->scene_data->lod_ignores_distance ? 1.0f : inst->transformed_aabb.distance_to(p_render_data->scene_data->main_cam_transform.origin);
				}
				uint32_t indices = 0;
				surf->sort.lod_index = mesh_storage->mesh_surface_get_lod(surf->surface, inst->lod_model_scale * inst->lod_bias, lod_distance * p_render_data->scene_data->lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, indices);
				if (p_render_data->render_info) {
					indices = _indices_to_primitives(surf->primitive, indices);
					indices *= inst->instance_count;
					fill.primitives += indices;
				}
			} else {
				surf->sort.lod_index = 0;
				if (p_render_data->render_info) {
					// This does not include primitives rendered via indirect draw calls.
					uint32_t to_draw = mesh_storage->mesh_surface_get_vertices_drawn_count(surf->surface);
					to_draw = _indices_to_primitives(surf->primitive, to_draw);
					to_draw *= inst->instance_count;
					fill.primitives += to_draw;
				}
			}

			// ADD Element
			if (p_pass_mode == PASS_MODE_COLOR) {
				bool force_alpha = debug_overdraw;
				const bool dithered_surface = inst->dithered_fade_cache && !(surf->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA);
				if (fade_alpha < FADE_ALPHA_PASS_THRESHOLD && !dithered_surface) {
					force_alpha = true;
				}

				if (dithered_surface && blends_fades && (surf->flags & (GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH | GeometryInstanceSurfaceDataCache::FLAG_PASS_OPAQUE))) {
					add_surface(p_part, RENDER_LIST_FADE, surf);
				} else if (!force_alpha && (surf->flags & (GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH | GeometryInstanceSurfaceDataCache::FLAG_PASS_OPAQUE))) {
					add_surface(p_part, p_render_list, surf);
				}

				if (force_alpha || (surf->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA)) {
					surf->color_pass_inclusion_mask = COLOR_PASS_FLAG_TRANSPARENT;
					add_surface(p_part, RENDER_LIST_ALPHA, surf);
					if (uses_gi) {
						surf->sort.uses_forward_gi = 1;
					}
				} else if (p_using_motion_pass && (uses_motion || (surf->flags & own_motion_flags)) && (!motion_comes_later || surf->motion_pipelines_ready)) {
					surf->color_pass_inclusion_mask = COLOR_PASS_FLAG_MOTION_VECTORS;
					add_surface(p_part, RENDER_LIST_MOTION, surf);
				} else {
					surf->color_pass_inclusion_mask = 0;
				}

				if (uses_lightmap) {
					surf->sort.uses_lightmap = 1;
					surf->uses_lightmap_specular = uses_lightmap_specular;
					fill.used |= FillPart::USES_LIGHTMAP;
				}

				if ((surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_SUBSURFACE_SCATTERING) && !((surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_SSS_RADIUS) && _is_sss_below_half_pixel(inst, p_render_data))) {
					fill.used |= FillPart::USES_SSS;
				}
				if (surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_SSS_RADIUS) {
					fill.used |= FillPart::USES_SSS_RADIUS;
				}
				if (surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_SCREEN_TEXTURE) {
					fill.used |= FillPart::USES_SCREEN_TEXTURE;
				}
				if (surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_NORMAL_TEXTURE) {
					fill.used |= FillPart::USES_NORMAL_TEXTURE;
				}
				if (surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_DEPTH_TEXTURE) {
					fill.used |= FillPart::USES_DEPTH_TEXTURE;
				}
				if (surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_BACK_DEPTH_TEXTURE) {
					fill.used |= FillPart::USES_BACK_DEPTH_TEXTURE;
				}
				if ((surf->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_STENCIL) && !force_alpha && (surf->flags & (GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH | GeometryInstanceSurfaceDataCache::FLAG_PASS_OPAQUE))) {
					fill.used |= FillPart::USES_OPAQUE_STENCIL;
				}
			} else if (p_pass_mode == PASS_MODE_SHADOW || p_pass_mode == PASS_MODE_SHADOW_DP) {
				if ((surf->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_SHADOW) && !(visbuf_shadow_open && _try_submit_visbuf_shadow(inst, surf, mesh_storage))) {
					add_surface(p_part, p_render_list, surf);
				}
			} else if (p_pass_mode == PASS_MODE_DEPTH_MATERIAL) {
				if (surf->flags & (GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH | GeometryInstanceSurfaceDataCache::FLAG_PASS_OPAQUE | GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA)) {
					add_surface(p_part, p_render_list, surf);
				}
			} else {
				if (surf->flags & (GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH | GeometryInstanceSurfaceDataCache::FLAG_PASS_OPAQUE)) {
					add_surface(p_part, p_render_list, surf);
				}
			}

			surf->sort.depth_layer = depth_layer;

			surf = surf->next;
		}

		if (keeps_clusters && visbuf_submitted_surfaces.size() > first_cluster_surface && fade_alpha == 1.0f && !is_dynamic && inst->transform_status == GeometryInstanceForwardClustered::TransformStatus::NONE && !inst->voxel_gi_instances[0].is_valid() && inst->lightmap_instance.is_null()) {
			_keep_in_cluster_list(inst, first_cluster_surface, first_cluster_batch, cluster_primitives);
		}
	};

	int filled = 0;
	const uint32_t part_count = visbuf_shadow_open || notes_normal_draws ? 1u : _get_fill_part_count(culled_count);
	if (part_count > 1) {
		const auto waits_for_turn = [&](const GeometryInstanceForwardClustered *p_inst) {
			if (p_inst->lightmap_sh && p_inst->lightmap_instance.is_null()) {
				return true;
			}
			if (!visbuf_live || !p_inst->mesh_instance.is_null()) {
				return false;
			}
			for (const GeometryInstanceSurfaceDataCache *surf = p_inst->surface_caches; surf; surf = surf->next) {
				if (!(surf->flags & VB_SKIP) && !(keeps_clusters && surf->in_cluster_list) && _can_try_clusters(surf)) {
					return true;
				}
			}
			return false;
		};
		const auto fill_part = [&](uint32_t p_index) {
			FillPart &part = fill_parts[p_index];
			part.clear();
			const int to = int(uint64_t(culled_count) * (p_index + 1) / part_count);
			for (int i = int(uint64_t(culled_count) * p_index / part_count); i < to; i++) {
				read_next(i);
				GeometryInstanceForwardClustered *inst = get_instance(i);
				if (waits_for_turn(inst)) {
					part.wait_for_turn(inst);
				} else {
					fill_instance(inst, &part);
				}
			}
		};
		using FillPartFunction = decltype(fill_part);
		WorkerThreadPool *pool = WorkerThreadPool::get_singleton();
		pool->help_and_wait_for_group_task_completion(pool->add_native_group_task([](void *p_function, uint32_t p_index) { (*static_cast<FillPartFunction *>(p_function))(p_index); }, const_cast<void *>(static_cast<const void *>(&fill_part)), part_count, MIN(part_count - 1, 3u), true));
		for (uint32_t i = 0; i < part_count; i++) {
			FillPart &part = fill_parts[i];
			uint32_t taken[RENDER_LIST_MAX] = {};
			for (const FillPart::Turn &turn : part.turns) {
				part.move_to(render_list, taken, turn.surfaces_before);
				fill_instance(turn.instance, nullptr);
			}
			part.move_to(render_list, taken, nullptr);
			fill_times.in_turn += part.turns.size();
			whole.used |= part.used;
			whole.primitives += part.primitives;
		}
		filled = culled_count;
	}
	for (int i = filled; i < instance_count; i++) {
		read_next(i);
		fill_instance(get_instance(i), nullptr);
	}

	fill_times.loop_usec += unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() - loop_from_usec : 0;
	if (p_render_data->render_info && (p_render_list == RENDER_LIST_OPAQUE || p_render_list == RENDER_LIST_SECONDARY)) {
		p_render_data->render_info->info[p_render_list == RENDER_LIST_OPAQUE ? RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE : RSE::VIEWPORT_RENDER_INFO_TYPE_SHADOW][RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += whole.primitives;
	}
	scene_state.used_lightmap = scene_state.used_lightmap || (whole.used & FillPart::USES_LIGHTMAP);
	scene_state.used_sss = scene_state.used_sss || (whole.used & FillPart::USES_SSS);
	scene_state.used_sss_radius = scene_state.used_sss_radius || (whole.used & FillPart::USES_SSS_RADIUS);
	scene_state.used_screen_texture = scene_state.used_screen_texture || (whole.used & FillPart::USES_SCREEN_TEXTURE);
	scene_state.used_normal_texture = scene_state.used_normal_texture || (whole.used & FillPart::USES_NORMAL_TEXTURE);
	scene_state.used_depth_texture = scene_state.used_depth_texture || (whole.used & FillPart::USES_DEPTH_TEXTURE);
	scene_state.used_back_depth_texture = scene_state.used_back_depth_texture || (whole.used & FillPart::USES_BACK_DEPTH_TEXTURE);
	scene_state.used_opaque_stencil = scene_state.used_opaque_stencil || (whole.used & FillPart::USES_OPAQUE_STENCIL);

	if (p_render_list == RENDER_LIST_OPAQUE && !p_append) {
		cluster_list.missed_in_cull.clear();
		cluster_list.culled_without = false;
		if (keeps_clusters && p_render_data->render_info) {
			p_render_data->render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE][RSE::VIEWPORT_RENDER_INFO_PRIMITIVES_IN_FRAME] += cluster_list_primitives;
		}
	}

	if (visbuf_live) {
		normal_draw_notes.frames++;
	}
	if (unlikely(notes_normal_draws)) {
		_print_normal_draw_notes();
	}

	if (p_render_list == RENDER_LIST_OPAQUE && lightmap_captures_used) {
		RD::get_singleton()->buffer_update(scene_state.lightmap_capture_buffer, 0, sizeof(LightmapCaptureData) * lightmap_captures_used, scene_state.lightmap_captures);
	}
}

void RenderForwardClustered::_setup_voxelgis(const PagedArray<RID> &p_voxelgis) {
	scene_state.voxelgis_used = MIN(p_voxelgis.size(), uint32_t(MAX_VOXEL_GI_INSTANCESS));
	for (uint32_t i = 0; i < scene_state.voxelgis_used; i++) {
		scene_state.voxelgi_ids[i] = p_voxelgis[i];
	}
}

void RenderForwardClustered::_setup_lightmaps(const RenderDataRD *p_render_data, const PagedArray<RID> &p_lightmaps, const Transform3D &p_cam_transform) {
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();

	scene_state.lightmaps_used = 0;
	for (int i = 0; i < (int)p_lightmaps.size(); i++) {
		if (i >= (int)scene_state.max_lightmaps) {
			break;
		}

		RID lightmap = light_storage->lightmap_instance_get_lightmap(p_lightmaps[i]);

		// Transform (for directional lightmaps).
		Basis to_lm = light_storage->lightmap_instance_get_transform(p_lightmaps[i]).basis.inverse() * p_cam_transform.basis;
		to_lm = to_lm.inverse().transposed(); //will transform normals
		RendererRD::MaterialStorage::store_transform_3x3(to_lm, scene_state.lightmaps[i].normal_xform_and_specular_intensity);

		// Light texture size.
		Vector2i lightmap_size = light_storage->lightmap_get_light_texture_size(lightmap);
		scene_state.lightmaps[i].texture_size[0] = lightmap_size[0];
		scene_state.lightmaps[i].texture_size[1] = lightmap_size[1];

		// Exposure.
		scene_state.lightmaps[i].exposure_normalization = 1.0;
		scene_state.lightmaps[i].flags = light_storage->lightmap_get_shadowmask_mode(lightmap);
		if (p_render_data->camera_attributes.is_valid()) {
			float baked_exposure = light_storage->lightmap_get_baked_exposure_normalization(lightmap);
			float enf = RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes);
			scene_state.lightmaps[i].exposure_normalization = enf / baked_exposure;
		}

		scene_state.lightmap_ids[i] = p_lightmaps[i];
		scene_state.lightmap_has_sh[i] = light_storage->lightmap_uses_spherical_harmonics(lightmap);

		float &specular_intensity = scene_state.lightmaps[i].normal_xform_and_specular_intensity[3];
		specular_intensity = light_storage->lightmap_get_specular_intensity(lightmap);
		scene_state.lightmap_has_specular[i] = scene_state.lightmap_has_sh[i] && (specular_intensity > 0.0f);

		scene_state.lightmaps_used++;
	}
	if (scene_state.lightmaps_used > 0) {
		RD::get_singleton()->buffer_update(scene_state.lightmap_buffer, 0, sizeof(LightmapData) * scene_state.lightmaps_used, scene_state.lightmaps);
	}
}

/* SDFGI */

void RenderForwardClustered::_update_sdfgi(RenderDataRD *p_render_data) {
	if (p_render_data->sdfgi_update_data == nullptr) {
		return;
	}

	Ref<RenderSceneBuffersRD> rb;
	if (p_render_data && p_render_data->render_buffers.is_valid()) {
		rb = p_render_data->render_buffers;
	}

	if (rb.is_valid() && rb->has_custom_data(RB_SCOPE_SDFGI)) {
		RENDER_TIMESTAMP("Render SDFGI");
		Ref<RendererRD::GI::SDFGI> sdfgi = rb->get_custom_data(RB_SCOPE_SDFGI);
		float exposure_normalization = 1.0;

		if (p_render_data->camera_attributes.is_valid()) {
			exposure_normalization = RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes);
		}
		for (int i = 0; i < p_render_data->render_sdfgi_region_count; i++) {
			sdfgi->render_region(rb, p_render_data->render_sdfgi_regions[i].region, p_render_data->render_sdfgi_regions[i].instances, exposure_normalization);
		}
		if (p_render_data->sdfgi_update_data->update_static) {
			sdfgi->render_static_lights(p_render_data, rb, p_render_data->sdfgi_update_data->static_cascade_count, p_render_data->sdfgi_update_data->static_cascade_indices, p_render_data->sdfgi_update_data->static_positional_lights);
		}
	}
}

/* Debug */

void RenderForwardClustered::_debug_draw_cluster(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (p_render_buffers.is_valid() && current_cluster_builder != nullptr) {
		RSE::ViewportDebugDraw dd = get_debug_draw_mode();

		if (dd == RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_OMNI_LIGHTS || dd == RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_SPOT_LIGHTS || dd == RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_AREA_LIGHTS || dd == RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_DECALS || dd == RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_REFLECTION_PROBES) {
			ClusterBuilderRD::ElementType elem_type = ClusterBuilderRD::ELEMENT_TYPE_MAX;
			switch (dd) {
				case RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_OMNI_LIGHTS:
					elem_type = ClusterBuilderRD::ELEMENT_TYPE_OMNI_LIGHT;
					break;
				case RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_SPOT_LIGHTS:
					elem_type = ClusterBuilderRD::ELEMENT_TYPE_SPOT_LIGHT;
					break;
				case RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_AREA_LIGHTS:
					elem_type = ClusterBuilderRD::ELEMENT_TYPE_AREA_LIGHT;
					break;
				case RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_DECALS:
					elem_type = ClusterBuilderRD::ELEMENT_TYPE_DECAL;
					break;
				case RSE::VIEWPORT_DEBUG_DRAW_CLUSTER_REFLECTION_PROBES:
					elem_type = ClusterBuilderRD::ELEMENT_TYPE_REFLECTION_PROBE;
					break;
				default: {
				}
			}
			current_cluster_builder->debug(elem_type);
		}
	}
}

////////////////////////////////////////////////////////////////////////////////
// FOG SHADER

void RenderForwardClustered::_update_volumetric_fog(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, RID p_camera_attributes, const Projection &p_cam_projection, const Transform3D &p_cam_transform, const Transform3D &p_prev_cam_inv_transform, RID p_shadow_atlas, int p_directional_light_count, bool p_use_directional_shadows, int p_positional_light_count, int p_voxel_gi_count, const PagedArray<RID> &p_fog_volumes) {
	ERR_FAIL_COND(p_render_buffers.is_null());

	Ref<RenderBufferDataForwardClustered> rb_data = p_render_buffers->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	ERR_FAIL_COND(rb_data.is_null());

	ERR_FAIL_COND(!p_render_buffers->has_custom_data(RB_SCOPE_GI));
	Ref<RendererRD::GI::RenderBuffersGI> rbgi = p_render_buffers->get_custom_data(RB_SCOPE_GI);

	Ref<RendererRD::GI::SDFGI> sdfgi;
	if (p_render_buffers->has_custom_data(RB_SCOPE_SDFGI)) {
		sdfgi = p_render_buffers->get_custom_data(RB_SCOPE_SDFGI);
	}

#ifdef MODULE_GARDENCORE_ENABLED
	Ref<RendererRD::DDGI::Volume> ddgi_volume;
	if (p_render_buffers->has_custom_data(RB_SCOPE_DDGI)) {
		ddgi_volume = p_render_buffers->get_custom_data(RB_SCOPE_DDGI);
	}
#endif

	Size2i size = p_render_buffers->get_internal_size();
	float ratio = float(size.x) / float((size.x + size.y) / 2);
	uint32_t target_width = uint32_t(float(get_volumetric_fog_size()) * ratio);
	uint32_t target_height = uint32_t(float(get_volumetric_fog_size()) / ratio);
	const bool exact_color = GLOBAL_GET_CACHED(bool, "rendering/environment/volumetric_fog/exact_volume_color");

	if (p_render_buffers->has_custom_data(RB_SCOPE_FOG)) {
		Ref<RendererRD::Fog::VolumetricFog> fog = p_render_buffers->get_custom_data(RB_SCOPE_FOG);
		//validate
		if (p_environment.is_null() || !environment_get_volumetric_fog_enabled(p_environment) || fog->width != target_width || fog->height != target_height || fog->depth != get_volumetric_fog_depth() || fog->exact_color_requested != exact_color) {
			p_render_buffers->set_custom_data(RB_SCOPE_FOG, Ref<RenderBufferCustomDataRD>());
		}
	}

	if (p_environment.is_null() || !environment_get_volumetric_fog_enabled(p_environment)) {
		//no reason to enable or update, bye
		return;
	}

	if (p_environment.is_valid() && environment_get_volumetric_fog_enabled(p_environment) && !p_render_buffers->has_custom_data(RB_SCOPE_FOG)) {
		//required volumetric fog but not existing, create
		Ref<RendererRD::Fog::VolumetricFog> fog;

		fog.instantiate();
		fog->init(Vector3i(target_width, target_height, get_volumetric_fog_depth()), sky.sky_shader.default_shader_rd, exact_color);

		p_render_buffers->set_custom_data(RB_SCOPE_FOG, fog);
	}

	if (p_render_buffers->has_custom_data(RB_SCOPE_FOG)) {
		Ref<RendererRD::Fog::VolumetricFog> fog = p_render_buffers->get_custom_data(RB_SCOPE_FOG);

		RendererRD::Fog::VolumetricFogSettings settings;
		settings.rb_size = size;
		settings.time = time;
		settings.is_using_radiance_octmap_array = is_using_radiance_octmap_array();
		settings.max_cluster_elements = RendererRD::LightStorage::get_singleton()->get_max_cluster_elements();
		settings.volumetric_fog_filter_active = get_volumetric_fog_filter_active();

		settings.shadow_sampler = shadow_sampler;
		settings.shadow_atlas_depth = RendererRD::LightStorage::get_singleton()->owns_shadow_atlas(p_shadow_atlas) ? RendererRD::LightStorage::get_singleton()->shadow_atlas_get_texture(p_shadow_atlas) : RID();
		settings.voxel_gi_buffer = rbgi->get_voxel_gi_buffer();
		settings.omni_light_buffer = RendererRD::LightStorage::get_singleton()->get_omni_light_buffer();
		settings.spot_light_buffer = RendererRD::LightStorage::get_singleton()->get_spot_light_buffer();
		settings.area_light_buffer = RendererRD::LightStorage::get_singleton()->get_area_light_buffer();
		settings.area_light_atlas = RendererRD::TextureStorage::get_singleton()->area_light_atlas_get_texture();
		settings.directional_shadow_depth = RendererRD::LightStorage::get_singleton()->directional_shadow_get_texture();
		settings.directional_light_buffer = RendererRD::LightStorage::get_singleton()->get_directional_light_buffer();
		settings.reset_history = p_render_buffers->get_history_reset() || p_render_buffers->get_history_cut();
		settings.debug_history_clamp = get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_FOG_HISTORY_CLAMP;
		settings.exposure_normalization = is_using_physical_light_units() && p_camera_attributes.is_valid() ? RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_camera_attributes) : 1.0f;

		settings.vfog = fog;
		settings.cluster_builder = rb_data->cluster_builder;
		settings.rbgi = rbgi;
		settings.sdfgi = sdfgi;
#ifdef MODULE_GARDENCORE_ENABLED
		settings.ddgi = ddgi_volume;
#endif
		settings.env = p_environment;
		settings.sky = &sky;
		settings.gi = &gi;

		RendererRD::Fog::get_singleton()->volumetric_fog_update(settings, p_cam_projection, p_cam_transform, p_prev_cam_inv_transform, p_shadow_atlas, p_directional_light_count, p_use_directional_shadows, p_positional_light_count, p_voxel_gi_count, p_fog_volumes);
	}
}

/* Lighting */

void RenderForwardClustered::setup_added_reflection_probe(const Transform3D &p_transform, const Vector3 &p_half_size) {
	if (current_cluster_builder != nullptr) {
		current_cluster_builder->add_box(ClusterBuilderRD::BOX_TYPE_REFLECTION_PROBE, p_transform, p_half_size);
	}
}

void RenderForwardClustered::setup_added_light(const RSE::LightType p_type, const Transform3D &p_transform, float p_radius, float p_spot_aperture, const Vector2 &p_area_size) {
	if (current_cluster_builder != nullptr) {
		ClusterBuilderRD::LightType type;
		if (p_type == RSE::LIGHT_SPOT) {
			type = ClusterBuilderRD::LIGHT_TYPE_SPOT;
		} else if (p_type == RSE::LIGHT_OMNI) {
			type = ClusterBuilderRD::LIGHT_TYPE_OMNI;
		} else {
			type = ClusterBuilderRD::LIGHT_TYPE_AREA;
		}

		current_cluster_builder->add_light(type, p_transform, p_radius, p_spot_aperture, p_area_size);
	}
}

void RenderForwardClustered::setup_added_decal(const Transform3D &p_transform, const Vector3 &p_half_size) {
	if (current_cluster_builder != nullptr) {
		current_cluster_builder->add_box(ClusterBuilderRD::BOX_TYPE_DECAL, p_transform, p_half_size);
	}
}

/* Render scene */

int RenderForwardClustered::_ssao_backend(const Projection &p_projection) const {
	return p_projection.is_orthogonal() ? 0 : GLOBAL_GET_CACHED(int, "rendering/environment/ao/backend");
}

bool RenderForwardClustered::_ssao_needs_normals(const Projection &p_projection) const {
	return _ssao_backend(p_projection) != 1 || !GLOBAL_GET_CACHED(bool, "rendering/environment/gtao/normals_from_depth") || GLOBAL_GET_CACHED(bool, "rendering/environment/gtao/bent_normals");
}

RID RenderForwardClustered::_get_aerial_perspective_texture(RID p_environment) const {
	RID texture = environment_get_aerial_perspective_texture(p_environment);
	return texture.is_valid() ? RendererRD::TextureStorage::get_singleton()->texture_get_rd_texture(texture) : RID();
}

void RenderForwardClustered::_process_ssao(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, const RID *p_normal_buffers, const Projection *p_projections, float p_taa_frame_count) {
	ERR_FAIL_NULL(ss_effects);
	ERR_FAIL_COND(p_render_buffers.is_null());
	ERR_FAIL_COND(p_environment.is_null());

	Ref<RenderBufferDataForwardClustered> rb_data = p_render_buffers->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	ERR_FAIL_COND(rb_data.is_null());

	RENDER_TIMESTAMP("Process SSAO");

	const int ao_backend = _ssao_backend(p_projections[0]);
	if (ao_backend == 2) {
		if (p_render_buffers->has_texture(RB_SCOPE_GTAO, RB_GTAO_DEPTH)) {
			p_render_buffers->clear_context(RB_SCOPE_GTAO);
			rb_data->ss_effects_data.gtao = RendererRD::SSEffects::GTAORenderBuffers();
		}

		RendererRD::SSEffects::CORTAOSettings cortao_settings;
		cortao_settings.radius = environment_get_ssao_radius(p_environment);
		cortao_settings.intensity = environment_get_ssao_intensity(p_environment);
		cortao_settings.power = environment_get_ssao_power(p_environment);
		cortao_settings.quality = GLOBAL_GET_CACHED(int, "rendering/environment/cortao/quality");
		cortao_settings.screen_radius = GLOBAL_GET_CACHED(float, "rendering/environment/cortao/screen_radius");
		cortao_settings.mip_bias = GLOBAL_GET_CACHED(float, "rendering/environment/cortao/mip_bias");
		cortao_settings.max_slope_compensation = GLOBAL_GET_CACHED(float, "rendering/environment/cortao/max_slope_compensation");
		cortao_settings.backface_threshold = GLOBAL_GET_CACHED(float, "rendering/environment/cortao/backface_threshold");
		cortao_settings.backface_boost = GLOBAL_GET_CACHED(float, "rendering/environment/cortao/backface_boost");
		cortao_settings.filter = GLOBAL_GET_CACHED(int, "rendering/environment/cortao/filter");
		cortao_settings.filter_symmetry = GLOBAL_GET_CACHED(bool, "rendering/environment/cortao/filter_symmetry");
		cortao_settings.filter_depth_sensitivity = GLOBAL_GET_CACHED(float, "rendering/environment/cortao/filter_depth_sensitivity");
		cortao_settings.filter_normal_sensitivity = GLOBAL_GET_CACHED(float, "rendering/environment/cortao/filter_normal_sensitivity");
		cortao_settings.random_seed = hash_murmur3_one_32(uint32_t(p_taa_frame_count));
		cortao_settings.full_screen_size = p_render_buffers->get_internal_size();

		if (!ss_effects->cortao_allocate_buffers(p_render_buffers, rb_data->ss_effects_data.cortao, cortao_settings)) {
			return;
		}

		for (uint32_t v = 0; v < p_render_buffers->get_view_count(); v++) {
			ss_effects->generate_cortao(p_render_buffers, rb_data->ss_effects_data.cortao, v, p_normal_buffers[v], p_projections[v], cortao_settings);
		}
		return;
	}

	if (p_render_buffers->has_texture(RB_SCOPE_CORTAO, RB_CORTAO_PACKED)) {
		p_render_buffers->clear_context(RB_SCOPE_CORTAO);
		rb_data->ss_effects_data.cortao = RendererRD::SSEffects::CORTAORenderBuffers();
	}

	if (ao_backend == 1) {
		RendererRD::SSEffects::GTAOSettings gtao_settings;
		gtao_settings.radius = environment_get_ssao_radius(p_environment);
		gtao_settings.intensity = environment_get_ssao_intensity(p_environment);
		gtao_settings.power = environment_get_ssao_power(p_environment);
		gtao_settings.slices = MAX(1, GLOBAL_GET_CACHED(int, "rendering/environment/gtao/slices"));
		gtao_settings.steps = MAX(1, GLOBAL_GET_CACHED(int, "rendering/environment/gtao/steps"));
		gtao_settings.denoise_passes = MAX(0, GLOBAL_GET_CACHED(int, "rendering/environment/gtao/denoise_passes"));
		gtao_settings.half_size = GLOBAL_GET_CACHED(bool, "rendering/environment/gtao/half_size");
		gtao_settings.bent_normals = GLOBAL_GET_CACHED(bool, "rendering/environment/gtao/bent_normals");
		gtao_settings.normals_from_depth = !_ssao_needs_normals(p_projections[0]);
		gtao_settings.noise_index = uint32_t(p_taa_frame_count);
		gtao_settings.full_screen_size = p_render_buffers->get_internal_size();

		if (!ss_effects->gtao_allocate_buffers(p_render_buffers, rb_data->ss_effects_data.gtao, gtao_settings)) {
			return;
		}

		for (uint32_t v = 0; v < p_render_buffers->get_view_count(); v++) {
			ss_effects->generate_gtao(p_render_buffers, rb_data->ss_effects_data.gtao, v, p_normal_buffers[v], p_projections[v], gtao_settings);
		}
		return;
	}

	if (p_render_buffers->has_texture(RB_SCOPE_GTAO, RB_GTAO_DEPTH)) {
		p_render_buffers->clear_context(RB_SCOPE_GTAO);
		rb_data->ss_effects_data.gtao = RendererRD::SSEffects::GTAORenderBuffers();
	}

	RendererRD::SSEffects::SSAOSettings settings;
	settings.radius = environment_get_ssao_radius(p_environment);
	settings.intensity = environment_get_ssao_intensity(p_environment);
	settings.power = environment_get_ssao_power(p_environment);
	settings.detail = environment_get_ssao_detail(p_environment);
	settings.horizon = environment_get_ssao_horizon(p_environment);
	settings.sharpness = environment_get_ssao_sharpness(p_environment);
	settings.full_screen_size = p_render_buffers->get_internal_size();

	ss_effects->ssao_allocate_buffers(p_render_buffers, rb_data->ss_effects_data.ssao, settings);

	for (uint32_t v = 0; v < p_render_buffers->get_view_count(); v++) {
		ss_effects->generate_ssao(p_render_buffers, rb_data->ss_effects_data.ssao, v, p_normal_buffers[v], p_projections[v], settings);
	}
}

float RenderForwardClustered::_get_screen_space_exposure(const RenderDataRD *p_render_data, RID &r_exposure_texture) {
	r_exposure_texture = RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	if (p_render_data == nullptr || p_render_data->render_buffers.is_null() || !is_environment(p_render_data->environment) || GLOBAL_GET_CACHED(bool, "rendering/environment/screen_space_lighting/legacy_last_frame_source")) {
		return 1.0f;
	}
	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	float exposure = environment_get_exposure(p_render_data->environment);
	RID luminance_texture = RSG::camera_attributes->camera_attributes_uses_auto_exposure(p_render_data->camera_attributes) ? luminance->get_current_luminance_buffer(rb) : RID();
	if (luminance_texture.is_valid()) {
		r_exposure_texture = luminance_texture;
		return exposure * RSG::camera_attributes->camera_attributes_get_auto_exposure_scale(p_render_data->camera_attributes);
	}
	return exposure * rb->get_luminance_multiplier();
}

float RenderForwardClustered::_get_display_exposure(const RenderDataRD *p_render_data, RID &r_luminance_texture) {
	r_luminance_texture = RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	if (p_render_data == nullptr || p_render_data->render_buffers.is_null()) {
		return 1.0f;
	}
	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	const RSE::ViewportDebugDraw draw_mode = get_debug_draw_mode();
	float exposure = is_environment(p_render_data->environment) && !_debug_draw_forces_unit_exposure(draw_mode) ? environment_get_exposure(p_render_data->environment) : 1.0f;
	const Size2i target_size = rb->get_target_size();
	const bool can_use_effects = target_size.x >= 8 && target_size.y >= 8 && _debug_draw_can_use_effects(draw_mode);
	RID luminance_texture = can_use_effects && RSG::camera_attributes->camera_attributes_uses_auto_exposure(p_render_data->camera_attributes) ? luminance->get_current_luminance_buffer(rb) : RID();
	if (luminance_texture.is_valid()) {
		r_luminance_texture = luminance_texture;
		return exposure * RSG::camera_attributes->camera_attributes_get_auto_exposure_scale(p_render_data->camera_attributes);
	}
	return exposure * rb->get_luminance_multiplier();
}

void RenderForwardClustered::_process_ssil(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, const RID *p_normal_buffers, const Projection *p_projections, const Transform3D &p_transform, float p_exposure, RID p_exposure_texture) {
	ERR_FAIL_NULL(ss_effects);
	ERR_FAIL_COND(p_render_buffers.is_null());
	ERR_FAIL_COND(p_environment.is_null());

	Ref<RenderBufferDataForwardClustered> rb_data = p_render_buffers->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	ERR_FAIL_COND(rb_data.is_null());

	RENDER_TIMESTAMP("Process SSIL");

	RendererRD::SSEffects::SSILSettings settings;
	settings.radius = environment_get_ssil_radius(p_environment);
	settings.intensity = environment_get_ssil_intensity(p_environment);
	settings.sharpness = environment_get_ssil_sharpness(p_environment);
	settings.normal_rejection = environment_get_ssil_normal_rejection(p_environment);
	settings.exposure = p_exposure;
	settings.exposure_texture = p_exposure_texture;
	settings.full_screen_size = p_render_buffers->get_internal_size();

	ss_effects->ssil_allocate_buffers(p_render_buffers, rb_data->ss_effects_data.ssil, settings);

	Transform3D transform = p_transform;
	transform.set_origin(Vector3(0.0, 0.0, 0.0));
	const bool validate = p_render_buffers->has_texture(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE) && GLOBAL_GET_CACHED(bool, "rendering/environment/screen_space_lighting/temporal_validation");

	for (uint32_t v = 0; v < p_render_buffers->get_view_count(); v++) {
		Projection correction;
		correction.set_depth_correction(true);
		Projection projection = correction * p_projections[v];
		Projection last_frame_projection = rb_data->ss_effects_data.ssil_last_frame_projections[v] * Projection(rb_data->ss_effects_data.ssil_last_frame_transform.affine_inverse()) * Projection(transform) * projection.inverse();
		settings.depth_ndc = Vector2();
		if (validate && !projection.is_orthogonal()) {
			last_frame_projection = rb_data->ss_effects_data.ssil_last_frame_projections[v] * Projection(rb_data->ss_effects_data.ssil_last_frame_camera.affine_inverse()) * Projection(p_transform) * projection.inverse();
			settings.depth_ndc = Vector2(-projection.columns[2][2], projection.columns[3][2]);
		}

		ss_effects->screen_space_indirect_lighting(p_render_buffers, rb_data->ss_effects_data.ssil, v, p_normal_buffers[v], p_projections[v], last_frame_projection, settings);

		rb_data->ss_effects_data.ssil_last_frame_projections[v] = projection;
	}
	rb_data->ss_effects_data.ssil_last_frame_transform = transform;
	rb_data->ss_effects_data.ssil_last_frame_camera = p_transform;
	if (validate) {
		ss_effects->ssil_store_previous_depth(p_render_buffers);
	}
}

static void _advance_view_history(uint32_t p_view_count, const Projection *p_projections, const Transform3D &p_transform, Projection *r_history, const Transform3D &p_last_transform, Projection *r_reprojections, Projection *r_last_projections) {
	for (uint32_t v = 0; v < p_view_count; v++) {
		Projection correction;
		correction.set_depth_correction(true);

		Projection projection = correction * p_projections[v];

		r_reprojections[v] = r_history[v] * Projection(p_last_transform.affine_inverse()) * Projection(p_transform) * projection.inverse();
		r_last_projections[v] = r_history[v];
		r_history[v] = projection;
	}
}

#ifdef MODULE_GARDENCORE_ENABLED
class SSRFallbackFill : public RendererRD::SSEffects::SSRFill {
public:
	RendererRD::DDGI *ddgi = nullptr;
	Ref<RendererRD::DDGI::Volume> volume;
	RendererRD::DDGI::ReflectInputs settings;

	virtual void fill(const RendererRD::SSEffects::SSRFillInputs &p_inputs) override {
		RENDER_TIMESTAMP("SSR Fallback Trace");
		RD::get_singleton()->draw_command_begin_label("SSR Fallback Trace");
		RendererRD::DDGI::ReflectInputs inputs = settings;
		inputs.scene_ubo = p_inputs.scene_ubo;
		inputs.hiz = p_inputs.hiz;
		inputs.normal_roughness = p_inputs.normal_roughness;
		inputs.ray_radiance = p_inputs.ray_radiance;
		inputs.ray_hit = p_inputs.ray_hit;
		inputs.trace_size = p_inputs.trace_size;
		inputs.rays = p_inputs.rays;
		inputs.view_index = p_inputs.view;
		inputs.roughness_limit = MIN(settings.roughness_limit, p_inputs.roughness_cutoff);
		ddgi->trace_reflect(volume, inputs);
		RD::get_singleton()->draw_command_end_label();
	}
};
#endif

void RenderForwardClustered::_process_ssr(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, const RID *p_normal_slices, const Projection *p_projections, const Vector3 *p_eye_offsets, const Transform3D &p_transform, float p_exposure, RID p_exposure_texture, bool p_use_gi) {
	ERR_FAIL_NULL(ss_effects);
	ERR_FAIL_COND(p_render_buffers.is_null());

	Ref<RenderBufferDataForwardClustered> rb_data = p_render_buffers->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	ERR_FAIL_COND(rb_data.is_null());

	RENDER_TIMESTAMP("Process SSR");

	ss_effects->ssr_allocate_buffers(p_render_buffers, rb_data->ss_effects_data.ssr, p_render_buffers->get_base_data_format());

	Projection reprojections[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection last_projections[RendererSceneRender::MAX_RENDER_VIEWS];
	_advance_view_history(p_render_buffers->get_view_count(), p_projections, p_transform, rb_data->ss_effects_data.ssr_last_frame_projections, rb_data->ss_effects_data.ssr_last_frame_transform, reprojections, last_projections);

	RendererRD::SSEffects::SSRTemporalData temporal;
	temporal.prev_projections = last_projections;
	temporal.cur_to_prev = rb_data->ss_effects_data.ssr_last_frame_transform.affine_inverse() * p_transform;
	temporal.frame = uint32_t(RSG::rasterizer->get_frame_number() & 1023);
	temporal.validate_source = GLOBAL_GET_CACHED(bool, "rendering/environment/screen_space_lighting/temporal_validation");
	temporal.history_valid = !p_render_buffers->get_history_discard();
	temporal.write_hit_distance = get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_SSR_HIT_DISTANCE || GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/signal_buffers");
	rb_data->ss_effects_data.ssr_last_frame_transform = p_transform;

#ifdef MODULE_GARDENCORE_ENABLED
	SSRFallbackFill fallback_fill;
	bool rt_fallback = false;
	if (p_use_gi && GLOBAL_GET_CACHED(bool, "rendering/reflections/rt_fallback/enabled") && rb_data->ss_effects_data.ssr.stochastic && p_render_buffers->get_view_count() == 1 && p_render_buffers->has_custom_data(RB_SCOPE_DDGI)) {
		RendererRD::RayScene *ray_scene = RendererRD::RayScene::get_singleton();
		fallback_fill.volume = p_render_buffers->get_custom_data(RB_SCOPE_DDGI);
		rt_fallback = ray_scene && ray_scene->is_ready() && fallback_fill.volume.is_valid() && fallback_fill.volume->ubo.is_valid();
	}
	if (rt_fallback) {
		fallback_fill.ddgi = &ddgi;
		fallback_fill.settings.camera_transform = p_transform;
		fallback_fill.settings.frame = uint32_t(RSG::rasterizer->get_frame_number());
		fallback_fill.settings.roughness_limit = CLAMP(GLOBAL_GET_CACHED(float, "rendering/reflections/rt_fallback/roughness_limit"), 0.0f, 1.0f);
		fallback_fill.settings.max_distance = MAX(GLOBAL_GET_CACHED(float, "rendering/reflections/rt_fallback/max_distance"), 0.0f);
		fallback_fill.settings.max_radiance = MAX(GLOBAL_GET_CACHED(float, "rendering/reflections/rt_fallback/max_radiance"), 0.001f);
		fallback_fill.settings.force = GLOBAL_GET_CACHED(bool, "rendering/reflections/rt_fallback/debug_force");
		ss_effects->ssr_set_fill(&fallback_fill);
	}
#endif

	ss_effects->screen_space_reflection(p_render_buffers, rb_data->ss_effects_data.ssr, p_normal_slices, environment_get_ssr_max_steps(p_environment), environment_get_ssr_fade_in(p_environment), environment_get_ssr_fade_out(p_environment), environment_get_ssr_depth_tolerance(p_environment), p_projections, reprojections, p_eye_offsets, *copy_effects, p_exposure, p_exposure_texture, temporal);

#ifdef MODULE_GARDENCORE_ENABLED
	if (rt_fallback) {
		ss_effects->ssr_set_fill(nullptr);
	}
#endif
}

void RenderForwardClustered::_process_ssgi(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_environment, const RID *p_normal_slices, const Projection *p_projections, const Vector3 *p_eye_offsets, const Transform3D &p_transform, float p_exposure, RID p_exposure_texture) {
	ERR_FAIL_NULL(ss_effects);
	ERR_FAIL_COND(p_render_buffers.is_null());
	ERR_FAIL_COND(p_environment.is_null());

	Ref<RenderBufferDataForwardClustered> rb_data = p_render_buffers->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	ERR_FAIL_COND(rb_data.is_null());

	RENDER_TIMESTAMP("Process SSGI");

	const bool was_traced = rb_data->ss_effects_data.ssil.traced;
	ss_effects->ssgi_allocate_buffers(p_render_buffers, rb_data->ss_effects_data.ssil);

	Projection reprojections[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection last_projections[RendererSceneRender::MAX_RENDER_VIEWS];
	_advance_view_history(p_render_buffers->get_view_count(), p_projections, p_transform, rb_data->ss_effects_data.ssgi_last_frame_projections, rb_data->ss_effects_data.ssgi_last_frame_transform, reprojections, last_projections);

	RendererRD::SSEffects::SSGISettings settings;
	settings.max_distance = environment_get_ssil_radius(p_environment);
	settings.exposure = p_exposure;
	settings.exposure_texture = p_exposure_texture;
	settings.projections = p_projections;
	settings.reprojections = reprojections;
	settings.prev_projections = last_projections;
	settings.eye_offsets = p_eye_offsets;
	settings.cur_to_prev = rb_data->ss_effects_data.ssgi_last_frame_transform.affine_inverse() * p_transform;
	settings.view_to_world = p_transform.basis;
	settings.frame = uint32_t(RSG::rasterizer->get_frame_number() & 1023);
	settings.history_valid = was_traced && rb_data->ss_effects_data.ssgi_history && !p_render_buffers->get_history_discard();
	settings.debug_mode = get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_SSGI_TERMINATION ? 1 : (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_SSGI_CONFIDENCE ? 2 : 0);
	rb_data->ss_effects_data.ssgi_last_frame_transform = p_transform;
	rb_data->ss_effects_data.ssgi_history = settings.debug_mode == 0 && GLOBAL_GET_CACHED(bool, "rendering/environment/ssgi/traced/temporal");

	ss_effects->screen_space_gi(p_render_buffers, rb_data->ss_effects_data.ssil, p_normal_slices, *copy_effects, settings);
}

void RenderForwardClustered::_select_local_contact_shadows(RenderDataRD *p_render_data) {
	const uint32_t max_lights = MAX(0, GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/contact_shadow/max_local_lights"));
	if (max_lights == 0 || p_render_data->lights == nullptr) {
		return;
	}

	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	const bool physical_units = is_using_physical_light_units();
	const Vector3 camera_position = p_render_data->scene_data->cam_transform.origin;

	struct Candidate {
		RID instance;
		float score = 0.0;
		float distance = 0.0;

		bool operator<(const Candidate &p_other) const {
			if (score != p_other.score) {
				return score > p_other.score;
			}
			if (distance != p_other.distance) {
				return distance < p_other.distance;
			}
			return instance.get_id() < p_other.instance.get_id();
		}
	};

	LocalVector<Candidate> candidates;
	for (uint32_t i = 0; i < p_render_data->lights->size(); i++) {
		RID instance = (*p_render_data->lights)[i];
		RID base = light_storage->light_instance_get_base_light(instance);
		const RSE::LightType type = light_storage->light_get_type(base);
		if ((type != RSE::LIGHT_OMNI && type != RSE::LIGHT_SPOT) || !light_storage->light_get_allow_contact_shadows(base)) {
			continue;
		}

		const float distance = camera_position.distance_to(light_storage->light_instance_get_base_transform(instance).origin);
		if (light_storage->light_is_distance_fade_enabled(base) && distance > light_storage->light_get_distance_fade_begin(base) + light_storage->light_get_distance_fade_length(base)) {
			continue;
		}

		float energy = Math::abs(light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY));
		if (physical_units) {
			energy *= light_storage->light_get_param(base, RSE::LIGHT_PARAM_INTENSITY) / (type == RSE::LIGHT_OMNI ? 4.0f * Math::PI : Math::PI);
		}
		if (energy <= 0.0f) {
			continue;
		}

		Candidate candidate;
		candidate.instance = instance;
		candidate.score = energy / MAX(distance * distance, 0.01f);
		candidate.distance = distance;
		candidates.push_back(candidate);
	}

	candidates.sort();
	for (uint32_t i = 0; i < MIN(max_lights, candidates.size()); i++) {
		p_render_data->local_contact_shadows.push_back(candidates[i].instance);
	}
}

void RenderForwardClustered::_process_sscs(Ref<RenderSceneBuffersRD> p_render_buffers, const Projection *p_projections, const Transform3D &p_transform, const LocalVector<int> &p_contact_shadows, const LocalVector<RID> &p_local_contact_shadows, const RenderShadowData *p_render_shadows, const float p_taa_frame_count) {
	ERR_FAIL_NULL(ss_effects);
	ERR_FAIL_COND(p_render_buffers.is_null());

	Ref<RenderBufferDataForwardClustered> rb_data = p_render_buffers->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	ERR_FAIL_COND(rb_data.is_null());

	RENDER_TIMESTAMP("Process SSCS");

	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();

	RendererRD::SSEffects::SSCSSettings settings;
	settings.quality = RSE::ScreenSpaceContactShadowsLength(GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/contact_shadow/shadow_length"));
	settings.surface_thickness = GLOBAL_GET_CACHED(float, "rendering/lights_and_shadows/contact_shadow/surface_thickness");
	settings.ray_confidence = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/contact_shadow/ray_completion_confidence");
	settings.plane_rejection = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/contact_shadow/receiver_plane_rejection");

	Transform3D inverse_transform = p_transform.affine_inverse();

	ss_effects->sscs_allocate_buffers(p_render_buffers, rb_data->ss_effects_data.sscs, p_contact_shadows.size() + p_local_contact_shadows.size());

	for (uint32_t i = 0; i < p_contact_shadows.size(); i++) {
		RID light_instance = p_render_shadows[p_contact_shadows[i]].light;
		RID base = light_storage->light_instance_get_base_light(light_instance);
		if (!light_storage->light_get_allow_contact_shadows(base)) {
			continue;
		}

		Transform3D light_transform = light_storage->light_instance_get_base_transform(light_instance);
		Vector3 light_direction = inverse_transform.basis.xform(light_transform.basis.xform(Vector3(0, 0, 1))).normalized();

		float blur = light_storage->light_get_param(base, RSE::LIGHT_PARAM_CONTACT_SHADOW_BLUR);

		ss_effects->screen_space_contact_shadows(p_render_buffers, rb_data->ss_effects_data.sscs, settings, p_projections, Vector4(light_direction.x, light_direction.y, light_direction.z, 0.0), i, blur, p_taa_frame_count);
	}

	for (uint32_t i = 0; i < p_local_contact_shadows.size(); i++) {
		RID light_instance = p_local_contact_shadows[i];
		RID base = light_storage->light_instance_get_base_light(light_instance);
		Vector3 light_position = inverse_transform.xform(light_storage->light_instance_get_base_transform(light_instance).origin);

		float blur = light_storage->light_get_param(base, RSE::LIGHT_PARAM_CONTACT_SHADOW_BLUR);

		ss_effects->screen_space_contact_shadows(p_render_buffers, rb_data->ss_effects_data.sscs, settings, p_projections, Vector4(light_position.x, light_position.y, light_position.z, 1.0), p_contact_shadows.size() + i, blur, p_taa_frame_count);
	}
}

void RenderForwardClustered::_copy_framebuffer_to_ss_effects(Ref<RenderSceneBuffersRD> p_render_buffers, bool p_use_ssil, bool p_use_ssr) {
	ERR_FAIL_NULL(ss_effects);
	ERR_FAIL_COND(p_render_buffers.is_null());

	ss_effects->copy_internal_texture_to_last_frame(p_render_buffers, *copy_effects);
}

void RenderForwardClustered::_pre_opaque_render(RenderDataRD *p_render_data, bool p_use_ssao, bool p_use_ssil, bool p_use_ssr, bool p_use_sscs, bool p_use_gi, const RID *p_normal_roughness_slices, const RID *p_voxel_gi_buffer_slices, bool p_use_direct_lights) {
	// Render shadows while GI is rendering, due to how barriers are handled, this should happen at the same time
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();

	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	Ref<RenderBufferDataForwardClustered> rb_data;
	if (rb.is_valid() && rb->has_custom_data(RB_SCOPE_FORWARD_CLUSTERED)) {
		// Our forward clustered custom data buffer will only be available when we're rendering our normal view.
		// This will not be available when rendering reflection probes.
		rb_data = rb->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	}

	RENDER_TIMESTAMP("Setup Shadows");

	if (rb.is_valid() && p_use_gi && rb->has_custom_data(RB_SCOPE_SDFGI)) {
		Ref<RendererRD::GI::SDFGI> sdfgi = rb->get_custom_data(RB_SCOPE_SDFGI);
		sdfgi->store_probes();
	}

	Size2i viewport_size = Size2i(1, 1);
	if (rb.is_valid()) {
		viewport_size = rb->get_internal_size();
	}

	p_render_data->cube_shadows.clear();
	p_render_data->shadows.clear();
	p_render_data->directional_shadows.clear();
	p_render_data->contact_shadows.clear();
	p_render_data->local_contact_shadows.clear();

	float lod_distance_multiplier = p_render_data->scene_data->lod_distance_multiplier;
	int spread_shadow = -1;
	{
		for (int i = 0; i < p_render_data->render_shadow_count; i++) {
			if (p_render_data->render_shadows[i].spread_slice >= 0) {
				spread_shadow = i;
				continue;
			}
			RID li = p_render_data->render_shadows[i].light;
			RID base = light_storage->light_instance_get_base_light(li);

			if (light_storage->light_get_type(base) == RSE::LIGHT_DIRECTIONAL) {
				p_render_data->directional_shadows.push_back(i);

				if (rb_data.is_valid() && ss_effects) {
					// Add contact shadows to be processed
					if (p_render_data->render_shadows[i].pass == 0 && light_storage->light_get_allow_contact_shadows(base)) {
						// Contact shadows only need one pass
						p_render_data->contact_shadows.push_back(i);
					}
				}

			} else if (!p_render_data->render_shadows[i].force_dual_paraboloid && light_storage->light_get_type(base) == RSE::LIGHT_OMNI && light_storage->light_omni_get_shadow_mode(base) == RSE::LIGHT_OMNI_SHADOW_CUBE) {
				p_render_data->cube_shadows.push_back(i);
			} else {
				p_render_data->shadows.push_back(i);
			}
		}

		if (p_use_sscs && rb_data.is_valid() && ss_effects) {
			_select_local_contact_shadows(p_render_data);
		}

		if (p_render_data->cube_shadows.size()) {
			RENDER_TIMESTAMP("Render OmniLight Shadows");
			dispatch_cube_shadow_passes(p_render_data, light_storage, scene_state.shadow_cache_override, [&](const RenderShadowData &p_rs, const PagedArray<RenderGeometryInstance *> &p_insts) {
				_render_shadow_pass(p_rs.light, p_render_data->shadow_atlas, p_rs.pass, p_insts, lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, true, true, true, p_render_data->render_info, viewport_size, p_render_data->scene_data->cam_transform, p_render_data->scene_data->visibility_range_scale);
			});
		}

		if (p_render_data->directional_shadows.size()) {
			light_storage->update_directional_shadow_atlas();
			const bool static_atlas_ready = light_storage->prepare_directional_shadow_static_atlas(all_directional_shadows_cached(p_render_data));
			if (!static_atlas_ready) {
				RD::get_singleton()->draw_list_begin(light_storage->direction_shadow_get_fb(), RD::DRAW_CLEAR_DEPTH, Vector<Color>(), 0.0f);
				RD::get_singleton()->draw_list_end();
				light_storage->directional_shadow_get_live_tiles().mark_all();
			}
		}
	}

	// Render GI

	bool render_shadows = p_render_data->directional_shadows.size() || p_render_data->shadows.size();
	bool render_gi = rb.is_valid() && p_use_gi;

#ifdef MODULE_GARDENCORE_ENABLED
	if (render_gi && rb->has_custom_data(RB_SCOPE_SURFELS)) {
		Ref<RendererRD::SurfelGI::SurfelVolume> surfels = rb->get_custom_data(RB_SCOPE_SURFELS);
		surfel_gi.validate(surfels, rb->get_depth_texture(0));
	}
#endif

	if (render_shadows && render_gi) {
		RENDER_TIMESTAMP("Render GI + Render Directional/SpotLight Shadows (Parallel)");
	} else if (render_shadows) {
		RENDER_TIMESTAMP("Render Directional/SpotLight Shadows");
	} else if (render_gi) {
		RENDER_TIMESTAMP("Render GI");
	}

	//prepare shadow rendering
	if (render_shadows) {
		_render_shadow_begin();

		for (uint32_t i = 0; i < p_render_data->directional_shadows.size(); i++) {
			const RenderShadowData &rs = p_render_data->render_shadows[p_render_data->directional_shadows[i]];
			static const PagedArray<RenderGeometryInstance *> no_instances;
			if (_live_shadow_zone_rests(rs)) {
				_render_shadow_pass(rs.light, p_render_data->shadow_atlas, rs.pass, no_instances, lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, false, i == p_render_data->directional_shadows.size() - 1, false, p_render_data->render_info, viewport_size, p_render_data->scene_data->cam_transform, p_render_data->scene_data->visibility_range_scale);
				continue;
			}
			const bool adopts = rs.static_cache_adopt && !rs.static_cache_rebuild && light_storage->ensure_directional_shadow_static_atlas() && light_storage->ensure_directional_shadow_spread_atlas(rs.light);
			if (adopts) {
				scene_state.shadow_cache_override = { RID(), light_storage->directional_shadow_get_spread_texture(), light_storage->directional_shadow_get_static_texture() };
				scene_state.shadow_cache_override.one_zone = true;
				_render_shadow_pass(rs.light, p_render_data->shadow_atlas, rs.pass, no_instances, lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, false, false, false, p_render_data->render_info, viewport_size, p_render_data->scene_data->cam_transform, p_render_data->scene_data->visibility_range_scale);
			}
			scene_state.shadow_cache_override = prepare_directional_shadow_static_overlay(rs, light_storage, [&](const ShadowStaticCacheOverride &p_ov) {
				scene_state.shadow_cache_override = p_ov;
				_render_shadow_pass(rs.light, p_render_data->shadow_atlas, rs.pass, rs.static_instances, lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, false, false, !rs.static_cache_append, p_render_data->render_info, viewport_size, p_render_data->scene_data->cam_transform, p_render_data->scene_data->visibility_range_scale);
			});
			_update_live_shadow_tiles(rs, adopts);
			_render_shadow_pass(rs.light, p_render_data->shadow_atlas, rs.pass, rs.instances, lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, false, i == p_render_data->directional_shadows.size() - 1, false, p_render_data->render_info, viewport_size, p_render_data->scene_data->cam_transform, p_render_data->scene_data->visibility_range_scale);
			scene_state.shadow_cache_override = ShadowStaticCacheOverride();
		}
		if (spread_shadow >= 0 && light_storage->ensure_directional_shadow_spread_atlas(p_render_data->render_shadows[spread_shadow].light)) {
			const RenderShadowData &rs = p_render_data->render_shadows[spread_shadow];
			scene_state.shadow_cache_override.override_fb = light_storage->directional_shadow_get_spread_fb();
			scene_state.shadow_cache_override.transform_pass = RendererSceneRender::MAX_DIRECTIONAL_LIGHT_CASCADES;
			scene_state.shadow_cache_override.one_zone = true;
			_render_shadow_pass(rs.light, p_render_data->shadow_atlas, rs.pass, rs.static_instances, lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, false, false, rs.spread_slice == 0, p_render_data->render_info, viewport_size, p_render_data->scene_data->cam_transform, p_render_data->scene_data->visibility_range_scale);
			scene_state.shadow_cache_override = ShadowStaticCacheOverride();
		}
		dispatch_positional_shadow_passes(p_render_data, light_storage, scene_state.shadow_cache_override, [&](const RenderShadowData &p_rs, const PagedArray<RenderGeometryInstance *> &p_insts, bool p_open, bool p_close, bool p_clear) {
			_render_shadow_pass(p_rs.light, p_render_data->shadow_atlas, p_rs.pass, p_insts, lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, p_open, p_close, p_clear, p_render_data->render_info, viewport_size, p_render_data->scene_data->cam_transform, p_render_data->scene_data->visibility_range_scale);
		});

		_render_shadow_process();
		static const bool shadow_dbg = getenv("GARDEN_SHADOW_DEBUG") != nullptr;
		if (unlikely(shadow_dbg)) {
			static uint32_t dbg_frame = 0;
			if ((dbg_frame++ % 60u) == 0u) {
				uint32_t ds = 0, dd = 0, oc = 0, ps = 0, pd = 0, d_hits = 0, d_rebuilds = 0, p_hits = 0, p_rebuilds = 0;
				for (uint32_t i = 0; i < p_render_data->directional_shadows.size(); i++) {
					const RenderShadowData &rs = p_render_data->render_shadows[p_render_data->directional_shadows[i]];
					ds += rs.static_instances.size();
					dd += rs.instances.size();
					d_hits += rs.static_cache_hit ? 1u : 0u;
					d_rebuilds += rs.static_cache_rebuild ? 1u : 0u;
				}
				for (const int &idx : p_render_data->cube_shadows) {
					const RenderShadowData &rs = p_render_data->render_shadows[idx];
					oc += rs.static_cache_rebuild ? rs.static_instances.size() : rs.instances.size();
				}
				for (uint32_t i = 0; i < p_render_data->shadows.size(); i++) {
					const RenderShadowData &rs = p_render_data->render_shadows[p_render_data->shadows[i]];
					ps += rs.static_instances.size();
					pd += rs.instances.size();
					p_hits += rs.static_cache_hit ? 1u : 0u;
					p_rebuilds += rs.static_cache_rebuild ? 1u : 0u;
				}
				print_line(vformat("[GARDEN_SHADOW_DEBUG] dir(passes=%d hits=%d reb=%d static=%d dyn=%d) cube(passes=%d inst=%d) pos(passes=%d hits=%d reb=%d static=%d dyn=%d)",
						p_render_data->directional_shadows.size(), d_hits, d_rebuilds, ds, dd, p_render_data->cube_shadows.size(), oc, p_render_data->shadows.size(), p_hits, p_rebuilds, ps, pd));
			}
		}
	}

#ifdef MODULE_GARDENCORE_ENABLED
	if (render_gi) {
		RENDER_TIMESTAMP("Render GI");
	}
	if (render_gi && p_normal_roughness_slices && p_normal_roughness_slices[0].is_valid() && rb->has_custom_data(RB_SCOPE_DDGI) && RendererRD::RtgiPass::is_enabled()) {
		RendererRD::RtgiPass::FrameInputs rtgi_inputs;
		rtgi_inputs.depth = rb->get_depth_texture(0);
		rtgi_inputs.normal_roughness = p_normal_roughness_slices[0];
		if (rb_data.is_valid() && rb_data->ss_effects_data.ssgi_history) {
			const StringName ssgi_length_name = rb_data->ss_effects_data.ssil.history_index ? RB_SSR_HISTORY_LENGTH_1 : RB_SSR_HISTORY_LENGTH_0;
			if (rb->has_texture(RB_SCOPE_SSGI, ssgi_length_name)) {
				rtgi_inputs.ssgi_length = rb->get_texture_slice(RB_SCOPE_SSGI, ssgi_length_name, 0, 0);
			}
		}
		rtgi_inputs.projection = p_render_data->scene_data->cam_projection;
		rtgi_inputs.drawn_projection = p_render_data->scene_data->get_cam_projection();
		rtgi_inputs.camera_transform = p_render_data->scene_data->cam_transform;
		rtgi_inputs.frame_index = uint32_t(Engine::get_singleton()->get_frames_drawn());
		rtgi_inputs.epochs = RendererRD::GIEpochs::get_singleton()->snapshot();
		rtgi_inputs.history_cut = rb->get_history_discard();
		rtgi_inputs.physical_units = RendererSceneRenderRD::get_singleton()->is_using_physical_light_units();
		rtgi_inputs.lights = p_render_data->lights;
		RendererRD::RtgiPass::process(rb, ddgi, rtgi_inputs);
	} else if (!get_gi_hold()) {
		RendererRD::RtgiPass::release(rb);
	}
#endif

	if (render_gi) {
		RENDER_TIMESTAMP("Render GI");
		gi.process_gi(rb, p_normal_roughness_slices, p_voxel_gi_buffer_slices, p_render_data->environment, p_render_data->scene_data->view_count, p_render_data->scene_data->view_projection, p_render_data->scene_data->view_eye_offset, p_render_data->scene_data->cam_transform, *p_render_data->voxel_gi_instances);
	}

	if (render_shadows) {
		_render_shadow_end();
	}

	if (rb_data.is_valid() && ss_effects) {
		// Note, in multiview we're allocating buffers for each eye/view we're rendering.
		// This should allow most of the processing to happen in parallel even if we're doing
		// drawcalls per eye/view. It will all sync up at the barrier.

		if ((p_use_ssil || p_use_ssr) && !rb->has_texture(RB_SCOPE_BOUNCE_SOURCE, RB_SOURCE) && !rb->has_texture(RB_SCOPE_REFLECTION_SOURCE, RB_SOURCE)) {
			ss_effects->allocate_last_frame_buffer(rb, p_use_ssil, p_use_ssr);
		}
		RID ss_exposure_texture;
		const float ss_exposure = _get_screen_space_exposure(p_render_data, ss_exposure_texture);

		const bool use_ssgi = p_use_ssil && ss_effects->ssil_traced_available(rb);
		const bool use_gather_ssil = p_use_ssil && !use_ssgi;
		if (!use_ssgi && rb_data->ss_effects_data.ssgi_history) {
			rb_data->ss_effects_data.ssgi_history = false;
		}
		if (p_use_ssao || use_gather_ssil) {
			RENDER_TIMESTAMP("Prepare Depth for SSAO/SSIL");
			// Convert our depth buffer data to linear data in
			if (use_gather_ssil || _ssao_backend(p_render_data->scene_data->view_projection[0]) == 0) {
				for (uint32_t v = 0; v < rb->get_view_count(); v++) {
					ss_effects->downsample_depth(rb, v, p_render_data->scene_data->view_projection[v]);
				}
			}

			if (p_use_ssao) {
				_process_ssao(rb, p_render_data->environment, p_normal_roughness_slices, p_render_data->scene_data->view_projection, p_render_data->scene_data->taa_frame_count);
			}

			if (use_gather_ssil) {
				_process_ssil(rb, p_render_data->environment, p_normal_roughness_slices, p_render_data->scene_data->view_projection, p_render_data->scene_data->cam_transform, ss_exposure, ss_exposure_texture);
			}
		}

		if (use_ssgi) {
			_process_ssgi(rb, p_render_data->environment, p_normal_roughness_slices, p_render_data->scene_data->view_projection, p_render_data->scene_data->view_eye_offset, p_render_data->scene_data->cam_transform, ss_exposure, ss_exposure_texture);
		}

		if (p_use_sscs) {
			_process_sscs(rb, p_render_data->scene_data->view_projection, p_render_data->scene_data->cam_transform, p_render_data->contact_shadows, p_render_data->local_contact_shadows, p_render_data->render_shadows, p_render_data->scene_data->taa_frame_count);
		}

		if (p_use_ssr) {
			_process_ssr(rb, p_render_data->environment, p_normal_roughness_slices, p_render_data->scene_data->view_projection, p_render_data->scene_data->view_eye_offset, p_render_data->scene_data->cam_transform, ss_exposure, ss_exposure_texture, p_use_gi);
		}
	}

	RENDER_TIMESTAMP("Pre Opaque Render");

	if (current_cluster_builder) {
		// Note: when rendering stereoscopic (multiview) we are using our combined frustum projection to create
		// our cluster data. We use reprojection in the shader to adjust for our left/right eye.
		// This only works as we don't filter our cluster by depth buffer.
		// If we ever make this optimization we should make it optional and only use it in mono.
		// What we win by filtering out a few lights, we loose by having to do the work double for stereo.
		current_cluster_builder->begin(p_render_data->scene_data->cam_transform, p_render_data->scene_data->cam_projection, !p_render_data->reflection_probe.is_valid());
	}

	bool using_shadows = true;

	if (p_render_data->reflection_probe.is_valid()) {
		if (!RSG::light_storage->reflection_probe_renders_shadows(light_storage->reflection_probe_instance_get_probe(p_render_data->reflection_probe))) {
			using_shadows = false;
		}
	} else {
		//do not render reflections when rendering a reflection probe
		light_storage->update_reflection_probe_buffer(p_render_data, *p_render_data->reflection_probes, p_render_data->scene_data->cam_transform.affine_inverse(), p_render_data->environment);
	}

	uint32_t directional_light_count = 0;
	uint32_t positional_light_count = 0;
	light_storage->update_light_buffers(p_render_data, *p_render_data->lights, p_render_data->scene_data->cam_transform, p_render_data->shadow_atlas, using_shadows, directional_light_count, positional_light_count, p_render_data->directional_light_soft_shadows);
	texture_storage->update_decal_buffer(*p_render_data->decals, p_render_data->scene_data->cam_transform);

	p_render_data->directional_light_count = directional_light_count;

	if (current_cluster_builder) {
		current_cluster_builder->bake_cluster();
	}

	if (rb_data.is_valid() && !get_gi_hold()) {
		RENDER_TIMESTAMP("Update Volumetric Fog");
		bool directional_shadows = RendererRD::LightStorage::get_singleton()->has_directional_shadows(directional_light_count);
		_update_volumetric_fog(rb, p_render_data->environment, p_render_data->camera_attributes, p_render_data->scene_data->cam_projection, p_render_data->scene_data->cam_transform, p_render_data->scene_data->prev_cam_transform.affine_inverse(), p_render_data->shadow_atlas, directional_light_count, directional_shadows, positional_light_count, p_render_data->voxel_gi_count, *p_render_data->fog_volumes);
	}

	direct_shadow_slots = RID();
	direct_shadow_factors = RID();
	direct_resampled = RID();
	direct_emitter_samples = RID();
#ifdef MODULE_GARDENCORE_ENABLED
	RendererRD::DirectResampler *resampler = RendererRD::DirectResampler::get_singleton();
	if (rb_data.is_valid() && !get_gi_hold() && !(p_use_direct_lights && p_render_data->scene_data->view_count == 1 && p_render_data->cluster_buffer.is_valid())) {
		direct_shadows->release(rb);
		if (resampler) {
			resampler->release(rb);
		}
	} else if (rb_data.is_valid() && !get_gi_hold()) {
		RENDER_TIMESTAMP("Direct Shadows");
		RD::get_singleton()->draw_command_begin_label("Direct Shadows");
		RendererRD::DirectShadows::FrameInput input;
		input.render_buffers = rb;
		input.depth = rb->get_depth_texture(0);
		input.normal_roughness = p_normal_roughness_slices[0];
		input.cluster_buffer = p_render_data->cluster_buffer;
		input.omni_buffer = light_storage->get_omni_light_buffer();
		input.spot_buffer = light_storage->get_spot_light_buffer();
		input.projection = p_render_data->scene_data->get_cam_projection();
		input.jitter = p_render_data->scene_data->taa_jitter;
		input.camera = p_render_data->scene_data->cam_transform;
		input.region_half = ray_scene_get_region(p_render_data->scene_data->cam_transform.origin).size * 0.5;
		input.cluster_size = p_render_data->cluster_size;
		input.cluster_max_elements = p_render_data->cluster_max_elements;
		input.z_far = p_render_data->scene_data->z_far;
		input.frame = RSG::rasterizer->get_frame_number();
		input.table_generation = light_storage->get_direct_lights().get_generation();
		RID record;
		bool direct_trace_label = false;
		if (resampler && resampler->is_enabled() && direct_shadows->prepare_lamps(input, light_storage->get_direct_lights())) {
			RendererRD::DirectResampler::Input resample_input;
			static_cast<RendererRD::DirectFrameView &>(resample_input) = input;
			resample_input.lamp_buffer = direct_shadows->get_lamp_buffer();
			direct_shadows->get_history(rb, input.table_generation, resample_input.history_slots, resample_input.history_factors, resample_input.history_camera, resample_input.history_projection, resample_input.history_jitter, resample_input.history_guide);
			RendererRD::DirectResampler::Output resample_output;
			if (resampler->run(resample_input, resample_output)) {
				input.entries = resample_output.entries;
				input.head_entries = resample_output.head_entries;
				input.tail_samples = resample_output.tail_samples;
				input.tail_visibility = resample_output.tail_visibility;
				input.emitter_samples = resample_output.emitter_samples;
				record = resample_output.record;
				RENDER_TIMESTAMP("Direct Shadows Trace");
				RD::get_singleton()->draw_command_begin_label("Direct Shadows Trace");
				direct_trace_label = true;
			}
		} else if (resampler) {
			resampler->release(rb);
		}
		if (direct_shadows->process(input, light_storage->get_direct_lights())) {
			direct_shadow_slots = direct_shadows->get_slots(rb);
			direct_shadow_factors = direct_shadows->get_factors(rb);
			direct_resampled = input.entries.is_valid() ? record : RID();
			direct_emitter_samples = direct_resampled.is_valid() ? input.emitter_samples : RID();
		}
		if (direct_trace_label) {
			RD::get_singleton()->draw_command_end_label();
		}
		RD::get_singleton()->draw_command_end_label();
	}
#endif
}

bool RenderForwardClustered::_is_sss_below_half_pixel(const GeometryInstanceForwardClustered *p_instance, const RenderDataRD *p_render_data) const {
	const float largest_radius = GLOBAL_GET_CACHED(float, "rendering/environment/subsurface_scattering/largest_radius");
	const RenderSceneDataRD *scene_data = p_render_data->scene_data;
	if (largest_radius <= 0.0f || scene_data->cam_orthogonal || scene_data->view_count > 1 || p_render_data->render_buffers.is_null()) {
		return false;
	}
	const Vector3 forward = -scene_data->cam_transform.basis.get_column(Vector3::AXIS_Z).normalized();
	const AABB &bounds = p_instance->transformed_aabb;
	const real_t nearest_depth = forward.dot(bounds.get_center() - scene_data->cam_transform.origin) - forward.abs().dot(bounds.size) * 0.5;
	const Size2 size = p_render_data->render_buffers->get_internal_size();
	const real_t pixels_at_one_meter = 0.5 * MAX(Math::abs(scene_data->cam_projection.columns[0][0]) * size.x, Math::abs(scene_data->cam_projection.columns[1][1]) * size.y);
	return nearest_depth > 0.0 && 3.0 * largest_radius * pixels_at_one_meter <= 0.5 * nearest_depth;
}

void RenderForwardClustered::_move_skin_to_end(bool p_move_in_motion_list, bool p_only_mark) {
	struct Moved {
		const GeometryInstanceForwardClustered *instance = nullptr;
		AABB box;
		uint32_t priority = 0;
	};
	constexpr real_t box_margin = 0.05;
	static constexpr uint32_t skin_flags = GeometryInstanceSurfaceDataCache::FLAG_USES_SUBSURFACE_SCATTERING | GeometryInstanceSurfaceDataCache::FLAG_USES_SSS_RADIUS | GeometryInstanceSurfaceDataCache::FLAG_USES_TEMPORAL_REACTIVE;
	thread_local LocalVector<GeometryInstanceSurfaceDataCache *> skin;
	thread_local LocalVector<Moved> moved;
	moved.clear();
	uint32_t lowest_priority = UINT32_MAX;
	const auto is_skin = [](const GeometryInstanceSurfaceDataCache *p_surface) {
		return (p_surface->flags & skin_flags) && !(p_surface->color_pass_inclusion_mask & COLOR_PASS_FLAG_TRANSPARENT);
	};
	const auto add_moved = [&](const GeometryInstanceSurfaceDataCache *p_surface) {
		const uint32_t priority = p_surface->sort.priority;
		lowest_priority = MIN(lowest_priority, priority);
		if (!moved.is_empty() && moved[moved.size() - 1].instance == p_surface->owner) {
			moved[moved.size() - 1].priority = MIN(moved[moved.size() - 1].priority, priority);
		} else {
			moved.push_back({ p_surface->owner, p_surface->owner->transformed_aabb.grow(box_margin), priority });
		}
	};
	const auto is_drawn_over_moved = [&](const GeometryInstanceSurfaceDataCache *p_surface) {
		const uint32_t priority = p_surface->sort.priority;
		if (priority <= lowest_priority || (p_surface->color_pass_inclusion_mask & COLOR_PASS_FLAG_TRANSPARENT)) {
			return false;
		}
		const GeometryInstanceForwardClustered *inst = p_surface->owner;
		const bool is_multimesh = inst->data->base_type == RSE::INSTANCE_MULTIMESH;
		for (const Moved &other : moved) {
			if (priority <= other.priority) {
				continue;
			}
			if (other.instance == inst || (inst->data->skeleton.is_valid() && other.instance->data->skeleton == inst->data->skeleton) || (!is_multimesh && other.instance->data->base_type != RSE::INSTANCE_MULTIMESH && other.box.intersects(inst->transformed_aabb))) {
				return true;
			}
		}
		return false;
	};
	const auto move_in_list = [&](RenderListType p_render_list) {
		LocalVector<GeometryInstanceSurfaceDataCache *> &elements = render_list[p_render_list].elements;
		skin.clear();
		uint32_t others = 0;
		for (GeometryInstanceSurfaceDataCache *surf : elements) {
			bool moves = is_skin(surf);
			if (!moves && is_drawn_over_moved(surf)) {
				surf->drawn_with_skin = true;
				surf->ready_with_skin = surf->ready_with_skin || _update_surface_pipelines(surf, global_pipeline_data_compiled);
				moves = surf->ready_with_skin;
				if (moves) {
					add_moved(surf);
				}
			}
			if (moves) {
				skin.push_back(surf);
			} else {
				elements[others++] = surf;
			}
		}
		const uint32_t skin_from = others;
		for (GeometryInstanceSurfaceDataCache *surf : skin) {
			elements[others++] = surf;
		}
		return skin_from;
	};
	for (const GeometryInstanceSurfaceDataCache *surf : render_list[RENDER_LIST_OPAQUE].elements) {
		if (is_skin(surf)) {
			add_moved(surf);
		}
	}
	if (p_only_mark) {
		for (GeometryInstanceSurfaceDataCache *surf : render_list[RENDER_LIST_OPAQUE].elements) {
			if (!is_skin(surf) && is_drawn_over_moved(surf)) {
				surf->drawn_with_skin = true;
				add_moved(surf);
			}
		}
		return;
	}
	scene_state.skin_from = move_in_list(RENDER_LIST_OPAQUE);
	if (p_move_in_motion_list) {
		scene_state.motion_skin_from = move_in_list(RENDER_LIST_MOTION);
	}
}

static bool _get_boxes_on_screen(const Projection &p_projection, real_t p_near, const Transform3D &p_to_view, const LocalVector<AABB> &p_boxes, const uint64_t *p_linked_boxes, Rect2 &r_on_screen) {
	const real_t near_w = p_projection.is_orthogonal() ? 0.0 : MAX(p_near * 0.99, real_t(CMP_EPSILON));
	thread_local LocalVector<Vector3> corners;
	thread_local LocalVector<Vector3> seen;
	thread_local LocalVector<Vector3> hidden;
	corners.clear();
	for (const AABB &box : p_boxes) {
		for (int i = 0; i < 8; i++) {
			const Vector3 corner = p_to_view.xform(box.get_endpoint(i));
			const Vector4 clip = p_projection.xform(Vector4(corner.x, corner.y, corner.z, 1.0));
			corners.push_back(Vector3(clip.x, clip.y, clip.w));
		}
	}
	const uint32_t words = (p_boxes.size() + 63) / 64;
	bool found = false;
	for (uint32_t i = 0; i < p_boxes.size(); i++) {
		seen.clear();
		hidden.clear();
		for (uint32_t j = 0; j < p_boxes.size(); j++) {
			if (i != j && p_linked_boxes != nullptr && !((p_linked_boxes[i * words + j / 64] >> (j % 64)) & 1)) {
				continue;
			}
			for (uint32_t k = j * 8; k < j * 8 + 8; k++) {
				(corners[k].z < near_w ? hidden : seen).push_back(corners[k]);
			}
		}
		Vector2 least(Math::INF, Math::INF);
		Vector2 most(-Math::INF, -Math::INF);
		for (const Vector3 &from : seen) {
			const Vector2 at = Vector2(from.x, from.y) / from.z;
			least = least.min(at);
			most = most.max(at);
			for (const Vector3 &to : hidden) {
				const Vector3 cut = to.lerp(from, (near_w - to.z) / (from.z - to.z));
				const Vector2 cut_at = Vector2(cut.x, cut.y) / near_w;
				least = least.min(cut_at);
				most = most.max(cut_at);
			}
		}
		least = least.maxf(-1.0);
		most = most.minf(1.0);
		if (least.x >= most.x || least.y >= most.y) {
			continue;
		}
		const Rect2 hull(least, most - least);
		r_on_screen = found ? r_on_screen.merge(hull) : hull;
		found = true;
	}
	return found;
}

Rect2i RenderForwardClustered::_get_skin_region(const RenderDataRD *p_render_data, uint32_t p_count) const {
	const RenderSceneDataRD *scene_data = p_render_data->scene_data;
	if (scene_state.opaque_list_restored || scene_data->view_count > 1 || p_render_data->render_buffers->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED || p_render_data->render_region != Rect2i() || !GLOBAL_GET_CACHED(bool, "rendering/environment/subsurface_scattering/only_skin_region")) {
		return Rect2i();
	}
	constexpr real_t least_margin = 0.05;
	constexpr real_t blend_shape_margin = 0.15;
	constexpr real_t large_area = 0.25;
	const Transform3D to_view = scene_data->cam_transform.affine_inverse();
	thread_local LocalVector<AABB> boxes;
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	Rect2 region;
	bool found = false;
	for (uint32_t i = scene_state.skin_from; i < p_count; i++) {
		const GeometryInstanceSurfaceDataCache *surf = render_list[RENDER_LIST_OPAQUE].elements[i];
		const GeometryInstanceForwardClustered *inst = surf->owner;
		const RSE::InstanceType type = inst->data->base_type;
		if ((type != RSE::INSTANCE_MESH && type != RSE::INSTANCE_MULTIMESH) || surf->shader->uses_position || surf->shader->writes_modelview_or_projection || surf->shader->uses_point_size) {
			return Rect2i();
		}
		const bool bends = type == RSE::INSTANCE_MESH && mesh_storage->mesh_get_blend_shape_count(inst->data->base) > 0;
		const bool moves_to_camera = !surf->shader->uses_vertex_time && RendererRD::MaterialStorage::get_singleton()->material_declares_param(surf->material->get_self(), SNAME("depth_offset"));
		const real_t margin = surf->shader->uses_vertex && !moves_to_camera ? DirectionalShadowLiveTiles::VERTEX_REACH : (bends ? blend_shape_margin : least_margin);
		const AABB posed = type == RSE::INSTANCE_MESH ? mesh_storage->mesh_get_aabb(inst->data->base, inst->data->skeleton) : mesh_storage->multimesh_get_aabb(inst->data->base);
		boxes.clear();
		boxes.push_back(inst->transformed_aabb.merge(inst->transform.xform(posed)).grow(margin));
		Rect2 on_screen;
		if (!_get_boxes_on_screen(scene_data->cam_projection, scene_data->z_near, to_view, boxes, nullptr, on_screen) || (found && region.encloses(on_screen))) {
			continue;
		}
		const uint64_t *linked_bones = nullptr;
		if (type == RSE::INSTANCE_MESH && on_screen.get_area() > large_area && mesh_storage->mesh_surface_get_bone_aabbs(inst->data->base, surf->surface_index, inst->data->skeleton, boxes, linked_bones)) {
			const Vector3 scale = inst->transform.basis.get_scale_abs();
			const Vector3 extra = (posed.position - inst->data->aabb.position).max(inst->data->aabb.get_end() - posed.get_end()).maxf(0.0);
			const real_t reach = MAX(extra.x, MAX(extra.y, extra.z)) + margin / MAX(MIN(scale.x, MIN(scale.y, scale.z)), real_t(CMP_EPSILON));
			for (AABB &box : boxes) {
				box.grow_by(reach);
			}
			if (!_get_boxes_on_screen(scene_data->cam_projection, scene_data->z_near, to_view * inst->transform, boxes, linked_bones, on_screen)) {
				continue;
			}
		}
		region = found ? region.merge(on_screen) : on_screen;
		found = true;
	}
	const Size2i size = p_render_data->render_buffers->get_internal_size();
	if (!found) {
		return Rect2i(Point2i(), Size2i(8, 8).min(size));
	}
	if (scene_data->flip_y) {
		region.position.y = -region.get_end().y;
	}
	const Point2i from = Point2i((region.position * 0.5 + Vector2(0.5, 0.5)) * Vector2(size) - Vector2(4.0, 4.0)).maxi(0) / 8 * 8;
	const Point2i to = ((Point2i((region.get_end() * 0.5 + Vector2(0.5, 0.5)) * Vector2(size) + Vector2(5.0, 5.0)) + Point2i(7, 7)) / 8 * 8).min(size);
	const Rect2i pixels(from, to - from);
	return pixels.get_area() * 4 > size.x * size.y * 3 ? Rect2i() : pixels;
}

bool RenderForwardClustered::_process_sss(Ref<RenderSceneBuffersRD> p_render_buffers, const Projection &p_camera, uint32_t p_taa_frame, bool p_sss_radius_written, const Rect2i &p_region, bool p_skin_drawn_apart) {
	ERR_FAIL_COND_V(p_render_buffers.is_null(), false);

	Size2i internal_size = p_render_buffers->get_internal_size();
	bool can_use_effects = internal_size.x >= 8 && internal_size.y >= 8;

	if (!can_use_effects) {
		//just copy
		return false;
	}

	p_render_buffers->allocate_blur_textures();

	Ref<RenderBufferDataForwardClustered> rb_data = p_render_buffers->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	ERR_FAIL_COND_V(rb_data.is_null(), false);
	const bool add_specular = p_skin_drawn_apart && p_render_buffers->get_view_count() == 1 && p_render_buffers->get_msaa_3d() == RSE::VIEWPORT_MSAA_DISABLED && GLOBAL_GET_CACHED(bool, "rendering/environment/subsurface_scattering/only_touched_tiles") && GLOBAL_GET_CACHED(bool, "rendering/environment/subsurface_scattering/add_specular_in_tiles");
	for (uint32_t v = 0; v < p_render_buffers->get_view_count(); v++) {
		RID internal_texture = p_render_buffers->get_internal_texture(v);
		RID depth_texture = p_render_buffers->get_depth_texture(v);
		ss_effects->sub_surface_scattering(p_render_buffers, internal_texture, depth_texture, p_sss_radius_written ? rb_data->get_sss_radius(v) : RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK), p_camera, internal_size, p_taa_frame, p_region, add_specular ? rb_data->get_specular() : RID());
	}
	return add_specular;
}

void RenderForwardClustered::_render_scene(RenderDataRD *p_render_data, const Color &p_default_bg_color) {
	static const uint64_t garden_rfc_stall_usec = []() -> uint64_t {
		String env = OS::get_singleton() ? OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS") : String();
		return env.to_float() > 0.0 ? MIN(5000, uint64_t(env.to_float() * 1000.0)) : 0;
	}();
	static const bool garden_rcpu_split = []() -> bool {
		String env = OS::get_singleton() ? OS::get_singleton()->get_environment("OPENCW_RCPU_SPLIT") : String();
		return env == "1" || env == "true" || env == "on";
	}();
	const bool grfc_time = (garden_rfc_stall_usec > 0) || garden_rcpu_split;
	const uint64_t grfc_t0 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
	fill_times = FillTimes();
	fill_times.enabled = grfc_time;
	uint64_t grfc_t_list = 0, grfc_t_sort = 0;
	uint64_t grfc_t_vbd0 = 0, grfc_t_vbd1 = 0, grfc_t_vbr0 = 0, grfc_t_vbr1 = 0, grfc_t_op1 = 0, grfc_t_alpha0 = 0, grfc_t_alpha1 = 0;
	scene_state.used_uniform_buffer_count = 0;
	scene_state.transparent_ssr = false;

	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();

	ERR_FAIL_NULL(p_render_data);

	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	ERR_FAIL_COND(rb.is_null());
	Ref<RenderBufferDataForwardClustered> rb_data;
	if (rb->has_custom_data(RB_SCOPE_FORWARD_CLUSTERED)) {
		// Our forward clustered custom data buffer will only be available when we're rendering our normal view.
		// This will not be available when rendering reflection probes.
		rb_data = rb->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	}
	taa->begin_frame(rb);
	bool is_reflection_probe = p_render_data->reflection_probe.is_valid();
	const int leave_out_when = GLOBAL_GET_CACHED(int, "rendering/limits/forward_renderer/leave_out_unready_surfaces");
	const bool leave_out_unready = !is_reflection_probe && (leave_out_when == LEAVE_OUT_ALWAYS || (leave_out_when == LEAVE_OUT_BEHIND_LOADING_SCREEN && covered_by_loading_screen));
	bool is_multiview = rb->get_view_count() > 1;

	static const int texture_multisamples[RSE::VIEWPORT_MSAA_MAX] = { 1, 2, 4, 8 };

	//first of all, make a new render pass
	//fill up ubo

	RENDER_TIMESTAMP("Prepare 3D Scene");

	// get info about our rendering effects
	bool ce_needs_motion_vectors = _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_NEEDS_MOTION_VECTORS);
	bool ce_needs_normal_roughness = _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_NEEDS_ROUGHNESS);
	bool ce_needs_separate_specular = _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_NEEDS_SEPARATE_SPECULAR);

	// sdfgi first
	_update_sdfgi(p_render_data);

	// assign render indices to voxel_gi_instances
	for (uint32_t i = 0; i < (uint32_t)p_render_data->voxel_gi_instances->size(); i++) {
		RID voxel_gi_instance = (*p_render_data->voxel_gi_instances)[i];
		gi.voxel_gi_instance_set_render_index(voxel_gi_instance, i);
	}

	// obtain cluster builder
	if (light_storage->owns_reflection_probe_instance(p_render_data->reflection_probe)) {
		current_cluster_builder = light_storage->reflection_probe_instance_get_cluster_builder(p_render_data->reflection_probe, &cluster_builder_shared);

		if (p_render_data->camera_attributes.is_valid()) {
			light_storage->reflection_probe_set_baked_exposure(light_storage->reflection_probe_instance_get_probe(p_render_data->reflection_probe), RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes));
		}
	} else if (rb_data.is_valid()) {
		current_cluster_builder = rb_data->cluster_builder;

		p_render_data->voxel_gi_count = 0;

		if (rb->has_custom_data(RB_SCOPE_SDFGI)) {
			Ref<RendererRD::GI::SDFGI> sdfgi = rb->get_custom_data(RB_SCOPE_SDFGI);
			if (sdfgi.is_valid()) {
				sdfgi->update_cascades();
				sdfgi->pre_process_gi(p_render_data->scene_data->cam_transform, p_render_data);
				sdfgi->update_light();
			}
		}

		gi.setup_voxel_gi_instances(p_render_data, p_render_data->render_buffers, p_render_data->scene_data->cam_transform, *p_render_data->voxel_gi_instances, p_render_data->voxel_gi_count);
	} else {
		ERR_PRINT("No render buffer nor reflection atlas, bug"); // Should never happen!
		current_cluster_builder = nullptr;
		return; // No point in continuing, we'll just crash.
	}

	ERR_FAIL_NULL(current_cluster_builder);

	p_render_data->cluster_buffer = current_cluster_builder->get_cluster_buffer();
	p_render_data->cluster_size = current_cluster_builder->get_cluster_size();
	p_render_data->cluster_max_elements = current_cluster_builder->get_max_cluster_elements();

	_update_vrs(rb);

	RENDER_TIMESTAMP("Setup 3D Scene");

	bool using_debug_mvs = get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_MOTION_VECTORS;
	bool using_taa = rb->get_use_taa();

	enum {
		SCALE_NONE,
		SCALE_FSR2,
		SCALE_MFX,
	} scale_type = SCALE_NONE;

	switch (rb->get_scaling_3d_mode()) {
		case RSE::VIEWPORT_SCALING_3D_MODE_FSR2:
			scale_type = SCALE_FSR2;
			break;
		case RSE::VIEWPORT_SCALING_3D_MODE_METALFX_TEMPORAL:
#ifdef METAL_MFXTEMPORAL_ENABLED
			scale_type = SCALE_MFX;
#else
			scale_type = SCALE_NONE;
#endif
			break;
		default:
			break;
	}

	bool using_upscaling = scale_type != SCALE_NONE;

	const bool using_pt_signals_mv = !is_reflection_probe && GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/signal_buffers");
	bool motion_vectors_required = using_debug_mvs || ce_needs_motion_vectors || (!is_reflection_probe && (using_taa || using_upscaling)) || using_pt_signals_mv;

	//p_render_data->scene_data->subsurface_scatter_width = subsurface_scatter_size;
	p_render_data->scene_data->calculate_motion_vectors = motion_vectors_required;
	p_render_data->scene_data->directional_light_count = 0;
	p_render_data->scene_data->opaque_prepass_threshold = 0.99f;

	Size2i screen_size;
	RID color_framebuffer;
	RID color_only_framebuffer;
	RID depth_framebuffer;
	RendererRD::MaterialStorage::Samplers samplers;

	PassMode depth_pass_mode = PASS_MODE_DEPTH;
	uint32_t color_pass_flags = 0;
	Vector<Color> depth_pass_clear;
	bool using_separate_specular = false;
	bool using_ssao = !is_reflection_probe && p_render_data->environment.is_valid() && environment_get_ssao_enabled(p_render_data->environment);
	bool using_ssr = false;
	bool using_sscs = false;
	bool using_sdfgi = false;
	bool using_voxelgi = false;
	bool using_ddgi = false;
#ifdef MODULE_GARDENCORE_ENABLED
	const bool using_direct_lights = !is_reflection_probe && rb_data.is_valid() && get_debug_draw_mode() != RSE::VIEWPORT_DEBUG_DRAW_UNSHADED && !get_gi_hold() && GLOBAL_GET_CACHED(bool, "rendering/global_illumination/direct/enabled") && RendererRD::RayScene::is_needed();
#else
	const bool using_direct_lights = false;
#endif
	bool reverse_cull = p_render_data->scene_data->cam_transform.basis.determinant() < 0;
	bool using_ssil = !is_reflection_probe && p_render_data->environment.is_valid() && environment_get_ssil_enabled(p_render_data->environment);
	bool using_bounce_source = false;
	bool using_reflection_source = false;
	const bool motion_from_depth = rb_data.is_valid() && !is_reflection_probe && motion_vectors_required && !using_upscaling && _clusters_want_motion_from_depth(rb);
	const bool using_motion_pass = rb_data.is_valid() && (using_upscaling || motion_from_depth);
	scene_state.motion_from_depth = motion_from_depth;

	if (is_reflection_probe) {
		uint32_t resolution = light_storage->reflection_probe_instance_get_resolution(p_render_data->reflection_probe);
		screen_size.x = resolution;
		screen_size.y = resolution;

		color_framebuffer = light_storage->reflection_probe_instance_get_framebuffer(p_render_data->reflection_probe, p_render_data->reflection_probe_pass);
		color_only_framebuffer = color_framebuffer;
		depth_framebuffer = light_storage->reflection_probe_instance_get_depth_framebuffer(p_render_data->reflection_probe, p_render_data->reflection_probe_pass);

		if (light_storage->reflection_probe_is_interior(light_storage->reflection_probe_instance_get_probe(p_render_data->reflection_probe))) {
			p_render_data->environment = RID(); //no environment on interiors
		}

		reverse_cull = true; // for some reason our views are inverted
		samplers = RendererRD::MaterialStorage::get_singleton()->samplers_rd_get_default();

		// Indicate pipelines for reflection probes are required.
		global_pipeline_data_required.use_reflection_probes = true;
	} else {
		screen_size = rb->get_internal_size();

		if (p_render_data->scene_data->calculate_motion_vectors) {
			color_pass_flags |= COLOR_PASS_FLAG_MOTION_VECTORS;
			scene_shader.enable_advanced_shader_group();

			// Indicate pipelines for motion vectors are required.
			global_pipeline_data_required.use_motion_vectors = true;
		}
		if (!p_render_data->scene_data->calculate_motion_vectors || using_motion_pass) {
			global_pipeline_data_required.use_color_without_motion = true;
		}

		if (p_render_data->voxel_gi_instances->size() > 0 && !get_gi_hold()) {
			using_voxelgi = true;
		}

		if (p_render_data->environment.is_valid()) {
			if (environment_get_sdfgi_enabled(p_render_data->environment) && get_debug_draw_mode() != RSE::VIEWPORT_DEBUG_DRAW_UNSHADED && !get_gi_hold()) {
				using_sdfgi = true;
			}
#ifdef MODULE_GARDENCORE_ENABLED
			if (rb->has_custom_data(RB_SCOPE_DDGI) && get_debug_draw_mode() != RSE::VIEWPORT_DEBUG_DRAW_UNSHADED && !get_gi_hold()) {
				using_ddgi = true;
			}
#endif
			if (environment_get_ssr_enabled(p_render_data->environment)) {
				if (!p_render_data->transparent_bg) {
					using_ssr = true;
				} else {
					WARN_PRINT_ONCE("Screen-space reflections are not supported in viewports with a transparent background. Disabling SSR in transparent viewport.");
				}
			}
		}

		if (GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/contact_shadow/enabled")) {
			using_sscs = true;
		}

		if (p_render_data->scene_data->view_count > 1) {
			color_pass_flags |= COLOR_PASS_FLAG_MULTIVIEW;
			// Try enabling here in case is_xr_enabled() returns false.
			scene_shader.shader.enable_group(SceneShaderForwardClustered::SHADER_GROUP_MULTIVIEW);

			// Indicate pipelines for multiview are required.
			global_pipeline_data_required.use_multiview = true;
		}

		const bool use_lighting_sources = ss_effects && !GLOBAL_GET_CACHED(bool, "rendering/environment/screen_space_lighting/legacy_last_frame_source") && rb->get_msaa_3d() == RSE::VIEWPORT_MSAA_DISABLED;
		using_bounce_source = use_lighting_sources && using_ssil;
		using_reflection_source = use_lighting_sources && using_ssr;
		if (ss_effects) {
			ss_effects->allocate_lighting_sources(rb, using_bounce_source, using_reflection_source);
		}
		if (using_bounce_source || using_reflection_source) {
			color_pass_flags |= (using_bounce_source ? COLOR_PASS_FLAG_BOUNCE_SOURCE : 0) | (using_reflection_source ? COLOR_PASS_FLAG_REFLECTION_SOURCE : 0);
			scene_shader.enable_lighting_sources_shader_group(using_bounce_source, using_reflection_source, p_render_data->scene_data->view_count > 1);
			const uint32_t source_combo = (using_bounce_source ? 1 : 0) | (using_reflection_source ? 2 : 0);
			global_pipeline_data_required.used_source_combos |= 1u << (source_combo - 1 + (p_render_data->scene_data->view_count > 1 ? 3 : 0));
		}

		color_framebuffer = rb_data->get_color_pass_fb(color_pass_flags);
		color_only_framebuffer = rb_data->get_color_only_fb();
		samplers = rb->get_samplers();
	}

	p_render_data->scene_data->emissive_exposure_normalization = -1.0;

	RD::get_singleton()->draw_command_begin_label("Render Setup");

	_setup_lightmaps(p_render_data, *p_render_data->lightmaps, p_render_data->scene_data->cam_transform);
	_setup_voxelgis(*p_render_data->voxel_gi_instances);
	uint32_t depth_prepass_uniform_buffer_index = _setup_environment(p_render_data, is_reflection_probe, screen_size, screen_size, p_default_bg_color, false);

	// May have changed due to the above (light buffer enlarged, as an example).
	_update_render_base_uniform_set();

	const uint64_t grfc_t1 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
	blends_fades = dithered_instance_fade && rb_data.is_valid() && !is_reflection_probe && !(color_pass_flags & (COLOR_PASS_FLAG_MOTION_VECTORS | COLOR_PASS_FLAG_MULTIVIEW)) && !p_render_data->transparent_bg && rb->get_msaa_3d() == RSE::VIEWPORT_MSAA_DISABLED && !rb->has_texture(RB_SCOPE_VRS, RB_TEXTURE) && rb->get_base_data_format() == RD::DATA_FORMAT_R16G16B16A16_SFLOAT && GLOBAL_GET_CACHED(bool, "rendering/visibility/blended_instance_fade");
	const RID fade_layer_framebuffer = blends_fades ? rb_data->get_fade_layer_fb() : RID();
	const uint32_t cluster_motion_flags = using_motion_pass ? COLOR_PASS_FLAG_MOTION_VECTORS : 0;
	_begin_cluster_draw(p_render_data, is_reflection_probe ? nullptr : rb_data.ptr(), color_pass_flags & ~cluster_motion_flags);
	_fill_render_list(RENDER_LIST_OPAQUE, p_render_data, PASS_MODE_COLOR, using_sdfgi, using_sdfgi || using_voxelgi || using_ddgi, using_motion_pass);
	grfc_t_list = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
	const bool merge_across_depth = GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/merge_draws_across_depth");
	if (GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/sort_from_last_order")) {
		render_list[RENDER_LIST_OPAQUE].sort_by_key_from_last_order(merge_across_depth);
	} else {
		render_list[RENDER_LIST_OPAQUE].sort_by_key(merge_across_depth);
	}
	scene_state.skin_from = UINT32_MAX;
	const RSE::EnvironmentBG background = is_environment(p_render_data->environment) ? environment_get_background(p_render_data->environment) : RSE::ENV_BG_CLEAR_COLOR;
	const bool can_draw_skin_apart = (!_has_cluster_surfaces() || cluster_draw.mode == CLUSTERS_RESOLVE) && background != RSE::ENV_BG_KEEP && background != RSE::ENV_BG_CANVAS && ss_effects && ss_effects->sss_get_quality() != RSE::SUB_SURFACE_SCATTERING_QUALITY_DISABLED && rb_data.is_valid() && !is_reflection_probe && !scene_state.used_opaque_stencil && !using_upscaling && (!motion_from_depth || scene_shader.depth_prepass_enabled) && !ce_needs_separate_specular && !p_render_data->transparent_bg && !(color_pass_flags & (COLOR_PASS_FLAG_BOUNCE_SOURCE | COLOR_PASS_FLAG_REFLECTION_SOURCE)) && GLOBAL_GET_CACHED(bool, "rendering/environment/subsurface_scattering/draw_skin_apart");
	render_list[RENDER_LIST_MOTION].sort_by_key(merge_across_depth);
	scene_state.motion_skin_from = UINT32_MAX;
	scene_state.opaque_list_restored = false;
	if (scene_state.used_sss && can_draw_skin_apart) {
		_move_skin_to_end(true, _is_variant_wait_running(rb_data->separate_specular_wait));
	}
	render_list[RENDER_LIST_FADE].sort_by_key(merge_across_depth);
	render_list[RENDER_LIST_ALPHA].sort_by_reverse_depth_and_priority();
	grfc_t_sort = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;

	int *render_info = p_render_data->render_info ? p_render_data->render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_VISIBLE] : (int *)nullptr;
	struct InstanceWriteGuard {
		~InstanceWriteGuard() { RD::get_singleton()->buffer_write_tasks_wait(); }
	} instance_write_guard;
	_list_lamp_bounds(p_render_data);
	_fill_instance_data(RENDER_LIST_OPAQUE, render_info);
	const bool prepare_lists = !is_reflection_probe && rb_data.is_valid() && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/prepare_lists_on_worker");
	struct PreparedListsGuard {
		RenderForwardClustered *renderer = nullptr;
		~PreparedListsGuard() {
			if (renderer) {
				renderer->_finish_prepared_lists(true);
			}
		}
	} prepared_lists_guard;
	_fill_instance_data(RENDER_LIST_ALPHA, render_info);
	if (prepare_lists) {
		prepared_lists_guard.renderer = this;
		_start_prepared_lists();
	}
	_fill_instance_data(RENDER_LIST_MOTION, render_info);
	_fill_instance_data(RENDER_LIST_FADE, render_info);
	const uint64_t grfc_t2 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
	const FillTimes fill_before_shadows = fill_times;
	fill_times = FillTimes();
	fill_times.enabled = grfc_time;

	RD::get_singleton()->draw_command_end_label();

#ifdef MODULE_GARDENCORE_ENABLED
	const bool using_pt_signals = !is_reflection_probe && GLOBAL_GET_CACHED(bool, "rendering/global_illumination/path_tracing/signal_buffers");
#else
	const bool using_pt_signals = false;
#endif
	if (!is_reflection_probe) {
#ifdef MODULE_GARDENCORE_ENABLED
		const bool can_use_pt_gbuffer = using_pt_signals && !using_voxelgi && rb->get_msaa_3d() == RSE::VIEWPORT_MSAA_DISABLED && rb->get_view_count() == 1 && rb_data->pt_signals.sync_buffers(rb->get_internal_size());
#else
		const bool can_use_pt_gbuffer = false;
#endif
		if (using_voxelgi) {
			depth_pass_mode = PASS_MODE_DEPTH_NORMAL_ROUGHNESS_VOXEL_GI;
		} else if (can_use_pt_gbuffer) {
			depth_pass_mode = PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS;
		} else if (p_render_data->environment.is_valid()) {
			if (using_ssr ||
					using_pt_signals ||
					using_sdfgi ||
					using_ddgi ||
					using_direct_lights ||
					(environment_get_ssao_enabled(p_render_data->environment) && _ssao_needs_normals(p_render_data->scene_data->view_projection[0])) ||
					using_ssil ||
					using_sscs ||
					ce_needs_normal_roughness ||
					get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_NORMAL_BUFFER ||
					scene_state.used_normal_texture) {
				depth_pass_mode = PASS_MODE_DEPTH_NORMAL_ROUGHNESS;
			}
		} else if (using_pt_signals || using_direct_lights || get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_NORMAL_BUFFER || scene_state.used_normal_texture) {
			depth_pass_mode = PASS_MODE_DEPTH_NORMAL_ROUGHNESS;
		}

		switch (depth_pass_mode) {
			case PASS_MODE_DEPTH: {
				depth_framebuffer = rb_data->get_depth_fb();
			} break;
			case PASS_MODE_DEPTH_NORMAL_ROUGHNESS: {
				depth_framebuffer = rb_data->get_depth_fb(RenderBufferDataForwardClustered::DEPTH_FB_ROUGHNESS);
				depth_pass_clear.push_back(Color(0, 0, 0, 0));
			} break;
			case PASS_MODE_DEPTH_NORMAL_ROUGHNESS_VOXEL_GI: {
				depth_framebuffer = rb_data->get_depth_fb(RenderBufferDataForwardClustered::DEPTH_FB_ROUGHNESS_VOXELGI);
				depth_pass_clear.push_back(Color(0, 0, 0, 0));
				depth_pass_clear.push_back(Color(0, 0, 0, 0));
			} break;
			case PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS: {
				depth_framebuffer = rb_data->get_depth_fb(RenderBufferDataForwardClustered::DEPTH_FB_ROUGHNESS_PT_SIGNALS);
				depth_pass_clear.push_back(Color(0, 0, 0, 0));
				depth_pass_clear.push_back(Color(0, 0, 0, 0));
				depth_pass_clear.push_back(Color(0, 0, 0, 0));
			} break;
			default: {
			};
		}
	}

	bool using_sss = rb_data.is_valid() && !is_reflection_probe && scene_state.used_sss && ss_effects->sss_get_quality() != RSE::SUB_SURFACE_SCATTERING_QUALITY_DISABLED;

	if (using_sss && p_render_data->transparent_bg) {
		WARN_PRINT_ONCE("Sub-surface scattering is not supported in viewports with a transparent background. Disabling SSS in transparent viewport.");
		using_sss = false;
	}
	if (using_sss && !using_separate_specular && !ce_needs_separate_specular) {
		global_pipeline_data_required.use_separate_specular = true;
		if (!can_draw_skin_apart) {
			global_pipeline_data_required.use_separate_specular_for_all = true;
			if (!rb_data->separate_specular_wait.covers_all_surfaces) {
				rb_data->separate_specular_wait = RenderBufferDataForwardClustered::VariantWait();
				rb_data->separate_specular_wait.covers_all_surfaces = true;
			}
		}
		using_sss = _are_opaque_variants_ready(rb_data->separate_specular_wait, global_pipeline_data_compiled.use_separate_specular && (can_draw_skin_apart || global_pipeline_data_compiled.use_separate_specular_for_all), "separate specular");
		if (can_draw_skin_apart) {
			using_sss = using_sss && scene_state.skin_from < render_list[RENDER_LIST_OPAQUE].elements.size();
		}
	}

	bool sss_radius_ready = false;
	if (scene_state.used_sss_radius && !using_separate_specular && rb_data.is_valid() && !is_reflection_probe && !p_render_data->transparent_bg && ss_effects->sss_get_quality() != RSE::SUB_SURFACE_SCATTERING_QUALITY_DISABLED) {
		scene_shader.enable_sss_radius_shader_group(p_render_data->scene_data->view_count > 1);
		global_pipeline_data_required.use_sss_radius = true;
		sss_radius_ready = _are_opaque_variants_ready(rb_data->sss_radius_wait, global_pipeline_data_compiled.use_sss_radius, "sss radius");
	}

	if ((using_sss || ce_needs_separate_specular) && !using_separate_specular) {
		using_separate_specular = true;
		color_pass_flags |= COLOR_PASS_FLAG_SEPARATE_SPECULAR;
		if (using_sss && sss_radius_ready) {
			color_pass_flags |= COLOR_PASS_FLAG_SSS_RADIUS;
		}
		color_framebuffer = rb_data->get_color_pass_fb(color_pass_flags);
		if (!can_draw_skin_apart) {
			global_pipeline_data_required.use_separate_specular_for_all = true;
		}
	}

	// Ensure this is allocated so we don't get a stutter the first time an object with SSS appears on screen.
	if (global_surface_data.sss_used && !is_reflection_probe) {
		rb_data->ensure_specular();
	}

	if (global_surface_data.normal_texture_used && !is_reflection_probe) {
		rb_data->ensure_normal_roughness_texture();
	}

	if (using_sss || using_separate_specular || scene_state.used_lightmap || scene_state.lightmaps_used > 0 || using_voxelgi || global_surface_data.sss_used || depth_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS) {
		scene_shader.enable_advanced_shader_group(p_render_data->scene_data->view_count > 1);
	}

	// Update the global pipeline requirements with all the features found to be in use in this scene.
	if (depth_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS || global_surface_data.normal_texture_used) {
		global_pipeline_data_required.use_normal_and_roughness = true;
	}

	if (scene_state.used_lightmap || scene_state.lightmaps_used > 0) {
		global_pipeline_data_required.use_lightmaps = true;
	}

	if (using_voxelgi) {
		global_pipeline_data_required.use_voxelgi = true;
	}

	if (depth_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS) {
		global_pipeline_data_required.use_pt_signals = true;
	}

	if (using_separate_specular || global_surface_data.sss_used) {
		global_pipeline_data_required.use_separate_specular = true;
	}
	if (!is_reflection_probe && first_view_msec == 0) {
		first_view_msec = OS::get_singleton()->get_ticks_msec();
	}

	// Update the compiled pipelines if any of the requirements have changed.
	_update_dirty_geometry_pipelines();

	RID radiance_texture;
	bool draw_sky = false;
	bool draw_sky_fog_only = false;
	// We invert luminance_multiplier for sky so that we can combine it with exposure value.
	float sky_luminance_multiplier = 1.0 / rb->get_luminance_multiplier();
	float sky_brightness_multiplier = 1.0;

	Color clear_color;
	bool load_color = false;

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_OVERDRAW) {
		clear_color = Color(0, 0, 0, 1); //in overdraw mode, BG should always be black
	} else if (is_environment(p_render_data->environment)) {
		RSE::EnvironmentBG bg_mode = environment_get_background(p_render_data->environment);
		float bg_energy_multiplier = environment_get_bg_energy_multiplier(p_render_data->environment);
		bg_energy_multiplier *= environment_get_bg_intensity(p_render_data->environment);
		RSE::EnvironmentReflectionSource reflection_source = environment_get_reflection_source(p_render_data->environment);

		if (p_render_data->camera_attributes.is_valid()) {
			bg_energy_multiplier *= RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes);
		}

		switch (bg_mode) {
			case RSE::ENV_BG_CLEAR_COLOR:
			case RSE::ENV_BG_COLOR: {
				clear_color = bg_mode == RSE::ENV_BG_CLEAR_COLOR ? p_default_bg_color : environment_get_bg_color(p_render_data->environment);

				if (!p_render_data->transparent_bg && ((rb->has_custom_data(RB_SCOPE_FOG) && !get_gi_hold()) || environment_get_fog_enabled(p_render_data->environment))) {
					draw_sky_fog_only = true;
					RendererRD::MaterialStorage::get_singleton()->material_set_param(sky.sky_scene_state.fog_material, "clear_color", Variant(clear_color));
				}

				clear_color = clear_color.srgb_to_linear();
				clear_color.r *= bg_energy_multiplier;
				clear_color.g *= bg_energy_multiplier;
				clear_color.b *= bg_energy_multiplier;
			} break;
			case RSE::ENV_BG_SKY: {
				draw_sky = !p_render_data->transparent_bg;
			} break;
			case RSE::ENV_BG_CANVAS: {
				if (!is_reflection_probe) {
					RID texture = RendererRD::TextureStorage::get_singleton()->render_target_get_rd_texture(rb->get_render_target());
					bool convert_to_linear = !RendererRD::TextureStorage::get_singleton()->render_target_is_using_hdr(rb->get_render_target());
					copy_effects->copy_to_fb_rect(texture, color_only_framebuffer, Rect2i(), false, false, false, false, RID(), false, false, convert_to_linear);
				}
				load_color = true;
			} break;
			case RSE::ENV_BG_KEEP: {
				load_color = true;
			} break;
			case RSE::ENV_BG_CAMERA_FEED: {
			} break;
			default: {
			}
		}

		// setup sky if used for ambient, reflections, or background
		if (draw_sky || draw_sky_fog_only || (reflection_source == RSE::ENV_REFLECTION_SOURCE_BG && bg_mode == RSE::ENV_BG_SKY) || reflection_source == RSE::ENV_REFLECTION_SOURCE_SKY || environment_get_ambient_source(p_render_data->environment) == RSE::ENV_AMBIENT_SOURCE_SKY) {
			RENDER_TIMESTAMP("Setup Sky");
			RD::get_singleton()->draw_command_begin_label("Setup Sky");

			// Setup our sky render information for this frame/viewport
			sky.setup_sky(p_render_data, screen_size);

			sky_brightness_multiplier *= bg_energy_multiplier;

			RID sky_rid = environment_get_sky(p_render_data->environment);
			if (sky_rid.is_valid()) {
				sky.update_radiance_buffers(rb, p_render_data->environment, p_render_data->scene_data->cam_transform.origin, time, sky_luminance_multiplier, sky_brightness_multiplier);
				radiance_texture = sky.sky_get_radiance_texture_rd(sky_rid);
			} else {
				// do not try to draw sky if invalid
				draw_sky = false;
			}

			if (draw_sky || draw_sky_fog_only) {
				// update sky half/quarter res buffers (if required)
				sky.update_res_buffers(rb, p_render_data->environment, time, sky_luminance_multiplier, sky_brightness_multiplier);
			}

			RD::get_singleton()->draw_command_end_label();
		}

		if (bg_mode != RSE::ENV_BG_CLEAR_COLOR && bg_mode != RSE::ENV_BG_COLOR) {
			clear_color = clear_color.srgb_to_linear();
		}
	} else {
		clear_color = p_default_bg_color.srgb_to_linear();
	}

	const bool provider_debug_view = !is_reflection_probe && get_debug_draw_mode() >= RSE::VIEWPORT_DEBUG_DRAW_REFLECTION_PROVIDER_WEIGHTS && get_debug_draw_mode() <= RSE::VIEWPORT_DEBUG_DRAW_RESOLVED_INDIRECT_SPECULAR;
	const bool flat_debug_view = provider_debug_view || (!is_reflection_probe && get_debug_draw_mode() >= RSE::VIEWPORT_DEBUG_DRAW_PERSISTENT_AO && get_debug_draw_mode() <= RSE::VIEWPORT_DEBUG_DRAW_FALLBACK_SOURCE_DIFFUSE);
	if (flat_debug_view) {
		draw_sky = false;
		draw_sky_fog_only = false;
		clear_color = Color(0, 0, 0, 1);
	}

	// After this point clear_color has linear encoding.

	RSE::ViewportMSAA msaa = rb->get_msaa_3d();
	bool use_msaa = msaa != RSE::VIEWPORT_MSAA_DISABLED;

	bool ce_pre_opaque_resolved_color = use_msaa && _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_COLOR, RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_PRE_OPAQUE);
	bool ce_post_opaque_resolved_color = use_msaa && _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_COLOR, RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_POST_OPAQUE);
	bool ce_post_sky_resolved_color = use_msaa && _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_COLOR, RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_POST_SKY);
	bool ce_pre_transparent_resolved_color = use_msaa && _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_COLOR, RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_PRE_TRANSPARENT);

	bool ce_pre_opaque_resolved_depth = use_msaa && _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_DEPTH, RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_PRE_OPAQUE);
	bool ce_post_opaque_resolved_depth = use_msaa && _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_DEPTH, RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_POST_OPAQUE);
	bool ce_post_sky_resolved_depth = use_msaa && _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_DEPTH, RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_POST_SKY);
	bool ce_pre_transparent_resolved_depth = use_msaa && _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_DEPTH, RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_PRE_TRANSPARENT);

	bool debug_voxelgis = get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_VOXEL_GI_ALBEDO || get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_VOXEL_GI_LIGHTING || get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_VOXEL_GI_EMISSION;
	bool debug_sdfgi_probes = get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_SDFGI_PROBES;
	bool force_depth_pre_pass = scene_state.used_opaque_stencil || using_ssao || using_ssr || using_sscs || using_ssil || using_direct_lights || using_pt_signals;
	bool depth_pre_pass = (force_depth_pre_pass || scene_shader.depth_prepass_enabled) && depth_framebuffer.is_valid();

	SceneShaderForwardClustered::ShaderSpecialization base_specialization = scene_shader.default_specialization;
	base_specialization.use_depth_fog = p_render_data->environment.is_valid() && environment_get_fog_mode(p_render_data->environment) == RSE::EnvironmentFogMode::ENV_FOG_MODE_DEPTH;

	const bool using_unified_hiz = !is_reflection_probe && rb_data.is_valid() && _should_build_unified_hiz(p_render_data, using_ssr, using_ssil, depth_pass_mode);
	Pass2PrepassContext prepass_ctx = { p_render_data, rb, rb_data, depth_pass_mode, depth_framebuffer, samplers, depth_prepass_uniform_buffer_index, reverse_cull, is_multiview, use_msaa, using_voxelgi, using_unified_hiz, texture_multisamples[msaa], base_specialization };

	bool visbuf_active = !is_reflection_probe && !use_msaa && p_render_data->scene_data->view_count == 1 && depth_pre_pass && RendererRD::VisbufPass::has_live_submissions();
	if (cluster_draw.context != nullptr) {
		visbuf_active = _can_draw_clusters(rb_data.ptr(), use_msaa || !depth_pre_pass ? RID() : depth_framebuffer, depth_pass_mode, color_pass_flags & ~cluster_motion_flags) && visbuf_active;
		if (visbuf_active && cluster_draw.mode == CLUSTERS_NORMAL_SHADER) {
			_skip_bins_out_of_view(p_render_data->scene_data);
		}
	}
	if (!visbuf_active && _has_cluster_surfaces()) {
		_restore_visbuf_surfaces_to_opaque_list();
	}

	if (depth_pre_pass) {
		bool needs_pre_resolve = _needs_post_prepass_render(p_render_data, using_sdfgi || using_voxelgi || using_ddgi);
		grfc_t_vbd0 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
		const bool look_again_later = visbuf_active && !needs_pre_resolve && RendererRD::VisbufPass::looks_again_after_nodes();
		const bool pyramid_without_copy = GLOBAL_GET_CACHED(bool, "rendering/occlusion/visbuf_hiz_without_copy") && (!using_unified_hiz || (look_again_later && _is_half_hiz_enough(p_render_data, using_ssil, depth_pass_mode)));
		visbuf_active = _prepare_depth_prepass_visbuf(p_render_data, rb, depth_framebuffer, depth_pass_clear, needs_pre_resolve, using_sdfgi || using_voxelgi || using_ddgi, visbuf_active, look_again_later, pyramid_without_copy);
		grfc_t_vbd1 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;

		RD::get_singleton()->draw_command_begin_label("Render Depth Pre-Pass");

		bool finish_depth = using_ssao || using_ssil || using_sdfgi || using_voxelgi || using_ddgi || using_direct_lights || using_unified_hiz || ce_pre_opaque_resolved_depth || ce_post_opaque_resolved_depth;
		RID rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_OPAQUE, nullptr, is_multiview, RID(), samplers, depth_prepass_uniform_buffer_index, false, true, p_render_data);
		RenderListParameters render_list_params(render_list[RENDER_LIST_OPAQUE].elements.ptr(), render_list[RENDER_LIST_OPAQUE].element_info.ptr(), render_list[RENDER_LIST_OPAQUE].elements.size(), reverse_cull, depth_pass_mode, 0, rb_data.is_null(), p_render_data->directional_light_soft_shadows, rp_uniform_set, get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_WIREFRAME, Vector2(), p_render_data->scene_data->lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, p_render_data->scene_data->view_count, 0, base_specialization, !is_reflection_probe);
		if (prepare_lists) {
			render_list_params.prepared = &prepared_lists[PREPARED_PASS_DEPTH];
		}
		render_list_params.leave_out_unready = leave_out_unready;
		_render_list_with_draw_list(&render_list_params, depth_framebuffer, (needs_pre_resolve || visbuf_active) ? RD::DRAW_DEFAULT_ALL : RD::DRAW_CLEAR_ALL, depth_pass_clear, 0.0f, 0u, p_render_data->render_region);
		if (look_again_later && visbuf_active) {
			RendererRD::VisbufPass::finish_depth_pass(p_render_data, rb, depth_framebuffer);
		}
		if (visbuf_active && cluster_draw.mode == CLUSTERS_NORMAL_SHADER && depth_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS) {
			RENDER_TIMESTAMP("Render Cluster Normals");
			_draw_clusters(depth_framebuffer, RD::DRAW_DEFAULT_ALL, Vector<Color>(), _setup_render_pass_uniform_set(RENDER_LIST_OPAQUE, nullptr, is_multiview, RID(), samplers, depth_prepass_uniform_buffer_index, false, true, p_render_data), p_render_data->render_region, false);
		} else if (visbuf_active && depth_pass_mode != PASS_MODE_DEPTH && (using_ssao || using_ssil || using_ssr) && cluster_draw.mode == CLUSTERS_RESOLVE) {
			cluster_draw.gives_mirror = using_ssr && !using_ssil && !using_sdfgi && !using_voxelgi && !using_ddgi && !using_direct_lights && !using_pt_signals && !needs_pre_resolve && !ce_needs_normal_roughness && _clusters_can_give_mirror(p_render_data, rb);
			if (!cluster_draw.gives_mirror) {
				_write_visbuf_normals(p_render_data, rb, rb_data, depth_prepass_uniform_buffer_index);
			}
		}

		RD::get_singleton()->draw_command_end_label();

		_resolve_depth_prepass_msaa(prepass_ctx, finish_depth);
		if (using_unified_hiz && !(look_again_later && visbuf_active)) {
			ss_effects->build_unified_hiz(rb, true);
		}
	}

	const uint64_t grfc_t_wait0 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
	RD::get_singleton()->buffer_write_tasks_wait();
	const uint64_t grfc_t_wait1 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;

	{
		if (ce_pre_opaque_resolved_color) {
			// We haven't rendered color data yet so...
			WARN_PRINT_ONCE("Pre opaque rendering effects can't access resolved color buffers.");
		}

		if (ce_pre_opaque_resolved_depth && !depth_pre_pass) {
			// We haven't rendered depth data yet so...
			WARN_PRINT_ONCE("Pre opaque rendering effects can't access resolved depth buffers.");
		}

		if (prepare_lists && _has_compositor_effect(RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_PRE_OPAQUE, p_render_data)) {
			_finish_prepared_lists(false);
		}
		RENDER_TIMESTAMP("Process Pre Opaque Compositor Effects");
		_process_compositor_effects(RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_PRE_OPAQUE, p_render_data);
	}

	if (depth_pre_pass && !is_reflection_probe && rb_data.is_valid()) {
		_run_pass2_depth_prepass(prepass_ctx);
	}

	const bool sends_parts = depth_pre_pass && !is_reflection_probe && rb_data.is_valid();
	if (sends_parts) {
		RD::get_singleton()->send_frame_part(RD::FRAME_PART_EARLY_DEPTH);
	}

	RID normal_roughness_views[RendererSceneRender::MAX_RENDER_VIEWS];
	RID voxel_gi_views[RendererSceneRender::MAX_RENDER_VIEWS];

	if (rb_data.is_valid()) {
		if (rb_data->has_normal_roughness()) {
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				normal_roughness_views[v] = rb_data->get_normal_roughness(v);
			}
		}
		if (rb_data->has_voxelgi()) {
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				voxel_gi_views[v] = rb_data->get_voxelgi(v);
			}
		}
	}
	const uint64_t grfc_t3 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;

	const bool fewer_waits = rb_data.is_valid() && !is_reflection_probe && depth_pre_pass && scene_shader.depth_prepass_enabled && !use_msaa && rb->get_view_count() == 1 && !rb->has_texture(RB_SCOPE_VRS, RB_TEXTURE) && get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_DISABLED && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/fewer_waits_around_lighting");
	const auto store_camera_motion = [&]() {
		if (motion_vectors_store == nullptr) {
			motion_vectors_store = memnew(RendererRD::MotionVectorsStore);
		}
		RENDER_TIMESTAMP("Camera Motion From Depth");
		motion_vectors_store->process(rb,
				p_render_data->scene_data->cam_projection, p_render_data->scene_data->cam_transform,
				p_render_data->scene_data->prev_cam_projection, p_render_data->scene_data->prev_cam_transform);
		if (motion_from_depth && rb->has_texture(RB_SCOPE_BUFFERS, RB_TEX_REACTIVE)) {
			RD::get_singleton()->texture_clear(rb->get_texture(RB_SCOPE_BUFFERS, RB_TEX_REACTIVE), Color(0, 0, 0, 0), 0, 1, 0, rb->get_view_count());
		}
	};
	const bool stores_camera_motion = using_motion_pass && (scale_type == SCALE_MFX || motion_from_depth);
	const bool stores_motion_early = fewer_waits && stores_camera_motion && !using_pt_signals && rb->has_velocity_buffer(false);
	if (stores_motion_early) {
		store_camera_motion();
	}
	_pre_opaque_render(p_render_data, using_ssao, using_ssil, using_ssr && !cluster_draw.gives_mirror, using_sscs, using_sdfgi || using_voxelgi || using_ddgi, normal_roughness_views, voxel_gi_views, using_direct_lights && depth_pre_pass);
	if (cluster_draw.gives_mirror) {
		_prepare_late_mirror(rb, rb_data);
	}
	if (sends_parts) {
		RD::get_singleton()->send_frame_part(RD::FRAME_PART_SHADOWS);
	}
	const uint64_t grfc_t4 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;

	base_specialization.use_far_shadow = light_storage->has_far_shadow();
	base_specialization.use_direct_shadow = direct_shadow_factors.is_valid();
	base_specialization.use_direct_resampled = direct_resampled.is_valid();
	base_specialization.use_direct_emitters = direct_emitter_samples.is_valid();
	if (cluster_draw.context != nullptr && !(visbuf_active && cluster_draw.mode == CLUSTERS_NORMAL_SHADER)) {
		rb_data->cluster_change.lighting = base_specialization;
	}
	if (current_cluster_builder) {
		base_specialization.cluster_has_area_light = current_cluster_builder->get_cluster_count_by_type(ClusterBuilderRD::ELEMENT_TYPE_AREA_LIGHT) != 0;
	}
	if (provider_debug_view) {
		base_specialization.debug_lighting_component = get_debug_draw_mode() - RSE::VIEWPORT_DEBUG_DRAW_REFLECTION_PROVIDER_WEIGHTS + 14;
	} else if ((!is_reflection_probe && get_debug_draw_mode() >= RSE::VIEWPORT_DEBUG_DRAW_DIRECT_DIFFUSE && get_debug_draw_mode() <= RSE::VIEWPORT_DEBUG_DRAW_SSR_CONFIDENCE) || flat_debug_view) {
		base_specialization.debug_lighting_component = get_debug_draw_mode() - RSE::VIEWPORT_DEBUG_DRAW_DIRECT_DIFFUSE + 1;
	}

	RENDER_TIMESTAMP("Render Opaque Pass");

	RD::get_singleton()->draw_command_begin_label("Render Opaque Pass");

	p_render_data->scene_data->directional_light_count = p_render_data->directional_light_count;
	p_render_data->scene_data->opaque_prepass_threshold = 0.0f;

	// Shadow pass can change the base uniform set samplers.
	_update_render_base_uniform_set();

	const uint32_t opaque_count = render_list[RENDER_LIST_OPAQUE].elements.size();
	const bool draws_skin_apart = scene_state.skin_from < opaque_count && using_sss && !load_color && (!visbuf_active || cluster_draw.mode == CLUSTERS_RESOLVE);
	const Rect2i skin_region = draws_skin_apart ? _get_skin_region(p_render_data, opaque_count) : Rect2i();
	const Rect2i skin_viewport = skin_region.has_area() ? Rect2i(Point2i(), screen_size) : Rect2i();
	uint32_t opaque_pass_uniform_buffer_index = _setup_environment(p_render_data, is_reflection_probe, screen_size, screen_size, p_default_bg_color, true, using_upscaling || draws_skin_apart);

	RID rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_OPAQUE, p_render_data, is_multiview, radiance_texture, samplers, opaque_pass_uniform_buffer_index, true);

	const RID sky_framebuffer = fewer_waits ? rb_data->get_color_pass_fb(0) : color_only_framebuffer;
	const auto draw_sky_in_list = [&](RD::DrawListID p_draw_list) {
		sky.draw_sky(p_draw_list, rb, p_render_data->environment, sky_framebuffer, time, sky_luminance_multiplier, sky_brightness_multiplier, p_render_data->water_fog_mask);
	};
	bool sky_waits = draw_sky || draw_sky_fog_only;

	{
		bool render_motion_pass = !render_list[RENDER_LIST_MOTION].elements.is_empty();

		{
			Vector<Color> c;
			if (!load_color) {
				if (using_separate_specular || rb_data.is_valid()) {
					// Effects that rely on separate specular, like subsurface scattering, must clear the alpha to zero.
					clear_color.a = 0;
				}
				c.push_back(clear_color);
			} else {
				if (using_bounce_source || using_reflection_source) {
					ss_effects->clear_lighting_sources(rb);
				}
				if (color_pass_flags & COLOR_PASS_FLAG_MOTION_VECTORS) {
					rb->ensure_velocity();
					RD::get_singleton()->texture_clear(rb->get_texture(RB_SCOPE_BUFFERS, use_msaa ? RB_TEX_REACTIVE_MSAA : RB_TEX_REACTIVE), Color(0, 0, 0, 0), 0, 1, 0, rb->get_view_count());
				}
			}

			uint32_t opaque_color_pass_flags = using_motion_pass ? (color_pass_flags & ~uint32_t(COLOR_PASS_FLAG_MOTION_VECTORS)) : color_pass_flags;
			const uint32_t skin_color_pass_flags = opaque_color_pass_flags;
			if (draws_skin_apart) {
				opaque_color_pass_flags &= ~uint32_t(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_SSS_RADIUS);
			}
			uint32_t opaque_color_attachments = 1;
			RID opaque_framebuffer = rb_data.is_valid() ? rb_data->get_color_pass_fb(opaque_color_pass_flags, &opaque_color_attachments) : color_framebuffer;
			while (!load_color && uint32_t(c.size()) < opaque_color_attachments) {
				c.push_back(Color(0, 0, 0, 0));
			}
			BitField<RD::DrawFlags> opaque_draw_flags = RD::DrawFlags(load_color ? RD::DRAW_DEFAULT_ALL : RD::DRAW_CLEAR_COLOR_ALL) | (depth_pre_pass ? RD::DRAW_DEFAULT_ALL : RD::DRAW_CLEAR_DEPTH);
			const bool swapped_motion_stays = load_color && GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/taa_swap_motion");
			if ((RenderSceneBuffersRD::get_temporal_metadata() || swapped_motion_stays) && (opaque_color_pass_flags & COLOR_PASS_FLAG_MOTION_VECTORS)) {
				RD::get_singleton()->draw_list_begin(rb_data->get_velocity_only_fb(), RD::DRAW_CLEAR_ALL, Vector<Color>({ Color(0, 0, 0, 0) }));
				RD::get_singleton()->draw_list_end();
				opaque_draw_flags.clear_flag(RD::DrawFlags(RD::DRAW_CLEAR_COLOR_0 << ((opaque_color_pass_flags & COLOR_PASS_FLAG_SEPARATE_SPECULAR) ? 2 : 1)));
			}
			if (visbuf_active) {
				grfc_t_vbr0 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
				if (cluster_draw.mode == CLUSTERS_NORMAL_SHADER) {
					SceneShaderForwardClustered::ShaderSpecialization cluster_specialization = base_specialization;
					cluster_specialization.use_directional_soft_shadows = p_render_data->directional_light_soft_shadows;
					_draw_clusters_in_color(rb_data.ptr(), opaque_framebuffer, opaque_draw_flags, c, rp_uniform_set, p_render_data->render_region, cluster_specialization);
				} else {
					const bool clears_only_color = fewer_waits && !load_color && opaque_framebuffer == sky_framebuffer;
					const RID clear_framebuffer = clears_only_color ? FramebufferCacheRD::get_singleton()->get_cache_multiview(1, rb->get_internal_texture()) : opaque_framebuffer;
					_execute_visbuf_resolve(p_render_data, rb, rb_data, opaque_pass_uniform_buffer_index, clear_framebuffer, opaque_draw_flags, clears_only_color ? Vector<Color>({ clear_color }) : c, radiance_texture, using_separate_specular, using_motion_pass, using_upscaling);
					if (cluster_draw.gives_mirror) {
						_draw_late_mirror(p_render_data, rb, rb_data);
					}
				}
				RENDER_TIMESTAMP("Render Opaque Pass");
				grfc_t_vbr1 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
			}
			RenderListParameters render_list_params(render_list[RENDER_LIST_OPAQUE].elements.ptr(), render_list[RENDER_LIST_OPAQUE].element_info.ptr(), draws_skin_apart ? scene_state.skin_from : opaque_count, reverse_cull, PASS_MODE_COLOR, opaque_color_pass_flags, rb_data.is_null(), p_render_data->directional_light_soft_shadows, rp_uniform_set, get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_WIREFRAME, Vector2(), p_render_data->scene_data->lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, p_render_data->scene_data->view_count, 0, base_specialization, !is_reflection_probe);
			if (prepare_lists) {
				render_list_params.prepared = &prepared_lists[PREPARED_PASS_COLOR];
			}
			render_list_params.leave_out_unready = leave_out_unready;
			const auto may_touch_sky_from = [&](RenderListType p_list, uint32_t p_from) {
				const LocalVector<GeometryInstanceSurfaceDataCache *> &elements = render_list[p_list].elements;
				for (uint32_t i = p_from; i < elements.size(); i++) {
					const SceneShaderForwardClustered::ShaderData *shader = elements[i]->shader;
					if (shader->writes_depth || shader->uses_position || shader->writes_modelview_or_projection) {
						return true;
					}
				}
				return false;
			};
			const bool sky_ends_opaque_pass = fewer_waits && sky_waits && !load_color && opaque_framebuffer == sky_framebuffer && !_has_compositor_effect(RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_POST_OPAQUE, p_render_data) &&
					!(draws_skin_apart && may_touch_sky_from(RENDER_LIST_OPAQUE, scene_state.skin_from)) && !may_touch_sky_from(RENDER_LIST_MOTION, 0);
			const RD::DrawListID opaque_draw_list = _begin_render_list(&render_list_params, opaque_framebuffer, opaque_draw_flags, c, 0.0f, 0u, p_render_data->render_region, Rect2i());
			if (sky_ends_opaque_pass) {
				draw_sky_in_list(opaque_draw_list);
				sky_waits = false;
			}
			RD::get_singleton()->draw_list_end();
			if (draws_skin_apart) {
				RENDER_TIMESTAMP("Render Skin Pass");
				RenderListParameters skin_params = render_list_params;
				skin_params.elements += scene_state.skin_from;
				skin_params.element_info += scene_state.skin_from;
				skin_params.element_count = opaque_count - scene_state.skin_from;
				skin_params.element_offset = scene_state.skin_from;
				skin_params.color_pass_flags = skin_color_pass_flags;
				skin_params.prepared = nullptr;
				uint32_t skin_draw_flags = RD::DRAW_CLEAR_COLOR_1;
				if (skin_color_pass_flags & COLOR_PASS_FLAG_SSS_RADIUS) {
					skin_draw_flags |= (skin_color_pass_flags & COLOR_PASS_FLAG_MOTION_VECTORS) ? RD::DRAW_CLEAR_COLOR_4 : RD::DRAW_CLEAR_COLOR_2;
				}
				const Vector<Color> skin_clear = { Color(0, 0, 0, 0), Color(0, 0, 0, 0), Color(0, 0, 0, 0), Color(0, 0, 0, 0), Color(0, 0, 0, 0) };
				_render_list_with_draw_list(&skin_params, rb_data->get_color_pass_fb(skin_color_pass_flags), RD::DrawFlags(skin_draw_flags), skin_clear, 0.0f, 0u, skin_region.has_area() ? skin_region : p_render_data->render_region, skin_viewport);
			}
			grfc_t_op1 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
		}

		RD::get_singleton()->draw_command_end_label();

		if (using_motion_pass) {
			if (stores_camera_motion) {
				if (!stores_motion_early) {
					store_camera_motion();
				}
			} else {
				Vector<Color> motion_vector_clear_colors;
				motion_vector_clear_colors.push_back(Color(-1, -1, 0, 0));
				RD::get_singleton()->draw_list_begin(rb_data->get_velocity_only_fb(), RD::DRAW_CLEAR_ALL, motion_vector_clear_colors);
				RD::get_singleton()->draw_list_end();
			}
		}

		if (render_motion_pass) {
			RD::get_singleton()->draw_command_begin_label("Render Motion Pass");

			RENDER_TIMESTAMP("Render Motion Pass");

			rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_MOTION, p_render_data, is_multiview, radiance_texture, samplers, opaque_pass_uniform_buffer_index, true);

			RenderListParameters render_list_params(render_list[RENDER_LIST_MOTION].elements.ptr(), render_list[RENDER_LIST_MOTION].element_info.ptr(), render_list[RENDER_LIST_MOTION].elements.size(), reverse_cull, PASS_MODE_COLOR, color_pass_flags, rb_data.is_null(), p_render_data->directional_light_soft_shadows, rp_uniform_set, get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_WIREFRAME, Vector2(), p_render_data->scene_data->lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, p_render_data->scene_data->view_count, 0, base_specialization, !is_reflection_probe);
			render_list_params.leave_out_unready = leave_out_unready;
			if (draws_skin_apart) {
				const uint32_t motion_count = render_list_params.element_count;
				const uint32_t motion_skin_from = MIN(scene_state.motion_skin_from, motion_count);
				RenderListParameters skin_params = render_list_params;
				if (motion_skin_from > 0) {
					render_list_params.element_count = motion_skin_from;
					render_list_params.color_pass_flags &= ~uint32_t(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_SSS_RADIUS);
					_render_list_with_draw_list(&render_list_params, rb_data->get_color_pass_fb(render_list_params.color_pass_flags));
				}
				if (motion_skin_from < motion_count) {
					skin_params.elements += motion_skin_from;
					skin_params.element_info += motion_skin_from;
					skin_params.element_count = motion_count - motion_skin_from;
					skin_params.element_offset = motion_skin_from;
					_render_list_with_draw_list(&skin_params, color_framebuffer, RD::DRAW_DEFAULT_ALL, Vector<Color>(), 0.0f, 0u, skin_region, skin_viewport);
				}
			} else {
				_render_list_with_draw_list(&render_list_params, color_framebuffer);
			}

			RD::get_singleton()->draw_command_end_label();
		}
	}

	if (prepare_lists) {
		_finish_prepared_lists(false);
	}
	if (sends_parts) {
		RD::get_singleton()->send_frame_part(RD::FRAME_PART_COLOR);
	}
	{
		if (ce_post_opaque_resolved_color) {
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				RD::get_singleton()->texture_resolve_multisample(rb->get_color_msaa(v), rb->get_internal_texture(v));
			}
		}

		if (ce_post_opaque_resolved_depth) {
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				resolve_effects->resolve_depth(rb->get_depth_msaa(v), rb->get_depth_texture(v), rb->get_internal_size(), texture_multisamples[msaa]);
			}
		}
		_finalize_unified_hiz(p_render_data, depth_pre_pass, using_unified_hiz, ce_post_opaque_resolved_depth);

		RENDER_TIMESTAMP("Process Post Opaque Compositor Effects");
		_process_compositor_effects(RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_POST_OPAQUE, p_render_data);
	}

	if (debug_voxelgis) {
		Projection dc;
		dc.set_depth_correction(true);
		Projection cm = (dc * p_render_data->scene_data->cam_projection) * Projection(p_render_data->scene_data->cam_transform.affine_inverse());
		RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(color_only_framebuffer);
		RD::get_singleton()->draw_command_begin_label("Debug VoxelGIs");
		for (int i = 0; i < (int)p_render_data->voxel_gi_instances->size(); i++) {
			gi.debug_voxel_gi((*p_render_data->voxel_gi_instances)[i], draw_list, color_only_framebuffer, cm, get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_VOXEL_GI_LIGHTING, get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_VOXEL_GI_EMISSION, 1.0);
		}
		RD::get_singleton()->draw_command_end_label();
		RD::get_singleton()->draw_list_end();
	}

	if (debug_sdfgi_probes) {
		Projection dc;
		dc.set_depth_correction(true);
		Projection cms[RendererSceneRender::MAX_RENDER_VIEWS];
		for (uint32_t v = 0; v < p_render_data->scene_data->view_count; v++) {
			cms[v] = (dc * p_render_data->scene_data->view_projection[v]) * Projection(p_render_data->scene_data->cam_transform.affine_inverse());
		}
		_debug_sdfgi_probes(rb, color_only_framebuffer, p_render_data->scene_data->view_count, cms);
	}

	if (sky_waits) {
		RENDER_TIMESTAMP("Render Sky");

		RD::get_singleton()->draw_command_begin_label("Draw Sky");
		draw_sky_in_list(RD::get_singleton()->draw_list_begin(sky_framebuffer, RD::DRAW_DEFAULT_ALL, Vector<Color>(), 1.0f, 0u, p_render_data->render_region));
		RD::get_singleton()->draw_list_end();
		RD::get_singleton()->draw_command_end_label();
	}

	scene_state.transparent_ssr = rb_data.is_valid() && !is_reflection_probe && rb->has_internal_texture() && rb->has_depth_texture() && render_list[RENDER_LIST_ALPHA].elements.size() > 0 && is_environment(p_render_data->environment) && environment_get_ssr_enabled(p_render_data->environment) && get_debug_draw_mode() != RSE::VIEWPORT_DEBUG_DRAW_UNSHADED && bool(GLOBAL_GET_CACHED(bool, "rendering/reflections/transparent_ssr"));

	if (use_msaa) {
		RENDER_TIMESTAMP("Resolve MSAA");

		if (scene_state.used_screen_texture || scene_state.transparent_ssr || using_separate_specular || ce_post_sky_resolved_color || ce_pre_transparent_resolved_color) {
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				RD::get_singleton()->texture_resolve_multisample(rb->get_color_msaa(v), rb->get_internal_texture(v));
			}
			if (using_separate_specular) {
				for (uint32_t v = 0; v < rb->get_view_count(); v++) {
					RD::get_singleton()->texture_resolve_multisample(rb_data->get_specular_msaa(v), rb_data->get_specular(v));
					if (color_pass_flags & COLOR_PASS_FLAG_SSS_RADIUS) {
						RD::get_singleton()->texture_resolve_multisample(rb_data->get_sss_radius_msaa(v), rb_data->get_sss_radius(v));
					}
				}
			}
		}

		if (scene_state.used_depth_texture || scene_state.transparent_ssr || scene_state.used_normal_texture || using_separate_specular || ce_needs_normal_roughness || ce_post_sky_resolved_depth || ce_pre_transparent_resolved_depth) {
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				resolve_effects->resolve_depth(rb->get_depth_msaa(v), rb->get_depth_texture(v), rb->get_internal_size(), texture_multisamples[msaa]);
			}
		}
	}

	{
		RENDER_TIMESTAMP("Process Post Sky Compositor Effects");
		_process_compositor_effects(RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_POST_SKY, p_render_data);
	}

	if (using_separate_specular) {
		bool specular_added = false;
		if (using_sss) {
			RENDER_TIMESTAMP("Sub-Surface Scattering");
			RD::get_singleton()->draw_command_begin_label("Process Sub-Surface Scattering");
			specular_added = _process_sss(rb, p_render_data->scene_data->cam_projection, uint32_t(p_render_data->scene_data->taa_frame_count), (color_pass_flags & COLOR_PASS_FLAG_SSS_RADIUS) != 0, skin_region, draws_skin_apart);
			RD::get_singleton()->draw_command_end_label();
		}

		if (!specular_added) {
			//just mix specular back
			RENDER_TIMESTAMP("Merge Specular");
			copy_effects->merge_specular(color_only_framebuffer, rb_data->get_specular(), !use_msaa ? RID() : rb->get_internal_texture(), RID(), p_render_data->scene_data->view_count, skin_region);
		}

		if (use_msaa && scene_state.transparent_ssr) {
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				RD::get_singleton()->texture_resolve_multisample(rb->get_color_msaa(v), rb->get_internal_texture(v));
			}
		}
	}

	if (using_separate_specular && is_environment(p_render_data->environment) && (environment_get_background(p_render_data->environment) == RSE::ENV_BG_CANVAS)) {
		// Canvas background mode does not clear the color buffer, but copies over it. If screen-space specular effects are enabled and the background is blank,
		// this results in ghosting due to the separate specular buffer copy. Need to explicitly clear the specular buffer once we're done with it to fix it.
		RENDER_TIMESTAMP("Clear Separate Specular (Canvas Background Mode)");
		Vector<Color> blank_clear_color;
		blank_clear_color.push_back(Color(0.0, 0.0, 0.0));
		RD::get_singleton()->draw_list_begin(rb_data->get_specular_only_fb(), RD::DRAW_CLEAR_ALL, blank_clear_color);
		RD::get_singleton()->draw_list_end();
	}

	if (!render_list[RENDER_LIST_FADE].elements.is_empty()) {
		RENDER_TIMESTAMP("Blend Fading Objects");
		RD::get_singleton()->draw_command_begin_label("Blend Fading Objects");
		const bool wireframe = get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_WIREFRAME;
		RenderListParameters fade_params(render_list[RENDER_LIST_FADE].elements.ptr(), render_list[RENDER_LIST_FADE].element_info.ptr(), render_list[RENDER_LIST_FADE].elements.size(), reverse_cull, depth_pass_mode, 0, false, p_render_data->directional_light_soft_shadows, RID(), wireframe, Vector2(), p_render_data->scene_data->lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, p_render_data->scene_data->view_count, 0, base_specialization, true);
		if (scene_shader.depth_prepass_enabled) {
			fade_params.render_pass_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_FADE, nullptr, is_multiview, RID(), samplers, depth_prepass_uniform_buffer_index, false, true, p_render_data);
			_render_list_with_draw_list(&fade_params, depth_framebuffer);
		}
		fade_params.pass_mode = PASS_MODE_COLOR;
		fade_params.render_pass_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_FADE, p_render_data, is_multiview, radiance_texture, samplers, opaque_pass_uniform_buffer_index, true);
		_render_list_with_draw_list(&fade_params, fade_layer_framebuffer, RD::DRAW_CLEAR_COLOR_0, Vector<Color>({ Color(0, 0, 0, 0) }), 0.0f, 0u, p_render_data->render_region);
		copy_effects->blend_to_fb(rb->get_texture(RB_SCOPE_FORWARD_CLUSTERED, RB_TEX_FADE_LAYER), color_only_framebuffer, Rect2i(Point2i(), rb->get_internal_size()));
		RD::get_singleton()->draw_command_end_label();
	}

	RendererRD::MediaRenderer *media_renderer = RendererRD::MediaRenderer::get_singleton();
	if (media_renderer && rb_data.is_valid() && !is_reflection_probe && get_debug_draw_mode() != RSE::VIEWPORT_DEBUG_DRAW_UNSHADED && !use_msaa && p_render_data->scene_data->view_count == 1 && p_render_data->cluster_buffer.is_valid() && media_renderer->has_work()) {
		RENDER_TIMESTAMP("Participating Media");
		RD::get_singleton()->draw_command_begin_label("Participating Media");
		RendererRD::MediaFrameView media_view;
		media_view.render_buffers = rb;
		media_view.color = rb->get_internal_texture(0);
		media_view.reactive_state = (using_taa ? 1u : 0u) | (using_upscaling ? 2u : 0u);
		if (rb->has_texture(RB_SCOPE_BUFFERS, RB_TEX_REACTIVE)) {
			RD::TextureFormat reactive_format = rb->get_texture_format(RB_SCOPE_BUFFERS, RB_TEX_REACTIVE);
			bool reactive_storage = (reactive_format.usage_bits & RD::TEXTURE_USAGE_STORAGE_BIT) != 0;
			bool reactive_single = reactive_format.samples == RD::TEXTURE_SAMPLES_1;
			media_view.reactive_state |= 4u | (reactive_storage ? 8u : 0u) | (reactive_single ? 16u : 0u);
			if (using_taa && !using_upscaling && reactive_storage && reactive_single) {
				media_view.reactive = rb->get_reactive_buffer(false, 0);
			}
		}
		media_view.depth = rb->get_depth_texture(0);
		media_view.cluster_buffer = p_render_data->cluster_buffer;
		media_view.omni_buffer = light_storage->get_omni_light_buffer();
		media_view.spot_buffer = light_storage->get_spot_light_buffer();
		media_view.area_buffer = light_storage->get_area_light_buffer();
		media_view.shadow_atlas = p_render_data->shadow_atlas.is_valid() && light_storage->owns_shadow_atlas(p_render_data->shadow_atlas) ? light_storage->shadow_atlas_get_texture(p_render_data->shadow_atlas) : RID();
		media_view.projection = p_render_data->scene_data->get_cam_projection();
		media_view.camera = p_render_data->scene_data->cam_transform;
		media_view.size = rb->get_internal_size();
		media_view.cluster_size = p_render_data->cluster_size;
		media_view.cluster_max_elements = p_render_data->cluster_max_elements;
		media_view.z_near = p_render_data->scene_data->z_near;
		media_view.z_far = p_render_data->scene_data->z_far;
		media_view.emissive_exposure_normalization = p_render_data->scene_data->get_current_exposure_normalization();
		media_view.display_exposure = _get_display_exposure(p_render_data, media_view.display_exposure_texture);
		media_view.frame = RSG::rasterizer->get_frame_number();
		const RenderSceneDataRD::AmbientState &media_ambient = p_render_data->scene_data->get_current_ambient();
		media_view.ambient_light = media_ambient.color;
		media_view.ambient_sky_mix = media_ambient.sky_mix;
		media_view.ambient_sky_energy = media_ambient.sky_energy;
		RID media_sky = is_environment(p_render_data->environment) ? environment_get_sky(p_render_data->environment) : RID();
		if (media_sky.is_valid() && media_ambient.sky_mix > 0.0f) {
			media_view.sky_radiance = sky.sky_get_radiance_texture_rd(media_sky);
			float media_border = sky.sky_get_uv_border_size(media_sky);
			media_view.sky_border = Vector2(media_border, 1.0f - media_border * 2.0f);
			media_view.world_to_sky = environment_get_sky_orientation(p_render_data->environment).inverse();
		}
		if (is_environment(p_render_data->environment) && environment_get_fog_enabled(p_render_data->environment)) {
			RID media_env = p_render_data->environment;
			media_view.use_fog = true;
			media_view.use_depth_fog = environment_get_fog_mode(media_env) == RSE::ENV_FOG_MODE_DEPTH;
			media_view.fog_density = environment_get_fog_density(media_env);
			media_view.fog_height = environment_get_fog_height(media_env);
			media_view.fog_height_density = environment_get_fog_height_density(media_env);
			media_view.fog_depth_curve = environment_get_fog_depth_curve(media_env);
			media_view.fog_depth_end = environment_get_fog_depth_end(media_env) > 0.0 ? environment_get_fog_depth_end(media_env) : media_view.z_far;
			media_view.fog_depth_begin = MIN(environment_get_fog_depth_begin(media_env), media_view.fog_depth_end - 0.001f);
			Color media_fog_color = environment_get_fog_light_color(media_env).srgb_to_linear();
			float media_fog_energy = environment_get_fog_light_energy(media_env) * media_view.emissive_exposure_normalization;
			media_view.fog_light_color = Vector3(media_fog_color.r, media_fog_color.g, media_fog_color.b) * media_fog_energy;
		}
		if (scene_state.ubo.volumetric_fog_enabled && rb->has_custom_data(RB_SCOPE_FOG) && !get_gi_hold()) {
			Ref<RendererRD::Fog::VolumetricFog> media_fog = rb->get_custom_data(RB_SCOPE_FOG);
			media_view.volumetric_fog_enabled = media_fog.is_valid() && media_fog->fog_map.is_valid();
			media_view.volumetric_fog = media_view.volumetric_fog_enabled ? media_fog->fog_map : RID();
			media_view.volumetric_fog_inv_length = scene_state.ubo.volumetric_fog_inv_length;
			media_view.volumetric_fog_detail_spread = scene_state.ubo.volumetric_fog_detail_spread;
		}
		if (scene_state.ubo.aerial_perspective_enabled) {
			media_view.aerial_perspective_enabled = true;
			media_view.aerial_perspective = _get_aerial_perspective_texture(p_render_data->environment);
			media_view.aerial_perspective_inv_distance = scene_state.ubo.aerial_perspective_inv_distance;
			media_view.aerial_perspective_exposure = scene_state.ubo.aerial_perspective_exposure;
		}
		media_view.water_fog_mask = p_render_data->water_fog_mask;
		media_view.directional_light_buffer = light_storage->get_directional_light_buffer();
		media_view.directional_shadow_atlas = light_storage->directional_shadow_get_texture();
		media_view.directional_light_count = uint32_t(p_render_data->directional_light_count);
		media_view.omni_count = p_render_data->water_omni_light_count;
		media_view.spot_count = p_render_data->water_spot_light_count;
#ifdef MODULE_GARDENCORE_ENABLED
		if (direct_shadows && direct_shadow_slots.is_valid()) {
			media_view.lamp_buffer = direct_shadows->get_lamp_buffer();
			media_view.lamp_exclude_buffer = direct_shadows->get_exclude_buffer();
		}
#endif
		media_renderer->render(media_view);
		RD::get_singleton()->draw_command_end_label();
	} else if (media_renderer && rb_data.is_valid() && !is_reflection_probe && (use_msaa || p_render_data->scene_data->view_count != 1) && media_renderer->has_work()) {
		WARN_PRINT_ONCE("Garden media is not drawn in a view with MSAA or multiview; turn MSAA off to see participating media.");
	}

	if (rb_data.is_valid() && using_upscaling) {
		// Make sure the upscaled texture is initialized, but not necessarily filled, before running screen copies
		// so it properly detect if a dedicated copy texture should be used.
		rb->ensure_upscaled();
	}

	if (scene_state.used_screen_texture || global_surface_data.screen_texture_used || scene_state.transparent_ssr) {
		RENDER_TIMESTAMP("Copy Screen Texture");

		_render_buffers_ensure_screen_texture(p_render_data);

		if (scene_state.used_screen_texture || scene_state.transparent_ssr) {
			// Copy screen texture to backbuffer so we can read from it
			_render_buffers_copy_screen_texture(p_render_data);
		}
	}

	if (scene_state.used_depth_texture || global_surface_data.depth_texture_used || scene_state.transparent_ssr) {
		RENDER_TIMESTAMP("Copy Depth Texture");

		_render_buffers_ensure_depth_texture(p_render_data);

		if (scene_state.used_depth_texture || scene_state.transparent_ssr) {
			// Copy depth texture to backbuffer so we can read from it
			_render_buffers_copy_depth_texture(p_render_data);
		}
	}

	{
		if (using_separate_specular) {
			// Our specular will be combined back in (and effects, subsurface scattering and/or ssr applied),
			// so if we've requested this, we need another copy.
			// Fairly unlikely scenario though.

			if (ce_pre_transparent_resolved_color) {
				for (uint32_t v = 0; v < rb->get_view_count(); v++) {
					RD::get_singleton()->texture_resolve_multisample(rb->get_color_msaa(v), rb->get_internal_texture(v));
				}
			}

			if (ce_pre_transparent_resolved_depth) {
				for (uint32_t v = 0; v < rb->get_view_count(); v++) {
					resolve_effects->resolve_depth(rb->get_depth_msaa(v), rb->get_depth_texture(v), rb->get_internal_size(), texture_multisamples[msaa]);
				}
			}
		}

		RENDER_TIMESTAMP("Process Pre Transparent Compositor Effects");
		_process_compositor_effects(RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_PRE_TRANSPARENT, p_render_data);
	}

	RENDER_TIMESTAMP("Render 3D Transparent Pass");

	RD::get_singleton()->draw_command_begin_label("Render 3D Transparent Pass");

	uint32_t transparent_pass_uniform_buffer_index = _setup_environment(p_render_data, is_reflection_probe, screen_size, screen_size, p_default_bg_color, false);

	base_specialization.use_direct_shadow = false;
	base_specialization.use_direct_resampled = false;

	if (scene_state.used_back_depth_texture && rb_data.is_valid()) {
		_render_back_depth_pass(p_render_data, reverse_cull, is_multiview, radiance_texture, samplers, transparent_pass_uniform_buffer_index, base_specialization);
		RENDER_TIMESTAMP("Render Transparent After Back Faces");
	}

	rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_ALPHA, p_render_data, is_multiview, radiance_texture, samplers, transparent_pass_uniform_buffer_index, true);

	{
		uint32_t transparent_color_pass_flags = (color_pass_flags | uint32_t(COLOR_PASS_FLAG_TRANSPARENT)) & ~uint32_t(COLOR_PASS_FLAG_SEPARATE_SPECULAR | COLOR_PASS_FLAG_SSS_RADIUS | COLOR_PASS_FLAG_BOUNCE_SOURCE | COLOR_PASS_FLAG_REFLECTION_SOURCE);
		// Motion vectors should not be overwritten by transparent objects.
		transparent_color_pass_flags &= ~uint32_t(COLOR_PASS_FLAG_MOTION_VECTORS);

		RID alpha_framebuffer = rb_data.is_valid() ? rb_data->get_color_pass_fb(transparent_color_pass_flags) : color_only_framebuffer;
		RenderListParameters render_list_params(render_list[RENDER_LIST_ALPHA].elements.ptr(), render_list[RENDER_LIST_ALPHA].element_info.ptr(), render_list[RENDER_LIST_ALPHA].elements.size(), reverse_cull, PASS_MODE_COLOR, transparent_color_pass_flags, rb_data.is_null(), p_render_data->directional_light_soft_shadows, rp_uniform_set, get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_WIREFRAME, Vector2(), p_render_data->scene_data->lod_distance_multiplier, p_render_data->scene_data->screen_mesh_lod_threshold, p_render_data->scene_data->view_count, 0, base_specialization, !is_reflection_probe);
		if (prepare_lists) {
			render_list_params.prepared = &prepared_lists[PREPARED_PASS_ALPHA];
		}
		render_list_params.leave_out_unready = leave_out_unready;
		grfc_t_alpha0 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
		_render_list_with_draw_list(&render_list_params, alpha_framebuffer, RD::DRAW_DEFAULT_ALL, Vector<Color>(), 0.0f, 0u, p_render_data->render_region);
		grfc_t_alpha1 = unlikely(grfc_time) ? OS::get_singleton()->get_ticks_usec() : 0;
	}
	if (prepare_lists) {
		_finish_prepared_lists(true);
		prepared_lists_guard.renderer = nullptr;
	}

	RD::get_singleton()->draw_command_end_label();
	scene_state.transparent_ssr = false;

	if (rb_data.is_valid() && use_msaa) {
		RENDER_TIMESTAMP("> Resolve MSAA (Post-Transparent)");
		RD::get_singleton()->draw_command_begin_label("Resolve MSAA (Post-Transparent)");

		bool compositor_needs_resolved_depth = _compositor_effects_has_flag(p_render_data, RSE::COMPOSITOR_EFFECT_FLAG_ACCESS_RESOLVED_DEPTH, RSE::CompositorEffectCallbackType::COMPOSITOR_EFFECT_CALLBACK_TYPE_POST_TRANSPARENT);
		bool using_dof = RSG::camera_attributes->camera_attributes_uses_dof(p_render_data->camera_attributes);
		const bool meter_needs_depth = RSG::camera_attributes->camera_attributes_uses_auto_exposure(p_render_data->camera_attributes) && GLOBAL_GET_CACHED(double, "rendering/environment/auto_exposure/skip_nearer_than") > 0.0;
		bool resolve_transparent_depth = (using_taa || using_upscaling || using_dof || compositor_needs_resolved_depth || meter_needs_depth);
		bool resolve_velocity_buffer = (using_taa || using_upscaling || ce_needs_motion_vectors || using_pt_signals_mv) && rb->has_velocity_buffer(true);

		RENDER_TIMESTAMP("Resolve Color");
		for (uint32_t v = 0; v < rb->get_view_count(); v++) {
			RD::get_singleton()->texture_resolve_multisample(rb->get_color_msaa(v), rb->get_internal_texture(v));
		}
		if (resolve_transparent_depth) {
			RENDER_TIMESTAMP("Resolve Depth");
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				resolve_effects->resolve_depth(rb->get_depth_msaa(v), rb->get_depth_texture(v), rb->get_internal_size(), texture_multisamples[msaa]);
			}
		}
		if (resolve_velocity_buffer) {
			RENDER_TIMESTAMP("Resolve Velocity Buffer");
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				RD::get_singleton()->texture_resolve_multisample(rb->get_velocity_buffer(true, v), rb->get_velocity_buffer(false, v));
				if (rb->has_texture(RB_SCOPE_BUFFERS, RB_TEX_REACTIVE_MSAA)) {
					RD::get_singleton()->texture_resolve_multisample(rb->get_reactive_buffer(true, v), rb->get_reactive_buffer(false, v));
				}
			}
		}

		RENDER_TIMESTAMP("< Resolve MSAA (Post-Transparent)");
		RD::get_singleton()->draw_command_end_label();
	}

	RD::get_singleton()->draw_command_begin_label("Copy Framebuffer for SSIL/SSR");
	if ((using_ssil && !using_bounce_source) || (using_ssr && !using_reflection_source)) {
		RENDER_TIMESTAMP("Copy Final Framebuffer (SSIL/SSR)");
		_copy_framebuffer_to_ss_effects(rb, using_ssil, using_ssr);
	}
	if (using_bounce_source || using_reflection_source) {
		RENDER_TIMESTAMP("Lighting Source Mipmaps (SSIL/SSR)");
		ss_effects->build_lighting_source_mipmaps(rb, *copy_effects);
	}
	RD::get_singleton()->draw_command_end_label();

	{
		RENDER_TIMESTAMP("Process Post Transparent Compositor Effects");
		_process_compositor_effects(RSE::COMPOSITOR_EFFECT_CALLBACK_TYPE_POST_TRANSPARENT, p_render_data);
	}

#ifdef MODULE_GARDENCORE_ENABLED
	if (!is_reflection_probe && rb_data.is_valid()) {
		_update_pt_signals(p_render_data, using_ssr, depth_pre_pass && depth_pass_mode == PASS_MODE_DEPTH_NORMAL_ROUGHNESS_PT_SIGNALS);
	}
#endif

	if (rb_data.is_valid() && (using_upscaling || using_taa)) {
		const bool reset_history = rb->get_history_reset() || rb->get_history_cut();

		if (scale_type == SCALE_FSR2) {
			rb_data->ensure_fsr2(fsr2_effect);

			RID exposure;
			if (RSG::camera_attributes->camera_attributes_uses_auto_exposure(p_render_data->camera_attributes)) {
				exposure = luminance->get_current_luminance_buffer(rb);
			}

			RD::get_singleton()->draw_command_begin_label("FSR2");
			RENDER_TIMESTAMP("FSR2");

			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				real_t fov = p_render_data->scene_data->cam_projection.get_fov();
				real_t aspect = p_render_data->scene_data->cam_projection.get_aspect();
				real_t fovy = p_render_data->scene_data->cam_projection.get_fovy(fov, 1.0 / aspect);
				Vector2 jitter = p_render_data->scene_data->taa_jitter * Vector2(rb->get_internal_size()) * 0.5f;
				RendererRD::FSR2Effect::Parameters params;
				params.context = rb_data->get_fsr2_context();
				params.internal_size = rb->get_internal_size();
				params.sharpness = CLAMP(1.0f - (rb->get_fsr_sharpness() / 2.0f), 0.0f, 1.0f);
				params.color = rb->get_internal_texture(v);
				params.depth = rb->get_depth_texture(v);
				params.velocity = rb->get_velocity_buffer(false, v);
				params.reactive = p_render_data->water_temporal_reactivity[v].is_valid() ? p_render_data->water_temporal_reactivity[v] : rb->get_internal_texture_reactive(v);
				params.exposure = exposure;
				params.output = rb->get_upscaled_texture(v);
				params.z_near = p_render_data->scene_data->z_near;
				params.z_far = p_render_data->scene_data->z_far;
				params.fovy = fovy;
				params.jitter = jitter;
				params.delta_time = float(time_step);
				params.reset_accumulation = reset_history || p_render_data->water_reset_history;

				Projection correction;
				correction.set_depth_correction(true, true, false);

				const Projection &prev_proj = p_render_data->scene_data->prev_cam_projection;
				const Projection &cur_proj = p_render_data->scene_data->cam_projection;
				const Transform3D &prev_transform = p_render_data->scene_data->prev_cam_transform;
				const Transform3D &cur_transform = p_render_data->scene_data->cam_transform;
				params.reprojection = (correction * prev_proj) * prev_transform.affine_inverse() * cur_transform * (correction * cur_proj).inverse();

				fsr2_effect->upscale(params);
				if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_REJECTED_HISTORY) {
					fsr2_effect->rejected_history(params.context, RendererRD::TAA::rejected_history_texture(rb, v), params.internal_size);
				}
			}

			RD::get_singleton()->draw_command_end_label();
		} else if (scale_type == SCALE_MFX) {
#ifdef METAL_MFXTEMPORAL_ENABLED
			bool reset = rb_data->ensure_mfx_temporal(mfx_temporal_effect);

			RID exposure;
			if (RSG::camera_attributes->camera_attributes_uses_auto_exposure(p_render_data->camera_attributes)) {
				exposure = luminance->get_current_luminance_buffer(rb);
			}

			RD::get_singleton()->draw_command_begin_label("MetalFX Temporal");
			Vector2 jitter = p_render_data->scene_data->taa_jitter * Vector2(rb->get_internal_size()) * 0.5f;

			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				RendererRD::MFXTemporalEffect::Params params;
				params.src = rb->get_internal_texture(v);
				params.depth = rb->get_depth_texture(v);
				params.motion = rb->get_velocity_buffer(false, v);
				params.exposure = exposure;
				params.dst = rb->get_upscaled_texture(v);
				params.jitter_offset = jitter;
				params.reset = reset || reset_history;

				mfx_temporal_effect->process(rb_data->get_mfx_temporal_context(), params);
			}

			RD::get_singleton()->draw_command_end_label();
#endif
		} else if (using_taa) {
			RD::get_singleton()->draw_command_begin_label("TAA");
			RENDER_TIMESTAMP("TAA");
			RID average_luminance;
			float exposure_scale = 0.0f;
			if (GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/taa_use_exposure")) {
				exposure_scale = p_render_data->environment.is_valid() ? environment_get_exposure(p_render_data->environment) : 1.0f;
				if (RSG::camera_attributes->camera_attributes_uses_auto_exposure(p_render_data->camera_attributes)) {
					average_luminance = luminance->get_current_luminance_buffer(rb);
				}
				exposure_scale *= average_luminance.is_valid() ? RSG::camera_attributes->camera_attributes_get_auto_exposure_scale(p_render_data->camera_attributes) : rb->get_luminance_multiplier();
			}
			taa->process(rb, rb->get_base_data_format(), p_render_data->scene_data->z_near, p_render_data->scene_data->z_far, GLOBAL_GET_CACHED(bool, "rendering/anti_aliasing/quality/garden_taa"), reset_history || p_render_data->water_reset_history, get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_REJECTED_HISTORY, p_render_data->water_temporal_reactivity, average_luminance, exposure_scale, float(time_step));
			RD::get_singleton()->draw_command_end_label();
		}
	}

	if (rb_data.is_valid()) {
		_debug_draw_cluster(rb);

		RENDER_TIMESTAMP("Tonemap");

		_render_buffers_post_process_and_tonemap(p_render_data);
	}

	if (rb_data.is_valid()) {
		_render_buffers_debug_draw(p_render_data);

		if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_SDFGI && rb->has_custom_data(RB_SCOPE_SDFGI)) {
			Ref<RendererRD::GI::SDFGI> sdfgi = rb->get_custom_data(RB_SCOPE_SDFGI);
			Vector<RID> view_rids;

			// SDFGI renders at internal resolution, need to check if our debug correctly supports outputting upscaled.
			Size2i size = rb->get_internal_size();
			RID source_texture = rb->get_internal_texture();
			for (uint32_t v = 0; v < rb->get_view_count(); v++) {
				view_rids.push_back(rb->get_internal_texture(v));
			}

			sdfgi->debug_draw(p_render_data->scene_data->view_count, p_render_data->scene_data->view_projection, p_render_data->scene_data->cam_transform, size.x, size.y, rb->get_render_target(), source_texture, view_rids);
		}
	}
	if (unlikely(grfc_time)) {
		const uint64_t grfc_t6 = OS::get_singleton()->get_ticks_usec();
		if (garden_rfc_stall_usec > 0 && (grfc_t6 - grfc_t0) >= garden_rfc_stall_usec) {
			print_line(vformat("[GARDEN_RFC_STALL] total=%.2fms setup=%.2fms fill=%.2fms prepass=%.2fms pre_op=%.2fms opaque_post=%.2fms",
					(double)(grfc_t6 - grfc_t0) * 0.001,
					(double)(grfc_t1 - grfc_t0) * 0.001,
					(double)(grfc_t2 - grfc_t1) * 0.001,
					(double)(grfc_t3 - grfc_t2) * 0.001,
					(double)(grfc_t4 - grfc_t3) * 0.001,
					(double)(grfc_t6 - grfc_t4) * 0.001));
			print_line(vformat("[GARDEN_FILL_SPLIT] changed=%d in %.2fms pipelines=%.2fms kept=%.2fms left=%d loop=%.2fms objects=%d in_turn=%d | shadows: changed=%d in %.2fms pipelines=%.2fms loop=%.2fms surfaces=%d fill=%.2fms sort=%.2fms data=%.2fms draw=%.2fms",
					fill_before_shadows.changed_objects, fill_before_shadows.changed_usec * 0.001, fill_before_shadows.pipelines_usec * 0.001, fill_before_shadows.kept_usec * 0.001, fill_before_shadows.left_kept, fill_before_shadows.loop_usec * 0.001, (int64_t)p_render_data->instances->size(), fill_before_shadows.in_turn,
					fill_times.changed_objects, fill_times.changed_usec * 0.001, fill_times.pipelines_usec * 0.001, fill_times.loop_usec * 0.001,
					fill_times.shadow_surfaces, fill_times.shadow_fill_usec * 0.001, fill_times.shadow_sort_usec * 0.001, fill_times.shadow_data_usec * 0.001, fill_times.shadow_draw_usec * 0.001));
		}
		if (garden_rcpu_split && !is_reflection_probe) {
			static uint64_t s_win = 0, s_n = 0, s_tot = 0, s_set = 0, s_fill = 0, s_vbd = 0, s_pre = 0, s_preop = 0, s_vbr = 0, s_op = 0, s_post = 0, s_list = 0, s_sort = 0, s_inst = 0, s_wait = 0, s_alpha = 0, s_before_alpha = 0;
			if (s_win == 0) {
				s_win = grfc_t6;
			}
			const uint64_t vbd_us = (grfc_t_vbd1 >= grfc_t_vbd0) ? (grfc_t_vbd1 - grfc_t_vbd0) : 0;
			const uint64_t vbr_us = (grfc_t_vbr1 >= grfc_t_vbr0) ? (grfc_t_vbr1 - grfc_t_vbr0) : 0;
			const uint64_t pre_tot = (grfc_t3 >= grfc_t2) ? (grfc_t3 - grfc_t2) : 0;
			const uint64_t op_tot = (grfc_t_op1 >= grfc_t4) ? (grfc_t_op1 - grfc_t4) : 0;
			s_tot += (grfc_t6 - grfc_t0);
			s_set += (grfc_t1 - grfc_t0);
			s_fill += (grfc_t2 - grfc_t1);
			s_list += (grfc_t_list - grfc_t1);
			s_sort += (grfc_t_sort - grfc_t_list);
			s_inst += p_render_data->instances->size();
			s_wait += grfc_t_wait1 - grfc_t_wait0;
			s_alpha += grfc_t_alpha1 - grfc_t_alpha0;
			s_before_alpha += grfc_t_op1 > 0 ? grfc_t_alpha0 - grfc_t_op1 : 0;
			s_vbd += vbd_us;
			s_pre += (pre_tot >= vbd_us) ? (pre_tot - vbd_us) : 0;
			s_preop += (grfc_t4 - grfc_t3);
			s_vbr += vbr_us;
			s_op += (op_tot >= vbr_us) ? (op_tot - vbr_us) : 0;
			s_post += (grfc_t_op1 > 0 && grfc_t6 >= grfc_t_op1) ? (grfc_t6 - grfc_t_op1) : (grfc_t6 - grfc_t4);
			s_n++;
			if (grfc_t6 - s_win >= 1000000u) {
				const double inv = 0.001 / (double)MAX(s_n, 1u);
				print_line(vformat("[GARDEN_RCPU_SPLIT] win_ms=%.0f f=%d tot=%.3f setup=%.3f fill=%.3f vbd=%.3f pre=%.3f preop=%.3f vbr=%.3f op=%.3f post=%.3f op_el=%d fill_list=%.3f fill_sort=%.3f fill_data=%.3f instances=%d fill_wait=%.3f before_alpha=%.3f alpha=%.3f",
						(double)(grfc_t6 - s_win) * 0.001, (int)s_n,
						s_tot * inv, s_set * inv, s_fill * inv, s_vbd * inv, s_pre * inv, s_preop * inv, s_vbr * inv, s_op * inv, s_post * inv,
						(int)render_list[RENDER_LIST_OPAQUE].elements.size(),
						s_list * inv, s_sort * inv, (s_fill - s_list - s_sort) * inv, (int64_t)(s_inst / MAX(s_n, 1u)), s_wait * inv, s_before_alpha * inv, s_alpha * inv));
				uint32_t skinned = 0;
				uint32_t multimesh = 0;
				uint32_t particles = 0;
				uint32_t draws = 0;
				for (const GeometryInstanceSurfaceDataCache *surf : render_list[RENDER_LIST_OPAQUE].elements) {
					skinned += surf->owner->mesh_instance.is_valid();
					multimesh += surf->owner->data->base_type == RSE::INSTANCE_MULTIMESH;
					particles += surf->owner->data->base_type == RSE::INSTANCE_PARTICLES;
				}
				const LocalVector<RenderElementInfo> &infos = render_list[RENDER_LIST_OPAQUE].element_info;
				for (uint32_t i = 0; i < infos.size(); i += MAX(1u, uint32_t(infos[i].repeat))) {
					draws++;
				}
				print_line(vformat("[GARDEN_OPAQUE_KINDS] opaque=%d skinned=%d multimesh=%d particles=%d draws=%d motion=%d alpha=%d depth_pass=%d depth_mode=%d unified_hiz=%d visbuf=%d",
						(int64_t)render_list[RENDER_LIST_OPAQUE].elements.size(), skinned, multimesh, particles, draws,
						(int64_t)render_list[RENDER_LIST_MOTION].elements.size(), (int64_t)render_list[RENDER_LIST_ALPHA].elements.size(),
						int(depth_pre_pass), int(depth_pass_mode), int(using_unified_hiz), int(visbuf_active)));
				const RendererRD::MeshStorage *meshes = RendererRD::MeshStorage::get_singleton();
				HashMap<RID, uint64_t> by_mesh;
				uint64_t drawn = 0;
				uint64_t full_detail = 0;
				uint64_t without_lods = 0;
				uint64_t skinned_drawn = 0;
				uint32_t indirect = 0;
				for (uint32_t i = 0; i < infos.size(); i++) {
					const GeometryInstanceSurfaceDataCache *surf = render_list[RENDER_LIST_OPAQUE].elements[i];
					if (surf->indirect_flags & 5u) {
						indirect++;
						continue;
					}
					const uint64_t copies = MAX(1u, surf->owner->instance_count);
					const uint64_t triangles = meshes->mesh_surface_get_lod_index_count(surf->surface, infos[i].lod_index) / 3 * copies;
					drawn += triangles;
					full_detail += meshes->mesh_surface_get_lod_index_count(surf->surface, 0) / 3 * copies;
					without_lods += meshes->mesh_surface_get_lod_count(surf->surface) == 0 ? triangles : 0;
					skinned_drawn += surf->owner->mesh_instance.is_valid() ? triangles : 0;
					const RSE::InstanceType kind = surf->owner->data->base_type;
					if (kind != RSE::INSTANCE_MESH && kind != RSE::INSTANCE_MULTIMESH) {
						continue;
					}
					const RID base = surf->owner->data->base;
					by_mesh[kind == RSE::INSTANCE_MULTIMESH ? meshes->multimesh_get_mesh(base) : base] += triangles;
				}
				String heaviest;
				for (int i = 0; i < 12 && !by_mesh.is_empty(); i++) {
					HashMap<RID, uint64_t>::Iterator most = by_mesh.begin();
					for (HashMap<RID, uint64_t>::Iterator E = by_mesh.begin(); E; ++E) {
						if (E->value > most->value) {
							most = E;
						}
					}
					heaviest += vformat(" | %d %s", (int64_t)most->value, RSG::mesh_storage->mesh_get_path(most->key));
					by_mesh.remove(most);
				}
				print_line(vformat("[GARDEN_TRIANGLES] drawn=%d full_detail=%d without_lods=%d skinned=%d indirect_draws=%d", (int64_t)drawn, (int64_t)full_detail, (int64_t)without_lods, (int64_t)skinned_drawn, indirect) + heaviest);
				using Surface = GeometryInstanceSurfaceDataCache;
				static const uint32_t reader_flags[5] = { Surface::FLAG_USES_SUBSURFACE_SCATTERING, Surface::FLAG_USES_SCREEN_TEXTURE, Surface::FLAG_USES_DEPTH_TEXTURE, Surface::FLAG_USES_BACK_DEPTH_TEXTURE, UINT32_MAX };
				static const char *reader_names[5] = { "skin_light", "screen_copy", "depth_copy", "back_faces", "all" };
				String readers;
				for (int k = 0; k < 5; k++) {
					HashMap<String, Pair<uint32_t, float>> by_shader;
					for (RenderListType list : { RENDER_LIST_OPAQUE, RENDER_LIST_MOTION, RENDER_LIST_ALPHA }) {
						for (const Surface *surf : render_list[list].elements) {
							if (surf->flags & reader_flags[k]) {
								Pair<uint32_t, float> &entry = by_shader[surf->shader->path];
								entry.second = entry.first == 0 ? surf->owner->depth : MIN(entry.second, surf->owner->depth);
								entry.first++;
							}
						}
					}
					readers += vformat(" | %s", reader_names[k]);
					for (const KeyValue<String, Pair<uint32_t, float>> &E : by_shader) {
						readers += vformat(" [%s n=%d nearest=%.1fm]", E.key, (int64_t)E.value.first, (double)E.value.second);
					}
				}
				print_line("[GARDEN_PASS_READERS]" + readers);
				s_win = grfc_t6;
				s_n = s_tot = s_set = s_fill = s_vbd = s_pre = s_preop = s_vbr = s_op = s_post = s_list = s_sort = s_inst = s_wait = s_alpha = s_before_alpha = 0;
			}
		}
	}
}

void RenderForwardClustered::_render_shadow_pass(RID p_light, RID p_shadow_atlas, int p_pass, const PagedArray<RenderGeometryInstance *> &p_instances, float p_lod_distance_multiplier, float p_screen_mesh_lod_threshold, bool p_open_pass, bool p_close_pass, bool p_clear_region, RenderingServerTypes::RenderInfo *p_render_info, const Size2i &p_viewport_size, const Transform3D &p_main_cam_transform, float p_range_scale) {
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();

	ERR_FAIL_COND(!light_storage->owns_light_instance(p_light));

	RID base = light_storage->light_instance_get_base_light(p_light);

	Rect2i atlas_rect;
	uint32_t atlas_size = 1;
	RID atlas_fb;

	bool reverse_cull_face = light_storage->light_get_reverse_cull_face_mode(base);
	bool using_dual_paraboloid = false;
	bool using_dual_paraboloid_flip = false;
	Vector2i dual_paraboloid_offset;
	RID render_fb;
	RID render_texture;
	float zfar;

	bool use_pancake = false;
	bool render_cubemap = false;
	bool finalize_cubemap = false;

	bool flip_y = false;

	Projection light_projection;
	Transform3D light_transform;

	const ShadowFade shadow_fade = light_storage->light_get_type(base) == RSE::LIGHT_DIRECTIONAL ? SHADOW_FADE_FULL : SHADOW_FADE_INSTANCE;

	if (light_storage->light_get_type(base) == RSE::LIGHT_DIRECTIONAL) {
		//set pssm stuff
		uint64_t last_scene_shadow_pass = light_storage->light_instance_get_shadow_pass(p_light);
		if (last_scene_shadow_pass != get_scene_pass()) {
			light_storage->light_instance_set_directional_rect(p_light, light_storage->get_directional_shadow_rect());
			light_storage->directional_shadow_increase_current_light();
			light_storage->light_instance_set_shadow_pass(p_light, get_scene_pass());
		}

		use_pancake = light_storage->light_get_param(base, RSE::LIGHT_PARAM_SHADOW_PANCAKE_SIZE) > 0;
		const int transform_pass = scene_state.shadow_cache_override.transform_pass >= 0 ? scene_state.shadow_cache_override.transform_pass : p_pass;
		light_projection = light_storage->light_instance_get_shadow_camera(p_light, transform_pass);
		light_transform = light_storage->light_instance_get_shadow_transform(p_light, transform_pass);

		atlas_rect = light_storage->light_instance_get_directional_rect(p_light);

		if (light_storage->light_directional_get_shadow_mode(base) == RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS) {
			atlas_rect.size.width /= 2;
			atlas_rect.size.height /= 2;

			if (p_pass == 1) {
				atlas_rect.position.x += atlas_rect.size.width;
			} else if (p_pass == 2) {
				atlas_rect.position.y += atlas_rect.size.height;
			} else if (p_pass == 3) {
				atlas_rect.position += atlas_rect.size;
			}
		} else if (light_storage->light_directional_get_shadow_mode(base) == RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_2_SPLITS) {
			atlas_rect.size.height /= 2;

			if (p_pass == 0) {
			} else {
				atlas_rect.position.y += atlas_rect.size.height;
			}
		}

		float directional_shadow_size = light_storage->directional_shadow_get_size();
		Rect2 atlas_rect_norm = atlas_rect;
		atlas_rect_norm.position /= directional_shadow_size;
		atlas_rect_norm.size /= directional_shadow_size;
		light_storage->light_instance_set_directional_shadow_atlas_rect(p_light, p_pass, atlas_rect_norm);
		if (scene_state.shadow_cache_override.one_zone && scene_state.shadow_cache_override.override_fb.is_valid()) {
			atlas_rect.position = Point2i();
		}

		zfar = RSG::light_storage->light_get_param(base, RSE::LIGHT_PARAM_RANGE);

		render_fb = scene_state.shadow_cache_override.override_fb.is_valid() ? scene_state.shadow_cache_override.override_fb : light_storage->direction_shadow_get_fb();
		render_texture = RID();
		flip_y = true;

	} else {
		//set from shadow atlas

		ERR_FAIL_COND(!light_storage->owns_shadow_atlas(p_shadow_atlas));
		ERR_FAIL_COND(!light_storage->shadow_atlas_owns_light_instance(p_shadow_atlas, p_light));

		RSG::light_storage->shadow_atlas_update(p_shadow_atlas);

		uint32_t key = light_storage->shadow_atlas_get_light_instance_key(p_shadow_atlas, p_light);

		uint32_t quadrant = (key >> RendererRD::LightStorage::QUADRANT_SHIFT) & 0x3;
		uint32_t shadow = key & RendererRD::LightStorage::SHADOW_INDEX_MASK;
		uint32_t subdivision = light_storage->shadow_atlas_get_quadrant_subdivision(p_shadow_atlas, quadrant);

		ERR_FAIL_INDEX((int)shadow, light_storage->shadow_atlas_get_quadrant_shadow_size(p_shadow_atlas, quadrant));

		uint32_t shadow_atlas_size = light_storage->shadow_atlas_get_size(p_shadow_atlas);
		uint32_t quadrant_size = shadow_atlas_size >> 1;

		atlas_rect.position.x = (quadrant & 1) * quadrant_size;
		atlas_rect.position.y = (quadrant >> 1) * quadrant_size;

		uint32_t shadow_size = (quadrant_size / subdivision);
		atlas_rect.position.x += (shadow % subdivision) * shadow_size;
		atlas_rect.position.y += (shadow / subdivision) * shadow_size;

		atlas_rect.size.width = shadow_size;
		atlas_rect.size.height = shadow_size;

		zfar = light_storage->light_get_param(base, RSE::LIGHT_PARAM_RANGE);

		if (light_storage->light_get_type(base) == RSE::LIGHT_OMNI) {
			bool wrap = (shadow + 1) % subdivision == 0;
			dual_paraboloid_offset = wrap ? Vector2i(1 - subdivision, 1) : Vector2i(1, 0);

			if (!scene_state.shadow_cache_override.force_dual_paraboloid && light_storage->light_omni_get_shadow_mode(base) == RSE::LIGHT_OMNI_SHADOW_CUBE) {
				render_texture = light_storage->get_cubemap(shadow_size / 2);
				render_fb = light_storage->get_cubemap_fb(shadow_size / 2, p_pass);

				light_projection = light_storage->light_instance_get_shadow_camera(p_light, p_pass);
				light_transform = light_storage->light_instance_get_shadow_transform(p_light, p_pass);
				render_cubemap = true;
				finalize_cubemap = p_pass == 5;
				atlas_fb = scene_state.shadow_cache_override.override_fb.is_valid() ? scene_state.shadow_cache_override.override_fb : light_storage->shadow_atlas_get_fb(p_shadow_atlas);

				atlas_size = shadow_atlas_size;

				if (p_pass == 0) {
					RENDER_TIMESTAMP("Render OmniLight Shadows");
					_render_shadow_begin();
				}

			} else {
				atlas_rect.position += p_pass * atlas_rect.size * dual_paraboloid_offset;

				atlas_rect.position.x += 1;
				atlas_rect.position.y += 1;
				atlas_rect.size.x -= 2;
				atlas_rect.size.y -= 2;

				light_projection = light_storage->light_instance_get_shadow_camera(p_light, 0);
				light_transform = light_storage->light_instance_get_shadow_transform(p_light, 0);

				using_dual_paraboloid = true;
				using_dual_paraboloid_flip = p_pass == 1;
				render_fb = scene_state.shadow_cache_override.override_fb.is_valid() ? scene_state.shadow_cache_override.override_fb : light_storage->shadow_atlas_get_fb(p_shadow_atlas);
				flip_y = true;
			}

		} else if (light_storage->light_get_type(base) == RSE::LIGHT_SPOT) {
			light_projection = light_storage->light_instance_get_shadow_camera(p_light, 0);
			light_transform = light_storage->light_instance_get_shadow_transform(p_light, 0);

			render_fb = scene_state.shadow_cache_override.override_fb.is_valid() ? scene_state.shadow_cache_override.override_fb : light_storage->shadow_atlas_get_fb(p_shadow_atlas);

			flip_y = true;
		} else if (light_storage->light_get_type(base) == RSE::LIGHT_AREA) {
			Vector2 area_size = light_storage->light_area_get_size(base);

			zfar = light_storage->light_get_param(base, RSE::LIGHT_PARAM_RANGE) + area_size.length() / 2.0;

			light_transform = light_storage->light_instance_get_shadow_transform(p_light, 0);

			light_projection = light_storage->light_instance_get_shadow_camera(p_light, 0);

			render_fb = light_storage->shadow_atlas_get_fb(p_shadow_atlas);

			flip_y = true;

			using_dual_paraboloid = true;
		}
	}

	if (render_cubemap) {
		//rendering to cubemap
		_render_shadow_append(render_fb, p_instances, light_projection, light_transform, zfar, 0, 0, reverse_cull_face, false, false, use_pancake, p_lod_distance_multiplier, p_screen_mesh_lod_threshold, Rect2(), false, true, true, true, p_render_info, p_viewport_size, p_main_cam_transform, shadow_fade, p_range_scale);
		if (finalize_cubemap) {
			_render_shadow_process();
			_render_shadow_end();
			RENDER_TIMESTAMP("Copy Cube Shadow To Atlas");
			//reblit
			Rect2 atlas_rect_norm = atlas_rect;
			atlas_rect_norm.position /= float(atlas_size);
			atlas_rect_norm.size /= float(atlas_size);
			copy_effects->copy_cubemap_to_dp(render_texture, atlas_fb, atlas_rect_norm, atlas_rect.size, light_projection.get_z_near(), zfar, false);
			atlas_rect_norm.position += Vector2(dual_paraboloid_offset) * atlas_rect_norm.size;
			copy_effects->copy_cubemap_to_dp(render_texture, atlas_fb, atlas_rect_norm, atlas_rect.size, light_projection.get_z_near(), zfar, true);

			//restore transform so it can be properly used
			light_storage->light_instance_set_shadow_transform(p_light, Projection(), light_storage->light_instance_get_base_transform(p_light), zfar, 0, 0, 0);
		}

	} else {
		//render shadow
		_render_shadow_append(render_fb, p_instances, light_projection, light_transform, zfar, 0, 0, reverse_cull_face, using_dual_paraboloid, using_dual_paraboloid_flip, use_pancake, p_lod_distance_multiplier, p_screen_mesh_lod_threshold, atlas_rect, flip_y, p_clear_region, p_open_pass, p_close_pass, p_render_info, p_viewport_size, p_main_cam_transform, shadow_fade, p_range_scale);
	}
}

void RenderForwardClustered::_render_shadow_begin() {
	scene_state.shadow_passes.clear();
	scene_state.shadow_cache_override = ShadowStaticCacheOverride();
	RD::get_singleton()->draw_command_begin_label("Shadow Setup");
	_update_render_base_uniform_set();

	render_list[RENDER_LIST_SECONDARY].clear();
	RendererRD::VisbufShadowView::begin_shadows();
	// No need to reset scene_state.curr_gpu_ptr or scene_state.instance_buffer[RENDER_LIST_SECONDARY]
	// because _fill_instance_data will do that if it detects p_offset == 0u.
}

struct SunTileCount {
	enum Why {
		WHY_TYPE,
		WHY_SHADER,
		WHY_NUMBER,
		WHY_ADOPTED,
		WHY_REBUILD,
		WHY_MAX,
	};
	struct Zone {
		uint32_t passes = 0;
		uint32_t whole = 0;
		uint64_t copied = 0;
		uint64_t drawn = 0;
		uint64_t casters = 0;
		uint64_t moved_by_shader = 0;
		uint32_t why[WHY_MAX] = {};
	};
	Zone zones[DirectionalShadowLiveTiles::CASCADES];
	uint64_t begin = 0;
	int zone = 0;

	static bool is_on() {
		static const bool on = !OS::get_singleton()->get_environment("GARDEN_SUN_TILES").is_empty();
		return on;
	}
	void because(Why p_why) {
		zones[zone].why[p_why]++;
	}
	void end_pass(uint64_t p_copied, uint64_t p_drawn) {
		Zone &z = zones[zone];
		z.passes++;
		z.whole += p_copied == DirectionalShadowLiveTiles::ALL;
		for (uint64_t t = p_copied; t != 0; t &= t - 1) {
			z.copied++;
		}
		for (uint64_t t = p_drawn; t != 0; t &= t - 1) {
			z.drawn++;
		}
		const uint64_t now = OS::get_singleton()->get_ticks_usec();
		if (now - begin < 2000000) {
			return;
		}
		begin = now;
		const DirectionalShadowTileStore &store = RendererRD::LightStorage::get_singleton()->directional_shadow_get_tile_store();
		String text = vformat("[GARDEN_SUN_TILES] kept_apart=%d of %d", store.get_used_slots(), store.slot_count);
		for (int i = 0; i < DirectionalShadowLiveTiles::CASCADES; i++) {
			Zone &c = zones[i];
			if (c.passes > 0) {
				const double n = c.passes;
				text += vformat(" zone%d passes=%d whole=%d copied=%.1f drawn=%.1f casters=%.1f by_shader=%.1f why(type=%d shader=%d number=%d adopted=%d rebuild=%d)", i, c.passes, c.whole, c.copied / n, c.drawn / n, c.casters / n, c.moved_by_shader / n, c.why[0], c.why[1], c.why[2], c.why[3], c.why[4]);
			}
			c = Zone();
		}
		print_line(text);
	}
};

static SunTileCount sun_tile_count;

uint64_t RenderForwardClustered::_get_shadow_caster_tiles(const PagedArray<RenderGeometryInstance *> &p_casters, const Projection &p_camera, const Transform3D &p_to_light) const {
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	uint64_t tiles = 0;
	for (uint64_t i = 0; i < p_casters.size() && tiles != DirectionalShadowLiveTiles::ALL; i++) {
		const GeometryInstanceForwardClustered *inst = static_cast<const GeometryInstanceForwardClustered *>(p_casters[i]);
		if (inst->data->base_type != RSE::INSTANCE_MESH && inst->data->base_type != RSE::INSTANCE_MULTIMESH) {
			sun_tile_count.because(SunTileCount::WHY_TYPE);
			return DirectionalShadowLiveTiles::ALL;
		}
		real_t margin = 0.25;
		real_t reach = inst->mesh_instance.is_valid() ? DirectionalShadowLiveTiles::POSE_REACH : 0.0;
		for (const GeometryInstanceSurfaceDataCache *surf = inst->surface_caches; surf; surf = surf->next) {
			const SceneShaderForwardClustered::ShaderData *shader = surf->shader_shadow;
			if (!shader) {
				continue;
			}
			if (shader->uses_position || shader->writes_modelview_or_projection || shader->uses_point_size) {
				sun_tile_count.because(SunTileCount::WHY_SHADER);
				return DirectionalShadowLiveTiles::ALL;
			}
			if (shader->uses_vertex) {
				margin = DirectionalShadowLiveTiles::get_vertex_margin(p_camera);
				reach = DirectionalShadowLiveTiles::VERTEX_REACH;
			}
		}
		AABB box = inst->transformed_aabb;
		if (inst->data->base_type == RSE::INSTANCE_MULTIMESH) {
			box.merge_with(inst->transform.xform(mesh_storage->multimesh_get_aabb(inst->data->base)));
		}
		const uint64_t own_tiles = DirectionalShadowLiveTiles::get_box_tiles(p_camera, p_to_light, box.grow(reach), margin);
		tiles |= own_tiles;
		sun_tile_count.zones[sun_tile_count.zone].casters++;
		sun_tile_count.zones[sun_tile_count.zone].moved_by_shader += margin > 0.25;
		if (own_tiles == DirectionalShadowLiveTiles::ALL) {
			sun_tile_count.because(SunTileCount::WHY_NUMBER);
		}
	}
	return tiles;
}

bool RenderForwardClustered::_live_shadow_zone_rests(const RenderShadowData &p_shadow) const {
	const int interval_msec = GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/moving_casters_interval_ms");
	if (interval_msec <= 0 || !p_shadow.static_cache_hit || p_shadow.static_cache_rebuild || p_shadow.static_cache_append || p_shadow.static_cache_adopt || p_shadow.static_cache_tiles.has_area()) {
		return false;
	}
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	if (light_storage->directional_shadow_get_tile_store().active) {
		return false;
	}
	const int first_split = GLOBAL_GET_CACHED(int, "rendering/lights_and_shadows/directional_shadow/moving_casters_interval_from_split");
	return light_storage->directional_shadow_get_live_tiles().rests(p_shadow.pass, first_split, OS::get_singleton()->get_ticks_usec(), uint64_t(interval_msec) * 1000);
}

void RenderForwardClustered::_update_live_shadow_tiles(const RenderShadowData &p_shadow, bool p_adopted) {
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	ShadowStaticCacheOverride &shadow = scene_state.shadow_cache_override;
	DirectionalShadowLiveTiles &live = light_storage->directional_shadow_get_live_tiles();
	const bool has_parts = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/copy_changed_tiles") && shadow.copy_from_tex.is_valid() && p_shadow.pass < DirectionalShadowLiveTiles::CASCADES && light_storage->directional_shadow_get_count() == 1 && light_storage->light_directional_get_shadow_mode(light_storage->light_instance_get_base_light(p_shadow.light)) == RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS;
	const DirectionalShadowTileStore &store = light_storage->directional_shadow_get_tile_store();
	if (!has_parts && !store.active) {
		live.mark_all();
		return;
	}
	const Projection camera = light_storage->light_instance_get_shadow_camera(p_shadow.light, p_shadow.pass);
	const Transform3D to_light = light_storage->light_instance_get_shadow_transform(p_shadow.light, p_shadow.pass).affine_inverse();
	sun_tile_count.zone = p_shadow.pass;
	if (store.active) {
		KeptShadowTiles &kept = shadow.kept_tiles;
		kept.cascade = p_shadow.pass;
		kept.drawn_whole = p_adopted || p_shadow.static_cache_rebuild;
		kept.drawn_parts = p_shadow.static_cache_append || p_shadow.static_cache_tiles.has_area();
		if (p_shadow.instances.size() > 0) {
			kept.covered = has_parts ? MAX(_get_shadow_caster_tiles(p_shadow.instances, camera, to_light), uint64_t(1)) : DirectionalShadowLiveTiles::ALL;
			shadow.tiles = has_parts ? DirectionalShadowLiveTiles::get_enclosing_rect(kept.covered) : Rect2i();
		}
		shadow.copy_from_tex = RID();
		shadow.copy_to_tex = RID();
		shadow.copy_together = true;
		if (unlikely(SunTileCount::is_on())) {
			sun_tile_count.end_pass(kept.drawn_whole ? 0 : store.held[p_shadow.pass], kept.covered);
		}
		return;
	}
	uint64_t &stale = live.stale[p_shadow.pass];
	if (p_adopted || p_shadow.static_cache_rebuild) {
		sun_tile_count.because(p_adopted ? SunTileCount::WHY_ADOPTED : SunTileCount::WHY_REBUILD);
		stale = DirectionalShadowLiveTiles::ALL;
	} else if (p_shadow.static_cache_tiles.has_area()) {
		stale |= DirectionalShadowLiveTiles::get_rect_tiles(p_shadow.static_cache_tiles);
	} else if (p_shadow.static_cache_append) {
		stale |= _get_shadow_caster_tiles(p_shadow.static_instances, camera, to_light);
	}
	shadow.copy_tiles = live.take(p_shadow.pass);
	shadow.copy_together = true;
	if (p_shadow.instances.size() > 0) {
		stale = _get_shadow_caster_tiles(p_shadow.instances, camera, to_light);
		stale = MAX(stale, uint64_t(1));
		shadow.tiles = DirectionalShadowLiveTiles::get_enclosing_rect(stale);
	}
	if (unlikely(SunTileCount::is_on())) {
		sun_tile_count.end_pass(shadow.copy_tiles, p_shadow.instances.size() > 0 ? stale : 0);
	}
}

void RenderForwardClustered::_limit_shadow_pass_to_tiles(SceneState::ShadowPass &r_shadow_pass) const {
	r_shadow_pass.copy_tiles = scene_state.shadow_cache_override.copy_tiles;
	r_shadow_pass.copy_together = scene_state.shadow_cache_override.copy_together;
	r_shadow_pass.kept_tiles = scene_state.shadow_cache_override.kept_tiles;
	const Rect2i &tiles = scene_state.shadow_cache_override.tiles;
	if (tiles.has_area()) {
		r_shadow_pass.viewport = r_shadow_pass.rect;
		r_shadow_pass.rect = DirectionalCascadeCache::get_tile_pixels(tiles, r_shadow_pass.viewport);
	}
}

void RenderForwardClustered::_render_shadow_append(RID p_framebuffer, const PagedArray<RenderGeometryInstance *> &p_instances, const Projection &p_projection, const Transform3D &p_transform, float p_zfar, float p_bias, float p_normal_bias, bool p_reverse_cull_face, bool p_use_dp, bool p_use_dp_flip, bool p_use_pancake, float p_lod_distance_multiplier, float p_screen_mesh_lod_threshold, const Rect2i &p_rect, bool p_flip_y, bool p_clear_region, bool p_begin, bool p_end, RenderingServerTypes::RenderInfo *p_render_info, const Size2i &p_viewport_size, const Transform3D &p_main_cam_transform, ShadowFade p_shadow_fade, float p_range_scale) {
	SceneState::ShadowPass shadow_pass{};

	if (p_instances.size() == 0) {
		shadow_pass.element_from = render_list[RENDER_LIST_SECONDARY].elements.size();
		shadow_pass.element_count = 0;
		shadow_pass.framebuffer = p_framebuffer;
		shadow_pass.copy_from_tex = scene_state.shadow_cache_override.copy_from_tex;
		shadow_pass.copy_to_tex = scene_state.shadow_cache_override.copy_to_tex;
		shadow_pass.copies_one_zone = scene_state.shadow_cache_override.one_zone;
		shadow_pass.clear_depth = p_begin || p_clear_region;
		shadow_pass.rect = p_rect;
		_limit_shadow_pass_to_tiles(shadow_pass);
		scene_state.shadow_passes.push_back(shadow_pass);
		return;
	}

	RenderSceneDataRD scene_data;
	scene_data.flip_y = !p_flip_y; // Q: Why is this inverted? Do we assume flip in shadow logic?
	scene_data.cam_projection = p_projection;
	scene_data.cam_transform = p_transform;
	scene_data.view_projection[0] = p_projection;
	scene_data.z_far = p_zfar;
	scene_data.z_near = 0.0;
	scene_data.lod_distance_multiplier = p_lod_distance_multiplier;
	scene_data.dual_paraboloid_side = p_use_dp_flip ? -1 : 1;
	scene_data.opaque_prepass_threshold = 0.1f;
	scene_data.time = time;
	scene_data.time_step = time_step;
	scene_data.main_cam_transform = p_main_cam_transform;
	scene_data.visibility_range_scale = p_range_scale;
	scene_data.shadow_pass = true;

	RenderDataRD render_data;
	render_data.scene_data = &scene_data;
	render_data.cluster_size = 1;
	render_data.cluster_max_elements = 32;
	render_data.instances = &p_instances;
	render_data.render_info = p_render_info;

	Size2i screen_size = RD::get_singleton()->framebuffer_get_size(p_framebuffer);
	Size2i viewport_size = p_rect.size;
	if (viewport_size == Size2()) {
		viewport_size = screen_size;
	}
	uint32_t uniform_buffer_index = _setup_environment(&render_data, true, screen_size, viewport_size, Color(), false, false, p_use_pancake);

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_DISABLE_LOD) {
		scene_data.screen_mesh_lod_threshold = 0.0;
	} else {
		scene_data.screen_mesh_lod_threshold = p_screen_mesh_lod_threshold;
		const float kept_detail_texels = GLOBAL_GET_CACHED(float, "rendering/lights_and_shadows/directional_shadow/kept_detail_texels");
		if (kept_detail_texels > 0.0f && p_screen_mesh_lod_threshold > 0.0f && p_shadow_fade == SHADOW_FADE_FULL && scene_state.shadow_cache_override.override_fb.is_valid()) {
			scene_data.lod_ignores_distance = true;
			scene_data.lod_distance_multiplier = Math::abs(p_projection.get_lod_multiplier());
			scene_data.screen_mesh_lod_threshold = kept_detail_texels / float(MAX(viewport_size.width, 1));
		}
	}

	PassMode pass_mode = p_use_dp ? PASS_MODE_SHADOW_DP : PASS_MODE_SHADOW;

	uint32_t render_list_from = render_list[RENDER_LIST_SECONDARY].elements.size();
	const uint64_t fill_from_usec = unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() : 0;
	visbuf_shadow_open = p_shadow_fade == SHADOW_FADE_FULL && !p_use_dp && RendererRD::VisbufShadowView::begin_round();
	_fill_render_list(RENDER_LIST_SECONDARY, &render_data, pass_mode, false, false, false, true, p_shadow_fade);
	if (visbuf_shadow_open) {
		visbuf_shadow_open = false;
		shadow_pass.visbuf_round = _end_visbuf_shadow_round(scene_data, viewport_size, p_flip_y != p_reverse_cull_face, p_use_pancake);
	}
	uint32_t render_list_size = render_list[RENDER_LIST_SECONDARY].elements.size() - render_list_from;
	normal_draw_notes.shadow_lists++;
	normal_draw_notes.shadow_surfaces += render_list_size;
	const uint64_t sort_from_usec = unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() : 0;
	render_list[RENDER_LIST_SECONDARY].sort_by_shadow_key_range(render_list_from, render_list_size);
	const uint64_t data_from_usec = unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() : 0;
	_fill_instance_data(RENDER_LIST_SECONDARY, p_render_info ? p_render_info->info[RSE::VIEWPORT_RENDER_INFO_TYPE_SHADOW] : (int *)nullptr, render_list_from, render_list_size, false, true);
	if (unlikely(fill_times.enabled)) {
		fill_times.shadow_surfaces += render_list_size;
		fill_times.shadow_fill_usec += sort_from_usec - fill_from_usec;
		fill_times.shadow_sort_usec += data_from_usec - sort_from_usec;
		fill_times.shadow_data_usec += OS::get_singleton()->get_ticks_usec() - data_from_usec;
	}

	{
		//regular forward for now
		bool flip_cull = p_use_dp_flip;
		if (p_flip_y) {
			flip_cull = !flip_cull;
		}

		if (p_reverse_cull_face) {
			flip_cull = !flip_cull;
		}

		shadow_pass.element_from = render_list_from;
		shadow_pass.element_count = render_list_size;
		shadow_pass.flip_cull = flip_cull;
		shadow_pass.pass_mode = pass_mode;

		shadow_pass.rp_uniform_set = RID(); //will be filled later when instance buffer is complete
		shadow_pass.screen_mesh_lod_threshold = scene_data.screen_mesh_lod_threshold;
		shadow_pass.lod_distance_multiplier = scene_data.lod_distance_multiplier;

		shadow_pass.framebuffer = p_framebuffer;
		shadow_pass.copy_from_tex = scene_state.shadow_cache_override.copy_from_tex;
		shadow_pass.copy_to_tex = scene_state.shadow_cache_override.copy_to_tex;
		shadow_pass.copies_one_zone = scene_state.shadow_cache_override.one_zone;
		shadow_pass.clear_depth = p_begin || p_clear_region;
		shadow_pass.rect = p_rect;
		_limit_shadow_pass_to_tiles(shadow_pass);

		shadow_pass.uniform_buffer_index = uniform_buffer_index;

		scene_state.shadow_passes.push_back(shadow_pass);
	}
}

void RenderForwardClustered::_render_shadow_process() {
	RenderingDevice *rd = RenderingDevice::get_singleton();
	const uint32_t element_count = render_list[RENDER_LIST_SECONDARY].elements.size();
	if (element_count > 0 && SceneState::fits_instance_buffers()) {
		scene_state.upload_kept_instance_data(RENDER_LIST_SECONDARY, element_count);
	}
	if (element_count > 0 && scene_state.instance_buffer[RENDER_LIST_SECONDARY].get_size(0u) > 0u) {
		rd->buffer_flush(scene_state.instance_buffer[RENDER_LIST_SECONDARY]._get(0u));
	}

	RENDER_TIMESTAMP("Choose Shadow Clusters");
	RendererRD::VisbufShadowView::classify_rounds();
	RENDER_TIMESTAMP("Set Up Shadow Passes");

	//render shadows one after the other, so this can be done un-barriered and the driver can optimize (as well as allow us to run compute at the same time)

	for (uint32_t i = 0; i < scene_state.shadow_passes.size(); i++) {
		//render passes need to be configured after instance buffer is done, since they need the latest version
		SceneState::ShadowPass &shadow_pass = scene_state.shadow_passes[i];
		if (shadow_pass.element_count == 0) {
			continue;
		}
		shadow_pass.rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_SECONDARY, nullptr, false, RID(), RendererRD::MaterialStorage::get_singleton()->samplers_rd_get_default(), shadow_pass.uniform_buffer_index, false);
	}

	RD::get_singleton()->draw_command_end_label();
}

void RenderForwardClustered::_draw_shadow_pass(SceneState::ShadowPass &r_shadow_pass) {
	if (r_shadow_pass.element_count > 0 || r_shadow_pass.clear_depth) {
		RENDER_TIMESTAMP("Draw Shadow Objects");
		RenderListParameters render_list_parameters(render_list[RENDER_LIST_SECONDARY].elements.ptr() + r_shadow_pass.element_from, render_list[RENDER_LIST_SECONDARY].element_info.ptr() + r_shadow_pass.element_from, r_shadow_pass.element_count, r_shadow_pass.flip_cull, r_shadow_pass.pass_mode, 0, true, false, r_shadow_pass.rp_uniform_set, false, Vector2(), r_shadow_pass.lod_distance_multiplier, r_shadow_pass.screen_mesh_lod_threshold, 1, r_shadow_pass.element_from);
		_render_list_with_draw_list(&render_list_parameters, r_shadow_pass.framebuffer, r_shadow_pass.clear_depth ? RD::DRAW_CLEAR_DEPTH : RD::DRAW_DEFAULT_ALL, Vector<Color>(), 0.0f, 0, r_shadow_pass.rect, r_shadow_pass.viewport);
	}
	if (r_shadow_pass.visbuf_round >= 0) {
		RENDER_TIMESTAMP("Draw Shadow Clusters");
	}
	RendererRD::VisbufShadowView::draw_round(r_shadow_pass.visbuf_round, r_shadow_pass.framebuffer, r_shadow_pass.rect, r_shadow_pass.viewport);
}

void RenderForwardClustered::_render_shadow_end() {
	static const bool garden_rcpu_split = []() -> bool {
		String env = OS::get_singleton() ? OS::get_singleton()->get_environment("OPENCW_RCPU_SPLIT") : String();
		return env == "1" || env == "true" || env == "on";
	}();
	const uint64_t sh_t0 = unlikely(garden_rcpu_split) ? OS::get_singleton()->get_ticks_usec() : 0;
	uint32_t sh_elems = 0;

	RD::get_singleton()->draw_command_begin_label("Shadow Render");
	const uint64_t draw_from_usec = unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() : 0;

	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	for (const SceneState::ShadowPass &shadow_pass : scene_state.shadow_passes) {
		if (shadow_pass.kept_tiles.cascade >= 0) {
			light_storage->directional_shadow_keep_tiles(shadow_pass.kept_tiles, shadow_pass.viewport.has_area() ? shadow_pass.viewport : shadow_pass.rect);
		}
	}
	if (light_storage->directional_shadow_get_tile_store().active) {
		RENDER_TIMESTAMP("Copy Sun Shadow Tiles");
	}
	light_storage->directional_shadow_restore_tiles();

	LocalVector<Rect2i> copy_parts;
	const SceneState::ShadowPass *copies = nullptr;
	for (SceneState::ShadowPass &shadow_pass : scene_state.shadow_passes) {
		sh_elems += shadow_pass.element_count;
		if (shadow_pass.copy_together) {
			if (shadow_pass.kept_tiles.cascade < 0) {
				add_shadow_copy_parts(shadow_pass, copy_parts);
				copies = &shadow_pass;
			}
			continue;
		}
		if (shadow_pass.copy_from_tex.is_valid() && shadow_pass.copy_to_tex.is_valid()) {
			RENDER_TIMESTAMP("Copy Kept Shadow");
		}
		copy_static_shadow_if_needed(shadow_pass, RD::get_singleton());
		_draw_shadow_pass(shadow_pass);
	}
	if (copies) {
		RENDER_TIMESTAMP("Copy Sun Shadow Tiles");
		RD::get_singleton()->texture_copy_parts(copies->copy_from_tex, copies->copy_to_tex, copy_parts);
	}
	light_storage->directional_shadow_save_tiles();
	for (SceneState::ShadowPass &shadow_pass : scene_state.shadow_passes) {
		if (shadow_pass.copy_together) {
			_draw_shadow_pass(shadow_pass);
		}
	}

	RD::get_singleton()->draw_command_end_label();
	fill_times.shadow_draw_usec += unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() - draw_from_usec : 0;
	if (unlikely(garden_rcpu_split)) {
		const uint64_t sh_t1 = OS::get_singleton()->get_ticks_usec();
		static uint64_t s_win = 0, s_n = 0, s_us = 0, s_p = 0, s_el = 0;
		if (s_win == 0) {
			s_win = sh_t1;
		}
		s_us += (sh_t1 - sh_t0);
		s_p += scene_state.shadow_passes.size();
		s_el += sh_elems;
		s_n++;
		if (sh_t1 - s_win >= 1000000u) {
			const double inv = 1.0 / (double)MAX(s_n, 1u);
			print_line(vformat("[GARDEN_SHD_SPLIT] win_ms=%.0f f=%d shd_ms=%.3f passes=%.1f elems=%.1f",
					(double)(sh_t1 - s_win) * 0.001, (int)s_n, s_us * 0.001 * inv, s_p * inv, s_el * inv));
			s_win = sh_t1;
			s_n = s_us = s_p = s_el = 0;
		}
	}
}

void RenderForwardClustered::_render_particle_collider_heightfield(RID p_fb, const Transform3D &p_cam_transform, const Projection &p_cam_projection, const PagedArray<RenderGeometryInstance *> &p_instances) {
	RENDER_TIMESTAMP("Setup GPUParticlesCollisionHeightField3D");

	RD::get_singleton()->draw_command_begin_label("Render Collider Heightfield");

	RenderSceneDataRD scene_data;
	scene_data.flip_y = true;
	scene_data.cam_projection = p_cam_projection;
	scene_data.cam_transform = p_cam_transform;
	scene_data.view_projection[0] = p_cam_projection;
	scene_data.z_near = 0.0;
	scene_data.z_far = p_cam_projection.get_z_far();
	scene_data.dual_paraboloid_side = 0;
	scene_data.opaque_prepass_threshold = 0.0;
	scene_data.time = time;
	scene_data.time_step = time_step;
	scene_data.main_cam_transform = p_cam_transform;
	scene_data.shadow_pass = true; // Not a shadow pass, but should be treated like one.

	RenderDataRD render_data;
	render_data.scene_data = &scene_data;
	render_data.cluster_size = 1;
	render_data.cluster_max_elements = 32;
	render_data.instances = &p_instances;

	_update_render_base_uniform_set();

	Size2i screen_size = RD::get_singleton()->framebuffer_get_size(p_fb);
	uint32_t uniform_buffer_index = _setup_environment(&render_data, true, screen_size, screen_size, Color(), false, false, false);

	PassMode pass_mode = PASS_MODE_SHADOW;

	_fill_render_list(RENDER_LIST_SECONDARY, &render_data, pass_mode);
	render_list[RENDER_LIST_SECONDARY].sort_by_key();
	_fill_instance_data(RENDER_LIST_SECONDARY);

	RID rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_SECONDARY, nullptr, false, RID(), RendererRD::MaterialStorage::get_singleton()->samplers_rd_get_default(), uniform_buffer_index);

	RENDER_TIMESTAMP("Render Collider Heightfield");

	{
		//regular forward for now
		RenderListParameters render_list_params(render_list[RENDER_LIST_SECONDARY].elements.ptr(), render_list[RENDER_LIST_SECONDARY].element_info.ptr(), render_list[RENDER_LIST_SECONDARY].elements.size(), false, pass_mode, 0, true, false, rp_uniform_set);
		_render_list_with_draw_list(&render_list_params, p_fb, RD::DRAW_CLEAR_ALL);
	}
	RD::get_singleton()->draw_command_end_label();
}

void RenderForwardClustered::_render_material(const Transform3D &p_cam_transform, const Projection &p_cam_projection, bool p_cam_orthogonal, const PagedArray<RenderGeometryInstance *> &p_instances, RID p_framebuffer, const Rect2i &p_region, float p_exposure_normalization) {
	RENDER_TIMESTAMP("Setup Rendering 3D Material");

	RD::get_singleton()->draw_command_begin_label("Render 3D Material");

	RenderSceneDataRD scene_data;
	scene_data.cam_projection = p_cam_projection;
	scene_data.cam_transform = p_cam_transform;
	scene_data.view_projection[0] = p_cam_projection;
	scene_data.dual_paraboloid_side = 0;
	scene_data.material_uv2_mode = false;
	scene_data.opaque_prepass_threshold = 0.0f;
	scene_data.emissive_exposure_normalization = p_exposure_normalization;
	scene_data.time = time;
	scene_data.time_step = time_step;
	scene_data.main_cam_transform = p_cam_transform;

	RenderDataRD render_data;
	render_data.scene_data = &scene_data;
	render_data.cluster_size = 1;
	render_data.cluster_max_elements = 32;
	render_data.instances = &p_instances;

	scene_shader.enable_advanced_shader_group();

	_update_render_base_uniform_set();

	Size2i screen_size = RD::get_singleton()->framebuffer_get_size(p_framebuffer);
	Size2i viewport_size = p_region.size;
	if (viewport_size == Size2()) {
		viewport_size = screen_size;
	}
	uint32_t uniform_buffer_index = _setup_environment(&render_data, true, screen_size, viewport_size, Color());

	PassMode pass_mode = PASS_MODE_DEPTH_MATERIAL;
	_fill_render_list(RENDER_LIST_SECONDARY, &render_data, pass_mode);
	render_list[RENDER_LIST_SECONDARY].sort_by_key();
	_fill_instance_data(RENDER_LIST_SECONDARY);

	RID rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_SECONDARY, nullptr, false, RID(), RendererRD::MaterialStorage::get_singleton()->samplers_rd_get_default(), uniform_buffer_index);

	RENDER_TIMESTAMP("Render 3D Material");

	{
		RenderListParameters render_list_params(render_list[RENDER_LIST_SECONDARY].elements.ptr(), render_list[RENDER_LIST_SECONDARY].element_info.ptr(), render_list[RENDER_LIST_SECONDARY].elements.size(), true, pass_mode, 0, true, false, rp_uniform_set);
		//regular forward for now
		Vector<Color> clear = {
			Color(0, 0, 0, 0),
			Color(0, 0, 0, 0),
			Color(0, 0, 0, 0),
			Color(0, 0, 0, 0),
			Color(0, 0, 0, 0)
		};

		RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(p_framebuffer, RD::DRAW_CLEAR_ALL, clear, 0.0f, 0, p_region);
		_render_list(draw_list, RD::get_singleton()->framebuffer_get_format(p_framebuffer), &render_list_params, 0, render_list_params.element_count);
		RD::get_singleton()->draw_list_end();
	}

	RD::get_singleton()->draw_command_end_label();
}

void RenderForwardClustered::_render_uv2(const PagedArray<RenderGeometryInstance *> &p_instances, RID p_framebuffer, const Rect2i &p_region) {
	RENDER_TIMESTAMP("Setup Rendering UV2");

	RD::get_singleton()->draw_command_begin_label("Render UV2");

	RenderSceneDataRD scene_data;
	scene_data.dual_paraboloid_side = 0;
	scene_data.material_uv2_mode = true;
	scene_data.opaque_prepass_threshold = 0.0;
	scene_data.emissive_exposure_normalization = -1.0;

	RenderDataRD render_data;
	render_data.scene_data = &scene_data;
	render_data.cluster_size = 1;
	render_data.cluster_max_elements = 32;
	render_data.instances = &p_instances;

	scene_shader.enable_advanced_shader_group();

	_update_render_base_uniform_set();

	Size2i screen_size = RD::get_singleton()->framebuffer_get_size(p_framebuffer);
	Size2i viewport_size = p_region.size;
	if (viewport_size == Size2()) {
		viewport_size = screen_size;
	}
	uint32_t uniform_buffer_index = _setup_environment(&render_data, true, screen_size, viewport_size, Color());

	PassMode pass_mode = PASS_MODE_DEPTH_MATERIAL;
	_fill_render_list(RENDER_LIST_SECONDARY, &render_data, pass_mode);
	render_list[RENDER_LIST_SECONDARY].sort_by_key();
	_fill_instance_data(RENDER_LIST_SECONDARY);

	RID rp_uniform_set = _setup_render_pass_uniform_set(RENDER_LIST_SECONDARY, nullptr, false, RID(), RendererRD::MaterialStorage::get_singleton()->samplers_rd_get_default(), uniform_buffer_index);

	RENDER_TIMESTAMP("Render 3D Material");

	{
		RenderListParameters render_list_params(render_list[RENDER_LIST_SECONDARY].elements.ptr(), render_list[RENDER_LIST_SECONDARY].element_info.ptr(), render_list[RENDER_LIST_SECONDARY].elements.size(), true, pass_mode, 0, true, false, rp_uniform_set, true);
		//regular forward for now
		Vector<Color> clear = {
			Color(0, 0, 0, 0),
			Color(0, 0, 0, 0),
			Color(0, 0, 0, 0),
			Color(0, 0, 0, 0),
			Color(0, 0, 0, 0)
		};
		RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(p_framebuffer, RD::DRAW_CLEAR_ALL, clear, 0.0f, 0, p_region);

		const int uv_offset_count = 9;
		static const Vector2 uv_offsets[uv_offset_count] = {
			Vector2(-1, 1),
			Vector2(1, 1),
			Vector2(1, -1),
			Vector2(-1, -1),
			Vector2(-1, 0),
			Vector2(1, 0),
			Vector2(0, -1),
			Vector2(0, 1),
			Vector2(0, 0),

		};

		for (int i = 0; i < uv_offset_count; i++) {
			Vector2 ofs = uv_offsets[i];
			ofs.x /= p_region.size.width;
			ofs.y /= p_region.size.height;
			render_list_params.uv_offset = ofs;
			_render_list(draw_list, RD::get_singleton()->framebuffer_get_format(p_framebuffer), &render_list_params, 0, render_list_params.element_count); //first wireframe, for pseudo conservative
		}
		render_list_params.uv_offset = Vector2();
		render_list_params.force_wireframe = false;
		_render_list(draw_list, RD::get_singleton()->framebuffer_get_format(p_framebuffer), &render_list_params, 0, render_list_params.element_count); //second regular triangles

		RD::get_singleton()->draw_list_end();
	}

	RD::get_singleton()->draw_command_end_label();
}

void RenderForwardClustered::_render_sdfgi(Ref<RenderSceneBuffersRD> p_render_buffers, const Vector3i &p_from, const Vector3i &p_size, const AABB &p_bounds, const PagedArray<RenderGeometryInstance *> &p_instances, const RID &p_albedo_texture, const RID &p_emission_texture, const RID &p_emission_aniso_texture, const RID &p_geom_facing_texture, float p_exposure_normalization) {
	RENDER_TIMESTAMP("Render SDFGI");

	RD::get_singleton()->draw_command_begin_label("Render SDFGI Voxel");

	RenderSceneDataRD scene_data;

	RenderDataRD render_data;
	render_data.scene_data = &scene_data;
	render_data.cluster_size = 1;
	render_data.cluster_max_elements = 32;
	render_data.instances = &p_instances;

	_update_render_base_uniform_set();

	// Indicate pipelines for SDFGI are required.
	global_pipeline_data_required.use_sdfgi = true;

	PassMode pass_mode = PASS_MODE_SDF;
	_fill_render_list(RENDER_LIST_SECONDARY, &render_data, pass_mode);
	render_list[RENDER_LIST_SECONDARY].sort_by_key();
	_fill_instance_data(RENDER_LIST_SECONDARY);

	Vector3 half_size = p_bounds.size * 0.5;
	Vector3 center = p_bounds.position + half_size;

	//print_line("re-render " + p_from + " - " + p_size + " bounds " + p_bounds);
	for (int i = 0; i < 3; i++) {
		scene_state.ubo.sdf_offset[i] = p_from[i];
		scene_state.ubo.sdf_size[i] = p_size[i];
	}

	for (int i = 0; i < 3; i++) {
		Vector3 axis;
		axis[i] = 1.0;
		Vector3 up, right;
		int right_axis = (i + 1) % 3;
		int up_axis = (i + 2) % 3;
		up[up_axis] = 1.0;
		right[right_axis] = 1.0;

		Size2i fb_size;
		fb_size.x = p_size[right_axis];
		fb_size.y = p_size[up_axis];

		scene_data.cam_transform.origin = center + axis * half_size;
		scene_data.cam_transform.basis.set_column(0, right);
		scene_data.cam_transform.basis.set_column(1, up);
		scene_data.cam_transform.basis.set_column(2, axis);

		//print_line("pass: " + itos(i) + " xform " + scene_data.cam_transform);

		float h_size = half_size[right_axis];
		float v_size = half_size[up_axis];
		float d_size = half_size[i] * 2.0;
		scene_data.cam_projection.set_orthogonal(-h_size, h_size, -v_size, v_size, 0, d_size);
		//print_line("pass: " + itos(i) + " cam hsize: " + rtos(h_size) + " vsize: " + rtos(v_size) + " dsize " + rtos(d_size));

		Transform3D to_bounds;
		to_bounds.origin = p_bounds.position;
		to_bounds.basis.scale(p_bounds.size);

		RendererRD::MaterialStorage::store_transform(to_bounds.affine_inverse() * scene_data.cam_transform, scene_state.ubo.sdf_to_bounds);

		scene_data.emissive_exposure_normalization = p_exposure_normalization;
		uint32_t uniform_buffer_index = _setup_environment(&render_data, true, fb_size, fb_size, Color());

		RID rp_uniform_set = _setup_sdfgi_render_pass_uniform_set(p_albedo_texture, p_emission_texture, p_emission_aniso_texture, p_geom_facing_texture, RendererRD::MaterialStorage::get_singleton()->samplers_rd_get_default(), uniform_buffer_index);

		HashMap<Size2i, RID>::Iterator E = sdfgi_framebuffer_size_cache.find(fb_size);
		if (!E) {
			RID fb = RD::get_singleton()->framebuffer_create_empty(fb_size);
			E = sdfgi_framebuffer_size_cache.insert(fb_size, fb);
		}

		RenderListParameters render_list_params(render_list[RENDER_LIST_SECONDARY].elements.ptr(), render_list[RENDER_LIST_SECONDARY].element_info.ptr(), render_list[RENDER_LIST_SECONDARY].elements.size(), true, pass_mode, 0, true, false, rp_uniform_set, false);
		_render_list_with_draw_list(&render_list_params, E->value);
	}

	RD::get_singleton()->draw_command_end_label();
}

void RenderForwardClustered::base_uniforms_changed() {
	if (!render_base_uniform_set.is_null() && RD::get_singleton()->uniform_set_is_valid(render_base_uniform_set)) {
		RD::get_singleton()->free_rid(render_base_uniform_set);
	}
	render_base_uniform_set = RID();
}

void RenderForwardClustered::_update_render_base_uniform_set() {
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();

	if (render_base_uniform_set.is_null() || !RD::get_singleton()->uniform_set_is_valid(render_base_uniform_set) || (lightmap_texture_array_version != light_storage->lightmap_array_get_version())) {
		if (render_base_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(render_base_uniform_set)) {
			RD::get_singleton()->free_rid(render_base_uniform_set);
		}

		lightmap_texture_array_version = light_storage->lightmap_array_get_version();

		Vector<RD::Uniform> uniforms;

		{
			RD::Uniform u;
			u.binding = 2;
			u.uniform_type = RD::UNIFORM_TYPE_SAMPLER;
			u.append_id(scene_shader.shadow_sampler);
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.binding = 3;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.append_id(RendererRD::LightStorage::get_singleton()->get_omni_light_buffer());
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.binding = 4;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.append_id(RendererRD::LightStorage::get_singleton()->get_spot_light_buffer());
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.binding = 5;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.append_id(RendererRD::LightStorage::get_singleton()->get_area_light_buffer());
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.binding = 6;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.append_id(RendererRD::LightStorage::get_singleton()->get_reflection_probe_buffer());
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.binding = 7;
			u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u.append_id(RendererRD::LightStorage::get_singleton()->get_directional_light_buffer());
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.binding = 8;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.append_id(scene_state.lightmap_buffer);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.binding = 9;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.append_id(scene_state.lightmap_capture_buffer);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.binding = 10;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			RID decal_atlas = RendererRD::TextureStorage::get_singleton()->decal_atlas_get_texture();
			u.append_id(decal_atlas);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.binding = 11;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			RID decal_atlas = RendererRD::TextureStorage::get_singleton()->decal_atlas_get_texture_srgb();
			u.append_id(decal_atlas);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.binding = 12;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.append_id(RendererRD::TextureStorage::get_singleton()->get_decal_buffer());
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
			u.binding = 13;
			u.append_id(RendererRD::MaterialStorage::get_singleton()->global_shader_uniforms_get_storage_buffer());
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u.binding = 14;
			u.append_id(sdfgi_get_ubo());
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.binding = 15;
			u.uniform_type = RD::UNIFORM_TYPE_SAMPLER;
			u.append_id(RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CanvasItemTextureFilter::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CanvasItemTextureRepeat::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED));
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.binding = 16;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.append_id(best_fit_normal.texture);
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.binding = 17;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.append_id(dfg_lut.texture);
			uniforms.push_back(u);
		}

		{ // Lookup-table for Area Lights - Linearly transformed cosines (LTC)
			if (ltc.lut1_texture.is_null() || ltc.lut2_texture.is_null()) {
				Ref<Image> lut1_image;
				int dimensions = LTC_LUT_DIMENSIONS;
				int lut1_bytes = 4 * dimensions * dimensions;
				size_t lut1_size = lut1_bytes * 4; // float

				Vector<uint8_t> lut1_data;
				lut1_data.resize(lut1_size);

				memcpy(lut1_data.ptrw(), LTC_LUT1, lut1_size);
				lut1_image = Image::create_from_data(dimensions, dimensions, false, Image::FORMAT_RGBAF, lut1_data);

				ltc.lut1_texture = RS::get_singleton()->texture_2d_create(lut1_image);

				int lut2_bytes = 4 * dimensions * dimensions;
				size_t lut2_size = lut2_bytes * 4;

				Ref<Image> lut2_image;
				Vector<uint8_t> lut2_data;
				lut2_data.resize(lut2_size);

				memcpy(lut2_data.ptrw(), LTC_LUT2, lut2_size);
				lut2_image = Image::create_from_data(dimensions, dimensions, false, Image::FORMAT_RGBAF, lut2_data);

				ltc.lut2_texture = RS::get_singleton()->texture_2d_create(lut2_image);
			}
		}

		{
			RD::Uniform u;
			u.binding = 18;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.append_id(RendererRD::TextureStorage::get_singleton()->texture_get_rd_texture(ltc.lut1_texture));
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.binding = 19;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.append_id(RendererRD::TextureStorage::get_singleton()->texture_get_rd_texture(ltc.lut2_texture));
			uniforms.push_back(u);
		}

		{
			RD::Uniform u;
			u.binding = 20;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			RID area_light_atlas = RendererRD::TextureStorage::get_singleton()->area_light_atlas_get_texture();
			u.append_id(area_light_atlas);
			uniforms.push_back(u);
		}

		render_base_uniform_set = RD::get_singleton()->uniform_set_create(uniforms, scene_shader.default_shader_rd, SCENE_UNIFORM_SET);
	}
}

RID RenderForwardClustered::_setup_render_pass_uniform_set(RenderListType p_render_list, const RenderDataRD *p_render_data, bool p_is_multiview, RID p_radiance_texture, const RendererRD::MaterialStorage::Samplers &p_samplers, uint32_t p_uniform_buffer_index, bool p_use_directional_shadow_atlas, bool p_bind_back_depth, const RenderDataRD *p_exposure_data) {
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();

	bool is_multiview = p_is_multiview;

	Ref<RenderSceneBuffersRD> rb; // handy for not having to fully type out p_render_data->render_buffers all the time...
	Ref<RenderBufferDataForwardClustered> rb_data;
	if (p_render_data && p_render_data->render_buffers.is_valid()) {
		rb = p_render_data->render_buffers;
		if (rb->has_custom_data(RB_SCOPE_FORWARD_CLUSTERED)) {
			// Our forward clustered custom data buffer will only be available when we're rendering our normal view.
			// This will not be available when rendering reflection probes.
			rb_data = rb->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
		}
	}

	//default render buffer and scene state uniform set

	thread_local LocalVector<RD::Uniform> uniforms;
	uniforms.clear();

	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, scene_state.uniform_buffers[p_uniform_buffer_index]));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, scene_state.implementation_uniform_buffers[p_uniform_buffer_index]));
	{
		if (scene_state.instance_buffer[p_render_list].get_size(0u) == 0u) {
			// Any buffer will do since it's not used, so just create one.
			// We can't use scene_shader.default_vec4_xform_buffer because it's not dynamic.
			scene_state.instance_buffer[p_render_list].set_storage_size(0u, INSTANCE_DATA_BUFFER_MIN_SIZE * sizeof(SceneState::InstanceData));
			scene_state.instance_buffer[p_render_list].prepare_for_upload();
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER_DYNAMIC, 2, scene_state.instance_buffer[p_render_list]._get(0u)));
	}
	{
		RID radiance_texture = p_radiance_texture.is_valid()
				? p_radiance_texture
				: texture_storage->texture_rd_get_default(is_using_radiance_octmap_array() ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, radiance_texture));
	}
	{
		RID ref_texture = (p_render_data && p_render_data->reflection_atlas.is_valid()) ? light_storage->reflection_atlas_get_texture(p_render_data->reflection_atlas) : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, ref_texture.is_valid() ? ref_texture : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK)));
	}
	{
		RID texture;
		if (p_render_data && p_render_data->shadow_atlas.is_valid()) {
			texture = light_storage->shadow_atlas_get_texture(p_render_data->shadow_atlas);
		}
		if (!texture.is_valid()) {
			texture = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_DEPTH);
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, texture));
	}
	{
		RID dir_shadow = p_use_directional_shadow_atlas ? light_storage->directional_shadow_get_texture() : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, dir_shadow.is_valid() ? dir_shadow : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_DEPTH)));
	}
	{
		Vector<RID> textures;
		textures.resize(scene_state.max_lightmaps * 2);

		RID default_tex = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE);
		for (uint32_t i = 0; i < scene_state.max_lightmaps * 2; i++) {
			uint32_t current_lightmap_index = i < scene_state.max_lightmaps ? i : i - scene_state.max_lightmaps;

			if (p_render_data && current_lightmap_index < p_render_data->lightmaps->size()) {
				RID base = light_storage->lightmap_instance_get_lightmap((*p_render_data->lightmaps)[current_lightmap_index]);
				RID texture;

				if (i < scene_state.max_lightmaps) {
					// Lightmap
					texture = light_storage->lightmap_get_texture(base);
				} else {
					// Shadowmask
					texture = light_storage->shadowmask_get_texture(base);
				}

				if (texture.is_valid()) {
					RID rd_texture = texture_storage->texture_get_rd_texture(texture);
					textures.write[i] = rd_texture;
					continue;
				}
			}

			textures.write[i] = default_tex;
		}
		RD::Uniform u(RD::UNIFORM_TYPE_TEXTURE, 7, textures);
		uniforms.push_back(u);
	}
	{
		RD::Uniform u;
		u.binding = 8;
		u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		RID default_tex = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);
		for (int i = 0; i < MAX_VOXEL_GI_INSTANCESS; i++) {
			if (p_render_data && i < (int)p_render_data->voxel_gi_instances->size()) {
				RID tex = gi.voxel_gi_instance_get_texture((*p_render_data->voxel_gi_instances)[i]);
				if (!tex.is_valid()) {
					tex = default_tex;
				}
				u.append_id(tex);
			} else {
				u.append_id(default_tex);
			}
		}

		uniforms.push_back(u);
	}

	{
		RID cb = (p_render_data && p_render_data->cluster_buffer.is_valid()) ? p_render_data->cluster_buffer : scene_shader.default_vec4_xform_buffer;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, cb));
	}

	{
		RID sampler;
		switch (decals_get_filter()) {
			case RSE::DECAL_FILTER_NEAREST: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_LINEAR: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_NEAREST_MIPMAPS: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_LINEAR_MIPMAPS: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_NEAREST_MIPMAPS_ANISOTROPIC: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_LINEAR_MIPMAPS_ANISOTROPIC: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 10, sampler));
	}

	{
		RID sampler;
		switch (light_projectors_get_filter()) {
			case RSE::LIGHT_PROJECTOR_FILTER_NEAREST: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_LINEAR: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_NEAREST_MIPMAPS: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_LINEAR_MIPMAPS: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_NEAREST_MIPMAPS_ANISOTROPIC: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_LINEAR_MIPMAPS_ANISOTROPIC: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 11, sampler));
	}

	p_samplers.append_uniforms(uniforms, 12);

	const RID default_black = texture_storage->texture_rd_get_default(is_multiview ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const RID default_normal = texture_storage->texture_rd_get_default(is_multiview ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_NORMAL : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_NORMAL);
	{
		RID texture = (rb.is_valid() && rb->has_texture(RB_SCOPE_BUFFERS, RB_TEX_BACK_DEPTH))
				? rb->get_texture(RB_SCOPE_BUFFERS, RB_TEX_BACK_DEPTH)
				: texture_storage->texture_rd_get_default(is_multiview ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_DEPTH : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_DEPTH);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 24, texture));
	}
	{
		RID bbt = rb_data.is_valid() ? rb->get_back_buffer_texture() : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 25, bbt.is_valid() ? bbt : default_black));
	}
	{
		RID texture = rb_data.is_valid() && rb_data->has_normal_roughness() ? rb_data->get_normal_roughness() : default_normal;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 26, texture));
	}
	{
		RID aot = rb.is_valid() && rb->has_texture(RB_SCOPE_SSAO, RB_FINAL) ? rb->get_texture(RB_SCOPE_SSAO, RB_FINAL) : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 27, aot.is_valid() ? aot : default_black));
	}
	{
		RID texture = rb_data.is_valid() && rb->has_texture(RB_SCOPE_GI, RB_TEX_AMBIENT) ? rb->get_texture(RB_SCOPE_GI, RB_TEX_AMBIENT) : default_black;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 28, texture));
	}
	{
		RID texture = rb_data.is_valid() && rb->has_texture(RB_SCOPE_GI, RB_TEX_REFLECTION) ? rb->get_texture(RB_SCOPE_GI, RB_TEX_REFLECTION) : default_black;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 29, texture));
	}
	{
		Ref<RendererRD::GI::SDFGI> sdfgi;
		if (rb.is_valid() && rb->has_custom_data(RB_SCOPE_SDFGI)) {
			sdfgi = rb->get_custom_data(RB_SCOPE_SDFGI);
		}
		RID lp_tex = (sdfgi.is_valid() && sdfgi->lightprobe_texture.is_valid()) ? sdfgi->lightprobe_texture : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE);
		RID occ_tex = (sdfgi.is_valid() && sdfgi->occlusion_texture.is_valid()) ? sdfgi->occlusion_texture : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 30, lp_tex));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 31, occ_tex));
	}
	{
		RID voxel_gi;
		if (rb.is_valid() && rb->has_custom_data(RB_SCOPE_GI)) {
			Ref<RendererRD::GI::RenderBuffersGI> rbgi = rb->get_custom_data(RB_SCOPE_GI);
			voxel_gi = rbgi->get_voxel_gi_buffer();
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 32, voxel_gi.is_valid() ? voxel_gi : render_buffers_get_default_voxel_gi_buffer()));
	}
	{
		RID vfog;
		if (rb_data.is_valid() && rb->has_custom_data(RB_SCOPE_FOG) && !get_gi_hold()) {
			Ref<RendererRD::Fog::VolumetricFog> fog = rb->get_custom_data(RB_SCOPE_FOG);
			vfog = fog->fog_map;
		}
		if (vfog.is_null()) {
			vfog = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 33, vfog));
	}
	{
		RID ssil = (rb.is_valid() && rb_data.is_valid() && ss_effects) ? ss_effects->ssil_get_output(rb, rb_data->ss_effects_data.ssil) : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 34, ssil.is_valid() ? ssil : default_black));
	}
	{
		RID ssr = (rb_data.is_valid() && ss_effects) ? ss_effects->ssr_get_output(rb, rb_data->ss_effects_data.ssr) : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 35, ssr.is_valid() ? ssr : default_black));
	}
	{
		RID ssr_mip_level = (rb_data.is_valid() && !rb_data->ss_effects_data.ssr.half_size && !rb_data->ss_effects_data.ssr.stochastic && rb->has_texture(RB_SCOPE_SSR, RB_MIP_LEVEL)) ? rb->get_texture(RB_SCOPE_SSR, RB_MIP_LEVEL) : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 36, ssr_mip_level.is_valid() ? ssr_mip_level : default_black));
	}
	{
		RID sscs = (rb_data.is_valid() && rb->has_texture(RB_SCOPE_SSCS, RB_SSCS)) ? rb->get_texture(RB_SCOPE_SSCS, RB_SSCS) : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 37, sscs.is_valid() ? sscs : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK)));
	}
	{
		RID bent_normal = rb.is_valid() && rb->has_texture(RB_SCOPE_GTAO, RB_GTAO_BENT_NORMAL) ? rb->get_texture(RB_SCOPE_GTAO, RB_GTAO_BENT_NORMAL) : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 39, bent_normal.is_valid() ? bent_normal : default_normal));
	}
	{
		RID exposure_texture;
		_get_screen_space_exposure(p_render_data, exposure_texture);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 40, exposure_texture));
	}
	{
		RD::Uniform u;
		u.binding = 41;
		u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		const RID *cloud_shadow_textures = light_storage->get_directional_cloud_shadow_textures();
		const RID white = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
		for (uint32_t i = 0; i < MAX_DIRECTIONAL_LIGHTS; i++) {
			u.append_id(p_render_data && cloud_shadow_textures[i].is_valid() ? cloud_shadow_textures[i] : white);
		}
		uniforms.push_back(u);
	}
	{
		RID aerial_perspective = p_render_data && is_environment(p_render_data->environment) ? _get_aerial_perspective_texture(p_render_data->environment) : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 42, aerial_perspective.is_valid() ? aerial_perspective : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE)));
	}
	{
		RID sky_sh_buffer;
		if (p_render_data && is_environment(p_render_data->environment) && environment_get_ambient_sky_sh(p_render_data->environment)) {
			RID sky_rid = environment_get_sky(p_render_data->environment);
			if (sky_rid.is_valid()) {
				sky_sh_buffer = sky.sky_get_sh_buffer(sky_rid);
			}
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 43, sky_sh_buffer.is_valid() ? sky_sh_buffer : default_sky_sh_buffer));
	}
	{
		RID texture = (p_bind_back_depth && rb.is_valid() && rb->has_texture(RB_SCOPE_BUFFERS, RB_TEX_SURFACE_BACK_DEPTH))
				? rb->get_texture(RB_SCOPE_BUFFERS, RB_TEX_SURFACE_BACK_DEPTH)
				: texture_storage->texture_rd_get_default(is_multiview ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 44, texture));
	}
	{
		RID coverage = rb.is_valid() && rb->has_texture(RB_SCOPE_SURFELS, RB_TEX_SURFEL_COVERAGE) ? rb->get_texture(RB_SCOPE_SURFELS, RB_TEX_SURFEL_COVERAGE) : RID();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 45, coverage.is_valid() ? coverage : default_black));
	}
#ifdef MODULE_TEXTURE_STREAMING_ENABLED
	{
		RID instance_buffer = TextureStreaming::get_singleton()->feedback_buffer_get_uniform_rid();
		if (instance_buffer.is_null()) {
			instance_buffer = scene_shader.default_material_feedback_buffer;
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 38, instance_buffer));
	}
#endif // MODULE_TEXTURE_STREAMING_ENABLED

	{
		RID mask = p_render_data && p_render_list != RENDER_LIST_ALPHA ? p_render_data->water_fog_mask : RID();
		if (mask.is_null() || !RD::get_singleton()->texture_is_valid(mask)) {
			mask = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK);
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 46, mask));
	}
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 47, light_storage->get_far_shadow_buffer()));
	{
		const RID *far_shadow_textures = light_storage->get_directional_far_shadow_textures();
		const RID white = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE);
		for (uint32_t j = 0; j < RendererRD::LightStorage::FAR_SHADOW_TEXTURES; j++) {
			RD::Uniform u;
			u.binding = 48 + j;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			for (uint32_t slot = 0; slot < RendererRD::LightStorage::FAR_SHADOW_SLOTS; slot++) {
				RID texture = far_shadow_textures[slot * RendererRD::LightStorage::FAR_SHADOW_TEXTURES + j];
				u.append_id(p_render_data && texture.is_valid() ? texture : white);
			}
			uniforms.push_back(u);
		}
	}
	{
		const RID black = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK);
		const bool direct_bound = p_render_data && p_render_list != RENDER_LIST_ALPHA && direct_shadow_factors.is_valid();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 52, direct_bound ? direct_shadow_slots : black));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 53, direct_bound ? direct_shadow_factors : black));
#ifdef MODULE_GARDENCORE_ENABLED
		const bool resampled_bound = direct_bound && direct_resampled.is_valid();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 54, resampled_bound ? direct_resampled : direct_shadows->get_resampled_dummy()));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 55, resampled_bound ? direct_shadows->get_lamp_buffer() : direct_shadows->get_lamp_dummy()));
		const bool emitter_bound = resampled_bound && direct_emitter_samples.is_valid();
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 57, emitter_bound ? direct_emitter_samples : direct_shadows->get_lamp_dummy()));
#else
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 54, default_direct_resampled_texture));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 55, default_sky_sh_buffer));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 57, default_sky_sh_buffer));
#endif
	}
	{
		RID display_luminance_texture;
		_get_display_exposure(p_exposure_data ? p_exposure_data : p_render_data, display_luminance_texture);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 56, display_luminance_texture));
	}

	return UniformSetCacheRD::get_singleton()->get_cache_vec(scene_shader.get_default_shader_rd(is_multiview), RENDER_PASS_UNIFORM_SET, uniforms);
}

RID RenderForwardClustered::_setup_sdfgi_render_pass_uniform_set(RID p_albedo_texture, RID p_emission_texture, RID p_emission_aniso_texture, RID p_geom_facing_texture, const RendererRD::MaterialStorage::Samplers &p_samplers, uint32_t p_uniform_buffer_index) {
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	thread_local LocalVector<RD::Uniform> uniforms;
	uniforms.clear();

	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, scene_state.uniform_buffers[p_uniform_buffer_index]));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, scene_state.implementation_uniform_buffers[p_uniform_buffer_index]));
	{
		if (scene_state.instance_buffer[RENDER_LIST_SECONDARY].get_size(0u) == 0u) {
			// Any buffer will do since it's not used, so just create one.
			// We can't use scene_shader.default_vec4_xform_buffer because it's not dynamic.
			scene_state.instance_buffer[RENDER_LIST_SECONDARY].set_storage_size(0u, INSTANCE_DATA_BUFFER_MIN_SIZE * sizeof(SceneState::InstanceData));
			scene_state.instance_buffer[RENDER_LIST_SECONDARY].prepare_for_upload();
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER_DYNAMIC, 2, scene_state.instance_buffer[RENDER_LIST_SECONDARY]._get(0u)));
	}
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 3, texture_storage->texture_rd_get_default(is_using_radiance_octmap_array() ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK)));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 4, texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK)));
	{
		RID default_depth = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_DEPTH);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 5, default_depth));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 6, default_depth));
	}

	{
		// No Lightmaps
		RD::Uniform u;
		u.binding = 7;
		u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;

		RID default_tex = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE);
		for (uint32_t i = 0; i < scene_state.max_lightmaps * 2; i++) {
			u.append_id(default_tex);
		}

		uniforms.push_back(u);
	}

	{
		// No VoxelGIs
		RD::Uniform u;
		u.binding = 8;
		u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;

		RID default_tex = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);
		for (int i = 0; i < MAX_VOXEL_GI_INSTANCESS; i++) {
			u.append_id(default_tex);
		}

		uniforms.push_back(u);
	}

	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, scene_shader.default_vec4_xform_buffer));

	{
		RID sampler;
		switch (decals_get_filter()) {
			case RSE::DECAL_FILTER_NEAREST: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_LINEAR: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_NEAREST_MIPMAPS: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_LINEAR_MIPMAPS: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_NEAREST_MIPMAPS_ANISOTROPIC: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::DECAL_FILTER_LINEAR_MIPMAPS_ANISOTROPIC: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 10, sampler));
	}

	{
		RID sampler;
		switch (light_projectors_get_filter()) {
			case RSE::LIGHT_PROJECTOR_FILTER_NEAREST: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_LINEAR: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_NEAREST_MIPMAPS: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_LINEAR_MIPMAPS: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_NEAREST_MIPMAPS_ANISOTROPIC: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
			case RSE::LIGHT_PROJECTOR_FILTER_LINEAR_MIPMAPS_ANISOTROPIC: {
				sampler = p_samplers.get_sampler(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS_ANISOTROPIC, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			} break;
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 11, sampler));
	}

	p_samplers.append_uniforms(uniforms, 12);

	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 24, p_albedo_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 25, p_emission_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 26, p_emission_aniso_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 27, p_geom_facing_texture));
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 38, scene_shader.default_material_feedback_buffer));

	if (scene_shader.default_shader_sdfgi_rd.is_null()) {
		// The variant for SDF from the default material should only be retrieved when SDFGI is required.
		ERR_FAIL_NULL_V(scene_shader.default_material_shader_ptr, RID());
		scene_shader.enable_advanced_shader_group();
		scene_shader.default_shader_sdfgi_rd = scene_shader.default_material_shader_ptr->get_shader_variant(SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_SDF, 0, true);
		ERR_FAIL_COND_V(scene_shader.default_shader_sdfgi_rd.is_null(), RID());
	}

	return UniformSetCacheRD::get_singleton()->get_cache_vec(scene_shader.default_shader_sdfgi_rd, RENDER_PASS_UNIFORM_SET, uniforms);
}

RID RenderForwardClustered::_render_buffers_get_normal_texture(Ref<RenderSceneBuffersRD> p_render_buffers) {
	Ref<RenderBufferDataForwardClustered> rb_data = p_render_buffers->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);

	return rb_data->get_normal_roughness();
}

RID RenderForwardClustered::_render_buffers_get_velocity_texture(Ref<RenderSceneBuffersRD> p_render_buffers) {
	return p_render_buffers->get_velocity_buffer(false);
}

void RenderForwardClustered::environment_set_ao_quality(RSE::EnvironmentAOQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to) {
	ERR_FAIL_NULL(ss_effects);
	ERR_FAIL_COND(p_quality < RSE::EnvironmentAOQuality::ENV_AO_QUALITY_VERY_LOW || p_quality > RSE::EnvironmentAOQuality::ENV_AO_QUALITY_ULTRA);
	ss_effects->ssao_set_quality(p_quality, p_half_size, p_adaptive_target, p_blur_passes, p_fadeout_from, p_fadeout_to);
}

void RenderForwardClustered::environment_set_ssgi_quality(RSE::EnvironmentSSGIQuality p_quality, bool p_half_size, float p_adaptive_target, int p_blur_passes, float p_fadeout_from, float p_fadeout_to) {
	ERR_FAIL_NULL(ss_effects);
	ERR_FAIL_COND(p_quality < RSE::EnvironmentSSGIQuality::ENV_SSGI_QUALITY_VERY_LOW || p_quality > RSE::EnvironmentSSGIQuality::ENV_SSGI_QUALITY_ULTRA);
	ss_effects->ssil_set_quality(p_quality, p_half_size, p_adaptive_target, p_blur_passes, p_fadeout_from, p_fadeout_to);
}

void RenderForwardClustered::environment_set_ssr_half_size(bool p_half_size) {
	ERR_FAIL_NULL(ss_effects);
	ss_effects->ssr_set_half_size(p_half_size);
}

void RenderForwardClustered::environment_set_ssr_roughness_quality(RSE::EnvironmentSSRRoughnessQuality p_quality) {
	WARN_PRINT_ONCE("environment_set_ssr_roughness_quality has been deprecated and no longer does anything.");
}

void RenderForwardClustered::sub_surface_scattering_set_quality(RSE::SubSurfaceScatteringQuality p_quality) {
	ERR_FAIL_NULL(ss_effects);
	ERR_FAIL_COND(p_quality < RSE::SubSurfaceScatteringQuality::SUB_SURFACE_SCATTERING_QUALITY_DISABLED || p_quality > RSE::SubSurfaceScatteringQuality::SUB_SURFACE_SCATTERING_QUALITY_HIGH);
	ss_effects->sss_set_quality(p_quality);
}

void RenderForwardClustered::sub_surface_scattering_set_scale(float p_scale, float p_depth_scale) {
	ERR_FAIL_NULL(ss_effects);
	ss_effects->sss_set_scale(p_scale, p_depth_scale);
}

RenderForwardClustered *RenderForwardClustered::singleton = nullptr;

void RenderForwardClustered::sdfgi_update(const Ref<RenderSceneBuffers> &p_render_buffers, RID p_environment, const Vector3 &p_world_position) {
	Ref<RenderSceneBuffersRD> rb = p_render_buffers;
	ERR_FAIL_COND(rb.is_null());
	if (get_gi_hold()) {
		return;
	}
	Ref<RendererRD::GI::SDFGI> sdfgi;
	if (rb->has_custom_data(RB_SCOPE_SDFGI)) {
		sdfgi = rb->get_custom_data(RB_SCOPE_SDFGI);
	}

	bool needs_sdfgi = p_environment.is_valid() && environment_get_sdfgi_enabled(p_environment);
	bool needs_reset = sdfgi.is_valid() ? sdfgi->version != gi.sdfgi_current_version : false;

	if (!needs_sdfgi || needs_reset) {
		if (sdfgi.is_valid()) {
			// delete it
			sdfgi.unref();
			rb->set_custom_data(RB_SCOPE_SDFGI, sdfgi);
		}

		if (!needs_sdfgi) {
			return;
		}
	}

	// Ensure advanced shaders are available if SDFGI is used.
	// Call here as this is the first entry point for SDFGI.
	scene_shader.enable_advanced_shader_group();

	static const uint32_t history_frames_to_converge[RSE::ENV_SDFGI_CONVERGE_MAX] = { 5, 10, 15, 20, 25, 30 };
	uint32_t requested_history_size = history_frames_to_converge[gi.sdfgi_frames_to_converge];

	if (sdfgi.is_valid() && (sdfgi->num_cascades != environment_get_sdfgi_cascades(p_environment) || sdfgi->min_cell_size != environment_get_sdfgi_min_cell_size(p_environment) || requested_history_size != sdfgi->history_size || sdfgi->uses_occlusion != environment_get_sdfgi_use_occlusion(p_environment) || sdfgi->y_scale_mode != environment_get_sdfgi_y_scale(p_environment))) {
		//configuration changed, erase
		sdfgi.unref();
		rb->set_custom_data(RB_SCOPE_SDFGI, sdfgi);
	}

	if (sdfgi.is_null()) {
		// re-create
		sdfgi = gi.create_sdfgi(p_environment, p_world_position, requested_history_size);
		rb->set_custom_data(RB_SCOPE_SDFGI, sdfgi);
	} else {
		//check for updates
		sdfgi->update(p_environment, p_world_position);
	}
}

int RenderForwardClustered::sdfgi_get_pending_region_count(const Ref<RenderSceneBuffers> &p_render_buffers) const {
	Ref<RenderSceneBuffersRD> rb = p_render_buffers;
	ERR_FAIL_COND_V(rb.is_null(), 0);
	if (get_gi_hold()) {
		return 0;
	}

	if (!rb->has_custom_data(RB_SCOPE_SDFGI)) {
		return 0;
	}
	Ref<RendererRD::GI::SDFGI> sdfgi = rb->get_custom_data(RB_SCOPE_SDFGI);

	int dirty_count = 0;
	for (const RendererRD::GI::SDFGI::Cascade &c : sdfgi->cascades) {
		if (c.dirty_regions == RendererRD::GI::SDFGI::Cascade::DIRTY_ALL) {
			dirty_count++;
		} else {
			for (int j = 0; j < 3; j++) {
				if (c.dirty_regions[j] != 0) {
					dirty_count++;
				}
			}
		}
	}

	return dirty_count;
}

AABB RenderForwardClustered::sdfgi_get_pending_region_bounds(const Ref<RenderSceneBuffers> &p_render_buffers, int p_region) const {
	AABB bounds;
	Vector3i from;
	Vector3i size;

	Ref<RenderSceneBuffersRD> rb = p_render_buffers;
	ERR_FAIL_COND_V(rb.is_null(), AABB());
	Ref<RendererRD::GI::SDFGI> sdfgi = rb->get_custom_data(RB_SCOPE_SDFGI);
	ERR_FAIL_COND_V(sdfgi.is_null(), AABB());

	int c = sdfgi->get_pending_region_data(p_region, from, size, bounds);
	ERR_FAIL_COND_V(c == -1, AABB());
	return bounds;
}

uint32_t RenderForwardClustered::sdfgi_get_pending_region_cascade(const Ref<RenderSceneBuffers> &p_render_buffers, int p_region) const {
	AABB bounds;
	Vector3i from;
	Vector3i size;

	Ref<RenderSceneBuffersRD> rb = p_render_buffers;
	ERR_FAIL_COND_V(rb.is_null(), -1);
	Ref<RendererRD::GI::SDFGI> sdfgi = rb->get_custom_data(RB_SCOPE_SDFGI);
	ERR_FAIL_COND_V(sdfgi.is_null(), -1);

	return sdfgi->get_pending_region_data(p_region, from, size, bounds);
}

void RenderForwardClustered::begin_pipelines_ready_checks() {
	MutexLock cache_lock(surface_pipeline_cache_mutex);
	pending_surface_pipeline_cache.clear();
}

bool RenderForwardClustered::GeometryInstanceForwardClustered::are_pipelines_ready() {
	if (pipelines_ready) {
		return true;
	}
	RenderForwardClustered *renderer = RenderForwardClustered::get_singleton();
	if (dirty_list_element.in_list()) {
		renderer->_geometry_instance_update(this);
	}
	bool all_ready = true;
	const GlobalPipelineData wanted = renderer->_get_wanted_pipeline_data();
	for (GeometryInstanceSurfaceDataCache *surf = surface_caches; surf; surf = surf->next) {
		all_ready = renderer->_mesh_generate_all_pipelines_for_surface_cache(surf, wanted) && all_ready;
	}
	pipelines_ready = all_ready;
	return all_ready;
}

void RenderForwardClustered::GeometryInstanceForwardClustered::_mark_dirty() {
	if (unlikely(!RenderForwardClustered::get_singleton())) {
		surface_caches = nullptr;
		return;
	}
	leave_cluster_list();
	if (dirty_list_element.in_list()) {
		return;
	}
	pipelines_ready = false;

	//clear surface caches
	GeometryInstanceSurfaceDataCache *surf = surface_caches;

	while (surf) {
		GeometryInstanceSurfaceDataCache *next = surf->next;
		RenderForwardClustered::get_singleton()->_release_cluster_row(surf);
		RenderForwardClustered::get_singleton()->geometry_instance_surface_alloc.free(surf);
		surf = next;
	}

	surface_caches = nullptr;

	RenderForwardClustered::get_singleton()->geometry_instance_dirty_list.add(&dirty_list_element);
}

bool RenderForwardClustered::_do_motion_pipelines_come_later() const {
	return motion_pipelines_come_later && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/add_objects_when_pipelines_ready");
}

void RenderForwardClustered::_update_global_pipeline_data_requirements_from_project() {
	const int msaa_3d_mode = GLOBAL_GET_CACHED(int, "rendering/anti_aliasing/quality/msaa_3d");
	const bool directional_shadow_16_bits = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/16_bits");
	const bool positional_shadow_16_bits = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/positional_shadow/atlas_16_bits");
	if (GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/precompile_color_without_motion_vectors")) {
		global_pipeline_data_required.use_color_without_motion = true;
	}
	if (!GLOBAL_GET_CACHED(bool, "rendering/environment/subsurface_scattering/draw_skin_apart") || !GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/add_objects_when_pipelines_ready")) {
		global_pipeline_data_required.use_separate_specular_for_all = true;
	}
	global_pipeline_data_required.use_16_bit_shadows = directional_shadow_16_bits || positional_shadow_16_bits;
	global_pipeline_data_required.use_32_bit_shadows = !directional_shadow_16_bits || !positional_shadow_16_bits;
	global_pipeline_data_required.texture_samples = RenderSceneBuffersRD::msaa_to_samples(RenderSceneBuffersRD::get_nearest_supported_msaa_3d(RSE::ViewportMSAA(msaa_3d_mode), _render_buffers_can_be_storage()));
}

bool RenderForwardClustered::_is_variant_wait_running(const RenderBufferDataForwardClustered::VariantWait &p_wait) {
	return !p_wait.over && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/add_objects_when_pipelines_ready");
}

bool RenderForwardClustered::_are_opaque_variants_ready(RenderBufferDataForwardClustered::VariantWait &r_wait, bool p_requested, const char *p_name) {
	if (!_is_variant_wait_running(r_wait)) {
		return true;
	}
	const uint64_t now_msec = OS::get_singleton()->get_ticks_msec();
	r_wait.waited_msec += MIN(now_msec - r_wait.last_msec, LONGEST_VARIANT_WAIT_STEP_MSEC);
	r_wait.last_msec = now_msec;
	if (r_wait.waited_msec < LONGEST_VARIANT_WAIT_MSEC) {
		if (!p_requested || now_msec < r_wait.next_check_msec) {
			return false;
		}
		r_wait.next_check_msec = now_msec + VARIANT_CHECK_INTERVAL_MSEC;
		begin_pipelines_ready_checks();

		bool all_ready = true;
		for (GeometryInstanceSurfaceDataCache *surface_cache : render_list[RENDER_LIST_OPAQUE].elements) {
			all_ready = _mesh_generate_all_pipelines_for_surface_cache(surface_cache, global_pipeline_data_compiled) && all_ready;
		}
		if (!all_ready) {
			return false;
		}
	}
	r_wait.over = true;
	if (unlikely(OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0)) {
		print_line(vformat("[GARDEN_VARIANT_WAIT] %s on after %d ms, %d opaque elements in view", p_name, (int64_t)r_wait.waited_msec, (int64_t)render_list[RENDER_LIST_OPAQUE].elements.size()));
	}
	return true;
}

uint32_t RenderForwardClustered::_get_rememberable_pipeline_features() {
	GlobalPipelineData features = {};
	features.use_reflection_probes = true;
	features.use_separate_specular = true;
	features.use_motion_vectors = true;
	features.use_normal_and_roughness = true;
	features.use_lightmaps = true;
	features.use_voxelgi = true;
	features.use_sdfgi = true;
	features.use_shadow_cubemaps = true;
	features.use_shadow_dual_paraboloid = true;
	features.used_source_combos = 7;
	features.use_sss_radius = true;
	features.use_pt_signals = true;
	features.use_color_without_motion = true;
	return features.key;
}

RenderForwardClustered::GlobalPipelineData RenderForwardClustered::_get_wanted_pipeline_data() const {
	GlobalPipelineData wanted = global_pipeline_data_required;
	wanted.key |= global_pipeline_data_remembered.key;
	return wanted;
}

void RenderForwardClustered::_load_remembered_pipeline_features() {
	const String path = RD::get_singleton()->get_pipeline_features_file_path();
	if (path.is_empty() || !FileAccess::exists(path)) {
		return;
	}
	const String stored = FileAccess::get_file_as_string(path);
	const PackedStringArray parts = stored.strip_edges().split(" ", false);
	if (parts.size() < 2 || parts[0] != PIPELINE_FEATURES_FORMAT) {
		return;
	}
	pipeline_features_stored = stored;
	global_pipeline_data_remembered.key = uint32_t(parts[1].to_int()) & _get_rememberable_pipeline_features();
	for (int i = 2; i < parts.size(); i++) {
		if (parts[i].is_valid_int()) {
			scene_shader.shader.register_lazy_precompile_variant(parts[i].to_int(), false);
		}
	}

	const GlobalPipelineData &remembered = global_pipeline_data_remembered;
	if (remembered.use_separate_specular || remembered.use_motion_vectors || remembered.use_lightmaps || remembered.use_voxelgi || remembered.use_pt_signals) {
		scene_shader.enable_advanced_shader_group();
	}
	if (remembered.use_sss_radius) {
		scene_shader.enable_sss_radius_shader_group(false);
	}
	for (uint32_t source_combo = 1; source_combo < 4; source_combo++) {
		if (remembered.used_source_combos & (1u << (source_combo - 1))) {
			scene_shader.enable_lighting_sources_shader_group(source_combo & 1, source_combo & 2, false);
		}
	}
}

void RenderForwardClustered::_store_pipeline_features(bool p_forget_unused) {
	const uint32_t features = (p_forget_unused ? global_pipeline_data_required : _get_wanted_pipeline_data()).key & _get_rememberable_pipeline_features();
	String text = String(PIPELINE_FEATURES_FORMAT) + " " + itos(features);
	for (int variant : scene_shader.shader.get_lazy_precompile_variants(p_forget_unused)) {
		text += " " + itos(variant);
	}
	text += "\n";
	const String path = RD::get_singleton()->get_pipeline_features_file_path();
	if (text == pipeline_features_stored || path.is_empty()) {
		return;
	}
	Ref<FileAccess> f = FileAccess::open(path, FileAccess::WRITE);
	if (f.is_valid() && f->store_string(text)) {
		pipeline_features_stored = text;
	}
}

void RenderForwardClustered::_update_global_pipeline_data_requirements_from_light_storage() {
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	global_pipeline_data_required.use_shadow_cubemaps = light_storage->get_shadow_cubemaps_used();
	global_pipeline_data_required.use_shadow_dual_paraboloid = light_storage->get_shadow_dual_paraboloid_used();
}

void RenderForwardClustered::_geometry_instance_add_surface_with_material(GeometryInstanceForwardClustered *ginstance, uint32_t p_surface, SceneShaderForwardClustered::MaterialData *p_material, uint32_t p_material_id, uint32_t p_shader_id, RID p_mesh) {
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	if (!mesh_storage->mesh_surface_has_buffers(mesh_storage->mesh_get_surface(p_mesh, p_surface))) {
		return;
	}
	uint32_t flags = 0;

	if (p_material->shader_data->uses_sss) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_SUBSURFACE_SCATTERING;
		global_surface_data.sss_used = true;
	}

	if (p_material->shader_data->uses_sss_radius) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_SSS_RADIUS;
	}

	if (p_material->shader_data->uses_temporal_reactive) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_TEMPORAL_REACTIVE;
	}

	if (p_material->shader_data->uses_screen_texture) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_SCREEN_TEXTURE;
		global_surface_data.screen_texture_used = true;
	}

	if (p_material->shader_data->uses_depth_texture) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_DEPTH_TEXTURE;
		global_surface_data.depth_texture_used = true;
	}

	if (p_material->shader_data->uses_back_depth_texture) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_BACK_DEPTH_TEXTURE;
	}

	if (p_material->shader_data->uses_normal_texture) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_NORMAL_TEXTURE;
		global_surface_data.normal_texture_used = true;
	}

	if (ginstance->data->cast_double_sided_shadows) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_DOUBLE_SIDED_SHADOWS;
	}

	if (p_material->shader_data->stencil_enabled) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_STENCIL;
	}

	if (p_material->shader_data->uses_alpha_pass()) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA;
		if (p_material->shader_data->uses_depth_in_alpha_pass()) {
			flags |= GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH;
			flags |= GeometryInstanceSurfaceDataCache::FLAG_PASS_SHADOW;
		}
	} else {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_PASS_OPAQUE;
		flags |= GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH;
		flags |= GeometryInstanceSurfaceDataCache::FLAG_PASS_SHADOW;
	}

	if (p_material->shader_data->uses_particle_trails) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_PARTICLE_TRAILS;
	}

	if (p_material->shader_data->uses_vertex_time && p_material->shader_data->uses_vertex) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_MOTION_VECTOR;
	}

	if (p_material->shader_data->stencil_enabled) {
		if (p_material->shader_data->stencil_flags & SceneShaderForwardClustered::ShaderData::STENCIL_FLAG_READ) {
			// Stencil materials which read from the stencil buffer must be in the alpha pass.
			// This is critical to preserve compatibility once we'll have the compositor.
			if (!(flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA)) {
				String shader_path = p_material->shader_data->path.is_empty() ? "" : "(" + p_material->shader_data->path + ")";
				ERR_PRINT_ED(vformat("Attempting to use a shader %s that reads stencil but is not in the alpha queue. Ensure the material uses alpha blending or has depth_draw disabled or depth_test disabled.", shader_path));
			}
		}
	}

	SceneShaderForwardClustered::MaterialData *material_shadow = nullptr;
	void *surface_shadow = nullptr;
	if (p_material->shader_data->uses_shared_shadow_material()) {
		flags |= GeometryInstanceSurfaceDataCache::FLAG_USES_SHARED_SHADOW_MATERIAL;
		material_shadow = static_cast<SceneShaderForwardClustered::MaterialData *>(RendererRD::MaterialStorage::get_singleton()->material_get_data(scene_shader.default_material, RendererRD::MaterialStorage::SHADER_TYPE_3D));

		RID shadow_mesh = mesh_storage->mesh_get_shadow_mesh(p_mesh);
		if (shadow_mesh.is_valid()) {
			surface_shadow = mesh_storage->mesh_get_surface(shadow_mesh, p_surface);
			if (!mesh_storage->mesh_surface_has_buffers(surface_shadow)) {
				surface_shadow = nullptr;
			}
		}
	} else {
		material_shadow = p_material;
	}

	GeometryInstanceSurfaceDataCache *sdcache = geometry_instance_surface_alloc.alloc();

	sdcache->flags = flags;

	sdcache->shader = p_material->shader_data;
	sdcache->material = p_material;
	sdcache->material_uniform_set = p_material->uniform_set;
	sdcache->surface = mesh_storage->mesh_get_surface(p_mesh, p_surface);
	sdcache->primitive = mesh_storage->mesh_surface_get_primitive(sdcache->surface);
	sdcache->surface_index = p_surface;
	if (p_material->shader_data->is_blended_edge && (flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA) && !(flags & (GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH | GeometryInstanceSurfaceDataCache::FLAG_PASS_OPAQUE))) {
		sdcache->edge_size = mesh_storage->mesh_get_aabb(p_mesh).get_longest_axis_size();
	}

	//shadow
	sdcache->shader_shadow = material_shadow->shader_data;
	sdcache->material_uniform_set_shadow = material_shadow->uniform_set;

	sdcache->surface_shadow = surface_shadow ? surface_shadow : sdcache->surface;
	RendererForwardClusteredFastPath::init_surface_fast_fields(mesh_storage, sdcache);

	sdcache->owner = ginstance;

	GeometryInstanceSurfaceDataCache **place = &ginstance->surface_caches;
	while (sdcache->edge_size > 0.0f && *place != nullptr && (*place)->edge_size == 0.0f) {
		place = &(*place)->next;
	}
	sdcache->next = *place;
	*place = sdcache;

	//sortkey

	sdcache->sort.sort_key1 = 0;
	sdcache->sort.sort_key2 = 0;

	sdcache->sort.surface_index = p_surface;
	sdcache->sort.material_id_hi = (p_material_id & 0xFF000000) >> 24;
	sdcache->sort.material_id_lo = (p_material_id & 0x00FFFFFF);
	sdcache->sort.shader_id = p_shader_id;
	sdcache->sort.geometry_id = p_mesh.get_local_index(); //only meshes can repeat anyway
	sdcache->sort.uses_forward_gi = ginstance->can_sdfgi;
	sdcache->sort.priority = p_material->priority;
	sdcache->sort.uses_projector = ginstance->using_projectors;
	sdcache->sort.uses_softshadow = ginstance->using_softshadows;

	uint64_t format = RendererRD::MeshStorage::get_singleton()->mesh_surface_get_format(sdcache->surface);
	if (p_material->shader_data->uses_tangent && !p_material->shader_data->writes_tangent && !(format & RSE::ARRAY_FORMAT_TANGENT)) {
		String shader_path = p_material->shader_data->path.is_empty() ? "" : "(" + p_material->shader_data->path + ")";
		String mesh_path = mesh_storage->mesh_get_path(p_mesh).is_empty() ? "" : "(" + mesh_storage->mesh_get_path(p_mesh) + ")";
		WARN_PRINT_ED(vformat("Attempting to use a shader %s that requires tangents with a mesh %s that doesn't contain tangents. Ensure that meshes are imported with the 'ensure_tangents' option. If creating your own meshes, add an `ARRAY_TANGENT` array (when using ArrayMesh) or call `generate_tangents()` (when using SurfaceTool).", shader_path, mesh_path));
	}

#if PRELOAD_PIPELINES_ON_SURFACE_CACHE_CONSTRUCTION
	if (!sdcache->compilation_dirty_element.in_list()) {
		geometry_surface_compilation_dirty_list.add(&sdcache->compilation_dirty_element);
	}

	if (!sdcache->compilation_all_element.in_list()) {
		geometry_surface_compilation_all_list.add(&sdcache->compilation_all_element);
	}
#endif
}

void RenderForwardClustered::_geometry_instance_add_surface_with_material_chain(GeometryInstanceForwardClustered *ginstance, uint32_t p_surface, SceneShaderForwardClustered::MaterialData *p_material, RID p_mat_src, RID p_mesh) {
	SceneShaderForwardClustered::MaterialData *material = p_material;
	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();

	_geometry_instance_add_surface_with_material(ginstance, p_surface, material, p_mat_src.get_local_index(), material_storage->material_get_shader_id(p_mat_src), p_mesh);

	while (material->next_pass.is_valid()) {
		RID next_pass = material->next_pass;
		material = static_cast<SceneShaderForwardClustered::MaterialData *>(material_storage->material_get_data(next_pass, RendererRD::MaterialStorage::SHADER_TYPE_3D));
		if (!material || !material->shader_data->is_valid()) {
			break;
		}
		_geometry_instance_add_surface_with_material(ginstance, p_surface, material, next_pass.get_local_index(), material_storage->material_get_shader_id(next_pass), p_mesh);
	}
}

void RenderForwardClustered::_geometry_instance_add_surface(GeometryInstanceForwardClustered *ginstance, uint32_t p_surface, RID p_material, RID p_mesh) {
	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();
	RID m_src;

	m_src = ginstance->data->material_override.is_valid() ? ginstance->data->material_override : p_material;

	SceneShaderForwardClustered::MaterialData *material = nullptr;

	if (m_src.is_valid()) {
		if (ginstance->data->dirty_dependencies && material_storage->owns_material(m_src)) {
			material_storage->material_update_dependency(m_src, &ginstance->data->dependency_tracker);
		}
		material = static_cast<SceneShaderForwardClustered::MaterialData *>(material_storage->material_get_data(m_src, RendererRD::MaterialStorage::SHADER_TYPE_3D));
		if (!material || !material->shader_data->is_valid()) {
			material = nullptr;
		}
	}

	if (!material) {
		material = static_cast<SceneShaderForwardClustered::MaterialData *>(material_storage->material_get_data(scene_shader.default_material, RendererRD::MaterialStorage::SHADER_TYPE_3D));
		m_src = scene_shader.default_material;
	}

	ERR_FAIL_NULL(material);

	_geometry_instance_add_surface_with_material_chain(ginstance, p_surface, material, m_src, p_mesh);

	if (ginstance->data->material_overlay.is_valid()) {
		m_src = ginstance->data->material_overlay;
		if (ginstance->data->dirty_dependencies && material_storage->owns_material(m_src)) {
			material_storage->material_update_dependency(m_src, &ginstance->data->dependency_tracker);
		}

		material = static_cast<SceneShaderForwardClustered::MaterialData *>(material_storage->material_get_data(m_src, RendererRD::MaterialStorage::SHADER_TYPE_3D));
		if (material && material->shader_data->is_valid()) {
			_geometry_instance_add_surface_with_material_chain(ginstance, p_surface, material, m_src, p_mesh);
		}
	}
	const void *const surface = RendererRD::MeshStorage::get_singleton()->mesh_get_surface(p_mesh, p_surface);
	uint32_t passes = 0;
	for (const GeometryInstanceSurfaceDataCache *cache = ginstance->surface_caches; cache; cache = cache->next) {
		passes += cache->surface == surface;
	}
	for (GeometryInstanceSurfaceDataCache *cache = passes > 1 ? ginstance->surface_caches : nullptr; cache; cache = cache->next) {
		cache->drawn_in_passes = cache->drawn_in_passes || cache->surface == surface;
	}
}

void RenderForwardClustered::_geometry_instance_update(RenderGeometryInstance *p_geometry_instance) {
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	RendererRD::ParticlesStorage *particles_storage = RendererRD::ParticlesStorage::get_singleton();
	GeometryInstanceForwardClustered *ginstance = static_cast<GeometryInstanceForwardClustered *>(p_geometry_instance);

	if (ginstance->data->dirty_dependencies) {
		ginstance->data->dependency_tracker.update_begin();
		RSG::utilities->base_update_dependency(ginstance->data->base, &ginstance->data->dependency_tracker);
	}

	//add geometry for drawing
	switch (ginstance->data->base_type) {
		case RSE::INSTANCE_MESH: {
			const RID *materials = nullptr;
			uint32_t surface_count;
			RID mesh = ginstance->data->base;

			materials = mesh_storage->mesh_get_surface_count_and_materials(mesh, surface_count);
			if (materials) {
				//if no materials, no surfaces.
				const RID *inst_materials = ginstance->data->surface_materials.ptr();
				uint32_t surf_mat_count = ginstance->data->surface_materials.size();

				for (uint32_t j = 0; j < surface_count; j++) {
					RID material = (j < surf_mat_count && inst_materials[j].is_valid()) ? inst_materials[j] : materials[j];
					_geometry_instance_add_surface(ginstance, j, material, mesh);
				}
			}

			ginstance->instance_count = 1;

		} break;

		case RSE::INSTANCE_MULTIMESH: {
			RID mesh = mesh_storage->multimesh_get_mesh(ginstance->data->base);
			if (mesh.is_valid()) {
				const RID *materials = nullptr;
				uint32_t surface_count;

				materials = mesh_storage->mesh_get_surface_count_and_materials(mesh, surface_count);
				if (materials) {
					const RID *inst_materials = ginstance->data->surface_materials.ptr();
					uint32_t surf_mat_count = ginstance->data->surface_materials.size();
					for (uint32_t j = 0; j < surface_count; j++) {
						RID material = (j < surf_mat_count && inst_materials[j].is_valid()) ? inst_materials[j] : materials[j];
						_geometry_instance_add_surface(ginstance, j, material, mesh);
					}
				}

				ginstance->instance_count = mesh_storage->multimesh_get_instances_to_draw(ginstance->data->base);
			}

		} break;
#if 0
		case RSE::INSTANCE_IMMEDIATE: {
			RasterizerStorageGLES3::Immediate *immediate = storage->immediate_owner.get_or_null(inst->base);
			ERR_CONTINUE(!immediate);

			_add_geometry(immediate, inst, nullptr, -1, p_depth_pass, p_shadow_pass);

		} break;
#endif
		case RSE::INSTANCE_PARTICLES: {
			int draw_passes = particles_storage->particles_get_draw_passes(ginstance->data->base);

			for (int j = 0; j < draw_passes; j++) {
				RID mesh = particles_storage->particles_get_draw_pass_mesh(ginstance->data->base, j);
				if (!mesh.is_valid()) {
					continue;
				}
				if (ginstance->data->dirty_dependencies) {
					RSG::utilities->base_update_dependency(mesh, &ginstance->data->dependency_tracker);
				}

				const RID *materials = nullptr;
				uint32_t surface_count;

				materials = mesh_storage->mesh_get_surface_count_and_materials(mesh, surface_count);
				if (materials) {
					for (uint32_t k = 0; k < surface_count; k++) {
						_geometry_instance_add_surface(ginstance, k, materials[k], mesh);
					}
				}
			}

			ginstance->instance_count = particles_storage->particles_get_amount(ginstance->data->base, ginstance->trail_steps);

		} break;

		default: {
		}
	}

	//Fill push constant

	ginstance->base_flags = 0;

	bool store_transform = true;
	if (ginstance->data->base_type == RSE::INSTANCE_MULTIMESH) {
		ginstance->base_flags |= INSTANCE_DATA_FLAG_MULTIMESH;

		if (mesh_storage->multimesh_get_transform_format(ginstance->data->base) == RSE::MULTIMESH_TRANSFORM_2D) {
			ginstance->base_flags |= INSTANCE_DATA_FLAG_MULTIMESH_FORMAT_2D;
		}
		if (mesh_storage->multimesh_uses_colors(ginstance->data->base)) {
			ginstance->base_flags |= INSTANCE_DATA_FLAG_MULTIMESH_HAS_COLOR;
		}
		if (mesh_storage->multimesh_uses_custom_data(ginstance->data->base)) {
			ginstance->base_flags |= INSTANCE_DATA_FLAG_MULTIMESH_HAS_CUSTOM_DATA;
		}
		if (mesh_storage->multimesh_uses_indirect(ginstance->data->base)) {
			ginstance->base_flags |= INSTANCE_DATA_FLAG_MULTIMESH_INDIRECT;
		}

		ginstance->transforms_uniform_set = mesh_storage->multimesh_get_3d_uniform_set(ginstance->data->base, scene_shader.default_shader_rd, TRANSFORMS_UNIFORM_SET);

	} else if (ginstance->data->base_type == RSE::INSTANCE_PARTICLES) {
		ginstance->base_flags |= INSTANCE_DATA_FLAG_PARTICLES;
		ginstance->base_flags |= INSTANCE_DATA_FLAG_MULTIMESH;

		ginstance->base_flags |= INSTANCE_DATA_FLAG_MULTIMESH_HAS_COLOR;
		ginstance->base_flags |= INSTANCE_DATA_FLAG_MULTIMESH_HAS_CUSTOM_DATA;

		//for particles, stride is the trail size
		ginstance->base_flags |= (ginstance->trail_steps << INSTANCE_DATA_FLAGS_PARTICLE_TRAIL_SHIFT);

		if (!particles_storage->particles_is_using_local_coords(ginstance->data->base)) {
			store_transform = false;
		}
		if (particles_storage->particles_get_frame_counter(ginstance->data->base) == 0) {
			// Particles haven't been cleared or updated, update once now to ensure they are ready to render.
			particles_storage->update_particles();
		}

		ginstance->transforms_uniform_set = particles_storage->particles_get_instance_buffer_uniform_set(ginstance->data->base, scene_shader.default_shader_rd, TRANSFORMS_UNIFORM_SET);

		if (ginstance->data->dirty_dependencies) {
			particles_storage->particles_update_dependency(ginstance->data->base, &ginstance->data->dependency_tracker);
		}
	} else if (ginstance->data->base_type == RSE::INSTANCE_MESH) {
		if (mesh_storage->skeleton_is_valid(ginstance->data->skeleton)) {
			ginstance->transforms_uniform_set = mesh_storage->skeleton_get_3d_uniform_set(ginstance->data->skeleton, scene_shader.default_shader_rd, TRANSFORMS_UNIFORM_SET);
			if (ginstance->data->dirty_dependencies) {
				mesh_storage->skeleton_update_dependency(ginstance->data->skeleton, &ginstance->data->dependency_tracker);
			}
		} else {
			ginstance->transforms_uniform_set = RID();
		}
	}

	ginstance->store_transform_cache = store_transform;
	ginstance->can_sdfgi = ginstance->wants_sdfgi();

	if (ginstance->data->dirty_dependencies) {
		ginstance->data->dependency_tracker.update_end();
		ginstance->data->dirty_dependencies = false;
	}

	ginstance->dirty_list_element.remove_from_list();
}

static RD::FramebufferFormatID _get_color_framebuffer_format_for_pipeline(RD::DataFormat p_color_format, bool p_can_be_storage, RD::TextureSamples p_samples, bool p_specular, bool p_velocity, uint32_t p_view_count, bool p_bounce_source = false, bool p_reflection_source = false, bool p_sss_radius = false) {
	const bool multisampling = p_samples > RD::TEXTURE_SAMPLES_1;
	RD::AttachmentFormat attachment;
	attachment.samples = p_samples;

	RD::AttachmentFormat unused_attachment;
	unused_attachment.usage_flags = RD::AttachmentFormat::UNUSED_ATTACHMENT;

	thread_local Vector<RD::AttachmentFormat> attachments;
	attachments.clear();

	// Color attachment.
	attachment.format = p_color_format;
	attachment.usage_flags = RenderSceneBuffersRD::get_color_usage_bits(false, multisampling, p_can_be_storage);
	attachments.push_back(attachment);

	if (p_specular) {
		attachment.format = RenderForwardClustered::RenderBufferDataForwardClustered::get_specular_format();
		attachment.usage_flags = RenderForwardClustered::RenderBufferDataForwardClustered::get_specular_usage_bits(false, multisampling, p_can_be_storage);
		attachments.push_back(attachment);
	} else {
		attachments.push_back(unused_attachment);
	}

	if (p_velocity) {
		attachment.format = RenderSceneBuffersRD::get_velocity_format();
		attachment.usage_flags = RenderSceneBuffersRD::get_velocity_usage_bits(false, multisampling, p_can_be_storage);
		attachments.push_back(attachment);
	} else {
		attachments.push_back(unused_attachment);
	}

	if (p_bounce_source || p_reflection_source || p_velocity) {
		attachment.format = RendererRD::SSEffects::LIGHTING_SOURCE_FORMAT;
		attachment.usage_flags = RendererRD::SSEffects::LIGHTING_SOURCE_USAGE_BITS;
		attachments.push_back(p_bounce_source ? attachment : unused_attachment);
		attachments.push_back(p_reflection_source ? attachment : unused_attachment);

		attachment.format = RD::DATA_FORMAT_R8_UNORM;
		attachment.usage_flags = RenderSceneBuffersRD::get_reactive_usage_bits(multisampling, p_can_be_storage);
		attachments.push_back(p_velocity ? attachment : unused_attachment);
	}

	if (p_sss_radius) {
		while (attachments.size() < 6) {
			attachments.push_back(unused_attachment);
		}
		attachment.format = RenderForwardClustered::RenderBufferDataForwardClustered::get_specular_format();
		attachment.usage_flags = RenderForwardClustered::RenderBufferDataForwardClustered::get_specular_usage_bits(false, multisampling, p_can_be_storage);
		attachments.push_back(attachment);
	}

	// Depth attachment.
	attachment.format = RenderSceneBuffersRD::get_depth_format(false, multisampling, p_can_be_storage);
	attachment.usage_flags = RenderSceneBuffersRD::get_depth_usage_bits(false, multisampling, p_can_be_storage);
	attachments.push_back(attachment);

	thread_local Vector<RD::FramebufferPass> passes;
	passes.resize(1);
	passes.ptrw()[0].color_attachments.resize(attachments.size() - 1);

	int *color_attachments = passes.ptrw()[0].color_attachments.ptrw();
	for (int64_t i = 0; i < attachments.size() - 1; i++) {
		color_attachments[i] = (attachments[i].usage_flags == RD::AttachmentFormat::UNUSED_ATTACHMENT) ? RD::ATTACHMENT_UNUSED : i;
	}

	passes.ptrw()[0].depth_attachment = attachments.size() - 1;

	return RD::get_singleton()->framebuffer_format_create_multipass(attachments, passes, p_view_count);
}

static RD::FramebufferFormatID _get_reflection_probe_color_framebuffer_format_for_pipeline(bool p_storage) {
	RD::AttachmentFormat attachment;
	thread_local Vector<RD::AttachmentFormat> attachments;
	attachments.clear();

	attachment.format = RendererRD::LightStorage::get_reflection_probe_color_format();
	attachment.usage_flags = RendererRD::LightStorage::get_reflection_probe_color_usage_bits(p_storage);
	attachments.push_back(attachment);

	attachment.format = RendererRD::LightStorage::get_reflection_probe_depth_format();
	attachment.usage_flags = RendererRD::LightStorage::get_reflection_probe_depth_usage_bits();
	attachments.push_back(attachment);

	return RD::get_singleton()->framebuffer_format_create(attachments);
}

static RD::FramebufferFormatID _get_depth_framebuffer_format_for_pipeline(bool p_can_be_storage, RD::TextureSamples p_samples, bool p_normal_roughness, bool p_voxelgi, bool p_pt_signals = false) {
	const bool multisampling = p_samples > RD::TEXTURE_SAMPLES_1;
	RD::AttachmentFormat attachment;
	attachment.samples = p_samples;

	thread_local LocalVector<RD::AttachmentFormat> attachments;
	attachments.clear();

	attachment.format = RenderSceneBuffersRD::get_depth_format(false, multisampling, p_can_be_storage);
	attachment.usage_flags = RenderSceneBuffersRD::get_depth_usage_bits(false, multisampling, p_can_be_storage);
	attachments.push_back(attachment);

	if (p_normal_roughness) {
		attachment.format = RenderForwardClustered::RenderBufferDataForwardClustered::get_normal_roughness_format();
		attachment.usage_flags = RenderForwardClustered::RenderBufferDataForwardClustered::get_normal_roughness_usage_bits(false, multisampling, p_can_be_storage);
		attachments.push_back(attachment);
	}

	if (p_voxelgi) {
		attachment.format = RenderForwardClustered::RenderBufferDataForwardClustered::get_voxelgi_format();
		attachment.usage_flags = RenderForwardClustered::RenderBufferDataForwardClustered::get_voxelgi_usage_bits(false, multisampling, p_can_be_storage);
		attachments.push_back(attachment);
	}

	if (p_pt_signals && !multisampling) {
		attachment.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		attachment.usage_flags = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;
		attachments.push_back(attachment);
		attachments.push_back(attachment);
	}

	thread_local Vector<RD::FramebufferPass> passes;
	passes.resize(1);
	passes.ptrw()[0].color_attachments.resize(attachments.size() - 1);

	int *color_attachments = passes.ptrw()[0].color_attachments.ptrw();
	for (int64_t i = 1; i < attachments.size(); i++) {
		color_attachments[i - 1] = (attachments[i].usage_flags == RD::AttachmentFormat::UNUSED_ATTACHMENT) ? RD::ATTACHMENT_UNUSED : i;
	}

	passes.ptrw()[0].depth_attachment = 0;

	return RD::get_singleton()->framebuffer_format_create_multipass(Vector<RD::AttachmentFormat>(attachments), passes);
}

static RD::FramebufferFormatID _get_shadow_cubemap_framebuffer_format_for_pipeline() {
	thread_local LocalVector<RD::AttachmentFormat> attachments;
	attachments.clear();

	RD::AttachmentFormat attachment;
	attachment.format = RendererRD::LightStorage::get_cubemap_depth_format();
	attachment.usage_flags = RendererRD::LightStorage::get_cubemap_depth_usage_bits();
	attachments.push_back(attachment);

	return RD::get_singleton()->framebuffer_format_create(Vector<RD::AttachmentFormat>(attachments));
}

static RD::FramebufferFormatID _get_shadow_atlas_framebuffer_format_for_pipeline(bool p_use_16_bits) {
	thread_local LocalVector<RD::AttachmentFormat> attachments;
	attachments.clear();

	RD::AttachmentFormat attachment;
	attachment.format = RendererRD::LightStorage::get_shadow_atlas_depth_format(p_use_16_bits);
	attachment.usage_flags = RendererRD::LightStorage::get_shadow_atlas_depth_usage_bits();
	attachments.push_back(attachment);

	return RD::get_singleton()->framebuffer_format_create(Vector<RD::AttachmentFormat>(attachments));
}

static RD::FramebufferFormatID _get_reflection_probe_depth_framebuffer_format_for_pipeline() {
	thread_local LocalVector<RD::AttachmentFormat> attachments;
	attachments.clear();

	RD::AttachmentFormat attachment;
	attachment.format = RendererRD::LightStorage::get_reflection_probe_depth_format();
	attachment.usage_flags = RendererRD::LightStorage::get_reflection_probe_depth_usage_bits();
	attachments.push_back(attachment);

	return RD::get_singleton()->framebuffer_format_create(Vector<RD::AttachmentFormat>(attachments));
}

bool RenderForwardClustered::_mesh_compile_pipeline_for_surface(SceneShaderForwardClustered::ShaderData *p_shader, void *p_mesh_surface, bool p_ubershader, bool p_instanced_surface, RSE::PipelineSource p_source, SceneShaderForwardClustered::ShaderData::PipelineKey &r_pipeline_key, Vector<ShaderPipelinePair> *r_pipeline_pairs, bool p_high_priority) {
	if (p_source == RSE::PIPELINE_SOURCE_SURFACE && r_pipeline_pairs == nullptr && !p_shader->poll_or_start_variant(r_pipeline_key.version, r_pipeline_key.color_pass_flags, p_ubershader)) {
		return false;
	}
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	uint64_t input_mask = p_shader->get_vertex_input_mask(r_pipeline_key.version, r_pipeline_key.color_pass_flags, p_ubershader);
	bool pipeline_motion_vectors = r_pipeline_key.color_pass_flags & SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_MOTION_VECTORS;
	bool emulate_point_size = p_shader->uses_point_size && scene_shader.emulate_point_size;
	r_pipeline_key.vertex_format_id = mesh_storage->mesh_surface_get_vertex_format(p_mesh_surface, input_mask, p_instanced_surface, pipeline_motion_vectors, emulate_point_size);
	r_pipeline_key.ubershader = p_ubershader;

	p_shader->pipeline_hash_map.compile_pipeline(r_pipeline_key, r_pipeline_key.hash(), p_source, p_ubershader && p_high_priority);

	if (r_pipeline_pairs != nullptr) {
		r_pipeline_pairs->push_back({ p_shader, r_pipeline_key });
		return true;
	}
	return !GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/add_objects_when_pipelines_ready") || p_shader->pipeline_hash_map.is_finished(r_pipeline_key.hash());
}

bool RenderForwardClustered::_mesh_compile_pipelines_for_surface(const SurfacePipelineData &p_surface, const GlobalPipelineData &p_global, RSE::PipelineSource p_source, Vector<ShaderPipelinePair> *r_pipeline_pairs, bool *r_motion_ready) {
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	bool octmap_use_storage = !copy_effects->get_raster_effects().has_flag(RendererRD::CopyEffects::RASTER_EFFECT_OCTMAP);

	// Retrieve from the scene shader which groups are currently enabled.
	const bool multiview_enabled = p_global.use_multiview && scene_shader.is_multiview_shader_group_enabled();
	const RD::DataFormat buffers_color_format = _render_buffers_get_preferred_color_format();
	const bool buffers_can_be_storage = _render_buffers_can_be_storage();

	SurfacePipelineCacheKey cache_key;
	const bool use_cache = (r_pipeline_pairs == nullptr);
	if (use_cache) {
		cache_key.global_key = p_global.key;
		cache_key.shader_gen = p_surface.shader->pipeline_generation;
		cache_key.specialization_changes = scene_shader.default_specialization_changes;
		cache_key.shadow_shader_gen = p_surface.uses_depth ? p_surface.shader_shadow->pipeline_generation : 0;
		cache_key.surface_format = mesh_storage->mesh_surface_get_format(p_surface.mesh_surface);
		cache_key.shadow_surface_format = p_surface.uses_depth ? mesh_storage->mesh_surface_get_format(p_surface.mesh_surface_shadow) : 0;
		cache_key.env_flags = (uint32_t(buffers_color_format) << 8) |
				(buffers_can_be_storage ? 1u : 0u) |
				(octmap_use_storage ? 2u : 0u) |
				(multiview_enabled ? 4u : 0u) |
				(scene_shader.is_sss_radius_shader_group_enabled(false) ? 8u : 0u) |
				(scene_shader.is_sss_radius_shader_group_enabled(true) ? 16u : 0u) |
				(scene_shader.emulate_point_size ? 32u : 0u);
		cache_key.surface_flags = (uint32_t(mesh_storage->mesh_surface_get_primitive(p_surface.mesh_surface)) << 16) |
				(p_surface.uses_depth ? (uint32_t(mesh_storage->mesh_surface_get_primitive(p_surface.mesh_surface_shadow)) << 8) : 0u) |
				(p_surface.instanced ? 1u : 0u) |
				(p_surface.uses_opaque ? 2u : 0u) |
				(p_surface.uses_transparent ? 4u : 0u) |
				(p_surface.uses_back_depth ? 8u : 0u) |
				(p_surface.uses_depth ? 16u : 0u) |
				(p_surface.can_use_lightmap ? 32u : 0u) |
				(p_surface.uses_separate_specular ? 64u : 0u);
		MutexLock cache_lock(surface_pipeline_cache_mutex);
		const bool *pending = compiled_surface_pipeline_cache.has(cache_key) ? nullptr : pending_surface_pipeline_cache.getptr(cache_key);
		if (pending != nullptr) {
			if (r_motion_ready != nullptr) {
				*r_motion_ready = false;
			}
			return *pending;
		}
		if (compiled_surface_pipeline_cache.has(cache_key)) {
			if (r_motion_ready != nullptr) {
				*r_motion_ready = true;
			}
			return true;
		}
	}

	bool all_ready = true;
	bool motion_ready = true;
	const bool motion_later = _do_motion_pipelines_come_later() && use_cache && p_global.use_motion_vectors && p_global.use_color_without_motion;

	// Set the attributes common to all pipelines.
	SceneShaderForwardClustered::ShaderData::PipelineKey pipeline_key;
	pipeline_key.cull_mode = RD::POLYGON_CULL_DISABLED;
	pipeline_key.primitive_type = mesh_storage->mesh_surface_get_primitive(p_surface.mesh_surface);
	pipeline_key.wireframe = false;

	// Grab the shader and surface used for most passes.
	const uint32_t multiview_iterations = multiview_enabled ? 2 : 1;
	const uint32_t lightmap_iterations = p_global.use_lightmaps && p_surface.can_use_lightmap ? 2 : 1;
	const uint32_t alpha_iterations = p_surface.uses_transparent ? 2 : 1;
	for (uint32_t multiview = 0; multiview < multiview_iterations; multiview++) {
		for (uint32_t lightmap = 0; lightmap < lightmap_iterations; lightmap++) {
			for (uint32_t alpha = p_surface.uses_opaque ? 0 : 1; alpha < alpha_iterations; alpha++) {
				// Generate all the possible variants used during the color pass.
				pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_COLOR_PASS;
				pipeline_key.color_pass_flags = 0;

				if (lightmap) {
					pipeline_key.color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_LIGHTMAP;
				}

				if (alpha) {
					pipeline_key.color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_TRANSPARENT;
				}

				if (multiview) {
					pipeline_key.color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_MULTIVIEW;
				} else if (p_global.use_reflection_probes) {
					// Reflection probe can't be rendered in multiview.
					pipeline_key.framebuffer_format_id = _get_reflection_probe_color_framebuffer_format_for_pipeline(octmap_use_storage);
					all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
				}

				// View count is assumed to be 2 as the configuration is dependent on the viewport. It's likely a safe assumption for stereo rendering.
				uint32_t view_count = multiview ? 2 : 1;
				const bool motion_only = !alpha && p_global.use_motion_vectors && !p_global.use_color_without_motion;
				if (!motion_only) {
					pipeline_key.framebuffer_format_id = _get_color_framebuffer_format_for_pipeline(buffers_color_format, buffers_can_be_storage, RD::TextureSamples(p_global.texture_samples), false, false, view_count);
					all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
				}
				if (alpha) {
					continue;
				}

				// Generate all the possible variants used during the advanced color passes.
				const uint32_t separate_specular_iterations = p_global.use_separate_specular && (p_global.use_separate_specular_for_all || p_surface.uses_separate_specular) ? 2 : 1;
				const uint32_t motion_vectors_iterations = p_global.use_motion_vectors ? 2 : 1;
				const uint32_t source_combos = (p_global.used_source_combos >> (multiview ? 3 : 0)) & 7;
				uint32_t base_color_pass_flags = pipeline_key.color_pass_flags;
				for (uint32_t separate_specular = 0; separate_specular < separate_specular_iterations; separate_specular++) {
					for (uint32_t motion_vectors = motion_only ? 1 : 0; motion_vectors < motion_vectors_iterations; motion_vectors++) {
						if (!separate_specular && !motion_vectors && !source_combos) {
							// This case was already generated.
							continue;
						}

						const uint32_t sss_radius_iterations = (separate_specular && p_global.use_sss_radius && scene_shader.is_sss_radius_shader_group_enabled(multiview)) ? 2 : 1;
						for (uint32_t sss_radius = 0; sss_radius < sss_radius_iterations; sss_radius++) {
							pipeline_key.color_pass_flags = base_color_pass_flags;

							if (separate_specular) {
								pipeline_key.color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_SEPARATE_SPECULAR;
							}

							if (motion_vectors) {
								pipeline_key.color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_MOTION_VECTORS;
							}

							if (sss_radius) {
								pipeline_key.color_pass_flags |= SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_SSS_RADIUS;
							}

							const uint32_t iteration_color_pass_flags = pipeline_key.color_pass_flags;
							pipeline_key.framebuffer_format_id = _get_color_framebuffer_format_for_pipeline(buffers_color_format, buffers_can_be_storage, RD::TextureSamples(p_global.texture_samples), separate_specular, motion_vectors, view_count, false, false, sss_radius);
							bool &variant_ready = motion_later && motion_vectors ? motion_ready : all_ready;
							const bool high_priority = !motion_later || !motion_vectors;
							variant_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs, high_priority) && variant_ready;

							for (uint32_t source_combo = 1; source_combo < 4; source_combo++) {
								if (!(source_combos & (1u << (source_combo - 1)))) {
									continue;
								}

								const bool bounce_source = source_combo & 1;
								const bool reflection_source = source_combo & 2;
								pipeline_key.color_pass_flags = iteration_color_pass_flags | (bounce_source ? SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_BOUNCE_SOURCE : 0) | (reflection_source ? SceneShaderForwardClustered::PIPELINE_COLOR_PASS_FLAG_REFLECTION_SOURCE : 0);
								pipeline_key.framebuffer_format_id = _get_color_framebuffer_format_for_pipeline(buffers_color_format, buffers_can_be_storage, RD::TextureSamples(p_global.texture_samples), separate_specular, motion_vectors, view_count, bounce_source, reflection_source, sss_radius);
								variant_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs, high_priority) && variant_ready;
							}
						}
					}
				}
			}
		}
	}

	if (p_surface.uses_back_depth) {
		pipeline_key.color_pass_flags = 0;
		pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_BACK_DEPTH;
		pipeline_key.framebuffer_format_id = _get_depth_framebuffer_format_for_pipeline(buffers_can_be_storage, RD::TEXTURE_SAMPLES_1, false, false);
		all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
	}

	if (p_surface.uses_depth) {
		// Generate the depth pipelines if the material supports depth or it must be part of the shadow pass.
		pipeline_key.color_pass_flags = 0;

		if (p_global.use_normal_and_roughness) {
			// A lot of different effects rely on normal and roughness being written to during the depth pass.
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS;
			pipeline_key.framebuffer_format_id = _get_depth_framebuffer_format_for_pipeline(buffers_can_be_storage, RD::TextureSamples(p_global.texture_samples), true, false);
			all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
		}

		if (p_global.use_voxelgi) {
			// Depth pass with VoxelGI support.
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS_AND_VOXEL_GI;
			pipeline_key.framebuffer_format_id = _get_depth_framebuffer_format_for_pipeline(buffers_can_be_storage, RD::TextureSamples(p_global.texture_samples), true, true);
			all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
		}

		if (p_global.use_pt_signals && p_global.texture_samples == RD::TEXTURE_SAMPLES_1) {
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_NORMAL_AND_ROUGHNESS_AND_PT_SIGNALS;
			pipeline_key.framebuffer_format_id = _get_depth_framebuffer_format_for_pipeline(buffers_can_be_storage, RD::TEXTURE_SAMPLES_1, true, false, true);
			all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
		}

		if (p_global.use_sdfgi) {
			// Depth pass with SDFGI support.
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_WITH_SDF;
			pipeline_key.framebuffer_format_id = _get_depth_framebuffer_format_for_pipeline(buffers_can_be_storage, RD::TextureSamples(p_global.texture_samples), false, false);
			all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;

			// Depth pass with SDFGI support for an empty framebuffer.
			pipeline_key.framebuffer_format_id = RD::get_singleton()->framebuffer_format_create_empty();
			all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader, p_surface.mesh_surface, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
		}

		// The dedicated depth passes use a different version of the surface and the shader.
		pipeline_key.primitive_type = mesh_storage->mesh_surface_get_primitive(p_surface.mesh_surface_shadow);
		pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS;
		pipeline_key.framebuffer_format_id = _get_depth_framebuffer_format_for_pipeline(buffers_can_be_storage, RD::TextureSamples(p_global.texture_samples), false, false);
		all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader_shadow, p_surface.mesh_surface_shadow, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;

		if (p_global.use_shadow_dual_paraboloid) {
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_DP;
			all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader_shadow, p_surface.mesh_surface_shadow, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
		}

		if (p_global.use_shadow_cubemaps) {
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS;
			pipeline_key.framebuffer_format_id = _get_shadow_cubemap_framebuffer_format_for_pipeline();
			all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader_shadow, p_surface.mesh_surface_shadow, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
		}

		// Atlas shadowmaps (omni lights) can be in both 16-bit and 32-bit versions.
		const uint32_t use_16_bits_start = p_global.use_32_bit_shadows ? 0 : 1;
		const uint32_t use_16_bits_iterations = p_global.use_16_bit_shadows ? 2 : 1;
		for (uint32_t use_16_bits = use_16_bits_start; use_16_bits < use_16_bits_iterations; use_16_bits++) {
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS;
			pipeline_key.framebuffer_format_id = _get_shadow_atlas_framebuffer_format_for_pipeline(use_16_bits);
			all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader_shadow, p_surface.mesh_surface_shadow, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;

			if (p_global.use_shadow_dual_paraboloid) {
				pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS_DP;
				all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader_shadow, p_surface.mesh_surface_shadow, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
			}
		}

		if (p_global.use_reflection_probes) {
			// Depth pass for reflection probes. Normally this will be redundant as the format is the exact same as the shadow cubemap.
			pipeline_key.version = SceneShaderForwardClustered::PIPELINE_VERSION_DEPTH_PASS;
			pipeline_key.framebuffer_format_id = _get_reflection_probe_depth_framebuffer_format_for_pipeline();
			all_ready = _mesh_compile_pipeline_for_surface(p_surface.shader_shadow, p_surface.mesh_surface_shadow, true, p_surface.instanced, p_source, pipeline_key, r_pipeline_pairs) && all_ready;
		}
	}

	if (use_cache) {
		MutexLock cache_lock(surface_pipeline_cache_mutex);
		if (all_ready && motion_ready) {
			if (compiled_surface_pipeline_cache.size() >= 8192) {
				compiled_surface_pipeline_cache.clear();
			}
			compiled_surface_pipeline_cache.insert(cache_key);
		} else {
			pending_surface_pipeline_cache.insert(cache_key, all_ready);
		}
	}
	if (r_motion_ready != nullptr) {
		*r_motion_ready = motion_ready && all_ready;
	}
	return all_ready;
}

bool RenderForwardClustered::_mesh_generate_all_pipelines_for_surface_cache(GeometryInstanceSurfaceDataCache *p_surface_cache, const GlobalPipelineData &p_global, bool *r_motion_ready) {
	bool uses_alpha_pass = (p_surface_cache->flags & GeometryInstanceSurfaceDataCache::FLAG_PASS_ALPHA) != 0;
	float multiplied_fade_alpha = p_surface_cache->owner->get_own_alpha() * p_surface_cache->owner->parent_fade_alpha;
	bool uses_fade = !dithered_instance_fade && ((multiplied_fade_alpha < FADE_ALPHA_PASS_THRESHOLD) || p_surface_cache->owner->fade_near || p_surface_cache->owner->fade_far);
	SurfacePipelineData surface;
	surface.mesh_surface = p_surface_cache->surface;
	surface.mesh_surface_shadow = p_surface_cache->surface_shadow;
	surface.shader = p_surface_cache->shader;
	surface.shader_shadow = p_surface_cache->shader_shadow;
	surface.instanced = p_surface_cache->owner->mesh_instance.is_valid();
	surface.uses_opaque = !uses_alpha_pass;
	surface.uses_transparent = uses_alpha_pass || uses_fade;
	surface.uses_back_depth = (p_surface_cache->flags & GeometryInstanceSurfaceDataCache::FLAG_USES_BACK_DEPTH_TEXTURE) != 0;
	surface.uses_depth = (p_surface_cache->flags & (GeometryInstanceSurfaceDataCache::FLAG_PASS_DEPTH | GeometryInstanceSurfaceDataCache::FLAG_PASS_OPAQUE | GeometryInstanceSurfaceDataCache::FLAG_PASS_SHADOW)) != 0;
	surface.can_use_lightmap = p_surface_cache->owner->lightmap_instance.is_valid() || p_surface_cache->owner->lightmap_sh;
	surface.uses_separate_specular = p_surface_cache->drawn_with_skin || (surface.instanced && surface.uses_opaque && int(p_surface_cache->sort.priority) > -RSE::MATERIAL_RENDER_PRIORITY_MIN) || (p_surface_cache->flags & (GeometryInstanceSurfaceDataCache::FLAG_USES_SUBSURFACE_SCATTERING | GeometryInstanceSurfaceDataCache::FLAG_USES_SSS_RADIUS | GeometryInstanceSurfaceDataCache::FLAG_USES_TEMPORAL_REACTIVE)) != 0;
	return _mesh_compile_pipelines_for_surface(surface, p_global, RSE::PIPELINE_SOURCE_SURFACE, nullptr, r_motion_ready);
}

bool RenderForwardClustered::_update_surface_pipelines(GeometryInstanceSurfaceDataCache *p_surface_cache, const GlobalPipelineData &p_global) {
	const bool ready = _mesh_generate_all_pipelines_for_surface_cache(p_surface_cache, p_global, &p_surface_cache->motion_pipelines_ready);
	return ready && (!_do_motion_pipelines_come_later() || p_surface_cache->motion_pipelines_ready);
}

void RenderForwardClustered::_update_dirty_geometry_instances() {
	const uint64_t from_usec = unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() : 0;
	while (geometry_instance_dirty_list.first()) {
		fill_times.changed_objects++;
		_geometry_instance_update(geometry_instance_dirty_list.first()->self());
	}
	const uint64_t changed_usec = unlikely(fill_times.enabled) ? OS::get_singleton()->get_ticks_usec() : 0;

	_update_dirty_geometry_pipelines();
	if (unlikely(fill_times.enabled)) {
		fill_times.changed_usec += changed_usec - from_usec;
		fill_times.pipelines_usec += OS::get_singleton()->get_ticks_usec() - changed_usec;
	}
}

void RenderForwardClustered::_update_dirty_geometry_pipelines() {
	const uint64_t variants_finished = ShaderRD::get_lazy_variants_finished();
	{
		MutexLock cache_lock(surface_pipeline_cache_mutex);
		pending_surface_pipeline_cache.clear();
	}
	const GlobalPipelineData global_pipeline_data_wanted = _get_wanted_pipeline_data();
	if (global_pipeline_data_wanted.key != global_pipeline_data_compiled.key) {
		if (unlikely(OS::get_singleton()->get_environment("GARDEN_FRAME_STALL_MS").to_float() > 0.0)) {
			print_line(vformat("[GARDEN_PIPE_FEATURES] %d -> %d", (int64_t)global_pipeline_data_compiled.key, (int64_t)global_pipeline_data_wanted.key));
		}
		// Go through the entire list of surfaces and compile pipelines for everything again.
		for (GeometryInstanceSurfaceDataCache &surface_cache : geometry_surface_compilation_all_list) {
			const bool ready = _update_surface_pipelines(&surface_cache, global_pipeline_data_wanted);
			surface_cache.compilation_dirty_element.remove_from_list();
			if (!ready) {
				geometry_surface_compilation_retry_list.add(&surface_cache.compilation_dirty_element);
			}
		}

		global_pipeline_data_compiled.key = global_pipeline_data_wanted.key;
		if (remember_pipeline_features) {
			_store_pipeline_features(false);
		}
	} else {
		const bool motion_comes_later = _do_motion_pipelines_come_later();
		const uint64_t now_msec = motion_comes_later ? OS::get_singleton()->get_ticks_msec() : 0;
		const bool checks_motion = motion_comes_later && now_msec >= next_motion_pipelines_check_msec;
		if (checks_motion) {
			next_motion_pipelines_check_msec = now_msec + MOTION_PIPELINES_CHECK_INTERVAL_MSEC;
		}
		if (geometry_surface_compilation_retry_list.first() != nullptr && (checks_motion || variants_finished != geometry_surface_retry_generation)) {
			while (geometry_surface_compilation_retry_list.first() != nullptr) {
				SelfList<GeometryInstanceSurfaceDataCache> *element = geometry_surface_compilation_retry_list.first();
				element->remove_from_list();
				geometry_surface_compilation_dirty_list.add(element);
			}
		}

		while (geometry_surface_compilation_dirty_list.first() != nullptr) {
			GeometryInstanceSurfaceDataCache *surface_cache = geometry_surface_compilation_dirty_list.first()->self();
			surface_cache->compilation_dirty_element.remove_from_list();
			if (!_update_surface_pipelines(surface_cache, global_pipeline_data_compiled)) {
				geometry_surface_compilation_retry_list.add(&surface_cache->compilation_dirty_element);
			}
		}
	}
	geometry_surface_retry_generation = variants_finished;
}

void RenderForwardClustered::_geometry_instance_dependency_changed(Dependency::DependencyChangedNotification p_notification, DependencyTracker *p_tracker) {
	if (unlikely(!singleton)) {
		return;
	}
	switch (p_notification) {
		case Dependency::DEPENDENCY_CHANGED_MATERIAL:
		case Dependency::DEPENDENCY_CHANGED_MESH:
		case Dependency::DEPENDENCY_CHANGED_PARTICLES:
		case Dependency::DEPENDENCY_CHANGED_PARTICLES_INSTANCES:
		case Dependency::DEPENDENCY_CHANGED_MULTIMESH:
		case Dependency::DEPENDENCY_CHANGED_SKELETON_DATA: {
			static_cast<RenderGeometryInstance *>(p_tracker->userdata)->_mark_dirty();
			static_cast<GeometryInstanceForwardClustered *>(p_tracker->userdata)->data->dirty_dependencies = true;
		} break;
		case Dependency::DEPENDENCY_CHANGED_MULTIMESH_VISIBLE_INSTANCES: {
			GeometryInstanceForwardClustered *ginstance = static_cast<GeometryInstanceForwardClustered *>(p_tracker->userdata);
			if (ginstance->data->base_type == RSE::INSTANCE_MULTIMESH) {
				ginstance->instance_count = RendererRD::MeshStorage::get_singleton()->multimesh_get_instances_to_draw(ginstance->data->base);
				singleton->instance_count_changes++;
			}
			ginstance->leave_cluster_list();
		} break;
		case Dependency::DEPENDENCY_CHANGED_CLUSTER_DATA: {
			static_cast<GeometryInstanceForwardClustered *>(p_tracker->userdata)->leave_cluster_list();
		} break;
		default: {
			//rest of notifications of no interest
		} break;
	}
}
void RenderForwardClustered::_geometry_instance_dependency_deleted(const RID &p_dependency, DependencyTracker *p_tracker) {
	if (unlikely(!singleton)) {
		return;
	}
	static_cast<RenderGeometryInstance *>(p_tracker->userdata)->_mark_dirty();
	static_cast<GeometryInstanceForwardClustered *>(p_tracker->userdata)->data->dirty_dependencies = true;
}

RenderGeometryInstance *RenderForwardClustered::geometry_instance_create(RID p_base) {
	RSE::InstanceType type = RSG::utilities->get_base_type(p_base);
	ERR_FAIL_COND_V(!((1 << type) & RSE::INSTANCE_GEOMETRY_MASK), nullptr);

	GeometryInstanceForwardClustered *ginstance = geometry_instance_alloc.alloc();
	ginstance->data = memnew(GeometryInstanceForwardClustered::Data);

	ginstance->data->base = p_base;
	ginstance->data->base_type = type;
	ginstance->data->dependency_tracker.userdata = ginstance;
	ginstance->data->dependency_tracker.changed_callback = _geometry_instance_dependency_changed;
	ginstance->data->dependency_tracker.deleted_callback = _geometry_instance_dependency_deleted;

	ginstance->_mark_dirty();
	ginstance->data->dirty_dependencies = true;

	return ginstance;
}

bool RenderForwardClustered::GeometryInstanceForwardClustered::wants_sdfgi() const {
	return !RendererRD::LightStorage::get_singleton()->lightmap_instance_is_valid(lightmap_instance) && voxel_gi_instances[0].is_null() && (data->use_baked_light || data->use_dynamic_gi);
}

bool RenderForwardClustered::GeometryInstanceForwardClustered::has_surface_materials(const Vector<RID> &p_materials) const {
	const Vector<RID> &now = data->surface_materials;
	for (int i = 0; i < MAX(now.size(), p_materials.size()); i++) {
		if ((i < now.size() ? now[i] : RID()) != (i < p_materials.size() ? p_materials[i] : RID())) {
			return false;
		}
	}
	return true;
}

void RenderForwardClustered::GeometryInstanceForwardClustered::set_surface_materials(const Vector<RID> &p_materials) {
	if (data->base_type == RSE::INSTANCE_PARTICLES || !has_surface_materials(p_materials) || (!dirty_list_element.in_list() && can_sdfgi != wants_sdfgi())) {
		RenderGeometryInstanceBase::set_surface_materials(p_materials);
		return;
	}
	leave_cluster_list();
}

void RenderForwardClustered::GeometryInstanceForwardClustered::set_transform(const Transform3D &p_transform, const AABB &p_aabb, const AABB &p_transformed_aabb) {
	uint64_t frame = RSG::rasterizer->get_frame_number();
	if (unlikely(prev_transform_change_frame == 0xFFFFFFFF)) {
		prev_transform = p_transform;
	} else if (frame != prev_transform_change_frame) {
		prev_transform = transform;
		prev_transform_change_frame = frame;
		transform_status = TransformStatus::MOVED;
	} else if (unlikely(transform_status == TransformStatus::TELEPORTED)) {
		prev_transform = transform;
	}

	leave_cluster_list();
	visbuf_placements.moved = true;
	transform_version++;
	RenderGeometryInstanceBase::set_transform(p_transform, p_aabb, p_transformed_aabb);
}

void RenderForwardClustered::GeometryInstanceForwardClustered::reset_motion_vectors() {
	prev_transform = transform;
	transform_status = TransformStatus::TELEPORTED;
}

void RenderForwardClustered::GeometryInstanceForwardClustered::set_use_lightmap(RID p_lightmap_instance, const Rect2 &p_lightmap_uv_scale, int p_lightmap_slice_index) {
	lightmap_instance = p_lightmap_instance;
	lightmap_uv_scale = p_lightmap_uv_scale;
	lightmap_slice_index = p_lightmap_slice_index;

	_mark_dirty();
}

void RenderForwardClustered::GeometryInstanceForwardClustered::set_lightmap_capture(const Color *p_sh9) {
	if (p_sh9) {
		if (lightmap_sh == nullptr) {
			lightmap_sh = RenderForwardClustered::get_singleton()->geometry_instance_lightmap_sh.alloc();
		}

		memcpy(lightmap_sh->sh, p_sh9, sizeof(Color) * 9);
	} else {
		if (lightmap_sh != nullptr) {
			RenderForwardClustered::get_singleton()->geometry_instance_lightmap_sh.free(lightmap_sh);
			lightmap_sh = nullptr;
		}
	}
	_mark_dirty();
}

void RenderForwardClustered::geometry_instance_free(RenderGeometryInstance *p_geometry_instance) {
	GeometryInstanceForwardClustered *ginstance = static_cast<GeometryInstanceForwardClustered *>(p_geometry_instance);
	ERR_FAIL_NULL(ginstance);
	ginstance->leave_cluster_list();
	cluster_list.missed_in_cull.erase(ginstance);
	RendererRD::VisbufPass::release_placements(ginstance->visbuf_placements);
	if (ginstance->lightmap_sh != nullptr) {
		geometry_instance_lightmap_sh.free(ginstance->lightmap_sh);
	}
	GeometryInstanceSurfaceDataCache *surf = ginstance->surface_caches;
	while (surf) {
		GeometryInstanceSurfaceDataCache *next = surf->next;
		_release_cluster_row(surf);
		geometry_instance_surface_alloc.free(surf);
		surf = next;
	}
	memdelete(ginstance->data);
	geometry_instance_alloc.free(ginstance);
}

uint32_t RenderForwardClustered::geometry_instance_get_pair_mask() {
	return (1 << RSE::INSTANCE_VOXEL_GI);
}

void RenderForwardClustered::mesh_generate_pipelines(RID p_mesh, bool p_background_compilation) {
	(void)p_background_compilation;
	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();
	RendererRD::MeshStorage *mesh_storage = RendererRD::MeshStorage::get_singleton();
	RID shadow_mesh = mesh_storage->mesh_get_shadow_mesh(p_mesh);
	uint32_t surface_count = 0;
	const RID *materials = mesh_storage->mesh_get_surface_count_and_materials(p_mesh, surface_count);
	for (uint32_t i = 0; i < surface_count; i++) {
		if (materials[i].is_null()) {
			continue;
		}

		void *mesh_surface = mesh_storage->mesh_get_surface(p_mesh, i);
		if (!mesh_storage->mesh_surface_has_buffers(mesh_surface)) {
			continue;
		}
		void *mesh_surface_shadow = mesh_surface;
		SceneShaderForwardClustered::MaterialData *material = static_cast<SceneShaderForwardClustered::MaterialData *>(material_storage->material_get_data(materials[i], RendererRD::MaterialStorage::SHADER_TYPE_3D));
		if (material == nullptr || !material->shader_data->is_valid()) {
			continue;
		}

		SceneShaderForwardClustered::ShaderData *shader = material->shader_data;
		SceneShaderForwardClustered::ShaderData *shader_shadow = shader;
		if (material->shader_data->uses_shared_shadow_material()) {
			SceneShaderForwardClustered::MaterialData *material_shadow = static_cast<SceneShaderForwardClustered::MaterialData *>(material_storage->material_get_data(scene_shader.default_material, RendererRD::MaterialStorage::SHADER_TYPE_3D));
			if (material_shadow != nullptr) {
				shader_shadow = material_shadow->shader_data;
				if (shadow_mesh.is_valid()) {
					void *shadow_surface = mesh_storage->mesh_get_surface(shadow_mesh, i);
					if (mesh_storage->mesh_surface_has_buffers(shadow_surface)) {
						mesh_surface_shadow = shadow_surface;
					}
				}
			}
		}

		if (!shader->is_valid()) {
			continue;
		}

		SurfacePipelineData surface;
		surface.mesh_surface = mesh_surface;
		surface.mesh_surface_shadow = mesh_surface_shadow;
		surface.shader = shader;
		surface.shader_shadow = shader_shadow;
		surface.instanced = mesh_storage->mesh_needs_instance(p_mesh, true);
		surface.uses_opaque = !material->shader_data->uses_alpha_pass();
		surface.uses_transparent = material->shader_data->uses_alpha_pass();
		surface.uses_depth = surface.uses_opaque || (surface.uses_transparent && material->shader_data->uses_depth_in_alpha_pass());
		surface.can_use_lightmap = mesh_storage->mesh_surface_get_format(mesh_surface) & RSE::ARRAY_FORMAT_TEX_UV2;
		surface.uses_separate_specular = shader->uses_sss || shader->uses_sss_radius || shader->uses_temporal_reactive;
		_mesh_compile_pipelines_for_surface(surface, global_pipeline_data_required, RSE::PIPELINE_SOURCE_MESH, nullptr);
	}
}

uint32_t RenderForwardClustered::get_pipeline_compilations(RSE::PipelineSource p_source) {
	return scene_shader.get_pipeline_compilations(p_source);
}

void RenderForwardClustered::enable_features(BitField<FeatureBits> p_feature_bits) {
	if (p_feature_bits.has_flag(FEATURE_MULTIVIEW_BIT)) {
		scene_shader.enable_multiview_shader_group();
	}

	if (p_feature_bits.has_flag(FEATURE_ADVANCED_BIT)) {
		scene_shader.enable_advanced_shader_group(p_feature_bits.has_flag(FEATURE_MULTIVIEW_BIT));
	}

	if (p_feature_bits.has_flag(FEATURE_VRS_BIT)) {
		gi.enable_vrs_shader_group();
	}
}

String RenderForwardClustered::get_name() const {
	return "forward_clustered";
}

void RenderForwardClustered::GeometryInstanceForwardClustered::pair_voxel_gi_instances(const RID *p_voxel_gi_instances, uint32_t p_voxel_gi_instance_count) {
	if (p_voxel_gi_instance_count > 0) {
		voxel_gi_instances[0] = p_voxel_gi_instances[0];
	} else {
		voxel_gi_instances[0] = RID();
	}

	if (p_voxel_gi_instance_count > 1) {
		voxel_gi_instances[1] = p_voxel_gi_instances[1];
	} else {
		voxel_gi_instances[1] = RID();
	}
	if (can_sdfgi != wants_sdfgi()) {
		_mark_dirty();
	}
}

void RenderForwardClustered::GeometryInstanceForwardClustered::set_softshadow_projector_pairing(bool p_softshadow, bool p_projector) {
	using_projectors = p_projector;
	using_softshadows = p_softshadow;
	if (can_sdfgi != wants_sdfgi()) {
		_mark_dirty();
		return;
	}
	leave_cluster_list();
	for (GeometryInstanceSurfaceDataCache *surf = surface_caches; surf; surf = surf->next) {
		surf->sort.uses_projector = p_projector;
		surf->sort.uses_softshadow = p_softshadow;
	}
}

void RenderForwardClustered::_update_shader_quality_settings() {
	SceneShaderForwardClustered::ShaderSpecialization specialization = {};
	specialization.decal_use_mipmaps = decals_get_filter() == RSE::DECAL_FILTER_NEAREST_MIPMAPS ||
			decals_get_filter() == RSE::DECAL_FILTER_LINEAR_MIPMAPS ||
			decals_get_filter() == RSE::DECAL_FILTER_NEAREST_MIPMAPS_ANISOTROPIC ||
			decals_get_filter() == RSE::DECAL_FILTER_LINEAR_MIPMAPS_ANISOTROPIC;
	;
	specialization.projector_use_mipmaps = light_projectors_get_filter() == RSE::LIGHT_PROJECTOR_FILTER_NEAREST_MIPMAPS ||
			light_projectors_get_filter() == RSE::LIGHT_PROJECTOR_FILTER_LINEAR_MIPMAPS ||
			light_projectors_get_filter() == RSE::LIGHT_PROJECTOR_FILTER_NEAREST_MIPMAPS_ANISOTROPIC ||
			light_projectors_get_filter() == RSE::LIGHT_PROJECTOR_FILTER_LINEAR_MIPMAPS_ANISOTROPIC;

	specialization.soft_shadow_samples = soft_shadow_samples_get();
	specialization.penumbra_shadow_samples = penumbra_shadow_samples_get();
	specialization.directional_soft_shadow_samples = directional_soft_shadow_samples_get();
	specialization.directional_penumbra_shadow_samples = directional_penumbra_shadow_samples_get();
	specialization.use_lightmap_bicubic_filter = lightmap_filter_bicubic_get();
	specialization.fog_use_legacy_blending = fog_use_legacy_blending_get();
	scene_shader.set_default_specialization(specialization);

	base_uniforms_changed(); //also need this
}

RenderForwardClustered::RenderForwardClustered() {
	singleton = this;

	{
		Vector<uint8_t> zeros;
		zeros.resize_initialized(RendererRD::SkyRD::SH_BUFFER_SIZE);
		default_sky_sh_buffer = RD::get_singleton()->storage_buffer_create(RendererRD::SkyRD::SH_BUFFER_SIZE, zeros);
	}
#ifndef MODULE_GARDENCORE_ENABLED
	default_direct_resampled_texture = RendererRD::garden_create_default_direct_resampled_texture();
#endif

	/* SCENE SHADER */

	dithered_instance_fade = GLOBAL_GET("rendering/visibility/dithered_instance_fade");

	{
		String defines = RendererRD::VisbufPass::get_geometry_defines();
		defines += "\n#define MAX_ROUGHNESS_LOD " + itos(get_roughness_layers() - 1) + ".0\n";
		if (is_using_radiance_octmap_array()) {
			defines += "\n#define USE_RADIANCE_OCTMAP_ARRAY \n";
		}
		defines += "\n#define SDFGI_OCT_SIZE " + itos(gi.sdfgi_get_lightprobe_octahedron_size()) + "\n";
		defines += "\n#define MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS " + itos(MAX_DIRECTIONAL_LIGHTS) + "\n";

		bool force_vertex_shading = GLOBAL_GET("rendering/shading/overrides/force_vertex_shading");
		if (force_vertex_shading) {
			defines += "\n#define USE_VERTEX_LIGHTING\n";
		}

		bool multi_bounce_occlusion = GLOBAL_GET("rendering/lights_and_shadows/multi_bounce_occlusion/enabled");
		if (multi_bounce_occlusion) {
			defines += "\n#define MULTI_BOUNCE_OCCLUSION_ENABLED\n";
		}

		bool specular_occlusion = GLOBAL_GET("rendering/reflections/specular_occlusion/enabled");
		if (!specular_occlusion) {
			defines += "\n#define SPECULAR_OCCLUSION_DISABLED\n";
		}

		if (RenderSceneBuffersRD::get_temporal_metadata()) {
			defines += "\n#define TEMPORAL_METADATA\n";
		}

#ifdef MODULE_TEXTURE_STREAMING_ENABLED
		bool texture_streaming = GLOBAL_GET("rendering/textures/streaming/enabled");
		if (texture_streaming) {
			defines += "\n#define TEXTURE_STREAMING\n";
			if (dithered_instance_fade) {
				defines += "\n#define DITHERED_INSTANCE_FADE\n";
			}

			bool prepass_enabled = GLOBAL_GET("rendering/driver/depth_prepass/enable");
			if (prepass_enabled) {
				defines += "\n#define TEXTURE_STREAMING_DEPTH_PREPASS\n";
			}
		}
#endif

		{
			//lightmaps
			scene_state.max_lightmaps = MAX_LIGHTMAPS;
			defines += "\n#define MAX_LIGHTMAP_TEXTURES " + itos(scene_state.max_lightmaps) + "\n";
			defines += "\n#define MAX_LIGHTMAPS " + itos(scene_state.max_lightmaps) + "\n";

			scene_state.lightmap_buffer = RD::get_singleton()->storage_buffer_create(sizeof(LightmapData) * scene_state.max_lightmaps);
		}
		{
			//captures
			scene_state.max_lightmap_captures = 2048;
			scene_state.lightmap_captures = memnew_arr(LightmapCaptureData, scene_state.max_lightmap_captures);
			scene_state.lightmap_capture_buffer = RD::get_singleton()->storage_buffer_create(sizeof(LightmapCaptureData) * scene_state.max_lightmap_captures);
		}
		{
			defines += "\n#define MATERIAL_UNIFORM_SET " + itos(MATERIAL_UNIFORM_SET) + "\n";
		}
#ifdef REAL_T_IS_DOUBLE
		{
			defines += "\n#define USE_DOUBLE_PRECISION \n";
		}
#endif

		scene_shader.init(defines);
	}

	/* shadow sampler */
	{
		RD::SamplerState sampler;
		sampler.mag_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.min_filter = RD::SAMPLER_FILTER_NEAREST;
		sampler.enable_compare = true;
		sampler.compare_op = RD::COMPARE_OP_GREATER;
		shadow_sampler = RD::get_singleton()->sampler_create(sampler);
	}

	{
		Vector<String> modes;
		modes.push_back("\n");
		best_fit_normal.shader.initialize(modes);
		best_fit_normal.shader_version = best_fit_normal.shader.version_create();
		best_fit_normal.pipeline = RD::get_singleton()->compute_pipeline_create(best_fit_normal.shader.version_get_shader(best_fit_normal.shader_version, 0));

		RD::TextureFormat tformat;
		tformat.format = RD::DATA_FORMAT_R8_UNORM;
		tformat.width = 1024;
		tformat.height = 1024;
		tformat.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		tformat.texture_type = RD::TEXTURE_TYPE_2D;
		best_fit_normal.texture = RD::get_singleton()->texture_create(tformat, RD::TextureView());

		RID shader = best_fit_normal.shader.version_get_shader(best_fit_normal.shader_version, 0);
		ERR_FAIL_COND(shader.is_null());

		Vector<RD::Uniform> uniforms;

		{
			RD::Uniform u;
			u.binding = 0;
			u.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u.append_id(best_fit_normal.texture);
			uniforms.push_back(u);
		}
		RID uniform_set = RD::get_singleton()->uniform_set_create(uniforms, shader, 0);

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, best_fit_normal.pipeline);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set, 0);
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, tformat.width, tformat.height, 1);
		RD::get_singleton()->compute_list_end();
	}

	/* DFG LUT */
	{
		Vector<String> modes;
		modes.push_back("\n");
		dfg_lut.shader.initialize(modes);
		dfg_lut.shader_version = dfg_lut.shader.version_create();
		dfg_lut.pipeline = RD::get_singleton()->compute_pipeline_create(dfg_lut.shader.version_get_shader(dfg_lut.shader_version, 0));

		RD::TextureFormat tformat;
		tformat.format = RD::DATA_FORMAT_R16G16_SFLOAT;
		tformat.width = 128;
		tformat.height = 128;
		tformat.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		tformat.texture_type = RD::TEXTURE_TYPE_2D;
		dfg_lut.texture = RD::get_singleton()->texture_create(tformat, RD::TextureView());

		RID shader = dfg_lut.shader.version_get_shader(dfg_lut.shader_version, 0);
		ERR_FAIL_COND(shader.is_null());

		Vector<RD::Uniform> uniforms;

		{
			RD::Uniform u;
			u.binding = 0;
			u.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u.append_id(dfg_lut.texture);
			uniforms.push_back(u);
		}
		RID uniform_set = RD::get_singleton()->uniform_set_create(uniforms, shader, 0);

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, dfg_lut.pipeline);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set, 0);
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, tformat.width, tformat.height, 1);
		RD::get_singleton()->compute_list_end();
	}

	_update_shader_quality_settings();
	_update_global_pipeline_data_requirements_from_project();
	remember_pipeline_features = GLOBAL_GET("rendering/limits/forward_renderer/remember_pipeline_features");
	motion_pipelines_come_later = GLOBAL_GET("rendering/limits/forward_renderer/show_objects_before_motion_pipelines");
	if (remember_pipeline_features) {
		_load_remembered_pipeline_features();
	}

	taa = memnew(RendererRD::TAA);
	fsr2_effect = memnew(RendererRD::FSR2Effect);
	ss_effects = memnew(RendererRD::SSEffects);
#ifdef MODULE_GARDENCORE_ENABLED
	direct_shadows = memnew(RendererRD::DirectShadows);
#endif
#ifdef METAL_MFXTEMPORAL_ENABLED
	motion_vectors_store = memnew(RendererRD::MotionVectorsStore);
	mfx_temporal_effect = memnew(RendererRD::MFXTemporalEffect);
#endif
}

RenderForwardClustered::~RenderForwardClustered() {
	scene_shader.shutting_down.store(true, std::memory_order_release);
	if (remember_pipeline_features && first_view_msec != 0) {
		_store_pipeline_features(OS::get_singleton()->get_ticks_msec() - first_view_msec >= MSEC_BEFORE_FEATURES_ARE_FORGOTTEN);
	}
	while (geometry_surface_compilation_dirty_list.first()) {
		geometry_surface_compilation_dirty_list.first()->remove_from_list();
	}
	while (geometry_surface_compilation_retry_list.first()) {
		geometry_surface_compilation_retry_list.first()->remove_from_list();
	}
	while (geometry_surface_compilation_all_list.first()) {
		geometry_surface_compilation_all_list.first()->remove_from_list();
	}
	while (geometry_instance_dirty_list.first()) {
		geometry_instance_dirty_list.first()->remove_from_list();
	}
	for (SceneShaderForwardClustered::ShaderData &shader_data : scene_shader.shader_list) {
		shader_data.pipeline_hash_map.shutdown_pipelines();
	}

	RD::get_singleton()->free_rid(default_sky_sh_buffer);
	if (cluster_draw.rows_buffer.is_valid()) {
		RD::get_singleton()->free_rid(cluster_draw.rows_buffer);
	}
#ifndef MODULE_GARDENCORE_ENABLED
	if (default_direct_resampled_texture.is_valid()) {
		RD::get_singleton()->free_rid(default_direct_resampled_texture);
	}
#endif
	if (RendererRD::DirectResampler::get_singleton()) {
		RendererRD::DirectResampler::get_singleton()->free_device_resources();
	}
	if (RendererRD::MediaRenderer::get_singleton()) {
		RendererRD::MediaRenderer::get_singleton()->free_device_resources();
	}

	if (ss_effects != nullptr) {
		memdelete(ss_effects);
		ss_effects = nullptr;
	}
	RendererRD::VisbufShadowView::shutdown_singleton();
	RendererRD::VisbufSeenDepth::shutdown_singleton();
	RendererRD::VisbufPass::shutdown_singleton();

#ifdef MODULE_GARDENCORE_ENABLED
	if (direct_shadows != nullptr) {
		memdelete(direct_shadows);
		direct_shadows = nullptr;
	}
#endif

	if (taa != nullptr) {
		memdelete(taa);
		taa = nullptr;
	}

	if (fsr2_effect) {
		memdelete(fsr2_effect);
		fsr2_effect = nullptr;
	}

#ifdef METAL_MFXTEMPORAL_ENABLED
	if (mfx_temporal_effect) {
		memdelete(mfx_temporal_effect);
		mfx_temporal_effect = nullptr;
	}
#endif

	if (motion_vectors_store) {
		memdelete(motion_vectors_store);
		motion_vectors_store = nullptr;
	}

	RD::get_singleton()->free_rid(shadow_sampler);
	RSG::light_storage->directional_shadow_atlas_set_size(0);

	RD::get_singleton()->free_rid(best_fit_normal.pipeline);
	RD::get_singleton()->free_rid(best_fit_normal.texture);
	best_fit_normal.shader.version_free(best_fit_normal.shader_version);

	RD::get_singleton()->free_rid(dfg_lut.pipeline);
	RD::get_singleton()->free_rid(dfg_lut.texture);
	dfg_lut.shader.version_free(dfg_lut.shader_version);

	if (ltc.lut1_texture.is_valid()) {
		RS::get_singleton()->free_rid(ltc.lut1_texture);
	}
	if (ltc.lut2_texture.is_valid()) {
		RS::get_singleton()->free_rid(ltc.lut2_texture);
	}

	{
		for (const RID &rid : scene_state.uniform_buffers) {
			RD::get_singleton()->free_rid(rid);
		}
		for (const RID &rid : scene_state.implementation_uniform_buffers) {
			RD::get_singleton()->free_rid(rid);
		}
		RD::get_singleton()->free_rid(scene_state.lightmap_buffer);
		RD::get_singleton()->free_rid(scene_state.lightmap_capture_buffer);
		for (uint32_t i = 0; i < RENDER_LIST_MAX; i++) {
			scene_state.instance_buffer[i].uninit();
		}
		memdelete_arr(scene_state.lightmap_captures);
	}

	while (sdfgi_framebuffer_size_cache.begin()) {
		RD::get_singleton()->free_rid(sdfgi_framebuffer_size_cache.begin()->value);
		sdfgi_framebuffer_size_cache.remove(sdfgi_framebuffer_size_cache.begin());
	}
	singleton = nullptr;
}
