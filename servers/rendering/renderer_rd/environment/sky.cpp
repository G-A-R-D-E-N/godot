/**************************************************************************/
/*  sky.cpp                                                               */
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

#include "sky.h"

#include "GardenCore/rendering/gi_stack/gi_epochs.h"

#include "core/config/project_settings.h"
#include "core/math/math_defs.h"
#include "core/object/callable_mp.h"
#include "servers/rendering/renderer_rd/effects/copy_effects.h"
#include "servers/rendering/renderer_rd/framebuffer_cache_rd.h"
#include "servers/rendering/renderer_rd/renderer_compositor_rd.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_default.h"
#include "servers/rendering/rendering_server_globals.h"

using namespace RendererRD;

#define RB_SCOPE_SKY SNAME("sky_buffers")
#define RB_HALF_TEXTURE SNAME("half_texture")
#define RB_HALF_DEPTH SNAME("half_depth")
#define RB_HALF_HISTORY SNAME("half_history")
#define RB_HALF_TILE SNAME("half_tile")
#define RB_QUARTER_TEXTURE SNAME("quarter_texture")
#define RB_QUARTER_DEPTH SNAME("quarter_depth")

////////////////////////////////////////////////////////////////////////////////
// SKY SHADER

void SkyRD::SkyShaderData::set_code(const String &p_code) {
	//compile

	code = p_code;
	valid = false;
	ubo_size = 0;
	uniforms.clear();

	if (code.is_empty()) {
		return; //just invalid, but no error
	}

	ShaderCompiler::GeneratedCode gen_code;
	ShaderCompiler::IdentifierActions actions;
	actions.entry_point_stages["sky"] = ShaderCompiler::STAGE_FRAGMENT;

	uses_time = false;
	uses_half_res = false;
	uses_quarter_res = false;
	uses_position = false;
	uses_light = false;

	actions.render_mode_flags["use_half_res_pass"] = &uses_half_res;
	actions.render_mode_flags["use_quarter_res_pass"] = &uses_quarter_res;

	actions.usage_flag_pointers["TIME"] = &uses_time;
	actions.usage_flag_pointers["POSITION"] = &uses_position;
	actions.usage_flag_pointers["LIGHT0_ENABLED"] = &uses_light;
	actions.usage_flag_pointers["LIGHT0_ENERGY"] = &uses_light;
	actions.usage_flag_pointers["LIGHT0_DIRECTION"] = &uses_light;
	actions.usage_flag_pointers["LIGHT0_COLOR"] = &uses_light;
	actions.usage_flag_pointers["LIGHT0_SIZE"] = &uses_light;
	actions.usage_flag_pointers["LIGHT1_ENABLED"] = &uses_light;
	actions.usage_flag_pointers["LIGHT1_ENERGY"] = &uses_light;
	actions.usage_flag_pointers["LIGHT1_DIRECTION"] = &uses_light;
	actions.usage_flag_pointers["LIGHT1_COLOR"] = &uses_light;
	actions.usage_flag_pointers["LIGHT1_SIZE"] = &uses_light;
	actions.usage_flag_pointers["LIGHT2_ENABLED"] = &uses_light;
	actions.usage_flag_pointers["LIGHT2_ENERGY"] = &uses_light;
	actions.usage_flag_pointers["LIGHT2_DIRECTION"] = &uses_light;
	actions.usage_flag_pointers["LIGHT2_COLOR"] = &uses_light;
	actions.usage_flag_pointers["LIGHT2_SIZE"] = &uses_light;
	actions.usage_flag_pointers["LIGHT3_ENABLED"] = &uses_light;
	actions.usage_flag_pointers["LIGHT3_ENERGY"] = &uses_light;
	actions.usage_flag_pointers["LIGHT3_DIRECTION"] = &uses_light;
	actions.usage_flag_pointers["LIGHT3_COLOR"] = &uses_light;
	actions.usage_flag_pointers["LIGHT3_SIZE"] = &uses_light;

	actions.uniforms = &uniforms;

	// !BAS! Contemplate making `SkyShader sky` accessible from this struct or even part of this struct.
	RendererSceneRenderRD *scene_singleton = static_cast<RendererSceneRenderRD *>(RendererSceneRenderRD::singleton);

	Error err = scene_singleton->sky.sky_shader.compiler.compile(RSE::SHADER_SKY, code, &actions, path, gen_code);
	ERR_FAIL_COND_MSG(err != OK, "Shader compilation failed.");

	if (version.is_null()) {
		version = scene_singleton->sky.sky_shader.shader.version_create();
	}

#if 0
	print_line("**compiling shader:");
	print_line("**defines:\n");
	for (int i = 0; i < gen_code.defines.size(); i++) {
		print_line(gen_code.defines[i]);
	}

	HashMap<String, String>::Iterator el = gen_code.code.begin();
	while (el) {
		print_line("\n**code " + el->key + ":\n" + el->value);
		++el;
	}

	print_line("\n**uniforms:\n" + gen_code.uniforms);
	print_line("\n**vertex_globals:\n" + gen_code.stage_globals[ShaderCompiler::STAGE_VERTEX]);
	print_line("\n**fragment_globals:\n" + gen_code.stage_globals[ShaderCompiler::STAGE_FRAGMENT]);
#endif

	for (PipelineCacheRD &pipeline : pipelines) {
		pipeline.clear();
	}
	scene_singleton->sky.sky_shader.shader.version_set_code(version, gen_code.code, gen_code.uniforms, gen_code.stage_globals[ShaderCompiler::STAGE_VERTEX], gen_code.stage_globals[ShaderCompiler::STAGE_FRAGMENT], gen_code.defines);
	ERR_FAIL_COND(!scene_singleton->sky.sky_shader.shader.version_is_valid(version));

	ubo_size = gen_code.uniform_total_size;
	ubo_offsets = gen_code.uniform_offsets;
	texture_uniforms = gen_code.texture_uniforms;

	finish_or_defer_code();
}

void SkyRD::SkyShaderData::finish_code() {
	RendererSceneRenderRD *scene_singleton = static_cast<RendererSceneRenderRD *>(RendererSceneRenderRD::singleton);

	for (int i = 0; i < SKY_VERSION_MAX; i++) {
		RD::PipelineDepthStencilState depth_stencil_state;
		depth_stencil_state.enable_depth_test = true;
		depth_stencil_state.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;

		if (scene_singleton->sky.sky_shader.shader.is_variant_enabled(i)) {
			RID shader_variant = scene_singleton->sky.sky_shader.shader.version_get_shader(version, i);
			pipelines[i].setup(shader_variant, RD::RENDER_PRIMITIVE_TRIANGLES, RD::PipelineRasterizationState(), RD::PipelineMultisampleState(), depth_stencil_state, RD::PipelineColorBlendState::create_disabled(), 0);
		} else {
			pipelines[i].clear();
		}
	}

	valid = true;
}

bool SkyRD::SkyShaderData::is_animated() const {
	return false;
}

bool SkyRD::SkyShaderData::casts_shadows() const {
	return false;
}

RenderingServerTypes::ShaderNativeSourceCode SkyRD::SkyShaderData::get_native_source_code() const {
	RendererSceneRenderRD *scene_singleton = static_cast<RendererSceneRenderRD *>(RendererSceneRenderRD::singleton);

	return scene_singleton->sky.sky_shader.shader.version_get_native_source_code(version);
}

Pair<ShaderRD *, RID> SkyRD::SkyShaderData::get_native_shader_and_version() const {
	RendererSceneRenderRD *scene_singleton = static_cast<RendererSceneRenderRD *>(RendererSceneRenderRD::singleton);
	return { &scene_singleton->sky.sky_shader.shader, version };
}

SkyRD::SkyShaderData::~SkyShaderData() {
	RendererSceneRenderRD *scene_singleton = static_cast<RendererSceneRenderRD *>(RendererSceneRenderRD::singleton);
	ERR_FAIL_NULL(scene_singleton);
	for (PipelineCacheRD &pipeline : pipelines) {
		pipeline.clear();
	}
	if (version.is_valid()) {
		scene_singleton->sky.sky_shader.shader.version_free(version);
	}
}

////////////////////////////////////////////////////////////////////////////////
// Sky material

bool SkyRD::SkyMaterialData::update_parameters(const HashMap<StringName, Variant> &p_parameters, bool p_uniform_dirty, bool p_textures_dirty) {
	RendererSceneRenderRD *scene_singleton = static_cast<RendererSceneRenderRD *>(RendererSceneRenderRD::singleton);

	uniform_set_version++;

	return update_parameters_uniform_set(p_parameters, p_uniform_dirty, p_textures_dirty, shader_data->uniforms, shader_data->ubo_offsets.ptr(), shader_data->texture_uniforms, shader_data->default_texture_params, shader_data->ubo_size, uniform_set, scene_singleton->sky.sky_shader.shader.version_get_shader(shader_data->version, 0), SKY_SET_MATERIAL, true, true);
}

SkyRD::SkyMaterialData::~SkyMaterialData() {
	free_parameters_uniform_set(uniform_set);
}

////////////////////////////////////////////////////////////////////////////////
// Render sky

static _FORCE_INLINE_ void store_transform_3x3(const Basis &p_basis, float *p_array) {
	p_array[0] = p_basis.rows[0][0];
	p_array[1] = p_basis.rows[1][0];
	p_array[2] = p_basis.rows[2][0];
	p_array[3] = 0;
	p_array[4] = p_basis.rows[0][1];
	p_array[5] = p_basis.rows[1][1];
	p_array[6] = p_basis.rows[2][1];
	p_array[7] = 0;
	p_array[8] = p_basis.rows[0][2];
	p_array[9] = p_basis.rows[1][2];
	p_array[10] = p_basis.rows[2][2];
	p_array[11] = 0;
}

void SkyRD::_render_sky(RD::DrawListID p_list, float p_time, RID p_fb, PipelineCacheRD *p_pipeline, RID p_uniform_set, RID p_texture_set, const Projection &p_projection, const Basis &p_orientation, const Vector3 &p_position, float p_luminance_multiplier, float p_brightness_multiplier, float p_border_size, RID p_fog_override) {
	SkyPushConstant sky_push_constant;

	memset(&sky_push_constant, 0, sizeof(SkyPushConstant));

	// We only need key components of our projection matrix
	sky_push_constant.projection[0] = p_projection.columns[2][0];
	sky_push_constant.projection[1] = p_projection.columns[0][0];
	sky_push_constant.projection[2] = p_projection.columns[2][1];
	sky_push_constant.projection[3] = p_projection.columns[1][1];

	sky_push_constant.position[0] = p_position.x;
	sky_push_constant.position[1] = p_position.y;
	sky_push_constant.position[2] = p_position.z;
	sky_push_constant.time = p_time;
	sky_push_constant.border_size[0] = p_border_size;
	sky_push_constant.border_size[1] = 1.0f - p_border_size * 2.0;
	sky_push_constant.luminance_multiplier = p_luminance_multiplier;
	sky_push_constant.brightness_multiplier = p_brightness_multiplier;
	store_transform_3x3(p_orientation, sky_push_constant.orientation);

	RenderingDevice::FramebufferFormatID fb_format = RD::get_singleton()->framebuffer_get_format(p_fb);

	RD::DrawListID draw_list = p_list;

	RD::get_singleton()->draw_list_bind_render_pipeline(draw_list, p_pipeline->get_render_pipeline(RD::INVALID_ID, fb_format, false, RD::get_singleton()->draw_list_get_current_pass()));

	// Update uniform sets.
	{
		RD::get_singleton()->draw_list_bind_uniform_set(draw_list, sky_scene_state.uniform_set, SKY_SET_UNIFORMS);
		if (p_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(p_uniform_set)) { // Material may not have a uniform set.
			RD::get_singleton()->draw_list_bind_uniform_set(draw_list, p_uniform_set, SKY_SET_MATERIAL);
		}
		RD::get_singleton()->draw_list_bind_uniform_set(draw_list, p_texture_set, SKY_SET_TEXTURES);
		// Fog uniform set can be invalidated before drawing, so validate at draw time
		if (p_fog_override.is_valid()) {
			RD::get_singleton()->draw_list_bind_uniform_set(draw_list, p_fog_override, SKY_SET_FOG);
		} else if (sky_scene_state.fog_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(sky_scene_state.fog_uniform_set)) {
			RD::get_singleton()->draw_list_bind_uniform_set(draw_list, sky_scene_state.fog_uniform_set, SKY_SET_FOG);
		} else {
			RD::get_singleton()->draw_list_bind_uniform_set(draw_list, sky_scene_state.default_fog_uniform_set, SKY_SET_FOG);
		}
	}

	RD::get_singleton()->draw_list_set_push_constant(draw_list, &sky_push_constant, sizeof(SkyPushConstant));

	RD::get_singleton()->draw_list_draw(draw_list, false, 1u, 3u);
}

void SkyRD::_update_scene_uniform_set() {
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	LocalVector<RD::Uniform> uniforms;

	{
		RD::Uniform u;
		u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
		u.binding = 1;
		u.append_id(RendererRD::MaterialStorage::get_singleton()->global_shader_uniforms_get_storage_buffer());
		uniforms.push_back(u);
	}

	{
		RD::Uniform u;
		u.binding = 2;
		u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
		u.append_id(sky_scene_state.uniform_buffer);
		uniforms.push_back(u);
	}

	{
		RD::Uniform u;
		u.binding = 3;
		u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
		u.append_id(sky_scene_state.directional_light_buffer);
		uniforms.push_back(u);
	}

	{
		RD::Uniform u;
		u.binding = 16;
		u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
		for (uint32_t i = 0; i < sky_scene_state.max_directional_lights; i++) {
			RID texture = sky_scene_state.cloud_shadow_textures[i];
			u.append_id(texture.is_valid() ? texture : texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE));
		}
		uniforms.push_back(u);
	}

	RendererRD::MaterialStorage::get_singleton()->samplers_rd_get_default().append_uniforms(uniforms, SAMPLERS_BINDING_FIRST_INDEX);

	sky_scene_state.uniform_set = UniformSetCacheRD::get_singleton()->get_cache_vec(sky_shader.default_shader_rd, SKY_SET_UNIFORMS, uniforms);
}

////////////////////////////////////////////////////////////////////////////////
// ReflectionData

void SkyRD::ReflectionData::clear_reflection_data() {
	layers.clear();
	radiance_base_octmap = RID();
	if (downsampled_radiance_octmap.is_valid()) {
		RD::get_singleton()->free_rid(downsampled_radiance_octmap);
	}
	downsampled_radiance_octmap = RID();
	downsampled_layer.mipmaps.clear();
	coefficient_buffer = RID();
}

void SkyRD::ReflectionData::update_reflection_data(int p_size, int p_mipmaps, bool p_use_array, RID p_base_cube, int p_base_layer, bool p_low_quality, int p_roughness_layers, RD::DataFormat p_texture_format, float p_border_size) {
	//recreate radiance and all data

	int mipmaps = p_mipmaps;
	uint32_t w = p_size, h = p_size;

	bool use_raster_effect = RendererRD::CopyEffects::get_singleton()->get_raster_effects().has_flag(RendererRD::CopyEffects::RASTER_EFFECT_OCTMAP);
	uv_border_size = p_border_size;

	if (p_use_array) {
		int num_layers = p_low_quality ? Sky::REAL_TIME_ROUGHNESS_LAYERS : p_roughness_layers;
		for (int i = 0; i < num_layers; i++) {
			ReflectionData::Layer layer;
			uint32_t mmw = w;
			uint32_t mmh = h;
			layer.mipmaps.resize(mipmaps);
			for (int j = 0; j < mipmaps; j++) {
				ReflectionData::Layer::Mipmap &mm = layer.mipmaps[j];
				mm.size.width = mmw;
				mm.size.height = mmh;

				mm.view = RD::get_singleton()->texture_create_shared_from_slice(RD::TextureView(), p_base_cube, p_base_layer + i, j);

				Vector<RID> fbtex;
				fbtex.append(mm.view);
				mm.framebuffer = RD::get_singleton()->framebuffer_create(fbtex);

				mmw = MAX(1u, mmw >> 1);
				mmh = MAX(1u, mmh >> 1);
			}

			layers.push_back(layer);
		}
	} else {
		mipmaps = p_low_quality ? Sky::REAL_TIME_ROUGHNESS_LAYERS : mipmaps;

		ReflectionData::Layer layer;
		uint32_t mmw = w;
		uint32_t mmh = h;
		layer.mipmaps.resize(mipmaps);
		for (int j = 0; j < mipmaps; j++) {
			ReflectionData::Layer::Mipmap &mm = layer.mipmaps[j];
			mm.size.width = mmw;
			mm.size.height = mmh;
			mm.view = RD::get_singleton()->texture_create_shared_from_slice(RD::TextureView(), p_base_cube, p_base_layer, j);

			Vector<RID> fbtex;
			fbtex.push_back(mm.view);
			mm.framebuffer = RD::get_singleton()->framebuffer_create(fbtex);

			mmw = MAX(1u, mmw >> 1);
			mmh = MAX(1u, mmh >> 1);
		}

		layers.push_back(layer);
	}

	radiance_base_octmap = RD::get_singleton()->texture_create_shared_from_slice(RD::TextureView(), p_base_cube, p_base_layer, 0);
	RD::get_singleton()->set_resource_name(radiance_base_octmap, "Radiance Base Octmap");

	RD::TextureFormat tf;
	tf.format = p_texture_format;
	tf.width = p_low_quality ? 160 : p_size >> 1; // Always 160x160 when using REALTIME.
	tf.height = p_low_quality ? 160 : p_size >> 1;
	tf.mipmaps = p_low_quality ? 5 : mipmaps - 1;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;
	if (!use_raster_effect) {
		tf.usage_bits |= RD::TEXTURE_USAGE_STORAGE_BIT;
	}

	downsampled_radiance_octmap = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RD::get_singleton()->set_resource_name(downsampled_radiance_octmap, "Downsampled Radiance Octmap");
	{
		uint32_t mmw = tf.width;
		uint32_t mmh = tf.height;
		downsampled_layer.mipmaps.resize(tf.mipmaps);
		for (uint32_t j = 0; j < downsampled_layer.mipmaps.size(); j++) {
			ReflectionData::DownsampleLayer::Mipmap &mm = downsampled_layer.mipmaps[j];
			mm.size.width = mmw;
			mm.size.height = mmh;
			mm.view = RD::get_singleton()->texture_create_shared_from_slice(RD::TextureView(), downsampled_radiance_octmap, 0, j);
			RD::get_singleton()->set_resource_name(mm.view, "Downsampled Radiance Octmap Mip " + itos(j) + " ");
			if (use_raster_effect) {
				// We need a framebuffer for the octmap.
				Vector<RID> fbtex;
				fbtex.push_back(mm.view);
				mm.framebuffer = RD::get_singleton()->framebuffer_create(fbtex);
			}

			mmw = MAX(1u, mmw >> 1);
			mmh = MAX(1u, mmh >> 1);
		}
	}
}

