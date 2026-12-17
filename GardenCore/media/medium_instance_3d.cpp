/**************************************************************************/
/*  medium_instance_3d.cpp                                                */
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

#include "medium_instance_3d.h"

#include "core/object/class_db.h"

void MediumInstance3D::_update_bounds() {
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	if (server == nullptr || instance.is_null()) {
		return;
	}
	server->instance_set_bounds(instance, AABB(-size * 0.5, size), voxel_size);
}

void MediumInstance3D::_update_shape() {
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	if (server == nullptr || instance.is_null()) {
		return;
	}
	server->instance_set_source(instance, GardenMediaServer::Source(shape));
	server->instance_set_density(instance, density);
	server->instance_set_shape(instance, edge_softness, noise_frequency, noise_amount, noise_scroll);
	server->instance_set_noise_offset(instance, noise_offset);
	server->instance_set_noise_shape(instance, noise_contrast, noise_stretch);
	server->instance_set_detail(instance, detail_amount, detail_frequency, detail_contrast, detail_stretch, detail_core, detail_scroll);
	server->instance_set_temperature(instance, temperature);
}

void MediumInstance3D::_update_visibility() {
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	if (server == nullptr || instance.is_null()) {
		return;
	}
	server->instance_set_visible(instance, is_visible_in_tree());
}

void MediumInstance3D::_notification(int p_what) {
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	switch (p_what) {
		case NOTIFICATION_ENTER_WORLD: {
			if (server == nullptr) {
				return;
			}
			if (instance.is_null()) {
				instance = server->instance_create();
			}
			server->instance_set_material(instance, material);
			server->instance_set_transform(instance, get_global_transform());
			_update_bounds();
			_update_shape();
			_update_visibility();
		} break;
		case NOTIFICATION_TRANSFORM_CHANGED: {
			if (server && instance.is_valid()) {
				server->instance_set_transform(instance, get_global_transform());
			}
		} break;
		case NOTIFICATION_VISIBILITY_CHANGED: {
			_update_visibility();
		} break;
		case NOTIFICATION_EXIT_WORLD: {
			if (server && instance.is_valid()) {
				server->instance_free(instance);
			}
			instance = RID();
		} break;
	}
}

void MediumInstance3D::set_material(const Ref<MediumMaterial> &p_material) {
	material = p_material;
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_set_material(instance, material);
	}
}

void MediumInstance3D::set_shape(Shape p_shape) {
	shape = p_shape;
	_update_shape();
}

void MediumInstance3D::set_size(const Vector3 &p_size) {
	size = Vector3(MAX(p_size.x, 0.01), MAX(p_size.y, 0.01), MAX(p_size.z, 0.01));
	_update_bounds();
	update_gizmos();
}

void MediumInstance3D::set_voxel_size(float p_size) {
	voxel_size = CLAMP(p_size, 0.005f, 4.0f);
	_update_bounds();
}

void MediumInstance3D::set_temperature(float p_kelvin) {
	temperature = MAX(p_kelvin, 0.0f);
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_set_temperature(instance, temperature);
	}
}

void MediumInstance3D::set_density(float p_density) {
	density = MAX(p_density, 0.0f);
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_set_density(instance, density);
	}
}

void MediumInstance3D::set_edge_softness(float p_softness) {
	edge_softness = MAX(p_softness, 0.0f);
	_update_shape();
}

void MediumInstance3D::set_noise_frequency(float p_frequency) {
	noise_frequency = MAX(p_frequency, 0.0f);
	_update_shape();
}

void MediumInstance3D::set_noise_amount(float p_amount) {
	noise_amount = CLAMP(p_amount, 0.0f, 1.0f);
	_update_shape();
}

void MediumInstance3D::set_noise_contrast(float p_contrast) {
	ERR_FAIL_COND(!Math::is_finite(p_contrast));
	noise_contrast = CLAMP(p_contrast, 0.1f, 20.0f);
	_update_shape();
}

void MediumInstance3D::set_noise_stretch(float p_stretch) {
	ERR_FAIL_COND(!Math::is_finite(p_stretch));
	noise_stretch = CLAMP(p_stretch, 0.1f, 10.0f);
	_update_shape();
}

void MediumInstance3D::set_detail_amount(float p_amount) {
	ERR_FAIL_COND(!Math::is_finite(p_amount));
	detail_amount = CLAMP(p_amount, 0.0f, 16.0f);
	_update_shape();
}

void MediumInstance3D::set_detail_frequency(float p_frequency) {
	ERR_FAIL_COND(!Math::is_finite(p_frequency));
	detail_frequency = CLAMP(p_frequency, 0.0f, 128.0f);
	_update_shape();
}

