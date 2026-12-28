/**************************************************************************/
/*  light_storage.cpp                                                     */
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

#include "light_storage.h"

#include "core/config/project_settings.h"
#include "core/math/geometry_3d.h"
#include "core/os/os.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/rendering_server_globals.h"

#include "modules/modules_enabled.gen.h"

#ifdef MODULE_GARDENCORE_ENABLED
#include "GardenCore/rendering/garden_render_hooks.h"
#endif

using namespace RendererRD;

LightStorage *LightStorage::singleton = nullptr;

LightStorage *LightStorage::get_singleton() {
	return singleton;
}

#ifdef MODULE_GARDENCORE_ENABLED
void LightStorage::write_direct_dump_lamps(LocalVector<float> &r_values, uint32_t p_slots) const {
	const uint32_t values = DirectLightTable::DUMP_LAMP_VALUES;
	r_values.resize(p_slots * values);
	for (uint32_t i = 0; i < r_values.size(); i++) {
		r_values[i] = 0.0f;
	}
	for (uint32_t i = 0; i < omni_light_count + spot_light_count; i++) {
		const bool spot = i >= omni_light_count;
		const uint32_t index = spot ? i - omni_light_count : i;
		const LightData &light = spot ? spot_lights[index] : omni_lights[index];
		if ((light.flags & 1u) == 0u) {
			continue;
		}
		const uint32_t slot = (light.flags >> 1) & 0xFFFFu;
		if (slot == DirectLightTable::NO_SLOT || slot >= p_slots) {
			continue;
		}
		float *row = &r_values[slot * values];
		row[0] = light.color[0];
		row[1] = light.color[1];
		row[2] = light.color[2];
		row[3] = light.inv_radius;
		row[4] = light.attenuation;
		row[5] = spot ? 2.0f : 1.0f;
		row[6] = light.position[0];
		row[7] = light.position[1];
		row[8] = light.position[2];
		row[9] = light.direction[0];
		row[10] = light.direction[1];
		row[11] = light.direction[2];
		row[12] = light.cos_spot_angle;
		row[13] = light.inv_spot_attenuation;
		row[14] = light.specular_amount;
		row[15] = light.shadow_opacity;
		row[16] = float((light.flags >> 17) & 0xFFu);
		row[17] = light.size;
		row[18] = float(index);
		row[19] += 1.0f;
	}
}

void RendererRD::garden_light_storage_write_direct_dump_lamps(LocalVector<float> &r_values, uint32_t p_slots) {
	LightStorage *light_storage = LightStorage::get_singleton();
	if (light_storage) {
		light_storage->write_direct_dump_lamps(r_values, p_slots);
	}
}
#endif

float LightStorage::light_render_energy(float p_energy, float p_intensity, RSE::LightType p_type, bool p_physical_units) {
	float energy = p_energy;
	if (!p_physical_units) {
		energy *= Math::PI;
		return energy;
	}
	energy *= p_intensity;
	if (p_type == RSE::LIGHT_OMNI) {
		energy *= 1.0 / (Math::PI * 4.0);
	} else if (p_type == RSE::LIGHT_AREA) {
		energy *= 1.0 / (Math::PI * 2.0);
	} else if (p_type == RSE::LIGHT_SPOT) {
		energy *= 1.0 / Math::PI;
	}
	return energy;
}

LightStorage::LightStorage() {
	singleton = this;

	TextureStorage *texture_storage = TextureStorage::get_singleton();

	directional_shadow.size = GLOBAL_GET("rendering/lights_and_shadows/directional_shadow/size");
	directional_shadow.use_16_bits = GLOBAL_GET("rendering/lights_and_shadows/directional_shadow/16_bits");

	using_lightmap_array = true; // high end
	if (using_lightmap_array) {
		uint64_t textures_per_stage = RD::get_singleton()->limit_get(RD::LIMIT_MAX_TEXTURES_PER_SHADER_STAGE);

		if (textures_per_stage <= 256) {
			lightmap_textures.resize(32);
			shadowmask_textures.resize(32);
		} else {
			lightmap_textures.resize(1024);
			shadowmask_textures.resize(1024);
		}

		for (RID &lightmap_texture : lightmap_textures) {
			lightmap_texture = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE);
		}

		for (RID &shadowmask_texture : shadowmask_textures) {
			shadowmask_texture = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE);
		}
	}

	lightmap_probe_capture_update_speed = GLOBAL_GET("rendering/lightmapping/probe_capture/update_speed");
}

LightStorage::~LightStorage() {
	free_reflection_data();
	free_light_data();

	for (const KeyValue<int, ShadowCubemap> &E : shadow_cubemaps) {
		RD::get_singleton()->free_rid(E.value.cubemap);
	}

	singleton = nullptr;
}

bool LightStorage::free(RID p_rid) {
	if (owns_reflection_probe(p_rid)) {
		reflection_probe_free(p_rid);
		return true;
	} else if (owns_reflection_atlas(p_rid)) {
		reflection_atlas_free(p_rid);
		return true;
	} else if (owns_reflection_probe_instance(p_rid)) {
		reflection_probe_instance_free(p_rid);
		return true;
	} else if (owns_light(p_rid)) {
		light_free(p_rid);
		return true;
	} else if (owns_light_instance(p_rid)) {
		light_instance_free(p_rid);
		return true;
	} else if (owns_lightmap(p_rid)) {
		lightmap_free(p_rid);
		return true;
	} else if (owns_lightmap_instance(p_rid)) {
		lightmap_instance_free(p_rid);
		return true;
	} else if (owns_shadow_atlas(p_rid)) {
		shadow_atlas_free(p_rid);
		return true;
	}

	return false;
}

/* LIGHT */

ForwardIDType LightStorage::_light_type_to_forward_id_type(RSE::LightType p_type) {
	switch (p_type) {
		case RSE::LIGHT_OMNI: {
			return FORWARD_ID_TYPE_OMNI_LIGHT;
		} break;
		case RSE::LIGHT_SPOT: {
			return FORWARD_ID_TYPE_SPOT_LIGHT;
		} break;
		case RSE::LIGHT_AREA: {
			return FORWARD_ID_TYPE_AREA_LIGHT;
		} break;
		default: {
			CRASH_NOW_MSG("Supplied LightType has no equivalent forward type.");
		} break;
	}
	return FORWARD_ID_TYPE_OMNI_LIGHT; // unreachable
}

void LightStorage::_light_initialize(RID p_light, RSE::LightType p_type) {
	Light light;
	light.type = p_type;

	light.param[RSE::LIGHT_PARAM_ENERGY] = 1.0;
	light.param[RSE::LIGHT_PARAM_INDIRECT_ENERGY] = 1.0;
	light.param[RSE::LIGHT_PARAM_VOLUMETRIC_FOG_ENERGY] = 1.0;
	light.param[RSE::LIGHT_PARAM_SPECULAR] = (p_type == RSE::LIGHT_AREA) ? 1.0 : 0.5;
	light.param[RSE::LIGHT_PARAM_RANGE] = 1.0;
	light.param[RSE::LIGHT_PARAM_SIZE] = 0.0;
	light.param[RSE::LIGHT_PARAM_ATTENUATION] = 1.0;
	light.param[RSE::LIGHT_PARAM_SPOT_ANGLE] = 45;
	light.param[RSE::LIGHT_PARAM_SPOT_ATTENUATION] = 1.0;
	light.param[RSE::LIGHT_PARAM_SHADOW_MAX_DISTANCE] = 0;
	light.param[RSE::LIGHT_PARAM_SHADOW_SPLIT_1_OFFSET] = 0.1;
	light.param[RSE::LIGHT_PARAM_SHADOW_SPLIT_2_OFFSET] = 0.3;
	light.param[RSE::LIGHT_PARAM_SHADOW_SPLIT_3_OFFSET] = 0.6;
	light.param[RSE::LIGHT_PARAM_SHADOW_FADE_START] = 0.8;
	light.param[RSE::LIGHT_PARAM_SHADOW_NORMAL_BIAS] = 1.0;
	light.param[RSE::LIGHT_PARAM_SHADOW_BIAS] = 0.02;
	light.param[RSE::LIGHT_PARAM_SHADOW_OPACITY] = 1.0;
	light.param[RSE::LIGHT_PARAM_SHADOW_BLUR] = 0;
	light.param[RSE::LIGHT_PARAM_SHADOW_PANCAKE_SIZE] = 20.0;
	light.param[RSE::LIGHT_PARAM_TRANSMITTANCE_BIAS] = 0.05;
	light.param[RSE::LIGHT_PARAM_INTENSITY] = p_type == RSE::LIGHT_DIRECTIONAL ? 100000.0 : 1000.0;
	light.param[RSE::LIGHT_PARAM_CONTACT_SHADOW_BLUR] = 1.0;

	light_owner.initialize_rid(p_light, light);
}

RID LightStorage::directional_light_allocate() {
	return light_owner.allocate_rid();
}

void LightStorage::directional_light_initialize(RID p_light) {
	_light_initialize(p_light, RSE::LIGHT_DIRECTIONAL);
}

RID LightStorage::omni_light_allocate() {
	return light_owner.allocate_rid();
}

void LightStorage::omni_light_initialize(RID p_light) {
	_light_initialize(p_light, RSE::LIGHT_OMNI);
}

RID LightStorage::spot_light_allocate() {
	return light_owner.allocate_rid();
}

void LightStorage::spot_light_initialize(RID p_light) {
	_light_initialize(p_light, RSE::LIGHT_SPOT);
}

RID LightStorage::area_light_allocate() {
	return light_owner.allocate_rid();
}

void LightStorage::area_light_initialize(RID p_rid) {
	_light_initialize(p_rid, RSE::LIGHT_AREA);
}

void LightStorage::light_free(RID p_rid) {
	light_set_projector(p_rid, RID()); //clear projector
	light_area_set_texture(p_rid, RID()); //clear area texture

	// delete the texture
	Light *light = light_owner.get_or_null(p_rid);
#ifdef MODULE_GARDENCORE_ENABLED
	_release_direct_shells(light->direct);
#endif
	light->dependency.deleted_notify(p_rid);
	light_owner.free(p_rid);
}

void LightStorage::light_set_color(RID p_light, const Color &p_color) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->color = p_color;
}

void LightStorage::light_set_param(RID p_light, RSE::LightParam p_param, float p_value) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	ERR_FAIL_INDEX(p_param, RSE::LIGHT_PARAM_MAX);

	if (light->param[p_param] == p_value) {
		return;
	}

	switch (p_param) {
		case RSE::LIGHT_PARAM_RANGE:
		case RSE::LIGHT_PARAM_SPOT_ANGLE:
		case RSE::LIGHT_PARAM_SHADOW_MAX_DISTANCE:
		case RSE::LIGHT_PARAM_SHADOW_SPLIT_1_OFFSET:
		case RSE::LIGHT_PARAM_SHADOW_SPLIT_2_OFFSET:
		case RSE::LIGHT_PARAM_SHADOW_SPLIT_3_OFFSET:
		case RSE::LIGHT_PARAM_SHADOW_NORMAL_BIAS:
		case RSE::LIGHT_PARAM_SHADOW_PANCAKE_SIZE:
		case RSE::LIGHT_PARAM_SHADOW_BIAS: {
			light->version++;
			light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
		} break;
		case RSE::LIGHT_PARAM_SIZE: {
			if ((light->param[p_param] > CMP_EPSILON) != (p_value > CMP_EPSILON)) {
				//changing from no size to size and the opposite
				light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT_SOFT_SHADOW_AND_PROJECTOR);
			}
		} break;
		default: {
		}
	}

	light->param[p_param] = p_value;
}

void LightStorage::light_set_shadow(RID p_light, bool p_enabled) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	if (light->shadow == p_enabled) {
		return;
	}
	light->shadow = p_enabled;
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

void LightStorage::light_set_projector(RID p_light, RID p_texture) {
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	if (light->projector == p_texture) {
		return;
	}

	ERR_FAIL_COND(p_texture.is_valid() && !texture_storage->owns_texture(p_texture));

	if (light->type != RSE::LIGHT_DIRECTIONAL && light->projector.is_valid()) {
		texture_storage->texture_remove_from_decal_atlas(light->projector, light->type == RSE::LIGHT_OMNI);
	}

	light->projector = p_texture;

	if (light->type != RSE::LIGHT_DIRECTIONAL) {
		if (light->projector.is_valid()) {
			texture_storage->texture_add_to_decal_atlas(light->projector, light->type == RSE::LIGHT_OMNI);
		}
		light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT_SOFT_SHADOW_AND_PROJECTOR);
	}
}

void LightStorage::light_set_negative(RID p_light, bool p_enable) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->negative = p_enable;
}

void LightStorage::light_set_cull_mask(RID p_light, uint32_t p_mask) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	if (light->cull_mask == p_mask) {
		return;
	}
	light->cull_mask = p_mask;
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_CULL_MASK);
}

void LightStorage::light_set_distance_fade(RID p_light, bool p_enabled, float p_begin, float p_shadow, float p_length) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->distance_fade = p_enabled;
	light->distance_fade_begin = p_begin;
	light->distance_fade_shadow = p_shadow;
	light->distance_fade_length = p_length;
}

void LightStorage::light_set_reverse_cull_face_mode(RID p_light, bool p_enabled) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	if (light->reverse_cull == p_enabled) {
		return;
	}
	light->reverse_cull = p_enabled;
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

void LightStorage::light_set_shadow_caster_mask(RID p_light, uint32_t p_caster_mask) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	if (light->shadow_caster_mask == p_caster_mask) {
		return;
	}
	light->shadow_caster_mask = p_caster_mask;
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

void LightStorage::light_set_direct_shadow(RID p_light, bool p_owned, float p_movement, float p_size, float p_clearance, const TypedArray<RID> &p_shells, const PackedInt32Array &p_surfaces) {
#ifdef MODULE_GARDENCORE_ENABLED
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	ERR_FAIL_COND(p_shells.size() != p_surfaces.size());
	ERR_FAIL_COND(p_shells.size() > int(DirectLightTable::MAX_SHELLS));
	for (int i = 0; i < p_surfaces.size(); i++) {
		ERR_FAIL_COND(p_surfaces[i] < DirectLightTable::WHOLE_SHELL);
		const RID shell = p_shells[i];
		ERR_FAIL_COND(!shell.is_valid());
	}

	light->direct.owned = p_owned;
	light->direct.movement = MAX(p_movement, 0.0f);
	light->direct.size = p_size;
	light->direct.clearance = MAX(p_clearance, 0.0f);
	_release_direct_shells(light->direct);
	light->direct.shell_count = p_shells.size();
	for (uint32_t i = 0; i < light->direct.shell_count; i++) {
		const RID shell = p_shells[i];
		light->direct.shell_instance[i] = shell;
		light->direct.shell_surface[i] = p_surfaces[i];
		uint32_t *count = direct_shells.getptr(shell);
		if (count) {
			(*count)++;
		} else {
			direct_shells.insert(shell, 1);
		}
	}
#endif
}

void LightStorage::light_set_direct_mean_energy(RID p_light, float p_energy) {
#ifdef MODULE_GARDENCORE_ENABLED
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	light->direct.mean_energy = p_energy >= 0.0f ? p_energy : -1.0f;
#endif
}

#ifdef MODULE_GARDENCORE_ENABLED
void LightStorage::_release_direct_shells(const DirectLightTable::Setting &p_setting) {
	for (uint32_t i = 0; i < p_setting.shell_count; i++) {
		uint32_t *count = direct_shells.getptr(p_setting.shell_instance[i]);
		if (!count) {
			continue;
		}
		(*count)--;
		if (*count == 0) {
			direct_shells.erase(p_setting.shell_instance[i]);
		}
	}
}
#endif

uint32_t LightStorage::light_get_shadow_caster_mask(RID p_light) const {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, 0);

	return light->shadow_caster_mask;
}

void LightStorage::light_set_bake_mode(RID p_light, RSE::LightBakeMode p_bake_mode) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->bake_mode = p_bake_mode;

	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

void LightStorage::light_set_max_sdfgi_cascade(RID p_light, uint32_t p_cascade) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->max_sdfgi_cascade = p_cascade;

	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

void LightStorage::light_set_allow_contact_shadows(RID p_light, bool p_enable) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->allow_contact_shadows = p_enable;
}

bool LightStorage::light_get_allow_contact_shadows(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, true);

	return light->allow_contact_shadows;
}

void LightStorage::light_omni_set_shadow_mode(RID p_light, RSE::LightOmniShadowMode p_mode) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->omni_shadow_mode = p_mode;

	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);

	if (p_mode == RSE::LIGHT_OMNI_SHADOW_DUAL_PARABOLOID) {
		shadow_dual_paraboloid_used = true;
	} else if (p_mode == RSE::LIGHT_OMNI_SHADOW_CUBE) {
		shadow_cubemaps_used = true;
	}
}

RSE::LightOmniShadowMode LightStorage::light_omni_get_shadow_mode(RID p_light) {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, RSE::LIGHT_OMNI_SHADOW_CUBE);

	return light->omni_shadow_mode;
}

void LightStorage::light_directional_set_shadow_mode(RID p_light, RSE::LightDirectionalShadowMode p_mode) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	if (light->directional_shadow_mode == p_mode) {
		return;
	}
	light->directional_shadow_mode = p_mode;
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

void LightStorage::light_directional_set_blend_splits(RID p_light, bool p_enable) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);
	if (light->directional_blend_splits == p_enable) {
		return;
	}
	light->directional_blend_splits = p_enable;
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}

bool LightStorage::light_directional_get_blend_splits(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, false);

	return light->directional_blend_splits;
}

void LightStorage::light_directional_set_sky_mode(RID p_light, RSE::LightDirectionalSkyMode p_mode) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->directional_sky_mode = p_mode;
}

RSE::LightDirectionalSkyMode LightStorage::light_directional_get_sky_mode(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, RSE::LIGHT_DIRECTIONAL_SKY_MODE_LIGHT_AND_SKY);

	return light->directional_sky_mode;
}