void SkyRD::ReflectionData::create_reflection_fast_filter(bool p_use_arrays) {
	RendererRD::CopyEffects *copy_effects = RendererRD::CopyEffects::get_singleton();
	ERR_FAIL_NULL_MSG(copy_effects, "Effects haven't been initialized");
	bool use_raster_effect = copy_effects->get_raster_effects().has_flag(RendererRD::CopyEffects::RASTER_EFFECT_OCTMAP);

	if (use_raster_effect) {
		RD::get_singleton()->draw_command_begin_label("Downsample Radiance Map");
		copy_effects->octmap_downsample_raster(radiance_base_octmap, downsampled_layer.mipmaps[0].framebuffer, downsampled_layer.mipmaps[0].size, uv_border_size);

		for (uint32_t i = 1; i < downsampled_layer.mipmaps.size(); i++) {
			copy_effects->octmap_downsample_raster(downsampled_layer.mipmaps[i - 1].view, downsampled_layer.mipmaps[i].framebuffer, downsampled_layer.mipmaps[i].size, uv_border_size);
		}
		RD::get_singleton()->draw_command_end_label(); // Downsample Radiance

		if (p_use_arrays) {
			RD::get_singleton()->draw_command_begin_label("Filter Radiance Map into Array Heads");
			for (uint32_t i = 0; i < layers.size(); i++) {
				copy_effects->octmap_filter_raster(downsampled_radiance_octmap, layers[i].mipmaps[0].framebuffer, i, uv_border_size);
			}
		} else {
			RD::get_singleton()->draw_command_begin_label("Filter Radiance Map into Mipmaps Directly");
			for (uint32_t j = 0; j < layers[0].mipmaps.size(); j++) {
				copy_effects->octmap_filter_raster(downsampled_radiance_octmap, layers[0].mipmaps[j].framebuffer, j, uv_border_size);
			}
		}
		RD::get_singleton()->draw_command_end_label(); // Filter radiance
	} else {
		RD::get_singleton()->draw_command_begin_label("Downsample Radiance Map");
		copy_effects->octmap_downsample(radiance_base_octmap, downsampled_layer.mipmaps[0].view, downsampled_layer.mipmaps[0].size, uv_border_size);

		for (uint32_t i = 1; i < downsampled_layer.mipmaps.size(); i++) {
			copy_effects->octmap_downsample(downsampled_layer.mipmaps[i - 1].view, downsampled_layer.mipmaps[i].view, downsampled_layer.mipmaps[i].size, uv_border_size);
		}
		RD::get_singleton()->draw_command_end_label(); // Downsample Radiance
		Vector<RID> views;
		if (p_use_arrays) {
			for (uint32_t i = 1; i < layers.size(); i++) {
				views.push_back(layers[i].mipmaps[0].view);
			}
		} else {
			for (uint32_t i = 1; i < layers[0].mipmaps.size(); i++) {
				views.push_back(layers[0].mipmaps[i].view);
			}
		}
		RD::get_singleton()->draw_command_begin_label("Fast Filter Radiance");
		copy_effects->octmap_filter(downsampled_radiance_octmap, views, p_use_arrays, uv_border_size);
		RD::get_singleton()->draw_command_end_label(); // Filter radiance
	}
}

void SkyRD::ReflectionData::create_reflection_importance_sample(bool p_use_arrays, int p_base_layer, uint32_t p_sky_ggx_samples_quality) {
	RendererRD::CopyEffects *copy_effects = RendererRD::CopyEffects::get_singleton();
	ERR_FAIL_NULL_MSG(copy_effects, "Effects haven't been initialized");
	bool use_raster_effect = copy_effects->get_raster_effects().has_flag(RendererRD::CopyEffects::RASTER_EFFECT_OCTMAP);

	if (use_raster_effect) {
		if (p_base_layer == 1) {
			RD::get_singleton()->draw_command_begin_label("Downsample Radiance Map");
			copy_effects->octmap_downsample_raster(radiance_base_octmap, downsampled_layer.mipmaps[0].framebuffer, downsampled_layer.mipmaps[0].size, uv_border_size);

			for (uint32_t i = 1; i < downsampled_layer.mipmaps.size(); i++) {
				copy_effects->octmap_downsample_raster(downsampled_layer.mipmaps[i - 1].view, downsampled_layer.mipmaps[i].framebuffer, downsampled_layer.mipmaps[i].size, uv_border_size);
			}
			RD::get_singleton()->draw_command_end_label(); // Downsample Radiance
		}

		RD::get_singleton()->draw_command_begin_label("High Quality Filter Radiance");
		if (p_use_arrays) {
			copy_effects->octmap_roughness_raster(
					downsampled_radiance_octmap,
					layers[p_base_layer].mipmaps[0].framebuffer,
					p_sky_ggx_samples_quality,
					float(p_base_layer) / (layers.size() - 1.0),
					downsampled_layer.mipmaps[0].size.x,
					layers[p_base_layer].mipmaps[0].size.x,
					uv_border_size);
		} else {
			copy_effects->octmap_roughness_raster(
					downsampled_radiance_octmap,
					layers[0].mipmaps[p_base_layer].framebuffer,
					p_sky_ggx_samples_quality,
					float(p_base_layer) / (layers[0].mipmaps.size() - 1.0),
					downsampled_layer.mipmaps[0].size.x,
					layers[0].mipmaps[p_base_layer].size.x,
					uv_border_size);
		}
	} else {
		if (p_base_layer == 1) {
			RD::get_singleton()->draw_command_begin_label("Downsample Radiance Map");
			copy_effects->octmap_downsample(radiance_base_octmap, downsampled_layer.mipmaps[0].view, downsampled_layer.mipmaps[0].size, uv_border_size);

			for (uint32_t i = 1; i < downsampled_layer.mipmaps.size(); i++) {
				copy_effects->octmap_downsample(downsampled_layer.mipmaps[i - 1].view, downsampled_layer.mipmaps[i].view, downsampled_layer.mipmaps[i].size, uv_border_size);
			}
			RD::get_singleton()->draw_command_end_label(); // Downsample Radiance
		}

		RD::get_singleton()->draw_command_begin_label("High Quality Filter Radiance");
		if (p_use_arrays) {
			copy_effects->octmap_roughness(downsampled_radiance_octmap, layers[p_base_layer].mipmaps[0].view, p_sky_ggx_samples_quality, float(p_base_layer) / (layers.size() - 1.0), downsampled_layer.mipmaps[0].size.x, layers[p_base_layer].mipmaps[0].size.x, uv_border_size);
		} else {
			copy_effects->octmap_roughness(downsampled_radiance_octmap, layers[0].mipmaps[p_base_layer].view, p_sky_ggx_samples_quality, float(p_base_layer) / (layers[0].mipmaps.size() - 1.0), downsampled_layer.mipmaps[0].size.x, layers[0].mipmaps[p_base_layer].size.x, uv_border_size);
		}
	}
	RD::get_singleton()->draw_command_end_label(); // Filter radiance
}

void SkyRD::ReflectionData::update_reflection_mipmaps(int p_start, int p_end) {
	RendererRD::CopyEffects *copy_effects = RendererRD::CopyEffects::get_singleton();
	ERR_FAIL_NULL_MSG(copy_effects, "Effects haven't been initialized");
	bool use_raster_effect = copy_effects->get_raster_effects().has_flag(RendererRD::CopyEffects::RASTER_EFFECT_OCTMAP);

	RD::get_singleton()->draw_command_begin_label("Update Radiance Octmap Array Mipmaps");
	for (int i = p_start; i < p_end; i++) {
		for (uint32_t j = 0; j < layers[i].mipmaps.size() - 1; j++) {
			RID view = layers[i].mipmaps[j].view;
			Size2i size = layers[i].mipmaps[j + 1].size;
			if (use_raster_effect) {
				RID framebuffer = layers[i].mipmaps[j + 1].framebuffer;
				copy_effects->octmap_downsample_raster(view, framebuffer, size, uv_border_size);
			} else {
				RID texture = layers[i].mipmaps[j + 1].view;
				copy_effects->octmap_downsample(view, texture, size, uv_border_size);
			}
		}
	}
	RD::get_singleton()->draw_command_end_label();
}

////////////////////////////////////////////////////////////////////////////////
// SkyRD::Sky

void SkyRD::Sky::free_radiance() {
	if (radiance.is_valid()) {
		RD::get_singleton()->free_rid(radiance);
		radiance = RID();
	}
	if (radiance_first_layer_slice.is_valid()) {
		if (RD::get_singleton()->texture_is_valid(radiance_first_layer_slice)) {
			RD::get_singleton()->free_rid(radiance_first_layer_slice);
		}
		radiance_first_layer_slice = RID();
	}
	if (working_radiance.is_valid()) {
		RD::get_singleton()->free_rid(working_radiance);
		working_radiance = RID();
	}
	radiance_generation = 0;
	publish_pending = false;
	working_layer_generations.clear();
	published_layer_generations.clear();
	free_sh_buffers();
	sh_initial_pending = sh_enabled;
}

void SkyRD::Sky::free_sh_buffers() {
	if (sh_buffer.is_valid()) {
		RD::get_singleton()->free_rid(sh_buffer);
		sh_buffer = RID();
	}
	if (working_sh_buffer.is_valid()) {
		RD::get_singleton()->free_rid(working_sh_buffer);
		working_sh_buffer = RID();
	}
	sh_generation = 0;
	working_sh_generation = 0;
	working_sh_ready = false;
}

bool SkyRD::Sky::uses_working_radiance() const {
	const RSE::SkyMode resolved = mode == RSE::SKY_MODE_AUTOMATIC ? internal_mode : mode;
	return resolved == RSE::SKY_MODE_INCREMENTAL;
}

void SkyRD::Sky::tag_layers(int p_first, int p_end) {
	for (int i = p_first; i < p_end && i < int(working_layer_generations.size()); i++) {
		working_layer_generations[i] = last_generation + 1;
	}
}

void SkyRD::Sky::commit_publication() {
	published_layer_generations = working_layer_generations;
	radiance_generation = last_generation + 1;
	last_generation = radiance_generation;
	baked_exposure = working_baked_exposure;
	publish_pending = false;
	stats_publishes++;
}

void SkyRD::Sky::copy_working_to_radiance() {
	uint32_t extent_base = radiance_copy_size;
	for (int layer = 0; layer < radiance_copy_layers; layer++) {
		uint32_t extent = extent_base;
		for (int mip = 0; mip < radiance_copy_mipmaps; mip++) {
			ERR_BREAK(RD::get_singleton()->texture_copy(working_radiance, radiance, Vector3(), Vector3(), Vector3(extent, extent, 1), mip, mip, layer, layer) != OK);
			extent = MAX(1u, extent >> 1);
		}
	}
}

void SkyRD::Sky::finish_cycle(uint64_t p_frame) {
	if (working_radiance.is_null()) {
		commit_publication();
	} else if (radiance_generation == 0) {
		copy_working_to_radiance();
		commit_publication();
	} else {
		publish_pending = true;
		publish_frame = p_frame;
	}
}

bool SkyRD::Sky::publish_if_due(uint64_t p_frame) {
	if (!publish_pending || p_frame <= publish_frame) {
		return false;
	}
	copy_working_to_radiance();
	commit_publication();
	return true;
}

void SkyRD::Sky::free() {
	free_radiance();
	reflection.clear_reflection_data();

	if (uniform_buffer.is_valid()) {
		RD::get_singleton()->free_rid(uniform_buffer);
		uniform_buffer = RID();
	}

	if (material.is_valid()) {
		material = RID();
	}
}

void SkyRD::Sky::mark_reflection_dirty(uint32_t p_reasons) {
	if (radiance_update_policy == RSE::SKY_RADIANCE_UPDATE_POLICY_AUTOMATIC) {
		reflection.dirty = true;
	}
	stats_pending_dirty_reasons |= p_reasons;
}

RID SkyRD::SkyShader::get_default_shader_rd(bool p_is_multiview) {
	RID &shader_rd = p_is_multiview ? default_multiview_shader_rd : default_shader_rd;

	if (shader_rd.is_null()) {
		RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();
		ERR_FAIL_NULL_V(material_storage, RID());
		ERR_FAIL_COND_V(!default_material.is_valid(), RID());

		SkyMaterialData *md = static_cast<SkyMaterialData *>(material_storage->material_get_data(default_material, RendererRD::MaterialStorage::SHADER_TYPE_SKY));
		shader_rd = shader.version_get_shader(md->shader_data->version, p_is_multiview ? SKY_VERSION_BACKGROUND_MULTIVIEW : SKY_VERSION_BACKGROUND);
	}

	return shader_rd;
}

RID SkyRD::Sky::get_textures(SkyTextureSetVersion p_version, RID p_default_shader_rd, bool p_is_multiview, Ref<RenderSceneBuffersRD> p_render_buffers) {
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();

	thread_local LocalVector<RD::Uniform> uniforms;
	uniforms.clear();

	const RID default_black = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const RID default_white = texture_storage->texture_rd_get_default(p_is_multiview ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);

	RID rad_tex = (radiance.is_valid() && p_version <= SKY_TEXTURE_SET_QUARTER_RES)
			? (radiance_first_layer_slice.is_valid() ? radiance_first_layer_slice : radiance)
			: default_black;
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 0, rad_tex));

	RID half_tex;
	if (p_version >= SKY_TEXTURE_SET_OCTMAP) {
		half_tex = (reflection.layers.size() && reflection.layers[0].mipmaps.size() >= 2 && reflection.layers[0].mipmaps[1].view.is_valid() && p_version != SKY_TEXTURE_SET_OCTMAP_HALF_RES)
				? reflection.layers[0].mipmaps[1].view
				: default_black;
	} else {
		RID half_texture = p_render_buffers->has_texture(RB_SCOPE_SKY, RB_HALF_TEXTURE) ? p_render_buffers->get_texture(RB_SCOPE_SKY, RB_HALF_TEXTURE) : RID();
		half_tex = (half_texture.is_valid() && p_version != SKY_TEXTURE_SET_HALF_RES) ? half_texture : default_white;
	}
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, half_tex));

	RID quarter_tex;
	if (p_version >= SKY_TEXTURE_SET_OCTMAP) {
		quarter_tex = (reflection.layers.size() && reflection.layers[0].mipmaps.size() >= 3 && reflection.layers[0].mipmaps[2].view.is_valid() && p_version != SKY_TEXTURE_SET_OCTMAP_QUARTER_RES)
				? reflection.layers[0].mipmaps[2].view
				: default_black;
	} else {
		RID quarter_texture = p_render_buffers->has_texture(RB_SCOPE_SKY, RB_QUARTER_TEXTURE) ? p_render_buffers->get_texture(RB_SCOPE_SKY, RB_QUARTER_TEXTURE) : RID();
		quarter_tex = (quarter_texture.is_valid() && p_version != SKY_TEXTURE_SET_QUARTER_RES) ? quarter_texture : default_white;
	}
	uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 2, quarter_tex));

	return UniformSetCacheRD::get_singleton()->get_cache_vec(p_default_shader_rd, SKY_SET_TEXTURES, uniforms);
}

