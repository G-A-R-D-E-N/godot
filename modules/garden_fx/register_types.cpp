#include "register_types.h"

#include "fx_assets.h"
#include "fx_collision.h"
#include "fx_force.h"
#include "fx_instance_3d.h"
#include "fx_server.h"
#include "fx_track.h"

#include "core/config/engine.h"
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
