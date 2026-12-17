/**************************************************************************/
/*  media_server.h                                                        */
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

#include "medium_contract.h"

#include "core/io/resource.h"
#include "core/math/aabb.h"
#include "core/math/color.h"
#include "core/math/transform_3d.h"
#include "core/object/object.h"
#include "core/os/mutex.h"
#include "core/templates/local_vector.h"
#include "core/templates/rid_owner.h"
#include "core/templates/safe_refcount.h"
#include "core/variant/binder_common.h"

class MediumMaterial : public Resource {
	GDCLASS(MediumMaterial, Resource);

public:
	enum Phase {
		PHASE_ISOTROPIC = GardenMedia::PHASE_ISOTROPIC,
		PHASE_HENYEY_GREENSTEIN = GardenMedia::PHASE_HG,
		PHASE_TWO_LOBE = GardenMedia::PHASE_TWO_HG,
		PHASE_DRAINE = GardenMedia::PHASE_DRAINE,
	};

private:
	float extinction = 1.0f;
	Color extinction_tint = Color(1, 1, 1);
	Color albedo = Color(0.9, 0.9, 0.9);
	Color emission = Color(0, 0, 0);
	float emission_energy = 0.0f;
	Phase phase = PHASE_HENYEY_GREENSTEIN;
	float anisotropy = 0.0f;
	float back_anisotropy = 0.0f;
	float forward_weight = 1.0f;
	float draine_alpha = 0.0f;
	float temperature_scale = 0.0f;
	bool emission_display_referred = false;

protected:
	static void _bind_methods();

public:
	void set_extinction(float p_per_m);
	float get_extinction() const { return extinction; }
	void set_extinction_tint(const Color &p_tint);
	Color get_extinction_tint() const { return extinction_tint; }
	void set_albedo(const Color &p_albedo);
	Color get_albedo() const { return albedo; }
	void set_emission(const Color &p_emission);
	Color get_emission() const { return emission; }
	void set_emission_energy(float p_nits_per_m);
	float get_emission_energy() const { return emission_energy; }
	void set_phase(Phase p_phase);
	Phase get_phase() const { return phase; }
	void set_anisotropy(float p_g);
	float get_anisotropy() const { return anisotropy; }
	void set_back_anisotropy(float p_g);
	float get_back_anisotropy() const { return back_anisotropy; }
	void set_forward_weight(float p_weight);
	float get_forward_weight() const { return forward_weight; }
	void set_draine_alpha(float p_alpha);
	float get_draine_alpha() const { return draine_alpha; }
	void set_temperature_scale(float p_scale);
	float get_temperature_scale() const { return temperature_scale; }
	void set_emission_display_referred(bool p_enabled);
	bool is_emission_display_referred() const { return emission_display_referred; }

	GardenMedia::Medium to_medium() const;
};

VARIANT_ENUM_CAST(MediumMaterial::Phase);

class GardenMediaServer : public Object {
	GDCLASS(GardenMediaServer, Object);

	static inline GardenMediaServer *singleton = nullptr;

public:
	enum Source {
		SOURCE_BOX,
		SOURCE_ELLIPSOID,
		SOURCE_SPLAT,
	};

	struct Snapshot {
		RID rid;
		Transform3D transform;
		AABB bounds;
		float voxel_size = 0.05f;
		GardenMedia::Medium medium;
		Source source = SOURCE_BOX;
		float density = 1.0f;
		float edge_softness = 0.25f;
		float noise_frequency = 1.0f;
		float noise_amount = 0.0f;
		float noise_contrast = 1.0f;
		float noise_stretch = 1.0f;
		float detail_amount = 0.0f;
		float detail_frequency = 14.0f;
		float detail_contrast = 4.0f;
		float detail_stretch = 2.0f;
		float detail_core = 4.0f;
		Vector3 detail_scroll;
		Vector3 noise_scroll;
		Vector3 noise_offset;
		float temperature = 0.0f;
	};

private:
	struct Instance {
		Snapshot data;
		Ref<MediumMaterial> material;
		bool visible = true;
	};

	mutable Mutex mutex;
	mutable RID_Owner<Instance> instance_owner;
	LocalVector<RID> instances;
	uint32_t layout_version = 1;
	uint32_t visible_count = 0;
	static constexpr uint64_t DRAWN_STALE_FRAMES = 2;

	SafeNumeric<uint32_t> drawn_count;
	SafeNumeric<uint64_t> drawn_frame;

	void _recount();

protected:
	static void _bind_methods();

public:
	static GardenMediaServer *get_singleton() { return singleton; }

	RID instance_create();
	void instance_free(RID p_instance);
	void instance_set_transform(RID p_instance, const Transform3D &p_transform);
	void instance_set_bounds(RID p_instance, const AABB &p_bounds, float p_voxel_size);
	void instance_set_material(RID p_instance, const Ref<MediumMaterial> &p_material);
	void instance_set_source(RID p_instance, Source p_source);
	void instance_set_density(RID p_instance, float p_density);
	void instance_set_shape(RID p_instance, float p_edge_softness, float p_noise_frequency, float p_noise_amount, const Vector3 &p_noise_scroll);
	void instance_set_noise_offset(RID p_instance, const Vector3 &p_offset);
	void instance_set_noise_shape(RID p_instance, float p_contrast, float p_stretch);
	void instance_set_detail(RID p_instance, float p_amount, float p_frequency, float p_contrast, float p_stretch, float p_core, const Vector3 &p_scroll);
	void instance_set_temperature(RID p_instance, float p_kelvin);
	void instance_set_visible(RID p_instance, bool p_visible);
	int get_visible_count() const;
	void report_drawn(uint32_t p_count, uint64_t p_frame);
	int get_drawn_count() const;

	uint32_t snapshot(LocalVector<Snapshot> &r_out) const;

	GardenMediaServer();
	~GardenMediaServer();
};

VARIANT_ENUM_CAST(GardenMediaServer::Source);
