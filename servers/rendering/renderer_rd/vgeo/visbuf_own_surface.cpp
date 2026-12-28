/**************************************************************************/
/*  visbuf_own_surface.cpp                                                */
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

#include "visbuf_pass.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"

using namespace RendererRD;

static float _read_shown_float(MaterialStorage *p_material_storage, const StringName &p_name, float p_default) {
	const Variant value = p_material_storage->global_shader_parameter_get_shown(p_name);
	return value.is_num() ? float(value) : p_default;
}

static RID _read_shown_texture(MaterialStorage *p_material_storage, TextureStorage *p_texture_storage, RD *p_rd, RID p_default_white, const StringName &p_name) {
	const RID source = p_material_storage->global_shader_parameter_get_shown(p_name);
	const RID shown = p_texture_storage->texture_get_rd_texture(source);
	if (shown.is_valid() && p_rd->texture_is_valid(shown)) {
		return shown;
	}
	return p_default_white;
}

void VisbufPass::_update_own_surface(float p_exposure_normalization) {
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	RD *rd = RD::get_singleton();
	const RID default_white = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);

	OwnSurfaceUBO ubo = {};
	ubo.glow[0] = p_exposure_normalization;
	ubo.glow[1] = _read_shown_float(material_storage, SNAME("openpbr_emission_scale"), 1.0f);
	ubo.glow[2] = _read_shown_float(material_storage, SNAME("openpbr_field_bounce"), 0.0f);

	own_surface_flags = 0u;
	if (GLOBAL_GET_CACHED(uint32_t, "rendering/occlusion/visbuf_own_light_parts") & VisbufMaterialTable::LIGHT_PART_WET) {
		ubo.weather[0] = _read_shown_float(material_storage, SNAME("weather_surface_wetness"), 0.0f);
		ubo.weather[1] = _read_shown_float(material_storage, SNAME("weather_puddle_level"), 0.0f);
		ubo.weather[2] = _read_shown_float(material_storage, SNAME("weather_snow_depth"), 0.0f);
		ubo.weather[3] = _read_shown_float(material_storage, SNAME("weather_rain_ripples"), 0.0f);
		ubo.weather_more[1] = _read_shown_float(material_storage, SNAME("weather_surface_ice"), 0.0f);
	}
	if (ubo.weather[0] > 0.0f || ubo.weather[1] > 0.0f || ubo.weather[2] > 0.0f || ubo.weather_more[1] > 0.0f) {
		own_surface_flags = OWN_LIGHT_WEATHER;
		ubo.weather_more[0] = _read_shown_float(material_storage, SNAME("weather_surface_time"), 0.0f);
		ubo.weather_more[2] = _read_shown_float(material_storage, SNAME("weather_surface_pbr_ready"), 0.0f);
		ubo.weather_more[3] = _read_shown_float(material_storage, SNAME("weather_precip_occlusion_enabled"), 0.0f);
		const Vector4 rect = material_storage->global_shader_parameter_get_shown(SNAME("weather_precip_occlusion_rect"));
		const Vector3 fall = material_storage->global_shader_parameter_get_shown(SNAME("weather_precip_fall_velocity"));
		for (int i = 0; i < 4; i++) {
			ubo.roof_rect[i] = float(rect[i]);
		}
		for (int i = 0; i < 3; i++) {
			ubo.fall_velocity[i] = float(fall[i]);
		}
		own_surface_textures[0] = _read_shown_texture(material_storage, texture_storage, rd, default_white, SNAME("weather_snow_pbr_tex"));
		own_surface_textures[1] = _read_shown_texture(material_storage, texture_storage, rd, default_white, SNAME("weather_ice_pbr_tex"));
		own_surface_textures[2] = _read_shown_texture(material_storage, texture_storage, rd, default_white, SNAME("weather_puddle_mask_tex"));
		own_surface_textures[3] = _read_shown_texture(material_storage, texture_storage, rd, default_white, SNAME("weather_precip_occlusion"));
	} else {
		for (RID &texture : own_surface_textures) {
			texture = default_white;
		}
	}
	rd->buffer_update(own_surface_ubo, 0, sizeof(ubo), &ubo);
}
