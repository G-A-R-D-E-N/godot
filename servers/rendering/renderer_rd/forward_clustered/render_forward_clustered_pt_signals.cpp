/**************************************************************************/
/*  render_forward_clustered_pt_signals.cpp                               */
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

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/environment/fog.h"
#include "servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_default.h"

#include "modules/modules_enabled.gen.h"

using namespace RendererSceneRenderImplementation;

#ifdef MODULE_GARDENCORE_ENABLED
static void _store_proj_col_major(const Projection &p_proj, float r_out[16]) {
	for (int c = 0; c < 4; c++) {
		r_out[c * 4 + 0] = float(p_proj.columns[c][0]);
		r_out[c * 4 + 1] = float(p_proj.columns[c][1]);
		r_out[c * 4 + 2] = float(p_proj.columns[c][2]);
		r_out[c * 4 + 3] = float(p_proj.columns[c][3]);
	}
}

void RenderForwardClustered::_update_pt_signals(const RenderDataRD *p_render_data, bool p_using_ssr, bool p_has_pt_gbuffer) {
	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	if (rb.is_null()) {
		return;
	}
	Ref<RenderBufferDataForwardClustered> rb_data = rb->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	if (rb_data.is_null() || !rb_data->pt_signals.sync_buffers(rb->get_internal_size())) {
		return;
	}
	RID depth = rb->get_depth_texture(0);
	RID normal_roughness = rb_data->has_normal_roughness() ? rb_data->get_normal_roughness(0) : RID();
	if (depth.is_null() || normal_roughness.is_null()) {
		return;
	}

	RendererRD::PtSignals::DemodPackInputs demod;
	demod.depth_texture = depth;
	demod.normal_roughness_texture = normal_roughness;
	if (rb->has_texture(RB_SCOPE_BUFFERS, RB_TEX_REACTIVE)) {
		demod.reactive_texture = rb->get_internal_texture_reactive(0);
	}
	if (p_has_pt_gbuffer) {
		demod.gbuf_albedo_metallic_texture = rb_data->pt_signals.get_gbuf_albedo_metallic();
		demod.gbuf_specular_f0_texture = rb_data->pt_signals.get_gbuf_specular_f0();
	}

	Projection cur_correction;
	cur_correction.set_depth_correction(p_render_data->scene_data->flip_y, true, false);
	cur_correction.add_jitter_offset(p_render_data->scene_data->taa_jitter);
	Projection prev_correction;
	prev_correction.set_depth_correction(p_render_data->scene_data->flip_y, true, false);
	prev_correction.add_jitter_offset(p_render_data->scene_data->prev_taa_jitter);
	const Projection &cur_proj = p_render_data->scene_data->cam_projection;
	const Projection &prev_proj = p_render_data->scene_data->prev_cam_projection;

	RendererRD::PtSignals::SpecularMvInputs mv;
	mv.depth_texture = depth;
	mv.normal_roughness_texture = normal_roughness;
	if (p_using_ssr && rb->has_texture(RB_SCOPE_SSR, RB_SSR_HIT_DISTANCE)) {
		mv.hit_distance_texture = rb->get_texture_slice(RB_SCOPE_SSR, RB_SSR_HIT_DISTANCE, 0, 0);
	}
	mv.inv_projection = (cur_correction * cur_proj).inverse();
	mv.inv_view = p_render_data->scene_data->cam_transform;
	mv.prev_view_projection = (prev_correction * prev_proj) * Projection(p_render_data->scene_data->prev_cam_transform.affine_inverse());

	RD::get_singleton()->draw_command_begin_label("PT Signals");
	RENDER_TIMESTAMP("PT Signals");
	rb_data->pt_signals.dispatch_frame(demod, mv);
	RD::get_singleton()->draw_command_end_label();

	const StringName pt_scope = SNAME("pt_tracer");
	const StringName pt_raw_diff = SNAME("raw_diffuse");
	const StringName pt_raw_spec = SNAME("raw_specular");
	const StringName pt_emission = SNAME("emission");
	if (rb->has_texture(pt_scope, pt_raw_diff) && rb->has_texture(pt_scope, pt_raw_spec)) {
		RendererRD::PtDenoiser::FrameInputs pt_in;
		pt_in.size = rb->get_internal_size();
		pt_in.raw_diffuse = rb->get_texture_slice(pt_scope, pt_raw_diff, 0, 0);
		pt_in.raw_specular = rb->get_texture_slice(pt_scope, pt_raw_spec, 0, 0);
		pt_in.diffuse_albedo = rb_data->pt_signals.get_diffuse_albedo();
		pt_in.specular_f0_rough = rb_data->pt_signals.get_specular_f0_rough();
		pt_in.normal_roughness = normal_roughness;
		pt_in.depth = depth;
		pt_in.primary_mv = rb->has_velocity_buffer(false) ? rb->get_velocity_buffer(false, 0) : RID();
		pt_in.specular_mv = rb_data->pt_signals.get_specular_mv();
		pt_in.emission = rb->has_texture(pt_scope, pt_emission) ? rb->get_texture_slice(pt_scope, pt_emission, 0, 0) : RID();
		pt_in.output_hdr = rb->get_internal_texture(0);
		pt_in.history_reset = rb->get_history_reset() || rb->get_history_cut();
		pt_in.frame_index = uint32_t(RSG::rasterizer ? RSG::rasterizer->get_frame_number() : 0);
		pt_in.matrices_valid = true;
		Projection unjittered_correction;
		unjittered_correction.set_depth_correction(p_render_data->scene_data->flip_y, true, false);
		_store_proj_col_major(unjittered_correction * cur_proj, pt_in.view_to_clip);
		_store_proj_col_major(unjittered_correction * prev_proj, pt_in.view_to_clip_prev);
		_store_proj_col_major(Projection(p_render_data->scene_data->cam_transform.affine_inverse()), pt_in.world_to_view);
		_store_proj_col_major(Projection(p_render_data->scene_data->prev_cam_transform.affine_inverse()), pt_in.world_to_view_prev);
		const Vector2 jitter_px = p_render_data->scene_data->taa_jitter * Vector2(pt_in.size) * 0.5f;
		const Vector2 prev_jitter_px = p_render_data->scene_data->prev_taa_jitter * Vector2(pt_in.size) * 0.5f;
		pt_in.camera_jitter[0] = float(jitter_px.x);
		pt_in.camera_jitter[1] = float(jitter_px.y);
		pt_in.camera_jitter_prev[0] = float(prev_jitter_px.x);
		pt_in.camera_jitter_prev[1] = float(prev_jitter_px.y);
		pt_in.camera_near = float(p_render_data->scene_data->z_near);
		pt_in.camera_far = float(p_render_data->scene_data->z_far);
		pt_in.camera_fov = Math::deg_to_rad(float(cur_proj.get_fov()));
		const Transform3D &cam = p_render_data->scene_data->cam_transform;
		pt_in.camera_pos[0] = float(cam.origin.x);
		pt_in.camera_pos[1] = float(cam.origin.y);
		pt_in.camera_pos[2] = float(cam.origin.z);
		const Vector3 up = cam.basis.get_column(1).normalized();
		const Vector3 right = cam.basis.get_column(0).normalized();
		const Vector3 fwd = -cam.basis.get_column(2).normalized();
		pt_in.camera_up[0] = float(up.x);
		pt_in.camera_up[1] = float(up.y);
		pt_in.camera_up[2] = float(up.z);
		pt_in.camera_right[0] = float(right.x);
		pt_in.camera_right[1] = float(right.y);
		pt_in.camera_right[2] = float(right.z);
		pt_in.camera_fwd[0] = float(fwd.x);
		pt_in.camera_fwd[1] = float(fwd.y);
		pt_in.camera_fwd[2] = float(fwd.z);

		RendererRD::PtDenoiser::Config pt_cfg;
		pt_cfg.backend = RendererRD::PtDenoiser::resolve_configured_backend();
		RD::get_singleton()->draw_command_begin_label("PT Denoiser");
		RENDER_TIMESTAMP("PT Denoiser");
		rb_data->pt_denoiser.denoise(pt_in, pt_cfg);
		RD::get_singleton()->draw_command_end_label();
	}
}
#endif