bool SkyRD::Sky::set_radiance_size(int p_radiance_size) {
	ERR_FAIL_COND_V(p_radiance_size < 32 || p_radiance_size > 2048, false);
	if (radiance_size == p_radiance_size) {
		return false;
	}
	radiance_size = p_radiance_size;

	if (mode == RSE::SKY_MODE_REALTIME && radiance_size != REAL_TIME_SIZE) {
		WARN_PRINT(vformat("Realtime Skies can only use a radiance size of %d. Radiance size will be set to %d internally.", REAL_TIME_SIZE, REAL_TIME_SIZE));
		radiance_size = REAL_TIME_SIZE;
	}

	free_radiance();
	reflection.clear_reflection_data();

	return true;
}

int SkyRD::Sky::get_radiance_size() const {
	return radiance_size;
}

bool SkyRD::Sky::set_mode(RSE::SkyMode p_mode) {
	if (mode == p_mode) {
		return false;
	}

	mode = p_mode;

	if (mode == RSE::SKY_MODE_REALTIME && radiance_size != REAL_TIME_SIZE) {
		WARN_PRINT(vformat("Realtime Skies can only use a radiance size of %d. Radiance size will be set to %d internally.", REAL_TIME_SIZE, REAL_TIME_SIZE));
		set_radiance_size(REAL_TIME_SIZE);
	}

	free_radiance();
	reflection.clear_reflection_data();

	return true;
}

bool SkyRD::Sky::set_material(RID p_material) {
	if (material == p_material) {
		return false;
	}

	material = p_material;
	return true;
}

static Ref<Image> _sky_panorama_image(const Vector<uint8_t> &p_data, const Size2i &p_size, float p_energy) {
	const int64_t texels = int64_t(p_size.width) * int64_t(p_size.height);
	ERR_FAIL_COND_V(p_data.size() < texels * 4 * int64_t(sizeof(float)), Ref<Image>());
	Vector<uint8_t> data = p_data;
	float *rgba = reinterpret_cast<float *>(data.ptrw());
	for (int64_t i = 0; i < texels; i++) {
		rgba[i * 4 + 0] *= p_energy;
		rgba[i * 4 + 1] *= p_energy;
		rgba[i * 4 + 2] *= p_energy;
	}
	return Image::create_from_data(p_size.width, p_size.height, false, Image::FORMAT_RGBAF, data);
}

static void _sky_panorama_ready(const Vector<uint8_t> &p_data, const Size2i &p_size, float p_energy, const Callable &p_callback) {
	// Deferred: a re-bake from the callback must not run inside RD's readback flush.
	p_callback.call_deferred(_sky_panorama_image(p_data, p_size, p_energy));
}

RID SkyRD::Sky::bake_panorama_texture(int p_roughness_layers, bool p_use_array, const Size2i &p_size) {
	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R32G32B32A32_SFLOAT; // Could be RGBA16
	tf.width = p_size.width;
	tf.height = p_size.height;
	tf.usage_bits = RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;

	RID rad_tex = RD::get_singleton()->texture_create(tf, RD::TextureView());
	RendererRD::CopyEffects::get_singleton()->copy_octmap_to_panorama(radiance, rad_tex, p_size, p_roughness_layers, p_use_array, Size2(uv_border_size, 1.0f - uv_border_size * 2.0));
	return rad_tex;
}

Ref<Image> SkyRD::Sky::bake_panorama(float p_energy, int p_roughness_layers, bool p_use_array, const Size2i &p_size) {
	if (radiance.is_null()) {
		return Ref<Image>();
	}
	RID rad_tex = bake_panorama_texture(p_roughness_layers, p_use_array, p_size);
	Vector<uint8_t> data = RD::get_singleton()->texture_get_data(rad_tex, 0);
	RD::get_singleton()->free_rid(rad_tex);
	return _sky_panorama_image(data, p_size, p_energy);
}

void SkyRD::Sky::bake_panorama_async(float p_energy, int p_roughness_layers, bool p_use_array, const Size2i &p_size, const Callable &p_callback) {
	if (radiance.is_null()) {
		p_callback.call_deferred(Ref<Image>());
		return;
	}
	RID rad_tex = bake_panorama_texture(p_roughness_layers, p_use_array, p_size);
	Error err = RD::get_singleton()->texture_get_data_async(rad_tex, 0, callable_mp_static(&_sky_panorama_ready).bind(p_size, p_energy, p_callback));
	RD::get_singleton()->free_rid(rad_tex);
	if (err != OK) {
		p_callback.call_deferred(Ref<Image>());
	}
}

////////////////////////////////////////////////////////////////////////////////
// SkyRD

RendererRD::MaterialStorage::ShaderData *SkyRD::_create_sky_shader_func() {
	SkyShaderData *shader_data = memnew(SkyShaderData);
	return shader_data;
}

RendererRD::MaterialStorage::ShaderData *SkyRD::_create_sky_shader_funcs() {
	// !BAS! Why isn't _create_sky_shader_func not just static too?
	return static_cast<RendererSceneRenderRD *>(RendererSceneRenderRD::singleton)->sky._create_sky_shader_func();
}

RendererRD::MaterialStorage::MaterialData *SkyRD::_create_sky_material_func(SkyShaderData *p_shader) {
	SkyMaterialData *material_data = memnew(SkyMaterialData);
	material_data->shader_data = p_shader;
	//update will happen later anyway so do nothing.
	return material_data;
}

RendererRD::MaterialStorage::MaterialData *SkyRD::_create_sky_material_funcs(RendererRD::MaterialStorage::ShaderData *p_shader) {
	// !BAS! same here, we could just make _create_sky_material_func static?
	return static_cast<RendererSceneRenderRD *>(RendererSceneRenderRD::singleton)->sky._create_sky_material_func(static_cast<SkyShaderData *>(p_shader));
}

SkyRD::SkyRD() {
	roughness_layers = GLOBAL_GET("rendering/reflections/sky_reflections/roughness_layers");
	sky_ggx_samples_quality = GLOBAL_GET("rendering/reflections/sky_reflections/ggx_samples");
	sky_use_octmap_array = GLOBAL_GET("rendering/reflections/sky_reflections/texture_array_reflections");
}

void SkyRD::init() {
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();
	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();

	{
		// Start with the directional lights for the sky
		sky_scene_state.max_directional_lights = 4;
		uint32_t directional_light_buffer_size = sky_scene_state.max_directional_lights * sizeof(SkyDirectionalLightData);
		sky_scene_state.directional_lights = memnew_arr(SkyDirectionalLightData, sky_scene_state.max_directional_lights);
		sky_scene_state.last_frame_directional_lights = memnew_arr(SkyDirectionalLightData, sky_scene_state.max_directional_lights);
		memset(sky_scene_state.directional_lights, 0, directional_light_buffer_size);
		memset(sky_scene_state.last_frame_directional_lights, 0, directional_light_buffer_size);
		sky_scene_state.last_frame_directional_light_count = sky_scene_state.max_directional_lights + 1;
		sky_scene_state.directional_light_buffer = RD::get_singleton()->uniform_buffer_create(directional_light_buffer_size);

		String defines = "\n#define MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS " + itos(sky_scene_state.max_directional_lights) + "\n";
		defines += "\n#define SAMPLERS_BINDING_FIRST_INDEX " + itos(SAMPLERS_BINDING_FIRST_INDEX) + "\n";

		// Initialize sky
		Vector<String> sky_modes;
		sky_modes.push_back(""); // Full size
		sky_modes.push_back("\n#define USE_HALF_RES_PASS\n"); // Half Res
		sky_modes.push_back("\n#define USE_QUARTER_RES_PASS\n"); // Quarter res
		sky_modes.push_back("\n#define USE_CUBEMAP_PASS\n"); // Cubemap
		sky_modes.push_back("\n#define USE_CUBEMAP_PASS\n#define USE_HALF_RES_PASS\n"); // Half Res Cubemap
		sky_modes.push_back("\n#define USE_CUBEMAP_PASS\n#define USE_QUARTER_RES_PASS\n"); // Quarter res Cubemap

		sky_modes.push_back("\n#define USE_MULTIVIEW\n"); // Full size multiview
		sky_modes.push_back("\n#define USE_HALF_RES_PASS\n#define USE_MULTIVIEW\n"); // Half Res multiview
		sky_modes.push_back("\n#define USE_QUARTER_RES_PASS\n#define USE_MULTIVIEW\n"); // Quarter res multiview

		sky_shader.shader.initialize(sky_modes, defines);

		if (!RendererCompositorRD::get_singleton()->is_xr_enabled()) {
			sky_shader.shader.set_variant_enabled(SKY_VERSION_BACKGROUND_MULTIVIEW, false);
			sky_shader.shader.set_variant_enabled(SKY_VERSION_HALF_RES_MULTIVIEW, false);
			sky_shader.shader.set_variant_enabled(SKY_VERSION_QUARTER_RES_MULTIVIEW, false);
		}
	}

	{
		sky_sh.shader.initialize({ "", "\n#define SH_REDUCE\n" });
		sky_sh.shader_version = sky_sh.shader.version_create();
		sky_sh.tile_pipeline.create_compute_pipeline(sky_sh.shader.version_get_shader(sky_sh.shader_version, 0));
		sky_sh.reduce_pipeline.create_compute_pipeline(sky_sh.shader.version_get_shader(sky_sh.shader_version, 1));
	}

	// register our shader funds
	material_storage->shader_set_data_request_function(RendererRD::MaterialStorage::SHADER_TYPE_SKY, _create_sky_shader_funcs);
	material_storage->material_set_data_request_function(RendererRD::MaterialStorage::SHADER_TYPE_SKY, _create_sky_material_funcs);

	{
		ShaderCompiler::DefaultIdentifierActions actions;

		actions.renames["COLOR"] = "color";
		actions.renames["ALPHA"] = "alpha";
		actions.renames["EYEDIR"] = "cube_normal";
		actions.renames["POSITION"] = "params.position";
		actions.renames["SKY_COORDS"] = "panorama_coords";
		actions.renames["SCREEN_UV"] = "uv";
		actions.renames["FRAGCOORD"] = "gl_FragCoord";
		actions.renames["TIME"] = "params.time";
		actions.renames["PI"] = String::num(Math::PI);
		actions.renames["TAU"] = String::num(Math::TAU);
		actions.renames["E"] = String::num(Math::E);
		actions.renames["HALF_RES_COLOR"] = "half_res_color";
		actions.renames["QUARTER_RES_COLOR"] = "quarter_res_color";
		actions.renames["RADIANCE"] = "radiance";
		actions.renames["FOG"] = "custom_fog";
		actions.renames["LIGHT0_ENABLED"] = "directional_lights.data[0].enabled";
		actions.renames["LIGHT0_DIRECTION"] = "directional_lights.data[0].direction_energy.xyz";
		actions.renames["LIGHT0_ENERGY"] = "directional_lights.data[0].direction_energy.w";
		actions.renames["LIGHT0_COLOR"] = "directional_lights.data[0].color_size.xyz";
		actions.renames["LIGHT0_SIZE"] = "directional_lights.data[0].color_size.w";
		actions.renames["LIGHT1_ENABLED"] = "directional_lights.data[1].enabled";
		actions.renames["LIGHT1_DIRECTION"] = "directional_lights.data[1].direction_energy.xyz";
		actions.renames["LIGHT1_ENERGY"] = "directional_lights.data[1].direction_energy.w";
		actions.renames["LIGHT1_COLOR"] = "directional_lights.data[1].color_size.xyz";
		actions.renames["LIGHT1_SIZE"] = "directional_lights.data[1].color_size.w";
		actions.renames["LIGHT2_ENABLED"] = "directional_lights.data[2].enabled";
		actions.renames["LIGHT2_DIRECTION"] = "directional_lights.data[2].direction_energy.xyz";
		actions.renames["LIGHT2_ENERGY"] = "directional_lights.data[2].direction_energy.w";
		actions.renames["LIGHT2_COLOR"] = "directional_lights.data[2].color_size.xyz";
		actions.renames["LIGHT2_SIZE"] = "directional_lights.data[2].color_size.w";
		actions.renames["LIGHT3_ENABLED"] = "directional_lights.data[3].enabled";
		actions.renames["LIGHT3_DIRECTION"] = "directional_lights.data[3].direction_energy.xyz";
		actions.renames["LIGHT3_ENERGY"] = "directional_lights.data[3].direction_energy.w";
		actions.renames["LIGHT3_COLOR"] = "directional_lights.data[3].color_size.xyz";
		actions.renames["LIGHT3_SIZE"] = "directional_lights.data[3].color_size.w";
		actions.renames["AT_CUBEMAP_PASS"] = "AT_CUBEMAP_PASS";
		actions.renames["AT_HALF_RES_PASS"] = "AT_HALF_RES_PASS";
		actions.renames["AT_QUARTER_RES_PASS"] = "AT_QUARTER_RES_PASS";
		actions.custom_samplers["RADIANCE"] = "SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP";
		actions.usage_defines["HALF_RES_COLOR"] = "\n#define USES_HALF_RES_COLOR\n";
		actions.usage_defines["QUARTER_RES_COLOR"] = "\n#define USES_QUARTER_RES_COLOR\n";
		actions.render_mode_defines["disable_fog"] = "#define DISABLE_FOG\n";
		actions.render_mode_defines["use_debanding"] = "#define USE_DEBANDING\n";

		actions.base_texture_binding_index = 1;
		actions.texture_layout_set = 1;
		actions.base_uniform_string = "material.";
		actions.base_varying_index = 10;

		actions.default_filter = ShaderLanguage::FILTER_LINEAR_MIPMAP;
		actions.default_repeat = ShaderLanguage::REPEAT_ENABLE;
		actions.global_buffer_array_variable = "global_shader_uniforms.data";

		sky_shader.compiler.initialize(actions);
	}

	{
		// default material and shader for sky shader
		sky_shader.default_shader = material_storage->shader_allocate();
		material_storage->shader_initialize(sky_shader.default_shader);

		material_storage->shader_set_code(sky_shader.default_shader, R"(
// Default sky shader.

shader_type sky;

void sky() {
	COLOR = vec3(0.0);
}
)");

		sky_shader.default_material = material_storage->material_allocate();
		material_storage->material_initialize(sky_shader.default_material);

		material_storage->material_set_shader(sky_shader.default_material, sky_shader.default_shader);

		SkyMaterialData *md = static_cast<SkyMaterialData *>(material_storage->material_get_data(sky_shader.default_material, RendererRD::MaterialStorage::SHADER_TYPE_SKY));
		sky_shader.default_shader_rd = sky_shader.shader.version_get_shader(md->shader_data->version, SKY_VERSION_BACKGROUND);

		sky_scene_state.uniform_buffer = RD::get_singleton()->uniform_buffer_create(sizeof(SkySceneState::UBO));

		_update_scene_uniform_set();
	}

	{
		Vector<RD::Uniform> uniforms;
		{
			RD::Uniform u;
			u.binding = 0;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			RID vfog = texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);
			u.append_id(vfog);
			uniforms.push_back(u);
		}

		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 1, texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK)));
		sky_scene_state.default_fog_uniform_set = RD::get_singleton()->uniform_set_create(uniforms, sky_shader.default_shader_rd, SKY_SET_FOG);
	}

	{
		// Need defaults for using fog with clear color
		sky_scene_state.fog_shader = material_storage->shader_allocate();
		material_storage->shader_initialize(sky_scene_state.fog_shader);

		material_storage->shader_set_code(sky_scene_state.fog_shader, R"(
// Default clear color sky shader.

shader_type sky;

uniform vec4 clear_color;

void sky() {
	COLOR = clear_color.rgb;
}
)");
		sky_scene_state.fog_material = material_storage->material_allocate();
		material_storage->material_initialize(sky_scene_state.fog_material);

		material_storage->material_set_shader(sky_scene_state.fog_material, sky_scene_state.fog_shader);
	}

	{
		Vector<String> hd_modes;
		hd_modes.push_back("");
		sky_half_depth.shader.initialize(hd_modes);
		sky_half_depth.shader_version = sky_half_depth.shader.version_create();
		RID hd_shader_rd = sky_half_depth.shader.version_get_shader(sky_half_depth.shader_version, 0);
		RD::PipelineDepthStencilState ds;
		ds.enable_depth_test = true;
		ds.enable_depth_write = true;
		ds.depth_compare_operator = RD::COMPARE_OP_ALWAYS;
		sky_half_depth.pipeline.setup(hd_shader_rd, RD::RENDER_PRIMITIVE_TRIANGLES, RD::PipelineRasterizationState(), RD::PipelineMultisampleState(), ds, RD::PipelineColorBlendState::create_disabled(0), 0);

		sky_quarter_depth.shader.initialize(hd_modes);
		sky_quarter_depth.shader_version = sky_quarter_depth.shader.version_create();
		RID qd_shader_rd = sky_quarter_depth.shader.version_get_shader(sky_quarter_depth.shader_version, 0);
		sky_quarter_depth.pipeline.setup(qd_shader_rd, RD::RENDER_PRIMITIVE_TRIANGLES, RD::PipelineRasterizationState(), RD::PipelineMultisampleState(), ds, RD::PipelineColorBlendState::create_disabled(0), 0);

		sky_half_resolve.shader.initialize(hd_modes);
		sky_half_resolve.shader_version = sky_half_resolve.shader.version_create();
		RID hr_shader_rd = sky_half_resolve.shader.version_get_shader(sky_half_resolve.shader_version, 0);
		sky_half_resolve.pipeline.setup(hr_shader_rd, RD::RENDER_PRIMITIVE_TRIANGLES, RD::PipelineRasterizationState(), RD::PipelineMultisampleState(), RD::PipelineDepthStencilState(), RD::PipelineColorBlendState::create_disabled(1), 0);
	}
}