void MediumInstance3D::set_detail_contrast(float p_contrast) {
	ERR_FAIL_COND(!Math::is_finite(p_contrast));
	detail_contrast = CLAMP(p_contrast, 0.1f, 20.0f);
	_update_shape();
}

void MediumInstance3D::set_detail_stretch(float p_stretch) {
	ERR_FAIL_COND(!Math::is_finite(p_stretch));
	detail_stretch = CLAMP(p_stretch, 0.1f, 10.0f);
	_update_shape();
}

void MediumInstance3D::set_detail_core(float p_core) {
	ERR_FAIL_COND(!Math::is_finite(p_core));
	detail_core = CLAMP(p_core, 1.5f, 16.0f);
	_update_shape();
}

void MediumInstance3D::set_detail_scroll(const Vector3 &p_scroll) {
	ERR_FAIL_COND(!p_scroll.is_finite());
	detail_scroll = p_scroll;
	_update_shape();
}

void MediumInstance3D::set_noise_scroll(const Vector3 &p_scroll) {
	noise_scroll = p_scroll;
	_update_shape();
}

void MediumInstance3D::set_noise_offset(const Vector3 &p_offset) {
	ERR_FAIL_COND(!p_offset.is_finite());
	noise_offset = p_offset;
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_set_noise_offset(instance, noise_offset);
	}
}

