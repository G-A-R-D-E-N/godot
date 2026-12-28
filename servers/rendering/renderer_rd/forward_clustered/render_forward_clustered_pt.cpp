/**************************************************************************/
/*  render_forward_clustered_pt.cpp                                       */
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

#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/forward_clustered/render_forward_clustered.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_default.h"
#include "servers/rendering/rendering_server_globals.h"

#include "modules/modules_enabled.gen.h"

using namespace RendererSceneRenderImplementation;

#ifdef MODULE_GARDENCORE_ENABLED

bool RenderForwardClustered::_is_path_tracing_compiled_in_background() {
	// Read once: turning it off during a job would let two threads use the same pipelines.
	static const bool in_background = GLOBAL_GET("rendering/global_illumination/path_tracing/compile_in_background");
	return in_background;
}

bool RenderForwardClustered::_warm_up_path_tracing(const Ref<RenderBufferDataForwardClustered> &p_rb_data, bool p_signals, bool p_path_tracing) {
	bool compiling = p_signals && !p_rb_data->pt_signals.warm_up_pipelines();
	bool scene_ready = true;
	if (p_path_tracing) {
		const RendererRD::RayScene *ray_scene = RendererRD::RayScene::get_singleton();
		scene_ready = ray_scene && ray_scene->is_ready();
		if (scene_ready && !p_rb_data->pt_integrator.warm_up_pipelines(ray_scene->uses_hardware(), is_using_radiance_octmap_array(), ray_scene->get_alpha_generation())) {
			compiling = true;
		}
	}
	if (compiling) {
		// Not for a missing ray scene: it may never come, and then this would never stop.
		RenderingServerDefault::redraw_request();
	}
	return scene_ready && !compiling;
}

void RenderForwardClustered::_fill_pt_sky_inputs(const RenderDataRD *p_render_data, RendererRD::PtIntegrator::FrameInputs &r_inputs) {
	r_inputs.use_radiance_octmap_array = is_using_radiance_octmap_array();
	float exposure = 1.0f;
	if (p_render_data->camera_attributes.is_valid()) {
		exposure = RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes);
	}
	r_inputs.emission_exposure = exposure;
	if (!p_render_data->environment.is_valid()) {
		return;
	}
	const RID env = p_render_data->environment;
	const RSE::EnvironmentBG bg = environment_get_background(env);
	if (bg == RSE::ENV_BG_COLOR) {
		const Color color = environment_get_bg_color(env).srgb_to_linear();
		r_inputs.sky_flags = RendererRD::PtIntegrator::FLAG_SKY_MODE_COLOR;
		r_inputs.sky_color_or_orientation = Vector3(color.r, color.g, color.b);
		r_inputs.sky_energy = environment_get_bg_energy_multiplier(env) * environment_get_bg_intensity(env) * exposure;
		return;
	}
	if (bg != RSE::ENV_BG_SKY) {
		return;
	}
	const RID sky_rid = environment_get_sky(env);
	const RID rad_tex = sky.sky_get_radiance_texture_rd(sky_rid);
	if (rad_tex.is_null()) {
		return;
	}
	float sky_energy = 1.0f;
	if (is_using_physical_light_units()) {
		sky_energy = exposure * environment_get_bg_intensity(env) / MAX(1e-6f, sky.sky_get_baked_exposure(sky_rid));
	} else if (p_render_data->camera_attributes.is_valid()) {
		sky_energy = exposure * environment_get_bg_intensity(env) / MAX(0.001f, sky.sky_get_baked_exposure(sky_rid));
	}
	const float border = sky.sky_get_uv_border_size(sky_rid);
	const Quaternion orientation = environment_get_sky_orientation(env).get_quaternion().inverse();
	r_inputs.sky_radiance_texture = rad_tex;
	r_inputs.sky_flags = RendererRD::PtIntegrator::FLAG_SKY_MODE_SKY | (orientation.w < 0.0f ? 0u : RendererRD::PtIntegrator::FLAG_SKY_ORIENTATION_SIGN);
	r_inputs.sky_energy = sky_energy * environment_get_bg_energy_multiplier(env);
	r_inputs.sky_border_size = Vector2(border, 1.0f - border * 2.0f);
	r_inputs.sky_color_or_orientation = Vector3(orientation.x, orientation.y, orientation.z);

	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	if (light_storage && p_render_data->lights) {
		const PagedArray<RID> &lights = *p_render_data->lights;
		const Transform3D cam_origin_xform(Basis(), p_render_data->scene_data->cam_transform.origin);
		const uint32_t light_count = lights.size();
		for (uint32_t i = 0; i < light_count; i++) {
			const RID light_inst = lights[i];
			if (!light_storage->owns_light_instance(light_inst)) {
				continue;
			}
			const RID base = light_storage->light_instance_get_base_light(light_inst);
			if (base.is_null() || light_storage->light_get_type(base) != RSE::LIGHT_DIRECTIONAL || light_storage->light_directional_get_sky_mode(base) == RSE::LIGHT_DIRECTIONAL_SKY_MODE_SKY_ONLY) {
				continue;
			}
			const RID ctex = light_storage->light_directional_get_cloud_shadow_texture(base);
			if (ctex.is_valid()) {
				const float strength = light_storage->light_instance_get_cloud_shadow(light_inst, cam_origin_xform, r_inputs.cloud_shadow_u, r_inputs.cloud_shadow_v, &r_inputs.cloud_shadow_exponent);
				if (strength > 0.0f) {
					r_inputs.cloud_shadow_texture = ctex;
					r_inputs.cloud_shadow_strength = strength;
					break;
				}
			}
		}
	}
}