RID SkyRD::SkySceneState::get_fog_only_texture_uniform_set(RID p_default_shader_rd, bool p_is_multiview) {
	RID &uniform_set_rid = p_is_multiview ? fog_only_texture_multiview_uniform_set : fog_only_texture_uniform_set;

	if (uniform_set_rid.is_null()) {
		RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();

		Vector<RD::Uniform> uniforms;
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.binding = 0;
			u.append_id(texture_storage->texture_rd_get_default(RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_BLACK));
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.binding = 1;
			u.append_id(texture_storage->texture_rd_get_default(p_is_multiview ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE));
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u.binding = 2;
			u.append_id(texture_storage->texture_rd_get_default(p_is_multiview ? RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE : RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE));
			uniforms.push_back(u);
		}

		uniform_set_rid = RD::get_singleton()->uniform_set_create(uniforms, p_default_shader_rd, SKY_SET_TEXTURES);
	}

	return uniform_set_rid;
}

void SkyRD::set_texture_format(RD::DataFormat p_texture_format) {
	texture_format = p_texture_format;
}

SkyRD::~SkyRD() {
	// cleanup anything created in init...
	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();

	sky_sh.tile_pipeline.free();
	sky_sh.reduce_pipeline.free();
	sky_sh.shader.version_free(sky_sh.shader_version);
	sky_half_depth.pipeline.clear();
	if (sky_half_depth.shader_version.is_valid()) {
		sky_half_depth.shader.version_free(sky_half_depth.shader_version);
	}
	sky_quarter_depth.pipeline.clear();
	if (sky_quarter_depth.shader_version.is_valid()) {
		sky_quarter_depth.shader.version_free(sky_quarter_depth.shader_version);
	}
	sky_half_resolve.pipeline.clear();
	if (sky_half_resolve.shader_version.is_valid()) {
		sky_half_resolve.shader.version_free(sky_half_resolve.shader_version);
	}
	if (sky_sh.partial_buffer.is_valid()) {
		RD::get_singleton()->free_rid(sky_sh.partial_buffer);
	}

	SkyMaterialData *md = static_cast<SkyMaterialData *>(material_storage->material_get_data(sky_shader.default_material, RendererRD::MaterialStorage::SHADER_TYPE_SKY));
	for (PipelineCacheRD &pipeline : md->shader_data->pipelines) {
		pipeline.clear();
	}
	sky_shader.shader.version_free(md->shader_data->version);
	RD::get_singleton()->free_rid(sky_scene_state.directional_light_buffer);
	RD::get_singleton()->free_rid(sky_scene_state.uniform_buffer);
	memdelete_arr(sky_scene_state.directional_lights);
	memdelete_arr(sky_scene_state.last_frame_directional_lights);
	material_storage->shader_free(sky_shader.default_shader);
	material_storage->material_free(sky_shader.default_material);
	material_storage->shader_free(sky_scene_state.fog_shader);
	material_storage->material_free(sky_scene_state.fog_material);

	if (RD::get_singleton()->uniform_set_is_valid(sky_scene_state.default_fog_uniform_set)) {
		RD::get_singleton()->free_rid(sky_scene_state.default_fog_uniform_set);
	}

	if (sky_scene_state.fog_only_texture_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(sky_scene_state.fog_only_texture_uniform_set)) {
		RD::get_singleton()->free_rid(sky_scene_state.fog_only_texture_uniform_set);
	}

	if (sky_scene_state.fog_only_texture_multiview_uniform_set.is_valid() && RD::get_singleton()->uniform_set_is_valid(sky_scene_state.fog_only_texture_multiview_uniform_set)) {
		RD::get_singleton()->free_rid(sky_scene_state.fog_only_texture_multiview_uniform_set);
	}
}

static bool _sky_lights_match(const SkyRD::SkyDirectionalLightData &p_a, const SkyRD::SkyDirectionalLightData &p_b) {
	return p_a.direction[0] == p_b.direction[0] && p_a.direction[1] == p_b.direction[1] && p_a.direction[2] == p_b.direction[2] &&
			p_a.energy == p_b.energy && p_a.color[0] == p_b.color[0] && p_a.color[1] == p_b.color[1] && p_a.color[2] == p_b.color[2] &&
			p_a.enabled == p_b.enabled && p_a.size == p_b.size;
}

void SkyRD::setup_sky(const RenderDataRD *p_render_data, const Size2i p_screen_size) {
	RendererRD::LightStorage *light_storage = RendererRD::LightStorage::get_singleton();
	is_probe_face = p_render_data->reflection_probe.is_valid();
	ERR_FAIL_COND(p_render_data->environment.is_null());

	ERR_FAIL_COND(p_render_data->render_buffers.is_null());

	// make sure we support our view count
	ERR_FAIL_COND(p_render_data->scene_data->view_count == 0);
	ERR_FAIL_COND(p_render_data->scene_data->view_count > RendererSceneRender::MAX_RENDER_VIEWS);

	SkyMaterialData *material_data = _get_sky_material_data(p_render_data->environment);
	ERR_FAIL_NULL(material_data);

	SkyShaderData *shader_data = material_data->shader_data;
	ERR_FAIL_NULL(shader_data);

	material_data->set_as_used();

	Sky *sky = get_sky(RendererSceneRenderRD::get_singleton()->environment_get_sky(p_render_data->environment));
	if (sky) {
		// Save our screen size; our buffers will already have been cleared.
		sky->screen_size.x = p_screen_size.x < 4 ? 4 : p_screen_size.x;
		sky->screen_size.y = p_screen_size.y < 4 ? 4 : p_screen_size.y;

		RSE::SkyMode sky_mode = sky->mode;

		if (sky_mode == RSE::SKY_MODE_AUTOMATIC) {
			bool sun_scatter_enabled = RendererSceneRenderRD::get_singleton()->environment_get_fog_enabled(p_render_data->environment) && RendererSceneRenderRD::get_singleton()->environment_get_fog_sun_scatter(p_render_data->environment) > 0.001;

			if ((shader_data->uses_time || shader_data->uses_position) && sky->radiance_size == Sky::REAL_TIME_SIZE) {
				sky_mode = RSE::SKY_MODE_REALTIME;
			} else if (shader_data->uses_light || sun_scatter_enabled || shader_data->ubo_size > 0) {
				sky_mode = RSE::SKY_MODE_INCREMENTAL;
			} else {
				sky_mode = RSE::SKY_MODE_QUALITY;
			}

			if (sky_mode != sky->internal_mode) {
				sky->internal_mode = sky_mode;
				sky->stats_pending_dirty_reasons |= SIZE_OR_MODE;

				sky->free_radiance();
				sky->reflection.clear_reflection_data();
			}
		} else {
			sky->internal_mode = sky_mode;
		}

		// Trigger updating radiance buffers.
		if (sky->radiance.is_null()) {
			invalidate_sky(sky, RADIANCE_MISSING);
			update_dirty_skys();
		}

		if (shader_data->uses_time && p_render_data->scene_data->time - sky->prev_time > 0.00001) {
			sky->prev_time = p_render_data->scene_data->time;
			sky->mark_reflection_dirty(TIME);
			RenderingServerDefault::redraw_request();
		}

		bool sun_scatter_enabled = RendererSceneRenderRD::get_singleton()->environment_get_fog_enabled(p_render_data->environment) && RendererSceneRenderRD::get_singleton()->environment_get_fog_sun_scatter(p_render_data->environment) > 0.001;
		Basis sky_orientation = RendererSceneRenderRD::get_singleton()->environment_get_sky_orientation(p_render_data->environment);
		if ((shader_data->uses_light || sun_scatter_enabled) && (sky_orientation != sky->prev_orientation)) {
			sky->prev_orientation = sky_orientation;
			sky->reflection.dirty = true;
			RenderingServerDefault::redraw_request();
		}

		if (RendererSceneRenderRD::get_singleton()->environment_get_fog_aerial_perspective(p_render_data->environment) != sky->prev_fog_aerial_perspective) {
			sky->prev_fog_aerial_perspective = RendererSceneRenderRD::get_singleton()->environment_get_fog_aerial_perspective(p_render_data->environment);
			sky->mark_reflection_dirty(FOG);
			RenderingServerDefault::redraw_request();
		}

		if (RendererSceneRenderRD::get_singleton()->environment_get_fog_light_color(p_render_data->environment) != sky->prev_fog_light_color) {
			sky->prev_fog_light_color = RendererSceneRenderRD::get_singleton()->environment_get_fog_light_color(p_render_data->environment);
			sky->mark_reflection_dirty(FOG);
			RenderingServerDefault::redraw_request();
		}

		if (RendererSceneRenderRD::get_singleton()->environment_get_fog_sun_scatter(p_render_data->environment) != sky->prev_fog_sun_scatter) {
			sky->prev_fog_sun_scatter = RendererSceneRenderRD::get_singleton()->environment_get_fog_sun_scatter(p_render_data->environment);
			sky->mark_reflection_dirty(FOG);
			RenderingServerDefault::redraw_request();
		}

		if (RendererSceneRenderRD::get_singleton()->environment_get_fog_enabled(p_render_data->environment) != sky->prev_fog_enabled) {
			sky->prev_fog_enabled = RendererSceneRenderRD::get_singleton()->environment_get_fog_enabled(p_render_data->environment);
			sky->mark_reflection_dirty(FOG);
			RenderingServerDefault::redraw_request();
		}

		if (RendererSceneRenderRD::get_singleton()->environment_get_fog_density(p_render_data->environment) != sky->prev_fog_density) {
			sky->prev_fog_density = RendererSceneRenderRD::get_singleton()->environment_get_fog_density(p_render_data->environment);
			sky->mark_reflection_dirty(FOG);
			RenderingServerDefault::redraw_request();
		}

		if (RendererSceneRenderRD::get_singleton()->environment_get_fog_sky_affect(p_render_data->environment) != sky->prev_fog_sky_affect) {
			sky->prev_fog_sky_affect = RendererSceneRenderRD::get_singleton()->environment_get_fog_sky_affect(p_render_data->environment);
			sky->mark_reflection_dirty(FOG);
			RenderingServerDefault::redraw_request();
		}

		if (RendererSceneRenderRD::get_singleton()->environment_get_fog_light_energy(p_render_data->environment) != sky->prev_fog_light_energy) {
			sky->prev_fog_light_energy = RendererSceneRenderRD::get_singleton()->environment_get_fog_light_energy(p_render_data->environment);
			sky->mark_reflection_dirty(FOG);
			RenderingServerDefault::redraw_request();
		}

		if (material_data != sky->prev_material_data) {
			sky->prev_material_data = material_data;
			sky->mark_reflection_dirty(MATERIAL);
		}

		if (material_data->uniform_set_version != sky->prev_material_version) {
			sky->prev_material_version = material_data->uniform_set_version;
			sky->mark_reflection_dirty(MATERIAL);
		}

		if (!p_render_data->scene_data->cam_transform.origin.is_equal_approx(sky->prev_position) && shader_data->uses_position) {
			sky->prev_position = p_render_data->scene_data->cam_transform.origin;
			sky->mark_reflection_dirty(POSITION);
		}
	}

	bool sun_scatter_enabled = RendererSceneRenderRD::get_singleton()->environment_get_fog_enabled(p_render_data->environment) && RendererSceneRenderRD::get_singleton()->environment_get_fog_sun_scatter(p_render_data->environment) > 0.001;
	sky_scene_state.ubo.directional_light_count = 0;
	for (RID &cloud_shadow_texture : sky_scene_state.cloud_shadow_textures) {
		cloud_shadow_texture = RID();
	}
	if (shader_data->uses_light || sun_scatter_enabled) {
		Basis sky_transform = RendererSceneRenderRD::get_singleton()->environment_get_sky_orientation(p_render_data->environment);
		sky_transform.invert();

		const PagedArray<RID> &lights = *p_render_data->lights;
		// Run through the list of lights in the scene and pick out the Directional Lights.
		// This can't be done in RenderSceneRenderRD::_setup lights because that needs to be called
		// after the depth prepass, but this runs before the depth prepass.
		for (int i = 0; i < (int)lights.size(); i++) {
			if (!light_storage->owns_light_instance(lights[i])) {
				continue;
			}
			RID base = light_storage->light_instance_get_base_light(lights[i]);

			ERR_CONTINUE(base.is_null());

			RSE::LightType type = light_storage->light_get_type(base);
			if (type == RSE::LIGHT_DIRECTIONAL && light_storage->light_directional_get_sky_mode(base) != RSE::LIGHT_DIRECTIONAL_SKY_MODE_LIGHT_ONLY) {
				SkyDirectionalLightData &sky_light_data = sky_scene_state.directional_lights[sky_scene_state.ubo.directional_light_count];
				Transform3D light_transform = light_storage->light_instance_get_base_transform(lights[i]);
				Vector3 world_direction = light_transform.basis.xform(Vector3(0, 0, 1));
				world_direction = sky_transform.xform(world_direction).normalized();

				sky_light_data.direction[0] = world_direction.x;
				sky_light_data.direction[1] = world_direction.y;
				sky_light_data.direction[2] = world_direction.z;

				float sign = light_storage->light_is_negative(base) ? -1 : 1;
				sky_light_data.energy = sign * light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);

				if (RendererSceneRenderRD::get_singleton()->is_using_physical_light_units()) {
					sky_light_data.energy *= light_storage->light_get_param(base, RSE::LIGHT_PARAM_INTENSITY);
				}

				if (p_render_data->camera_attributes.is_valid()) {
					sky_light_data.energy *= RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes);
				}

				Color linear_col = light_storage->light_get_color(base).srgb_to_linear();
				sky_light_data.color[0] = linear_col.r;
				sky_light_data.color[1] = linear_col.g;
				sky_light_data.color[2] = linear_col.b;

				sky_light_data.enabled = true;

				float angular_diameter = light_storage->light_get_param(base, RSE::LIGHT_PARAM_SIZE);
				sky_light_data.size = Math::deg_to_rad(angular_diameter);

				float cloud_shadow_u[4];
				float cloud_shadow_v[4];
				sky_scene_state.cloud_shadow_textures[sky_scene_state.ubo.directional_light_count] = light_storage->light_directional_get_cloud_shadow_texture(base);
				sky_light_data.cloud_shadow[2] = light_storage->light_instance_get_cloud_shadow(lights[i], p_render_data->scene_data->cam_transform, cloud_shadow_u, cloud_shadow_v, &sky_light_data.cloud_shadow[3]);
				sky_light_data.cloud_shadow[0] = cloud_shadow_u[3];
				sky_light_data.cloud_shadow[1] = cloud_shadow_v[3];
				sky_scene_state.ubo.directional_light_count++;
				if (sky_scene_state.ubo.directional_light_count >= sky_scene_state.max_directional_lights) {
					break;
				}
			}
		}
		// Check whether the directional_light_buffer changes.
		bool light_data_dirty = false;
		bool cloud_shadow_dirty = false;

		// Light buffer is dirty if we have fewer or more lights.
		// If we have fewer lights, make sure that old lights are disabled.
		if (sky_scene_state.ubo.directional_light_count != sky_scene_state.last_frame_directional_light_count) {
			light_data_dirty = true;
			for (uint32_t i = sky_scene_state.ubo.directional_light_count; i < sky_scene_state.max_directional_lights; i++) {
				sky_scene_state.directional_lights[i] = {};
				sky_scene_state.directional_lights[i].enabled = false;
				sky_scene_state.last_frame_directional_lights[i] = {};
				sky_scene_state.last_frame_directional_lights[i].enabled = false;
			}
		}

		if (!light_data_dirty) {
			for (uint32_t i = 0; i < sky_scene_state.ubo.directional_light_count; i++) {
				if (!_sky_lights_match(sky_scene_state.directional_lights[i], sky_scene_state.last_frame_directional_lights[i])) {
					light_data_dirty = true;
					break;
				}
				cloud_shadow_dirty = cloud_shadow_dirty || memcmp(sky_scene_state.directional_lights[i].cloud_shadow, sky_scene_state.last_frame_directional_lights[i].cloud_shadow, sizeof(SkyDirectionalLightData::cloud_shadow)) != 0;
			}
		}

		if (sky) {
			uint32_t count = sky_scene_state.ubo.directional_light_count;
			bool sky_lights_changed = count != sky->prev_lights.size();
			for (uint32_t i = 0; i < count && !sky_lights_changed; i++) {
				sky_lights_changed = !_sky_lights_match(sky_scene_state.directional_lights[i], sky->prev_lights[i]);
			}
			if (sky_lights_changed) {
				sky->prev_lights.resize(count);
				for (uint32_t i = 0; i < count; i++) {
					sky->prev_lights[i] = sky_scene_state.directional_lights[i];
				}
				sky->mark_reflection_dirty(LIGHTS);
			}
		}

		if (light_data_dirty || cloud_shadow_dirty) {
			RD::get_singleton()->buffer_update(sky_scene_state.directional_light_buffer, 0, sizeof(SkyDirectionalLightData) * sky_scene_state.max_directional_lights, sky_scene_state.directional_lights);

			SkyDirectionalLightData *temp = sky_scene_state.last_frame_directional_lights;
			sky_scene_state.last_frame_directional_lights = sky_scene_state.directional_lights;
			sky_scene_state.directional_lights = temp;
			sky_scene_state.last_frame_directional_light_count = sky_scene_state.ubo.directional_light_count;
		}
	}
	_update_scene_uniform_set();

	// Setup fog variables.
	sky_scene_state.ubo.volumetric_fog_enabled = false;
	if (p_render_data->render_buffers->has_custom_data(RB_SCOPE_FOG) && !RendererSceneRenderRD::get_singleton()->get_gi_hold()) {
		Ref<RendererRD::Fog::VolumetricFog> fog = p_render_data->render_buffers->get_custom_data(RB_SCOPE_FOG);
		sky_scene_state.ubo.volumetric_fog_enabled = true;

		float fog_end = fog->length;
		if (fog_end > 0.0) {
			sky_scene_state.ubo.volumetric_fog_inv_length = 1.0 / fog_end;
		} else {
			sky_scene_state.ubo.volumetric_fog_inv_length = 1.0;
		}

		float fog_detail_spread = fog->spread; // Reverse lookup.
		if (fog_detail_spread > 0.0) {
			sky_scene_state.ubo.volumetric_fog_detail_spread = 1.0 / fog_detail_spread;
		} else {
			sky_scene_state.ubo.volumetric_fog_detail_spread = 1.0;
		}

		sky_scene_state.fog_uniform_set = fog->sky_uniform_set;
	}

	sky_scene_state.view_count = p_render_data->scene_data->view_count;
	sky_scene_state.cam_transform = p_render_data->scene_data->cam_transform;

	Projection correction_unjittered;
	correction_unjittered.set_depth_correction(p_render_data->scene_data->flip_y, true);
	Projection correction = correction_unjittered;
	correction.add_jitter_offset(p_render_data->scene_data->taa_jitter);

	Projection projection = p_render_data->scene_data->cam_projection;

	float custom_fov = RendererSceneRenderRD::get_singleton()->environment_get_sky_custom_fov(p_render_data->environment);

	if (custom_fov && sky_scene_state.view_count == 1) {
		// With custom fov we don't support stereo...
		float near_plane = projection.get_z_near();
		float far_plane = projection.get_z_far();
		float aspect = projection.get_aspect();

		projection.set_perspective(custom_fov, aspect, near_plane, far_plane);
	}

	sky_scene_state.cam_projection = correction * projection;
	sky_scene_state.cam_projection_unjittered = correction_unjittered * projection;

	// Our info in our UBO is only used if we're rendering stereo.
	for (uint32_t i = 0; i < p_render_data->scene_data->view_count; i++) {
		Projection view_inv_projection = (correction * p_render_data->scene_data->view_projection[i]).inverse();
		if (p_render_data->scene_data->view_count > 1) {
			// Reprojection is used when we need to have things in combined space.
			RendererRD::MaterialStorage::store_camera(sky_scene_state.cam_projection * view_inv_projection, sky_scene_state.ubo.combined_reprojection[i]);
		} else {
			// This is unused so just reset to identity.
			Projection ident;
			RendererRD::MaterialStorage::store_camera(ident, sky_scene_state.ubo.combined_reprojection[i]);
		}

		RendererRD::MaterialStorage::store_camera(view_inv_projection, sky_scene_state.ubo.view_inv_projections[i]);
		sky_scene_state.ubo.view_eye_offsets[i][0] = p_render_data->scene_data->view_eye_offset[i].x;
		sky_scene_state.ubo.view_eye_offsets[i][1] = p_render_data->scene_data->view_eye_offset[i].y;
		sky_scene_state.ubo.view_eye_offsets[i][2] = p_render_data->scene_data->view_eye_offset[i].z;
		sky_scene_state.ubo.view_eye_offsets[i][3] = 0.0;
	}

	sky_scene_state.ubo.z_far = p_render_data->scene_data->view_projection[0].get_z_far(); // Should be the same for all projection.
	sky_scene_state.ubo.fog_enabled = RendererSceneRenderRD::get_singleton()->environment_get_fog_enabled(p_render_data->environment);
	sky_scene_state.ubo.fog_density = RendererSceneRenderRD::get_singleton()->environment_get_fog_density(p_render_data->environment);
	sky_scene_state.ubo.fog_aerial_perspective = RendererSceneRenderRD::get_singleton()->environment_get_aerial_perspective_texture(p_render_data->environment).is_valid() ? 0.0f : RendererSceneRenderRD::get_singleton()->environment_get_fog_aerial_perspective(p_render_data->environment);
	Color fog_color = RendererSceneRenderRD::get_singleton()->environment_get_fog_light_color(p_render_data->environment).srgb_to_linear();
	float fog_energy = RendererSceneRenderRD::get_singleton()->environment_get_fog_light_energy(p_render_data->environment);
	if (RendererSceneRenderRD::get_singleton()->is_using_physical_light_units() && p_render_data->camera_attributes.is_valid()) {
		fog_energy *= RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes);
	}
	sky_scene_state.ubo.fog_light_color[0] = fog_color.r * fog_energy;
	sky_scene_state.ubo.fog_light_color[1] = fog_color.g * fog_energy;
	sky_scene_state.ubo.fog_light_color[2] = fog_color.b * fog_energy;
	sky_scene_state.ubo.fog_sun_scatter = RendererSceneRenderRD::get_singleton()->environment_get_fog_sun_scatter(p_render_data->environment);

	sky_scene_state.ubo.fog_sky_affect = RendererSceneRenderRD::get_singleton()->environment_get_fog_sky_affect(p_render_data->environment);
	sky_scene_state.ubo.volumetric_fog_sky_affect = RendererSceneRenderRD::get_singleton()->environment_get_volumetric_fog_sky_affect(p_render_data->environment);
	sky_scene_state.ubo.fog_use_legacy_blending = RendererSceneRenderRD::get_singleton()->fog_use_legacy_blending_get();
	sky_scene_state.ubo.pad1 = 0;

	if (!sky_scene_state.ubo_initialized || memcmp(&sky_scene_state.ubo, &sky_scene_state.last_ubo, sizeof(SkySceneState::UBO)) != 0) {
		RD::get_singleton()->buffer_update(sky_scene_state.uniform_buffer, 0, sizeof(SkySceneState::UBO), &sky_scene_state.ubo);
		sky_scene_state.last_ubo = sky_scene_state.ubo;
		sky_scene_state.ubo_initialized = true;
	}
}

