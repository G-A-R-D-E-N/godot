/**************************************************************************/
/*  media_server.cpp                                                      */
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

#include "media_server.h"

#include "core/object/class_db.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/rendering_server_globals.h"

void MediumMaterial::set_extinction(float p_per_m) {
	extinction = MAX(p_per_m, 0.0f);
	emit_changed();
}

void MediumMaterial::set_extinction_tint(const Color &p_tint) {
	extinction_tint = Color(MAX(p_tint.r, 0.0f), MAX(p_tint.g, 0.0f), MAX(p_tint.b, 0.0f));
	emit_changed();
}

void MediumMaterial::set_albedo(const Color &p_albedo) {
	albedo = Color(CLAMP(p_albedo.r, 0.0f, 1.0f), CLAMP(p_albedo.g, 0.0f, 1.0f), CLAMP(p_albedo.b, 0.0f, 1.0f));
	emit_changed();
}

void MediumMaterial::set_emission(const Color &p_emission) {
	emission = Color(MAX(p_emission.r, 0.0f), MAX(p_emission.g, 0.0f), MAX(p_emission.b, 0.0f));
	emit_changed();
}

void MediumMaterial::set_emission_energy(float p_nits_per_m) {
	emission_energy = MAX(p_nits_per_m, 0.0f);
	emit_changed();
}

void MediumMaterial::set_phase(Phase p_phase) {
	phase = p_phase;
	emit_changed();
}

void MediumMaterial::set_anisotropy(float p_g) {
	anisotropy = CLAMP(p_g, -0.995f, 0.995f);
	emit_changed();
}

void MediumMaterial::set_back_anisotropy(float p_g) {
	back_anisotropy = CLAMP(p_g, -0.995f, 0.995f);
	emit_changed();
}

void MediumMaterial::set_forward_weight(float p_weight) {
	forward_weight = CLAMP(p_weight, 0.0f, 1.0f);
	emit_changed();
}

void MediumMaterial::set_draine_alpha(float p_alpha) {
	draine_alpha = MAX(p_alpha, 0.0f);
	emit_changed();
}

void MediumMaterial::set_temperature_scale(float p_scale) {
	temperature_scale = MAX(p_scale, 0.0f);
	emit_changed();
}

void MediumMaterial::set_emission_display_referred(bool p_enabled) {
	emission_display_referred = p_enabled;
	emit_changed();
}

GardenMedia::Medium MediumMaterial::to_medium() const {
	Vector3 sigma_t = Vector3(extinction_tint.r, extinction_tint.g, extinction_tint.b) * extinction;
	GardenMedia::Medium m = GardenMedia::Medium::from_albedo(sigma_t, Vector3(albedo.r, albedo.g, albedo.b));
	m.emission = Vector3(emission.r, emission.g, emission.b) * emission_energy;
	m.phase = GardenMedia::PhaseKind(phase);
	m.g_forward = anisotropy;
	m.g_back = back_anisotropy;
	m.forward_weight = forward_weight;
	m.draine_alpha = draine_alpha;
	m.temperature_scale = temperature_scale;
	m.display_emission = emission_display_referred;
	return m;
}

