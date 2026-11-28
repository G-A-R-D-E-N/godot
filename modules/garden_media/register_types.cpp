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