bool SkyRD::_may_leave_out_sky() const {
	if (PipelineBuildTracker::is_closed()) {
		return true;
	}
	return !is_probe_face && GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/leave_out_unready_sky") && (!sky_was_drawn || RendererSceneRenderRD::get_singleton()->is_covered_by_loading_screen());
}

bool SkyRD::_order_pipeline(SkyShaderData *p_shader_data, SkyVersion p_version, RID p_framebuffer, uint32_t p_render_pass) const {
	if (p_shader_data->programs_pending) {
		return false;
	}
	return p_shader_data->pipelines[p_version].order_render_pipeline(RD::get_singleton()->framebuffer_get_format(p_framebuffer), p_render_pass);
}

void SkyRD::_set_sky_left_out() const {
	RenderingServerDefault::redraw_request();
	if (is_probe_face) {
		RendererSceneRenderRD::get_singleton()->set_probe_has_holes();
		return;
	}
	RendererSceneRenderRD::get_singleton()->set_left_out(RSG::rasterizer->get_frame_number());
}

void SkyRD::update_radiance_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_env, const Vector3 &p_global_pos, double p_time, float p_luminance_multiplier, float p_brightness_multiplier) {
	ERR_FAIL_COND(p_render_buffers.is_null());
	ERR_FAIL_COND(p_env.is_null());

	SkyMaterialData *material_data = _get_sky_material_data(p_env);
	ERR_FAIL_NULL(material_data);

	SkyShaderData *shader_data = material_data->shader_data;
	ERR_FAIL_NULL(shader_data);

	Sky *sky = get_sky(RendererSceneRenderRD::get_singleton()->environment_get_sky(p_env));
	ERR_FAIL_NULL(sky);

	const uint64_t frame = RSG::rasterizer->get_frame_number();
	_publish_if_due(sky, frame);
	if (sky->publish_pending) {
		return;
	}
	_sh_compute_initial(sky);

	RSE::SkyMode sky_mode = sky->internal_mode;
	bool update_single_frame = sky_mode == RSE::SKY_MODE_REALTIME || sky_mode == RSE::SKY_MODE_QUALITY;

	if (sky->processing_layer == 0 && sky_mode == RSE::SKY_MODE_INCREMENTAL) {
		// On the first frame after creating sky, rebuild in single frame
		update_single_frame = true;
		sky_mode = RSE::SKY_MODE_QUALITY;
	}

	int max_processing_layer = sky_use_octmap_array ? sky->reflection.layers.size() : sky->reflection.layers[0].mipmaps.size();

	const bool cycle_can_start = sky->processing_layer >= max_processing_layer || update_single_frame;
	if (sky->update_requested && cycle_can_start) {
		sky->reflection.dirty = true;
	}

	radiance_left_out = false;
	if (sky->reflection.dirty && cycle_can_start && _may_leave_out_sky()) {
		bool ready = _order_pipeline(shader_data, SKY_VERSION_OCTMAP, sky->reflection.layers[0].mipmaps[0].framebuffer);
		if (shader_data->uses_half_res && roughness_layers >= 2) {
			ready &= _order_pipeline(shader_data, SKY_VERSION_OCTMAP_HALF_RES, sky->reflection.layers[0].mipmaps[1].framebuffer);
		}
		if (shader_data->uses_quarter_res && roughness_layers >= 3) {
			ready &= _order_pipeline(shader_data, SKY_VERSION_OCTMAP_QUARTER_RES, sky->reflection.layers[0].mipmaps[2].framebuffer);
		}
		radiance_left_out = !ready;
		if (!ready) {
			_set_sky_left_out();
			return;
		}
	}

	// Update radiance octmap
	if (sky->reflection.dirty && cycle_can_start) {
		sky->update_requested = false;
		sky->forced_dirty = false;
		sky->stats_cycles_started++;
		sky->stats_last_dirty_reasons = sky->stats_pending_dirty_reasons;
		sky->stats_pending_dirty_reasons = 0;

		Projection cm;
		cm.set_perspective(90, 1, 0.01, 10.0);
		Projection correction;
		correction.set_depth_correction(false);
		cm = correction * cm;

		Basis sky_transform = RendererSceneRenderRD::get_singleton()->environment_get_sky_orientation(p_env);
		sky_transform.invert();

		if (shader_data->uses_quarter_res && roughness_layers >= 3) {
			RD::get_singleton()->draw_command_begin_label("Render Sky to Quarter-Resolution Cubemap");
			PipelineCacheRD *pipeline = &shader_data->pipelines[SKY_VERSION_OCTMAP_QUARTER_RES];

			Vector<Color> clear_colors;
			clear_colors.push_back(Color(0.0, 0.0, 0.0));
			RD::DrawListID octmap_draw_list;

			RID texture_uniform_set = sky->get_textures(SKY_TEXTURE_SET_OCTMAP_QUARTER_RES, sky_shader.default_shader_rd, false, p_render_buffers);

			octmap_draw_list = RD::get_singleton()->draw_list_begin(sky->reflection.layers[0].mipmaps[2].framebuffer, RD::DRAW_IGNORE_COLOR_ALL);
			_render_sky(octmap_draw_list, p_time, sky->reflection.layers[0].mipmaps[2].framebuffer, pipeline, material_data->uniform_set, texture_uniform_set, cm, sky_transform, p_global_pos, p_luminance_multiplier, p_brightness_multiplier, sky->uv_border_size);
			RD::get_singleton()->draw_list_end();

			RD::get_singleton()->draw_command_end_label();
		} else if (shader_data->uses_quarter_res && roughness_layers < 3) {
			ERR_PRINT_ED("Cannot use quarter res buffer in sky shader when roughness layers is less than 3. Please increase rendering/reflections/sky_reflections/roughness_layers.");
		}

		if (shader_data->uses_half_res && roughness_layers >= 2) {
			RD::get_singleton()->draw_command_begin_label("Render Sky to Half-Resolution Cubemap");
			PipelineCacheRD *pipeline = &shader_data->pipelines[SKY_VERSION_OCTMAP_HALF_RES];

			Vector<Color> clear_colors;
			clear_colors.push_back(Color(0.0, 0.0, 0.0));

			RD::DrawListID octmap_draw_list;
			RID texture_uniform_set = sky->get_textures(SKY_TEXTURE_SET_OCTMAP_HALF_RES, sky_shader.default_shader_rd, false, p_render_buffers);

			octmap_draw_list = RD::get_singleton()->draw_list_begin(sky->reflection.layers[0].mipmaps[1].framebuffer, RD::DRAW_IGNORE_COLOR_ALL);
			_render_sky(octmap_draw_list, p_time, sky->reflection.layers[0].mipmaps[1].framebuffer, pipeline, material_data->uniform_set, texture_uniform_set, cm, sky_transform, p_global_pos, p_luminance_multiplier, p_brightness_multiplier, sky->uv_border_size);
			RD::get_singleton()->draw_list_end();

			RD::get_singleton()->draw_command_end_label();
		} else if (shader_data->uses_half_res && roughness_layers < 2) {
			ERR_PRINT_ED("Cannot use half res buffer in sky shader when roughness layers is less than 2. Please increase rendering/reflections/sky_reflections/roughness_layers.");
		}

		RD::DrawListID octmap_draw_list;
		PipelineCacheRD *pipeline = &shader_data->pipelines[SKY_VERSION_OCTMAP];

		RD::get_singleton()->draw_command_begin_label("Render Sky Octmap");

		RID texture_uniform_set = sky->get_textures(SKY_TEXTURE_SET_OCTMAP, sky_shader.default_shader_rd, false, p_render_buffers);

		octmap_draw_list = RD::get_singleton()->draw_list_begin(sky->reflection.layers[0].mipmaps[0].framebuffer, RD::DRAW_IGNORE_COLOR_ALL, Vector<Color>(), 1.0f, 0, Rect2(), RDD::BreadcrumbMarker::SKY_PASS);
		_render_sky(octmap_draw_list, p_time, sky->reflection.layers[0].mipmaps[0].framebuffer, pipeline, material_data->uniform_set, texture_uniform_set, cm, sky_transform, p_global_pos, p_luminance_multiplier, p_brightness_multiplier, sky->uv_border_size);
		RD::get_singleton()->draw_list_end();

		RD::get_singleton()->draw_command_end_label();

		sky->tag_layers(0, 1);

		if (sky_mode == RSE::SKY_MODE_REALTIME) {
			sky->reflection.create_reflection_fast_filter(sky_use_octmap_array);
			sky->stats_layers_filtered += static_cast<uint64_t>(MAX(max_processing_layer - 1, 0));
			sky->tag_layers(1, max_processing_layer);
			if (sky_use_octmap_array) {
				sky->reflection.update_reflection_mipmaps(0, sky->reflection.layers.size());
			}
		} else {
			if (update_single_frame) {
				for (int i = 1; i < max_processing_layer; i++) {
					sky->reflection.create_reflection_importance_sample(sky_use_octmap_array, i, sky_ggx_samples_quality);
					sky->stats_layers_filtered++;
					sky->tag_layers(i, i + 1);
				}
				if (sky_use_octmap_array) {
					sky->reflection.update_reflection_mipmaps(0, sky->reflection.layers.size());
				}
			} else {
				if (sky_use_octmap_array) {
					// Multi-Frame so just update the first array level
					sky->reflection.update_reflection_mipmaps(0, 1);
				}
			}
			sky->processing_layer = update_single_frame ? max_processing_layer : 1;
		}
		sky->working_baked_exposure = RendererSceneRenderRD::get_singleton()->is_using_physical_light_units() ? p_brightness_multiplier : p_luminance_multiplier;
		if (update_single_frame || sky->processing_layer >= max_processing_layer) {
			sky->stats_cycles_completed++;
			sky->finish_cycle(frame);
			_sh_after_cycle(sky);
		}
		sky->reflection.dirty = false;
		sky->cycle_running = sky->internal_mode == RSE::SKY_MODE_INCREMENTAL && sky->processing_layer < max_processing_layer;

	} else {
		if (sky_mode == RSE::SKY_MODE_INCREMENTAL && sky->processing_layer < max_processing_layer) {
			sky->reflection.create_reflection_importance_sample(sky_use_octmap_array, sky->processing_layer, sky_ggx_samples_quality);

			if (sky_use_octmap_array) {
				sky->reflection.update_reflection_mipmaps(sky->processing_layer, sky->processing_layer + 1);
			}

			sky->tag_layers(sky->processing_layer, sky->processing_layer + 1);
			sky->processing_layer++;
			sky->stats_layers_filtered++;
			if (sky->processing_layer >= max_processing_layer) {
				sky->stats_cycles_completed++;
				sky->cycle_running = false;
				sky->finish_cycle(frame);
				_sh_after_cycle(sky);
			}
		}
	}
}