void MediumMaterial::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_extinction", "per_m"), &MediumMaterial::set_extinction);
	ClassDB::bind_method(D_METHOD("get_extinction"), &MediumMaterial::get_extinction);
	ClassDB::bind_method(D_METHOD("set_extinction_tint", "tint"), &MediumMaterial::set_extinction_tint);
	ClassDB::bind_method(D_METHOD("get_extinction_tint"), &MediumMaterial::get_extinction_tint);
	ClassDB::bind_method(D_METHOD("set_albedo", "albedo"), &MediumMaterial::set_albedo);
	ClassDB::bind_method(D_METHOD("get_albedo"), &MediumMaterial::get_albedo);
	ClassDB::bind_method(D_METHOD("set_emission", "emission"), &MediumMaterial::set_emission);
	ClassDB::bind_method(D_METHOD("get_emission"), &MediumMaterial::get_emission);
	ClassDB::bind_method(D_METHOD("set_emission_energy", "nits_per_m"), &MediumMaterial::set_emission_energy);
	ClassDB::bind_method(D_METHOD("get_emission_energy"), &MediumMaterial::get_emission_energy);
	ClassDB::bind_method(D_METHOD("set_phase", "phase"), &MediumMaterial::set_phase);
	ClassDB::bind_method(D_METHOD("get_phase"), &MediumMaterial::get_phase);
	ClassDB::bind_method(D_METHOD("set_anisotropy", "g"), &MediumMaterial::set_anisotropy);
	ClassDB::bind_method(D_METHOD("get_anisotropy"), &MediumMaterial::get_anisotropy);
	ClassDB::bind_method(D_METHOD("set_back_anisotropy", "g"), &MediumMaterial::set_back_anisotropy);
	ClassDB::bind_method(D_METHOD("get_back_anisotropy"), &MediumMaterial::get_back_anisotropy);
	ClassDB::bind_method(D_METHOD("set_forward_weight", "weight"), &MediumMaterial::set_forward_weight);
	ClassDB::bind_method(D_METHOD("get_forward_weight"), &MediumMaterial::get_forward_weight);
	ClassDB::bind_method(D_METHOD("set_draine_alpha", "alpha"), &MediumMaterial::set_draine_alpha);
	ClassDB::bind_method(D_METHOD("get_draine_alpha"), &MediumMaterial::get_draine_alpha);
	ClassDB::bind_method(D_METHOD("set_temperature_scale", "scale"), &MediumMaterial::set_temperature_scale);
	ClassDB::bind_method(D_METHOD("get_temperature_scale"), &MediumMaterial::get_temperature_scale);
	ClassDB::bind_method(D_METHOD("set_emission_display_referred", "enabled"), &MediumMaterial::set_emission_display_referred);
	ClassDB::bind_method(D_METHOD("is_emission_display_referred"), &MediumMaterial::is_emission_display_referred);

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "extinction", PROPERTY_HINT_RANGE, "0,100,0.001,or_greater,suffix:1/m"), "set_extinction", "get_extinction");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "extinction_tint", PROPERTY_HINT_COLOR_NO_ALPHA), "set_extinction_tint", "get_extinction_tint");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "albedo", PROPERTY_HINT_COLOR_NO_ALPHA), "set_albedo", "get_albedo");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "emission", PROPERTY_HINT_COLOR_NO_ALPHA), "set_emission", "get_emission");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "emission_energy", PROPERTY_HINT_RANGE, "0,100000,0.01,or_greater,suffix:nt/m"), "set_emission_energy", "get_emission_energy");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "phase", PROPERTY_HINT_ENUM, "Isotropic,Henyey-Greenstein,Two Lobe,Draine"), "set_phase", "get_phase");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "anisotropy", PROPERTY_HINT_RANGE, "-0.995,0.995,0.001"), "set_anisotropy", "get_anisotropy");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "back_anisotropy", PROPERTY_HINT_RANGE, "-0.995,0.995,0.001"), "set_back_anisotropy", "get_back_anisotropy");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "forward_weight", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_forward_weight", "get_forward_weight");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "draine_alpha", PROPERTY_HINT_RANGE, "0,10,0.001,or_greater"), "set_draine_alpha", "get_draine_alpha");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "temperature_scale", PROPERTY_HINT_RANGE, "0,10,0.001,or_greater"), "set_temperature_scale", "get_temperature_scale");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "emission_display_referred"), "set_emission_display_referred", "is_emission_display_referred");

	BIND_ENUM_CONSTANT(PHASE_ISOTROPIC);
	BIND_ENUM_CONSTANT(PHASE_HENYEY_GREENSTEIN);
	BIND_ENUM_CONSTANT(PHASE_TWO_LOBE);
	BIND_ENUM_CONSTANT(PHASE_DRAINE);
}

void GardenMediaServer::_recount() {
	uint32_t count = 0;
	for (const RID &rid : instances) {
		Instance *instance = instance_owner.get_or_null(rid);
		if (instance && instance->visible) {
			count++;
		}
	}
	visible_count = count;
}

