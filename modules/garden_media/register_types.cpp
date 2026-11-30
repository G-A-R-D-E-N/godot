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

#include "media_renderer_rd.h"
#include "media_server.h"
#include "medium_instance_3d.h"

#include "core/config/engine.h"
#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "servers/rendering/rendering_server.h"

static GardenMediaServer *media_server = nullptr;
static MediaRendererRD *media_renderer = nullptr;

static void _free_media_device() {
	if (media_renderer) {
		media_renderer->free_device_resources();
	}
}

void initialize_garden_media_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		GDREGISTER_CLASS(MediumInstance3D);
		return;
	}
	if (p_level != MODULE_INITIALIZATION_LEVEL_SERVERS) {
		return;
	}
	GDREGISTER_CLASS(MediumMaterial);
	GDREGISTER_ABSTRACT_CLASS(GardenMediaServer);
	MediaRendererRD::register_settings();
	media_server = memnew(GardenMediaServer);
	Engine::get_singleton()->add_singleton(Engine::Singleton("GardenMedia", media_server));
	media_renderer = memnew(MediaRendererRD);
	RendererRD::MediaRenderer::set_singleton(media_renderer);
}

void uninitialize_garden_media_module(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SERVERS) {
		return;
	}
	if (media_renderer && RenderingServer::get_singleton()) {
		RenderingServer::get_singleton()->call_on_render_thread(callable_mp_static(&_free_media_device));
		RenderingServer::get_singleton()->sync();
	}
	RendererRD::MediaRenderer::set_singleton(nullptr);
	if (media_renderer) {
		memdelete(media_renderer);
		media_renderer = nullptr;
	}
	Engine::get_singleton()->remove_singleton("GardenMedia");
	if (media_server) {
		memdelete(media_server);
		media_server = nullptr;
	}
}