void RenderForwardClustered::_render_path_tracing(const RenderDataRD *p_render_data) {
	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	if (rb.is_null()) {
		return;
	}
	Ref<RenderBufferDataForwardClustered> rb_data = rb->get_custom_data(RB_SCOPE_FORWARD_CLUSTERED);
	if (rb_data.is_null() || !rb_data->pt_integrator.sync_buffers(rb->get_internal_size())) {
		return;
	}
	RendererRD::RayScene *ray_scene = RendererRD::RayScene::get_singleton();
	if (!ray_scene || !ray_scene->is_ready()) {
		return;
	}
	RID depth = rb->get_depth_texture(0);
	RID normal_roughness = rb_data->has_normal_roughness() ? rb_data->get_normal_roughness(0) : RID();
	if (depth.is_null() || normal_roughness.is_null()) {
		return;
	}

	Projection correction;
	correction.set_depth_correction(true);
	const Projection &cur_proj = p_render_data->scene_data->cam_projection;
	const Projection &prev_proj = p_render_data->scene_data->prev_cam_projection;

	RendererRD::PtIntegrator::FrameInputs inputs;
	inputs.depth_texture = depth;
	inputs.normal_roughness_texture = normal_roughness;
	inputs.color_texture = rb->get_internal_texture(0);
	if (rb_data->pt_signals.is_enabled()) {
		inputs.diffuse_albedo_texture = rb_data->pt_signals.get_diffuse_albedo();
		inputs.specular_f0_rough_texture = rb_data->pt_signals.get_specular_f0_rough();
		inputs.specular_mv_texture = rb_data->pt_signals.get_specular_mv();
		inputs.primary_mv_texture = rb->has_velocity_buffer(false) ? rb->get_velocity_buffer(false, 0) : inputs.specular_mv_texture;
	}
	inputs.history_reset = rb->get_history_reset() || rb->get_history_cut();
	inputs.unified_direct = p_render_data->scene_data->pt_unified_direct;
	inputs.inv_projection = (correction * cur_proj).inverse();
	inputs.inv_view = p_render_data->scene_data->cam_transform;
	inputs.prev_view_projection = (correction * prev_proj) * Projection(p_render_data->scene_data->prev_cam_transform.affine_inverse());
	inputs.cam_projection = correction * cur_proj;
	inputs.prev_cam_projection = correction * prev_proj;
	inputs.prev_inv_view = p_render_data->scene_data->prev_cam_transform;
	inputs.camera_near = float(p_render_data->scene_data->z_near);
	inputs.camera_far = float(p_render_data->scene_data->z_far);
	inputs.camera_fov = Math::deg_to_rad(float(cur_proj.get_fov()));
	inputs.frame_index = uint32_t(RSG::rasterizer->get_frame_number());
	if (p_render_data->camera_attributes.is_valid() && RSG::camera_attributes->camera_attributes_uses_auto_exposure(p_render_data->camera_attributes)) {
		inputs.luminance_texture = luminance->get_current_luminance_buffer(rb);
		inputs.auto_exposure_scale = RSG::camera_attributes->camera_attributes_get_auto_exposure_scale(p_render_data->camera_attributes);
		inputs.luminance_multiplier = rb->get_luminance_multiplier();
	}
	inputs.ray_bias = float(GLOBAL_GET_CACHED(double, "rendering/global_illumination/direct/ray_bias"));
	if (inputs.ray_bias <= 0.0f) {
		inputs.ray_bias = 0.015f;
	}
	_fill_pt_sky_inputs(p_render_data, inputs);

	RD::get_singleton()->draw_command_begin_label("Path Tracing");
	RENDER_TIMESTAMP("Path Tracing");
	rb_data->pt_integrator.dispatch_frame(inputs, ray_scene);
	RD::get_singleton()->draw_command_end_label();
}
#endif