void LightStorage::light_directional_set_cloud_shadow(RID p_light, RID p_texture, float p_scale, const Vector2 &p_offset, float p_altitude, float p_strength) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->cloud_shadow_texture = p_texture;
	light->cloud_shadow_scale = MAX(p_scale, 0.001f);
	light->cloud_shadow_offset = p_offset;
	light->cloud_shadow_altitude = p_altitude;
	light->cloud_shadow_strength = CLAMP(p_strength, 0.0f, 1.0f);
}

void LightStorage::light_directional_set_far_shadow(RID p_light, RID p_heights, RID p_bands, RID p_near, RID p_terrain, const PackedVector2Array &p_origins, float p_texel, const Vector3 &p_direction) {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	light->far_shadow_textures[0] = p_heights;
	light->far_shadow_textures[1] = p_bands;
	light->far_shadow_textures[2] = p_near;
	light->far_shadow_textures[3] = p_terrain;
	light->far_shadow_origins = p_origins;
	light->far_shadow_texel = MAX(p_texel, 0.001f);
	light->far_shadow_direction = p_direction.length_squared() > 0.0 ? p_direction.normalized() : Vector3(0, 1, 0);
}

int32_t LightStorage::_far_shadow_slot(const Light *p_light, const DirectionalLightData &p_data, const Transform3D &p_camera_transform) {
	if (p_data.shadow_opacity <= 0.001 || p_light->far_shadow_origins.is_empty()) {
		return -1;
	}
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	RID textures[FAR_SHADOW_TEXTURES];
	RD::TextureFormat formats[FAR_SHADOW_TEXTURES];
	for (uint32_t j = 0; j < FAR_SHADOW_TEXTURES; j++) {
		textures[j] = texture_storage->texture_get_rd_texture(p_light->far_shadow_textures[j]);
		if (textures[j].is_null()) {
			return -1;
		}
		formats[j] = RD::get_singleton()->texture_get_format(textures[j]);
	}
	if (formats[0].width != formats[0].height) {
		WARN_PRINT_ONCE("Far shadow textures must be square; the far shadow of this light is off.");
		return -1;
	}
	if (far_shadow_slot_count >= FAR_SHADOW_SLOTS) {
		WARN_PRINT_ONCE("Far shadows are drawn for at most two directional lights; further lights fade to lit past their cascades.");
		return -1;
	}

	const int32_t slot = far_shadow_slot_count++;
	FarShadowSlotData &data = far_shadow_data.slots[slot];
	const real_t width = MAX(1u, formats[0].width);
	const uint32_t layers = MIN(formats[0].array_layers, MIN(formats[1].array_layers, formats[3].array_layers));
	const uint32_t levels = MIN(MIN((uint32_t)p_light->far_shadow_origins.size(), FAR_SHADOW_MAX_LEVELS), layers);
	const Vector3 eye = p_camera_transform.origin;
	for (uint32_t k = 0; k < levels; k++) {
		const real_t texel = p_light->far_shadow_texel * real_t(1u << k);
		data.levels[k][0] = p_light->far_shadow_origins[k].x - eye.x;
		data.levels[k][1] = p_light->far_shadow_origins[k].y - eye.z;
		data.levels[k][2] = 1.0 / (texel * width);
		data.levels[k][3] = texel;
	}
	const Vector3 dir = p_light->far_shadow_direction;
	const real_t flat = MAX(Vector2(dir.x, dir.z).length(), (real_t)CMP_EPSILON);
	data.direction[0] = dir.x;
	data.direction[1] = dir.y;
	data.direction[2] = dir.z;
	data.direction[3] = MAX(dir.y / flat, Math::tan(Math::deg_to_rad((real_t)FAR_SHADOW_MIN_ELEVATION_DEGREES)));
	data.tan_radius = p_data.softshadow_angle > 0.0 ? p_data.softshadow_angle * p_data.soft_shadow_scale : 0.0;
	data.level_count = levels;
	data.eye_y = eye.y;
	data.near_level_count = MIN(MIN(levels, 2u), formats[2].array_layers);
	for (uint32_t j = 0; j < FAR_SHADOW_TEXTURES; j++) {
		directional_far_shadow_textures[slot][j] = textures[j];
	}
	return slot;
}

RID LightStorage::light_directional_get_cloud_shadow_texture(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, RID());

	if (light->cloud_shadow_texture.is_null() || light->cloud_shadow_strength <= 0.0f) {
		return RID();
	}
	return TextureStorage::get_singleton()->texture_get_rd_texture(light->cloud_shadow_texture);
}

float LightStorage::_get_cloud_shadow(const Light *p_light, const Transform3D &p_light_transform, const Transform3D &p_camera_transform, float *r_u, float *r_v, float *r_exponent, float *r_plane) const {
	Vector3 to_light = p_light_transform.basis.xform(Vector3(0, 0, 1)).normalized();
	real_t height = MAX(to_light.y, (real_t)0.05);
	real_t slope_x = to_light.x / height;
	real_t slope_z = to_light.z / height;
	real_t inv_scale = 1.0 / p_light->cloud_shadow_scale;
	const Basis &basis = p_camera_transform.basis;
	const Vector3 &origin = p_camera_transform.origin;

	Vector3 u = (basis.rows[0] - basis.rows[1] * slope_x) * inv_scale;
	Vector3 v = (basis.rows[2] - basis.rows[1] * slope_z) * inv_scale;
	real_t u_origin = (origin.x + (p_light->cloud_shadow_altitude - origin.y) * slope_x) * inv_scale + p_light->cloud_shadow_offset.x;
	real_t v_origin = (origin.z + (p_light->cloud_shadow_altitude - origin.y) * slope_z) * inv_scale + p_light->cloud_shadow_offset.y;

	r_u[0] = u.x;
	r_u[1] = u.y;
	r_u[2] = u.z;
	r_u[3] = u_origin - Math::floor(u_origin);
	r_v[0] = v.x;
	r_v[1] = v.y;
	r_v[2] = v.z;
	r_v[3] = v_origin - Math::floor(v_origin);
	*r_exponent = 1.0 / height;

	real_t inv_fade = 1.0 / CLOUD_SHADOW_FADE_METERS;
	r_plane[0] = basis.rows[1].x * inv_fade;
	r_plane[1] = basis.rows[1].y * inv_fade;
	r_plane[2] = basis.rows[1].z * inv_fade;
	r_plane[3] = (origin.y - p_light->cloud_shadow_altitude) * inv_fade;

	return p_light->cloud_shadow_texture.is_valid() && to_light.y > 0.0 ? p_light->cloud_shadow_strength : 0.0f;
}

float LightStorage::light_instance_get_cloud_shadow(RID p_light_instance, const Transform3D &p_camera_transform, float *r_u, float *r_v, float *r_exponent) const {
	const LightInstance *light_instance = light_instance_owner.get_or_null(p_light_instance);
	ERR_FAIL_NULL_V(light_instance, 0.0f);
	const Light *light = light_owner.get_or_null(light_instance->light);
	ERR_FAIL_NULL_V(light, 0.0f);

	float plane[4];
	float strength = _get_cloud_shadow(light, light_instance->transform, p_camera_transform, r_u, r_v, r_exponent, plane);
	return strength * CLAMP(-plane[3], 0.0f, 1.0f);
}

RSE::LightDirectionalShadowMode LightStorage::light_directional_get_shadow_mode(RID p_light) {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL);

	return light->directional_shadow_mode;
}

void LightStorage::light_area_set_size(RID p_light, const Vector2 &p_size) {
	Light *light = light_owner.get_or_null(p_light);
	const Vector2 area_size = p_size.maxf(0.0f);
	if (light->area_size == area_size) {
		return;
	}
	light->area_size = area_size;
	// The range in which objects are illuminated change, so the z-range of the shadow map needs to adjust accordingly.
	light->version++;
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT);
}
Vector2 LightStorage::light_area_get_size(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	return light->area_size;
}

void LightStorage::light_area_set_normalize_energy(RID p_light, bool p_enabled) {
	Light *light = light_owner.get_or_null(p_light);
	light->area_normalize_energy = p_enabled;
}
bool LightStorage::light_area_get_normalize_energy(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	return light->area_normalize_energy;
}

void LightStorage::light_area_set_texture(RID p_light, RID p_texture) {
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL(light);

	if (light->area_texture == p_texture) {
		return;
	}

	ERR_FAIL_COND(p_texture.is_valid() && !texture_storage->owns_texture(p_texture));

	if (light->area_texture.is_valid()) {
		texture_storage->texture_remove_from_area_light_atlas(light->area_texture);
	}

	light->area_texture = p_texture;

	if (light->area_texture.is_valid()) {
		texture_storage->texture_add_to_area_light_atlas(light->area_texture);
	}
	light->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_LIGHT_SOFT_SHADOW_AND_PROJECTOR);
}

RID LightStorage::light_area_get_texture(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	return light->area_texture;
}

uint32_t LightStorage::light_get_max_sdfgi_cascade(RID p_light) {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, 0);

	return light->max_sdfgi_cascade;
}

RSE::LightBakeMode LightStorage::light_get_bake_mode(RID p_light) {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, RSE::LIGHT_BAKE_DISABLED);

	return light->bake_mode;
}

uint64_t LightStorage::light_get_version(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, 0);

	return light->version;
}

uint32_t LightStorage::light_get_cull_mask(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, 0);

	return light->cull_mask;
}

AABB LightStorage::light_get_aabb(RID p_light) const {
	const Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, AABB());

	switch (light->type) {
		case RSE::LIGHT_SPOT: {
			float len = light->param[RSE::LIGHT_PARAM_RANGE];
			float angle = Math::deg_to_rad(light->param[RSE::LIGHT_PARAM_SPOT_ANGLE]);

			if (angle > Math::PI * 0.5) {
				// Light casts backwards as well.
				return AABB(Vector3(-1, -1, -1) * len, Vector3(2, 2, 2) * len);
			}

			float size = Math::sin(angle) * len;
			return AABB(Vector3(-size, -size, -len), Vector3(size * 2, size * 2, len));
		};
		case RSE::LIGHT_OMNI: {
			float r = light->param[RSE::LIGHT_PARAM_RANGE];
			return AABB(-Vector3(r, r, r), Vector3(r, r, r) * 2);
		};
		case RSE::LIGHT_AREA: {
			float len = light->param[RSE::LIGHT_PARAM_RANGE];
			float width = light->area_size.x / 2.0 + len;
			float height = light->area_size.y / 2.0 + len;
			return AABB(-Vector3(width, height, 0), Vector3(width * 2, height * 2, -len));
		};
		case RSE::LIGHT_DIRECTIONAL: {
			return AABB();
		};
	}

	ERR_FAIL_V(AABB());
}

Dependency *LightStorage::light_get_dependency(RID p_light) const {
	Light *light = light_owner.get_or_null(p_light);
	ERR_FAIL_NULL_V(light, nullptr);

	return &light->dependency;
}

/* LIGHT INSTANCE API */

RID LightStorage::light_instance_create(RID p_light) {
	RID li = light_instance_owner.make_rid(LightInstance());

	LightInstance *light_instance = light_instance_owner.get_or_null(li);

	light_instance->self = li;
	light_instance->light = p_light;
	light_instance->light_type = light_get_type(p_light);
	if (light_instance->light_type != RSE::LIGHT_DIRECTIONAL) {
		ForwardIDType forward_id_type = _light_type_to_forward_id_type(light_instance->light_type);
		light_instance->forward_id = ForwardIDStorage::get_singleton()->allocate_forward_id(forward_id_type);
	}

	return li;
}

void LightStorage::light_instance_free(RID p_light) {
	LightInstance *light_instance = light_instance_owner.get_or_null(p_light);

	//remove from shadow atlases..
	for (const RID &E : light_instance->shadow_atlases) {
		ShadowAtlas *shadow_atlas = shadow_atlas_owner.get_or_null(E);
		ERR_CONTINUE(!shadow_atlas->shadow_owners.has(p_light));
		uint32_t key = shadow_atlas->shadow_owners[p_light];
		uint32_t q = (key >> QUADRANT_SHIFT) & 0x3;
		uint32_t s = key & SHADOW_INDEX_MASK;

		shadow_atlas->quadrants[q].shadows.write[s].version = 0;
		shadow_atlas->quadrants[q].shadows.write[s].static_version = 0;
		shadow_atlas->quadrants[q].shadows.write[s].owner = RID();

		if (key & OMNI_LIGHT_FLAG) {
			// Omni lights use two atlas spots, make sure to clear the other as well
			shadow_atlas->quadrants[q].shadows.write[s + 1].version = 0;
			shadow_atlas->quadrants[q].shadows.write[s + 1].static_version = 0;
			shadow_atlas->quadrants[q].shadows.write[s + 1].owner = RID();
		}

		shadow_atlas->shadow_owners.erase(p_light);
	}

	if (light_instance->light_type != RSE::LIGHT_DIRECTIONAL) {
		ForwardIDType forward_id_type = _light_type_to_forward_id_type(light_instance->light_type);
		ForwardIDStorage::get_singleton()->free_forward_id(forward_id_type, light_instance->forward_id);
	}
	light_instance_owner.free(p_light);
}

void LightStorage::light_instance_set_transform(RID p_light_instance, const Transform3D &p_transform) {
	LightInstance *light_instance = light_instance_owner.get_or_null(p_light_instance);
	ERR_FAIL_NULL(light_instance);

	light_instance->transform = p_transform;
}

void LightStorage::light_instance_set_aabb(RID p_light_instance, const AABB &p_aabb) {
	LightInstance *light_instance = light_instance_owner.get_or_null(p_light_instance);
	ERR_FAIL_NULL(light_instance);

	light_instance->aabb = p_aabb;
}

void LightStorage::light_instance_set_shadow_transform(RID p_light_instance, const Projection &p_projection, const Transform3D &p_transform, float p_far, float p_split, int p_pass, float p_shadow_texel_size, float p_bias_scale, float p_range_begin, const Vector2 &p_uv_scale) {
	LightInstance *light_instance = light_instance_owner.get_or_null(p_light_instance);
	ERR_FAIL_NULL(light_instance);

	ERR_FAIL_INDEX(p_pass, 6);

	light_instance->shadow_transform[p_pass].camera = p_projection;
	light_instance->shadow_transform[p_pass].transform = p_transform;
	light_instance->shadow_transform[p_pass].farplane = p_far;
	light_instance->shadow_transform[p_pass].split = p_split;
	light_instance->shadow_transform[p_pass].bias_scale = p_bias_scale;
	light_instance->shadow_transform[p_pass].range_begin = p_range_begin;
	light_instance->shadow_transform[p_pass].shadow_texel_size = p_shadow_texel_size;
	light_instance->shadow_transform[p_pass].uv_scale = p_uv_scale;
}

void LightStorage::light_instance_mark_visible(RID p_light_instance) {
	LightInstance *light_instance = light_instance_owner.get_or_null(p_light_instance);
	ERR_FAIL_NULL(light_instance);

	light_instance->last_scene_pass = RendererSceneRenderRD::get_singleton()->get_scene_pass();
}

/* LIGHT DATA */

void LightStorage::free_light_data() {
	if (directional_light_buffer.is_valid()) {
		RD::get_singleton()->free_rid(directional_light_buffer);
		directional_light_buffer = RID();
	}
	if (far_shadow_buffer.is_valid()) {
		RD::get_singleton()->free_rid(far_shadow_buffer);
		far_shadow_buffer = RID();
	}

	if (omni_light_buffer.is_valid()) {
		RD::get_singleton()->free_rid(omni_light_buffer);
		omni_light_buffer = RID();
	}

	if (spot_light_buffer.is_valid()) {
		RD::get_singleton()->free_rid(spot_light_buffer);
		spot_light_buffer = RID();
	}

	if (area_light_buffer.is_valid()) {
		RD::get_singleton()->free_rid(area_light_buffer);
		area_light_buffer = RID();
	}

	if (directional_lights != nullptr) {
		memdelete_arr(directional_lights);
		directional_lights = nullptr;
	}

	if (omni_lights != nullptr) {
		memdelete_arr(omni_lights);
		omni_lights = nullptr;
	}

	if (spot_lights != nullptr) {
		memdelete_arr(spot_lights);
		spot_lights = nullptr;
	}

	if (area_lights != nullptr) {
		memdelete_arr(area_lights);
		area_lights = nullptr;
	}

	if (omni_light_sort != nullptr) {
		memdelete_arr(omni_light_sort);
		omni_light_sort = nullptr;
	}

	if (spot_light_sort != nullptr) {
		memdelete_arr(spot_light_sort);
		spot_light_sort = nullptr;
	}

	if (area_light_sort != nullptr) {
		memdelete_arr(area_light_sort);
		area_light_sort = nullptr;
	}
}

void LightStorage::set_max_lights(const uint32_t p_max_lights) {
	max_lights = p_max_lights;

	uint32_t light_buffer_size = max_lights * sizeof(LightData);
	omni_lights = memnew_arr(LightData, max_lights);
	omni_light_buffer = RD::get_singleton()->storage_buffer_create(light_buffer_size);
	omni_light_sort = memnew_arr(LightInstanceDepthSort, max_lights);
	spot_lights = memnew_arr(LightData, max_lights);
	spot_light_buffer = RD::get_singleton()->storage_buffer_create(light_buffer_size);
	spot_light_sort = memnew_arr(LightInstanceDepthSort, max_lights);
	//defines += "\n#define MAX_LIGHT_DATA_STRUCTS " + itos(max_lights) + "\n";

	area_lights = memnew_arr(LightData, max_lights);
	area_light_buffer = RD::get_singleton()->storage_buffer_create(light_buffer_size);
	area_light_sort = memnew_arr(LightInstanceDepthSort, max_lights);

	max_directional_lights = RendererSceneRender::MAX_DIRECTIONAL_LIGHTS;
	uint32_t directional_light_buffer_size = max_directional_lights * sizeof(DirectionalLightData);
	directional_lights = memnew_arr(DirectionalLightData, max_directional_lights);
	directional_light_buffer = RD::get_singleton()->uniform_buffer_create(directional_light_buffer_size);
	far_shadow_data = {};
	far_shadow_buffer = RD::get_singleton()->uniform_buffer_create(sizeof(FarShadowData));
}