void SkyRD::update_res_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RID p_env, double p_time, float p_luminance_multiplier, float p_brightness_multiplier, bool p_depth_current) {
	ERR_FAIL_COND(p_render_buffers.is_null());
	ERR_FAIL_COND(p_env.is_null());

	RSE::EnvironmentBG background = RendererSceneRenderRD::get_singleton()->environment_get_background(p_env);
	SkyMaterialData *material_data = (background == RSE::ENV_BG_CLEAR_COLOR || background == RSE::ENV_BG_COLOR) ? _get_flat_color_sky_material_data(p_env) : _get_sky_material_data(p_env);
	ERR_FAIL_NULL(material_data);

	SkyShaderData *shader_data = material_data->shader_data;
	ERR_FAIL_NULL(shader_data);

	res_buffers_left_out = false;
	if (!shader_data->uses_quarter_res && !shader_data->uses_half_res) {
		return;
	}

	Sky *sky = get_sky(RendererSceneRenderRD::get_singleton()->environment_get_sky(p_env));
	ERR_FAIL_NULL(sky);

	material_data->set_as_used();

	const bool is_multiview = sky_scene_state.view_count > 1;
	const bool can_depth_cull = p_depth_current && !is_multiview && p_render_buffers->has_depth_texture() && p_render_buffers->get_msaa_3d() == RSE::VIEWPORT_MSAA_DISABLED;

	if (_may_leave_out_sky()) {
		const uint32_t usage = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;
		if (shader_data->uses_quarter_res) {
			Size2i quarter_size = sky->screen_size / 4;
			RID texture = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_QUARTER_TEXTURE, texture_format, usage, RD::TEXTURE_SAMPLES_1, quarter_size);
			RID fb;
			if (can_depth_cull && quarter_size.x > 0 && quarter_size.y > 0) {
				RID quarter_depth = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_QUARTER_DEPTH, RD::DATA_FORMAT_D32_SFLOAT, RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, RD::TEXTURE_SAMPLES_1, quarter_size);
				fb = FramebufferCacheRD::get_singleton()->get_cache(texture, quarter_depth);
				res_buffers_left_out |= !sky_quarter_depth.pipeline.order_render_pipeline(RD::get_singleton()->framebuffer_get_format(FramebufferCacheRD::get_singleton()->get_cache(quarter_depth)));
			} else {
				fb = FramebufferCacheRD::get_singleton()->get_cache_multiview(sky_scene_state.view_count, texture);
			}
			res_buffers_left_out |= !_order_pipeline(shader_data, is_multiview ? SKY_VERSION_QUARTER_RES_MULTIVIEW : SKY_VERSION_QUARTER_RES, fb);
		}
		if (shader_data->uses_half_res) {
			RID texture = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_HALF_TEXTURE, texture_format, usage | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT, RD::TEXTURE_SAMPLES_1, sky->screen_size / 2);
			const Size2i half_size = sky->screen_size / 2;
			const bool signed_float_format = texture_format == RD::DATA_FORMAT_R16G16B16A16_SFLOAT || texture_format == RD::DATA_FORMAT_R32G32B32A32_SFLOAT;
			RID fb;
			if (can_depth_cull && signed_float_format && half_size.x > 0 && half_size.y > 0) {
				const Size2i tile_size((half_size.x + 3) / 4, (half_size.y + 3) / 4);
				RID tile_depth = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_HALF_DEPTH, RD::DATA_FORMAT_D32_SFLOAT, RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT, RD::TEXTURE_SAMPLES_1, tile_size);
				RID tile_texture = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_HALF_TILE, texture_format, usage, RD::TEXTURE_SAMPLES_1, tile_size);
				fb = FramebufferCacheRD::get_singleton()->get_cache(tile_texture, tile_depth);
				res_buffers_left_out |= !sky_half_depth.pipeline.order_render_pipeline(RD::get_singleton()->framebuffer_get_format(FramebufferCacheRD::get_singleton()->get_cache(tile_depth)));
				res_buffers_left_out |= !sky_half_resolve.pipeline.order_render_pipeline(RD::get_singleton()->framebuffer_get_format(FramebufferCacheRD::get_singleton()->get_cache(texture)));
			} else {
				fb = FramebufferCacheRD::get_singleton()->get_cache_multiview(sky_scene_state.view_count, texture);
			}
			res_buffers_left_out |= !_order_pipeline(shader_data, is_multiview ? SKY_VERSION_HALF_RES_MULTIVIEW : SKY_VERSION_HALF_RES, fb);
		}
		if (res_buffers_left_out) {
			_set_sky_left_out();
			return;
		}
	}

	RENDER_TIMESTAMP("Setup Sky Resolution Buffers");
	RD::get_singleton()->draw_command_begin_label("Setup Sky Resolution Buffers");

	Basis sky_transform = RendererSceneRenderRD::get_singleton()->environment_get_sky_orientation(p_env);
	sky_transform.invert();

	// Camera
	Projection projection = sky_scene_state.cam_projection;
	sky_transform = sky_transform * sky_scene_state.cam_transform.basis;

	if (shader_data->uses_quarter_res) {
		PipelineCacheRD *pipeline = &shader_data->pipelines[is_multiview ? SKY_VERSION_QUARTER_RES_MULTIVIEW : SKY_VERSION_QUARTER_RES];

		// Grab texture and framebuffer from cache, create if needed...
		uint32_t usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;
		Size2i quarter_size = sky->screen_size / 4;
		RID texture = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_QUARTER_TEXTURE, texture_format, usage_bits, RD::TEXTURE_SAMPLES_1, quarter_size);
		RID texture_uniform_set = sky->get_textures(SKY_TEXTURE_SET_QUARTER_RES, sky_shader.get_default_shader_rd(is_multiview), is_multiview, p_render_buffers);

		if (can_depth_cull && quarter_size.x > 0 && quarter_size.y > 0) {
			RID quarter_depth = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_QUARTER_DEPTH, RD::DATA_FORMAT_D32_SFLOAT, RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, RD::TEXTURE_SAMPLES_1, quarter_size);
			RID nearest = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			RID src_depth = p_render_buffers->get_depth_texture(0);

			RID qdepth_fb = FramebufferCacheRD::get_singleton()->get_cache(quarter_depth);
			RID qd_shader_rd = sky_quarter_depth.shader.version_get_shader(sky_quarter_depth.shader_version, 0);
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest, src_depth }));
			RID qd_set = UniformSetCacheRD::get_singleton()->get_cache(qd_shader_rd, 0, u_depth);
			RD::FramebufferFormatID qdepth_fb_fmt = RD::get_singleton()->framebuffer_get_format(qdepth_fb);
			RD::DrawListID qd_dl = RD::get_singleton()->draw_list_begin(qdepth_fb, RD::DRAW_IGNORE_ALL);
			RD::get_singleton()->draw_list_bind_render_pipeline(qd_dl, sky_quarter_depth.pipeline.get_render_pipeline(RD::INVALID_ID, qdepth_fb_fmt));
			RD::get_singleton()->draw_list_bind_uniform_set(qd_dl, qd_set, 0);
			RD::get_singleton()->draw_list_draw(qd_dl, false, 1u, 3u);
			RD::get_singleton()->draw_list_end();

			RID framebuffer = FramebufferCacheRD::get_singleton()->get_cache(texture, quarter_depth);
			RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(framebuffer, RD::DRAW_CLEAR_COLOR_0, Vector<Color>({ Color(0.0f, 0.0f, 0.0f, 0.0f) }));
			_render_sky(draw_list, p_time, framebuffer, pipeline, material_data->uniform_set, texture_uniform_set, projection, sky_transform, sky_scene_state.cam_transform.origin, p_luminance_multiplier, p_brightness_multiplier, sky->uv_border_size);
			RD::get_singleton()->draw_list_end();
		} else {
			RID framebuffer = FramebufferCacheRD::get_singleton()->get_cache_multiview(sky_scene_state.view_count, texture);
			RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(framebuffer, RD::DRAW_IGNORE_COLOR_ALL);
			_render_sky(draw_list, p_time, framebuffer, pipeline, material_data->uniform_set, texture_uniform_set, projection, sky_transform, sky_scene_state.cam_transform.origin, p_luminance_multiplier, p_brightness_multiplier, sky->uv_border_size);
			RD::get_singleton()->draw_list_end();
		}
	}

	if (shader_data->uses_half_res) {
		PipelineCacheRD *pipeline = &shader_data->pipelines[is_multiview ? SKY_VERSION_HALF_RES_MULTIVIEW : SKY_VERSION_HALF_RES];

		const bool signed_float_format = (texture_format == RD::DATA_FORMAT_R16G16B16A16_SFLOAT || texture_format == RD::DATA_FORMAT_R32G32B32A32_SFLOAT);
		uint32_t usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
		Size2i half_size = sky->screen_size / 2;
		RID texture = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_HALF_TEXTURE, texture_format, usage_bits, RD::TEXTURE_SAMPLES_1, half_size);
		RID texture_uniform_set = sky->get_textures(SKY_TEXTURE_SET_HALF_RES, sky_shader.get_default_shader_rd(is_multiview), is_multiview, p_render_buffers);

		if (p_depth_current && signed_float_format && !is_multiview && p_render_buffers->has_depth_texture() && p_render_buffers->get_msaa_3d() == RSE::VIEWPORT_MSAA_DISABLED && half_size.x > 0 && half_size.y > 0) {
			Size2i tile_size((half_size.x + 3) / 4, (half_size.y + 3) / 4);
			RID tile_depth = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_HALF_DEPTH, RD::DATA_FORMAT_D32_SFLOAT, RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT, RD::TEXTURE_SAMPLES_1, tile_size);
			RID tile_texture = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_HALF_TILE, texture_format, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT, RD::TEXTURE_SAMPLES_1, tile_size);
			RID history_texture = p_render_buffers->create_texture(RB_SCOPE_SKY, RB_HALF_HISTORY, texture_format, RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT, RD::TEXTURE_SAMPLES_1, half_size);

			RID nearest = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			RID linear = RendererRD::MaterialStorage::get_singleton()->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
			RID src_depth = p_render_buffers->get_depth_texture(0);

			RID depth_fb = FramebufferCacheRD::get_singleton()->get_cache(tile_depth);
			RID hd_shader_rd = sky_half_depth.shader.version_get_shader(sky_half_depth.shader_version, 0);
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest, src_depth }));
			RID hd_set = UniformSetCacheRD::get_singleton()->get_cache(hd_shader_rd, 0, u_depth);
			RD::FramebufferFormatID depth_fb_fmt = RD::get_singleton()->framebuffer_get_format(depth_fb);
			RD::DrawListID hd_dl = RD::get_singleton()->draw_list_begin(depth_fb, RD::DRAW_IGNORE_ALL);
			RD::get_singleton()->draw_list_bind_render_pipeline(hd_dl, sky_half_depth.pipeline.get_render_pipeline(RD::INVALID_ID, depth_fb_fmt));
			RD::get_singleton()->draw_list_bind_uniform_set(hd_dl, hd_set, 0);
			RD::get_singleton()->draw_list_draw(hd_dl, false, 1u, 3u);
			RD::get_singleton()->draw_list_end();

			Vector3 cur_dir0_dir;
			Vector3 cur_dir0_color;
			float cur_dir0_energy = 0.0f;
			if (sky_scene_state.ubo.directional_light_count > 0 && sky_scene_state.last_frame_directional_lights) {
				const SkyDirectionalLightData &dl0 = sky_scene_state.last_frame_directional_lights[0];
				cur_dir0_dir = Vector3(dl0.direction[0], dl0.direction[1], dl0.direction[2]);
				cur_dir0_color = Vector3(dl0.color[0], dl0.color[1], dl0.color[2]);
				cur_dir0_energy = dl0.energy;
			}
			const RenderSceneBuffersRD *temporal_key = p_render_buffers.ptr();
			if (!half_res_temporal_states.has(temporal_key) && half_res_temporal_states.size() >= MAX_HALF_RES_TEMPORAL_STATES) {
				half_res_temporal_states.clear();
			}
			HalfResTemporalState &half_res_temporal = half_res_temporal_states[temporal_key];
			bool light_stable = (half_res_temporal.prev_dir_light_count == sky_scene_state.ubo.directional_light_count) &&
					(cur_dir0_dir - half_res_temporal.prev_dir0_dir).length_squared() < 0.0004f &&
					(cur_dir0_color - half_res_temporal.prev_dir0_color).length_squared() < 0.0025f &&
					Math::abs(cur_dir0_energy - half_res_temporal.prev_dir0_energy) <= MAX(0.05f, 0.05f * Math::abs(half_res_temporal.prev_dir0_energy));
			bool temporal_valid = history_texture.is_valid() &&
					light_stable &&
					half_res_temporal.prev_rb == p_render_buffers.ptr() &&
					half_res_temporal.prev_env == p_env &&
					half_res_temporal.prev_history == history_texture &&
					half_res_temporal.prev_material_uniform_set == material_data->uniform_set &&
					half_res_temporal.prev_size == half_size &&
					Math::abs(p_time - half_res_temporal.prev_time) < 1.0 &&
					half_res_temporal.prev_luminance_multiplier > 1e-6f &&
					(sky_scene_state.cam_transform.origin - half_res_temporal.prev_origin).length_squared() < 100.0f;

			static constexpr uint8_t bayer_xy[16][2] = {
				{ 0, 0 }, { 2, 2 }, { 2, 0 }, { 0, 2 },
				{ 1, 1 }, { 3, 3 }, { 3, 1 }, { 1, 3 },
				{ 1, 0 }, { 3, 2 }, { 3, 0 }, { 1, 2 },
				{ 0, 1 }, { 2, 3 }, { 2, 1 }, { 0, 3 }
			};
			uint32_t slot = half_res_temporal.frame_index & 15u;
			uint32_t tx = bayer_xy[slot][0];
			uint32_t ty = bayer_xy[slot][1];

			Projection half_proj = sky_scene_state.cam_projection_unjittered;
			Projection tile_proj = half_proj;
			float sx = (4.0f * float(tile_size.x)) / float(half_size.x);
			float sy = (4.0f * float(tile_size.y)) / float(half_size.y);
			float bx = (2.0f * (float(tx) + 0.5f) - 4.0f) / float(half_size.x) + (sx - 1.0f);
			float by = (2.0f * (float(ty) + 0.5f) - 4.0f) / float(half_size.y) + (sy - 1.0f);
			tile_proj.columns[2][0] = (half_proj.columns[2][0] + bx) / sx;
			tile_proj.columns[0][0] = half_proj.columns[0][0] / sx;
			tile_proj.columns[2][1] = (half_proj.columns[2][1] + by) / sy;
			tile_proj.columns[1][1] = half_proj.columns[1][1] / sy;

			RID tile_fb = FramebufferCacheRD::get_singleton()->get_cache(tile_texture, tile_depth);
			RD::DrawListID tile_dl = RD::get_singleton()->draw_list_begin(tile_fb, RD::DRAW_CLEAR_COLOR_0, Vector<Color>({ Color(0.0f, 0.0f, 0.0f, -1.0f) }));
			_render_sky(tile_dl, p_time, tile_fb, pipeline, material_data->uniform_set, texture_uniform_set, tile_proj, sky_transform, sky_scene_state.cam_transform.origin, p_luminance_multiplier, p_brightness_multiplier, sky->uv_border_size);
			RD::get_singleton()->draw_list_end();

			SkyHalfResolvePushConstant rpc;
			memset(&rpc, 0, sizeof(rpc));
			Basis rel_rot = temporal_valid ? (half_res_temporal.prev_orientation.inverse() * sky_transform) : Basis();
			store_transform_3x3(rel_rot, rpc.rel_rot);
			rpc.cur_proj[0] = half_proj.columns[2][0];
			rpc.cur_proj[1] = half_proj.columns[0][0];
			rpc.cur_proj[2] = half_proj.columns[2][1];
			rpc.cur_proj[3] = half_proj.columns[1][1];
			rpc.prev_proj[0] = half_res_temporal.prev_projection.columns[2][0];
			rpc.prev_proj[1] = half_res_temporal.prev_projection.columns[0][0];
			rpc.prev_proj[2] = half_res_temporal.prev_projection.columns[2][1];
			rpc.prev_proj[3] = half_res_temporal.prev_projection.columns[1][1];
			rpc.inv_half_size[0] = 1.0f / float(half_size.x);
			rpc.inv_half_size[1] = 1.0f / float(half_size.y);
			rpc.inv_tile_size[0] = 1.0f / float(tile_size.x);
			rpc.inv_tile_size[1] = 1.0f / float(tile_size.y);
			rpc.flags = (temporal_valid ? 1u : 0u) | (tx << 1u) | (ty << 3u);
			rpc.lum_ratio = temporal_valid ? (p_luminance_multiplier / half_res_temporal.prev_luminance_multiplier) : 1.0f;

			RID resolve_fb = FramebufferCacheRD::get_singleton()->get_cache(texture);
			RID hr_shader_rd = sky_half_resolve.shader.version_get_shader(sky_half_resolve.shader_version, 0);
			RD::Uniform u_tile(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ linear, tile_texture }));
			RD::Uniform u_hist(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear, history_texture }));
			RD::Uniform u_sdep(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest, src_depth }));
			RD::Uniform u_tdep(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ nearest, tile_depth }));
			RID hr_set = UniformSetCacheRD::get_singleton()->get_cache(hr_shader_rd, 0, u_tile, u_hist, u_sdep, u_tdep);
			RD::FramebufferFormatID res_fb_fmt = RD::get_singleton()->framebuffer_get_format(resolve_fb);
			RD::DrawListID res_dl = RD::get_singleton()->draw_list_begin(resolve_fb, RD::DRAW_IGNORE_COLOR_ALL);
			RD::get_singleton()->draw_list_bind_render_pipeline(res_dl, sky_half_resolve.pipeline.get_render_pipeline(RD::INVALID_ID, res_fb_fmt));
			RD::get_singleton()->draw_list_bind_uniform_set(res_dl, hr_set, 0);
			RD::get_singleton()->draw_list_set_push_constant(res_dl, &rpc, sizeof(rpc));
			RD::get_singleton()->draw_list_draw(res_dl, false, 1u, 3u);
			RD::get_singleton()->draw_list_end();

			RD::get_singleton()->texture_copy(texture, history_texture, Vector3(), Vector3(), Vector3(half_size.x, half_size.y, 1), 0, 0, 0, 0);
			half_res_temporal.prev_rb = p_render_buffers.ptr();
			half_res_temporal.prev_env = p_env;
			half_res_temporal.prev_history = history_texture;
			half_res_temporal.prev_material_uniform_set = material_data->uniform_set;
			half_res_temporal.prev_size = half_size;
			half_res_temporal.prev_orientation = sky_transform;
			half_res_temporal.prev_projection = half_proj;
			half_res_temporal.prev_origin = sky_scene_state.cam_transform.origin;
			half_res_temporal.prev_time = p_time;
			half_res_temporal.prev_luminance_multiplier = p_luminance_multiplier;
			half_res_temporal.prev_dir_light_count = sky_scene_state.ubo.directional_light_count;
			half_res_temporal.prev_dir0_dir = cur_dir0_dir;
			half_res_temporal.prev_dir0_color = cur_dir0_color;
			half_res_temporal.prev_dir0_energy = cur_dir0_energy;
			half_res_temporal.frame_index++;
		} else {
			RID framebuffer = FramebufferCacheRD::get_singleton()->get_cache_multiview(sky_scene_state.view_count, texture);
			RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(framebuffer, RD::DRAW_IGNORE_COLOR_ALL);
			_render_sky(draw_list, p_time, framebuffer, pipeline, material_data->uniform_set, texture_uniform_set, projection, sky_transform, sky_scene_state.cam_transform.origin, p_luminance_multiplier, p_brightness_multiplier, sky->uv_border_size);
			RD::get_singleton()->draw_list_end();
		}
	}

	RD::get_singleton()->draw_command_end_label(); // Setup Sky resolution buffers
}

