/**************************************************************************/
/*  fx_instance_3d.cpp                                                    */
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

#include "fx_instance_3d.h"

#include "fx_server.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/templates/hashfuncs.h"
#include "scene/resources/3d/world_3d.h"

uint32_t FxInstance3D::_resolve_seed() const {
	if (seed != 0) {
		return uint32_t(seed);
	}
	Vector3 p = is_inside_tree() ? get_global_transform().origin : Vector3();
	uint32_t h = hash_murmur3_one_double(Math::snapped(double(p.x), 0.01));
	h = hash_murmur3_one_double(Math::snapped(double(p.y), 0.01), h);
	h = hash_murmur3_one_double(Math::snapped(double(p.z), 0.01), h);
	return MAX(hash_fmix32(h), 1u);
}

RID FxInstance3D::_resolve_medium() const {
	if (medium_target.is_empty() || !is_inside_tree()) {
		return RID();
	}
	Node *node = get_node_or_null(medium_target);
	if (node == nullptr || !node->has_method(SNAME("get_instance"))) {
		return RID();
	}
	Variant rid = node->call(SNAME("get_instance"));
	return rid.get_type() == Variant::RID ? RID(rid) : RID();
}

void FxInstance3D::_update_medium() {
	FxServer *server = FxServer::get_singleton();
	if (server == nullptr || instance.is_null()) {
		return;
	}
	RID medium = _resolve_medium();
	if (medium != pushed_medium) {
		pushed_medium = medium;
		server->instance_set_medium_target(instance, medium);
	}
	bool watch = !medium_target.is_empty();
	if (is_processing_internal() != watch) {
		set_process_internal(watch);
	}
}

void FxInstance3D::_system_changed() {
	FxServer *server = FxServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_set_system(instance, system);
	}
}

void FxInstance3D::_push_all() {
	FxServer *server = FxServer::get_singleton();
	if (server == nullptr || instance.is_null()) {
		return;
	}
	server->instance_set_scenario(instance, get_world_3d()->get_scenario());
	server->instance_set_transform(instance, get_global_transform());
	server->instance_set_system(instance, system);
	server->instance_set_seed(instance, _resolve_seed());
	server->instance_set_speed_scale(instance, speed_scale);
	server->instance_set_emitting(instance, emitting);
	server->instance_set_visible(instance, is_visible_in_tree());
	server->instance_set_paused(instance, !can_process());
	pushed_medium = RID();
	server->instance_set_medium_target(instance, RID());
	_update_medium();
}

void FxInstance3D::_notification(int p_what) {
	FxServer *server = FxServer::get_singleton();
	switch (p_what) {
		case NOTIFICATION_ENTER_WORLD: {
			if (server == nullptr) {
				return;
			}
			if (instance.is_null()) {
				instance = server->instance_create();
			}
			_push_all();
		} break;
		case NOTIFICATION_READY:
		case NOTIFICATION_INTERNAL_PROCESS: {
			_update_medium();
		} break;
		case NOTIFICATION_TRANSFORM_CHANGED: {
			if (server && instance.is_valid()) {
				server->instance_set_transform(instance, get_global_transform());
			}
		} break;
		case NOTIFICATION_VISIBILITY_CHANGED: {
			if (server && instance.is_valid()) {
				server->instance_set_visible(instance, is_visible_in_tree());
			}
		} break;
		case NOTIFICATION_PAUSED:
		case NOTIFICATION_UNPAUSED: {
			if (server && instance.is_valid()) {
				server->instance_set_paused(instance, !can_process());
			}
		} break;
		case NOTIFICATION_EXIT_WORLD: {
			if (server && instance.is_valid()) {
				server->instance_free(instance);
			}
			instance = RID();
			pushed_medium = RID();
			set_process_internal(false);
		} break;
	}
}

void FxInstance3D::set_system(const Ref<FxSystem> &p_system) {
	if (system == p_system) {
		return;
	}
	if (system.is_valid()) {
		system->disconnect_changed(callable_mp(this, &FxInstance3D::_system_changed));
	}
	system = p_system;
	if (system.is_valid()) {
		system->connect_changed(callable_mp(this, &FxInstance3D::_system_changed));
	}
	_system_changed();
}

void FxInstance3D::set_emitting(bool p_emitting) {
	emitting = p_emitting;
	FxServer *server = FxServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_set_emitting(instance, emitting);
	}
}

void FxInstance3D::set_seed(int p_seed) {
	seed = p_seed;
	FxServer *server = FxServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_set_seed(instance, _resolve_seed());
	}
}

void FxInstance3D::set_speed_scale(float p_scale) {
	speed_scale = MAX(p_scale, 0.0f);
	FxServer *server = FxServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_set_speed_scale(instance, speed_scale);
	}
}

void FxInstance3D::set_medium_target(const NodePath &p_path) {
	medium_target = p_path;
	if (is_inside_tree()) {
		_update_medium();
	}
}

void FxInstance3D::restart() {
	FxServer *server = FxServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_restart(instance);
	}
}

float FxInstance3D::get_light_flux() const {
	FxServer *server = FxServer::get_singleton();
	return server && instance.is_valid() ? server->instance_get_light_flux(instance) : 0.0f;
}

void FxInstance3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_system", "system"), &FxInstance3D::set_system);
	ClassDB::bind_method(D_METHOD("get_system"), &FxInstance3D::get_system);
	ClassDB::bind_method(D_METHOD("set_emitting", "emitting"), &FxInstance3D::set_emitting);
	ClassDB::bind_method(D_METHOD("is_emitting"), &FxInstance3D::is_emitting);
	ClassDB::bind_method(D_METHOD("set_seed", "seed"), &FxInstance3D::set_seed);
	ClassDB::bind_method(D_METHOD("get_seed"), &FxInstance3D::get_seed);
	ClassDB::bind_method(D_METHOD("set_speed_scale", "scale"), &FxInstance3D::set_speed_scale);
	ClassDB::bind_method(D_METHOD("get_speed_scale"), &FxInstance3D::get_speed_scale);
	ClassDB::bind_method(D_METHOD("set_medium_target", "path"), &FxInstance3D::set_medium_target);
	ClassDB::bind_method(D_METHOD("get_medium_target"), &FxInstance3D::get_medium_target);
	ClassDB::bind_method(D_METHOD("restart"), &FxInstance3D::restart);
	ClassDB::bind_method(D_METHOD("get_instance"), &FxInstance3D::get_instance);
	ClassDB::bind_method(D_METHOD("get_light_flux"), &FxInstance3D::get_light_flux);

	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "system", PROPERTY_HINT_RESOURCE_TYPE, "FxSystem"), "set_system", "get_system");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "emitting"), "set_emitting", "is_emitting");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "seed", PROPERTY_HINT_RANGE, "0,2147483647,1"), "set_seed", "get_seed");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed_scale", PROPERTY_HINT_RANGE, "0,8,0.01,or_greater"), "set_speed_scale", "get_speed_scale");
	ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "medium_target", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "MediumInstance3D"), "set_medium_target", "get_medium_target");
}

FxInstance3D::FxInstance3D() {
	set_notify_transform(true);
}

FxInstance3D::~FxInstance3D() {
	if (system.is_valid()) {
		system->disconnect_changed(callable_mp(this, &FxInstance3D::_system_changed));
	}
	FxServer *server = FxServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_free(instance);
	}
}