void LightStorage::update_light_buffers(RenderDataRD *p_render_data, const PagedArray<RID> &p_lights, const Transform3D &p_camera_transform, RID p_shadow_atlas, bool p_using_shadows, uint32_t &r_directional_light_count, uint32_t &r_positional_light_count, bool &r_directional_light_soft_shadows) {
	ForwardIDStorage *forward_id_storage = ForwardIDStorage::get_singleton();
	RendererRD::TextureStorage *texture_storage = RendererRD::TextureStorage::get_singleton();

	Transform3D inverse_transform = p_camera_transform.affine_inverse();

	r_directional_light_count = 0;
	r_positional_light_count = 0;

	omni_light_count = 0;
	spot_light_count = 0;
	area_light_count = 0;

	r_directional_light_soft_shadows = false;

	for (RID &cloud_shadow_texture : directional_cloud_shadow_textures) {
		cloud_shadow_texture = RID();
	}

	far_shadow_slot_count = 0;
	for (int32_t &slot : far_shadow_data.slot_of_light) {
		slot = -1;
	}
	for (RID(&textures)[FAR_SHADOW_TEXTURES] : directional_far_shadow_textures) {
		for (RID &texture : textures) {
			texture = RID();
		}
	}

	RendererSceneRenderRD *scene_render = RendererSceneRenderRD::get_singleton();
	const bool physical_units = scene_render->is_using_physical_light_units();
	const float exposure_norm = p_render_data->camera_attributes.is_valid() ? RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes) : 1.0f;
	const uint64_t frame_number = RSG::rasterizer->get_frame_number();
	const bool skip_dark_directional_lights = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/skip_dark_directional_lights");

	for (int i = 0; i < (int)p_lights.size(); i++) {
		LightInstance *light_instance = light_instance_owner.get_or_null(p_lights[i]);
		if (!light_instance) {
			continue;
		}
		Light *light = light_owner.get_or_null(light_instance->light);

		ERR_CONTINUE(light == nullptr);

		switch (light->type) {
			case RSE::LIGHT_DIRECTIONAL: {
				if (r_directional_light_count >= max_directional_lights || light->directional_sky_mode == RSE::LIGHT_DIRECTIONAL_SKY_MODE_SKY_ONLY) {
					continue;
				}

				DirectionalLightData &light_data = directional_lights[r_directional_light_count];

				Transform3D light_transform = light_instance->transform;

				Vector3 direction = inverse_transform.basis.xform(light_transform.basis.get_column(Vector3::AXIS_Z)).normalized();

				light_data.direction[0] = direction.x;
				light_data.direction[1] = direction.y;
				light_data.direction[2] = direction.z;

				float sign = light->negative ? -1 : 1;

				light_data.energy = light_render_energy(sign * light->param[RSE::LIGHT_PARAM_ENERGY], light->param[RSE::LIGHT_PARAM_INTENSITY], RSE::LIGHT_DIRECTIONAL, physical_units) * exposure_norm;

				Color linear_col = light->color.srgb_to_linear();
				light_data.color[0] = linear_col.r;
				light_data.color[1] = linear_col.g;
				light_data.color[2] = linear_col.b;

				if (skip_dark_directional_lights && r_directional_light_count > 0 && !light->shadow && (light_data.energy == 0.0f || (light_data.color[0] == 0.0f && light_data.color[1] == 0.0f && light_data.color[2] == 0.0f))) {
					continue;
				}

				light_data.specular = light->param[RSE::LIGHT_PARAM_SPECULAR];
				light_data.volumetric_fog_energy = light->param[RSE::LIGHT_PARAM_VOLUMETRIC_FOG_ENERGY];
				light_data.mask = light->cull_mask;

				float size = light->param[RSE::LIGHT_PARAM_SIZE];

				light_data.size = 1.0 - Math::cos(Math::deg_to_rad(size)); //angle to cosine offset

				light_data.shadow_opacity = (p_using_shadows && light->shadow)
						? light->param[RSE::LIGHT_PARAM_SHADOW_OPACITY]
						: 0.0;
				light_data.sscs_index = 0xffffffff;
				for (uint32_t j = 0; j < p_render_data->contact_shadows.size(); j++) {
					if (p_render_data->render_shadows[p_render_data->contact_shadows[j]].light == p_lights[i]) {
						light_data.sscs_index = j;
						break;
					}
				}

				directional_cloud_shadow_textures[r_directional_light_count] = light_directional_get_cloud_shadow_texture(light_instance->light);
				light_data.cloud_shadow_strength = _get_cloud_shadow(light, light_transform, p_camera_transform, light_data.cloud_shadow_u, light_data.cloud_shadow_v, &light_data.cloud_shadow_exponent, light_data.cloud_shadow_plane);

				float angular_diameter = light->param[RSE::LIGHT_PARAM_SIZE];
				if (angular_diameter > 0.0) {
					// I know tan(0) is 0, but let's not risk it with numerical precision.
					// technically this will keep expanding until reaching the sun, but all we care
					// is expand until we reach the radius of the near plane (there can't be more occluders than that)
					angular_diameter = Math::tan(Math::deg_to_rad(angular_diameter));
					if (light->shadow && light->param[RSE::LIGHT_PARAM_SHADOW_BLUR] > 0.0) {
						// Only enable PCSS-like soft shadows if blurring is enabled.
						// Otherwise, performance would decrease with no visual difference.
						r_directional_light_soft_shadows = true;
					}
				} else {
					angular_diameter = 0.0;
				}

				light_data.bake_mode = light->bake_mode;

				if (light_data.shadow_opacity > 0.001) {
					RSE::LightDirectionalShadowMode smode = light->directional_shadow_mode;

					light_data.soft_shadow_scale = light->param[RSE::LIGHT_PARAM_SHADOW_BLUR];
					light_data.softshadow_angle = angular_diameter;

					if (angular_diameter <= 0.0) {
						light_data.soft_shadow_scale *= RendererSceneRenderRD::get_singleton()->directional_shadow_quality_radius_get(); // Only use quality radius for PCF
					}

					int limit = smode == RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL ? 0 : (smode == RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_2_SPLITS ? 1 : 3);
					light_data.blend_splits = (smode != RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL) && light->directional_blend_splits;
					light_data.split_blend_start = 1.0f - CLAMP(GLOBAL_GET_CACHED(float, "rendering/lights_and_shadows/directional_shadow/split_blend_part"), 0.01f, 1.0f);
					light_data.fade_by_distance = GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/fade_by_distance") && !p_render_data->scene_data->cam_orthogonal && !p_render_data->reflection_probe.is_valid();
					if (has_round_directional_zones(RendererSceneRenderRD::get_singleton()->directional_shadow_static_cache_supported(), p_render_data->scene_data->cam_orthogonal, p_render_data->scene_data->view_count, p_render_data->reflection_probe.is_valid())) {
						light_data.fade_by_distance |= DIRECTIONAL_ROUND_ZONES;
					}
					for (int j = 0; j < 4; j++) {
						Rect2 atlas_rect = light_instance->shadow_transform[j].atlas_rect;
						Projection correction;
						correction.set_depth_correction(false, true, false);
						Projection matrix = correction * light_instance->shadow_transform[j].camera;
						float split = j <= limit ? light_instance->shadow_transform[j].split : 0;

						Projection bias;
						bias.set_light_bias();
						Projection rectm;
						rectm.set_light_atlas_rect(atlas_rect);

						Transform3D modelview = (inverse_transform * light_instance->shadow_transform[j].transform).inverse();

						Projection shadow_mtx = rectm * bias * matrix * modelview;
						light_data.shadow_split_offsets[j] = split;
						const float bias_scale = light_instance->shadow_transform[j].bias_scale * MAX(light_data.soft_shadow_scale, 1.0f);
						light_data.shadow_bias[j] = light->param[RSE::LIGHT_PARAM_SHADOW_BIAS] / 100.0 * bias_scale;
						light_data.shadow_normal_bias[j] = light->param[RSE::LIGHT_PARAM_SHADOW_NORMAL_BIAS] * light_instance->shadow_transform[j].shadow_texel_size;
						light_data.shadow_transmittance_bias[j] = light->param[RSE::LIGHT_PARAM_TRANSMITTANCE_BIAS] / 100.0 * bias_scale;
						light_data.shadow_z_range[j] = light_instance->shadow_transform[j].farplane;
						light_data.shadow_range_begin[j] = light_instance->shadow_transform[j].range_begin;
						RendererRD::MaterialStorage::store_camera(shadow_mtx, light_data.shadow_matrices[j]);

						Vector2 uv_scale = light_instance->shadow_transform[j].uv_scale;
						uv_scale *= atlas_rect.size; //adapt to atlas size
						switch (j) {
							case 0: {
								light_data.uv_scale1[0] = uv_scale.x;
								light_data.uv_scale1[1] = uv_scale.y;
							} break;
							case 1: {
								light_data.uv_scale2[0] = uv_scale.x;
								light_data.uv_scale2[1] = uv_scale.y;
							} break;
							case 2: {
								light_data.uv_scale3[0] = uv_scale.x;
								light_data.uv_scale3[1] = uv_scale.y;
							} break;
							case 3: {
								light_data.uv_scale4[0] = uv_scale.x;
								light_data.uv_scale4[1] = uv_scale.y;
							} break;
						}
					}

					float fade_start = light->param[RSE::LIGHT_PARAM_SHADOW_FADE_START];
					light_data.fade_from = -light_data.shadow_split_offsets[limit] * MIN(fade_start, 0.999); //using 1.0 would break smoothstep
					light_data.fade_to = -light_data.shadow_split_offsets[limit];
					if (p_render_data->reflection_probe.is_valid()) {
						float shadow_max = light->param[RSE::LIGHT_PARAM_SHADOW_MAX_DISTANCE];
						float fade_end = shadow_max > 0.0 ? MAX(light_data.shadow_split_offsets[limit], shadow_max) : light_data.shadow_split_offsets[limit] * 2.0;
						light_data.fade_from = -fade_end * MIN(fade_start, 0.999);
						light_data.fade_to = -fade_end;
					}
				}

				far_shadow_data.slot_of_light[r_directional_light_count] = _far_shadow_slot(light, light_data, p_camera_transform);

				r_directional_light_count++;
			} break;
			case RSE::LIGHT_OMNI: {
				if (omni_light_count >= max_lights) {
					continue;
				}

				Transform3D light_transform = light_instance->transform;
				const real_t distance = p_camera_transform.origin.distance_to(light_transform.origin);

				if (light->distance_fade) {
					const float fade_begin = light->distance_fade_begin;
					const float fade_length = light->distance_fade_length;

					if (distance > fade_begin) {
						if (distance > fade_begin + fade_length) {
							// Out of range, don't draw this light to improve performance.
							continue;
						}
					}
				}

				omni_light_sort[omni_light_count].light_instance = light_instance;
				omni_light_sort[omni_light_count].light = light;
				omni_light_sort[omni_light_count].depth = distance;
				omni_light_count++;
			} break;
			case RSE::LIGHT_SPOT: {
				if (spot_light_count >= max_lights) {
					continue;
				}

				Transform3D light_transform = light_instance->transform;
				const real_t distance = p_camera_transform.origin.distance_to(light_transform.origin);

				if (light->distance_fade) {
					const float fade_begin = light->distance_fade_begin;
					const float fade_length = light->distance_fade_length;

					if (distance > fade_begin) {
						if (distance > fade_begin + fade_length) {
							// Out of range, don't draw this light to improve performance.
							continue;
						}
					}
				}

				spot_light_sort[spot_light_count].light_instance = light_instance;
				spot_light_sort[spot_light_count].light = light;
				spot_light_sort[spot_light_count].depth = distance;
				spot_light_count++;
			} break;
			case RSE::LIGHT_AREA: {
				if (area_light_count >= max_lights) {
					continue;
				}

				Transform3D light_transform = light_instance->transform;
				const real_t distance = p_camera_transform.origin.distance_to(light_transform.origin);

				if (light->distance_fade) {
					const float fade_begin = light->distance_fade_begin;
					const float fade_length = light->distance_fade_length;

					if (distance > fade_begin) {
						if (distance > fade_begin + fade_length) {
							// Out of range, don't draw this light, to improve performance.
							continue;
						}
					}
				}

				area_light_sort[area_light_count].light_instance = light_instance;
				area_light_sort[area_light_count].light = light;
				area_light_sort[area_light_count].depth = distance;
				area_light_count++;
			}
		}

		light_instance->last_pass = frame_number;
	}

	if (omni_light_count) {
		SortArray<LightInstanceDepthSort> sorter;
		sorter.sort(omni_light_sort, omni_light_count);
	}

	if (spot_light_count) {
		SortArray<LightInstanceDepthSort> sorter;
		sorter.sort(spot_light_sort, spot_light_count);
	}

	if (area_light_count) {
		SortArray<LightInstanceDepthSort> sorter;
		sorter.sort(area_light_sort, area_light_count);
	}

	bool using_forward_ids = forward_id_storage->uses_forward_ids();
	const bool has_shadow_atlas = p_using_shadows && owns_shadow_atlas(p_shadow_atlas);
	const float shadows_quality_radius = scene_render->shadows_quality_radius_get();

#ifdef MODULE_GARDENCORE_ENABLED
	const bool direct_lights_enabled = !using_forward_ids && GLOBAL_GET_CACHED(bool, "rendering/global_illumination/direct/enabled") && garden_ray_scene_is_needed();
	const bool track_direct_lights = direct_lights_enabled && p_render_data->reflection_probe.is_null();
	if (!direct_lights_enabled) {
		direct_lights.clear();
	} else if (track_direct_lights) {
		direct_lights.begin_frame(RSG::rasterizer->get_frame_number());
	}
#endif

	for (uint32_t i = 0; i < (omni_light_count + spot_light_count + area_light_count); i++) {
		uint32_t index;
		LightData *light_data_ptr;
		RSE::LightType type;
		LightInstance *light_instance;
		Light *light;
		real_t distance;

		if (i >= omni_light_count + spot_light_count) {
			index = i - (omni_light_count + spot_light_count);
			light_data_ptr = &area_lights[index];
			type = RSE::LIGHT_AREA;
			light_instance = area_light_sort[index].light_instance;
			light = area_light_sort[index].light;
			distance = area_light_sort[index].depth;
		} else if (i >= omni_light_count) {
			index = i - (omni_light_count);
			light_data_ptr = &spot_lights[index];
			type = RSE::LIGHT_SPOT;
			light_instance = spot_light_sort[index].light_instance;
			light = spot_light_sort[index].light;
			distance = spot_light_sort[index].depth;
		} else {
			index = i;
			light_data_ptr = &omni_lights[index];
			type = RSE::LIGHT_OMNI;
			light_instance = omni_light_sort[index].light_instance;
			light = omni_light_sort[index].light;
			distance = omni_light_sort[index].depth;
		}

		if (using_forward_ids) {
			ForwardIDType forward_id_type = _light_type_to_forward_id_type(light_instance->light_type);
			forward_id_storage->map_forward_id(forward_id_type, light_instance->forward_id, index, light_instance->last_pass);
		}

		LightData &light_data = *light_data_ptr;
		Transform3D light_transform = light_instance->transform;

		float sign = light->negative ? -1 : 1;
		Color linear_col = light->color.srgb_to_linear();

		light_data.attenuation = light->param[RSE::LIGHT_PARAM_ATTENUATION];

		// Reuse fade begin, fade length and distance for shadow LOD determination later.
		float fade_begin = 0.0;
		float fade_shadow = 0.0;
		float fade_length = 0.0;

		float fade = 1.0;
		float shadow_opacity_fade = 1.0;
		if (light->distance_fade) {
			fade_begin = light->distance_fade_begin;
			fade_shadow = light->distance_fade_shadow;
			fade_length = light->distance_fade_length;

			// Use `smoothstep()` to make opacity changes more gradual and less noticeable to the player.
			if (distance > fade_begin) {
				fade = Math::smoothstep(0.0f, 1.0f, 1.0f - float(distance - fade_begin) / fade_length);
			}

			if (distance > fade_shadow) {
				shadow_opacity_fade = Math::smoothstep(0.0f, 1.0f, 1.0f - float(distance - fade_shadow) / fade_length);
			}
		}

		float energy = light_render_energy(sign * light->param[RSE::LIGHT_PARAM_ENERGY] * fade, light->param[RSE::LIGHT_PARAM_INTENSITY], type, physical_units) * exposure_norm;

		light_data.color[0] = linear_col.r * energy;
		light_data.color[1] = linear_col.g * energy;
		light_data.color[2] = linear_col.b * energy;
		light_data.specular_amount = (type == RSE::LIGHT_AREA) ? light->param[RSE::LIGHT_PARAM_SPECULAR] : (light->param[RSE::LIGHT_PARAM_SPECULAR] * 2.0);
		light_data.volumetric_fog_energy = light->param[RSE::LIGHT_PARAM_VOLUMETRIC_FOG_ENERGY];
		light_data.bake_mode = light->bake_mode;

		float radius = MAX(0.001, light->param[RSE::LIGHT_PARAM_RANGE]);
		light_data.inv_radius = 1.0 / radius;
		Vector2 area_size = light->area_size;
		Vector3 pos = inverse_transform.xform(light_transform.origin);
		light_data.position[0] = pos.x;
		light_data.position[1] = pos.y;
		light_data.position[2] = pos.z;

		if (type != RSE::LIGHT_OMNI) {
			Vector3 direction = inverse_transform.basis.xform(-light_transform.basis.get_column(Vector3::AXIS_Z)).normalized();

			light_data.direction[0] = direction.x;
			light_data.direction[1] = direction.y;
			light_data.direction[2] = direction.z;
		}

		float size = light->param[RSE::LIGHT_PARAM_SIZE];

		light_data.size = size;

		float spot_angle = light->param[RSE::LIGHT_PARAM_SPOT_ANGLE];
		if (type == RSE::LIGHT_SPOT) {
			light_data.inv_spot_attenuation = 1.0f / light->param[RSE::LIGHT_PARAM_SPOT_ATTENUATION];
			light_data.cos_spot_angle = Math::cos(Math::deg_to_rad(spot_angle));
		} else if (type == RSE::LIGHT_AREA) {
			light_data.cos_spot_angle = 0.0f;
			Vector3 area_vec_a = inverse_transform.basis.xform(light_transform.basis.get_column(Vector3::AXIS_X)).normalized() * area_size.x;
			Vector3 area_vec_b = inverse_transform.basis.xform(light_transform.basis.get_column(Vector3::AXIS_Y)).normalized() * area_size.y;

			light_data.area_width[0] = area_vec_a.x;
			light_data.area_width[1] = area_vec_a.y;
			light_data.area_width[2] = area_vec_a.z;

			light_data.area_height[0] = area_vec_b.x;
			light_data.area_height[1] = area_vec_b.y;
			light_data.area_height[2] = area_vec_b.z;
			light_data.inv_spot_attenuation = 1.0 / (radius + area_size.length() / 2.0); // center range

			if (light->area_normalize_energy) {
				// normalization to make larger lights output same amount of light as smaller lights with same energy
				float surface_area = area_size.x * area_size.y;
				if (surface_area > 0.0f) {
					light_data.color[0] /= surface_area;
					light_data.color[1] /= surface_area;
					light_data.color[2] /= surface_area;
				}
			}
		}
		light_data.mask = light->cull_mask;

		light_data.flags = 0;
#ifdef MODULE_GARDENCORE_ENABLED
		if (track_direct_lights && DirectLightTable::owns(light->direct.owned, type == RSE::LIGHT_AREA, light->cull_mask, energy, light->projector.is_valid())) {
			DirectLightTable::Lamp lamp;
			lamp.position = light_transform.origin;
			lamp.range = radius;
			lamp.movement = light->direct.movement;
			lamp.size = light->direct.resolved_size(size);
			lamp.caster_mask = light->shadow_caster_mask;
			lamp.type = type;
			lamp.clearance = light->direct.clearance;
			float mean_energy = energy;
			if (light->direct.mean_energy >= 0.0f) {
				mean_energy = light_render_energy(sign * light->direct.mean_energy * fade, light->param[RSE::LIGHT_PARAM_INTENSITY], type, RendererSceneRenderRD::get_singleton()->is_using_physical_light_units());
				if (p_render_data->camera_attributes.is_valid()) {
					mean_energy *= RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes);
				}
			}
			lamp.mean_color[0] = linear_col.r * mean_energy;
			lamp.mean_color[1] = linear_col.g * mean_energy;
			lamp.mean_color[2] = linear_col.b * mean_energy;
			lamp.shell_count = light->direct.shell_count;
			for (uint32_t k = 0; k < lamp.shell_count; k++) {
				lamp.shell_instance[k] = light->direct.shell_instance[k];
				lamp.shell_surface[k] = light->direct.shell_surface[k];
				uint32_t offset = 0;
				uint32_t count = 0;
				if (garden_ray_scene_shell_material_range(lamp.shell_instance[k], offset, count)) {
					lamp.resolved |= 1u << k;
				}
			}
			light_data.flags = DirectLightTable::pack_flags(direct_lights.observe(light_instance->self, lamp), shadow_opacity_fade);
		}
