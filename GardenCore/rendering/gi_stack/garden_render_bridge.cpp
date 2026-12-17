/**************************************************************************/
/*  garden_render_bridge.cpp                                              */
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

#include "GardenCore/rendering/garden_render_hooks.h"

#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"

namespace RendererRD {

bool garden_query_env_snapshot(RID p_environment, GardenEnvSnapshot &r_out) {
	RendererSceneRenderRD *scene_render = RendererSceneRenderRD::get_singleton();
	if (!scene_render || p_environment.is_null()) {
		return false;
	}
	r_out.background = scene_render->environment_get_background(p_environment);
	r_out.bg_color = scene_render->environment_get_bg_color(p_environment);
	r_out.sky = scene_render->environment_get_sky(p_environment);
	r_out.bg_intensity = scene_render->environment_get_bg_intensity(p_environment);
	r_out.bg_energy_multiplier = scene_render->environment_get_bg_energy_multiplier(p_environment);
	r_out.sky_orientation = scene_render->environment_get_sky_orientation(p_environment);
	r_out.ambient_source = scene_render->environment_get_ambient_source(p_environment);
	r_out.ambient_light = scene_render->environment_get_ambient_light(p_environment);
	r_out.ambient_light_energy = scene_render->environment_get_ambient_light_energy(p_environment);
	r_out.ambient_sky_contribution = scene_render->environment_get_ambient_sky_contribution(p_environment);
	r_out.physical_light_units = scene_render->is_using_physical_light_units();
	r_out.sky_baked_exposure = r_out.sky.is_valid() ? scene_render->get_sky()->sky_get_baked_exposure(r_out.sky) : 1.0f;
	return true;
}

bool garden_is_using_physical_light_units() {
	RendererSceneRenderRD *scene_render = RendererSceneRenderRD::get_singleton();
	return scene_render ? scene_render->is_using_physical_light_units() : false;
}

} // namespace RendererRD
