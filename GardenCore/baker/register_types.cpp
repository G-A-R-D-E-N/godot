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

#include "baker_ao_api.h"
#include "baker_impostor_api.h"
#include "baker_loose_cache.h"
#include "baker_proxy_api.h"
#include "baker_scenery_geometry.h"
#include "garden_texture_baker.h"

#include "core/config/engine.h"
#include "core/object/class_db.h"

static GardenTextureBaker *_garden_texture_baker_singleton = nullptr;

void initialize_garden_texture_baker_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_CORE) {
		GardenTextureBaker::register_project_settings();
	}

	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		GDREGISTER_CLASS(GardenTextureBaker);
		GDREGISTER_CLASS(GardenSceneryBaker);
		GDREGISTER_CLASS(GardenSceneryGeometry);
		GDREGISTER_CLASS(GardenSceneryMesh);
		GDREGISTER_CLASS(GardenAmbientOcclusion);
		GDREGISTER_CLASS(GardenImpostorBaker);

		_garden_texture_baker_singleton = memnew(GardenTextureBaker);
		Engine::get_singleton()->add_singleton(
				Engine::Singleton("GardenTextureBaker", GardenTextureBaker::get_singleton()));
	}
}

void uninitialize_garden_texture_baker_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		if (_garden_texture_baker_singleton) {
			Engine::get_singleton()->remove_singleton("GardenTextureBaker");
			memdelete(_garden_texture_baker_singleton);
			_garden_texture_baker_singleton = nullptr;
		}
	}

	if (p_level == MODULE_INITIALIZATION_LEVEL_CORE) {
		GardenBaker::clear_loose_cache_sessions();
	}
}