void RenderForwardClustered::_render_buffers_debug_draw(const RenderDataRD *p_render_data) {
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();

	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	ERR_FAIL_COND(rb.is_null());

	Ref<RenderBufferDataForwardClustered> rb_data = rb->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	ERR_FAIL_COND(rb_data.is_null());

	RendererSceneRenderRD::_render_buffers_debug_draw(p_render_data);

	RID render_target = rb->get_render_target();

#ifdef MODULE_GARDENCORE_ENABLED
	if (direct_shadows != nullptr) {
		direct_shadows->serve_dump_request(rb);
		if (GLOBAL_GET_CACHED(int, "rendering/global_illumination/direct/debug_view") != 0) {
			const RID direct_debug = direct_shadows->get_debug_texture(rb);
			if (direct_debug.is_valid()) {
				Size2i rtsize = texture_storage->render_target_get_size(render_target);
				copy_effects->copy_to_fb_rect(direct_debug, texture_storage->render_target_get_rd_framebuffer(render_target), Rect2i(Vector2(), rtsize), false, false, false, true);
			}
		}
	}
#endif

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_AO && rb->has_texture(RB_SCOPE_SSAO, RB_FINAL)) {
		RID final = rb->get_texture_slice(RB_SCOPE_SSAO, RB_FINAL, 0, 0);
		Size2i rtsize = texture_storage->render_target_get_size(render_target);
		copy_effects->copy_to_fb_rect(final, texture_storage->render_target_get_rd_framebuffer(render_target), Rect2(Vector2(), rtsize), false, true);
	}

	const bool ssil_debug = get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_SSGI || get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_SSGI_TERMINATION || get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_SSGI_CONFIDENCE;
	RID ssil_final;
	if (ssil_debug && rb_data.is_valid() && ss_effects) {
		if (p_render_data->environment.is_valid() && environment_get_ssgi_enabled(p_render_data->environment)) {
			ssil_final = ss_effects->ssgi_get_output(rb, rb_data->ss_effects_data.ssgi, 0);
		} else {
			ssil_final = ss_effects->ssil_get_output(rb, rb_data->ss_effects_data.ssil, 0);
		}
	}
	if (ssil_final.is_valid()) {
		Size2i rtsize = texture_storage->render_target_get_size(render_target);
		copy_effects->copy_to_fb_rect(ssil_final, texture_storage->render_target_get_rd_framebuffer(render_target), Rect2(Vector2(), rtsize), false, false);
	}

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_CONTACT_SHADOWS && ss_effects && rb->has_texture(RB_SCOPE_SSCS, RB_SSCS)) {
		RID combined = ss_effects->sscs_combine_for_debug(rb, rb_data->ss_effects_data.sscs);
		Size2i rtsize = texture_storage->render_target_get_size(render_target);
		copy_effects->copy_to_fb_rect(combined, texture_storage->render_target_get_rd_framebuffer(render_target), Rect2(Vector2(), rtsize), false, true);
	}

	const StringName source_context = get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_BOUNCE_SOURCE ? RB_SCOPE_BOUNCE_SOURCE : RB_SCOPE_REFLECTION_SOURCE;
	if ((get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_BOUNCE_SOURCE || get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_REFLECTION_SOURCE) && rb->has_texture(source_context, RB_SOURCE)) {
		Size2i rtsize = texture_storage->render_target_get_size(render_target);
		copy_effects->copy_to_fb_rect(rb->get_texture_slice(source_context, RB_SOURCE, 0, 0), texture_storage->render_target_get_rd_framebuffer(render_target), Rect2(Vector2(), rtsize), false, false, false, false, RID(), false, true);
	}

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_SSR_HIT_DISTANCE && rb->has_texture(RB_SCOPE_SSR, RB_SSR_HIT_DISTANCE)) {
		Size2i rtsize = texture_storage->render_target_get_size(render_target);
		copy_effects->copy_to_fb_rect(rb->get_texture_slice(RB_SCOPE_SSR, RB_SSR_HIT_DISTANCE, 0, 0), texture_storage->render_target_get_rd_framebuffer(render_target), Rect2(Vector2(), rtsize), false, true);
	}

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_REJECTED_HISTORY && rb->has_texture(RB_SCOPE_REJECTED_HISTORY, RB_REJECTED)) {
		Size2i rtsize = texture_storage->render_target_get_size(render_target);
		copy_effects->copy_to_fb_rect(rb->get_texture_slice(RB_SCOPE_REJECTED_HISTORY, RB_REJECTED, 0, 0), texture_storage->render_target_get_rd_framebuffer(render_target), Rect2(Vector2(), rtsize));
	}

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_FOG_HISTORY_CLAMP && rb->has_custom_data(RB_SCOPE_FOG)) {
		Ref<RendererRD::Fog::VolumetricFog> fog = rb->get_custom_data(RB_SCOPE_FOG);
		if (fog->history_clamp_view.is_valid()) {
			Size2i rtsize = texture_storage->render_target_get_size(render_target);
			copy_effects->copy_to_fb_rect(fog->history_clamp_view, texture_storage->render_target_get_rd_framebuffer(render_target), Rect2(Vector2(), rtsize), false, true);
		}
	}

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_BENT_NORMALS && rb->has_texture(RB_SCOPE_GTAO, RB_GTAO_BENT_NORMAL)) {
		RID bent_normal = rb->get_texture_slice(RB_SCOPE_GTAO, RB_GTAO_BENT_NORMAL, 0, 0);
		Size2i rtsize = texture_storage->render_target_get_size(render_target);
		copy_effects->copy_to_fb_rect(bent_normal, texture_storage->render_target_get_rd_framebuffer(render_target), Rect2(Vector2(), rtsize), false, false, false, false, RID(), false, true);
	}

	if (get_debug_draw_mode() == RSE::VIEWPORT_DEBUG_DRAW_GI_BUFFER && rb->has_texture(RB_SCOPE_GI, RB_TEX_AMBIENT)) {
		Size2i rtsize = texture_storage->render_target_get_size(render_target);
		RID ambient_texture = rb->get_texture(RB_SCOPE_GI, RB_TEX_AMBIENT);
		RID reflection_texture = rb->get_texture(RB_SCOPE_GI, RB_TEX_REFLECTION);
		copy_effects->copy_to_fb_rect(ambient_texture, texture_storage->render_target_get_rd_framebuffer(render_target), Rect2(Vector2(), rtsize), false, false, false, true, reflection_texture, rb->get_view_count() > 1);
	}
}