RID GardenMediaServer::instance_create() {
	MutexLock lock(mutex);
	RID rid = instance_owner.make_rid();
	Instance *instance = instance_owner.get_or_null(rid);
	instance->data.rid = rid;
	instance->data.bounds = AABB(Vector3(-0.5, -0.5, -0.5), Vector3(1, 1, 1));
	instances.push_back(rid);
	layout_version++;
	_recount();
	return rid;
}

void GardenMediaServer::instance_free(RID p_instance) {
	MutexLock lock(mutex);
	ERR_FAIL_COND(!instance_owner.owns(p_instance));
	instance_owner.free(p_instance);
	instances.erase(p_instance);
	layout_version++;
	_recount();
}

void GardenMediaServer::instance_set_transform(RID p_instance, const Transform3D &p_transform) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	instance->data.transform = p_transform;
}

void GardenMediaServer::instance_set_bounds(RID p_instance, const AABB &p_bounds, float p_voxel_size) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	ERR_FAIL_COND(!(p_voxel_size > 0.0f));
	ERR_FAIL_COND(!(p_bounds.size.x > 0.0f && p_bounds.size.y > 0.0f && p_bounds.size.z > 0.0f));
	if (instance->data.bounds == p_bounds && instance->data.voxel_size == p_voxel_size) {
		return;
	}
	instance->data.bounds = p_bounds;
	instance->data.voxel_size = p_voxel_size;
	layout_version++;
}

void GardenMediaServer::instance_set_material(RID p_instance, const Ref<MediumMaterial> &p_material) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	instance->material = p_material;
}

void GardenMediaServer::instance_set_source(RID p_instance, Source p_source) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	if (instance->data.source == p_source) {
		return;
	}
	instance->data.source = p_source;
	layout_version++;
}

void GardenMediaServer::instance_set_density(RID p_instance, float p_density) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	instance->data.density = MAX(p_density, 0.0f);
}

void GardenMediaServer::instance_set_shape(RID p_instance, float p_edge_softness, float p_noise_frequency, float p_noise_amount, const Vector3 &p_noise_scroll) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	instance->data.edge_softness = MAX(p_edge_softness, 0.0f);
	instance->data.noise_frequency = MAX(p_noise_frequency, 0.0f);
	instance->data.noise_amount = CLAMP(p_noise_amount, 0.0f, 1.0f);
	instance->data.noise_scroll = p_noise_scroll;
}

void GardenMediaServer::instance_set_noise_offset(RID p_instance, const Vector3 &p_offset) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	ERR_FAIL_COND(!p_offset.is_finite());
	instance->data.noise_offset = p_offset;
}

void GardenMediaServer::instance_set_noise_shape(RID p_instance, float p_contrast, float p_stretch) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	ERR_FAIL_COND(!Math::is_finite(p_contrast) || !Math::is_finite(p_stretch));
	instance->data.noise_contrast = CLAMP(p_contrast, 0.1f, 20.0f);
	instance->data.noise_stretch = CLAMP(p_stretch, 0.1f, 10.0f);
}

void GardenMediaServer::instance_set_detail(RID p_instance, float p_amount, float p_frequency, float p_contrast, float p_stretch, float p_core, const Vector3 &p_scroll) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	ERR_FAIL_COND(!Math::is_finite(p_amount) || !Math::is_finite(p_frequency) || !Math::is_finite(p_contrast));
	ERR_FAIL_COND(!Math::is_finite(p_stretch) || !Math::is_finite(p_core) || !p_scroll.is_finite());
	instance->data.detail_amount = CLAMP(p_amount, 0.0f, 16.0f);
	instance->data.detail_frequency = CLAMP(p_frequency, 0.0f, 128.0f);
	instance->data.detail_contrast = CLAMP(p_contrast, 0.1f, 20.0f);
	instance->data.detail_stretch = CLAMP(p_stretch, 0.1f, 10.0f);
	instance->data.detail_core = CLAMP(p_core, 1.5f, 16.0f);
	instance->data.detail_scroll = p_scroll;
}

void GardenMediaServer::instance_set_temperature(RID p_instance, float p_kelvin) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	instance->data.temperature = MAX(p_kelvin, 0.0f);
}