#endif

		light_data.sscs_index = 0xffffffff;
		for (uint32_t j = 0; j < p_render_data->local_contact_shadows.size(); j++) {
			if (p_render_data->local_contact_shadows[j] == light_instance->self) {
				light_data.sscs_index = p_render_data->contact_shadows.size() + j;
				break;
			}
		}

		light_data.atlas_rect[0] = 0;
		light_data.atlas_rect[1] = 0;
		light_data.atlas_rect[2] = 0;
		light_data.atlas_rect[3] = 0;

		RID projector = light->projector;

		if (projector.is_valid() && type != RSE::LIGHT_AREA) {
			Rect2 rect = texture_storage->decal_atlas_get_texture_rect(projector);

			if (type == RSE::LIGHT_SPOT) {
				light_data.projector_rect[0] = rect.position.x;
				light_data.projector_rect[1] = rect.position.y + rect.size.height; //flip because shadow is flipped
				light_data.projector_rect[2] = rect.size.width;
				light_data.projector_rect[3] = -rect.size.height;
			} else {
				light_data.projector_rect[0] = rect.position.x;
				light_data.projector_rect[1] = rect.position.y;
				light_data.projector_rect[2] = rect.size.width;
				light_data.projector_rect[3] = rect.size.height * 0.5; //used by dp, so needs to be half
			}
		} else {
			light_data.projector_rect[0] = 0;
			light_data.projector_rect[1] = 0;
			light_data.projector_rect[2] = 0;
			light_data.projector_rect[3] = 0;
		}

		RID area_texture = light->area_texture;
		if (area_texture.is_valid() && type == RSE::LIGHT_AREA) {
			Rect2 rect = texture_storage->area_light_atlas_get_texture_rect(area_texture);
			light_data.projector_rect[0] = rect.position.x;
			light_data.projector_rect[1] = rect.position.y;
			light_data.projector_rect[2] = rect.size.width;
			light_data.projector_rect[3] = rect.size.height;
			Size2i texture_size = (rect.size * texture_storage->area_light_atlas_get_size()).ceil();
			light_data.cos_spot_angle = MIN(Math::floor(Math::log2(MAX(MIN(texture_size.x, texture_size.y), 1.0f))), texture_storage->area_light_atlas_get_mipmaps()) - 1.0f; // max mipmaps
		}

		const bool needs_shadow =
				has_shadow_atlas &&
				shadow_atlas_owns_light_instance(p_shadow_atlas, light_instance->self) &&
				light->shadow;

		bool in_shadow_range = true;
		if (needs_shadow && light->distance_fade) {
			if (distance > light->distance_fade_shadow + light->distance_fade_length) {
				// Out of range, don't draw shadows to improve performance.
				in_shadow_range = false;
			}
		}

		const bool has_shadow = needs_shadow && in_shadow_range;
		const bool has_projector = projector.is_valid();

		Projection cm;

		// We only calculate the projector/shadow transform matrix if either feature requires it
		if (has_shadow || has_projector) {
			if (type == RSE::LIGHT_OMNI || type == RSE::LIGHT_AREA) {
				Transform3D proj = (inverse_transform * light_transform).inverse();
				RendererRD::MaterialStorage::store_transform(proj, light_data.shadow_matrix);
			} else if (type == RSE::LIGHT_SPOT) {
				Transform3D modelview = (inverse_transform * light_transform).inverse();
				Projection bias;
				bias.set_light_bias();

				Projection correction;
				correction.set_depth_correction(false, true, false);

				if (has_shadow) {
					cm = light_instance->shadow_transform[0].camera;
				} else {
					// Fallback projection when shadow map is inactive
					cm.set_perspective(spot_angle * 2.0, 1.0, 0.05, radius);
				}

				cm = correction * cm;

				Projection shadow_mtx = bias * cm * modelview;
				RendererRD::MaterialStorage::store_camera(shadow_mtx, light_data.shadow_matrix);
			}
		}

		// We should populate shadow atlas properties only when active shadows are rendered
		if (has_shadow) {
			light_data.shadow_opacity = light->param[RSE::LIGHT_PARAM_SHADOW_OPACITY] * shadow_opacity_fade;

			float shadow_texel_size = light_instance_get_shadow_texel_size(light_instance->self, p_shadow_atlas);
			light_data.shadow_normal_bias = light->param[RSE::LIGHT_PARAM_SHADOW_NORMAL_BIAS] * shadow_texel_size * 10.0;

			if (type == RSE::LIGHT_SPOT) {
				light_data.shadow_bias = light->param[RSE::LIGHT_PARAM_SHADOW_BIAS] / 100.0;
			} else { //omni or area
				light_data.shadow_bias = light->param[RSE::LIGHT_PARAM_SHADOW_BIAS];
			}

			light_data.transmittance_bias = light->param[RSE::LIGHT_PARAM_TRANSMITTANCE_BIAS];

			Vector2i omni_offset;
			Rect2 rect = light_instance_get_shadow_atlas_rect(light_instance->self, p_shadow_atlas, omni_offset);

			light_data.atlas_rect[0] = rect.position.x;
			light_data.atlas_rect[1] = rect.position.y;
			light_data.atlas_rect[2] = rect.size.width;
			light_data.atlas_rect[3] = rect.size.height;

			light_data.soft_shadow_scale = light->param[RSE::LIGHT_PARAM_SHADOW_BLUR];

			if (type == RSE::LIGHT_OMNI) {
				if (size > 0.0 && light_data.soft_shadow_scale > 0.0) {
					// Only enable PCSS-like soft shadows if blurring is enabled.
					// Otherwise, performance would decrease with no visual difference.
					light_data.soft_shadow_size = size;
				} else {
					light_data.soft_shadow_size = 0.0;
					light_data.soft_shadow_scale *= shadows_quality_radius;
				}

				light_data.direction[0] = omni_offset.x * float(rect.size.width);
				light_data.direction[1] = omni_offset.y * float(rect.size.height);
			} else if (type == RSE::LIGHT_AREA) {
				if (light_data.size > 0.0 && light_data.soft_shadow_scale > 0.0) {
					// Only enable PCSS-like soft shadows if blurring is enabled.
					// Otherwise, performance would decrease with no visual difference.
					light_data.soft_shadow_size = light_data.size;
				} else {
					light_data.soft_shadow_size = 0.0;
					light_data.soft_shadow_scale *= shadows_quality_radius;
				}
			} else if (type == RSE::LIGHT_SPOT) {
				if (size > 0.0 && light_data.soft_shadow_scale > 0.0) {
					// Only enable PCSS-like soft shadows if blurring is enabled.
					// Otherwise, performance would decrease with no visual difference.
					float half_np = cm.get_z_near() * Math::tan(Math::deg_to_rad(spot_angle));
					light_data.soft_shadow_size = (size * 0.5 / radius) / (half_np / cm.get_z_near()) * rect.size.width;
				} else {
					light_data.soft_shadow_size = 0.0;
					light_data.soft_shadow_scale *= shadows_quality_radius;
				}
				light_data.shadow_bias *= MAX(light_data.soft_shadow_scale, 1.0f);
			}
		} else {
			light_data.shadow_opacity = 0.0;
		}

		light_instance->cull_mask = light->cull_mask;

		// hook for subclass to do further processing.
		RendererSceneRenderRD::get_singleton()->setup_added_light(type, light_transform, radius, spot_angle, area_size);

		r_positional_light_count++;
	}

	//update without barriers
	if (omni_light_count) {
		RD::get_singleton()->buffer_update(omni_light_buffer, 0, sizeof(LightData) * omni_light_count, omni_lights);
	}

	if (spot_light_count) {
		RD::get_singleton()->buffer_update(spot_light_buffer, 0, sizeof(LightData) * spot_light_count, spot_lights);
	}

	if (area_light_count) {
		RD::get_singleton()->buffer_update(area_light_buffer, 0, sizeof(LightData) * area_light_count, area_lights);
	}

	if (r_directional_light_count) {
		RD::get_singleton()->buffer_update(directional_light_buffer, 0, sizeof(DirectionalLightData) * r_directional_light_count, directional_lights);
	}

	if (far_shadow_slot_count) {
		RD::get_singleton()->buffer_update(far_shadow_buffer, 0, sizeof(FarShadowData), &far_shadow_data);
	}

	p_render_data->water_omni_light_count = omni_light_count;
	p_render_data->water_spot_light_count = spot_light_count;
	p_render_data->water_area_light_count = area_light_count;
	p_render_data->water_lighting_ready = true;
}

/* REFLECTION PROBE */

RID LightStorage::reflection_probe_allocate() {
	return reflection_probe_owner.allocate_rid();
}

void LightStorage::reflection_probe_initialize(RID p_reflection_probe) {
	reflection_probe_owner.initialize_rid(p_reflection_probe, ReflectionProbe());
}

void LightStorage::reflection_probe_free(RID p_rid) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_rid);
	reflection_probe->dependency.deleted_notify(p_rid);
	reflection_probe_owner.free(p_rid);
}

void LightStorage::reflection_probe_set_update_mode(RID p_probe, RSE::ReflectionProbeUpdateMode p_mode) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->update_mode = p_mode;
	reflection_probe->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_REFLECTION_PROBE);
}

void LightStorage::reflection_probe_set_intensity(RID p_probe, float p_intensity) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->intensity = p_intensity;
}

void LightStorage::reflection_probe_set_blend_distance(RID p_probe, float p_blend_distance) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->blend_distance = p_blend_distance;
}

void LightStorage::reflection_probe_set_priority(RID p_probe, int p_priority) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->priority = p_priority;
}

void LightStorage::reflection_probe_set_ambient_mode(RID p_probe, RSE::ReflectionProbeAmbientMode p_mode) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->ambient_mode = p_mode;
}

void LightStorage::reflection_probe_set_ambient_color(RID p_probe, const Color &p_color) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->ambient_color = p_color;
}

void LightStorage::reflection_probe_set_ambient_energy(RID p_probe, float p_energy) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->ambient_color_energy = p_energy;
}

void LightStorage::reflection_probe_set_max_distance(RID p_probe, float p_distance) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->max_distance = p_distance;

	reflection_probe->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_REFLECTION_PROBE);
}

void LightStorage::reflection_probe_set_size(RID p_probe, const Vector3 &p_size) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	if (reflection_probe->size == p_size) {
		return;
	}
	reflection_probe->size = p_size;
	reflection_probe->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_REFLECTION_PROBE);
}

void LightStorage::reflection_probe_set_origin_offset(RID p_probe, const Vector3 &p_offset) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->origin_offset = p_offset;
	reflection_probe->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_REFLECTION_PROBE);
}

void LightStorage::reflection_probe_set_as_interior(RID p_probe, bool p_enable) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->interior = p_enable;
	reflection_probe->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_REFLECTION_PROBE);
}

void LightStorage::reflection_probe_set_enable_box_projection(RID p_probe, bool p_enable) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->box_projection = p_enable;
}

void LightStorage::reflection_probe_set_enable_shadows(RID p_probe, bool p_enable) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->enable_shadows = p_enable;
	reflection_probe->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_REFLECTION_PROBE);
}

void LightStorage::reflection_probe_set_cull_mask(RID p_probe, uint32_t p_layers) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->cull_mask = p_layers;
	reflection_probe->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_REFLECTION_PROBE);
}

void LightStorage::reflection_probe_set_reflection_mask(RID p_probe, uint32_t p_layers) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->reflection_mask = p_layers;
	reflection_probe->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_REFLECTION_PROBE);
}

void LightStorage::reflection_probe_set_resolution(RID p_probe, int p_resolution) {
	WARN_PRINT_ONCE("reflection_probe_set_resolution is not available in Godot 4. ReflectionProbe size is configured in the project settings with the rendering/reflections/reflection_atlas/reflection_size setting.");
}

void LightStorage::reflection_probe_set_mesh_lod_threshold(RID p_probe, float p_ratio) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->mesh_lod_threshold = p_ratio;

	reflection_probe->dependency.changed_notify(Dependency::DEPENDENCY_CHANGED_REFLECTION_PROBE);
}

void LightStorage::reflection_probe_set_baked_exposure(RID p_probe, float p_exposure) {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL(reflection_probe);

	reflection_probe->baked_exposure = p_exposure;
}

AABB LightStorage::reflection_probe_get_aabb(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, AABB());

	AABB aabb;
	aabb.position = -reflection_probe->size / 2;
	aabb.size = reflection_probe->size;

	return aabb;
}

RSE::ReflectionProbeUpdateMode LightStorage::reflection_probe_get_update_mode(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, RSE::REFLECTION_PROBE_UPDATE_ALWAYS);

	return reflection_probe->update_mode;
}

uint32_t LightStorage::reflection_probe_get_cull_mask(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, 0);

	return reflection_probe->cull_mask;
}

uint32_t LightStorage::reflection_probe_get_reflection_mask(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, 0);

	return reflection_probe->reflection_mask;
}

Vector3 LightStorage::reflection_probe_get_size(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, Vector3());

	return reflection_probe->size;
}

Vector3 LightStorage::reflection_probe_get_origin_offset(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, Vector3());

	return reflection_probe->origin_offset;
}

bool LightStorage::reflection_probe_renders_shadows(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, false);

	return reflection_probe->enable_shadows;
}

float LightStorage::reflection_probe_get_origin_max_distance(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, 0);

	return reflection_probe->max_distance;
}

float LightStorage::reflection_probe_get_mesh_lod_threshold(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, 0);

	return reflection_probe->mesh_lod_threshold;
}

float LightStorage::reflection_probe_get_baked_exposure(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, 1.0);

	return reflection_probe->baked_exposure;
}

float LightStorage::reflection_probe_get_intensity(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, 0);

	return reflection_probe->intensity;
}

int LightStorage::reflection_probe_get_priority(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, 0);

	return reflection_probe->priority;
}

float LightStorage::reflection_probe_get_blend_distance(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, 0);

	return reflection_probe->blend_distance;
}

bool LightStorage::reflection_probe_is_interior(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, false);

	return reflection_probe->interior;
}

bool LightStorage::reflection_probe_is_box_projection(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, false);

	return reflection_probe->box_projection;
}

RSE::ReflectionProbeAmbientMode LightStorage::reflection_probe_get_ambient_mode(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, RSE::REFLECTION_PROBE_AMBIENT_DISABLED);
	return reflection_probe->ambient_mode;
}

Color LightStorage::reflection_probe_get_ambient_color(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, Color());

	return reflection_probe->ambient_color;
}
float LightStorage::reflection_probe_get_ambient_color_energy(RID p_probe) const {
	const ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, 0);

	return reflection_probe->ambient_color_energy;
}

Dependency *LightStorage::reflection_probe_get_dependency(RID p_probe) const {
	ReflectionProbe *reflection_probe = reflection_probe_owner.get_or_null(p_probe);
	ERR_FAIL_NULL_V(reflection_probe, nullptr);

	return &reflection_probe->dependency;
}

/* REFLECTION ATLAS */