void SkyRD::draw_sky(RD::DrawListID p_draw_list, Ref<RenderSceneBuffersRD> p_render_buffers, RID p_env, RID p_fb, double p_time, float p_luminance_multiplier, float p_brightness_multiplier, RID p_water_fog_mask) {
	ERR_FAIL_COND(p_render_buffers.is_null());
	ERR_FAIL_COND(p_env.is_null());

	Sky *sky = get_sky(RendererSceneRenderRD::get_singleton()->environment_get_sky(p_env));

	RSE::EnvironmentBG background = RendererSceneRenderRD::get_singleton()->environment_get_background(p_env);
	SkyMaterialData *material_data = (background == RSE::ENV_BG_CLEAR_COLOR || background == RSE::ENV_BG_COLOR) ? _get_flat_color_sky_material_data(p_env) : _get_sky_material_data(p_env);
	ERR_FAIL_NULL(material_data);

	SkyShaderData *shader_data = material_data->shader_data;
	ERR_FAIL_NULL(shader_data);

	material_data->set_as_used();

	Basis sky_transform = RendererSceneRenderRD::get_singleton()->environment_get_sky_orientation(p_env);
	sky_transform.invert();

	// Camera
	Projection projection = sky_scene_state.cam_projection;

	sky_transform = sky_transform * sky_scene_state.cam_transform.basis;

	bool is_multiview = sky_scene_state.view_count > 1;

	const SkyVersion version = is_multiview ? SKY_VERSION_BACKGROUND_MULTIVIEW : SKY_VERSION_BACKGROUND;
	if (_may_leave_out_sky()) {
		const bool ready = _order_pipeline(shader_data, version, p_fb, RD::get_singleton()->draw_list_get_current_pass());
		if (!ready || res_buffers_left_out) {
			_set_sky_left_out();
			return;
		}
	}
	sky_was_drawn |= background == RSE::ENV_BG_SKY && !radiance_left_out && !is_probe_face;

	PipelineCacheRD *pipeline = &shader_data->pipelines[version];

	RID default_shader_rd = sky_shader.get_default_shader_rd(is_multiview);

	RID texture_uniform_set;
	float border_size = 0.0;
	if (sky) {
		texture_uniform_set = sky->get_textures(SKY_TEXTURE_SET_BACKGROUND, default_shader_rd, is_multiview, p_render_buffers);
		border_size = sky->uv_border_size;
	} else {
		texture_uniform_set = sky_scene_state.get_fog_only_texture_uniform_set(default_shader_rd, is_multiview);
	}

	RID fog_override;
	if (p_water_fog_mask.is_valid() && RD::get_singleton()->texture_is_valid(p_water_fog_mask)) {
		RID volume = TextureStorage::get_singleton()->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);
		if (p_render_buffers->has_custom_data(RB_SCOPE_FOG) && !RendererSceneRenderRD::get_singleton()->get_gi_hold()) {
			Ref<Fog::VolumetricFog> fog = p_render_buffers->get_custom_data(RB_SCOPE_FOG);
			if (fog.is_valid()) {
				volume = fog->fog_map;
			}
		}
		RD::Uniform u_volume(RD::UNIFORM_TYPE_TEXTURE, 0, volume);
		RD::Uniform u_mask(RD::UNIFORM_TYPE_TEXTURE, 1, p_water_fog_mask);
		fog_override = UniformSetCacheRD::get_singleton()->get_cache(default_shader_rd, SKY_SET_FOG, u_volume, u_mask);
	}

	_render_sky(p_draw_list, p_time, p_fb, pipeline, material_data->uniform_set, texture_uniform_set, projection, sky_transform, sky_scene_state.cam_transform.origin, p_luminance_multiplier, p_brightness_multiplier, border_size, fog_override);
}

void SkyRD::invalidate_sky(Sky *p_sky, uint32_t p_reasons) {
	p_sky->stats_pending_dirty_reasons |= p_reasons;
	if (p_reasons & (RADIANCE_MISSING | SIZE_OR_MODE)) {
		p_sky->force_cycle = true;
	}
	if (!p_sky->dirty) {
		p_sky->dirty = true;
		p_sky->dirty_list = dirty_sky_list;
		dirty_sky_list = p_sky;
	}
}

void SkyRD::_create_radiance_textures(Sky *p_sky, RD::TextureFormat p_format) {
	const bool use_working = p_sky->uses_working_radiance();
	const bool starts_black = GLOBAL_GET_CACHED(bool, "rendering/limits/forward_renderer/leave_out_unready_sky");
	if (use_working || starts_black) {
		p_format.usage_bits |= RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	}
	p_sky->radiance = RD::get_singleton()->texture_create(p_format, RD::TextureView());
	if (starts_black) {
		RD::get_singleton()->texture_clear(p_sky->radiance, Color(0, 0, 0, 0), 0, p_format.mipmaps, 0, p_format.array_layers);
	}
	if (use_working) {
		p_format.usage_bits &= ~RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
		p_format.usage_bits |= RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
		p_sky->working_radiance = RD::get_singleton()->texture_create(p_format, RD::TextureView());
		RD::get_singleton()->set_resource_name(p_sky->working_radiance, "Sky Working Radiance");
	}
}

void SkyRD::publish_completed_cycles() {
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	for (const RID &rid : sky_owner.get_owned_list()) {
		Sky *sky = sky_owner.get_or_null(rid);
		if (sky) {
			_publish_if_due(sky, frame);
		}
	}
}

bool SkyRD::_publish_if_due(Sky *p_sky, uint64_t p_frame) {
	if (!p_sky->publish_if_due(p_frame)) {
		return false;
	}
	_sh_after_publication(p_sky);
	return true;
}

void SkyRD::_sh_create_buffers(Sky *p_sky) {
	if (!p_sky->sh_enabled || p_sky->radiance.is_null()) {
		return;
	}

	Vector<uint8_t> zeros;
	zeros.resize_initialized(SH_BUFFER_SIZE);
	if (p_sky->sh_buffer.is_null()) {
		p_sky->sh_buffer = RD::get_singleton()->storage_buffer_create(SH_BUFFER_SIZE, zeros);
		RD::get_singleton()->set_resource_name(p_sky->sh_buffer, "Sky SH");
	}
	if (p_sky->working_radiance.is_valid() && p_sky->working_sh_buffer.is_null()) {
		p_sky->working_sh_buffer = RD::get_singleton()->storage_buffer_create(SH_BUFFER_SIZE, zeros);
		RD::get_singleton()->set_resource_name(p_sky->working_sh_buffer, "Sky Working SH");
	}
}

bool SkyRD::_sh_get_source(Sky *p_sky, bool p_working, SHSource &r_source) const {
	const LocalVector<ReflectionData::Layer> &layers = p_sky->reflection.layers;
	if (layers.is_empty()) {
		return false;
	}

	if (sky_use_octmap_array) {
		const LocalVector<ReflectionData::Layer::Mipmap> &mips = layers[0].mipmaps;
		ERR_FAIL_COND_V(mips.is_empty(), false);
		uint32_t lod = 0;
		while (lod + 1 < mips.size() && uint32_t(mips[lod].size.x) > SH_SOURCE_MAX_SIZE) {
			lod++;
		}
		r_source.size = mips[lod].size;
		if (p_working && p_sky->working_radiance.is_valid()) {
			r_source.texture = mips[lod].view;
			r_source.lod = 0;
		} else {
			r_source.texture = p_sky->radiance_first_layer_slice;
			r_source.lod = lod;
		}
		return r_source.texture.is_valid();
	}

	const LocalVector<ReflectionData::DownsampleLayer::Mipmap> &mips = p_sky->reflection.downsampled_layer.mipmaps;
	if (mips.is_empty() || layers[0].mipmaps.size() < 2) {
		return false;
	}
	uint32_t lod = 0;
	while (lod + 1 < mips.size() && uint32_t(mips[lod].size.x) > SH_SOURCE_MAX_SIZE) {
		lod++;
	}
	r_source.texture = p_sky->reflection.downsampled_radiance_octmap;
	r_source.lod = lod;
	r_source.size = mips[lod].size;
	return r_source.texture.is_valid();
}

bool SkyRD::_sh_dispatch(Sky *p_sky, RID p_dest, uint64_t p_generation, bool p_working) {
	ERR_FAIL_COND_V(p_dest.is_null(), false);

	SHSource source;
	if (!_sh_get_source(p_sky, p_working, source)) {
		return false;
	}

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(uniform_set_cache, false);
	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();
	ERR_FAIL_NULL_V(material_storage, false);

	const uint32_t size = uint32_t(source.size.x);
	const uint32_t origin = MIN(uint32_t(Math::ceil(p_sky->uv_border_size * float(size) - 0.5f)), size / 2);
	const uint32_t extent = size - origin * 2;
	const uint32_t groups_x = Math::division_round_up(extent, SH_TILE_WIDTH);
	const uint32_t groups_y = Math::division_round_up(extent, SH_TILE_HEIGHT);
	ERR_FAIL_COND_V(groups_x * groups_y > SH_PARTIAL_MAX_GROUPS, false);

	if (sky_sh.partial_buffer.is_null()) {
		sky_sh.partial_buffer = RD::get_singleton()->storage_buffer_create(SH_PARTIAL_MAX_GROUPS * SH_PARTIAL_STRIDE * sizeof(float));
		RD::get_singleton()->set_resource_name(sky_sh.partial_buffer, "Sky SH Partial Sums");
	}

	RID sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, sampler, source.texture);
	RD::Uniform u_partials(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, sky_sh.partial_buffer);
	RD::Uniform u_dest(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, p_dest);

	SkySHPushConstant push_constant = {};
	push_constant.border_size = 1.0f - p_sky->uv_border_size * 2.0f;
	push_constant.size = size;
	push_constant.lod = source.lod;
	push_constant.origin = origin;
	push_constant.extent = extent;
	push_constant.group_count = groups_x * groups_y;
	push_constant.generation_low = uint32_t(p_generation & 0xFFFFFFFFu);
	push_constant.generation_high = uint32_t(p_generation >> 32);

	RID tile_shader = sky_sh.shader.version_get_shader(sky_sh.shader_version, 0);
	RID reduce_shader = sky_sh.shader.version_get_shader(sky_sh.shader_version, 1);
	ERR_FAIL_COND_V(tile_shader.is_null() || reduce_shader.is_null(), false);

	RENDER_TIMESTAMP("> Sky SH");
	RD::get_singleton()->draw_command_begin_label("Sky SH");

	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, sky_sh.tile_pipeline.get_rid());
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(tile_shader, 0, u_source), 0);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(tile_shader, 1, u_partials), 1);
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(SkySHPushConstant));
	RD::get_singleton()->compute_list_dispatch(compute_list, groups_x, groups_y, 1);
	RD::get_singleton()->compute_list_end();
	compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, sky_sh.reduce_pipeline.get_rid());
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(reduce_shader, 0, u_partials), 0);
	RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(reduce_shader, 1, u_dest), 1);
	RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(SkySHPushConstant));
	RD::get_singleton()->compute_list_dispatch(compute_list, 1, 1, 1);
	RD::get_singleton()->compute_list_end();

	RD::get_singleton()->draw_command_end_label();
	RENDER_TIMESTAMP("< Sky SH");

	p_sky->stats_sh_dispatches++;
	return true;
}

void SkyRD::_sh_after_cycle(Sky *p_sky) {
	if (!p_sky->sh_enabled || p_sky->sh_buffer.is_null()) {
		return;
	}

	if (p_sky->publish_pending) {
		if (p_sky->working_sh_buffer.is_null()) {
			return;
		}
		const uint64_t generation = p_sky->last_generation + 1;
		if (_sh_dispatch(p_sky, p_sky->working_sh_buffer, generation, true)) {
			p_sky->working_sh_ready = true;
			p_sky->working_sh_generation = generation;
		}
		return;
	}

	if (_sh_dispatch(p_sky, p_sky->sh_buffer, p_sky->radiance_generation, false)) {
		p_sky->sh_generation = p_sky->radiance_generation;
		p_sky->sh_initial_pending = false;
	}
}

