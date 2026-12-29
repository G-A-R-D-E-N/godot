/**************************************************************************/
/*  test_ray_scene_needed.h                                               */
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

#include "tests/test_macros.h"

#ifdef RD_ENABLED

#include "GardenCore/rendering/gi_stack/ray_scene.h"

#include "core/config/project_settings.h"

namespace TestRaySceneNeeded {

using RendererRD::RayScene;

constexpr const char *DDGI_SETTING = "rendering/global_illumination/ddgi/enabled";
constexpr const char *DIRECT_SETTING = "rendering/global_illumination/direct/enabled";
constexpr const char *RTGI_SETTING = "rendering/global_illumination/rtgi/enabled";
constexpr const char *PATH_TRACING_SETTING = "rendering/global_illumination/path_tracing/enabled";

void set_settings(const char *p_enabled) {
	for (const char *setting : { DDGI_SETTING, DIRECT_SETTING, RTGI_SETTING, PATH_TRACING_SETTING }) {
		ProjectSettings::get_singleton()->set_setting(setting, p_enabled != nullptr && String(p_enabled) == setting);
	}
}

TEST_CASE("[RayScene] Each ray traced feature alone makes the ray scene needed, and only while it is on") {
	for (const char *setting : { DDGI_SETTING, DIRECT_SETTING, RTGI_SETTING, PATH_TRACING_SETTING }) {
		set_settings(nullptr);
		CHECK_FALSE(RayScene::is_needed());
		set_settings(setting);
		CHECK(RayScene::is_needed());
		set_settings(nullptr);
		CHECK_FALSE(RayScene::is_needed());
		set_settings(setting);
		CHECK(RayScene::is_needed());
	}
	set_settings(nullptr);
}

} // namespace TestRaySceneNeeded

#endif