RID LightStorage::reflection_atlas_create() {
	ReflectionAtlas ra;
	ra.count = GLOBAL_GET("rendering/reflections/reflection_atlas/reflection_count");
	ra.size = GLOBAL_GET("rendering/reflections/reflection_atlas/reflection_size");
	ra.cluster_builder = nullptr;

	return reflection_atlas_owner.make_rid(ra);
}

void LightStorage::reflection_atlas_free(RID p_ref_atlas) {
	reflection_atlas_set_size(p_ref_atlas, 0, 0);
	ReflectionAtlas *ra = reflection_atlas_owner.get_or_null(p_ref_atlas);
	memdelete(ra->cluster_builder);
	reflection_atlas_owner.free(p_ref_atlas);
}

void LightStorage::_reflection_atlas_clear(ReflectionAtlas *p_reflection_atlas) {
	RD::get_singleton()->free_rid(p_reflection_atlas->reflection);
	p_reflection_atlas->reflection = RID();

	RD::get_singleton()->free_rid(p_reflection_atlas->color_buffer);
	p_reflection_atlas->color_buffer = RID();

	RD::get_singleton()->free_rid(p_reflection_atlas->depth_fb);
	p_reflection_atlas->depth_fb = RID();

	RD::get_singleton()->free_rid(p_reflection_atlas->depth_buffer);
	p_reflection_atlas->depth_buffer = RID();

	for (int i = 0; i < p_reflection_atlas->reflections.size(); i++) {
		p_reflection_atlas->reflections.write[i].data.clear_reflection_data();
		if (p_reflection_atlas->reflections[i].owner.is_null()) {
			continue;
		}

		reflection_probe_release_atlas_index(p_reflection_atlas->reflections[i].owner);
	}

	p_reflection_atlas->reflections.clear();
}

void LightStorage::reflection_atlas_set_size(RID p_ref_atlas, int p_reflection_size, int p_reflection_count) {
	ReflectionAtlas *ra = reflection_atlas_owner.get_or_null(p_ref_atlas);
	ERR_FAIL_NULL(ra);

	if (ra->size == p_reflection_size && ra->count == p_reflection_count) {
		return; //no changes
	}

	ra->size = p_reflection_size;
	ra->count = p_reflection_count;

	if (ra->cluster_builder && ra->size > 0) {
		// only if we're using our cluster
		ra->cluster_builder->setup(Size2i(ra->size, ra->size), max_cluster_elements, RID(), RID(), RID());
	}

	if (ra->reflection.is_valid()) {
		_reflection_atlas_clear(ra);
	}

	if (ra->render_buffers.is_valid()) {
		ra->render_buffers->cleanup();
	}
}

int LightStorage::reflection_atlas_get_size(RID p_ref_atlas) const {
	ReflectionAtlas *ra = reflection_atlas_owner.get_or_null(p_ref_atlas);
	ERR_FAIL_NULL_V(ra, 0);

	return ra->size;
}

/* REFLECTION PROBE INSTANCE */

RID LightStorage::reflection_probe_instance_create(RID p_probe) {
	ReflectionProbeInstance rpi;
	rpi.probe = p_probe;
	rpi.forward_id = ForwardIDStorage::get_singleton()->allocate_forward_id(FORWARD_ID_TYPE_REFLECTION_PROBE);

	return reflection_probe_instance_owner.make_rid(rpi);
}

void LightStorage::reflection_probe_instance_free(RID p_instance) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ForwardIDStorage::get_singleton()->free_forward_id(FORWARD_ID_TYPE_REFLECTION_PROBE, rpi->forward_id);
	reflection_probe_release_atlas_index(p_instance);
	reflection_probe_instance_owner.free(p_instance);
}

void LightStorage::reflection_probe_instance_set_transform(RID p_instance, const Transform3D &p_transform) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(rpi);

	rpi->transform = p_transform;
	rpi->dirty = true;
}

bool LightStorage::reflection_probe_has_atlas_index(RID p_instance) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(rpi, false);

	if (rpi->atlas.is_null()) {
		return false;
	}

	return rpi->render_index >= 0;
}

void LightStorage::reflection_probe_release_atlas_index(RID p_instance) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(rpi);

	if (rpi->atlas.is_null()) {
		return; //nothing to release
	}
	ReflectionAtlas *atlas = reflection_atlas_owner.get_or_null(rpi->atlas);
	ERR_FAIL_NULL(atlas);
	const int indices[2] = { rpi->atlas_index, rpi->render_index };
	for (const int index : indices) {
		if (index >= 0 && index < atlas->reflections.size() && atlas->reflections[index].owner == p_instance) {
			atlas->reflections.write[index].owner = RID();
		}
	}

	// TODO investigate if this is enough? shouldn't we be freeing our textures and framebuffers?

	if (rpi->rendering) {
		// We were cancelled mid rendering, trigger refresh.
		rpi->rendering = false;
		rpi->dirty = true;
		rpi->processing_layer = 1;
	}

	rpi->atlas_index = -1;
	rpi->render_index = -1;
	rpi->atlas = RID();
}

bool LightStorage::reflection_probe_instance_needs_redraw(RID p_instance) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(rpi, false);

	if (rpi->rendering) {
		return false;
	}

	if (rpi->dirty) {
		return true;
	}

	if (LightStorage::get_singleton()->reflection_probe_get_update_mode(rpi->probe) == RSE::REFLECTION_PROBE_UPDATE_ALWAYS) {
		return true;
	}

	return rpi->atlas_index == -1;
}

bool LightStorage::reflection_probe_instance_has_reflection(RID p_instance) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(rpi, false);

	return rpi->atlas.is_valid() && rpi->atlas_index >= 0;
}

int LightStorage::_reflection_atlas_find_slot(ReflectionAtlas *p_reflection_atlas) {
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	int lru = -1;
	uint64_t lru_pass = 0;
	for (int i = 0; i < p_reflection_atlas->reflections.size(); i++) {
		if (i == p_reflection_atlas->staging_index) {
			continue;
		}
		const ReflectionProbeInstance *owner = reflection_probe_instance_owner.get_or_null(p_reflection_atlas->reflections[i].owner);
		if (!owner) {
			return i;
		}
		// Must not evict a capture in flight or one that a view sampled last frame.
		if (!owner->rendering && owner->last_pass + 1 < frame && (lru < 0 || owner->last_pass < lru_pass)) {
			lru = i;
			lru_pass = owner->last_pass;
		}
	}
	if (lru >= 0) {
		reflection_probe_release_atlas_index(p_reflection_atlas->reflections[lru].owner);
	}
	return lru;
}

bool LightStorage::reflection_probe_instance_begin_render(RID p_instance, RID p_reflection_atlas) {
	ReflectionAtlas *atlas = reflection_atlas_owner.get_or_null(p_reflection_atlas);

	ERR_FAIL_NULL_V(atlas, false);

	ERR_FAIL_COND_V_MSG(atlas->size < 2, false, "Attempted to render to a reflection atlas of invalid resolution.");
	ERR_FAIL_COND_V_MSG(atlas->count < 1, false, "Attempted to render to a reflection atlas of size < 1.");

	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(rpi, false);

	if (atlas->render_buffers.is_null()) {
		atlas->render_buffers.instantiate();
	}

	RD::get_singleton()->draw_command_begin_label("Reflection Probe Render");

	const bool update_always = LightStorage::get_singleton()->reflection_probe_get_update_mode(rpi->probe) == RSE::REFLECTION_PROBE_UPDATE_ALWAYS;
	if (update_always && atlas->reflection.is_valid() && atlas->size != 256) {
		WARN_PRINT("ReflectionProbes set to UPDATE_ALWAYS must have an atlas size of 256. Please update the atlas size in the ProjectSettings.");
		reflection_atlas_set_size(p_reflection_atlas, 256, atlas->count);
	}

	// Reflection atlas only allows recreating the texture at a lower resolution when going from not real time to real time,
	// but not the other way around. This can lead to situations where the reflection atlas will be stuck on a lower resolution
	// even if no real-time probes are present. This is intentional behavior until a future solution can accommodate for both
	// quality levels being used simultaneously.
	const int required_real_time_mipmaps = 7;
	const bool switched_to_real_time = !atlas->update_always && update_always && atlas->reflection.is_valid();
	const bool real_time_mipmaps_different = update_always && atlas->reflection.is_valid() && atlas->reflections[0].data.layers[0].mipmaps.size() != required_real_time_mipmaps;
	if (switched_to_real_time || real_time_mipmaps_different) {
		_reflection_atlas_clear(atlas);
	}

	if (atlas->reflection.is_null()) {
		RendererRD::CopyEffects *copy_effects = RendererRD::CopyEffects::get_singleton();
		ERR_FAIL_NULL_V_MSG(copy_effects, false, "Effects haven't been initialized");

		int mipmaps = MIN(RendererSceneRenderRD::get_singleton()->get_sky()->roughness_layers, Image::get_image_required_mipmaps(atlas->size, atlas->size, Image::FORMAT_RGBAH) + 1);
		mipmaps = update_always ? required_real_time_mipmaps : mipmaps;

		// Double size to approximate texel density of cubemaps + add border for proper filtering/mipmapping.
		uint32_t padding_pixels = (1 << (mipmaps - 1));
		atlas->reflection_texture_size = atlas->size * 2 + padding_pixels * 2;
		atlas->uv_border_size = float(padding_pixels) / float(atlas->reflection_texture_size);

		bool use_storage = !copy_effects->get_raster_effects().has_flag(CopyEffects::RASTER_EFFECT_OCTMAP);
		{
			RD::TextureFormat tf;
			tf.array_layers = atlas->count + 1;
			tf.format = get_reflection_probe_color_format();
			tf.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
			tf.mipmaps = mipmaps;
			tf.width = atlas->reflection_texture_size;
			tf.height = atlas->reflection_texture_size;
			tf.usage_bits = get_reflection_probe_color_usage_bits(use_storage);
			atlas->reflection = RD::get_singleton()->texture_create(tf, RD::TextureView());
		}
		{
			RD::TextureFormat tf;
			tf.array_layers = 6;
			tf.format = get_reflection_probe_color_format();
			tf.texture_type = RD::TEXTURE_TYPE_CUBE;
			tf.width = atlas->size;
			tf.height = atlas->size;
			tf.usage_bits = get_reflection_probe_color_usage_bits(use_storage);
			atlas->color_buffer = RD::get_singleton()->texture_create(tf, RD::TextureView());
		}
		{
			RD::TextureFormat tf;
			tf.format = get_reflection_probe_depth_format();
			tf.width = atlas->size;
			tf.height = atlas->size;
			tf.usage_bits = get_reflection_probe_depth_usage_bits();
			atlas->depth_buffer = RD::get_singleton()->texture_create(tf, RD::TextureView());
		}
		atlas->reflections.resize(atlas->count + 1);
		atlas->staging_index = atlas->count;
		for (int i = 0; i < atlas->reflections.size(); i++) {
			atlas->reflections.write[i].data.update_reflection_data(atlas->reflection_texture_size, mipmaps, false, atlas->reflection, i, update_always, RendererSceneRenderRD::get_singleton()->get_sky()->roughness_layers, RendererSceneRenderRD::get_singleton()->_render_buffers_get_preferred_color_format(), atlas->uv_border_size);
		}

		for (int i = 0; i < 6; i++) {
			atlas->color_views[i] = RD::get_singleton()->texture_create_shared_from_slice(RD::TextureView(), atlas->color_buffer, i, 0);
			atlas->color_fbs[i] = RendererSceneRenderRD::get_singleton()->reflection_probe_create_framebuffer(atlas->color_views[i], atlas->depth_buffer);
		}

		Vector<RID> fbs;
		fbs.push_back(atlas->depth_buffer);
		atlas->depth_fb = RD::get_singleton()->framebuffer_create(fbs);

		atlas->render_buffers->configure_for_reflections(Size2i(atlas->size, atlas->size));
		atlas->update_always = update_always;
	}

	if (rpi->render_index >= 0 && rpi->render_index != rpi->atlas_index && rpi->render_index < atlas->reflections.size() && atlas->reflections[rpi->render_index].owner == p_instance) {
		atlas->reflections.write[rpi->render_index].owner = RID();
	}
	rpi->render_index = -1;

	int render_index = rpi->atlas_index;
	if (render_index < 0) {
		render_index = _reflection_atlas_find_slot(atlas);
	} else if (!update_always) {
		render_index = atlas->staging_index;
	}
	const RID slot_owner = render_index >= 0 ? atlas->reflections[render_index].owner : RID();
	if (render_index < 0 || (slot_owner.is_valid() && slot_owner != p_instance)) {
		RD::get_singleton()->draw_command_end_label();
		return false;
	}

	atlas->reflections.write[render_index].owner = p_instance;
	rpi->render_index = render_index;
	rpi->atlas = p_reflection_atlas;
	rpi->rendering = true;
	rpi->dirty = false;
	rpi->processing_layer = 1;
	rpi->last_pass = RSG::rasterizer->get_frame_number();

	RD::get_singleton()->draw_command_end_label();

	return true;
}

bool LightStorage::reflection_probe_instance_end_render(RID p_instance, RID p_reflection_atlas) {
	RendererRD::CopyEffects *copy_effects = RendererRD::CopyEffects::get_singleton();
	ERR_FAIL_NULL_V_MSG(copy_effects, false, "Effects haven't been initialized");

	ReflectionAtlas *atlas = reflection_atlas_owner.get_or_null(p_reflection_atlas);
	ERR_FAIL_NULL_V(atlas, false);

	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(rpi, false);
	ERR_FAIL_INDEX_V(rpi->render_index, atlas->reflections.size(), false);

	RD::get_singleton()->draw_command_begin_label("Convert reflection probe to octahedral");
	copy_effects->copy_cubemap_to_octmap(atlas->color_buffer, atlas->reflections.write[rpi->render_index].data.layers[0].mipmaps[0].framebuffer, atlas->uv_border_size);
	RD::get_singleton()->draw_command_end_label();

	return true;
}

Ref<RenderSceneBuffers> LightStorage::reflection_probe_atlas_get_render_buffers(RID p_reflection_atlas) {
	ReflectionAtlas *atlas = reflection_atlas_owner.get_or_null(p_reflection_atlas);
	ERR_FAIL_NULL_V(atlas, Ref<RenderSceneBuffersRD>());

	return atlas->render_buffers;
}

bool LightStorage::reflection_probe_instance_postprocess_step(RID p_instance) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(rpi, false);
	ERR_FAIL_COND_V(!rpi->rendering, false);

	ReflectionAtlas *atlas = reflection_atlas_owner.get_or_null(rpi->atlas);
	if (!atlas || rpi->render_index == -1) {
		// Does not belong to an atlas anymore, cancel (was removed from atlas or atlas changed while rendering).
		rpi->rendering = false;
		return false;
	}

	SkyRD::ReflectionData &data = atlas->reflections.write[rpi->render_index].data;
	if (LightStorage::get_singleton()->reflection_probe_get_update_mode(rpi->probe) == RSE::REFLECTION_PROBE_UPDATE_ALWAYS) {
		// Using real time reflections, all roughness is done in one step
		data.create_reflection_fast_filter(false);
	} else {
		const int mip_count = (int)data.layers[0].mipmaps.size();
		const ReflectionProbe *rush_probe = reflection_probe_owner.get_or_null(rpi->probe);
		const bool rush = rush_probe && rush_probe->priority != 0 && rpi->atlas_index < 0 && GLOBAL_GET_CACHED(bool, "rendering/reflections/reflection_atlas/priority_fast_filter");
		do {
			if (rpi->processing_layer < mip_count) {
				data.create_reflection_importance_sample(false, rpi->processing_layer, RendererSceneRenderRD::get_singleton()->get_sky()->sky_ggx_samples_quality);
				rpi->processing_layer++;
			}
		} while (rush && rpi->processing_layer < mip_count);
		if (rpi->processing_layer < mip_count) {
			return false;
		}
	}

	if (rpi->atlas_index >= 0 && rpi->atlas_index != rpi->render_index) {
		atlas->reflections.write[rpi->atlas_index].owner = RID();
		atlas->staging_index = rpi->atlas_index;
	}
	rpi->atlas_index = rpi->render_index;
	rpi->render_index = -1;
	rpi->rendering = false;
	rpi->processing_layer = 1;
	rpi->last_pass = RSG::rasterizer->get_frame_number();
	return true;
}

uint32_t LightStorage::reflection_probe_instance_get_resolution(RID p_instance) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(rpi, 0);

	ReflectionAtlas *atlas = reflection_atlas_owner.get_or_null(rpi->atlas);
	ERR_FAIL_NULL_V(atlas, 0);
	return atlas->size;
}

RID LightStorage::reflection_probe_instance_get_framebuffer(RID p_instance, int p_index) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(rpi, RID());
	ERR_FAIL_INDEX_V(p_index, 6, RID());

	ReflectionAtlas *atlas = reflection_atlas_owner.get_or_null(rpi->atlas);
	ERR_FAIL_NULL_V(atlas, RID());
	ERR_FAIL_COND_V_MSG(rpi->render_index < 0, RID(), "Reflection probe atlas index invalid. Maximum amount of reflection probes in use (" + itos(atlas->count) + ") may have been exceeded, reflections will not display properly. Consider increasing Rendering > Reflections > Reflection Atlas > Reflection Count in the Project Settings.");

	return atlas->color_fbs[p_index];
}

RID LightStorage::reflection_probe_instance_get_depth_framebuffer(RID p_instance, int p_index) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL_V(rpi, RID());
	ERR_FAIL_INDEX_V(p_index, 6, RID());

	ReflectionAtlas *atlas = reflection_atlas_owner.get_or_null(rpi->atlas);
	ERR_FAIL_NULL_V(atlas, RID());
	return atlas->depth_fb;
}

ClusterBuilderRD *LightStorage::reflection_probe_instance_get_cluster_builder(RID p_instance, ClusterBuilderSharedDataRD *p_cluster_builder_shared) {
	ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_instance);
	ReflectionAtlas *ra = reflection_atlas_owner.get_or_null(rpi->atlas);
	if (!ra) {
		ERR_PRINT("reflection probe has no reflection atlas! Bug?");
		return nullptr;
	} else {
		if (ra->cluster_builder == nullptr) {
			ra->cluster_builder = memnew(ClusterBuilderRD);
			ra->cluster_builder->set_shared(p_cluster_builder_shared);
			ra->cluster_builder->setup(Size2i(ra->size, ra->size), get_max_cluster_elements(), RID(), RID(), RID());
		}
		return ra->cluster_builder;
	}
}