void GardenMediaServer::instance_set_visible(RID p_instance, bool p_visible) {
	MutexLock lock(mutex);
	Instance *instance = instance_owner.get_or_null(p_instance);
	ERR_FAIL_NULL(instance);
	if (instance->visible == p_visible) {
		return;
	}
	instance->visible = p_visible;
	_recount();
}

int GardenMediaServer::get_visible_count() const {
	MutexLock lock(mutex);
	return int(visible_count);
}

void GardenMediaServer::report_drawn(uint32_t p_count, uint64_t p_frame) {
	drawn_count.set(p_count);
	drawn_frame.set(p_frame);
}

int GardenMediaServer::get_drawn_count() const {
	uint64_t frame = drawn_frame.get();
	uint64_t now = RSG::rasterizer ? RSG::rasterizer->get_frame_number() : frame;
	return frame + DRAWN_STALE_FRAMES >= now ? int(drawn_count.get()) : 0;
}

uint32_t GardenMediaServer::snapshot(LocalVector<Snapshot> &r_out) const {
	MutexLock lock(mutex);
	r_out.clear();
	if (visible_count == 0) {
		return layout_version;
	}
	r_out.reserve(visible_count);
	for (const RID &rid : instances) {
		Instance *instance = instance_owner.get_or_null(rid);
		if (instance == nullptr || !instance->visible || instance->material.is_null()) {
			continue;
		}
		Snapshot s = instance->data;
		s.medium = instance->material->to_medium();
		if (!s.medium.is_valid()) {
			continue;
		}
		r_out.push_back(s);
	}
	return layout_version;
}

void GardenMediaServer::_bind_methods() {
	ClassDB::bind_method(D_METHOD("instance_create"), &GardenMediaServer::instance_create);
	ClassDB::bind_method(D_METHOD("instance_free", "instance"), &GardenMediaServer::instance_free);
	ClassDB::bind_method(D_METHOD("instance_set_transform", "instance", "transform"), &GardenMediaServer::instance_set_transform);
	ClassDB::bind_method(D_METHOD("instance_set_bounds", "instance", "bounds", "voxel_size"), &GardenMediaServer::instance_set_bounds);
	ClassDB::bind_method(D_METHOD("instance_set_material", "instance", "material"), &GardenMediaServer::instance_set_material);
	ClassDB::bind_method(D_METHOD("instance_set_source", "instance", "source"), &GardenMediaServer::instance_set_source);
	ClassDB::bind_method(D_METHOD("instance_set_density", "instance", "density"), &GardenMediaServer::instance_set_density);
	ClassDB::bind_method(D_METHOD("instance_set_shape", "instance", "edge_softness", "noise_frequency", "noise_amount", "noise_scroll"), &GardenMediaServer::instance_set_shape);
	ClassDB::bind_method(D_METHOD("instance_set_noise_offset", "instance", "offset"), &GardenMediaServer::instance_set_noise_offset);
	ClassDB::bind_method(D_METHOD("instance_set_noise_shape", "instance", "contrast", "stretch"), &GardenMediaServer::instance_set_noise_shape);
	ClassDB::bind_method(D_METHOD("instance_set_detail", "instance", "amount", "frequency", "contrast", "stretch", "core", "scroll"), &GardenMediaServer::instance_set_detail);
	ClassDB::bind_method(D_METHOD("get_drawn_count"), &GardenMediaServer::get_drawn_count);
	ClassDB::bind_method(D_METHOD("instance_set_temperature", "instance", "kelvin"), &GardenMediaServer::instance_set_temperature);
	ClassDB::bind_method(D_METHOD("instance_set_visible", "instance", "visible"), &GardenMediaServer::instance_set_visible);
	ClassDB::bind_method(D_METHOD("get_visible_count"), &GardenMediaServer::get_visible_count);

	BIND_ENUM_CONSTANT(SOURCE_BOX);
	BIND_ENUM_CONSTANT(SOURCE_ELLIPSOID);
	BIND_ENUM_CONSTANT(SOURCE_SPLAT);
}

GardenMediaServer::GardenMediaServer() {
	singleton = this;
}

GardenMediaServer::~GardenMediaServer() {
	if (singleton == this) {
		singleton = nullptr;
	}
}
