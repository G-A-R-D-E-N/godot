/**************************************************************************/
/*  register_types.cpp                                                    */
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

#include "register_types.h"

#include "fx_assets.h"
#include "fx_collision.h"
#include "fx_force.h"
#include "fx_instance_3d.h"
#include "fx_server.h"
#include "fx_track.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "servers/rendering/rendering_server.h"

static FxServer *fx_server = nullptr;

static void _free_fx_device() {
	if (fx_server) {
		fx_server->free_device_resources();
	}
}

void initialize_garden_fx_module(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, "rendering/garden_fx/lod_distance_scale", PROPERTY_HINT_RANGE, "0,16,0.01"), 1.0);
	GLOBAL_DEF(PropertyInfo(Variant::FLOAT, "rendering/garden_fx/lod_min_spawn_scale", PROPERTY_HINT_RANGE, "0,1,0.001"), 0.1);
	GLOBAL_DEF(PropertyInfo(Variant::INT, "rendering/garden_fx/medium_updates_per_second", PROPERTY_HINT_RANGE, "0,240,1"), 0);
	GDREGISTER_CLASS(FxTrack);
	GDREGISTER_CLASS(FxForce);
	GDREGISTER_CLASS(FxCollider);
	GDREGISTER_CLASS(FxSpawnRule);
	GDREGISTER_CLASS(FxEmitter);
	GDREGISTER_CLASS(FxSystem);
	GDREGISTER_CLASS(FxInstance3D);
	GDREGISTER_ABSTRACT_CLASS(FxServer);
	fx_server = memnew(FxServer);
	Engine::get_singleton()->add_singleton(Engine::Singleton("GardenFx", fx_server));
	fx_server->connect_frame();
}

void uninitialize_garden_fx_module(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE || fx_server == nullptr) {
		return;
	}
	fx_server->shutdown();
	if (RenderingServer::get_singleton()) {
		RenderingServer::get_singleton()->call_on_render_thread(callable_mp_static(&_free_fx_device));
		RenderingServer::get_singleton()->sync();
	}
	Engine::get_singleton()->remove_singleton("GardenFx");
	memdelete(fx_server);
	fx_server = nullptr;
}