/* REFLECTION DATA */

void LightStorage::free_reflection_data() {
	if (reflection_buffer.is_valid()) {
		RD::get_singleton()->free_rid(reflection_buffer);
		reflection_buffer = RID();
	}

	if (reflections != nullptr) {
		memdelete_arr(reflections);
		reflections = nullptr;
	}

	if (reflection_sort != nullptr) {
		memdelete_arr(reflection_sort);
		reflection_sort = nullptr;
	}
}

void LightStorage::set_max_reflection_probes(const uint32_t p_max_reflection_probes) {
	max_reflections = p_max_reflection_probes;
	reflections = memnew_arr(ReflectionData, max_reflections);
	reflection_sort = memnew_arr(ReflectionProbeInstanceSort, max_reflections);
	reflection_buffer = RD::get_singleton()->storage_buffer_create(sizeof(ReflectionData) * max_reflections);
}

void LightStorage::update_reflection_probe_buffer(RenderDataRD *p_render_data, const PagedArray<RID> &p_reflections, const Transform3D &p_camera_inverse_transform, RID p_environment) {
	ForwardIDStorage *forward_id_storage = ForwardIDStorage::get_singleton();

	reflection_count = 0;

	for (uint32_t i = 0; i < (uint32_t)p_reflections.size(); i++) {
		if (reflection_count == max_reflections) {
			break;
		}

		ReflectionProbeInstance *rpi = reflection_probe_instance_owner.get_or_null(p_reflections[i]);
		if (!rpi) {
			continue;
		}
		ReflectionProbe *probe = reflection_probe_owner.get_or_null(rpi->probe);
		Vector3 extents = probe->size / 2;
		float probe_size = extents.length();

		reflection_sort[reflection_count].probe_instance = rpi;
		reflection_sort[reflection_count].priority = MAX(probe->priority, 0);
		reflection_sort[reflection_count].size = -probe_size;
		reflection_count++;
	}

	if (reflection_count > 0) {
		SortArray<ReflectionProbeInstanceSort> sort_array;
		sort_array.sort(reflection_sort, reflection_count);
	}

	bool using_forward_ids = forward_id_storage->uses_forward_ids();
	for (uint32_t i = 0; i < reflection_count; i++) {
		ReflectionProbeInstance *rpi = reflection_sort[i].probe_instance;

		rpi->last_pass = RSG::rasterizer->get_frame_number();

		if (using_forward_ids) {
			forward_id_storage->map_forward_id(FORWARD_ID_TYPE_REFLECTION_PROBE, rpi->forward_id, i, rpi->last_pass);
		}

		ReflectionProbe *probe = reflection_probe_owner.get_or_null(rpi->probe);

		ReflectionData &reflection_ubo = reflections[i];

		Vector3 extents = probe->size / 2;

		rpi->cull_mask = probe->reflection_mask;

		reflection_ubo.box_extents[0] = extents.x;
		reflection_ubo.box_extents[1] = extents.y;
		reflection_ubo.box_extents[2] = extents.z;
		reflection_ubo.index = rpi->atlas_index;

		Vector3 origin_offset = probe->origin_offset;

		reflection_ubo.box_offset[0] = origin_offset.x;
		reflection_ubo.box_offset[1] = origin_offset.y;
		reflection_ubo.box_offset[2] = origin_offset.z;
		reflection_ubo.mask = probe->reflection_mask;

		reflection_ubo.intensity = probe->intensity;
		reflection_ubo.blend_distance = probe->blend_distance;
		reflection_ubo.priority = (uint32_t)MAX(probe->priority, 0);
		reflection_ubo.ambient_mode = probe->ambient_mode;

		reflection_ubo.exterior = !probe->interior;
		reflection_ubo.box_project = probe->box_projection;
		reflection_ubo.exposure_normalization = 1.0;

		if (p_render_data->camera_attributes.is_valid()) {
			float exposure = RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes);
			reflection_ubo.exposure_normalization = exposure / probe->baked_exposure;
		}

		Color ambient_linear = probe->ambient_color.srgb_to_linear();
		float interior_ambient_energy = probe->ambient_color_energy;
		reflection_ubo.ambient[0] = ambient_linear.r * interior_ambient_energy;
		reflection_ubo.ambient[1] = ambient_linear.g * interior_ambient_energy;
		reflection_ubo.ambient[2] = ambient_linear.b * interior_ambient_energy;

		Transform3D transform = rpi->transform;
		Transform3D proj = (p_camera_inverse_transform * transform).inverse();
		MaterialStorage::store_transform(proj, reflection_ubo.local_matrix);

		// hook for subclass to do further processing.
		RendererSceneRenderRD::get_singleton()->setup_added_reflection_probe(transform, extents);
	}

	if (reflection_count) {
		RD::get_singleton()->buffer_update(reflection_buffer, 0, reflection_count * sizeof(ReflectionData), reflections);
	}
}

RD::DataFormat LightStorage::get_reflection_probe_color_format() {
	return RendererSceneRenderRD::get_singleton()->_render_buffers_get_preferred_color_format();
}

uint32_t LightStorage::get_reflection_probe_color_usage_bits(bool p_storage) {
	return RD::TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | (p_storage ? RD::TEXTURE_USAGE_STORAGE_BIT : 0);
}

RD::DataFormat LightStorage::get_reflection_probe_depth_format() {
	return RD::get_singleton()->texture_is_format_supported_for_usage(RD::DATA_FORMAT_D32_SFLOAT, RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) ? RD::DATA_FORMAT_D32_SFLOAT : RD::DATA_FORMAT_X8_D24_UNORM_PACK32;
}

uint32_t LightStorage::get_reflection_probe_depth_usage_bits() {
	return RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
}

/* LIGHTMAP API */

RID LightStorage::lightmap_allocate() {
	return lightmap_owner.allocate_rid();
}

void LightStorage::lightmap_initialize(RID p_lightmap) {
	lightmap_owner.initialize_rid(p_lightmap, Lightmap());
}

void LightStorage::lightmap_free(RID p_rid) {
	lightmap_set_textures(p_rid, RID(), false);
	lightmap_set_shadowmask_textures(p_rid, RID());
	Lightmap *lightmap = lightmap_owner.get_or_null(p_rid);
	lightmap->dependency.deleted_notify(p_rid);
	lightmap_owner.free(p_rid);
}

void LightStorage::lightmap_set_textures(RID p_lightmap, RID p_light, bool p_uses_spherical_haromics) {
	TextureStorage *texture_storage = TextureStorage::get_singleton();

	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(lm);

	TextureStorage::Texture *t = texture_storage->get_texture(p_light);
	RID default_2d_array = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE);

	int32_t new_array_index = lm->array_index;
	if (t && using_lightmap_array && new_array_index < 0) {
		// Not in array, try to reserve a free paired slot before mutating state.
		for (int i = 0; i < lightmap_textures.size(); i++) {
			if (lightmap_textures[i] == default_2d_array && shadowmask_textures[i] == default_2d_array) {
				new_array_index = i;
				break;
			}
		}
		ERR_FAIL_COND_MSG(new_array_index < 0, "Maximum amount of lightmaps in use (" + itos(lightmap_textures.size()) + ") has been exceeded, lightmap will not display properly.");
	}

	lightmap_array_version++;

	//erase lightmap users
	if (lm->light_texture.is_valid()) {
		TextureStorage::Texture *old_t = texture_storage->get_texture(lm->light_texture);
		if (old_t) {
			old_t->lightmap_users.erase(p_lightmap);
		}
	}

	lm->light_texture = t ? p_light : RID();
	lm->uses_spherical_harmonics = p_uses_spherical_haromics;

	if (!t) {
		if (using_lightmap_array) {
			if (lm->array_index >= 0) {
				lightmap_textures.write[lm->array_index] = default_2d_array;
				if (!lm->shadow_texture.is_valid()) {
					lm->array_index = -1;
				}
			}
		}

		return;
	}

	t->lightmap_users.insert(p_lightmap);
	lm->light_texture_size = Vector2i(t->width, t->height);

	if (using_lightmap_array) {
		lm->array_index = new_array_index;
		lightmap_textures.write[lm->array_index] = t->rd_texture;
	}
}

void LightStorage::lightmap_set_probe_bounds(RID p_lightmap, const AABB &p_bounds) {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(lm);
	lm->bounds = p_bounds;
}

void LightStorage::lightmap_set_probe_interior(RID p_lightmap, bool p_interior) {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(lm);
	lm->interior = p_interior;
}

void LightStorage::lightmap_set_probe_capture_data(RID p_lightmap, const PackedVector3Array &p_points, const PackedColorArray &p_point_sh, const PackedInt32Array &p_tetrahedra, const PackedInt32Array &p_bsp_tree) {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(lm);

	if (p_points.size()) {
		const int64_t point_count = p_points.size();
		ERR_FAIL_COND(point_count * 9 != p_point_sh.size());
		ERR_FAIL_COND((p_tetrahedra.size() % 4) != 0);
		ERR_FAIL_COND((p_bsp_tree.size() % 6) != 0);

		const int64_t tetra_count = p_tetrahedra.size() / 4;
		for (int64_t i = 0; i < p_tetrahedra.size(); i++) {
			const int32_t vertex_idx = p_tetrahedra[i];
			ERR_FAIL_COND_MSG(vertex_idx < 0 || int64_t(vertex_idx) >= point_count, "Lightmap tetrahedron vertex index out of bounds.");
		}

		static_assert(sizeof(Lightmap::BSP) == 24);
		const int64_t node_count = p_bsp_tree.size() / 6;
		const Lightmap::BSP *bsp = reinterpret_cast<const Lightmap::BSP *>(p_bsp_tree.ptr());
		for (int64_t i = 0; i < node_count; i++) {
			const int32_t children[2] = { bsp[i].over, bsp[i].under };
			for (int c = 0; c < 2; c++) {
				const int32_t child = children[c];
				if (child >= 0) {
					ERR_FAIL_COND_MSG(child <= i || child >= node_count, "Lightmap BSP internal child index out of bounds or cyclic.");
				} else if (child != Lightmap::BSP::EMPTY_LEAF) {
					const int64_t tetra_idx = -int64_t(child) - 1;
					ERR_FAIL_COND_MSG(tetra_idx < 0 || tetra_idx >= tetra_count, "Lightmap BSP leaf tetrahedron index out of bounds.");
				}
			}
		}
	} else {
		ERR_FAIL_COND_MSG(!p_point_sh.is_empty() || !p_tetrahedra.is_empty() || !p_bsp_tree.is_empty(), "Lightmap probe capture data must be empty when points are empty.");
	}

	lm->points = p_points;
	lm->bsp_tree = p_bsp_tree;
	lm->point_sh = p_point_sh;
	lm->tetrahedra = p_tetrahedra;
}

void LightStorage::lightmap_set_baked_exposure_normalization(RID p_lightmap, float p_exposure) {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(lm);

	lm->baked_exposure = p_exposure;
}

PackedVector3Array LightStorage::lightmap_get_probe_capture_points(RID p_lightmap) const {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL_V(lm, PackedVector3Array());

	return lm->points;
}

PackedColorArray LightStorage::lightmap_get_probe_capture_sh(RID p_lightmap) const {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL_V(lm, PackedColorArray());
	return lm->point_sh;
}

PackedInt32Array LightStorage::lightmap_get_probe_capture_tetrahedra(RID p_lightmap) const {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL_V(lm, PackedInt32Array());
	return lm->tetrahedra;
}

PackedInt32Array LightStorage::lightmap_get_probe_capture_bsp_tree(RID p_lightmap) const {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL_V(lm, PackedInt32Array());
	return lm->bsp_tree;
}

void LightStorage::lightmap_set_probe_capture_update_speed(float p_speed) {
	lightmap_probe_capture_update_speed = p_speed;
}

Dependency *LightStorage::lightmap_get_dependency(RID p_lightmap) const {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL_V(lm, nullptr);

	return &lm->dependency;
}

void LightStorage::lightmap_tap_sh_light(RID p_lightmap, const Vector3 &p_point, Color *r_sh) {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(lm);

	for (int i = 0; i < 9; i++) {
		r_sh[i] = Color(0, 0, 0, 0);
	}

	if (!lm->points.size() || !lm->bsp_tree.size() || !lm->tetrahedra.size()) {
		return;
	}

	static_assert(sizeof(Lightmap::BSP) == 24);

	const int64_t node_count = lm->bsp_tree.size() / 6;
	const int64_t tetra_count = lm->tetrahedra.size() / 4;
	const int64_t point_count = lm->points.size();
	if (node_count <= 0 || tetra_count <= 0 || (lm->bsp_tree.size() % 6) != 0 || (lm->tetrahedra.size() % 4) != 0 || point_count * 9 != lm->point_sh.size()) {
		return;
	}

	const Lightmap::BSP *bsp = reinterpret_cast<const Lightmap::BSP *>(lm->bsp_tree.ptr());
	int32_t node = 0;
	int64_t steps = 0;
	while (node >= 0) {
		ERR_FAIL_COND(node >= node_count);
		ERR_FAIL_COND(steps >= node_count);
		steps++;
		if (Plane(bsp[node].plane[0], bsp[node].plane[1], bsp[node].plane[2], bsp[node].plane[3]).is_point_over(p_point)) {
#ifdef DEBUG_ENABLED
			ERR_FAIL_COND(bsp[node].over >= 0 && bsp[node].over <= node);
#endif

			node = bsp[node].over;
		} else {
#ifdef DEBUG_ENABLED
			ERR_FAIL_COND(bsp[node].under >= 0 && bsp[node].under <= node);
#endif
			node = bsp[node].under;
		}
	}

	if (node == Lightmap::BSP::EMPTY_LEAF) {
		return; //nothing could be done
	}

	const int64_t tetra_idx = -int64_t(node) - 1;
	ERR_FAIL_COND(tetra_idx < 0 || tetra_idx >= tetra_count);

	const int32_t *tetrahedron = &lm->tetrahedra[tetra_idx * 4];
	for (int i = 0; i < 4; i++) {
		ERR_FAIL_COND(tetrahedron[i] < 0 || int64_t(tetrahedron[i]) >= point_count);
	}
	Vector3 points[4] = { lm->points[tetrahedron[0]], lm->points[tetrahedron[1]], lm->points[tetrahedron[2]], lm->points[tetrahedron[3]] };
	const Color *sh_colors[4]{ &lm->point_sh[tetrahedron[0] * 9], &lm->point_sh[tetrahedron[1] * 9], &lm->point_sh[tetrahedron[2] * 9], &lm->point_sh[tetrahedron[3] * 9] };
	Color barycentric = Geometry3D::tetrahedron_get_barycentric_coords(points[0], points[1], points[2], points[3], p_point);

	for (int i = 0; i < 4; i++) {
		float c = CLAMP(barycentric[i], 0.0, 1.0);
		for (int j = 0; j < 9; j++) {
			r_sh[j] += sh_colors[i][j] * c;
		}
	}
}

bool LightStorage::lightmap_is_interior(RID p_lightmap) const {
	const Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL_V(lm, false);
	return lm->interior;
}

AABB LightStorage::lightmap_get_aabb(RID p_lightmap) const {
	const Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL_V(lm, AABB());
	return lm->bounds;
}

void LightStorage::lightmap_set_shadowmask_textures(RID p_lightmap, RID p_shadow) {
	TextureStorage *texture_storage = TextureStorage::get_singleton();

	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(lm);

	TextureStorage::Texture *t = texture_storage->get_texture(p_shadow);
	RID default_2d_array = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_WHITE);

	int32_t new_array_index = lm->array_index;
	if (t && using_lightmap_array && new_array_index < 0) {
		// Not in array, try to reserve a free paired slot before mutating state.
		for (int i = 0; i < shadowmask_textures.size(); i++) {
			if (shadowmask_textures[i] == default_2d_array && lightmap_textures[i] == default_2d_array) {
				new_array_index = i;
				break;
			}
		}
		ERR_FAIL_COND_MSG(new_array_index < 0, vformat("Maximum amount of shadowmasks in use (%d) has been exceeded, shadowmask will not display properly.", shadowmask_textures.size()));
	}

	// Erase lightmap users from shadow texture.
	if (lm->shadow_texture.is_valid()) {
		TextureStorage::Texture *old_t = texture_storage->get_texture(lm->shadow_texture);
		if (old_t) {
			old_t->lightmap_users.erase(p_lightmap);
		}
	}

	lm->shadow_texture = t ? p_shadow : RID();

	if (!t) {
		if (using_lightmap_array && lm->array_index >= 0) {
			shadowmask_textures.write[lm->array_index] = default_2d_array;
			if (!lm->light_texture.is_valid()) {
				lm->array_index = -1;
			}
		}

		return;
	}

	t->lightmap_users.insert(p_lightmap);

	if (using_lightmap_array) {
		lm->array_index = new_array_index;
		shadowmask_textures.write[lm->array_index] = t->rd_texture;
	}
}

RSE::ShadowmaskMode LightStorage::lightmap_get_shadowmask_mode(RID p_lightmap) {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL_V(lm, RSE::SHADOWMASK_MODE_NONE);

	return lm->shadowmask_mode;
}

void LightStorage::lightmap_set_shadowmask_mode(RID p_lightmap, RSE::ShadowmaskMode p_mode) {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(lm);

	lm->shadowmask_mode = p_mode;
}

float LightStorage::lightmap_get_specular_intensity(RID p_lightmap) {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL_V(lm, 0.0f);

	return lm->specular_intensity;
}

void LightStorage::lightmap_set_specular_intensity(RID p_lightmap, float p_intensity) {
	Lightmap *lm = lightmap_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(lm);

	lm->specular_intensity = p_intensity;
}

/* LIGHTMAP INSTANCE */