void MediumInstance3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_material", "material"), &MediumInstance3D::set_material);
	ClassDB::bind_method(D_METHOD("get_material"), &MediumInstance3D::get_material);
	ClassDB::bind_method(D_METHOD("set_shape", "shape"), &MediumInstance3D::set_shape);
	ClassDB::bind_method(D_METHOD("get_shape"), &MediumInstance3D::get_shape);
	ClassDB::bind_method(D_METHOD("set_size", "size"), &MediumInstance3D::set_size);
	ClassDB::bind_method(D_METHOD("get_size"), &MediumInstance3D::get_size);
	ClassDB::bind_method(D_METHOD("set_voxel_size", "size"), &MediumInstance3D::set_voxel_size);
	ClassDB::bind_method(D_METHOD("get_voxel_size"), &MediumInstance3D::get_voxel_size);
	ClassDB::bind_method(D_METHOD("set_density", "density"), &MediumInstance3D::set_density);
	ClassDB::bind_method(D_METHOD("get_density"), &MediumInstance3D::get_density);
	ClassDB::bind_method(D_METHOD("set_edge_softness", "softness"), &MediumInstance3D::set_edge_softness);
	ClassDB::bind_method(D_METHOD("get_edge_softness"), &MediumInstance3D::get_edge_softness);
	ClassDB::bind_method(D_METHOD("set_noise_frequency", "frequency"), &MediumInstance3D::set_noise_frequency);
	ClassDB::bind_method(D_METHOD("get_noise_frequency"), &MediumInstance3D::get_noise_frequency);
	ClassDB::bind_method(D_METHOD("set_noise_amount", "amount"), &MediumInstance3D::set_noise_amount);
	ClassDB::bind_method(D_METHOD("get_noise_amount"), &MediumInstance3D::get_noise_amount);
	ClassDB::bind_method(D_METHOD("set_noise_contrast", "contrast"), &MediumInstance3D::set_noise_contrast);
	ClassDB::bind_method(D_METHOD("get_noise_contrast"), &MediumInstance3D::get_noise_contrast);
	ClassDB::bind_method(D_METHOD("set_noise_stretch", "stretch"), &MediumInstance3D::set_noise_stretch);
	ClassDB::bind_method(D_METHOD("get_noise_stretch"), &MediumInstance3D::get_noise_stretch);
	ClassDB::bind_method(D_METHOD("set_detail_amount", "amount"), &MediumInstance3D::set_detail_amount);
	ClassDB::bind_method(D_METHOD("get_detail_amount"), &MediumInstance3D::get_detail_amount);
	ClassDB::bind_method(D_METHOD("set_detail_frequency", "frequency"), &MediumInstance3D::set_detail_frequency);
	ClassDB::bind_method(D_METHOD("get_detail_frequency"), &MediumInstance3D::get_detail_frequency);
	ClassDB::bind_method(D_METHOD("set_detail_contrast", "contrast"), &MediumInstance3D::set_detail_contrast);
	ClassDB::bind_method(D_METHOD("get_detail_contrast"), &MediumInstance3D::get_detail_contrast);
	ClassDB::bind_method(D_METHOD("set_detail_stretch", "stretch"), &MediumInstance3D::set_detail_stretch);
	ClassDB::bind_method(D_METHOD("get_detail_stretch"), &MediumInstance3D::get_detail_stretch);
	ClassDB::bind_method(D_METHOD("set_detail_core", "core"), &MediumInstance3D::set_detail_core);
	ClassDB::bind_method(D_METHOD("get_detail_core"), &MediumInstance3D::get_detail_core);
	ClassDB::bind_method(D_METHOD("set_detail_scroll", "scroll"), &MediumInstance3D::set_detail_scroll);
	ClassDB::bind_method(D_METHOD("get_detail_scroll"), &MediumInstance3D::get_detail_scroll);
	ClassDB::bind_method(D_METHOD("set_noise_scroll", "scroll"), &MediumInstance3D::set_noise_scroll);
	ClassDB::bind_method(D_METHOD("get_noise_scroll"), &MediumInstance3D::get_noise_scroll);
	ClassDB::bind_method(D_METHOD("set_noise_offset", "offset"), &MediumInstance3D::set_noise_offset);
	ClassDB::bind_method(D_METHOD("get_noise_offset"), &MediumInstance3D::get_noise_offset);
	ClassDB::bind_method(D_METHOD("set_temperature", "kelvin"), &MediumInstance3D::set_temperature);
	ClassDB::bind_method(D_METHOD("get_temperature"), &MediumInstance3D::get_temperature);
	ClassDB::bind_method(D_METHOD("get_instance"), &MediumInstance3D::get_instance);

	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "material", PROPERTY_HINT_RESOURCE_TYPE, "MediumMaterial"), "set_material", "get_material");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shape", PROPERTY_HINT_ENUM, "Box,Ellipsoid,Particles"), "set_shape", "get_shape");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "size", PROPERTY_HINT_NONE, "suffix:m"), "set_size", "get_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "voxel_size", PROPERTY_HINT_RANGE, "0.005,4,0.001,suffix:m"), "set_voxel_size", "get_voxel_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "density", PROPERTY_HINT_RANGE, "0,16,0.001,or_greater"), "set_density", "get_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "edge_softness", PROPERTY_HINT_RANGE, "0,8,0.001,or_greater,suffix:m"), "set_edge_softness", "get_edge_softness");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "noise_frequency", PROPERTY_HINT_RANGE, "0,32,0.001,or_greater,suffix:1/m"), "set_noise_frequency", "get_noise_frequency");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "noise_amount", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_noise_amount", "get_noise_amount");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "noise_contrast", PROPERTY_HINT_RANGE, "0.1,20,0.01"), "set_noise_contrast", "get_noise_contrast");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "noise_stretch", PROPERTY_HINT_RANGE, "0.1,10,0.01"), "set_noise_stretch", "get_noise_stretch");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_amount", PROPERTY_HINT_RANGE, "0,16,0.01"), "set_detail_amount", "get_detail_amount");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_frequency", PROPERTY_HINT_RANGE, "0,128,0.01,suffix:1/m"), "set_detail_frequency", "get_detail_frequency");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_contrast", PROPERTY_HINT_RANGE, "0.1,20,0.01"), "set_detail_contrast", "get_detail_contrast");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_stretch", PROPERTY_HINT_RANGE, "0.1,10,0.01"), "set_detail_stretch", "get_detail_stretch");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_core", PROPERTY_HINT_RANGE, "1.5,16,0.01"), "set_detail_core", "get_detail_core");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "detail_scroll", PROPERTY_HINT_NONE, "suffix:m/s"), "set_detail_scroll", "get_detail_scroll");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "noise_scroll", PROPERTY_HINT_NONE, "suffix:m/s"), "set_noise_scroll", "get_noise_scroll");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "noise_offset", PROPERTY_HINT_NONE, "suffix:m"), "set_noise_offset", "get_noise_offset");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "temperature", PROPERTY_HINT_RANGE, "0,6000,1,or_greater,suffix:K"), "set_temperature", "get_temperature");

	BIND_ENUM_CONSTANT(SHAPE_BOX);
	BIND_ENUM_CONSTANT(SHAPE_ELLIPSOID);
	BIND_ENUM_CONSTANT(SHAPE_PARTICLES);
}

MediumInstance3D::MediumInstance3D() {
	set_notify_transform(true);
}

MediumInstance3D::~MediumInstance3D() {
	GardenMediaServer *server = GardenMediaServer::get_singleton();
	if (server && instance.is_valid()) {
		server->instance_free(instance);
	}
}