void SkyRD::_sh_after_publication(Sky *p_sky) {
	if (!p_sky->sh_enabled || p_sky->sh_buffer.is_null()) {
		return;
	}

	const bool working_matches = p_sky->working_sh_ready && p_sky->working_sh_generation == p_sky->radiance_generation && p_sky->working_sh_buffer.is_valid();
	p_sky->working_sh_ready = false;
	if (working_matches) {
		ERR_FAIL_COND(RD::get_singleton()->buffer_copy(p_sky->working_sh_buffer, p_sky->sh_buffer, 0, 0, SH_BUFFER_SIZE) != OK);
		p_sky->sh_generation = p_sky->radiance_generation;
		p_sky->sh_initial_pending = false;
	} else if (_sh_dispatch(p_sky, p_sky->sh_buffer, p_sky->radiance_generation, false)) {
		p_sky->sh_generation = p_sky->radiance_generation;
		p_sky->sh_initial_pending = false;
	}
}

void SkyRD::_sh_compute_initial(Sky *p_sky) {
	if (!p_sky->sh_enabled || !p_sky->sh_initial_pending || p_sky->sh_buffer.is_null() || p_sky->radiance_generation == 0 || p_sky->publish_pending) {
		return;
	}
	if (!sky_use_octmap_array && p_sky->cycle_running) {
		return;
	}

	if (_sh_dispatch(p_sky, p_sky->sh_buffer, p_sky->radiance_generation, false)) {
		p_sky->sh_generation = p_sky->radiance_generation;
		p_sky->sh_initial_pending = false;
	}
}

void SkyRD::update_dirty_skys() {
	bool use_raster_effect = RendererRD::CopyEffects::get_singleton()->get_raster_effects().has_flag(RendererRD::CopyEffects::RASTER_EFFECT_OCTMAP);
	Sky *sky = dirty_sky_list;

	while (sky) {
		//update sky configuration if texture is missing

		// TODO See if we can move this into `update_radiance_buffers` and remove our dirty_sky logic.
		// As this is basically a duplicate of the logic in reflection probes we could move this logic
		// into RenderSceneBuffersRD and use that from both places.
		const bool was_missing = sky->radiance.is_null();
		if (was_missing) {
			sky->stats_pending_dirty_reasons |= RADIANCE_MISSING;
			int mipmaps = Image::get_image_required_mipmaps(sky->radiance_size, sky->radiance_size, Image::FORMAT_RGBAH) + 1;

			int layers = roughness_layers;
			bool use_realtime = sky->mode == RSE::SKY_MODE_REALTIME || sky->internal_mode == RSE::SKY_MODE_REALTIME;
			if (use_realtime) {
				layers = Sky::REAL_TIME_ROUGHNESS_LAYERS;
			}

			if (sky_use_octmap_array) {
				mipmaps -= 2; //  reduce the number of mipmaps to keep the border size reasonable.
				// Double size to approximate texel density of cubemaps + add border for proper filtering/mipmapping.
				uint32_t padding_pixels = (1 << (mipmaps - 1));
				uint32_t w = sky->radiance_size * 2 + padding_pixels * 2;
				uint32_t h = w;
				sky->uv_border_size = float(padding_pixels) / float(w);

				// Array (higher quality, more memory).
				RD::TextureFormat tf;
				tf.array_layers = layers;
				tf.format = texture_format;
				tf.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
				tf.mipmaps = mipmaps;
				tf.width = w;
				tf.height = h;
				tf.usage_bits = RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
				if (!use_raster_effect) {
					tf.usage_bits |= RD::TEXTURE_USAGE_STORAGE_BIT;
				}

				_create_radiance_textures(sky, tf);

				// Create view into the first layer slice for user shaders.
				sky->radiance_first_layer_slice = RD::get_singleton()->texture_create_shared_from_slice(RD::TextureView(), sky->radiance, 0, 0, mipmaps, RD::TEXTURE_SLICE_2D, 1);

				sky->radiance_copy_layers = layers;
				sky->radiance_copy_mipmaps = mipmaps;
				sky->radiance_copy_size = w;
				sky->reflection.update_reflection_data(w, mipmaps, true, sky->working_radiance.is_valid() ? sky->working_radiance : sky->radiance, 0, use_realtime, roughness_layers, texture_format, sky->uv_border_size);
			} else {
				// Double size to approximate texel density of cubemaps + add border for proper filtering/mipmapping.
				uint32_t padding_pixels = (1 << (MIN(mipmaps, layers) - 1));
				uint32_t w = sky->radiance_size * 2 + padding_pixels * 2;
				uint32_t h = w;
				sky->uv_border_size = float(padding_pixels) / float(w);

				// Single texture (lower quality, less memory).
				RD::TextureFormat tf;
				tf.format = texture_format;
				tf.mipmaps = MIN(mipmaps, layers);
				tf.width = w;
				tf.height = h;
				tf.usage_bits = RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
				if (!use_raster_effect) {
					tf.usage_bits |= RD::TEXTURE_USAGE_STORAGE_BIT;
				}

				_create_radiance_textures(sky, tf);

				DEV_ASSERT(sky->radiance_first_layer_slice.is_null());

				sky->radiance_copy_layers = 1;
				sky->radiance_copy_mipmaps = tf.mipmaps;
				sky->radiance_copy_size = w;
				sky->reflection.update_reflection_data(w, MIN(mipmaps, layers), false, sky->working_radiance.is_valid() ? sky->working_radiance : sky->radiance, 0, use_realtime, roughness_layers, texture_format, sky->uv_border_size);
			}

			const int tag_count = sky_use_octmap_array ? int(sky->reflection.layers.size()) : int(sky->reflection.layers[0].mipmaps.size());
			sky->working_layer_generations.resize(tag_count);
			sky->published_layer_generations.resize(tag_count);
			for (int i = 0; i < tag_count; i++) {
				sky->working_layer_generations[i] = 0;
				sky->published_layer_generations[i] = 0;
			}

			_sh_create_buffers(sky);
		}

		const bool forced = sky->force_cycle || was_missing;
		sky->force_cycle = false;
		if (forced) {
			sky->forced_dirty = true;
		}
		if (forced || sky->radiance_update_policy == RSE::SKY_RADIANCE_UPDATE_POLICY_AUTOMATIC) {
			sky->reflection.dirty = true;
			sky->processing_layer = 0;
			sky->cycle_running = false;
		}

		Sky *next = sky->dirty_list;
		sky->dirty_list = nullptr;
		sky->dirty = false;
		sky = next;
	}

	dirty_sky_list = nullptr;
}

SkyRD::SkyMaterialData *SkyRD::_get_flat_color_sky_material_data(RID p_env) {
	ERR_FAIL_COND_V(p_env.is_null(), nullptr);

	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();

	SkyMaterialData *material_data = nullptr;
	RID sky_material = sky_scene_state.fog_material;

	material_data = static_cast<SkyMaterialData *>(material_storage->material_get_data(sky_material, RendererRD::MaterialStorage::SHADER_TYPE_SKY));

	if (!material_data) {
		sky_material = sky_shader.default_material;
		material_data = static_cast<SkyMaterialData *>(material_storage->material_get_data(sky_material, RendererRD::MaterialStorage::SHADER_TYPE_SKY));
	}

	return material_data;
}

SkyRD::SkyMaterialData *SkyRD::_get_sky_material_data(RID p_env) {
	ERR_FAIL_COND_V(p_env.is_null(), nullptr);

	RendererRD::MaterialStorage *material_storage = RendererRD::MaterialStorage::get_singleton();
	Sky *sky = get_sky(RendererSceneRenderRD::get_singleton()->environment_get_sky(p_env));

	SkyMaterialData *material_data = nullptr;
	RID sky_material;

	if (sky) {
		sky_material = sky_get_material(RendererSceneRenderRD::get_singleton()->environment_get_sky(p_env));

		if (sky_material.is_valid()) {
			material_data = static_cast<SkyMaterialData *>(material_storage->material_get_data(sky_material, RendererRD::MaterialStorage::SHADER_TYPE_SKY));
			if (!material_data || !material_data->shader_data->valid) {
				material_data = nullptr;
			}
		}
	}

	if (!material_data) {
		sky_material = sky_shader.default_material;
		material_data = static_cast<SkyMaterialData *>(material_storage->material_get_data(sky_material, RendererRD::MaterialStorage::SHADER_TYPE_SKY));
	}

	return material_data;
}

RID SkyRD::sky_get_material(RID p_sky) const {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, RID());

	return sky->material;
}

float SkyRD::sky_get_baked_exposure(RID p_sky) const {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, 1.0);

	return sky->baked_exposure;
}

RID SkyRD::allocate_sky_rid() {
	return sky_owner.allocate_rid();
}

void SkyRD::initialize_sky_rid(RID p_rid) {
	sky_owner.initialize_rid(p_rid, Sky());
}

SkyRD::Sky *SkyRD::get_sky(RID p_sky) const {
	return sky_owner.get_or_null(p_sky);
}

void SkyRD::free_sky(RID p_sky) {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL(sky);

	if (sky->dirty) {
		Sky **curr = &dirty_sky_list;
		while (*curr) {
			if (*curr == sky) {
				*curr = sky->dirty_list;
				break;
			}
			curr = &(*curr)->dirty_list;
		}
		sky->dirty = false;
		sky->dirty_list = nullptr;
	}

	sky->free();
	sky_owner.free(p_sky);
}

void SkyRD::sky_set_radiance_size(RID p_sky, int p_radiance_size) {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL(sky);

	if (sky->set_radiance_size(p_radiance_size)) {
		invalidate_sky(sky, SIZE_OR_MODE);
	}
}

int SkyRD::sky_get_radiance_size(RID p_sky) const {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, 0);

	return sky->get_radiance_size();
}

void SkyRD::sky_set_mode(RID p_sky, RSE::SkyMode p_mode) {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL(sky);

	if (sky->set_mode(p_mode)) {
		invalidate_sky(sky, SIZE_OR_MODE);
	}
}

void SkyRD::sky_set_material(RID p_sky, RID p_material) {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL(sky);

	if (sky->set_material(p_material)) {
		invalidate_sky(sky, MATERIAL);
		GIEpochs::get_singleton()->bump(GIEpochs::SOURCE_SKY);
	}
}

Ref<Image> SkyRD::sky_bake_panorama(RID p_sky, float p_energy, bool p_bake_irradiance, const Size2i &p_size) {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, Ref<Image>());

	update_dirty_skys();

	return sky->bake_panorama(p_energy, p_bake_irradiance ? roughness_layers : 0, sky_use_octmap_array, p_size);
}

void SkyRD::sky_bake_panorama_async(RID p_sky, float p_energy, bool p_bake_irradiance, const Size2i &p_size, const Callable &p_callback) {
	Sky *sky = get_sky(p_sky);
	if (!sky) {
		p_callback.call_deferred(Ref<Image>());
	}
	ERR_FAIL_NULL(sky);

	update_dirty_skys();

	sky->bake_panorama_async(p_energy, p_bake_irradiance ? roughness_layers : 0, sky_use_octmap_array, p_size, p_callback);
}

RID SkyRD::sky_get_radiance_texture_rd(RID p_sky) const {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, RID());

	return sky->radiance;
}

float SkyRD::sky_get_uv_border_size(RID p_sky) {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, 1.0);

	return sky->uv_border_size;
}

Dictionary SkyRD::sky_get_update_stats(RID p_sky) const {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, Dictionary());

	Dictionary stats;
	stats["cycles_started"] = sky->stats_cycles_started;
	stats["layers_filtered"] = sky->stats_layers_filtered;
	stats["cycles_completed"] = sky->stats_cycles_completed;
	stats["last_dirty_reasons"] = sky->stats_last_dirty_reasons;
	stats["processing_layer"] = sky->processing_layer;
	stats["mode"] = static_cast<int>(sky->mode);
	stats["radiance_size"] = sky->radiance_size;
	stats["update_requests"] = sky->stats_update_requests;
	stats["update_requests_latched"] = sky->stats_update_requests_latched;
	stats["generation"] = static_cast<int64_t>(sky->radiance_generation);
	stats["publishes"] = sky->stats_publishes;
	stats["sh_generation"] = static_cast<int64_t>(sky->sh_generation);
	stats["sh_dispatches"] = sky->stats_sh_dispatches;
	return stats;
}

int64_t SkyRD::sky_get_radiance_generation(RID p_sky) const {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, 0);

	return static_cast<int64_t>(sky->radiance_generation);
}

PackedInt64Array SkyRD::sky_debug_get_layer_generations(RID p_sky) const {
	PackedInt64Array tags;
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, tags);

	tags.resize(sky->published_layer_generations.size());
	for (uint32_t i = 0; i < sky->published_layer_generations.size(); i++) {
		tags.set(i, static_cast<int64_t>(sky->published_layer_generations[i]));
	}
	return tags;
}

void SkyRD::sky_set_radiance_update_policy(RID p_sky, RSE::SkyRadianceUpdatePolicy p_policy) {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL(sky);

	if (sky->radiance_update_policy == p_policy) {
		return;
	}
	sky->radiance_update_policy = p_policy;

	if (p_policy == RSE::SKY_RADIANCE_UPDATE_POLICY_AUTOMATIC && sky->stats_pending_dirty_reasons != 0) {
		sky->reflection.dirty = true;
	} else if (p_policy == RSE::SKY_RADIANCE_UPDATE_POLICY_MANUAL && !sky->forced_dirty) {
		sky->reflection.dirty = false;
	}
}

void SkyRD::sky_request_radiance_update(RID p_sky) {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL(sky);

	sky->stats_update_requests++;
	if (sky->cycle_running) {
		sky->stats_update_requests_latched++;
	}
	sky->stats_pending_dirty_reasons |= REQUESTED;
	sky->update_requested = true;
}

void SkyRD::sky_set_sh_enabled(RID p_sky, bool p_enabled) {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL(sky);

	sky->sh_requested = p_enabled;
	_sh_apply_enabled(sky);
}

void SkyRD::sky_add_ambient_sh_users(RID p_sky, int p_delta) {
	Sky *sky = get_sky(p_sky);
	if (!sky) {
		return;
	}

	sky->sh_ambient_users = MAX(0, sky->sh_ambient_users + p_delta);
	_sh_apply_enabled(sky);
}

void SkyRD::_sh_apply_enabled(Sky *p_sky) {
	bool enabled = p_sky->sh_requested || p_sky->sh_ambient_users > 0;
	if (p_sky->sh_enabled == enabled) {
		return;
	}
	p_sky->sh_enabled = enabled;

	if (enabled) {
		p_sky->sh_initial_pending = true;
		_sh_create_buffers(p_sky);
	} else {
		p_sky->sh_initial_pending = false;
		p_sky->free_sh_buffers();
	}
}

bool SkyRD::sky_is_sh_enabled(RID p_sky) const {
	Sky *sky = get_sky(p_sky);
	ERR_FAIL_NULL_V(sky, false);

	return sky->sh_enabled;
}

RID SkyRD::sky_get_sh_buffer(RID p_sky) const {
	Sky *sky = get_sky(p_sky);
	if (!sky) {
		return RID();
	}

	return sky->sh_enabled ? sky->sh_buffer : RID();
}

Dictionary SkyRD::sky_debug_get_sh(RID p_sky) const {
	Dictionary result;
	PackedFloat32Array coefficients;
	int64_t generation = 0;
	int64_t texel_count = 0;
	bool valid = false;

	Sky *sky = get_sky(p_sky);
	if (sky && sky->sh_enabled && sky->sh_buffer.is_valid()) {
		Vector<uint8_t> data = RD::get_singleton()->buffer_get_data(sky->sh_buffer, 0, SH_BUFFER_SIZE);
		if (data.size() == int(SH_BUFFER_SIZE)) {
			const float *floats = reinterpret_cast<const float *>(data.ptr());
			const uint32_t *meta = reinterpret_cast<const uint32_t *>(data.ptr() + 144);
			coefficients.resize(27);
			for (int i = 0; i < 9; i++) {
				for (int c = 0; c < 3; c++) {
					coefficients.set(i * 3 + c, floats[i * 4 + c]);
				}
			}
			generation = static_cast<int64_t>((uint64_t(meta[1]) << 32) | uint64_t(meta[0]));
			valid = meta[2] != 0;
			texel_count = meta[3];
		}
	}

	result["coefficients"] = coefficients;
	result["generation"] = generation;
	result["valid"] = valid;
	result["texel_count"] = texel_count;
	return result;
}