RID LightStorage::lightmap_instance_create(RID p_lightmap) {
	LightmapInstance li;
	li.lightmap = p_lightmap;
	return lightmap_instance_owner.make_rid(li);
}

void LightStorage::lightmap_instance_free(RID p_lightmap) {
	lightmap_instance_owner.free(p_lightmap);
}

void LightStorage::lightmap_instance_set_transform(RID p_lightmap, const Transform3D &p_transform) {
	LightmapInstance *li = lightmap_instance_owner.get_or_null(p_lightmap);
	ERR_FAIL_NULL(li);
	li->transform = p_transform;
}

/* SHADOW ATLAS API */

RID LightStorage::shadow_atlas_create() {
	return shadow_atlas_owner.make_rid(ShadowAtlas());
}

void LightStorage::shadow_atlas_free(RID p_atlas) {
	shadow_atlas_set_size(p_atlas, 0);
	shadow_atlas_owner.free(p_atlas);
}

void LightStorage::_update_shadow_atlas(ShadowAtlas *shadow_atlas) {
	if (shadow_atlas->size > 0 && shadow_atlas->depth.is_null()) {
		RD::TextureFormat tf;
		tf.format = get_shadow_atlas_depth_format(shadow_atlas->use_16_bits);
		tf.width = shadow_atlas->size;
		tf.height = shadow_atlas->size;
		tf.usage_bits = get_shadow_atlas_depth_usage_bits() | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

		shadow_atlas->depth = RD::get_singleton()->texture_create(tf, RD::TextureView());
		Vector<RID> fb_tex;
		fb_tex.push_back(shadow_atlas->depth);
		shadow_atlas->fb = RD::get_singleton()->framebuffer_create(fb_tex);
	}
}

void LightStorage::shadow_atlas_set_size(RID p_atlas, int p_size, bool p_16_bits) {
	ShadowAtlas *shadow_atlas = shadow_atlas_owner.get_or_null(p_atlas);
	ERR_FAIL_NULL(shadow_atlas);
	ERR_FAIL_COND(p_size < 0);
	p_size = Math::next_power_of_2((uint32_t)p_size);

	if (p_size == shadow_atlas->size && p_16_bits == shadow_atlas->use_16_bits) {
		return;
	}

	// erasing atlas
	if (shadow_atlas->depth.is_valid()) {
		RD::get_singleton()->free_rid(shadow_atlas->depth);
		shadow_atlas->depth = RID();
	}
	shadow_atlas->static_atlas.reset(RD::get_singleton());
	for (int i = 0; i < 4; i++) {
		//clear subdivisions
		shadow_atlas->quadrants[i].shadows.clear();
		shadow_atlas->quadrants[i].shadows.resize(int64_t(shadow_atlas->quadrants[i].subdivision * shadow_atlas->quadrants[i].subdivision));
	}

	//erase shadow atlas reference from lights
	for (const KeyValue<RID, uint32_t> &E : shadow_atlas->shadow_owners) {
		LightInstance *li = light_instance_owner.get_or_null(E.key);
		ERR_CONTINUE(!li);
		li->shadow_atlases.erase(p_atlas);
	}

	//clear owners
	shadow_atlas->shadow_owners.clear();

	shadow_atlas->size = p_size;
	shadow_atlas->use_16_bits = p_16_bits;
}

void LightStorage::shadow_atlas_set_quadrant_subdivision(RID p_atlas, int p_quadrant, int p_subdivision) {
	ShadowAtlas *shadow_atlas = shadow_atlas_owner.get_or_null(p_atlas);
	ERR_FAIL_NULL(shadow_atlas);
	ERR_FAIL_INDEX(p_quadrant, 4);
	ERR_FAIL_INDEX(p_subdivision, 16384);

	uint32_t subdiv = Math::next_power_of_2((uint32_t)p_subdivision);
	if (subdiv & 0xaaaaaaaa) { //sqrt(subdiv) must be integer
		subdiv <<= 1;
	}

	subdiv = int(Math::sqrt((float)subdiv));

	//obtain the number that will be x*x

	if (shadow_atlas->quadrants[p_quadrant].subdivision == subdiv) {
		return;
	}

	//erase all data from quadrant
	for (int i = 0; i < shadow_atlas->quadrants[p_quadrant].shadows.size(); i++) {
		if (shadow_atlas->quadrants[p_quadrant].shadows[i].owner.is_valid()) {
			shadow_atlas->shadow_owners.erase(shadow_atlas->quadrants[p_quadrant].shadows[i].owner);
			LightInstance *li = light_instance_owner.get_or_null(shadow_atlas->quadrants[p_quadrant].shadows[i].owner);
			ERR_CONTINUE(!li);
			li->shadow_atlases.erase(p_atlas);
		}
	}

	shadow_atlas->quadrants[p_quadrant].shadows.clear();
	shadow_atlas->quadrants[p_quadrant].shadows.resize(subdiv * subdiv);
	shadow_atlas->quadrants[p_quadrant].subdivision = subdiv;

	//cache the smallest subdiv (for faster allocation in light update)

	shadow_atlas->smallest_subdiv = 1 << 30;

	for (int i = 0; i < 4; i++) {
		if (shadow_atlas->quadrants[i].subdivision) {
			shadow_atlas->smallest_subdiv = MIN(shadow_atlas->smallest_subdiv, shadow_atlas->quadrants[i].subdivision);
		}
	}

	if (shadow_atlas->smallest_subdiv == 1 << 30) {
		shadow_atlas->smallest_subdiv = 0;
	}

	//resort the size orders, simple bublesort for 4 elements..

	int swaps = 0;
	do {
		swaps = 0;

		for (int i = 0; i < 3; i++) {
			if (shadow_atlas->quadrants[shadow_atlas->size_order[i]].subdivision < shadow_atlas->quadrants[shadow_atlas->size_order[i + 1]].subdivision) {
				SWAP(shadow_atlas->size_order[i], shadow_atlas->size_order[i + 1]);
				swaps++;
			}
		}
	} while (swaps > 0);
}

bool LightStorage::_shadow_atlas_find_shadow(ShadowAtlas *shadow_atlas, int *p_in_quadrants, int p_quadrant_count, int p_current_subdiv, uint64_t p_tick, int &r_quadrant, int &r_shadow) {
	for (int i = p_quadrant_count - 1; i >= 0; i--) {
		int qidx = p_in_quadrants[i];

		if (shadow_atlas->quadrants[qidx].subdivision == (uint32_t)p_current_subdiv) {
			return false;
		}

		//look for an empty space
		int sc = shadow_atlas->quadrants[qidx].shadows.size();
		const ShadowAtlas::Quadrant::Shadow *sarr = shadow_atlas->quadrants[qidx].shadows.ptr();

		int found_free_idx = -1; //found a free one
		int found_used_idx = -1; //found existing one, must steal it
		uint64_t min_pass = 0; // pass of the existing one, try to use the least recently used one (LRU fashion)

		for (int j = 0; j < sc; j++) {
			if (!sarr[j].owner.is_valid()) {
				found_free_idx = j;
				break;
			}

			LightInstance *sli = light_instance_owner.get_or_null(sarr[j].owner);
			ERR_CONTINUE(!sli);

			const uint64_t scene_pass = RendererSceneRenderRD::get_singleton()->get_scene_pass();
			if (sli->last_scene_pass != scene_pass && (p_current_subdiv == -1 || sli->last_scene_pass + 1 < scene_pass)) {
				//was just allocated, don't kill it so soon, wait a bit..
				if (p_tick - sarr[j].alloc_tick < shadow_atlas_realloc_tolerance_msec) {
					continue;
				}

				if (found_used_idx == -1 || sli->last_scene_pass < min_pass) {
					found_used_idx = j;
					min_pass = sli->last_scene_pass;
				}
			}
		}

		if (found_free_idx == -1 && found_used_idx == -1) {
			continue; //nothing found
		}

		if (found_free_idx == -1 && found_used_idx != -1) {
			found_free_idx = found_used_idx;
		}

		r_quadrant = qidx;
		r_shadow = found_free_idx;

		return true;
	}

	return false;
}

bool LightStorage::_shadow_atlas_find_omni_shadows(ShadowAtlas *shadow_atlas, int *p_in_quadrants, int p_quadrant_count, int p_current_subdiv, uint64_t p_tick, int &r_quadrant, int &r_shadow) {
	for (int i = p_quadrant_count - 1; i >= 0; i--) {
		int qidx = p_in_quadrants[i];

		if (shadow_atlas->quadrants[qidx].subdivision == (uint32_t)p_current_subdiv) {
			return false;
		}

		//look for an empty space
		int sc = shadow_atlas->quadrants[qidx].shadows.size();
		const ShadowAtlas::Quadrant::Shadow *sarr = shadow_atlas->quadrants[qidx].shadows.ptr();

		int found_idx = -1;
		uint64_t min_pass = 0; // sum of currently selected spots, try to get the least recently used pair

		for (int j = 0; j < sc - 1; j++) {
			uint64_t pass = 0;

			if (sarr[j].owner.is_valid()) {
				LightInstance *sli = light_instance_owner.get_or_null(sarr[j].owner);
				ERR_CONTINUE(!sli);

				const uint64_t scene_pass = RendererSceneRenderRD::get_singleton()->get_scene_pass();
				if (sli->last_scene_pass == scene_pass || (p_current_subdiv != -1 && sli->last_scene_pass + 1 >= scene_pass)) {
					continue;
				}

				//was just allocated, don't kill it so soon, wait a bit..
				if (p_tick - sarr[j].alloc_tick < shadow_atlas_realloc_tolerance_msec) {
					continue;
				}
				pass += sli->last_scene_pass;
			}

			if (sarr[j + 1].owner.is_valid()) {
				LightInstance *sli = light_instance_owner.get_or_null(sarr[j + 1].owner);
				ERR_CONTINUE(!sli);

				const uint64_t scene_pass = RendererSceneRenderRD::get_singleton()->get_scene_pass();
				if (sli->last_scene_pass == scene_pass || (p_current_subdiv != -1 && sli->last_scene_pass + 1 >= scene_pass)) {
					continue;
				}

				//was just allocated, don't kill it so soon, wait a bit..
				if (p_tick - sarr[j + 1].alloc_tick < shadow_atlas_realloc_tolerance_msec) {
					continue;
				}
				pass += sli->last_scene_pass;
			}

			if (found_idx == -1 || pass < min_pass) {
				found_idx = j;
				min_pass = pass;

				// we found two empty spots, no need to check the rest
				if (pass == 0) {
					break;
				}
			}
		}

		if (found_idx == -1) {
			continue; //nothing found
		}

		r_quadrant = qidx;
		r_shadow = found_idx;

		return true;
	}

	return false;
}

bool LightStorage::shadow_atlas_update_light(RID p_atlas, RID p_light_instance, float p_coverage, uint64_t p_light_version) {
	ShadowAtlas *shadow_atlas = shadow_atlas_owner.get_or_null(p_atlas);
	ERR_FAIL_NULL_V(shadow_atlas, false);

	LightInstance *li = light_instance_owner.get_or_null(p_light_instance);
	ERR_FAIL_NULL_V(li, false);

	if (shadow_atlas->size == 0 || shadow_atlas->smallest_subdiv == 0) {
		return false;
	}

	uint32_t quad_size = shadow_atlas->size >> 1;
	int desired_fit = MIN(quad_size / shadow_atlas->smallest_subdiv, Math::next_power_of_2(uint32_t(quad_size * p_coverage)));

	int valid_quadrants[4];
	int valid_quadrant_count = 0;
	int best_size = -1; //best size found
	int best_subdiv = -1; //subdiv for the best size

	//find the quadrants this fits into, and the best possible size it can fit into
	for (int i = 0; i < 4; i++) {
		int q = shadow_atlas->size_order[i];
		int sd = shadow_atlas->quadrants[q].subdivision;
		if (sd == 0) {
			continue; //unused
		}

		int max_fit = quad_size / sd;

		if (best_size != -1 && max_fit > best_size) {
			break; //too large
		}

		valid_quadrants[valid_quadrant_count++] = q;
		best_subdiv = sd;

		if (max_fit >= desired_fit) {
			best_size = max_fit;
		}
	}

	ERR_FAIL_COND_V(valid_quadrant_count == 0, false);

	uint64_t tick = OS::get_singleton()->get_ticks_msec();

	uint32_t old_key = SHADOW_INVALID;
	uint32_t old_quadrant = SHADOW_INVALID;
	uint32_t old_shadow = SHADOW_INVALID;
	int old_subdivision = -1;

	bool should_realloc = false;
	bool should_redraw = false;

	if (shadow_atlas->shadow_owners.has(p_light_instance)) {
		old_key = shadow_atlas->shadow_owners[p_light_instance];
		old_quadrant = (old_key >> QUADRANT_SHIFT) & 0x3;
		old_shadow = old_key & SHADOW_INDEX_MASK;

		should_realloc = shadow_atlas->quadrants[old_quadrant].subdivision != (uint32_t)best_subdiv && (tick - shadow_atlas->quadrants[old_quadrant].shadows[old_shadow].alloc_tick > shadow_atlas_realloc_tolerance_msec);
		should_redraw = shadow_atlas->quadrants[old_quadrant].shadows[old_shadow].version != p_light_version;

		if (!should_realloc) {
			shadow_atlas->quadrants[old_quadrant].shadows.write[old_shadow].version = p_light_version;
			//already existing, see if it should redraw or it's just OK
			return should_redraw;
		}

		old_subdivision = shadow_atlas->quadrants[old_quadrant].subdivision;
	}

	bool is_omni = li->light_type == RSE::LIGHT_OMNI;
	bool found_shadow = false;
	int new_quadrant = -1;
	int new_shadow = -1;

	if (is_omni) {
		found_shadow = _shadow_atlas_find_omni_shadows(shadow_atlas, valid_quadrants, valid_quadrant_count, old_subdivision, tick, new_quadrant, new_shadow);
	} else {
		found_shadow = _shadow_atlas_find_shadow(shadow_atlas, valid_quadrants, valid_quadrant_count, old_subdivision, tick, new_quadrant, new_shadow);
	}

	if (found_shadow) {
		if (old_quadrant != SHADOW_INVALID) {
			shadow_atlas->quadrants[old_quadrant].shadows.write[old_shadow].version = 0;
			shadow_atlas->quadrants[old_quadrant].shadows.write[old_shadow].static_version = 0;
			shadow_atlas->quadrants[old_quadrant].shadows.write[old_shadow].owner = RID();

			if (old_key & OMNI_LIGHT_FLAG) {
				shadow_atlas->quadrants[old_quadrant].shadows.write[old_shadow + 1].version = 0;
				shadow_atlas->quadrants[old_quadrant].shadows.write[old_shadow + 1].static_version = 0;
				shadow_atlas->quadrants[old_quadrant].shadows.write[old_shadow + 1].owner = RID();
			}
		}

		uint32_t new_key = new_quadrant << QUADRANT_SHIFT;
		new_key |= new_shadow;

		ShadowAtlas::Quadrant::Shadow *sh = &shadow_atlas->quadrants[new_quadrant].shadows.write[new_shadow];
		_shadow_atlas_invalidate_shadow(sh, p_atlas, shadow_atlas, new_quadrant, new_shadow);

		sh->owner = p_light_instance;
		sh->alloc_tick = tick;
		sh->version = p_light_version;
		sh->static_version = 0;

		if (is_omni) {
			new_key |= OMNI_LIGHT_FLAG;

			int new_omni_shadow = new_shadow + 1;
			ShadowAtlas::Quadrant::Shadow *extra_sh = &shadow_atlas->quadrants[new_quadrant].shadows.write[new_omni_shadow];
			_shadow_atlas_invalidate_shadow(extra_sh, p_atlas, shadow_atlas, new_quadrant, new_omni_shadow);

			extra_sh->owner = p_light_instance;
			extra_sh->alloc_tick = tick;
			extra_sh->version = p_light_version;
			extra_sh->static_version = 0;
		}

		li->shadow_atlases.insert(p_atlas);

		//update it in map
		shadow_atlas->shadow_owners[p_light_instance] = new_key;
		//make it dirty, as it should redraw anyway
		return true;
	}

	if (old_quadrant != SHADOW_INVALID) {
		should_redraw = shadow_slot_needs_redraw(shadow_atlas->quadrants[old_quadrant].shadows.write[old_shadow].version, p_light_version, GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/positional_shadow/redraw_once_without_better_slot"));
	}
	return should_redraw;
}

void LightStorage::_shadow_atlas_invalidate_shadow(ShadowAtlas::Quadrant::Shadow *p_shadow, RID p_atlas, ShadowAtlas *p_shadow_atlas, uint32_t p_quadrant, uint32_t p_shadow_idx) {
	if (p_shadow->owner.is_valid()) {
		LightInstance *sli = light_instance_owner.get_or_null(p_shadow->owner);
		uint32_t old_key = p_shadow_atlas->shadow_owners[p_shadow->owner];

		if (old_key & OMNI_LIGHT_FLAG) {
			uint32_t s = old_key & SHADOW_INDEX_MASK;
			uint32_t omni_shadow_idx = p_shadow_idx + (s == (uint32_t)p_shadow_idx ? 1 : -1);
			ShadowAtlas::Quadrant::Shadow *omni_shadow = &p_shadow_atlas->quadrants[p_quadrant].shadows.write[omni_shadow_idx];
			omni_shadow->version = 0;
			omni_shadow->static_version = 0;
			omni_shadow->owner = RID();
		}

		p_shadow_atlas->shadow_owners.erase(p_shadow->owner);
		p_shadow->version = 0;
		p_shadow->static_version = 0;
		p_shadow->owner = RID();
		sli->shadow_atlases.erase(p_atlas);
	}
}

void LightStorage::shadow_atlas_update(RID p_atlas) {
	ShadowAtlas *shadow_atlas = shadow_atlas_owner.get_or_null(p_atlas);
	ERR_FAIL_NULL(shadow_atlas);

	_update_shadow_atlas(shadow_atlas);
}

RD::DataFormat LightStorage::get_shadow_atlas_depth_format(bool p_16_bits) {
	return p_16_bits ? RD::DATA_FORMAT_D16_UNORM : RD::DATA_FORMAT_D32_SFLOAT;
}

uint32_t LightStorage::get_shadow_atlas_depth_usage_bits() {
	return RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
}

/* DIRECTIONAL SHADOW */

void LightStorage::update_directional_shadow_atlas() {
	if (directional_shadow.depth.is_null() && directional_shadow.size > 0) {
		RD::TextureFormat tf;
		tf.format = get_shadow_atlas_depth_format(directional_shadow.use_16_bits);
		tf.width = directional_shadow.size;
		tf.height = directional_shadow.size;
		tf.usage_bits = get_shadow_atlas_depth_usage_bits() | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

		directional_shadow.depth = RD::get_singleton()->texture_create(tf, RD::TextureView());
		Vector<RID> fb_tex;
		fb_tex.push_back(directional_shadow.depth);
		directional_shadow.fb = RD::get_singleton()->framebuffer_create(fb_tex);
		directional_shadow.live_tiles.mark_all();
	}
}

bool LightStorage::ensure_shadow_atlas_static_atlas(RID p_atlas) {
	ShadowAtlas *shadow_atlas = shadow_atlas_owner.get_or_null(p_atlas);
	ERR_FAIL_NULL_V(shadow_atlas, false);
	return shadow_atlas->static_atlas.ensure(RD::get_singleton(), Size2i(shadow_atlas->size, shadow_atlas->size), get_shadow_atlas_depth_format(shadow_atlas->use_16_bits), get_shadow_atlas_depth_usage_bits());
}

bool LightStorage::shadow_atlas_is_light_static_valid(RID p_atlas, RID p_light_instance, uint64_t p_static_version) {
	ShadowAtlas *shadow_atlas = shadow_atlas_owner.get_or_null(p_atlas);
	if (!shadow_atlas || shadow_atlas->static_atlas.depth.is_null() || p_static_version == 0 || !shadow_atlas->shadow_owners.has(p_light_instance)) {
		return false;
	}
	uint32_t key = shadow_atlas->shadow_owners[p_light_instance];
	uint32_t quadrant = (key >> QUADRANT_SHIFT) & 0x3;
	uint32_t shadow = key & SHADOW_INDEX_MASK;
	return shadow_atlas->quadrants[quadrant].shadows[shadow].static_version == p_static_version;
}

void LightStorage::shadow_atlas_set_light_static_version(RID p_atlas, RID p_light_instance, uint64_t p_static_version) {
	ShadowAtlas *shadow_atlas = shadow_atlas_owner.get_or_null(p_atlas);
	if (!shadow_atlas || !shadow_atlas->shadow_owners.has(p_light_instance)) {
		return;
	}
	uint32_t key = shadow_atlas->shadow_owners[p_light_instance];
	uint32_t quadrant = (key >> QUADRANT_SHIFT) & 0x3;
	uint32_t shadow = key & SHADOW_INDEX_MASK;
	shadow_atlas->quadrants[quadrant].shadows.write[shadow].static_version = p_static_version;
	if (key & OMNI_LIGHT_FLAG) {
		shadow_atlas->quadrants[quadrant].shadows.write[shadow + 1].static_version = p_static_version;
	}
}

void LightStorage::_free_directional_shadow_tiles() {
	DirectionalShadowTileStore &store = directional_shadow.tile_store;
	if (store.depth.is_valid()) {
		RD::get_singleton()->free_rid(store.depth);
		store.depth = RID();
	}
	store.clear();
}

RID LightStorage::_create_directional_shadow_tiles(uint32_t p_slots) const {
	const Size2i map_size = directional_shadow.tile_store.get_map_size(p_slots);
	RD::TextureFormat tf;
	tf.format = get_shadow_atlas_depth_format(directional_shadow.use_16_bits);
	tf.width = map_size.x;
	tf.height = map_size.y;
	tf.usage_bits = get_shadow_atlas_depth_usage_bits();
	return RD::get_singleton()->texture_create(tf, RD::TextureView());
}

void LightStorage::_shrink_directional_shadow_tiles() {
	DirectionalShadowTileStore &store = directional_shadow.tile_store;
	if (!store.restore.from.is_empty() || !store.save.from.is_empty()) {
		return;
	}
	const uint32_t slots = store.get_smaller_slot_count();
	if (slots >= store.slot_count) {
		return;
	}
	const RID depth = _create_directional_shadow_tiles(slots);
	if (depth.is_null()) {
		return;
	}
	DirectionalShadowTileStore::Copies moves;
	store.move_together(slots, moves);
	if (!moves.from.is_empty()) {
		RD::get_singleton()->texture_copy_parts(store.depth, depth, moves.from, &moves.to);
	}
	RD::get_singleton()->free_rid(store.depth);
	store.depth = depth;
}

bool LightStorage::prepare_directional_shadow_static_atlas(bool p_all_cached) {
	DirectionalShadowTileStore &store = directional_shadow.tile_store;
	DirectionalShadowStaticAtlas &kept = directional_shadow.static_atlas;
	const bool wanted = p_all_cached && !store.has_no_memory && GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/directional_shadow/keep_covered_tiles_only");
	store.steady_frames = wanted ? store.steady_frames + 1 : 0;
	const Vector3 size(directional_shadow.size, directional_shadow.size, 1);
	if (store.active && !wanted) {
		for (int i = 0; i < DirectionalShadowTileStore::CASCADES; i++) {
			store.put_back(i);
		}
		directional_shadow_restore_tiles();
		store.active = false;
		if (kept.owner.is_valid() && directional_shadow.depth.is_valid() && ensure_directional_shadow_static_atlas()) {
			RD::get_singleton()->texture_copy(directional_shadow.depth, kept.depth, Vector3(), Vector3(), size, 0, 0, 0, 0);
		}
		_free_directional_shadow_tiles();
		directional_shadow.live_tiles.mark_all();
	} else if (!store.active && wanted && directional_shadow.depth.is_valid() && (kept.depth.is_null() || store.steady_frames > DirectionalShadowTileStore::FRAMES_UNTIL_USE)) {
		if (kept.depth.is_valid()) {
			RD::get_singleton()->texture_copy(kept.depth, directional_shadow.depth, Vector3(), Vector3(), size, 0, 0, 0, 0);
			kept.free_map(RD::get_singleton());
		}
		store.active = true;
	} else if (store.active) {
		_shrink_directional_shadow_tiles();
	}
	return p_all_cached && ensure_directional_shadow_static_atlas();
}

void LightStorage::directional_shadow_keep_tiles(const KeptShadowTiles &p_tiles, const Rect2i &p_zone) {
	DirectionalShadowTileStore &store = directional_shadow.tile_store;
	const Size2i slot_size = (p_zone.size + Size2i(DirectionalShadowTileStore::SIDE - 1, DirectionalShadowTileStore::SIDE - 1)) / DirectionalShadowTileStore::SIDE;
	if (store.slot_size != slot_size) {
		_free_directional_shadow_tiles();
		store.slot_size = slot_size;
	}
	const uint32_t needed = store.begin(p_tiles, p_zone);
	if (needed > store.slot_count) {
		const uint32_t slots = DirectionalShadowTileStore::get_slot_count_for(needed);
		const RID depth = _create_directional_shadow_tiles(slots);
		if (depth.is_null()) {
			store.has_no_memory = true;
			directional_shadow.static_atlas.invalidate();
			ERR_FAIL_MSG("There is no video memory for the covered parts of the directional shadow. A whole second map is used.");
		}
		if (store.depth.is_valid()) {
			const Size2i old_size = store.get_map_size(store.slot_count);
			RD::get_singleton()->texture_copy(store.depth, depth, Vector3(), Vector3(), Vector3(old_size.x, old_size.y, 1), 0, 0, 0, 0);
			RD::get_singleton()->free_rid(store.depth);
		}
		store.depth = depth;
		store.add_slots(slots);
	}
	store.finish(p_tiles);
}

void LightStorage::directional_shadow_restore_tiles() {
	DirectionalShadowTileStore &store = directional_shadow.tile_store;
	if (!store.restore.from.is_empty()) {
		RD::get_singleton()->texture_copy_parts(store.depth, directional_shadow.depth, store.restore.from, &store.restore.to);
	}
	store.restore.clear();
}

void LightStorage::directional_shadow_save_tiles() {
	DirectionalShadowTileStore &store = directional_shadow.tile_store;
	if (!store.save.from.is_empty()) {
		RD::get_singleton()->texture_copy_parts(directional_shadow.depth, store.depth, store.save.from, &store.save.to);
	}
	store.save.clear();
}

bool LightStorage::ensure_directional_shadow_static_atlas() {
	if (directional_shadow.tile_store.active) {
		return directional_shadow.depth.is_valid();
	}
	return directional_shadow.static_atlas.ensure(RD::get_singleton(), Size2i(directional_shadow.size, directional_shadow.size), get_shadow_atlas_depth_format(directional_shadow.use_16_bits), get_shadow_atlas_depth_usage_bits());
}

bool LightStorage::ensure_directional_shadow_spread_atlas(RID p_light_instance) {
	const RSE::LightDirectionalShadowMode mode = light_directional_get_shadow_mode(light_instance_get_base_light(p_light_instance));
	const int size = directional_shadow.size;
	const Size2i zone(mode == RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS ? size / 2 : size, mode == RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL ? size : size / 2);
	return directional_shadow.spread_atlas.ensure(RD::get_singleton(), zone, get_shadow_atlas_depth_format(directional_shadow.use_16_bits), get_shadow_atlas_depth_usage_bits());
}

void LightStorage::directional_shadow_atlas_set_size(int p_size, bool p_16_bits) {
	p_size = p_size > 4096 ? (p_size + 1023) / 1024 * 1024 : Math::nearest_power_of_2_templated(p_size);

	if (directional_shadow.size == p_size && directional_shadow.use_16_bits == p_16_bits) {
		return;
	}

	directional_shadow.size = p_size;
	directional_shadow.use_16_bits = p_16_bits;

	if (directional_shadow.depth.is_valid()) {
		RD::get_singleton()->free_rid(directional_shadow.depth);
		directional_shadow.depth = RID();
		directional_shadow.fb = RID();
		RendererSceneRenderRD::get_singleton()->base_uniforms_changed();
	}
	_free_directional_shadow_tiles();
	directional_shadow.tile_store.has_no_memory = false;
	directional_shadow.static_atlas.reset(RD::get_singleton());
	directional_shadow.spread_atlas.reset(RD::get_singleton());
}

void LightStorage::set_directional_shadow_count(int p_count) {
	if (p_count > 0 && directional_shadow.drawn_light_count != p_count) {
		directional_shadow.live_tiles.mark_all();
		directional_shadow.drawn_light_count = p_count;
	}
	directional_shadow.light_count = p_count;
	directional_shadow.current_light = 0;
}

static Rect2i _get_directional_shadow_rect(int p_size, int p_shadow_count, int p_shadow_index) {
	int split_h = 1;
	int split_v = 1;

	while (split_h * split_v < p_shadow_count) {
		if (split_h == split_v) {
			split_h <<= 1;
		} else {
			split_v <<= 1;
		}
	}

	Rect2i rect(0, 0, p_size, p_size);
	rect.size.width /= split_h;
	rect.size.height /= split_v;

	rect.position.x = rect.size.width * (p_shadow_index % split_h);
	rect.position.y = rect.size.height * (p_shadow_index / split_h);

	return rect;
}

Rect2i LightStorage::get_directional_shadow_rect() {
	return _get_directional_shadow_rect(directional_shadow.size, directional_shadow.light_count, directional_shadow.current_light);
}

int LightStorage::get_directional_light_shadow_size(RID p_light_instance) {
	ERR_FAIL_COND_V(directional_shadow.light_count == 0, 0);

	Rect2i r = _get_directional_shadow_rect(directional_shadow.size, directional_shadow.light_count, 0);

	LightInstance *light_instance = light_instance_owner.get_or_null(p_light_instance);
	ERR_FAIL_NULL_V(light_instance, 0);

	switch (light_directional_get_shadow_mode(light_instance->light)) {
		case RSE::LIGHT_DIRECTIONAL_SHADOW_ORTHOGONAL:
			break; //none
		case RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_2_SPLITS:
			r.size.height /= 2;
			break;
		case RSE::LIGHT_DIRECTIONAL_SHADOW_PARALLEL_4_SPLITS:
			r.size /= 2;
			break;
	}

	return MAX(r.size.width, r.size.height);
}

/* SHADOW CUBEMAPS */

LightStorage::ShadowCubemap *LightStorage::_get_shadow_cubemap(int p_size) {
	if (!shadow_cubemaps.has(p_size)) {
		ShadowCubemap sc;
		{
			RD::TextureFormat tf;
			tf.format = get_cubemap_depth_format();
			tf.width = p_size;
			tf.height = p_size;
			tf.texture_type = RD::TEXTURE_TYPE_CUBE;
			tf.array_layers = 6;
			tf.usage_bits = get_cubemap_depth_usage_bits();
			sc.cubemap = RD::get_singleton()->texture_create(tf, RD::TextureView());
		}

		for (int i = 0; i < 6; i++) {
			RID side_texture = RD::get_singleton()->texture_create_shared_from_slice(RD::TextureView(), sc.cubemap, i, 0);
			Vector<RID> fbtex;
			fbtex.push_back(side_texture);
			sc.side_fb[i] = RD::get_singleton()->framebuffer_create(fbtex);
		}

		shadow_cubemaps[p_size] = sc;
	}

	return &shadow_cubemaps[p_size];
}

RID LightStorage::get_cubemap(int p_size) {
	ShadowCubemap *cubemap = _get_shadow_cubemap(p_size);

	return cubemap->cubemap;
}

RID LightStorage::get_cubemap_fb(int p_size, int p_pass) {
	ShadowCubemap *cubemap = _get_shadow_cubemap(p_size);

	return cubemap->side_fb[p_pass];
}

RD::DataFormat LightStorage::get_cubemap_depth_format() {
	return RD::get_singleton()->texture_is_format_supported_for_usage(RD::DATA_FORMAT_D32_SFLOAT, RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) ? RD::DATA_FORMAT_D32_SFLOAT : RD::DATA_FORMAT_X8_D24_UNORM_PACK32;
}

uint32_t LightStorage::get_cubemap_depth_usage_bits() {
	return RD::TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT;
}

bool LightStorage::get_shadow_cubemaps_used() const {
	return shadow_cubemaps_used;
}

bool LightStorage::get_shadow_dual_paraboloid_used() const {
	return shadow_dual_paraboloid_used;
}

static float _directional_strength(const float p_color[3], float p_energy) {
	return p_energy * MAX(p_color[0], MAX(p_color[1], p_color[2]));
}

uint32_t LightStorage::get_primary_directional_index(uint32_t p_count) const {
	uint32_t primary = 0;
	for (uint32_t i = 1; directional_lights && i < p_count; i++) {
		if (_directional_strength(directional_lights[i].color, directional_lights[i].energy) > _directional_strength(directional_lights[primary].color, directional_lights[primary].energy)) {
			primary = i;
		}
	}
	return primary;
}

uint32_t LightStorage::get_other_directional_lights(uint32_t p_count) const {
	const uint32_t primary = get_primary_directional_index(p_count);
	uint32_t others = 0;
	for (uint32_t i = 0; directional_lights && i < p_count; i++) {
		if (i == primary || _directional_strength(directional_lights[i].color, directional_lights[i].energy) == 0.0f) {
			continue;
		}
		others |= 1U << i;
	}
	return others;
}

LightStorage::DirectionalFilter LightStorage::get_primary_directional_filter(uint32_t p_count) const {
	DirectionalFilter filter;
	if (p_count == 0 || !directional_lights) {
		return filter;
	}
	const uint32_t primary = get_primary_directional_index(p_count);
	filter.radius = directional_lights[primary].soft_shadow_scale;
	filter.specular = directional_lights[primary].specular;
	filter.blend_splits = directional_lights[primary].blend_splits;
	filter.split_blend_start = directional_lights[primary].split_blend_start;
	filter.fade_by_distance = (directional_lights[primary].fade_by_distance & ~DIRECTIONAL_ROUND_ZONES) != 0;
	filter.round_zones = (directional_lights[primary].fade_by_distance & DIRECTIONAL_ROUND_ZONES) != 0;
	for (uint32_t i = 0; p_count > 1 && i < p_count; i++) {
		filter.shadowed_lights += directional_lights[i].shadow_opacity > 0.001f ? 1 : 0;
	}
	return filter;
}

bool LightStorage::get_primary_directional_shadow_data(uint32_t p_count, float r_matrices[4][16], float r_splits[4], float r_bias[4], float r_normal_bias[4], float &r_opacity, float &r_fade_from, float &r_fade_to, float r_cloud_u[4], float r_cloud_v[4], float r_cloud_plane[4], float &r_cloud_strength, float &r_cloud_exp, RID &r_cloud_tex) const {
	if (p_count == 0 || !directional_lights) {
		return false;
	}
	const uint32_t primary = get_primary_directional_index(p_count);
	const DirectionalLightData &d = directional_lights[primary];
	memcpy(r_matrices, d.shadow_matrices, sizeof(d.shadow_matrices));
	memcpy(r_splits, d.shadow_split_offsets, sizeof(d.shadow_split_offsets));
	memcpy(r_bias, d.shadow_bias, sizeof(d.shadow_bias));
	memcpy(r_normal_bias, d.shadow_normal_bias, sizeof(d.shadow_normal_bias));
	memcpy(r_cloud_u, d.cloud_shadow_u, sizeof(d.cloud_shadow_u));
	memcpy(r_cloud_v, d.cloud_shadow_v, sizeof(d.cloud_shadow_v));
	memcpy(r_cloud_plane, d.cloud_shadow_plane, sizeof(d.cloud_shadow_plane));
	r_opacity = d.shadow_opacity;
	r_fade_from = d.fade_from;
	r_fade_to = d.fade_to;
	r_cloud_strength = d.cloud_shadow_strength;
	r_cloud_exp = d.cloud_shadow_exponent;
	r_cloud_tex = directional_cloud_shadow_textures[primary];
	return d.shadow_opacity > 0.001f;
}
